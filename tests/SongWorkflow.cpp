#include "SongWorkflow.h"

#include "desktop/DesktopController.h"
#include "desktop/RenderPanel.h"
#include "desktop/Timeline.h"
#include "project/TimeGrid.h"
#include "render/RenderJob.h"
#include "storage/JuceFilePath.h"
#include "storage/PluginPreset.h"

#include <array>
#include <cmath>

namespace ayotbi::desktop::testing {
namespace {

constexpr std::array meters { std::pair { 4, 4 }, std::pair { 3, 4 }, std::pair { 6, 8 }, std::pair { 5, 4 }, std::pair { 7, 8 } };

void require(bool valid, const std::string& message)
{
    if (!valid) throw std::runtime_error(message);
}

template<class T>
T stored(storage::StoreResult<T> value)
{
    if (const auto* error = std::get_if<storage::StoreError>(&value))
        throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(value));
}

void makeAudio(const juce::File& file)
{
    juce::WavAudioFormat format;
    auto output = file.createOutputStream();
    require(output != nullptr, "Cannot open the source WAV");
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(output.release(), 48000, 2, 24, {}, 0));
    require(writer != nullptr, "Cannot write the source WAV");

    juce::AudioBuffer<float> buffer(2, 48000);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        juce::FloatVectorOperations::fill(buffer.getWritePointer(channel), 0.16f, buffer.getNumSamples());
    require(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()), "Cannot save source audio");
}

void makeMidi(const juce::File& file)
{
    juce::MidiMessageSequence notes;
    const auto add = [&](juce::MidiMessage message, double tick) {
        message.setTimeStamp(tick);
        notes.addEvent(std::move(message));
    };
    add(juce::MidiMessage::textMetaEvent(3, "Keys"), 0);
    add(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    add(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(96)), 0);
    add(juce::MidiMessage::noteOff(1, 60), 480);
    add(juce::MidiMessage::controllerEvent(1, 64, 0), 600);
    add(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(88)), 960);
    add(juce::MidiMessage::noteOff(1, 67), 1440);
    add(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(96)), 1680);
    add(juce::MidiMessage::noteOff(1, 64), 2160);
    add(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(92)), 2400);
    add(juce::MidiMessage::noteOff(1, 69), 2880);

    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(480);
    midi.addTrack(notes);
    const auto output = file.createOutputStream();
    require(output && midi.writeTo(*output, 0), "Cannot save source MIDI");
}

juce::AudioBuffer<float> readWav(const juce::File& file, int frames)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(file.createInputStream().release(), true));
    require(reader && reader->lengthInSamples == frames && reader->sampleRate == 48000 && reader->numChannels == 2
        && reader->bitsPerSample == 24, "Song export format differs for " + file.getFileName().toStdString());

    juce::AudioBuffer<float> buffer(2, frames);
    require(reader->read(&buffer, 0, frames, 0, true, true), "Cannot decode " + file.getFileName().toStdString());
    return buffer;
}

class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion)
        : completion_(std::move(completion))
    {
        try {
            require(root_.createDirectory().wasOk() && output_.createDirectory().wasOk(), "Cannot create song workflow fixture");
            controller_ = std::make_unique<DesktopController>(draft_, root_.getChildFile("catalogue.xml"));
            require(controller_->snapshot().project->tracks.empty(), "Song workflow did not start blank");
            makeAudio(root_.getChildFile("Rhythm.wav"));
            makeMidi(root_.getChildFile("Keys.mid"));
            controller_->importFile(root_.getChildFile("Rhythm.wav"));
            startTimerHz(40);
        } catch (const std::exception& error) {
            juce::MessageManager::callAsync([this, message = juce::String::fromUTF8(error.what())] { completion_(false, message); });
        }
    }

    ~Workflow() override
    {
        stopTimer();
        controller_.reset();
        root_.deleteRecursively();
    }

