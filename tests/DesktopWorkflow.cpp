#include "DesktopWorkflow.h"
#include "MissingPluginFixture.h"
#include "desktop/DesktopController.h"
#include "desktop/AudioClipPeak.h"
#include "desktop/BrowserPanel.h"
#include "desktop/ClipDetail.h"
#include "desktop/MidiFileExchange.h"
#include "desktop/Timeline.h"
#include "desktop/PianoRoll.h"
#include "desktop/AutomationCurveView.h"
#include "desktop/SampleMetadata.h"
#include "desktop/SamplePreview.h"
#include "desktop/TakeLanes.h"
#include "desktop/TakePanel.h"
#include "desktop/ShortcutSettings.h"
#include "desktop/WorkspaceLayouts.h"
#include <juce_audio_utils/juce_audio_utils.h>

#include <cmath>

namespace ayotbi::desktop::testing {
namespace {

void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }

class Workflow final : public juce::Timer {
public:
    explicit Workflow(std::function<void(bool, juce::String)> completion)
        : folder_(fixture_.folder),
          controller_(folder_.getChildFile("song")), completion_(std::move(completion))
    {
        formats_.registerBasicFormats();
        controller_.createDemo();
        startTimerHz(50);
    }
    ~Workflow() override { stopTimer(); }

private:
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounter() - started_ < 20000, "Desktop workflow exceeded 20 seconds");
            if (controller_.busy()) return;
            require(!controller_.audioDeviceOpen(), "Editing opened an audio device without a Play request");
            const auto current = controller_.snapshot();
            switch (phase_) {
                case 0: {
                    if (current.project->tracks.size() != 2 || current.project->assets.size() != 2)
                        throw std::runtime_error("Demo import failed: " + controller_.status().toStdString());
                    std::set<int> sampleRates;
                    for (const auto& [hash, asset] : current.project->assets) { (void)hash; sampleRates.insert(asset.sampleRateHz); }
                    require(sampleRates == std::set<int> { 44100, 48000 }, "Original sample rates were not preserved");
                    controller_.seek(3.25);
                    require(std::abs(controller_.positionSeconds() - 3.25) < 0.001, "Seek position did not reach the engine");
                    require(controller_.execute(project::Undo {}) && controller_.snapshot().project->tracks.empty(), "Import Undo is not atomic");
                    require(controller_.execute(project::Redo {}) && controller_.snapshot().project->tracks.size() == 2, "Import Redo lost tracks");
                    verifyGestures();
                    verifyMidiClipGestures();
                    verifyRegionDrop();
                    verifyMidiGestures();
                    verifyMidiClipTrimSplit();
                    verifyMidiFileExchange();
                    verifyClipSelection();
                    verifyLinkedTrackEditing();
                    verifyTakeLaneSwipe();
                    verifyProjectStart();
                    verifyPlaybackLoop();
                    verifyMixerControls();
                    verifyRoutingControls();
                    verifyAutomationControls();
                    verifySampleLibrary();
                    verifyShortcuts();
                    verifyWorkspaceLayouts();
                    {
                        const auto status = controller_.pluginLatencyStatus();
                        require(std::holds_alternative<PluginLatencyStatus>(status) && std::get<PluginLatencyStatus>(status).plugins.empty()
                            && std::get<PluginLatencyStatus>(status).paths.masterSamples == 0 && !controller_.audioDeviceOpen(), "Latency diagnostics opened a device or invented plugin delay");
                        const auto source = controller_.snapshot();
                        require(!controller_.setPluginBypassed("absent", true, source) && controller_.snapshot().project == source.project, "Missing bypass target changed the project");
                    }
                    const auto audio = controller_.audioFile(current.project->assets.begin()->first);
                    storage::ProjectStore other(folder_.getChildFile("cancelled").getFullPathName().toStdString());
                    const auto cancelled = importAudio(audio, folder_.getChildFile("scratch"), other, [] { return true; });
                    require(std::holds_alternative<storage::StoreError>(cancelled), "Cancelled import published audio");
                    require(!folder_.getChildFile("cancelled/assets").exists(), "Cancelled import published an asset directory");
                    const auto invalid = importAudio(folder_.getChildFile("absent.wav"), folder_.getChildFile("scratch"), other);
                    require(std::holds_alternative<storage::StoreError>(invalid), "Missing source was accepted");
                    require(!folder_.getChildFile("scratch").findChildFiles(juce::File::findFiles, false, "*.wav").size(), "Import left an incomplete temporary WAV");
                    controller_.save();
                    const auto pending = controller_.snapshot();
                    auto track = pending.project->tracks.begin()->second;
                    track.name = "Edit during save";
                    require(controller_.execute(project::Apply { { project::Put<project::Track> { pending.project->tracks.begin()->first, track, project::PutMode::replace } } }), "Edit during save failed");
                    ++phase_;
                    break;
                }
                case 1:
                    require(controller_.dirty(), "Earlier save marked a newer edit clean");
                    controller_.save(); ++phase_; break;
                case 2:
                    require(!controller_.dirty(), "Completed save left the same revision dirty");
                    generation_ = current.generation;
                    controller_.open(folder_.getChildFile("missing")); ++phase_; break;
                case 3:
                    require(current.generation == generation_ && current.project->tracks.size() == 2, "Failed open replaced the active song");
                    controller_.open(folder_.getChildFile("song")); ++phase_; break;
                case 4: {
                    require(current.generation != generation_ && current.project->tracks.size() == 2, "Stored project did not reopen");
                    require(!controller_.canUndo() && !controller_.dirty(), "Reopen carried history or dirty state");
                    generation_ = current.generation;
                    controller_.open(folder_.getChildFile("song"));
                    auto track = current.project->tracks.begin()->second;
                    track.name = "Edit during open";
                    require(controller_.execute(project::Apply { { project::Put<project::Track> { current.project->tracks.begin()->first, track, project::PutMode::replace } } }), "Edit during open failed");
                    ++phase_;
                    break;
                }
                case 5:
                    require(current.generation == generation_ && controller_.dirty(), "Stale open replaced an edit made during loading");
                    require(current.project->tracks.begin()->second.name == "Edit during open", "Stale open lost a track edit");
                    controller_.save(); ++phase_; break;
                case 6: {
                    require(!controller_.dirty(), "Final edited project was not saved");
                    thumbnail_ = std::make_unique<juce::AudioThumbnail>(512, formats_, cache_);
                    thumbnail_->setSource(new juce::FileInputSource(controller_.audioFile(current.project->assets.begin()->first)));
                    ++phase_;
                    break;
                }
                case 7: {
                    if (!thumbnail_->isFullyLoaded()) return;
                    require(thumbnail_->getApproximatePeak() > 0.01f, "Waveform worker did not read the imported asset");

                    beforeDrop_ = current;
                    Timeline timeline(controller_);
                    timeline.refresh(1100, 450);
                    const juce::Point<int> point { Timeline::headerWidth + juce::roundToInt(timeline.zoom()), timeline.trackTop(1) + 8 };
                    auto placement = timeline.importPlacement(point);
                    require(placement && placement->track == current.project->trackOrder.at(1) && placement->position.value == 1920,
                        "Browser drop preview did not identify the target track and beat");
                    const auto file = controller_.audioFile(current.project->assets.begin()->first);
                    juce::DragAndDropTarget::SourceDetails drag(BrowserPanel::dragPrefix + file.getFullPathName(), nullptr, point);
                    timeline.itemDragEnter(drag);
                    timeline.itemDropped(drag);
                    require(controller_.busy(), "Browser drop did not start importing the selected sample");
                    ++phase_; break;
                }
                case 8: {
                    const auto imported = std::ranges::find_if(current.project->audioClips, [&](const auto& entry) {
                        return !beforeDrop_.project->audioClips.contains(entry.first);
                    });
                    require(imported != current.project->audioClips.end() && imported->second.trackId == beforeDrop_.project->trackOrder.at(1)
                        && imported->second.assetHash == beforeDrop_.project->assets.begin()->first && imported->second.position.value == 1920,
                        "Dropped sample, destination track or snapped beat differs from the preview");
                    require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *beforeDrop_.project,
                        "Undo did not restore the project before sample placement");
                    controller_.save();
                    ++phase_;
                    break;
                }
                case 9: {
                    require(!controller_.dirty(), "Cannot save after the sample drop test");
                    verifyAudioClipPeak();
                    beforeNormalize_ = current;
                    const auto& [id, clip] = *current.project->audioClips.begin();
                    const auto peak = analyzeAudioClipPeak(controller_.audioFile(clip.assetHash), clip,
                        current.project->assets.at(clip.assetHash), {});
                    normalizationGain_ = -12.0 - 20.0 * std::log10(std::get<double>(peak));
                    controller_.normalizeAudioClipPeak(id, -12.0);
                    require(controller_.busy(), "Peak normalization did not queue file analysis");
                    ++phase_;
                    break;
                }
                case 10: {
                    const auto& clip = current.project->audioClips.begin()->second;
                    auto expected = *beforeNormalize_.project;
                    expected.audioClips.begin()->second.gainDb = normalizationGain_;
                    require(std::abs(clip.gainDb - normalizationGain_) < 0.0001 && *current.project == expected,
                        "Peak normalization changed anything other than the clip gain or missed the target");
                    require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *beforeNormalize_.project,
                        "Undo did not restore the original clip after normalization");
                    controller_.save();
                    ++phase_;
                    break;
                }
                case 11: {

                    foreignSong_ = saveMissingPluginSong(folder_.getChildFile("shared-song"));
                    controller_.onMissingPlugins = [this](const auto& song, const auto& report) {
                        missingReported_ = song == foreignSong_.project && report.ownerByInstance.at("voice-compressor") == "vocal"
                            && report.signalsByTrack.contains("return") && !report.signalsByTrack.contains("keys")
                            && report.masterSignal.contains("voice-compressor");
                    };
                    controller_.open(folder_.getChildFile("shared-song"));
                    ++phase_;
                    break;
                }
                case 12: {
                    const auto read = storage::ProjectStore(storage::filePath(folder_.getChildFile("shared-song"))).load();
                    const auto* stored = std::get_if<storage::StoredProject>(&read);
                    require(missingReported_ && *current.project == foreignSong_.project && !controller_.editingLocked() && stored && stored->project == foreignSong_.project
                        && stored->documentHash == foreignSong_.documentHash, "Could not open missing-plugin project without changing its saved state");
                    stopTimer();
                    completion_(true, "Audio editing, project recovery, waveform, sample drop and missing VST3 impact passed");
                    ++phase_;
                    break;
                }
                default: break;
            }
        } catch (const std::exception& error) {
            stopTimer(); completion_(false, error.what());
        }
    }

    void verifyAudioClipPeak()
    {
        const auto file = folder_.getChildFile("clip-peak.wav");
        juce::WavAudioFormat wav;
        auto output = file.createOutputStream();
        require(output != nullptr, "Cannot open peak fixture");
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(output.release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot write peak fixture");
        juce::AudioBuffer<float> buffer(2, 8);
        buffer.clear();
        buffer.setSample(0, 0, 0.9f);
        buffer.setSample(1, 2, -0.7f);
        buffer.setSample(0, 4, 0.2f);
        buffer.setSample(1, 5, -0.4f);
        require(writer->writeFromAudioSampleBuffer(buffer, 0, 8) && writer->flush(), "Cannot complete peak fixture");
        writer.reset();

        const project::AudioAsset asset { 48000, 2, { 8 } };
        project::AudioClip clip { "audio", {}, {}, { 2 }, { 4 } };
        const auto readPeak = [&] { return analyzeAudioClipPeak(file, clip, asset, {}); };
        require(std::abs(std::get<double>(readPeak()) - 0.7) < 0.00001, "Trimmed peak included hidden source or lost a channel");
        clip.loop = project::ClipLoop<project::Samples> { { 2 }, { 2 } };
        require(std::abs(std::get<double>(readPeak()) - 0.4) < 0.00001, "Partial loop included an unplayed sample");
        clip.loop->length = { 3 };
        require(std::abs(std::get<double>(readPeak()) - 0.7) < 0.00001, "Wrapped loop did not include the start of its source window");
        require(std::holds_alternative<storage::StoreError>(analyzeAudioClipPeak(file, clip, asset, [] { return true; })),
            "Cancelled normalization returned a peak");
        clip = project::AudioClip { "audio", {}, {}, { 6 }, { 2 } };
        require(std::get<storage::StoreError>(readPeak()).code == "audio_peak_silent", "Silent window returned a usable peak");
    }

    void verifyAutomationControls()
    {
        const auto original = controller_.snapshot(); const auto track = original.project->trackOrder.front();
        require(!controller_.startAutomationRecording({ project::AutomationTarget::trackPan, track, {} }, 0), "Automation recording started without playback");
        require(controller_.editAutomation(project::CreateAutomationLane { "gesture-auto", { project::AutomationTarget::trackPan, track, {} } }, original), "Automation lane creation failed");
        require(controller_.editAutomation(project::PutAutomationPoint { "gesture-auto", "gesture-point", { { 960 }, 0.5 }, project::PutMode::create }, controller_.snapshot()), "Automation point creation failed");
        const auto baseline = controller_.snapshot(); AutomationCurveView view(controller_); view.setLane("gesture-auto");
        const auto event = [&](float x, float y) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y }, juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0,
                &view, &view, juce::Time::getCurrentTime(), { x, y }, juce::Time::getCurrentTime(), 1, false);
        };
        const auto centre = view.pointBounds("gesture-point").getCentre(); view.mouseDown(event(centre.x, centre.y));
        for (int step = 1; step <= 10; ++step) view.mouseDrag(event(centre.x + 11.5f * static_cast<float>(step), centre.y + 4.8f * static_cast<float>(step)));
        require(controller_.snapshot().revision == baseline.revision, "Automation drag preview changed model"); view.mouseUp(event(centre.x + 115, centre.y + 48));
        const auto moved = controller_.snapshot(); const auto point = moved.project->automation.at("gesture-auto").points.at("gesture-point");
        require(moved.revision == baseline.revision + 1 && point.position.value == 2880 && std::abs(point.value) < 0.00001, "Automation drag did not publish one edit with correct units");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *baseline.project, "Automation drag Undo lost ID"); view.synchronize();
        view.mouseDown(event(centre.x, centre.y)); view.mouseDrag(event(centre.x + 115, centre.y + 48));
        require(view.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)), "Automation Esc did not cancel preview"); view.mouseUp(event(centre.x + 115, centre.y + 48));
        require(*controller_.snapshot().project == *baseline.project, "Automation Esc changed model");
        view.mouseDown(event(centre.x, centre.y)); view.mouseDrag(event(centre.x + 115, centre.y + 48));
        require(controller_.editMixer(track, { -3, 0, false, false }, controller_.snapshot()), "External edit during automation gesture failed");
        const auto concurrent = controller_.snapshot(); view.mouseUp(event(centre.x + 115, centre.y + 48));
        require(controller_.snapshot().project == concurrent.project, "Stale automation gesture overwrote a concurrent edit");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *baseline.project, "Concurrent edit Undo differs"); view.synchronize();
        view.selectPoint("gesture-point"); require(view.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)), "Automation Delete not handled");
        require(controller_.snapshot().project->automation.at("gesture-auto").points.empty(), "Automation Delete did not remove selected point");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *baseline.project, "Automation point delete Undo differs"); view.synchronize();
        view.setTimelineScale(90);
        const auto expectedX = project::secondsAtTicks(*baseline.project, { 960 }) * 90;
        require(std::abs(view.pointBounds("gesture-point").getCentreX() - expectedX) < 0.01,
            "Automation point did not follow the Arrangement time scale");
        view.setTimelineScale(180);
        require(std::abs(view.pointBounds("gesture-point").getCentreX() - expectedX * 2) < 0.01,
            "Automation point did not follow Arrangement zoom");
        const project::Ticks laterPosition { baseline.project->ticksPerQuarter * 4 };
        const auto laterX = project::secondsAtTicks(*baseline.project, laterPosition) * 180;
        view.mouseDoubleClick(event(static_cast<float>(laterX), 170));
        const auto& points = controller_.snapshot().project->automation.at("gesture-auto").points;
        require(points.size() == 2 && points.at(view.selectedPoint()).position == laterPosition,
            "Arrangement automation double-click did not use the shared time scale");
        require(controller_.execute(project::Undo {}) && controller_.execute(project::Undo {}) && controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project, "Automation controller did not restore initial state");
    }

    void verifyRoutingControls()
    {
        const auto original = controller_.snapshot(); const auto source = original.project->trackOrder.front();
        require(controller_.editRouting(project::CreateBus { "controller-bus", "controller-bus-out", "Bus" }, original), "Controller bus creation failed");
        const auto created = controller_.snapshot();
        require(created.project->tracks.size() == 3 && !controller_.audioDeviceOpen(), "Routing edit opened a device or did not create bus");
        require(!controller_.editRouting(project::RemoveTrack { "controller-bus" }, original), "Stale routing operation accepted");
        require(controller_.snapshot().project == created.project, "Stale routing changed the project");
        project::Id output;
        for (const auto& [id, route] : created.project->routes) if (route.sourceTrackId == source && route.kind == project::RouteKind::output) output = id;
        auto route = created.project->routes.at(output); route.destinationTrackId = "controller-bus"; route.gainDb = -6;
        require(controller_.editRouting(project::SetRoute { output, route }, created), "Controller output edit failed");
        require(!controller_.editRouting(project::SetRoute { "controller-bus-out", { "controller-bus", "controller-bus" } }, controller_.snapshot()), "Controller accepted a cycle");
        require(controller_.status().contains(juce::String::fromUTF8("순환")), "Cycle feedback is missing");
        require(controller_.editRouting(project::RemoveTrack { "controller-bus" }, controller_.snapshot()), "Controller bus deletion failed");
        require(!controller_.snapshot().project->routes.at(output).destinationTrackId && controller_.snapshot().project->routes.at(output).gainDb == -6, "Bus deletion lost route identity/gain");
        require(controller_.execute(project::Undo {}) && controller_.snapshot().project->routes.at(output).destinationTrackId == "controller-bus", "Controller delete Undo did not reconnect output");
        require(controller_.execute(project::Undo {}) && controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project, "Routing controller Undo did not restore initial state");
    }

    void verifyMixerControls()
    {
        const auto original = controller_.snapshot(); const auto id = original.project->trackOrder.front();
        const auto position = controller_.positionSeconds();
        for (int index = 1; index <= 5; ++index)
            require(controller_.editMixer(id, { -static_cast<double>(index), 0.003, false, false }, controller_.snapshot(), "mixer-gesture"), "Controller mixer gesture failed");
        require(controller_.snapshot().project->tracks.at(id).gainDb == -5 && controller_.snapshot().project->tracks.at(id).pan == 0.003,
            "Mixer controller lost the final gain or exact pan value");
        require(std::abs(controller_.positionSeconds() - position) < 0.001 && !controller_.audioDeviceOpen(), "Mixer editing moved transport or opened a device");
        const auto beforeStale = controller_.snapshot();
        require(!controller_.editMixer(id, { -9, 0, false, false }, original), "Stale controller mixer request was accepted");
        require(!controller_.editMixer(id, { 6.01, 0, false, false }, beforeStale), "Out-of-range mixer gain accepted");
        require(controller_.snapshot().project == beforeStale.project && controller_.snapshot().revision == beforeStale.revision, "Rejected mixer control changed the project");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project, "One controller Undo did not restore the whole mixer gesture");
        require(controller_.editMasterGain(-3, controller_.snapshot(), "master-gesture")
            && controller_.editMasterGain(-6, controller_.snapshot(), "master-gesture"), "Controller master gesture failed");
        require(controller_.snapshot().project->masterGainDb == -6 && controller_.snapshot().project->tracks == original.project->tracks, "Master gesture changed a track");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project, "Master gesture Undo differs");
    }

    void verifyMidiGestures()
    {
        const auto baseline = controller_.snapshot();
        controller_.addMidiTrack();
        const auto track = controller_.snapshot().project->trackOrder.back();
        require(controller_.editMidi(project::CreateMidiClip { "gesture-midi", "gesture-pattern", track, {}, { 3840 } }, controller_.snapshot()), "MIDI gesture clip creation failed");
        PianoRoll roll(controller_); roll.setClip("gesture-midi");
        const auto event = [&](float x, float y) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &roll, &roll,
                juce::Time::getCurrentTime(), { x, y }, juce::Time::getCurrentTime(), 1, false);
        };
        const auto pitchY = [](int pitch) { return static_cast<float>(PianoRoll::rulerHeight + (127 - pitch) * PianoRoll::rowHeight + 8); };
        roll.mouseDoubleClick(event(76, pitchY(60)));
        const auto one = controller_.snapshot();
        require(one.project->patterns.at("gesture-pattern").notes.size() == 1, "Double click did not create a MIDI note");
        const auto id = one.project->patterns.at("gesture-pattern").notes.begin()->first;
        const auto original = one.project->patterns.at("gesture-pattern").notes.at(id);
        require(original.position.value == 240 && original.pitch == 60 && original.length.value == 240, "Double click ignored MIDI grid/pitch");
        auto area = roll.noteBounds(id);
        roll.mouseDown(event(area.getX() + 2, area.getCentreY()));
        for (int step = 1; step <= 10; ++step) roll.mouseDrag(event(area.getX() + 2 + static_cast<float>(step) * 4.8f, area.getCentreY() - 32));
        require(controller_.snapshot().revision == one.revision, "MIDI drag preview changed the model");
        roll.mouseUp(event(area.getX() + 50, area.getCentreY() - 32));
        require(controller_.snapshot().revision == one.revision + 1, "MIDI drag did not publish one revision");
        const auto moved = controller_.snapshot().project->patterns.at("gesture-pattern").notes.at(id);
        require(moved.position.value == 1200 && moved.pitch == 62, "MIDI move did not preserve tick/pitch units");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *one.project, "MIDI move Undo differs");
        roll.refresh(); area = roll.noteBounds(id);
        roll.mouseDown(event(area.getRight() - 2, area.getCentreY()));
        roll.mouseDrag(event(area.getRight() + 46, area.getCentreY())); roll.mouseUp(event(area.getRight() + 46, area.getCentreY()));
        require(controller_.snapshot().project->patterns.at("gesture-pattern").notes.at(id).length.value == 1200, "MIDI right edge did not resize the note");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *one.project, "MIDI resize Undo differs");
        roll.refresh(); area = roll.noteBounds(id);
        roll.mouseDown(event(area.getX() + 2, area.getCentreY())); roll.mouseDrag(event(area.getX() + 50, area.getCentreY()));
        require(roll.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)), "Escape did not cancel MIDI preview");
        roll.mouseUp(event(area.getX() + 50, area.getCentreY()));
        require(*controller_.snapshot().project == *one.project, "Cancelled MIDI preview changed notes");
        roll.mouseDoubleClick(event(160, pitchY(64)));
        const auto two = controller_.snapshot();
        require(two.project->patterns.at("gesture-pattern").notes.size() == 2, "Second note missing");
        roll.selectAll(); area = roll.noteBounds(id);
        roll.mouseDown(event(area.getX() + 2, area.getCentreY())); roll.mouseDrag(event(area.getX() + 26, area.getCentreY() - 16));
        roll.mouseUp(event(area.getX() + 26, area.getCentreY() - 16));
        for (const auto& [noteId, note] : controller_.snapshot().project->patterns.at("gesture-pattern").notes) {
            const auto& before = two.project->patterns.at("gesture-pattern").notes.at(noteId);
            require(note.position.value == before.position.value + 480 && note.pitch == before.pitch + 1, "Group MIDI movement changed relative notes");
        }
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *two.project, "Group MIDI Undo differs");
        roll.refresh(); area = roll.noteBounds(id);
        roll.mouseDown(event(area.getX() + 2, area.getCentreY())); roll.mouseDrag(event(area.getX() + 50, area.getCentreY()));
        const auto beforeConcurrent = controller_.snapshot();
        auto changedTrack = beforeConcurrent.project->tracks.at(track); changedTrack.name = "Changed during MIDI gesture";
        require(controller_.execute(project::Apply { { project::Put<project::Track> { track, changedTrack, project::PutMode::replace } } }), "Concurrent MIDI edit failed");
        roll.mouseUp(event(area.getX() + 50, area.getCentreY()));
        require(controller_.snapshot().revision == beforeConcurrent.revision + 1
            && controller_.snapshot().project->patterns == two.project->patterns, "Stale MIDI gesture overwrote a newer revision");
        require(controller_.execute(project::Undo {}), "Concurrent edit Undo failed");
        roll.selectAll(); roll.deleteSelected();
        require(controller_.snapshot().project->patterns.at("gesture-pattern").notes.empty(), "MIDI selection delete failed");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *two.project, "MIDI delete Undo differs");
        require(controller_.editMidi(project::CreateMidiClip { "comparison-midi", "comparison-pattern", track, {}, { 960 } },
            controller_.snapshot()), "Comparison MIDI clip creation failed");
        require(controller_.editMidi(project::AddMidiNote { "comparison-midi", "comparison-note", { { 240 }, { 480 }, 65, 90 } },
            controller_.snapshot()), "Comparison MIDI note creation failed");
        require(controller_.editMidi(project::MoveMidiClip { "gesture-midi", track, { 960 } }, controller_.snapshot()),
            "Moving active MIDI clip failed");
        const auto comparison = controller_.snapshot();
        roll.setComparisonClips({ "gesture-midi", "comparison-midi" });
        require(roll.noteBounds(id).getX() == 124.0f, "MIDI comparison did not use arrangement positions");
        roll.mouseDoubleClick(event(76, pitchY(65)));
        require(controller_.snapshot().revision == comparison.revision, "Click on comparison note edited the active pattern");
        roll.mouseDoubleClick(event(136, pitchY(65)));
        const auto edited = controller_.snapshot();
        require(edited.project->patterns.at("gesture-pattern").notes.size() == 3
            && edited.project->patterns.at("comparison-pattern") == comparison.project->patterns.at("comparison-pattern"),
            "Edit in MIDI comparison changed the wrong pattern");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *comparison.project,
            "MIDI comparison edit Undo differs");
        roll.setComparisonClips({});
        for (int index = 0; index < 3; ++index) require(controller_.execute(project::Undo {}), "Comparison fixture cleanup Undo failed");

        const project::MusicalKey key { 0, project::Scale::major };
        require(controller_.execute(project::Apply { { project::SetMusicalKey { key } } }), "Setting the piano-roll key failed");
        require(controller_.editMidi(project::AddMidiNote { "gesture-midi", "chromatic-note", { {}, { 240 }, 61, 100 } },
            controller_.snapshot()), "Chromatic MIDI note creation failed");
        roll.setFolded(true);
        require(!roll.noteBounds("chromatic-note").isEmpty() && roll.pitchAtY(roll.yForPitch(63)) == 62,
            "Fold hid an existing chromatic note or kept an unused row outside the scale");

        roll.mouseDoubleClick(event(76, static_cast<float>(roll.yForPitch(62) + 8)));
        require(roll.selectedNotes().size() == 1, "Folded note entry did not select the new note");
        const auto foldedNote = *roll.selectedNotes().begin();
        require(controller_.snapshot().project->patterns.at("gesture-pattern").notes.at(foldedNote).pitch == 62,
            "Folded note entry did not use the displayed pitch");
        area = roll.noteBounds(foldedNote);
        roll.mouseDown(event(area.getX() + 2, area.getCentreY()));
        roll.mouseDrag(event(area.getX() + 2, area.getCentreY() - PianoRoll::rowHeight));
        roll.mouseUp(event(area.getX() + 2, area.getCentreY() - PianoRoll::rowHeight));
        require(controller_.snapshot().project->patterns.at("gesture-pattern").notes.at(foldedNote).pitch == 64,
            "Folded note move ignored the next visible pitch");
        for (int index = 0; index < 4; ++index) require(controller_.execute(project::Undo {}), "Fold fixture cleanup Undo failed");
        roll.setFolded(false);

        const auto beforeStep = controller_.snapshot();
        const double previousPlayhead = controller_.positionSeconds();
        controller_.seek(project::secondsAtTicks(*beforeStep.project, { 480 }));
        roll.setStepInput(true);
        roll.mouseDown(event(12, pitchY(68)));
        require(roll.selectedNotes().size() == 1, "Step insert did not select the new note");
        const auto stepped = controller_.snapshot();
        const auto& stepNote = stepped.project->patterns.at("gesture-pattern").notes.at(*roll.selectedNotes().begin());
        require(stepped.revision == beforeStep.revision + 1 && stepNote == project::Note { { 480 }, { 240 }, 68, 100 }
            && project::ticksAtSeconds(*stepped.project, controller_.positionSeconds()) == project::Ticks { 720 },
            "Step input did not enter at the playhead and advance one grid step");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *beforeStep.project,
            "Step insert Undo did not restore the previous pattern");
        controller_.seek(previousPlayhead);
        roll.setStepInput(false);

        for (int index = 0; index < 4; ++index) require(controller_.execute(project::Undo {}), "MIDI fixture cleanup Undo failed");
        require(*controller_.snapshot().project == *baseline.project, "MIDI UI fixture changed the original audio project");
    }

    void verifySampleLibrary()
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "AyotbiSampleLibraryTest";
        options.millisecondsBeforeSaving = -1;
        const auto file = folder_.getChildFile("sample-library.settings");
        const auto kick = folder_.getChildFile("Kick.wav"), pad = folder_.getChildFile("Pad.wav");
        const auto tagged = sampleTags(juce::String::fromUTF8("드럼, Kick, kick, , loop"));
        require(tagged.size() == 3 && tagged.contains("KICK", true), "Sample tags were not trimmed or deduplicated");
        require(sampleBpm("126.5") == 126.5 && !sampleBpm("126.5.0") && !sampleBpm("301"), "Sample BPM syntax/range mismatch");
        const auto minor = sampleKeyAt(22);
        require(minor == project::MusicalKey { 9, project::Scale::naturalMinor } && sampleKeyIndex(minor) == 22,
            "Sample key picker lost root or minor mode");

        const SampleLibrary library {
            { kick.getFullPathName(), { tagged, 126.5, minor } },
            { pad.getFullPathName(), { { "ambient" }, 98.0, sampleKeyAt(2) } }
        };
        {
            juce::PropertiesFile preferences(file, options);
            require(readSampleLibrary(preferences).empty() && writeSampleLibrary(preferences, library),
                "Empty sample library did not persist new entries");
        }
        juce::PropertiesFile reopened(file, options);
        const SampleSearches savedSearches {
            { "Minor drums", { "loop", "recent", { sampleTags(juce::String::fromUTF8("드럼, Kick")), 120.0, 126.5, minor } } },
            { "All favourites", { {}, "favourites", {} } },
            { "Folder", { "kick", folder_.getFullPathName(), {} } }
        };
        require(readSampleSearches(reopened).empty() && writeSampleSearches(reopened, savedSearches),
            "Could not save named sample searches");
        juce::PropertiesFile searchReader(file, options);
        require(readSampleSearches(searchReader) == savedSearches, "Saved query, place or metadata filters changed after reopen");
        require(kick.create().wasOk() && pad.create().wasOk(), "Cannot create browser search fixture files");
        searchReader.setValue("recentSounds", kick.getFullPathName() + "\n" + pad.getFullPathName());
        {
            BrowserPanel browser(controller_, searchReader);
            auto menu = browser.savedSearchMenu();
            for (juce::PopupMenu::MenuItemIterator entry(menu); entry.next();) {
                const auto& item = entry.getItem();
                if (item.text == "Minor drums" && item.isEnabled && item.action) item.action();
            }
            const auto* list = dynamic_cast<juce::ListBox*>(browser.findChildWithID("sample-results"));
            require(list && list->getModel() && list->getModel()->getNumRows() == 1
                && list->getModel()->getNameForRow(0) == kick.getFileName() && searchReader.getIntValue("soundPlace") == 1,
                "Reopening a saved search from the browser menu did not restore its place and matching file");
        }
        require(writeSampleSearches(searchReader, {}) && readSampleSearches(searchReader).empty(),
            "Deleted sample searches were retained");
        const auto loaded = readSampleLibrary(reopened);
        require(loaded == library, "Sample metadata did not survive reopening preferences");
        const SampleFilter filter { { "kick", "LOOP" }, 120.0, 130.0, minor };
        require(filter.matches(loaded.at(kick.getFullPathName())) && !filter.matches(loaded.at(pad.getFullPathName()))
            && !filter.matches({}), "Sample filters did not combine tag, tempo and key conditions");
        const SampleFilter boundary { {}, 126.5, 126.5, {} };
        require(boundary.matches(loaded.at(kick.getFullPathName())), "Inclusive BPM boundaries excluded a matching sample");
        project::Project song;
        song.musicalKey = project::MusicalKey { 0, project::Scale::major };
        song.tempoMap.push_back({ "slow", { 1920 }, 96 });
        const auto atStart = samplePreviewTransform(loaded.at(kick.getFullPathName()), song, 0.25);
        const auto atSlow = samplePreviewTransform(loaded.at(kick.getFullPathName()), song, 1.25);
        require(atStart.sourceBpm == 126.5 && atStart.projectBpm == 120 && atStart.transpose == 0
            && atSlow.projectBpm == 96, "Matched preview missed the active tempo or relative minor");
        const auto transposed = samplePreviewTransform(loaded.at(pad.getFullPathName()), song, 1.25);
        require(transposed.transpose == -1 && transposed.sourceBpm == 98.0, "Matched preview missed the nearest semitone");
        require(!samplePreviewTransform({}, song, 1.25).active()
            && !samplePreviewTransform({ {}, 120, song.musicalKey }, song, 0).active(), "Unchanged samples need no matched render");
        require(writeSampleLibrary(reopened, {}) && readSampleLibrary(reopened).empty(), "Clearing metadata retained stale entries");
    }

    void verifyMidiFileExchange()
    {
        auto source = *controller_.snapshot().project;
        source.schemaVersion = 2;
        source.timeSignatures.front().numerator = 5;
        source.timeSignatures.push_back({ "smf-meter", { 4800 }, 7, 8 });
        source.tempoMap.push_back({ "smf-tempo", { 4800 }, 90.0 });

        for (int i = 0; i < 2; ++i) {
            const auto id = "smf-track-" + std::to_string(i);
            source.tracks.emplace(id, project::Track { "SMF " + std::to_string(i + 1), project::TrackKind::midi });
            source.trackOrder.push_back(id);
            source.routes.emplace(id + "-route", project::Route { id });
            const auto pattern = id + "-pattern";
            source.patterns.emplace(pattern, project::Pattern { { 960 },
                { { id + "-note", { { 120 }, { 480 }, 60 + i, 80 + i } } },
                { { id + "-cc", { { 60 }, 64, 127, 0 } }, { id + "-bend", { { 300 }, -1, 12000, 1 } } } });
            source.midiClips.emplace(id + "-clip", project::MidiClip { id, pattern, { 1920 }, { 120 }, { 720 } });
        }
        require(project::validateProject(source).empty(), "SMF source fixture is invalid");

        for (const int type : { 0, 1 }) {
            const auto file = folder_.getChildFile("type" + juce::String(type) + ".mid");
            const auto written = writeMidiFile(file, source, type);
            require(std::get<std::size_t>(written) == 8, "SMF export lost notes or expression");
            juce::MidiFile wire;
            int actual = -1;
            auto stream = file.createInputStream();
            require(stream && wire.readFrom(*stream, false, &actual) && actual == type
                && wire.getTimeFormat() == 960 && wire.getNumTracks() == (type == 0 ? 1 : 3), "SMF header or track structure differs");

            project::Project destination;
            destination.id = "destination";
            destination.ticksPerQuarter = 480;
            destination.tempoMap.front().bpm = 90;
            auto loaded = std::get<MidiFileImport>(readMidiFile(file, destination, { 480 }));
            require(loaded.trackCount == 2 && loaded.skipped == 4 && loaded.timeEvents == 4,
                "SMF import lost channels or did not report tempo/meter");
            auto withTimeMap = loaded;
            project::Editor editor(destination, "exchange");
            require(editor.execute({ "import", "exchange", 0, std::move(loaded.edit) }).accepted, "SMF import was invalid");
            const auto result = editor.snapshot().project;
            require(result->midiClips.size() == 2 && result->tempoMap == destination.tempoMap, "SMF import changed destination tempo");
            for (const auto& [id, clip] : result->midiClips) {
                (void)id;
                const auto& pattern = result->patterns.at(clip.patternId);
                const auto& note = pattern.notes.begin()->second;
                require(clip.position == project::Ticks { 480 } && note.position == project::Ticks { 960 } && note.length == project::Ticks { 240 },
                    "SMF round-trip lost PPQ scaling, timeline offset or clipped length");
                require(pattern.controls.size() == 2, "SMF round-trip lost CC or bend");
                for (const auto& [eventId, event] : pattern.controls) {
                    (void)eventId;
                    require(event.controller == 64 ? event.position == project::Ticks { 960 } && event.value == 127
                        : event.controller == -1 && event.position == project::Ticks { 1050 } && event.value == 12000,
                        "SMF round-trip lost expression position or value");
                }
            }
            require(editor.execute({ "undo", "exchange", 1, project::Undo {} }).accepted && *editor.snapshot().project == destination,
                "SMF import did not undo in one step");

            auto replacement = std::move(withTimeMap).takeEdit(true);
            require(std::holds_alternative<project::Apply>(replacement)
                && editor.execute({ "import-map", "exchange", 2, std::get<project::Apply>(std::move(replacement)) }).accepted,
                "SMF time map did not import with the tracks");
            const auto replaced = editor.snapshot().project;
            require(replaced->tempoMap.size() == 2 && replaced->timeSignatures.size() == 2
                && std::abs(replaced->tempoMap.front().bpm - 120.0) < 0.001 && replaced->timeSignatures.front().numerator == 5
                && replaced->tempoMap.back().position == project::Ticks { 2400 }
                && std::abs(replaced->tempoMap.back().bpm - 90.0) < 0.001
                && replaced->timeSignatures.back().position == project::Ticks { 2400 }
                && replaced->timeSignatures.back().numerator == 7 && replaced->timeSignatures.back().denominator == 8,
                "SMF time map lost PPQ scaling, BPM or the meter change");
            require(std::ranges::all_of(replaced->midiClips, [](const auto& entry) { return entry.second.position.value == 0; }),
                "SMF time map import did not align tracks to the song start");
            require(editor.execute({ "undo-map", "exchange", 3, project::Undo {} }).accepted
                && *editor.snapshot().project == destination, "SMF time map did not undo with the imported tracks");
        }
        auto offBar = source;
        offBar.timeSignatures.back().position.value++;
        const auto offBarFile = folder_.getChildFile("off-bar.mid");
        require(std::holds_alternative<std::size_t>(writeMidiFile(offBarFile, offBar, 1)), "Cannot write off-bar SMF fixture");
        auto withInvalidTimeMap = std::get<MidiFileImport>(readMidiFile(offBarFile, source, {}));
        const auto& invalidTimeMap = std::get<storage::StoreError>(withInvalidTimeMap.timeMap);
        require(invalidTimeMap.code == "meter_off_bar" && withInvalidTimeMap.trackCount == 2,
            "An off-bar meter should only block timing replacement");

        source.schemaVersion = project::clipLoopProjectSchema;
        source.midiClips.at("smf-track-0-clip").loop = project::ClipLoop<project::Ticks> { {}, { 1440 } };
        const auto looped = folder_.getChildFile("looped.mid");
        require(std::get<std::size_t>(writeMidiFile(looped, source, 1)) == 12, "SMF export lost repeated notes or controls");
        juce::MidiFile loopFile;
        const auto loopStream = looped.createInputStream();
        require(loopStream && loopFile.readFrom(*loopStream) && loopFile.getNumTracks() == 3, "Looped SMF could not be reopened");

        std::vector<std::int64_t> onsets;
        const auto* track = loopFile.getTrack(1);
        for (int index = 0; index < track->getNumEvents(); ++index) {
            const auto& message = track->getEventPointer(index)->message;
            if (message.isNoteOn()) onsets.push_back(std::llround(message.getTimeStamp()));
        }
        require(onsets == std::vector<std::int64_t> { 1920, 2640 }, "SMF loop used the wrong source window or spacing");

        const auto malformed = folder_.getChildFile("malformed.mid");
        require(malformed.replaceWithText("Invalid MIDI file"), "Cannot create invalid SMF fixture");
        require(std::holds_alternative<storage::StoreError>(readMidiFile(malformed, source, {})), "Invalid SMF header accepted");
    }

    void verifyMidiClipTrimSplit()
    {
        const auto source = controller_.snapshot();
        controller_.addMidiTrack();
        const auto track = controller_.snapshot().project->trackOrder.back();
        require(controller_.editMidi(project::CreateMidiClip { "trim-midi", "trim-pattern", track, {}, { 3840 } },
            controller_.snapshot()), "MIDI clip trim fixture failed");

        Timeline timeline(controller_);
        timeline.refresh(1100, 450);
        const auto trimRow = source.project->trackOrder.size();
        const auto row = static_cast<float>(timeline.trackTop(trimRow) + timeline.trackHeightAt(trimRow) / 2);
        const auto event = [&](float x) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, row },
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline,
                juce::Time::getCurrentTime(), { x, row }, juce::Time::getCurrentTime(), 1, false);
        };
        const float leftHandle = Timeline::headerWidth + 3.0f;
        timeline.mouseDown(event(leftHandle));
        timeline.mouseDrag(event(leftHandle + static_cast<float>(timeline.zoom() * 0.5)));
        timeline.mouseUp(event(leftHandle + static_cast<float>(timeline.zoom() * 0.5)));
        const auto trimmed = controller_.snapshot();
        const auto& clip = trimmed.project->midiClips.at("trim-midi");
        require(clip.position == project::Ticks { 960 } && clip.sourceOffset == project::Ticks { 960 }
            && clip.length == project::Ticks { 2880 }, "MIDI clip left trim did not retain the source window");

        controller_.seek(1.0);
        timeline.splitSelected();
        const auto split = controller_.snapshot();
        require(split.project->midiClips.size() == 2 && split.project->midiClips.at("trim-midi").length == project::Ticks { 960 }
            && split.project->patterns.size() == 2, "MIDI clip split did not create independent source patterns");
        timeline.deleteSelected();
        require(controller_.snapshot().project->midiClips.size() == 1
            && !controller_.snapshot().project->midiClips.contains("trim-midi"), "MIDI clip deletion removed the wrong selection");

        for (int index = 0; index < 5; ++index)
            require(controller_.execute(project::Undo {}), "MIDI clip gesture Undo failed");
        require(*controller_.snapshot().project == *source.project, "MIDI clip gestures did not undo to the original project");
    }

    void verifyLinkedTrackEditing()
    {
        const auto original = controller_.snapshot();
        const auto& tracks = original.project->trackOrder;
        const auto first = std::ranges::find_if(original.project->audioClips, [&](const auto& entry) {
            return entry.second.trackId == tracks[0];
        });
        const auto second = std::ranges::find_if(original.project->audioClips, [&](const auto& entry) {
            return entry.second.trackId == tracks[1];
        });
        require(first != original.project->audioClips.end() && second != original.project->audioClips.end(),
            "Linked track fixture needs clips on two audio tracks");
        auto left = original.project->tracks.at(tracks[0]);
        auto right = original.project->tracks.at(tracks[1]);
        auto companion = second->second;
        companion.position = first->second.position;
        left.folderId = right.folderId = "linked-tracks";
        require(controller_.execute(project::Apply { {
            project::Put<project::TrackFolder> { "linked-tracks", { "Linked", {}, false, true } },
            project::Put<project::Track> { tracks[0], std::move(left), project::PutMode::replace },
            project::Put<project::Track> { tracks[1], std::move(right), project::PutMode::replace },
            project::Put<project::AudioClip> { second->first, std::move(companion), project::PutMode::replace }
        } }), "Cannot prepare linked audio tracks");
        const auto grouped = controller_.snapshot();

        Timeline timeline(controller_);
        timeline.refresh(1100, 520);
        const auto event = [&](float x, std::size_t row) {
            const auto y = static_cast<float>(timeline.trackTop(row) + timeline.trackHeightAt(row) / 2);
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline, now, { x, y }, now, 1, false);
        };
        timeline.mouseDown(event(350, 1));
        require(timeline.selectedClips() == std::set<project::Id> { first->first, second->first },
            "Clicking one aligned clip did not select the linked clips");
        timeline.mouseDrag(event(395, 2));
        timeline.mouseUp(event(395, 2));
        const auto moved = controller_.snapshot();
        const auto& movedFirst = moved.project->audioClips.at(first->first);
        const auto& movedSecond = moved.project->audioClips.at(second->first);
        require(moved.revision == grouped.revision + 1 && movedFirst.position > first->second.position
            && movedFirst.position == movedSecond.position && movedFirst.trackId == tracks[0] && movedSecond.trackId == tracks[1],
            "Linked drag did not move both clips while keeping their tracks");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *grouped.project,
            "One Undo did not restore the linked drag");
        timeline.refresh(1100, 520);
        timeline.deleteSelected();
        require(controller_.snapshot().project->audioClips.empty(), "Delete missed a linked clip");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *grouped.project
            && controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project,
            "Undo lost the linked clips or folder fixture");
    }

    void verifyTakeLaneSwipe()
    {
        const auto original = controller_.snapshot();
        const auto& reference = original.project->audioClips.begin()->second;
        const auto samples = original.project->assets.at(reference.assetHash).sampleRateHz;
        const project::AudioClip first { reference.trackId, reference.assetHash, {}, {}, { samples } };
        const project::AudioClip second { reference.trackId, reference.assetHash, {}, { samples }, { samples } };
        project::TakeGroup group;
        group.trackId = reference.trackId;
        group.audioTakes = { { "test-take-1", first }, { "test-take-2", second } };
        const auto firstRange = project::clipTickRange(*original.project, first);
        require(firstRange.has_value(), "Test take has no range");
        group.sections = { { "test-take-1", firstRange->begin, firstRange->end, true } };
        require(controller_.execute(project::Apply { { project::Put<project::TakeGroup> { "test-swipe", group } } }),
            "Cannot install the take lane fixture");
        const auto baseline = controller_.snapshot();

        Timeline timeline(controller_);
        const auto panel = createTakePanel(controller_, timeline, "test-swipe", "test-take-2");
        bool showingRecordedTake = false;
        for (auto* child : panel->getChildren()) {
            const auto* choice = dynamic_cast<juce::ComboBox*>(child);
            if (choice && choice->getTitle() == juce::String::fromUTF8("원본 테이크"))
                showingRecordedTake = choice->getSelectedItemIndex() == 1;
        }
        require(showingRecordedTake, "Opening recorded takes did not select the requested original pass");

        TakeLanes lanes(controller_);
        lanes.setGroup(baseline, "test-swipe", { "test-take-1", "test-take-2" });
        lanes.setSize(637, lanes.contentHeight());
        project::Id selected;
        lanes.onSelect = [&](const auto& take) { selected = take; };
        lanes.onSwipe = [&](project::TakeSection section) {
            require(controller_.applyClipCommands(project::planTakeEdit(*baseline.project,
                project::ReplaceCompRange { "test-swipe", std::move(section) }), baseline), "Swipe could not apply");
        };
        const auto event = [&](float x) {
            const juce::Point<float> point { x, 80.0f };
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &lanes, &lanes, now, point, now, 1, false);
        };
        lanes.mouseDown(event(240.0f));
        lanes.mouseDrag(event(505.0f));
        require(selected == "test-take-2" && controller_.snapshot().revision == baseline.revision,
            "Swipe preview changed the project or selected the wrong take");
        lanes.mouseUp(event(505.0f));
        const auto after = controller_.snapshot();
        const auto& sections = after.project->takeGroups.at("test-swipe").sections;
        require(sections.size() == 3 && sections[1].takeId == "test-take-2" && after.revision == baseline.revision + 1,
            "Swipe did not select the range with one edit");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *baseline.project
            && controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project,
            "Swipe and test fixture did not restore correctly");
    }

    void verifyClipSelection()
    {
        const auto original = controller_.snapshot();
        controller_.addMidiTrack();
        const auto midiTrack = controller_.snapshot().project->trackOrder.back();
        require(controller_.editMidi(project::CreateMidiClip { "clipboard-midi", "clipboard-pattern", midiTrack, { 1920 }, { 3840 } },
            controller_.snapshot()), "Clipboard MIDI fixture failed");
        require(controller_.editMidi(project::AddMidiNote { "clipboard-midi", "clipboard-note", { {}, { 960 }, 60, 90 } },
            controller_.snapshot()), "Clipboard note fixture failed");

        Timeline timeline(controller_);
        timeline.refresh(1100, 520);
        const auto first = static_cast<float>(timeline.trackTop(0) + timeline.trackHeightAt(0) / 2);
        const auto midiRow = static_cast<float>(timeline.trackTop(2) + timeline.trackHeightAt(2) / 2);
        const auto before = controller_.snapshot();
        const auto audio = std::find_if(before.project->audioClips.begin(), before.project->audioClips.end(), [&](const auto& pair) {
            return pair.second.trackId == before.project->trackOrder.front();
        });
        require(audio != before.project->audioClips.end(), "Clip selection requires audio on the first track");
        const auto event = [&](float x, float y, bool shift = false) {
            const auto flags = juce::ModifierKeys::leftButtonModifier | (shift ? juce::ModifierKeys::shiftModifier : 0);
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y }, juce::ModifierKeys(flags),
                0, 0, 0, 0, 0, &timeline, &timeline, now, { x, y }, now, 1, false);
        };
        const auto key = [&](int code) {
            require(timeline.keyPressed(juce::KeyPress(code, juce::ModifierKeys::commandModifier, 0)), "Timeline command was not handled");
        };
        const auto undo = [&] {
            require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *before.project,
                "One Undo did not restore the whole clip selection");
            timeline.refresh(1100, 520);
        };

        timeline.mouseDown(event(350, first));
        timeline.mouseUp(event(350, first));
        timeline.mouseDown(event(450, midiRow, true));
        timeline.mouseUp(event(450, midiRow, true));
        require(timeline.selectedClips() == std::set<project::Id> { audio->first, "clipboard-midi" }, "Shift did not add the MIDI clip");

        timeline.mouseDown(event(350, first));
        timeline.mouseDrag(event(440, first));
        require(controller_.snapshot().revision == before.revision, "Group preview committed the model");
        timeline.mouseUp(event(440, first));
        const auto moved = controller_.snapshot();
        require(moved.revision == before.revision + 1 && moved.project->audioClips.at(audio->first).position == project::Ticks { 1920 }
            && moved.project->midiClips.at("clipboard-midi").position == project::Ticks { 3840 },
            "Mixed group drag lost relative spacing");
        undo();

        key('C');
        controller_.seek(10.0);
        key('V');
        const auto pasted = controller_.snapshot();
        require(pasted.project->audioClips.size() == before.project->audioClips.size() + 1
            && pasted.project->midiClips.size() == 2 && timeline.selectedClips().size() == 2, "Paste did not create the entire selection");
        const auto pastedMidi = std::find_if(pasted.project->midiClips.begin(), pasted.project->midiClips.end(),
            [](const auto& pair) { return pair.first != "clipboard-midi"; });
        require(pastedMidi->second.position == project::Ticks { 21120 } && pastedMidi->second.patternId != "clipboard-pattern",
            "Pasted MIDI lost its relative position or independent pattern");
        const auto& pastedPattern = pasted.project->patterns.at(pastedMidi->second.patternId);
        require(pastedPattern.notes.size() == 1 && !pastedPattern.notes.contains("clipboard-note"), "Paste reused the original MIDI note ID");
        undo();

        key('A');
        key('R');
        require(controller_.snapshot().project->audioClips.size() == before.project->audioClips.size() * 2
            && controller_.snapshot().project->midiClips.size() == 2, "Duplicate did not copy the entire selection");
        undo();

        key('A');
        key('X');
        const auto cut = controller_.snapshot();
        require(cut.project->audioClips.empty() && cut.project->midiClips.empty() && cut.project->patterns.empty(),
            "Cut left a selected clip or an unreferenced pattern");
        key('V');
        require(controller_.snapshot().project->midiClips.size() == 1 && controller_.snapshot().project->audioClips.size() == 2,
            "Pasting after cut lost the stored source");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *cut.project, "Paste after cut was not one edit");
        undo();

        for (int index = 0; index < 3; ++index)
            require(controller_.execute(project::Undo {}), "Clip selection fixture cleanup failed");
        require(*controller_.snapshot().project == *original.project, "Clip selection fixture changed the original song");
    }

    void verifyProjectStart()
    {
        const auto baseline = controller_.snapshot();
        require(controller_.editTempo(150, baseline, { 960 }), "Could not add a tempo point inside the first bar");
        const auto source = controller_.snapshot();
        const auto transport = controller_.transportSettings();
        require(controller_.setPlaybackLoop({ 960 }, { 3840 }, false), "Could not set loop for project start test");
        controller_.seek(0.7);

        Timeline timeline(controller_);
        timeline.refresh(1100, 450);
        const auto event = [&](juce::Point<float> position, juce::Point<float> down) {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline,
                now, down, now, 1, position != down);
        };

        const juce::Point<float> marker { Timeline::headerWidth - 7.0f, 9.0f };
        const auto left = marker.translated(-static_cast<float>(timeline.zoom() * 2) - 15, 0);
        timeline.mouseDown(event(marker, marker));
        timeline.mouseDrag(event(left, marker));
        require(controller_.snapshot().revision == source.revision, "Dragging project start committed before release");
        timeline.mouseUp(event(left, marker));

        const auto edited = controller_.snapshot();
        const auto& project = *edited.project;
        require(edited.revision == source.revision + 1 && project.barOne == project::Ticks { 7680 },
            "Project start did not add two editable bars with a single edit");
        require(project::barNumber(project, *project::barAt(project, {})) == -1
            && project::barNumber(project, *project::barAt(project, { 3840 })) == 0
            && project::barNumber(project, *project::barAt(project, project.barOne)) == 1,
            "Project start lost the original bar numbering");
        require(project.tempoMap.size() == 3 && project.tempoMap.front().bpm == 120
            && project.tempoMap.back().position == project::Ticks { 8640 },
            "Empty bars copied tempo changes or changed the original tempo map");
        for (const auto& [id, original] : source.project->audioClips) {
            const auto& clip = project.audioClips.at(id);
            require(clip.position.value == original.position.value + 7680 && clip.playbackLength() == original.playbackLength(),
                "Adding empty bars changed original audio content");
        }
        require(controller_.playbackLoop() == PlaybackLoop { { 8640 }, { 11520 }, false }
            && std::abs(controller_.positionSeconds() - 4.7) < 0.001, "The loop or playhead moved relative to bar 1");

        const auto json = project::writeProjectJson(project);
        require(std::holds_alternative<std::string>(json), "Project start could not be saved");
        const auto reopened = project::readProjectJson(std::get<std::string>(json));
        require(std::holds_alternative<project::Project>(reopened) && std::get<project::Project>(reopened) == project,
            "Project start did not survive save and reopen");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *source.project
            && controller_.playbackLoop() == PlaybackLoop { { 960 }, { 3840 }, false }, "Undo did not restore the project and loop");

        timeline.refresh(1100, 450);
        controller_.seek(0);
        const juce::Point<float> playhead { Timeline::headerWidth, static_cast<float>(timeline.rulerHeight() - 10) };
        const auto pulled = playhead.translated(-30, 0);
        timeline.mouseDown(event(playhead, playhead));
        timeline.mouseDrag(event(pulled, playhead));
        timeline.mouseUp(event(pulled, playhead));
        require(controller_.snapshot().project->barOne == project::Ticks { 3840 }
            && controller_.positionSeconds() == 0, "Dragging the initial playhead did not place it in the new leading bar");

        require(controller_.execute(project::Undo {}) && controller_.execute(project::Undo {})
            && *controller_.snapshot().project == *baseline.project, "Project start fixture cleanup failed");
        controller_.restoreTransportSettings(transport);
    }

    void verifyPlaybackLoop()
    {
        Timeline timeline(controller_);
        timeline.refresh(1100, 450);
        const auto source = controller_.snapshot();
        const auto rulerY = static_cast<float>(timeline.rulerHeight() - 10);
        const auto event = [&](float x, float down) {
            const auto flags = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier;
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, rulerY }, juce::ModifierKeys(flags),
                0, 0, 0, 0, 0, &timeline, &timeline, now, { down, rulerY }, now, 1, x != down);
        };
        controller_.seek(1);
        const auto loopStart = static_cast<float>(Timeline::headerWidth + timeline.zoom());
        const auto loopEnd = static_cast<float>(Timeline::headerWidth + 3.0 * timeline.zoom());
        timeline.mouseDown(event(loopStart, loopStart));
        timeline.mouseDrag(event(loopEnd, loopStart));
        require(!controller_.playbackLoop(), "Loop drag preview configured playback before release");
        timeline.mouseUp(event(loopEnd, loopStart));
        const PlaybackLoop expected { { 1920 }, { 5760 }, true };
        require(controller_.playbackLoop() == expected && controller_.snapshot().revision == source.revision
            && std::abs(controller_.positionSeconds() - 1) < 0.001, "Loop selection changed the project or playhead");
        require(!controller_.setPlaybackLoop({ 1920 }, { 1920 }) && controller_.playbackLoop() == expected,
            "Invalid loop discarded the current region");

        require(controller_.editTempo(90, source) && controller_.playbackLoop() == expected,
            "Runtime replacement did not preserve the tick loop");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *source.project
            && controller_.playbackLoop() == expected, "Undo changed workspace transport settings");
        controller_.togglePlaybackLoop();
        require(controller_.playbackLoop() == PlaybackLoop { { 1920 }, { 5760 }, false }, "Loop toggle discarded its range");
    }

    void verifyShortcuts()
    {
        using Action = ShortcutAction;
        using Key = juce::KeyPress;
        using Mod = juce::ModifierKeys;
        const Key original('S', Mod::commandModifier, 0);
        const Key replacement(Key::F11Key, Mod::ctrlModifier, 0);
        ShortcutSettings settings;
        require(settings.actionFor(original) == Action::save, "Default Save shortcut differs");
        require(settings.assign(Action::save, Key('Z', Mod::commandModifier, 0)).isNotEmpty(), "Duplicate shortcut was accepted");
        require(settings.assign(Action::save, Key('C', Mod::commandModifier, 0)).isNotEmpty(), "Timeline copy shortcut was overridden");
        require(settings.assign(Action::save, Key('A')).isNotEmpty(), "Global automation shortcut was overridden");
        require(settings.actionFor(Key('B')) == Action::browser
            && settings.actionFor(Key('B', Mod::commandModifier, 0)) == Action::bounce,
            "Browser and Bounce did not receive their Logic defaults");

        using Scope = ShortcutContext;
        const Key cut('X', Mod::commandModifier, 0);
        const Key split('T', Mod::commandModifier, 0);
        require(settings.actionFor(cut, Scope::timeline) == Action::cut
            && !settings.actionFor(cut, Scope::pianoRoll)
            && settings.actionFor(split, Scope::timeline) == Action::splitAtPlayhead,
            "Editing shortcuts escaped their focus scope");
        require(settings.actionFor(Key(Key::upKey), Scope::timeline) == Action::previousTrack
            && !settings.actionFor(Key(Key::upKey), Scope::pianoRoll), "Arrow key did not respect focus");
        require(settings.assign(Action::transposeUp, cut).isEmpty(), "Disjoint scopes could not share a key");
        require(settings.actionFor(cut, Scope::pianoRoll) == Action::transposeUp, "Scoped override did not take effect");
        require(settings.assign(Action::save, cut).isNotEmpty(), "Global override shadowed scoped editing");

        for (int i = 0; i < static_cast<int>(Action::count); ++i) {
            const auto action = static_cast<Action>(i);
            const auto& defaults = ShortcutSettings::defaults();
            const auto key = defaults.keyFor(action);
            if (!key.isValid()) continue;

            bool reachable = false;
            for (const auto context : { Scope::workspace, Scope::timeline, Scope::pianoRoll, Scope::automation }) {
                if (defaults.actionFor(key, context) != action) continue;

                reachable = true;
                if (context != Scope::workspace)
                    require(!defaults.actionFor(key), "A global shortcut conflicts with an editor shortcut");
            }
            require(reachable, "A default shortcut is shadowed");
        }

        require(settings.assign(Action::save, replacement).isEmpty() && !settings.actionFor(original)
            && settings.actionFor(replacement) == Action::save, "Remapping did not replace the shortcut");
        require(settings.assign(Action::playPause, {}).isEmpty() && !settings.actionFor(Key(Key::spaceKey)), "Cleared shortcut still fired");

        juce::PropertiesFile::Options options;
        const auto file = folder_.getChildFile("shortcuts.settings");
        {
            juce::PropertiesFile properties(file, options);
            settings.save(properties);
            require(properties.saveIfNeeded(), "Shortcut preferences failed to save");
        }
        juce::PropertiesFile reopened(file, options);
        ShortcutSettings restored;
        restored.load(reopened);
        require(restored.actionFor(replacement) == Action::save && !restored.actionFor(Key(Key::spaceKey)), "Shortcut choices did not survive reopen");

        reopened.setValue("shortcut.sidebar", Key('B', Mod::commandModifier, 0).getTextDescription());
        reopened.setValue("shortcut.browser", "broken shortcut");
        restored.load(reopened);
        require(restored.actionFor(Key('B', Mod::commandModifier, 0)) == Action::sidebar
            && !restored.keyFor(Action::bounce).isValid()
            && restored.actionFor(replacement) == Action::save
            && restored.actionFor(Key('B')) == Action::browser,
            "A legacy override or valid binding was lost during migration");
        require(restored.assign(Action::sidebar, {}).isEmpty()
            && restored.actionFor(Key('B', Mod::commandModifier, 0)) == Action::bounce,
            "Clearing a legacy override did not restore the new default");

        restored.reset();
        restored.save(reopened);
        require(restored.actionFor(original) == Action::save && restored.actionFor(Key(Key::spaceKey)) == Action::playPause
            && !reopened.containsKey("shortcut.save"), "Default shortcut reset did not clear overrides");
    }

    void verifyWorkspaceLayouts()
    {
        WorkspaceLayout layout;
        layout.sidebar = SidebarView::none;
        layout.lastSidebar = SidebarView::sourceControl;
        layout.sidebarWidth = 370;
        layout.detailHeight = 310;
        layout.detailTab = 2;
        layout.detailOpen = true;
        layout.zoom = 114.5;
        layout.timelineScroll = { 120, 80 };

        juce::Displays::Display primary {};
        primary.isMain = true;
        primary.totalArea = { 0, 0, 1440, 900 };
        primary.userArea = { 0, 24, 1440, 860 };
        primary.scale = 2.0;
        juce::Displays::Display external {};
        external.totalArea = { 1440, -40, 1920, 1080 };
        external.userArea = { 1440, -12, 1920, 1052 };
        external.scale = 1.0;
        layout.window = { { 1580, 100, 1200, 680 }, external.totalArea, external.scale, false };

        const auto saved = juce::JSON::toString(encodeWorkspaceLayout(layout));
        const auto reloaded = decodeWorkspaceLayout(juce::JSON::parse(saved));
        require(reloaded && *reloaded == layout, "Workspace layout settings did not round-trip");
        require(!decodeWorkspaceLayout(juce::JSON::parse(R"({"version":2})")), "Unsupported layout schema was accepted");
        require(restoreWorkspaceWindow(layout.window, { primary, external }) == layout.window.windowBounds,
            "Existing monitor did not retain the saved window bounds");

        external.totalArea.setPosition(-1920, 0);
        external.userArea.setPosition(-1920, 28);
        require(restoreWorkspaceWindow(layout.window, { primary, external }) == juce::Rectangle<int>(-1780, 140, 1200, 680),
            "Moving a matching monitor lost window placement relative to it");
        require(restoreWorkspaceWindow(layout.window, { primary }) == juce::Rectangle<int>(140, 140, 1200, 680),
            "Missing monitor did not fall back to the main screen");

        auto oversized = layout.window;
        oversized.windowBounds.setSize(3840, 2160);
        require(restoreWorkspaceWindow(oversized, { primary }) == primary.userArea,
            "Oversized window did not stay inside the usable area");
        require(restoreWorkspaceWindow(oversized, {}).isEmpty(), "Window positioning invented a missing display");
    }

    void verifyGestures()
    {
        Timeline timeline(controller_);
        timeline.refresh(1100, 450);
        const auto original = controller_.snapshot();
        const auto clip = std::find_if(original.project->audioClips.begin(), original.project->audioClips.end(), [&](const auto& pair) {
            return pair.second.trackId == original.project->trackOrder.front();
        });
        require(clip != original.project->audioClips.end(), "Gesture test requires the first track clip");
        const auto clipId = clip->first;
        const auto rate = original.project->assets.at(clip->second.assetHash).sampleRateHz;
        const auto event = [&](float x, float y) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline,
                juce::Time::getCurrentTime(), { x, y }, juce::Time::getCurrentTime(), 1, false);
        };
        const auto undo = [&] {
            require(controller_.execute(project::Undo {}), "Gesture Undo failed");
            require(*controller_.snapshot().project == *original.project, "One Undo did not restore the whole gesture");
            timeline.refresh(1100, 450);
        };
        require(controller_.editTempo(90.0, original), "Desktop tempo request failed");
        const auto tempoEdited = controller_.snapshot();
        require(tempoEdited.project->tempoMap.front().bpm == 90.0 && tempoEdited.project->audioClips == original.project->audioClips,
            "Tempo changed audio source ranges");
        require(!controller_.editTempo(160.0, original), "Stale tempo entry was accepted");
        undo();

        const auto row = [&](std::size_t index) { return static_cast<float>(timeline.trackTop(index) + timeline.trackHeightAt(index) / 2); };
        const auto first = row(0), second = row(1);
        const auto dragAt = [&](project::GridDivision division, project::Ticks position) {
            controller_.setGridDivision(division);
            timeline.mouseDown(event(350, first));
            timeline.mouseDrag(event(363, first));
            timeline.mouseUp(event(363, first));
            require(controller_.snapshot().project->audioClips.at(clipId).position == position,
                "Timeline drag did not use the selected project grid");
            undo();
        };
        dragAt(project::GridDivision::sixteenth, { 240 });
        const auto freePosition = project::ticksAtSeconds(*original.project, 13.0 / timeline.zoom());
        require(freePosition.has_value(), "Fixture time cannot be expressed in ticks");
        dragAt(project::GridDivision::off, *freePosition);
        controller_.setGridDivision(project::GridDivision::sixteenth);

        timeline.mouseDown(event(350, first));
        const auto revision = controller_.snapshot().revision;
        for (int step = 1; step <= 10; ++step) timeline.mouseDrag(event(350.0f + static_cast<float>(step) * 9, first));
        require(controller_.snapshot().revision == revision, "Drag preview mutated the project or Undo history");
        timeline.mouseUp(event(440, first));
        require(controller_.snapshot().revision == revision + 1, "One drag must commit one revision");
        require(controller_.snapshot().project->audioClips.at(clipId).position.value == 1920, "Move drag did not reach the expected tick");
        undo();
        const float leftHandle = Timeline::headerWidth + 3.0f;
        const auto pixelsPerSecond = static_cast<float>(timeline.zoom());
        timeline.mouseDown(event(leftHandle, first));
        timeline.mouseDrag(event(leftHandle + pixelsPerSecond, first));
        timeline.mouseUp(event(leftHandle + pixelsPerSecond, first));
        const auto dragged = controller_.snapshot().project;
        require(dragged->audioClips.at(clipId).sourceOffset.value == rate, "Left trim did not use source sample units");
        undo();

        timeline.selectClip(clipId);
        ClipDetail detail(controller_, timeline);
        DragNumberField* startField = nullptr;
        for (auto* child : detail.getChildren())
            if (child->getTitle() == juce::String::fromUTF8("트림 시작 초")) startField = dynamic_cast<DragNumberField*>(child);
        require(startField && startField->isVisible() && startField->onCommit, "Clip detail is missing its numeric trim field");
        startField->onCommit(project::secondsAtTicks(*dragged, dragged->audioClips.at(clipId).position));
        require(*controller_.snapshot().project == *dragged, "Numeric trim and waveform drag changed different clip data");
        undo();
        const auto endSeconds = project::audioClipSecondsAtSample(*original.project, clip->second, clip->second.playbackLength().value);
        const auto rightHandle = static_cast<float>(Timeline::headerWidth + endSeconds * timeline.zoom()) - 3.0f;
        timeline.mouseDown(event(rightHandle, first));
        timeline.mouseDrag(event(rightHandle - pixelsPerSecond, first));
        timeline.mouseUp(event(rightHandle - pixelsPerSecond, first));
        require(controller_.snapshot().project->audioClips.at(clipId).sourceLength.value == static_cast<std::int64_t>(rate) * 5, "Right trim did not retain the source range");
        undo();
        timeline.mouseDown(event(350, first)); timeline.mouseDrag(event(350, second)); timeline.mouseUp(event(350, second));
        require(controller_.snapshot().project->audioClips.at(clipId).trackId == original.project->trackOrder[1], "Vertical drag did not change audio tracks");
        undo();
        timeline.mouseDown(event(350, first)); timeline.mouseUp(event(350, first)); controller_.seek(2);
        timeline.splitSelected();
        require(controller_.snapshot().project->audioClips.size() == 3, "Selected clip split did not create the right clip");
        undo();
        timeline.deleteSelected();
        require(controller_.snapshot().project->audioClips.size() == 1, "Selected clip deletion did not reach the model");
        undo();
        timeline.mouseDown(event(350, first)); timeline.mouseDrag(event(440, first));
        const auto before = controller_.snapshot();
        auto changedTrack = before.project->tracks.begin()->second; changedTrack.name = "Concurrent edit";
        require(controller_.execute(project::Apply { { project::Put<project::Track> { before.project->tracks.begin()->first, changedTrack, project::PutMode::replace } } }), "Concurrent gesture edit failed");
        timeline.mouseUp(event(440, first));
        require(controller_.snapshot().revision == before.revision + 1, "Stale drag committed over a newer edit");
        require(controller_.snapshot().project->audioClips.at(clipId) == clip->second, "Stale drag changed the clip");
        undo();
    }

    void verifyRegionDrop()
    {
        const auto original = controller_.snapshot();
        const auto& project = *original.project;
        const auto clipId = std::ranges::find_if(project.audioClips, [&](const auto& entry) {
            return entry.second.trackId == project.trackOrder.front();
        })->first;
        const auto originalGrid = controller_.gridDivision();
        controller_.setGridDivision(project::GridDivision::bar);

        Timeline timeline(controller_);
        timeline.refresh(1100, 520);
        const auto& clip = project.audioClips.at(clipId);
        const auto x = static_cast<float>(Timeline::headerWidth + timeline.zoom()
            * project::secondsAtTicks(project, clip.position) + 24);
        const juce::Point<float> begin { x, timeline.trackTop(0) + timeline.trackHeightAt(0) / 2.0f };
        const auto below = static_cast<float>(timeline.trackTop(project.trackOrder.size()) + 24);
        const juce::Point<float> end { x + static_cast<float>(2 * timeline.zoom()), below };
        const auto event = [&](juce::Point<float> position, int extra = 0) {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position,
                juce::ModifierKeys::leftButtonModifier | extra, 0, 0, 0, 0, 0, &timeline, &timeline,
                now, begin, now, 1, position != begin);
        };
        const auto undo = [&] {
            require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == project,
                "Region drop Undo did not restore the song");
            timeline.refresh(1100, 520);
        };

        timeline.mouseDown(event(begin));
        timeline.mouseDrag(event(end));
        require(controller_.snapshot().revision == original.revision, "A new-track preview committed a model edit");
        timeline.mouseUp(event(end));
        const auto moved = controller_.snapshot();
        const auto& movedClip = moved.project->audioClips.at(clipId);
        const auto destination = moved.project->trackOrder.back();
        const auto expected = project::snapTimelineTicks(project,
            *project::ticksAtSeconds(project, project::secondsAtTicks(project, clip.position) + 2), project::GridDivision::bar);
        require(moved.revision == original.revision + 1 && moved.project->tracks.size() == project.tracks.size() + 1
            && movedClip.trackId == destination && movedClip.position == expected && timeline.selectedTrack() == destination,
            "Dropping below the arrangement should create and select one track at the shown bar");
        undo();

        const auto copyModifier = juce::ModifierKeys::altModifier;
        timeline.mouseDown(event(begin, copyModifier));
        timeline.mouseDrag(event(end, copyModifier));
        timeline.mouseUp(event({ begin.x, below }, copyModifier));
        const auto copied = controller_.snapshot();
        const auto& placed = copied.project->audioClips.at(timeline.selectedClip());
        require(timeline.selectedClip() != clipId && copied.project->audioClips.at(clipId) == clip
            && placed.position == clip.position && placed.assetHash == clip.assetHash
            && placed.trackId == copied.project->trackOrder.back(),
            "Option-drop must copy at the final pointer coordinate and preserve exact time for vertical drags");
        undo();

        const auto boundary = static_cast<float>(timeline.trackTop(1));
        timeline.mouseDown(event(begin));
        timeline.mouseDrag(event({ begin.x, boundary }));
        timeline.mouseUp(event({ begin.x, boundary }));
        require(controller_.snapshot().project->trackOrder.at(1) == controller_.snapshot().project->audioClips.at(clipId).trackId,
            "Dropping on the insertion line must create a track between the rows");
        undo();

        timeline.mouseDown(event(begin));
        timeline.mouseDrag(event(end));
        timeline.mouseUp(event({ begin.x + 70, 0 }));
        require(*controller_.snapshot().project == project, "Releasing outside the tracks must reject a previously valid preview");

        timeline.mouseDown(event(begin));
        timeline.mouseDrag(event(end));
        timeline.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        timeline.mouseUp(event(end));
        require(*controller_.snapshot().project == project, "Esc must cancel creation of the previewed track");

        {
            juce::Viewport viewport;
            viewport.setScrollBarsShown(true, true);
            viewport.setViewedComponent(&timeline, false);
            viewport.setSize(460, 185);
            timeline.refresh(viewport.getMaximumVisibleWidth(), viewport.getMaximumVisibleHeight());
            const auto visible = viewport.getViewArea();
            const juce::Point<float> edge { static_cast<float>(visible.getRight() - 3), static_cast<float>(visible.getBottom() - 3) };

            timeline.mouseDown(event(begin));
            timeline.mouseDrag(event(edge));
            require(viewport.getViewPositionX() > 0 && viewport.getViewPositionY() > 0,
                "Dragging near the viewport edge must advance both scroll axes");
            timeline.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
            require(*controller_.snapshot().project == project, "Auto-scroll must not create an edit");
        }

        const project::Id instrumentTrack = "drop-test-midi";
        const project::Id instrumentClip = "drop-test-phrase";
        auto order = project.trackOrder;
        order.push_back(instrumentTrack);
        const project::Ticks offGrid { 245 };
        require(controller_.execute(project::Apply { {
            project::Put<project::Track> { instrumentTrack, { "Drop test MIDI", project::TrackKind::midi } },
            project::SetTrackOrder { std::move(order) },
            project::Put<project::Route> { "drop-test-out", { instrumentTrack, {} } },
            project::Put<project::Pattern> { "drop-test-pattern", { { 3840 }, {} } },
            project::Put<project::MidiClip> { instrumentClip, { instrumentTrack, "drop-test-pattern", offGrid, {}, { 3840 } } }
        } }), "Cannot prepare mixed drop fixture");
        timeline.refresh(1100, 520);
        timeline.selectClip(clipId);
        const auto midiRow = project.trackOrder.size();
        const juce::Point<float> midiStart {
            static_cast<float>(Timeline::headerWidth + timeline.zoom() * project::secondsAtTicks(project, offGrid) + 24),
            timeline.trackTop(midiRow) + timeline.trackHeightAt(midiRow) / 2.0f
        };
        const juce::Point<float> midiEnd { midiStart.x, static_cast<float>(timeline.trackTop(midiRow + 1) + 24) };
        timeline.mouseDown(event(midiStart, juce::ModifierKeys::shiftModifier));
        timeline.mouseDrag(event(midiEnd));
        timeline.mouseUp(event(midiEnd));
        const auto mixed = controller_.snapshot();
        const auto& movedMidi = mixed.project->midiClips.at(instrumentClip);
        require(mixed.project->tracks.size() == project.tracks.size() + 3 && movedMidi.trackId == mixed.project->trackOrder.back()
            && movedMidi.position == offGrid && movedMidi.patternId == "drop-test-pattern"
            && mixed.project->audioClips.at(clipId).trackId == mixed.project->trackOrder.at(mixed.project->trackOrder.size() - 2)
            && timeline.selectedClips().size() == 2,
            "A mixed vertical drop must keep the off-grid positions and make separate audio and MIDI tracks");
        require(controller_.execute(project::Undo {}), "Cannot undo the mixed region drop");
        undo();
        controller_.setGridDivision(originalGrid);
    }

    void verifyMidiClipGestures()
    {
        const auto baseline = controller_.snapshot();
        controller_.addMidiTrack();
        const auto firstTrack = controller_.snapshot().project->trackOrder.back();
        controller_.addMidiTrack();
        const auto secondTrack = controller_.snapshot().project->trackOrder.back();
        const project::Id clipId = "timeline-midi";
        require(controller_.editMidi(project::CreateMidiClip { clipId, "timeline-pattern", firstTrack, {}, { 3840 } },
            controller_.snapshot()), "Timeline MIDI fixture creation failed");
        const auto original = controller_.snapshot();

        Timeline timeline(controller_);
        timeline.refresh(1100, 520);
        const auto row = [&](std::size_t index) { return static_cast<float>(timeline.trackTop(index) + timeline.trackHeightAt(index) / 2); };
        const auto pixelsPerSecond = static_cast<float>(timeline.zoom());
        const juce::Point<float> ruler { Timeline::headerWidth + pixelsPerSecond, static_cast<float>(timeline.rulerHeight() - 10) };
        const juce::Point<float> emptyLane { 950, row(0) }, midiBody { Timeline::headerWidth + 40.0f, row(2) };
        const auto event = [&](juce::Point<float> position, juce::Point<float> down) {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline,
                now, down, now, 1, position != down);
        };
        const auto click = [&](juce::Point<float> point) {
            timeline.mouseDown(event(point, point));
            timeline.mouseUp(event(point, point));
        };
        const auto playheadAt = [&](double seconds) { return std::abs(controller_.positionSeconds() - seconds) < 0.001; };

        controller_.seek(0);
        click(emptyLane);
        require(playheadAt(0), "An empty track lane moved the playhead");
        click({ 100, 20 });
        require(playheadAt(0), "The track header moved the playhead");
        timeline.mouseDown(event(ruler, ruler));
        timeline.mouseDrag(event(ruler.translated(pixelsPerSecond, 0), ruler));
        timeline.mouseUp(event(ruler.translated(pixelsPerSecond, 0), ruler));
        require(playheadAt(0), "A ruler drag moved the playhead");
        click(ruler);
        require(playheadAt(1), "The ruler click did not seek to one second");

        const auto playhead = ruler.translated(5, 0);
        require(timeline.getMouseCursor() == juce::MouseCursor::NormalCursor && !timeline.getMouseClickGrabsKeyboardFocus(),
            "The timeline replaced the pointer or enabled automatic click focus");
        click(playhead);
        require(playheadAt(1), "Clicking the playhead moved it to the edge of its handle");

        const auto held = playhead.translated(pixelsPerSecond, 0);
        const auto released = held.translated(pixelsPerSecond, 30);
        timeline.mouseDown(event(playhead, playhead));
        timeline.mouseDrag(event(held, playhead));
        require(playheadAt(2), "The playhead did not follow the drag while held");
        timeline.mouseUp(event(released, playhead));
        require(playheadAt(3) && controller_.snapshot().revision == original.revision,
            "Releasing the playhead outside the ruler lost its position or changed the project");

        const auto movedPlayhead = released.withY(playhead.y);
        const auto beforeStart = movedPlayhead.withX(Timeline::headerWidth - pixelsPerSecond);
        timeline.mouseDown(event(movedPlayhead, movedPlayhead));
        timeline.mouseDrag(event(beforeStart, movedPlayhead));
        timeline.mouseUp(event(beforeStart, movedPlayhead));
        require(playheadAt(0), "Dragging the playhead before the timeline did not stop at zero");
        click(ruler);

        click(midiBody);
        require(timeline.selectedClip() == clipId && playheadAt(1), "Selecting a MIDI clip moved the playhead or lost selection");
        require(controller_.snapshot().revision == original.revision, "Selecting a MIDI clip created an edit");
        timeline.refresh(1100, 520);
        require(timeline.selectedClip() == clipId, "MIDI selection was lost on refresh");
        project::Id opened;
        timeline.onMidiEdit = [&](project::Id id) { opened = std::move(id); };
        timeline.mouseDoubleClick(event(midiBody, midiBody));
        require(opened == clipId && playheadAt(1), "Double-click did not open the MIDI clip in the piano roll");

        const juce::Point<float> movedBody { midiBody.x + pixelsPerSecond, row(3) };
        timeline.mouseDown(event(midiBody, midiBody));
        timeline.mouseDrag(event(movedBody, midiBody));
        require(controller_.snapshot().revision == original.revision, "MIDI clip preview mutated the project");
        timeline.mouseUp(event(movedBody, midiBody));
        const auto moved = controller_.snapshot();
        auto expected = *original.project;
        expected.midiClips.at(clipId).position = { 1920 };
        expected.midiClips.at(clipId).trackId = secondTrack;
        require(moved.revision == original.revision + 1 && *moved.project == expected && playheadAt(1),
            "MIDI drag did not move exactly one clip and preserve the playhead");
        require(controller_.execute(project::Undo {}) && *controller_.snapshot().project == *original.project,
            "One Undo did not restore the MIDI clip");

        timeline.mouseDown(event(midiBody, midiBody));
        timeline.mouseDrag(event(movedBody, midiBody));
        require(timeline.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)), "Escape did not cancel the MIDI clip drag");
        timeline.mouseUp(event(movedBody, midiBody));
        require(*controller_.snapshot().project == *original.project && playheadAt(1), "Cancelled MIDI clip drag changed the project");

        for (int index = 0; index < 3; ++index) require(controller_.execute(project::Undo {}), "MIDI clip fixture cleanup Undo failed");
        require(*controller_.snapshot().project == *baseline.project, "MIDI clip fixture changed the audio project");
    }

    struct Fixture {
        juce::File folder;
        ~Fixture() { folder.deleteRecursively(); }
    } fixture_ { juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-workflow-" + juce::Uuid().toString()) };
    juce::File folder_;
    DesktopController controller_;
    std::function<void(bool, juce::String)> completion_;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 2 };
    std::unique_ptr<juce::AudioThumbnail> thumbnail_;
    project::ProjectSnapshot beforeDrop_, beforeNormalize_;
    double normalizationGain_ = 0.0;
    project::Id generation_;
    int phase_ = 0;
    storage::StoredProject foreignSong_;
    bool missingReported_ = false;
    juce::uint32 started_ = juce::Time::getMillisecondCounter();
};

}

std::unique_ptr<juce::Timer> startWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<Workflow>(std::move(completion));
}

}
