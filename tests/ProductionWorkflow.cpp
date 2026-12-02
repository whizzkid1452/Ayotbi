#include "ProductionWorkflow.h"

#include "desktop/PianoRoll.h"
#include "desktop/Workspace.h"
#include "engine/DeviceUpdates.h"
#include "project/AudioClipEdit.h"
#include "render/RenderJob.h"
#include "storage/JuceFilePath.h"

#include <array>
#include <atomic>
#include <chrono>
#include <thread>

namespace ayotbi::desktop::testing {
namespace te = tracktion::engine;

namespace {

constexpr int rate = 48000;
constexpr int blockSize = 256;

void require(bool condition, std::string message)
{
    if (!condition) throw std::runtime_error(std::move(message));
}

void makeSample(const juce::File& destination, float amplitude)
{
    juce::WavAudioFormat format;
    auto stream = destination.createOutputStream();
    require(stream != nullptr, "Cannot create sample file");
    std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.release(), rate, 1, 24, {}, 0));
    require(writer != nullptr, "Cannot write sample header");

    juce::AudioBuffer<float> audio(1, 2400);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        audio.setSample(0, i, amplitude * (1.0f - static_cast<float>(i) / audio.getNumSamples()));
    require(writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()), "Cannot write sample");
}

juce::AudioBuffer<float> readAudio(const juce::File& file)
{
    juce::WavAudioFormat wav;
    auto stream = file.createInputStream();
    require(stream != nullptr, "Missing WAV: " + file.getFileName().toStdString());
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
    require(reader && std::abs(reader->sampleRate - rate) < 0.001 && reader->lengthInSamples > 0 && reader->lengthInSamples <= rate * 6,
        "Unexpected WAV format or duration");
    juce::AudioBuffer<float> audio(1, static_cast<int>(reader->lengthInSamples));
    require(reader->read(&audio, 0, audio.getNumSamples(), 0, true, false), "Cannot decode recorded audio");
    return audio;
}

std::array<int, 3> peaks(const juce::AudioBuffer<float>& audio)
{
    std::vector<int> result;
    int peak = -1;
    for (int i = 0; i < audio.getNumSamples(); ++i) {
        const auto level = std::abs(audio.getSample(0, i));
        if (level > 0.08f) {
            if (peak < 0 || level > std::abs(audio.getSample(0, peak))) peak = i;
        } else if (peak >= 0) {
            result.push_back(peak);
            peak = -1;
        }
    }
    require(result.size() == 3, "Expected three separate recorded attacks, got " + std::to_string(result.size()));
    return { result[0], result[1], result[2] };
}

}

struct ProductionAudioDriver {
    enum class Signal { silent, drums, vocal, listen };

    explicit ProductionAudioDriver(DesktopController& controller)
        : host(controller.engine_->getDeviceManager().getHostedAudioDeviceInterface())
    {
        te::HostedAudioDeviceInterface::Parameters config;
        config.sampleRate = rate;
        config.blockSize = blockSize;
        config.inputChannels = 2;
        config.outputChannels = 2;
        host.initialise(config);
        host.prepareToPlay(rate, blockSize);
        engine::flushDeviceUpdates(*controller.engine_);
        auto& devices = controller.engine_->getDeviceManager();
        require(devices.deviceManager.getCurrentAudioDeviceType() == "Hosted Device", "Expected a virtual device");
        for (auto& input : devices.getMidiInDevices())
            if (te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*input)) midi = input->getDeviceID();
        require(midi.isNotEmpty(), "Hosted MIDI input missing");
        controller.devicesReady_ = true;

