#include "TracktionProjectRuntime.h"
#include "project/MissingPlugins.h"
#include "PluginParameter.h"
#include "WarpAudio.h"
#include "project/TimeGrid.h"
#include "AutomationRuntime.h"
#include "PluginLatency.h"
#include "project/AudioClipEdit.h"
#include "project/MidiEdit.h"
#include "project/TakeEdit.h"
#include "storage/JuceFilePath.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ayotbi::engine {
namespace {
namespace te = tracktion::engine;
namespace model = ayotbi::project;
using tracktion::TimePosition;
using tracktion::TimeDuration;
void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

void writeEngineTimeMap(juce::ValueTree& state, const model::Project& project, bool denominatorBeats)
{
    auto sequence = state.getOrCreateChildWithName(te::IDs::TEMPOSEQUENCE, nullptr);
    sequence.removeAllChildren(nullptr);

    const auto beatsForTicks = [&](std::int64_t ticks, int denominator) {
        const double quarters = static_cast<double>(ticks) / project.ticksPerQuarter;
        return denominatorBeats ? quarters * denominator / 4.0 : quarters;
    };

    std::vector<double> meterBeats { 0.0 };
    for (std::size_t i = 1; i < project.timeSignatures.size(); ++i) {
        const auto& before = project.timeSignatures[i - 1];
        const auto& after = project.timeSignatures[i];
        meterBeats.push_back(meterBeats.back() + beatsForTicks(after.position.value - before.position.value, before.denominator));
    }

    for (std::size_t i = 0; i < project.timeSignatures.size(); ++i) {
        const auto& meter = project.timeSignatures[i];
        juce::ValueTree node(te::IDs::TIMESIG);
        node.setProperty(te::IDs::startBeat, meterBeats[i], nullptr);
        node.setProperty(te::IDs::numerator, meter.numerator, nullptr);
        node.setProperty(te::IDs::denominator, meter.denominator, nullptr);
        sequence.appendChild(node, nullptr);
    }

    std::size_t meterIndex = 0;
    for (const auto& tempo : project.tempoMap) {
        while (meterIndex + 1 < project.timeSignatures.size()
            && project.timeSignatures[meterIndex + 1].position <= tempo.position)
            ++meterIndex;

        const auto& meter = project.timeSignatures[meterIndex];
        const auto beat = meterBeats[meterIndex] + beatsForTicks(tempo.position.value - meter.position.value, meter.denominator);
        // Curve 1 holds the current BPM until the next point.
        sequence.appendChild(te::TempoSetting::create(tracktion::BeatPosition::fromBeats(beat), tempo.bpm, 1.0f), nullptr);
    }
}

std::unique_ptr<te::Edit> prepareEdit(te::Engine& engine, const model::ProjectSnapshot& snapshot,
    const storage::ProjectStore& store, const PluginRegistry& registry, std::optional<double> renderSourceEnd,
    std::vector<std::shared_ptr<PreparedWarpAudio>>& warpSources)
{
    const auto& project = *snapshot.project;
    require(model::validateProject(project).empty(), "Invalid source model");
    if (const auto issue = model::validatePlaybackTimeMap(project))
        throw std::runtime_error(issue->message);

    const auto checkGain = [](double value) { require(value >= -60 && value <= 6, "Runtime gain range is -60 to +6 dB"); };
    checkGain(project.masterGainDb);
    for (const auto& [id, track] : project.tracks) {
        (void)id; checkGain(track.gainDb);
    }
    auto state = te::createEmptyEdit(engine);
    writeEngineTimeMap(state, project, engine.getEngineBehaviour().lengthOfOneBeatDependsOnTimeSignature());
    te::Edit::Options options { engine, state, te::ProjectItemID::fromProperty(state, te::IDs::projectID) };
    options.numAudioTracks = 0;
    auto edit = std::make_unique<te::Edit>(options);
    edit->ensureNumberOfAudioTracks(static_cast<int>(project.tracks.size()));
    edit->getMasterVolumePlugin()->setPanLaw(te::PanLawLinear);
    edit->getMasterVolumePlugin()->smoothingRampTimeSeconds = 0.05;
    edit->getMasterVolumePlugin()->setVolumeDb(static_cast<float>(project.masterGainDb));
    edit->state.setProperty("ayotbiProjectId", juce::String(project.id), nullptr);
    edit->state.setProperty("ayotbiGeneration", juce::String(snapshot.generation), nullptr);
    edit->state.setProperty("ayotbiRevision", static_cast<juce::int64>(snapshot.revision), nullptr);
    if (renderSourceEnd) edit->state.setProperty("ayotbiRenderSourceEnd", *renderSourceEnd, nullptr);
    std::map<model::Id, te::AudioTrack*> tracks;
    const auto engineTracks = te::getAudioTracks(*edit);
    for (std::size_t i = 0; i < project.trackOrder.size(); ++i) {
        const auto& id = project.trackOrder[i];
        const auto& source = project.tracks.at(id);
        auto* target = engineTracks[static_cast<int>(i)];
        tracks.emplace(id, target);
        target->setName(juce::String(source.name));
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->getVolumePlugin()->state.setProperty("ayotbiMixerFader", true, nullptr);
        target->getVolumePlugin()->setPanLaw(te::PanLawLinear);
        target->getVolumePlugin()->smoothingRampTimeSeconds = 0.05;
        target->getVolumePlugin()->setVolumeDb(static_cast<float>(source.gainDb));
        target->getVolumePlugin()->panParam->setParameter(static_cast<float>(source.pan), juce::sendNotification);
        int index = 0;
        if (!source.drumPads.empty() && !source.frozen) {
            auto created = edit->getPluginCache().createNewPlugin(te::SamplerPlugin::xmlTypeName, {});
            auto* sampler = dynamic_cast<te::SamplerPlugin*>(created.get());
            require(sampler != nullptr, "Cannot create the drum sampler");
            for (const auto& [note, pad] : source.drumPads) {
                const auto sample = storage::juceFile(store.contentPath(storage::ContentKind::audio, pad.assetHash));
                const te::AudioFile audioFile(engine, sample);
                const auto& asset = project.assets.at(pad.assetHash);
                require(audioFile.isValid() && audioFile.getLengthInSamples() == asset.length.value
                    && audioFile.getNumChannels() == asset.channels && audioFile.getSampleRate() == asset.sampleRateHz,
                    "Drum pad WAV does not match the saved asset");

                const auto sound = sampler->getNumSounds();
                const auto error = sampler->addSound(sample.getFullPathName(), juce::String::fromUTF8(pad.name.c_str()), 0, 0, 0);
                require(error.isEmpty(), error.toStdString());
                sampler->setSoundParams(sound, note, note, note);
                sampler->setSoundOpenEnded(sound, true);
            }
            target->pluginList.insertPlugin(created, index++, nullptr);
        }
        for (const auto& pluginId : source.pluginChain) {
            const auto& plugin = project.plugins.at(pluginId);
            const auto description = registry.find(plugin.identifier);
            require(description != registry.end(), "Plugin is absent from the explicit registry");
            require(plugin.format == model::PluginFormat::vst3 && description->second.pluginFormatName == "VST3",
                    "Runtime requires an explicitly registered matching VST3");
            auto created = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, description->second);
            auto* external = dynamic_cast<te::ExternalPlugin*>(created.get());
            require(external != nullptr, "Cannot create external plugin");
            target->pluginList.insertPlugin(created, index++, nullptr);
            external->initialiseFully();
            auto* processor = external->getAudioPluginInstance();
            require(processor != nullptr && external->getLoadError().isEmpty(), "External plugin failed to initialise");
            external->state.setProperty("ayotbiId", juce::String(pluginId), nullptr);
            external->state.setProperty("ayotbiPluginIdentifier", juce::String(plugin.identifier), nullptr);
            if (plugin.stateHash) {
                const auto file = storage::juceFile(store.contentPath(storage::ContentKind::pluginState, *plugin.stateHash));
                juce::MemoryBlock pluginState;
                require(file.getSize() <= 64 * 1024 * 1024 && file.loadFileAsData(pluginState), "Cannot read plugin state");
                processor->setStateInformation(pluginState.getData(), static_cast<int>(pluginState.getSize()));
            }
            for (const auto& [parameterId, setting] : plugin.parameterSettings()) {
                auto* parameter = findPluginParameter(*processor, parameterId);
                require(parameter != nullptr, "Plugin parameter is unavailable");
                parameter->setValueNotifyingHost(static_cast<float>(setting));
            }

            external->flushPluginStateToValueTree();
            external->setEnabled(!plugin.bypassed);
            if (source.frozen) external->state.setProperty("ayotbiFrozenPlugin", true, nullptr);
            if (!instrumentOutputBuses(*external).empty())
                external->state.setProperty("ayotbiInstrumentMainChannels", processor->getChannelCountOfBus(false, 0), nullptr);
        }
    }
    for (const auto& [id, track] : tracks) {
        if (project.tracks.at(id).frozen) continue;

        for (auto* external : track->pluginList.getPluginsOfType<te::ExternalPlugin>()) {
            const auto pluginId = external->state.getProperty("ayotbiId").toString().toStdString();
            const auto& sourceId = project.plugins.at(pluginId).sidechainSource;
            if (!sourceId) continue;

            require(hasSidechainInput(*external), "Saved VST3 sidechain input is unavailable");
            if (project.tracks.at(*sourceId).enabled) configureSidechain(*external, *tracks.at(*sourceId));
        }
    }

