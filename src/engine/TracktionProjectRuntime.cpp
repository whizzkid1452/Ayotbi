#include "TracktionProjectRuntime.h"
#include "PluginParameter.h"
#include "project/TimeGrid.h"
#include "AutomationRuntime.h"
#include "PluginLatency.h"
#include "project/MidiEdit.h"
#include "project/TakeEdit.h"
#include "storage/JuceFilePath.h"

#include <cmath>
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

std::unique_ptr<te::Edit> prepareEdit(te::Engine& engine, const model::ProjectSnapshot& snapshot,
    const storage::ProjectStore& store, const PluginRegistry& registry)
{
    const auto& project = *snapshot.project;
    require(model::validateProject(project).empty(), "Invalid source model");
    require(project.tempoMap.size() == 1 && project.tempoMap.front().position.value == 0
        && project.timeSignatures.size() == 1 && project.timeSignatures.front().position.value == 0,
        "Runtime requires a constant tempo and meter");
    const auto& meter = project.timeSignatures.front();
    require(model::supportedMeter(meter.numerator, meter.denominator)
        && model::gridStep(project, model::GridDivision::bar).has_value(),
        "Runtime supports 3/4, 4/4 and 6/8 with a whole-tick bar");
    const auto checkGain = [](double value) { require(value >= -60 && value <= 6, "Runtime gain range is -60 to +6 dB"); };
    checkGain(project.masterGainDb);
    for (const auto& [id, track] : project.tracks) {
        (void)id; checkGain(track.gainDb);
    }
    auto state = te::createEmptyEdit(engine);
    te::Edit::Options options { engine, state, te::ProjectItemID::fromProperty(state, te::IDs::projectID) };
    options.numAudioTracks = 0;
    auto edit = std::make_unique<te::Edit>(options);
    edit->ensureNumberOfAudioTracks(static_cast<int>(project.tracks.size()));
    edit->tempoSequence.getTempo(0)->setBpm(project.tempoMap.front().bpm);
    edit->tempoSequence.getTimeSig(0)->setStringTimeSig(juce::String(meter.numerator) + "/" + juce::String(meter.denominator));
    edit->getMasterVolumePlugin()->setPanLaw(te::PanLawLinear);
    edit->getMasterVolumePlugin()->smoothingRampTimeSeconds = 0.05;
    edit->getMasterVolumePlugin()->setVolumeDb(static_cast<float>(project.masterGainDb));
    edit->state.setProperty("ayotbiProjectId", juce::String(project.id), nullptr);
    edit->state.setProperty("ayotbiGeneration", juce::String(snapshot.generation), nullptr);
    edit->state.setProperty("ayotbiRevision", static_cast<juce::int64>(snapshot.revision), nullptr);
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
        }
    }
    const auto arrangement = model::arrangementClips(project);
    for (const auto& [id, clip] : arrangement.audio) {
        const auto& asset = project.assets.at(clip.assetHash);
        const double start = static_cast<double>(clip.position.value) / project.ticksPerQuarter * 60.0 / project.tempoMap[0].bpm;
        const double length = static_cast<double>(clip.sourceLength.value) / asset.sampleRateHz;
        const double offset = static_cast<double>(clip.sourceOffset.value) / asset.sampleRateHz;
        require(std::isfinite(start + length + offset) && start + length + offset <= 86400, "Audio range exceeds the supported render duration");
        checkGain(clip.gainDb);
        te::ClipPosition position { { TimePosition::fromSeconds(start), TimePosition::fromSeconds(start + length) }, TimeDuration::fromSeconds(offset) };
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
        target->setUsesProxy(false); target->setAutoTempo(false);
        target->setGainDB(static_cast<float>(clip.gainDb));
        target->setFadeIn(TimeDuration::fromSeconds(static_cast<double>(clip.fadeIn.value) / asset.sampleRateHz));
        target->setFadeOut(TimeDuration::fromSeconds(static_cast<double>(clip.fadeOut.value) / asset.sampleRateHz));
    }
    const auto ticksPerEngineBeat = edit->engine.getEngineBehaviour().lengthOfOneBeatDependsOnTimeSignature()
        ? static_cast<double>(project.ticksPerQuarter) * 4.0 / meter.denominator : project.ticksPerQuarter;
    for (const auto& [id, clip] : arrangement.midi) {
        const auto& pattern = project.patterns.at(clip.patternId);
        const double start = static_cast<double>(clip.position.value) / project.ticksPerQuarter * 60 / project.tempoMap[0].bpm;
        const double length = static_cast<double>(clip.length.value) / project.ticksPerQuarter * 60 / project.tempoMap[0].bpm;
        require(std::isfinite(start + length) && start + length <= 86400, "MIDI range exceeds the supported duration");
        auto target = tracks.at(clip.trackId)->insertMIDIClip(juce::String(id),
            { TimePosition::fromSeconds(start), TimePosition::fromSeconds(start + length) }, nullptr);
        require(target != nullptr, "Cannot create engine MIDI clip");
        target->state.setProperty("ayotbiId", juce::String(id), nullptr);
        target->setUsesProxy(false);
        target->getQuantisation().setProportion(0);
        for (const auto& event : model::sliceMidiControls(pattern, clip.sourceOffset, clip.length)) {
            const auto beat = tracktion::BeatPosition::fromBeats(static_cast<double>(event.position.value) / ticksPerEngineBeat);
            const bool bend = event.controller == -1;
            target->getSequence().addControllerEvent(beat, bend ? static_cast<int>(te::MidiControllerEvent::pitchWheelType) : event.controller,
                bend ? event.value : event.value << 7, nullptr);
        }

        for (const auto& [noteId, note] : pattern.notes) {
            const auto begin = std::max(note.position.value, clip.sourceOffset.value);
            const auto end = std::min(note.position.value + note.length.value, clip.sourceOffset.value + clip.length.value);
            if (begin >= end) continue;
            auto* created = target->getSequence().addNote(note.pitch,
                tracktion::BeatPosition::fromBeats(static_cast<double>(begin - clip.sourceOffset.value) / ticksPerEngineBeat),
                tracktion::BeatDuration::fromBeats(static_cast<double>(end - begin) / ticksPerEngineBeat),
                note.velocity, 0, nullptr);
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

}

TracktionProjectRuntime::TracktionProjectRuntime(tracktion::engine::Engine& engine,
    const project::ProjectSnapshot& snapshot, const storage::ProjectStore& store, const PluginRegistry& registry,
    const std::optional<project::Project>& renderedPlayback)
    : source_(snapshot), audibility_(project::routingAudibility(*snapshot.project)),
      edit_(prepareEdit(engine, renderedPlayback ? project::ProjectSnapshot {
          std::make_shared<const project::Project>(*renderedPlayback), snapshot.generation, snapshot.revision } : snapshot,
          store, registry)), snapshots_(*edit_, !renderedPlayback.has_value()), renderedPlayback_(renderedPlayback.has_value()) {}

storage::PluginSnapshotSource& TracktionProjectRuntime::pluginSnapshots() { return snapshots_; }
tracktion::engine::Edit& TracktionProjectRuntime::edit() { return *edit_; }
void TracktionProjectRuntime::stop() { edit_->getTransport().stop(false, false); }
}