        thread = std::thread([this] {
            juce::AudioBuffer<float> audio(2, blockSize);
            juce::MidiBuffer events;
            auto next = std::chrono::steady_clock::now();
            auto active = Signal::silent;
            int block = 0;
            while (!stopping.load()) {
                const auto requested = signal.load();
                if (requested != active) { active = requested; block = 0; }

                audio.clear();
                events.clear();
                if (active == Signal::drums) {
                    for (auto [start, note] : { std::pair { 20, 36 }, std::pair { 65, 38 } }) {
                        if (block == start) events.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(120)), 0);
                        if (block == start + 12) events.addEvent(juce::MidiMessage::noteOff(1, note), 0);
                    }
                }
                if (active == Signal::vocal && (block == 45 || block == 125 || block == 205)) {
                    for (int i = 0; i < blockSize; ++i)
                        audio.setSample(0, i, 0.45f * (1.0f - std::abs(i - 128) / 128.0f));
                }

                host.processBlock(audio, events);
                if (active == Signal::listen && audio.getMagnitude(0, blockSize) > 0.01f) heard.store(true);
                finishedBlocks.store(++block);
                running.store(active);
                next += std::chrono::nanoseconds(static_cast<long long>(blockSize) * 1000000000 / rate);
                std::this_thread::sleep_until(next);
            }
        });
    }

    ~ProductionAudioDriver()
    {
        stopping.store(true);
        if (thread.joinable()) thread.join();
    }

    // The input is entirely generated in memory. Enter the same controller recording path as a granted microphone.
    void startAudio(DesktopController& controller, const project::Id& track) const
    {
        auto& devices = controller.engine_->getDeviceManager().deviceManager;
        const auto name = devices.getCurrentAudioDevice()->getName();
        controller.startPermittedInput({ devices.getCurrentAudioDeviceType(), name, name, 2, rate, blockSize },
            { track }, true, false, std::nullopt);
    }

    bool delivered(Signal expected, int blocks) const { return running.load() == expected && finishedBlocks.load() >= blocks; }

    te::HostedAudioDeviceInterface& host;
    juce::String midi;
    std::atomic<Signal> signal { Signal::silent }, running { Signal::silent };
    std::atomic<int> finishedBlocks { 0 };
    std::atomic<bool> heard { false };
    std::atomic<bool> stopping { false };
    std::thread thread;
};

namespace {

class ProductionWorkflow final : public juce::Timer {
public:
    explicit ProductionWorkflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    {
        try {
            require(root_.createDirectory().wasOk() && exports_.createDirectory().wasOk(), "Cannot create temporary project");
            Workspace::settingsFolder = "Ayotbi Production " + juce::Uuid().toString();
            juce::PropertiesFile::Options preferences;
            preferences.applicationName = "Ayotbi";
            preferences.filenameSuffix = "settings";
            preferences.folderName = Workspace::settingsFolder;
            preferences.osxLibrarySubFolder = "Application Support";
            settingsFile_ = preferences.getDefaultFile();
            workspace_ = std::make_unique<Workspace>(song_);
            workspace_->setSize(Workspace::defaultWidth, Workspace::defaultHeight);
            workspace_->addToDesktop(juce::ComponentPeer::windowHasTitleBar);
            workspace_->setVisible(true);
            juce::Process::makeForegroundProcess();
            workspace_->toFront(true);

            auto& controller = workspace_->controller();
            controller.addAudioTrack();
            controller.addMidiTrack();
            controller.addAudioTrack();
            const auto tracks = controller.snapshot().project->trackOrder;
            require(tracks.size() == 3, "Expected three tracks in a new song");
            sample_ = tracks[0]; beat_ = tracks[1]; vocal_ = tracks[2];
            makeSample(kick_, 0.30f);
            makeSample(snare_, -0.35f);
            controller.importFile(kick_, DesktopController::ImportPlacement { sample_, { 960 } });
            startTimerHz(40);
        } catch (const std::exception& error) {
            juce::MessageManager::callAsync([this, message = juce::String::fromUTF8(error.what())] { completion_(false, message); });
        }
    }

    ~ProductionWorkflow() override
    {
        stopTimer();
        driver_.reset();
        workspace_.reset();
        if (settingsFile_ != juce::File {}) settingsFile_.getParentDirectory().deleteRecursively();
        root_.deleteRecursively();
    }

private:
    using Signal = ProductionAudioDriver::Signal;
    enum class Phase { placement, kick, snare, midi, midiStopped, record, audioStopped, saved, reopened, rendered, listen, heard, editable };