    const auto arrangement = model::playbackClips(project);
    for (const auto& [id, clip] : arrangement.audio) {
        const auto& asset = project.assets.at(clip.assetHash);
        const double start = model::secondsAtTicks(project, clip.position);
        const double end = model::audioClipSecondsAtSample(project, clip, clip.playbackLength().value);
        const bool manualWarp = !clip.warp.empty();
        const auto sourceBpm = manualWarp ? std::nullopt : clip.sourceBpm;
        const double loopStart = static_cast<double>(clip.sourceOffset.value) / asset.sampleRateHz;
        const double loopEnd = static_cast<double>(clip.sourceOffset.value + clip.sourceLength.value) / asset.sampleRateHz;
        const double sourceOffset = manualWarp ? 0.0
            : loopStart + static_cast<double>(clip.loop ? clip.loop->phase.value : 0) / asset.sampleRateHz;
        const auto editStart = TimePosition::fromSeconds(start);
        // Tracktion converts offset seconds into source beats using the BPM at the clip start.
        const double offset = sourceBpm ? sourceOffset * *sourceBpm / edit->tempoSequence.getBpmAt(editStart) : sourceOffset;
        require(std::isfinite(end + offset) && start < end && end + offset <= 86400, "Audio range exceeds the supported render duration");
        checkGain(clip.gainDb);
        te::ClipPosition position { { editStart, TimePosition::fromSeconds(end) }, TimeDuration::fromSeconds(offset) };
        const auto file = storage::juceFile(store.contentPath(storage::ContentKind::audio, clip.assetHash));
        require(file.existsAsFile(), "Referenced audio asset is missing");
        juce::WavAudioFormat wav;
        auto stream = file.createInputStream();
        require(stream != nullptr, "Cannot open audio asset");
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
        require(reader && std::abs(reader->sampleRate - asset.sampleRateHz) < 0.001
            && reader->numChannels == static_cast<unsigned>(asset.channels)
            && reader->lengthInSamples == asset.length.value, "Audio asset metadata does not match the project");
        auto target = tracks.at(clip.trackId)->insertWaveClip(juce::String(id), file, position, false);
        require(target != nullptr, "Cannot create engine audio clip");
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->setUsesProxy(false);
        target->setAutoTempo(false);
        target->setAutoPitch(false);
        if (sourceBpm || clip.transposeSemitones != 0) {
            require(te::TimeStretcher::canProcessFor(te::TimeStretcher::soundtouchBetter), "SoundTouch is unavailable");
            target->setTimeStretchMode(te::TimeStretcher::soundtouchBetter);
            target->setPitchChange(static_cast<float>(clip.transposeSemitones));
            if (sourceBpm) {
                auto& loop = target->getLoopInfo();
                loop.setNumerator(4);
                loop.setDenominator(4);
                loop.setInMarker(0);
                loop.setOutMarker(asset.length.value);
                loop.setNumBeats(static_cast<double>(asset.length.value) / asset.sampleRateHz * *sourceBpm / 60.0);
                target->setAutoTempo(true);
            }
        }
        if (manualWarp) {
            auto prepared = prepareWarpAudio(engine, project, clip, *reader);
            target->getSourceFileReference().setToDirectFileReference(prepared->file(), false);
            warpSources.push_back(std::move(prepared));
        }

        if (clip.loop && !manualWarp) {
            if (sourceBpm) {
                const double beatsPerSecond = *sourceBpm / 60.0;
                target->setLoopRangeBeats({ tracktion::BeatPosition::fromBeats(loopStart * beatsPerSecond),
                    tracktion::BeatPosition::fromBeats(loopEnd * beatsPerSecond) });
            } else {
                target->setLoopRange({ TimePosition::fromSeconds(loopStart), TimePosition::fromSeconds(loopEnd) });
            }
        }
        if (manualWarp || clip.loop || sourceBpm || clip.transposeSemitones != 0) target->setPosition(position);
        target->setGainDB(static_cast<float>(clip.gainDb));
        target->setFadeIn(TimeDuration::fromSeconds(model::audioClipSecondsAtSample(project, clip, clip.fadeIn.value) - start));
        target->setFadeOut(TimeDuration::fromSeconds(end - model::audioClipSecondsAtSample(
            project, clip, clip.playbackLength().value - clip.fadeOut.value)));
    }