private:
    enum class Phase {
        audio, midi, instrument, presetSaved, presetEdited, presetApplied, wrongPresetRejected,
        saveAndRender, finalReopen, productionSaved, productionReopened, productionRendered, rulerRangeRendered,
        rejectedSaveAs, savedCopy, updatedCopy
    };

    void arrangeAudio()
    {
        const auto source = controller_->snapshot();
        require(source.project->audioClips.size() == 1, "Audio import failed: " + controller_->status().toStdString());
        const auto first = source.project->audioClips.begin()->first;
        audioTrack_ = source.project->audioClips.begin()->second.trackId;
        require(controller_->renameTrack(audioTrack_, "Rhythm", source), "Cannot rename the audio track");

        const auto edited = controller_->snapshot();
        const auto clipboard = std::get<project::ClipClipboard>(project::copyClips(edited, { first }));
        auto pasted = std::get<project::PastedClips>(project::planPasteClips(*edited.project, clipboard, { 1440 },
            [] { return juce::Uuid().toString().toStdString(); }));
        const auto second = *pasted.ids.begin();
        require(controller_->applyClipCommands(std::move(pasted.edit), edited), "Cannot duplicate the audio clip");
        const auto overlap = controller_->snapshot();
        require(controller_->applyClipCommands(project::planAudioCrossfade(*overlap.project, first, second), overlap),
            "Cannot crossfade the arrangement");
        require(controller_->editClip(project::GainAudioClip { first, -6.0 }, controller_->snapshot()), "Cannot apply clip gain");
        require(controller_->execute(project::Apply { { project::Put<project::TimelineMarker> { "chorus", { "Chorus", { 1920 } } } } }),
            "Cannot add a song marker");
        require(controller_->execute(project::Undo {}) && controller_->snapshot().project->markers.empty()
            && controller_->execute(project::Redo {}) && controller_->snapshot().project->markers.contains("chorus"), "Song marker Undo/Redo failed");

        controller_->seek(0);
        controller_->importMidiFile(root_.getChildFile("Keys.mid"));
        phase_ = Phase::midi;
    }

    void loadInstrument()
    {
        const auto source = controller_->snapshot();
        require(source.project->midiClips.size() == 1 && source.project->patterns.begin()->second.controls.size() == 2,
            "MIDI import failed: " + controller_->status().toStdString());
        midiTrack_ = source.project->midiClips.begin()->second.trackId;
        controller_->scanInstrument(plugins::bundledSine(), midiTrack_);
        phase_ = Phase::instrument;
    }

    void exportPreset()
    {
        const auto source = controller_->snapshot();
        require(source.project->plugins.size() == 1 && controller_->hasTrackInstrument(midiTrack_, source),
            "The VST3 is not ready for preset capture");
        presetPlugin_ = source.project->plugins.begin()->first;
        const auto controls = controller_->pluginParameters(presetPlugin_);
        const auto gain = std::ranges::find_if(controls, [](const auto& entry) { return entry.second == "Gain"; });
        require(gain != controls.end(), "The preset fixture needs the VST3 gain control");
        presetParameter_ = gain->first;
        const auto value = controller_->pluginParameterValue(presetPlugin_, presetParameter_);
        require(value.has_value(), "The runtime gain value is missing");
        originalGain_ = *value;
        controller_->exportPluginPreset(presetPlugin_, presetFile_, source);
        phase_ = Phase::presetSaved;
    }

    void saveSong()
    {
        const auto source = controller_->snapshot();
        require(controller_->hasTrackInstrument(midiTrack_, source), "VST3 instrument was not connected: " + controller_->status().toStdString());
        require(controller_->editMixer(midiTrack_, { -4.0 }, source), "Cannot mix the instrument track");

        const auto sourceAfterMix = controller_->snapshot();
        settings_.endSeconds = project::projectEndSeconds(*sourceAfterMix.project);
        settings_.stems = { audioTrack_, midiTrack_ };
        require(std::abs(settings_.endSeconds - 3.0) < 0.000001, "Song arrangement length differs");
        controller_->exportAudio(settings_, output_);
        require(!controller_->rendering() && controller_->lastRenderFolder() == juce::File {}, "Unsaved song reached the render worker");

        controller_->onChooseSaveLocation = [this](DesktopController::SaveCompletion) { firstSaveLocationRequested_ = true; };
        controller_->requestSave();
        require(firstSaveLocationRequested_ && controller_->dirty() && controller_->folder() == draft_
            && controller_->snapshot().project == sourceAfterMix.project && !draft_.getChildFile("project.json").exists(),
            "Cancelling first Save should preserve the draft");

        controller_->onChooseSaveLocation = [this](DesktopController::SaveCompletion completion) {
            controller_->saveAs(song_, std::move(completion));
        };
        firstProjectId_ = sourceAfterMix.project->id;
        renderSong();
    }

    void renderSong()
    {
        const auto [numerator, denominator] = meters[meterIndex_];
        const auto source = controller_->snapshot();
        if (const auto& meter = source.project->timeSignatures.front();
            meter.numerator != numerator || meter.denominator != denominator) {
            auto planned = project::planMeterEdit(*source.project, numerator, denominator);
            require(controller_->execute(std::get<project::Apply>(std::move(planned))), "Cannot set the song meter");
        }

        controller_->saveAndExportAudio(settings_, output_);
        phase_ = Phase::saveAndRender;
    }

    void renderTimeMap()
    {
        require(controller_->editMeter(4, 4, controller_->snapshot()), "Cannot set the initial 4/4");
        controller_->seek(1.25);
        require(controller_->editTempo(60.0, controller_->snapshot(), { 1920 }), "Cannot set the second tempo");
        require(std::abs(controller_->positionSeconds() - 1.5) < 0.000001, "The playhead lost its musical position after tempo editing");
        require(controller_->editMeter(7, 8, controller_->snapshot(), { 3840 }), "Cannot set the second meter");
        require(controller_->editTempo(120.0, controller_->snapshot(), { 5280 }), "Cannot set a tempo inside 7/8");
        require(controller_->execute(project::Undo {}) && controller_->snapshot().project->tempoMap.size() == 2
            && controller_->execute(project::Redo {}) && controller_->snapshot().project->tempoMap.size() == 3,
            "Time map edit did not round-trip through Undo/Redo");

        const auto source = controller_->snapshot();
        auto clip = source.project->audioClips.begin()->second;
        clip.position = { 4320 };
        clip.fadeIn = {};
        clip.fadeOut = {};
        clip.gainDb = 0;
        require(controller_->execute(project::Apply { { project::Put<project::AudioClip> { "after-meter", clip } } }),
            "Cannot add the audio clip after the meter change");

        settings_.endSeconds = project::projectEndSeconds(*controller_->snapshot().project);
        require(std::abs(settings_.endSeconds - 4.75) < 0.000001, "Variable-tempo arrangement length differs");
        controller_->saveAndExportAudio(settings_, output_);
    }

    void verifyWavs(const juce::File& folder, int frames)
    {
        const auto mix = readWav(folder.getChildFile("mix.wav"), frames);
        const auto audio = readWav(folder.getChildFile("stem-" + juce::String(audioTrack_) + ".wav"), frames);
        const auto midi = readWav(folder.getChildFile("stem-" + juce::String(midiTrack_) + ".wav"), frames);
        require(audio.getRMSLevel(0, 5000, 12000) > 0.02f && midi.getRMSLevel(0, 5000, 12000) > 0.005f,
            "Song audio or VST3 MIDI stem is silent");
        require(midi.getRMSLevel(0, 40000, 4000) < 0.001f && midi.getRMSLevel(0, 53000, 12000) > 0.005f,
            "MIDI notes did not retain their positions at the current meter");

        if (meterIndex_ == meters.size()) {
            require(midi.getRMSLevel(0, 80000, 8000) > 0.005f && midi.getRMSLevel(0, 100000, 5000) < 0.001f,
                "The MIDI note starting at the BPM change was not stretched to its expected duration");
            require(midi.getRMSLevel(0, 130000, 5000) > 0.005f && midi.getRMSLevel(0, 153000, 5000) > 0.005f
                && midi.getRMSLevel(0, 175000, 4000) < 0.001f && midi.getRMSLevel(0, 200000, 12000) > 0.005f,
                "MIDI note positions did not follow the tempo and meter changes");
            require(audio.getRMSLevel(0, 156000, 6000) < 0.001f && audio.getRMSLevel(0, 176000, 4000) > 0.12f
                && audio.getRMSLevel(0, 219000, 5000) < 0.001f, "The audio clip moved or changed length unexpectedly");
        }

        double error = 0;
        for (int channel = 0; channel < mix.getNumChannels(); ++channel)
            for (int frame = 0; frame < frames; ++frame)
                error = std::max(error, std::abs(static_cast<double>(mix.getSample(channel, frame))
                    - audio.getSample(channel, frame) - midi.getSample(channel, frame)));
        require(error < 0.00001, "Full mix does not match the sum of the audible stems");
    }

    void saveProductionSong()
    {
        auto source = controller_->snapshot();
        const auto audio = std::ranges::find_if(source.project->audioClips, [](const auto& entry) {
            return entry.second.position == project::Ticks {};
        });
        require(audio != source.project->audioClips.end(), "Sample clip is missing");
        const auto audioId = audio->first;
        require(controller_->editClip(project::AdjustAudioSample { audioId, 90.0, 0 }, source), "Cannot match the sample tempo");
        source = controller_->snapshot();
        require(std::abs(project::audioClipSecondsAtSample(*source.project, source.project->audioClips.at(audioId), 48000) - 0.75) < 0.0001,
            "The sample did not follow song tempo");

        const auto midiId = source.project->midiClips.begin()->first;
        require(controller_->editMidi(project::AddMidiNote { midiId, "edited-note", { { 720 }, { 120 }, 72, 96 } }, source),
            "Cannot add a note in the project");
        const auto edited = controller_->snapshot();
        require(controller_->applyClipCommands(project::planClipRepetition(*edited.project, midiId, 2), edited),
            "Cannot repeat the edited MIDI clip");

        const auto repeated = controller_->snapshot();
        const auto copied = std::get<project::ClipClipboard>(project::copyClips(repeated, { midiId }));
        auto pasted = std::get<project::PastedClips>(project::planPasteClips(*repeated.project, copied, copied.end,
            [] { return juce::Uuid().toString().toStdString(); }));
        const auto pastedId = *pasted.ids.begin();
        require(controller_->applyClipCommands(std::move(pasted.edit), repeated), "Cannot add the repeated arrangement section");

        const auto beforeConsolidation = controller_->snapshot();
        controller_->consolidateClips({ midiId, pastedId });
        const auto consolidated = controller_->snapshot();
        require(consolidated.project->midiClips.size() == 1, "Cannot consolidate the repeated MIDI clips");
        const auto& clip = consolidated.project->midiClips.begin()->second;
        const auto& notes = consolidated.project->patterns.at(clip.patternId).notes;
        require(!clip.loop && std::ranges::count_if(notes, [](const auto& entry) { return entry.second.pitch == 72; }) == 4,
            "MIDI consolidation lost the edited notes from one or more cycles");
        require(controller_->execute(project::Undo {}) && *controller_->snapshot().project == *beforeConsolidation.project
            && controller_->execute(project::Redo {}) && *controller_->snapshot().project == *consolidated.project,
            "MIDI consolidation did not round-trip through Undo/Redo");

        settings_.endSeconds = project::projectEndSeconds(*controller_->snapshot().project);
        controller_->save();
        phase_ = Phase::productionSaved;
    }

    void exportRulerRange()
    {
        auto panel = createRenderPanel(*controller_);
        juce::TextEditor* parent = nullptr;
        juce::TextButton* exportButton = nullptr;
        for (auto* child : panel->getChildren()) {
            if (child->getTitle() == juce::String::fromUTF8("렌더 출력 부모 폴더 경로"))
                parent = dynamic_cast<juce::TextEditor*>(child);
            if (auto* button = dynamic_cast<juce::TextButton*>(child);
                button && button->getButtonText() == juce::String::fromUTF8("WAV 내보내기"))
                exportButton = button;
        }
        require(parent && exportButton && exportButton->isEnabled() && exportButton->onClick,
            "Render panel is missing the mix export action");

        Timeline timeline(*controller_);
        timeline.refresh(1100, 450);
        const auto pointAt = [&](double seconds) {
            return juce::Point<float> { Timeline::headerWidth + static_cast<float>(timeline.zoom() * seconds), 8.0f };
        };
        const auto event = [&](juce::Point<float> position, juce::Point<float> down) {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline,
                now, down, now, 1, position != down);
        };

        const auto begin = pointAt(0.75), end = pointAt(1.5);
        timeline.mouseDown(event(begin, begin));
        timeline.mouseUp(event(begin, begin));
        require(!controller_->playbackLoop() && std::abs(controller_->positionSeconds() - 0.75) < 0.001,
            "Clicking the upper ruler did not seek without selecting a range");

        const auto source = controller_->snapshot();
        timeline.mouseDown(event(end, end));
        timeline.mouseDrag(event(begin, end));
        timeline.mouseUp(event(begin, end));
        require(controller_->playbackLoop() == PlaybackLoop { { 1440 }, { 2400 }, true }
            && controller_->snapshot().revision == source.revision, "Dragging the upper ruler did not select the range");

        parent->setText(output_.getFullPathName());
        exportButton->onClick();
        require(controller_->rendering(), "The ruler range did not reach the render worker");
        phase_ = Phase::rulerRangeRendered;
    }

    void trySaveAs()
    {
        const auto source = controller_->snapshot();
        const auto track = source.project->audioClips.begin()->second.trackId;
        require(controller_->renameTrack(track, "Edited copy", source), "Cannot make the unsaved change before Save As");
        require(controller_->setPlaybackLoop({ 480 }, { 1440 }, true), "Cannot prepare the loop before Save As");
        require(blocked_.createDirectory().wasOk()
            && blocked_.getChildFile("keep.txt").replaceWithText("existing"), "Cannot prepare the existing destination");
        controller_->saveAs(blocked_);
        phase_ = Phase::rejectedSaveAs;
    }

    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() - start_ < 55000, "Song workflow timed out: " + controller_->status().toStdString());
            if (controller_->busy() || controller_->recoveryWriting()) return;

            require(!controller_->audioDeviceOpen(), "Offline song editing or render opened a physical audio device");
            switch (phase_) {
            case Phase::audio:
                arrangeAudio();
                break;
            case Phase::midi:
                loadInstrument();
                break;
            case Phase::instrument:
                exportPreset();
                break;
            case Phase::presetSaved: {
                const auto preset = stored(storage::readPluginPreset(storage::filePath(presetFile_)));
                require(!preset.bytes.empty() && std::abs(preset.parameters.at(presetParameter_) - originalGain_) < 0.001,
                    "VST3 preset did not capture the original state bytes and gain");
                auto wrong = preset;
                wrong.identifier = "another-vst3";
                (void)stored(storage::writePluginPreset(storage::filePath(wrongPreset_), wrong));
                controller_->setPluginParameter(presetPlugin_, presetParameter_, editedGain_, controller_->snapshot());
                phase_ = Phase::presetEdited;
                break;
            }
            case Phase::presetEdited: {
                const auto source = controller_->snapshot();
                const auto& controls = source.project->plugins.at(presetPlugin_).parameterSettings();
                const auto edited = controls.find(presetParameter_);
                if (edited == controls.end() || std::abs(edited->second - editedGain_) >= 0.001) return;

                controller_->applyPluginPreset(presetPlugin_, presetFile_, source);
                phase_ = Phase::presetApplied;
                break;
            }
            case Phase::presetApplied: {
                const auto check = [&](double gain) {
                    const auto actual = controller_->pluginParameterValue(presetPlugin_, presetParameter_);
                    return actual && std::abs(*actual - gain) < 0.001;
                };
                require(check(originalGain_) && controller_->snapshot().project->plugins.at(presetPlugin_).stateHash,
                    "Applying the preset did not replace the runtime state");
                require(controller_->execute(project::Undo {}) && check(editedGain_), "Preset Undo did not restore the live gain");
                require(controller_->execute(project::Redo {}) && check(originalGain_), "Preset Redo did not restore the applied gain");
                presetApplied_ = controller_->snapshot().project;
                controller_->applyPluginPreset(presetPlugin_, wrongPreset_, controller_->snapshot());
                phase_ = Phase::wrongPresetRejected;
                break;
            }
            case Phase::wrongPresetRejected:
                require(controller_->snapshot().project == presetApplied_, "A preset from a different VST3 changed the project");
                saveSong();
                break;
            case Phase::saveAndRender: {
                require(!controller_->dirty() && controller_->storedDocumentHash().has_value(),
                    "Song save failed: " + controller_->status().toStdString());
                saved_ = stored(storage::ProjectStore(song_.getFullPathName().toStdString()).load());
                require(controller_->folder() == song_ && saved_.project.id == firstProjectId_
                    && controller_->canUndo() && !draft_.getChildFile("project.json").exists(),
                    "First Save did not adopt the chosen folder");
                const bool changingMeter = meterIndex_ == meters.size();
                const auto [numerator, denominator] = changingMeter ? meters.front() : meters[meterIndex_];
                const auto& meter = saved_.project.timeSignatures.front();
                const auto meterName = changingMeter ? std::string("4/4 to 7/8")
                    : std::to_string(numerator) + "/" + std::to_string(denominator);
                require(meter.numerator == numerator && meter.denominator == denominator, "Save lost the " + meterName + " meter");
                if (changingMeter)
                    require(saved_.project.timeSignatures.size() == 2 && saved_.project.timeSignatures.back().numerator == 7
                        && saved_.project.timeSignatures.back().denominator == 8 && saved_.project.tempoMap.size() == 3,
                        "Save lost the time map changes");
                require(saved_.project.plugins.size() == 1 && saved_.project.plugins.begin()->second.stateHash.has_value(),
                    "Save did not include the instrument state");
                const auto folder = controller_->lastRenderFolder();
                require(folder.isDirectory() && folder != lastVerifiedFolder_,
                    "Song render failed at " + meterName + ": " + controller_->renderStatus().toStdString());
                const auto verified = render::verifyPackage(folder);
                require(verified.sourceDocumentHash == saved_.documentHash && verified.source == saved_.project
                    && verified.plan.frames == (changingMeter ? 228000 : 144000) && verified.plan.settings.stems == settings_.stems,
                    "Rendered song provenance differs from the saved song");
                verifyWavs(folder, static_cast<int>(verified.plan.frames));
                const auto unchanged = stored(storage::ProjectStore(song_.getFullPathName().toStdString()).load());
                require(unchanged.documentHash == saved_.documentHash, "Render modified the saved project");

                lastVerifiedFolder_ = folder;
                if (!changingMeter) {
                    if (++meterIndex_ < meters.size()) renderSong();
                    else renderTimeMap();
                    break;
                }

                controller_->open(song_);
                phase_ = Phase::finalReopen;
                break;
            }
            case Phase::finalReopen:
                require(*controller_->snapshot().project == saved_.project && !controller_->dirty() && !controller_->canUndo(),
                    "Reopen lost the arrangement or retained stale Undo");
                saveProductionSong();
                break;
            case Phase::productionSaved:
                saved_ = stored(storage::ProjectStore(song_.getFullPathName().toStdString()).load());
                require(!controller_->dirty() && *controller_->snapshot().project == saved_.project, "Production song did not save");
                controller_->open(song_);
                phase_ = Phase::productionReopened;
                break;
            case Phase::productionReopened:
                require(!controller_->dirty() && *controller_->snapshot().project == saved_.project,
                    "Reopening lost sample timing or consolidated MIDI");
                controller_->exportAudio(settings_, output_);
                phase_ = Phase::productionRendered;
                break;
            case Phase::productionRendered: {
                const auto folder = controller_->lastRenderFolder();
                require(folder.isDirectory() && folder != lastVerifiedFolder_,
                    "Reopened production song did not export: " + controller_->renderStatus().toStdString());
                const auto verified = render::verifyPackage(folder);
                require(verified.sourceDocumentHash == saved_.documentHash && verified.source == saved_.project,
                    "WAV does not match the reopened song");
                const auto wav = readWav(folder.getChildFile("mix.wav"), static_cast<int>(verified.plan.frames));
                require(wav.getRMSLevel(0, 5000, 10000) > 0.02f, "The reopened production WAV is silent");
                lastVerifiedFolder_ = folder;
                exportRulerRange();
                break;
            }
            case Phase::rulerRangeRendered: {
                const auto folder = controller_->lastRenderFolder();
                require(folder.isDirectory() && folder != lastVerifiedFolder_,
                    "Exporting the ruler range failed: " + controller_->renderStatus().toStdString());
                const auto range = render::verifyPackage(folder);
                require(range.sourceDocumentHash == saved_.documentHash
                    && range.plan.settings.beginSeconds == 0.75 && range.plan.settings.endSeconds == 1.5
                    && range.plan.firstFrame == 36000 && range.plan.frames == 36000,
                    "The exported WAV did not match the ruler range across the tempo change");
                (void)readWav(folder.getChildFile("mix.wav"), 36000);
                trySaveAs();
                break;
            }
            case Phase::rejectedSaveAs: {
                const auto original = stored(storage::ProjectStore(storage::filePath(song_)).load());
                require(controller_->folder() == song_ && original.documentHash == saved_.documentHash && controller_->dirty()
                    && !blocked_.getChildFile("project.json").exists() && blocked_.getChildFile("keep.txt").loadFileAsString() == "existing",
                    "A conflicting Save As changed the original or cleared its edits");
                controller_->saveAs(copy_);
                phase_ = Phase::savedCopy;
                break;
            }
            case Phase::savedCopy: {
                const auto copy = stored(storage::ProjectStore(storage::filePath(copy_)).load());
                const auto original = stored(storage::ProjectStore(storage::filePath(song_)).load());
                const auto loop = controller_->playbackLoop();
                require(controller_->folder() == copy_ && !controller_->dirty() && copy.project.name == copy_.getFileName().toStdString()
                    && copy.project.id != original.project.id && original.documentHash == saved_.documentHash,
                    "Save As did not adopt an independent project or changed the original");
                const auto track = copy.project.audioClips.begin()->second.trackId;
                require(copy.project.tracks.at(track).name == "Edited copy" && !copy.project.assets.empty()
                    && !copy.project.plugins.empty() && copy.project.plugins.at(presetPlugin_).stateHash.has_value(),
                    "Save As lost a live edit, audio or plugin state");
                require(loop && loop->begin.value == 480 && loop->end.value == 1440 && loop->enabled,
                    "Save As lost the active loop");
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->id == copy.project.id
                    && controller_->snapshot().project->name == copy.project.name
                    && controller_->snapshot().project->tracks.at(track).name != "Edited copy"
                    && controller_->execute(project::Redo {}) && controller_->snapshot().project->tracks.at(track).name == "Edited copy",
                    "Save As did not preserve Undo and Redo under the new name");
                require(controller_->renameTrack(track, "Saved in copy", controller_->snapshot()), "Cannot edit the new project");
                controller_->requestSave();
                phase_ = Phase::updatedCopy;
                break;
            }
            case Phase::updatedCopy: {
                const auto copy = stored(storage::ProjectStore(storage::filePath(copy_)).load());
                const auto original = stored(storage::ProjectStore(storage::filePath(song_)).load());
                const auto track = copy.project.audioClips.begin()->second.trackId;
                require(!controller_->dirty() && copy.project.tracks.at(track).name == "Saved in copy"
                    && original.documentHash == saved_.documentHash, "Ordinary Save updated the wrong folder after Save As");
                stopTimer();
                completion_(true, "Song save, reopen, Save As with audio and VST3, and selected ruler range export passed");
                break;
            }
            }
        } catch (const std::exception& error) {
            stopTimer();
            completion_(false, juce::String::fromUTF8(error.what()));
        }
    }

    std::function<void(bool, juce::String)> completion_;
    const juce::File root_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-song-" + juce::Uuid().toString());
    const juce::File draft_ = root_.getChildFile("draft"), song_ = root_.getChildFile("song"), output_ = root_.getChildFile("exports"),
        copy_ = root_.getChildFile(juce::String::fromUTF8("다른 이름의 곡")), blocked_ = root_.getChildFile("existing");
    std::unique_ptr<DesktopController> controller_;
    project::Id audioTrack_, midiTrack_, presetPlugin_, presetParameter_, firstProjectId_;
    const juce::File presetFile_ = root_.getChildFile("original.ayotbi-preset"), wrongPreset_ = root_.getChildFile("wrong.ayotbi-preset");
    std::shared_ptr<const project::Project> presetApplied_;
    double originalGain_ = 0.0;
    static constexpr float editedGain_ = 0.7f;
    storage::StoredProject saved_;
    project::RenderSettings settings_;
    juce::File lastVerifiedFolder_;
    std::size_t meterIndex_ = 0;
    bool firstSaveLocationRequested_ = false;
    Phase phase_ = Phase::audio;
    const double start_ = juce::Time::getMillisecondCounterHiRes();
};

}

std::unique_ptr<juce::Timer> startSongWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(std::move(completion));
}

}