    void checkPanelLayout()
    {
        auto& w = *workspace_;
        const auto size = w.getLocalBounds();
        w.setSize(1100, 620);
        w.showSidebar(SidebarView::browser);
        w.startControl();
        w.showAssistant();
        w.openDetail(Workspace::DetailTab::mixer);
        auto* sidebar = w.findChildWithID("workspace-sidebar");
        auto* assistant = w.findChildWithID("workspace-assistant");
        auto* arrangement = w.findChildWithID("workspace-arrangement");
        auto* detail = w.findChildWithID("workspace-detail");
        require(sidebar && assistant && arrangement && detail, "Workspace panels not found");
        require(sidebar->getWidth() > 0 && assistant->getWidth() > 0 && detail->isVisible(), "Workspace panels did not open independently");
        require(assistant->getX() == arrangement->getRight() && assistant->getRight() == w.getWidth()
            && assistant->getBottom() == detail->getBottom(), "AI panel is not on the right of arrangement and dock");

        const auto drag = [&](const char* id, int delta) {
            auto* handle = dynamic_cast<ResizeHandle*>(w.findChildWithID(id));
            require(handle && handle->isVisible(), "Resize handle is not available");
            handle->onDragStart();
            handle->onDrag(delta);
            handle->onDragEnd();
        };
        auto* chat = assistant->findChildWithID("ai-chat-panel");
        auto* prompt = chat ? dynamic_cast<juce::TextEditor*>(chat->findChildWithID("ai-edit-input")) : nullptr;
        require(prompt, "AI chat prompt is missing");
        prompt->setText("Unsubmitted draft", false);
        const auto assistantBounds = assistant->getBounds();
        drag("resize-sidebar", -1000);
        require(sidebar->getWidth() == 0 && w.sidebarView() == SidebarView::none, "Sidebar could not fully collapse");
        require(assistant->getBounds() == assistantBounds, "Sidebar resize changed the AI panel");
        drag("resize-sidebar", 180);
        require(sidebar->getWidth() == 180 && w.sidebarView() == SidebarView::browser, "Collapsed sidebar could not be reopened by dragging");

        const auto arrangementHeight = arrangement->getHeight();
        drag("resize-detail", 1000);
        require(!detail->isVisible() && arrangement->getHeight() > arrangementHeight && assistant->getBounds() == assistantBounds,
            "Collapsed detail dock did not give its space back independently");
        drag("resize-detail", -160);
        require(detail->isVisible() && detail->getHeight() == 122, "Collapsed detail dock could not be reopened by dragging");

        const auto detailHeight = detail->getHeight();
        const auto arrangementWidth = arrangement->getWidth();
        drag("resize-assistant", assistant->getWidth() - 2);
        require(!assistant->isVisible() && assistant->getWidth() == 0 && arrangement->getWidth() > arrangementWidth
            && detail->getHeight() == detailHeight, "AI panel could not fully collapse independently");
        drag("resize-assistant", -350);
        require(assistant->isVisible() && assistant->getWidth() == 350 && detail->getHeight() == detailHeight,
            "Collapsed AI panel could not be reopened by dragging");
        w.openDetail(Workspace::DetailTab::clip);
        require(assistant->isVisible() && assistant->getWidth() == 350, "Switching detail tabs closed the AI panel");
        require(assistant->findChildWithID("ai-chat-panel") == chat && prompt->getText() == "Unsubmitted draft",
            "Resizing or switching detail tabs discarded the chat draft");
        require(arrangement->getWidth() >= 480, "Resizing panels hid the arrangement");
        drag("resize-assistant", 1000);
        w.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        w.setSize(size.getWidth(), size.getHeight());
    }

    void checkKeyboard(DesktopController& controller)
    {
        workspace_->toFront(true);
        auto& timeline = workspace_->timeline();
        timeline.selectTrack(sample_);
        timeline.grabKeyboardFocus();
        require(timeline.hasKeyboardFocus(false), "Arrangement did not acquire keyboard focus");
        require(timeline.keyPressed(juce::KeyPress(juce::KeyPress::downKey)) && timeline.selectedTrack() == beat_, "Arrow did not select the drum track");
        require(timeline.keyPressed(juce::KeyPress(juce::KeyPress::rightKey)) && timeline.selectedClips().size() == 1, "Cannot select recorded MIDI clip");
        const auto clip = *timeline.selectedClips().begin();
        const auto initial = controller.snapshot().project;
        const auto nudge = juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys::altModifier, 0);
        require(timeline.keyPressed(nudge) && controller.snapshot().project->midiClips.at(clip).position > initial->midiClips.at(clip).position,
            "Option+Right did not move the recorded clip");
        require(controller.execute(project::Undo {}) && *controller.snapshot().project == *initial, "Could not undo keyboard clip movement");
        require(timeline.getAccessibilityHandler()->getTitle().contains("MIDI"), "Timeline accessibility name is missing the clip type");
        require(workspace_->keyPressed(juce::KeyPress('P')), "P did not focus the piano roll");