    const auto beatAtTick = [&](model::Ticks tick) {
        return edit->tempoSequence.toBeats(TimePosition::fromSeconds(model::secondsAtTicks(project, tick)));
    };
    for (const auto& [id, clip] : arrangement.midi) {
        const auto& pattern = project.patterns.at(clip.patternId);
        require(clip.length.value <= std::numeric_limits<std::int64_t>::max() - clip.position.value, "MIDI range overflows project ticks");
        const double start = model::secondsAtTicks(project, clip.position);
        const double endTime = model::secondsAtTicks(project, { clip.position.value + clip.length.value });
        if (renderSourceEnd && start >= *renderSourceEnd) continue;

        const double inputEnd = renderSourceEnd ? std::min(endTime, *renderSourceEnd) : endTime;
        require(std::isfinite(start) && std::isfinite(endTime) && start < endTime && endTime <= 86400,
            "MIDI range exceeds the supported duration");
        auto target = tracks.at(clip.trackId)->insertMIDIClip(juce::String(id),
            { TimePosition::fromSeconds(start), TimePosition::fromSeconds(endTime) }, nullptr);
        require(target != nullptr, "Cannot create engine MIDI clip");
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->setUsesProxy(false);
        target->getQuantisation().setProportion(0);
        const auto startBeat = beatAtTick(clip.position);
        const auto cutoffBeat = edit->tempoSequence.toBeats(TimePosition::fromSeconds(inputEnd)) - startBeat;
        const auto beatAtClipTick = [&](std::int64_t tick) {
            return beatAtTick({ clip.position.value + tick }) - startBeat;
        };
        bool sustainHeld = false;
        for (const auto& event : model::sliceMidiControls(pattern, clip.sourceOffset, clip.length)) {
            const auto offset = beatAtClipTick(event.position.value);
            if (renderSourceEnd && offset >= cutoffBeat) continue;

            const auto beat = tracktion::BeatPosition::fromBeats(offset.inBeats());
            const bool bend = event.controller == -1;
            target->getSequence().addControllerEvent(beat, bend ? static_cast<int>(te::MidiControllerEvent::pitchWheelType) : event.controller,
                bend ? event.value : event.value << 7, nullptr);
            if (event.controller == 64) sustainHeld = event.value >= 64;
        }
        if (sustainHeld && inputEnd < endTime) {
            const auto lastInput = TimePosition::fromSeconds(std::max(start, inputEnd - 1.0 / project.sampleRateHz));
            const auto releaseBeat = edit->tempoSequence.toBeats(lastInput) - startBeat;
            target->getSequence().addControllerEvent(tracktion::BeatPosition::fromBeats(releaseBeat.inBeats()), 64, 0, nullptr);
        }

        for (const auto& [noteId, note] : pattern.notes) {
            const auto begin = std::max(note.position.value, clip.sourceOffset.value);
            const auto end = std::min(note.position.value + note.length.value, clip.sourceOffset.value + clip.length.value);
            if (begin >= end) continue;
            const auto noteStart = beatAtClipTick(begin - clip.sourceOffset.value);
            const auto naturalNoteEnd = beatAtClipTick(end - clip.sourceOffset.value);
            const auto noteEnd = renderSourceEnd ? std::min(naturalNoteEnd, cutoffBeat) : naturalNoteEnd;
            if (noteStart >= noteEnd) continue;

            auto* created = target->getSequence().addNote(note.pitch,
                tracktion::BeatPosition::fromBeats(noteStart.inBeats()), noteEnd - noteStart, note.velocity, 0, nullptr);
            require(created != nullptr, "Cannot create engine MIDI note");
            created->state.setProperty("ayotbiId", juce::String(noteId), nullptr);
        }
    }
    configureRouting(*edit, project);
    configureAutomation(*edit, project);
    const auto latency = model::planLatency(project, pluginLatencyFingerprint(*edit));
    if (const auto* issues = std::get_if<model::ValidationIssues>(&latency)) throw std::runtime_error(issues->front().message);
    edit->dispatchPendingUpdatesSynchronously();
    edit->getUndoManager().clearUndoHistory();
    return edit;
}