        auto* roll = dynamic_cast<PianoRoll*>(juce::Component::getCurrentlyFocusedComponent());
        require(roll && roll->clipId() == clip, "Piano roll did not receive keyboard focus");
        require(roll->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)) && roll->selectedNotes().size() == 1, "Cannot select a recorded note");
        const auto& pattern = initial->midiClips.at(clip).patternId;
        const auto note = *roll->selectedNotes().begin();
        require(roll->keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::altModifier, 0)) && controller.snapshot().project->patterns.at(pattern).notes.at(note).pitch
            == initial->patterns.at(pattern).notes.at(note).pitch + 1, "Option+Up did not transpose the selected note");
        require(roll->getAccessibilityHandler()->getTitle().contains(juce::String::fromUTF8("박")), "Missing note position in accessibility name");
        require(controller.execute(project::Undo {}) && *controller.snapshot().project == *initial, "Cannot restore original performance");
        require(workspace_->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && timeline.hasKeyboardFocus(false), "Escape did not return focus to the arrangement");
    }

    void correctTake(DesktopController& controller)
    {
        auto source = controller.snapshot();
        const auto take = std::ranges::find_if(source.project->audioClips, [&](const auto& entry) { return entry.second.trackId == vocal_; });
        require(take != source.project->audioClips.end(), "No audio take was published");
        const auto id = take->first;
        const auto clip = take->second;
        storage::ProjectStore store(storage::filePath(song_));
        const auto path = store.contentPath(storage::ContentKind::audio, clip.assetHash);
        const auto attacks = peaks(readAudio(storage::juceFile(path)));
        for (std::size_t i = 0; i < targets_.size(); ++i) {
            const auto seconds = project::audioClipSecondsAtSample(*source.project, clip, attacks[i] - clip.sourceOffset.value);
            const auto target = project::ticksAtSeconds(*source.project, seconds);
            require(target.has_value(), "Cannot map recorded attack to song time");
            targets_[i] = *target;
        }
        targets_[1].value -= source.project->ticksPerQuarter / 8;
        for (const auto i : std::array<std::size_t, 3> { 0, 2, 1 }) {
            source = controller.snapshot();
            require(controller.applyClipCommands(project::planWarpMarker(*source.project, id, { attacks[i] }, targets_[i]), source),
                "Cannot pin or move a recorded attack");
        }
        saved_ = controller.snapshot().project;
        controller.save();
    }

    void step()
    {
        auto& controller = workspace_->controller();
        const auto source = controller.snapshot();
        require(juce::Time::getMillisecondCounterHiRes() - began_ < 65000, "Timed out in step " + std::to_string(static_cast<int>(phase_)));
        if (controller.busy() || controller.recoveryWriting()) return;
        switch (phase_) {
        case Phase::placement:
            if (!workspace_->getPeer()->isFocused()) return;
            require(source.project->audioClips.size() == 1 && source.project->audioClips.begin()->second.trackId == sample_
                && source.project->audioClips.begin()->second.position.value == 960, "Sample placement differs");
            controller.assignPadSample(kick_, beat_, 36, source);
            phase_ = Phase::kick;
            break;
        case Phase::kick:
            require(source.project->tracks.at(beat_).drumPads.contains(36), "Kick assignment failed");
            controller.assignPadSample(snare_, beat_, 38, source);
            phase_ = Phase::snare;
            break;
        case Phase::snare:
            require(source.project->tracks.at(beat_).drumPads.size() == 2, "Snare assignment failed");
            driver_ = std::make_unique<ProductionAudioDriver>(controller);
            controller.seek(0);
            controller.startMidiInput(driver_->midi, beat_, true);
            require(controller.recording(), "Could not start MIDI recording");
            phase_ = Phase::midi;
            break;
        case Phase::midi:
            if (controller.playing()) driver_->signal = Signal::drums;
            if (!driver_->delivered(Signal::drums, 110)) return;
            controller.stopInput();
            driver_->signal = Signal::silent;
            phase_ = Phase::midiStopped;
            break;
        case Phase::midiStopped: {
            if (controller.inputActive()) return;
            require(source.project->midiClips.size() == 1, "Drum recording did not create a clip");
            const auto& notes = source.project->patterns.at(source.project->midiClips.begin()->second.patternId).notes;
            std::set<int> pitches;
            for (const auto& [id, note] : notes) pitches.insert(note.pitch);
            require(notes.size() == 2 && pitches == std::set<int> { 36, 38 }, "Recorded pad notes differ");
            checkKeyboard(controller);
            checkPanelLayout();
            controller.seek(0);
            driver_->startAudio(controller, vocal_);
            require(controller.recording(), "Could not start hosted audio capture");
            phase_ = Phase::record;
            break;
        }
        case Phase::record:
            if (controller.playing()) driver_->signal = Signal::vocal;
            if (!driver_->delivered(Signal::vocal, 245)) return;
            controller.stopInput();
            driver_->signal = Signal::silent;
            phase_ = Phase::audioStopped;
            break;
        case Phase::audioStopped:
            if (controller.inputActive()) return;
            correctTake(controller);
            phase_ = Phase::saved;
            break;
        case Phase::saved:
            require(!controller.dirty() && controller.storedDocumentHash().has_value(), "Could not save recorded and corrected song");
            controller.open(song_);
            phase_ = Phase::reopened;
            break;
        case Phase::reopened: {
            require(!controller.canUndo() && *source.project == *saved_, "Reopening changed the song");
            project::RenderSettings settings;
            settings.endSeconds = 2.5;
            settings.stems = { sample_, beat_, vocal_ };
            controller.exportAudio(settings, exports_);
            phase_ = Phase::rendered;
            break;
        }
        case Phase::rendered: {
            const auto package = controller.lastRenderFolder();
            require(package.isDirectory(), "Package missing: " + controller.renderStatus().toStdString());
            const auto verified = render::verifyPackage(package);
            require(verified.source == *saved_ && verified.sourceDocumentHash == controller.storedDocumentHash(), "Render provenance differs");
            const auto stem = [&](const project::Id& track) { return readAudio(package.getChildFile("stem-" + juce::String(track) + ".wav")); };
            const auto drums = stem(beat_);
            const auto range = drums.findMinMax(0, 0, drums.getNumSamples());
            require(range.getStart() < -0.05 && range.getEnd() > 0.05, "Expected both pad samples in drum stem");
            const auto placed = stem(sample_);
            require(placed.getMagnitude(0, rate / 2, 2400) > 0.1, "Placed sample is missing at beat two");
            const auto attacks = peaks(stem(vocal_));
            for (std::size_t i = 0; i < targets_.size(); ++i) {
                const auto frame = std::llround(rate * project::secondsAtTicks(*saved_, targets_[i]));
                require(std::abs(attacks[i] - frame) <= 2, "Corrected vocal attack is misplaced in output");
            }
            controller.openRenderedProject(package);
            phase_ = Phase::listen;
            break;
        }
        case Phase::listen:
            require(controller.renderListening() && controller.editingLocked(), "Package did not open in read-only listening");
            driver_->signal = Signal::listen;
            controller.playPause();
            phase_ = Phase::heard;
            break;
        case Phase::heard:
            if (!driver_->heard.load() || controller.positionSeconds() < 0.15) return;
            controller.stop();
            controller.open(song_);
            phase_ = Phase::editable;
            break;
        case Phase::editable:
            require(!controller.editingLocked() && *source.project == *saved_ && controller.editMixer(beat_, { -6.0 }, source)
                && controller.execute(project::Undo {}) && *controller.snapshot().project == *saved_, "Cannot resume editing after listening");
            stopTimer();
            completion_(true, "One song passed: placed WAV, recorded two pads and hosted audio, keyboard and accessibility, corrected one attack, saved and reopened, rendered three stems, listened and resumed editing.");
            break;
        }
    }

    void timerCallback() override
    {
        try { step(); }
        catch (const std::exception& error) {
            stopTimer();
            completion_(false, juce::String::fromUTF8(error.what()) + " / " + workspace_->controller().status());
        }
    }

    std::function<void(bool, juce::String)> completion_;
    juce::File root_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-production-" + juce::Uuid().toString());
    juce::File song_ = root_.getChildFile("song"), exports_ = root_.getChildFile("exports");
    juce::File kick_ = root_.getChildFile("Kick.wav"), snare_ = root_.getChildFile("Snare.wav");
    juce::File settingsFile_;
    std::unique_ptr<Workspace> workspace_;
    std::unique_ptr<ProductionAudioDriver> driver_;
    project::Id sample_, beat_, vocal_;
    std::shared_ptr<const project::Project> saved_;
    std::array<project::Ticks, 3> targets_;
    Phase phase_ = Phase::placement;
    double began_ = juce::Time::getMillisecondCounterHiRes();
};

}

std::unique_ptr<juce::Timer> startProductionWorkflow(std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<ProductionWorkflow>(std::move(completion));
}

}