model::ProjectSnapshot playbackSnapshot(const model::ProjectSnapshot& source, const std::optional<model::Project>& rendered,
    const std::set<model::Id>& missing)
{
    if (rendered) return { std::make_shared<const model::Project>(*rendered), source.generation, source.revision };
    if (missing.empty()) return source;
    auto local = model::availablePluginPlayback(*source.project, missing);
    return { std::make_shared<const model::Project>(std::move(local)), source.generation, source.revision };
}

}

TracktionProjectRuntime::TracktionProjectRuntime(tracktion::engine::Engine& engine,
    const project::ProjectSnapshot& snapshot, const storage::ProjectStore& store, const PluginRegistry& registry,
    const std::optional<project::Project>& renderedPlayback, std::optional<double> renderSourceEnd, std::set<project::Id> missingInstances)
    : source_(snapshot), audibility_(project::routingAudibility(*snapshot.project)),
      edit_(prepareEdit(engine, playbackSnapshot(snapshot, renderedPlayback, missingInstances), store, registry, renderSourceEnd, warpSources_)),
      snapshots_(*edit_, !renderedPlayback.has_value(), missingInstances), renderedPlayback_(renderedPlayback.has_value()),
      missingInstances_(std::move(missingInstances)) {}

storage::PluginSnapshotSource& TracktionProjectRuntime::pluginSnapshots() { return snapshots_; }
tracktion::engine::Edit& TracktionProjectRuntime::edit() { return *edit_; }
void TracktionProjectRuntime::stop() { edit_->getTransport().stop(false, false); }
}
