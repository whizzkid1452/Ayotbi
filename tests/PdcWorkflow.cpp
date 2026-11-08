#include "PdcWorkflow.h"
#include "storage/RecoveryStore.h"
#include "engine/TracktionProjectRuntime.h"
#include "engine/AudioRecording.h"
#include "engine/MidiRecording.h"
#include "engine/DeviceUpdates.h"
#include "plugins/PluginCatalogue.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>

namespace ayotbi::desktop::testing {
namespace {
namespace te = tracktion::engine;
void require(bool valid, const std::string& message) { if (!valid) throw std::runtime_error(message); }
template <typename T> T stored(storage::StoreResult<T> result)
{
    if (const auto* error = std::get_if<storage::StoreError>(&result)) throw std::runtime_error(error->code + ": " + error->message);
    return std::get<T>(std::move(result));
}
class Behaviour final : public te::EngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
    bool addSystemAudioIODeviceTypes() override { return false; }
    bool shouldBypassedPluginsBeRemovedFromPlaybackGraph() override { return false; }
};
class Properties final : public te::PropertyStorage {
public:
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiPdcTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};
class Workflow final : public juce::Timer {
public:
    Workflow(juce::File plugin, std::function<void(bool, juce::String)> completion) : plugin_(std::move(plugin)), completion_(std::move(completion)) { startTimerHz(100); }
    ~Workflow() override
    {
        stopTimer();
        if (wave_) { wave_->onFinished = {}; wave_->detach(); }
        if (midi_) { midi_->onFinished = {}; midi_->detach(); }
        stopAudio(); wave_.reset(); midi_.reset(); session_.reset(); engine_.reset(); folder_.deleteRecursively();
    }
private:
    engine::TracktionProjectRuntime& runtime() { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()); }
    te::ExternalPlugin& plugin(const char* id)
    {
        for (auto* track : te::getAudioTracks(runtime().edit())) for (auto* candidate : track->pluginList)
            if (candidate->state.getProperty("ayotbiId").toString() == id) if (auto* external = dynamic_cast<te::ExternalPlugin*>(candidate)) return *external;
        throw std::runtime_error("PDC plugin missing");
    }
    void changeLatency(const char* id, int delay)
    {
        auto* processor = plugin(id).getAudioPluginInstance(); bool changed = false;
        for (int index = 0; index < processor->getParameters().size(); ++index) if (processor->getHostedParameter(index)->getParameterID().toStdString() == delayParameter_) {
            processor->getHostedParameter(index)->setValueNotifyingHost(static_cast<float>(delay) / 2048); changed = true;
        }
        require(changed, "Controlled delay parameter unavailable");
        marker_ = samples_.load(std::memory_order_acquire);
    }
    void bypass(const char* id)
    {
        const auto before = session_->editor().snapshot(); auto value = before.project->plugins.at(id); value.bypassed = true;
        auto* processor = plugin(id).getAudioPluginInstance(); auto* active = &runtime();
        const auto result = session_->execute({ "bypass-" + std::string(id), before.generation, before.revision, project::Apply { { project::Put<project::Plugin> { id, value, project::PutMode::replace } } } });
        require(result.accepted && &runtime() == active && preparations_ == 1 && plugin(id).getAudioPluginInstance() == processor && !plugin(id).isEnabled(), "Bypass recreated the plugin/runtime or lost state");
        require(runtime().edit().getTransport().isPlaying(), "Bypass stopped playback"); marker_ = samples_.load(std::memory_order_acquire);
    }
    void startAudio()
    {
        stopping_.store(false); auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface();
        audio_ = std::thread([this, &hosted] {
            juce::AudioBuffer<float> audio(2, 256); juce::MidiBuffer midi; auto next = std::chrono::steady_clock::now(); int midiFrame = 0;
            while (!stopping_.load()) {
                audio.clear(); midi.clear();
                if (waveInput_.load()) for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(audio.getWritePointer(channel), 0.05f, 256);
                if (midiInput_.load()) {
                    if (midiFrame == 30) midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(95)), 37);
                    if (midiFrame == 60) midi.addEvent(juce::MidiMessage::noteOff(1, 60), 75);
                    ++midiFrame;
                }
                hosted.processBlock(audio, midi); const int offset = samples_.load(std::memory_order_relaxed);
                if (offset + 256 <= captured_.getNumSamples()) for (int channel = 0; channel < 2; ++channel) captured_.copyFrom(channel, offset, audio, channel, 0, 256);
                samples_.store(offset + 256, std::memory_order_release);
                next += std::chrono::microseconds(5333); std::this_thread::sleep_until(next);
            }
        });
    }
    void stopAudio() { stopping_.store(true); if (audio_.joinable()) audio_.join(); }
    void aligned(const juce::AudioBuffer<float>& audio, int begin, int length, double ratio)
    {
        int pulses = 0;
        for (int frame = begin; frame < begin + length; ++frame) {
            const float left = audio.getSample(0, frame), right = audio.getSample(1, frame);
            require(std::isfinite(left) && std::isfinite(right), "PDC output contains nonfinite samples");
            require(std::abs(left - right * ratio) < 0.0001, "PDC phase " + std::to_string(phase_) + " misaligned sample " + std::to_string(frame) + ": L=" + std::to_string(left) + " R=" + std::to_string(right));
            if (right > 0.2f) ++pulses;
        }
        require(pulses >= 1, "PDC alignment was checked against silence");
    }
    void checkLive(double ratio)
    {
        const int end = samples_.load(std::memory_order_acquire); aligned(captured_, end - 24000, 24000, ratio);
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDeviceType() == "Hosted Device", "PDC test opened a system driver");
    }
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create PDC test folder");
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        engine_->getPropertyStorage().setProperty(te::SettingID::hasEnabledMidiDefaultDevs, true);
        auto& manager = engine_->getPluginManager(); juce::OwnedArray<juce::PluginDescription> descriptions;
        for (auto* format : manager.pluginFormatManager.getFormats()) if (format->getName() == "VST3") format->findAllTypesForFile(descriptions, plugin_.getFullPathName());
        require(descriptions.size() == 1 && descriptions[0]->name == "Ayotbi Test Delay", "Controlled delay plugin missing");
        const auto description = *descriptions[0]; manager.knownPluginList.addType(description); const auto identity = plugins::pluginIdentity(description); registry_.emplace(identity, description);
        juce::String error; auto probe = manager.pluginFormatManager.createPluginInstance(description, 48000, 256, error); require(probe != nullptr, "Cannot instantiate controlled delay plugin");
        for (int index = 0; index < probe->getParameters().size(); ++index) {
            const auto name = probe->getParameters()[index]->getName(128); const auto id = probe->getHostedParameter(index)->getParameterID().toStdString();
            if (name == "Gain") gainParameter_ = id;
            if (name == "Delay samples") delayParameter_ = id;
        }
        require(!gainParameter_.empty() && !delayParameter_.empty(), "Controlled delay/gain IDs unavailable"); probe.reset();
        const auto file = folder_.getChildFile("pulses.wav"); juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot write PDC source"); juce::AudioBuffer<float> block(2, 4800);
        for (int start = 0; start < 48000 * 20; start += 4800) {
            block.clear(); for (int frame = 0; frame < 4800; ++frame) if ((start + frame) % 12000 == 2400) for (int channel = 0; channel < 2; ++channel) block.setSample(channel, frame, 0.25f);
            require(writer->writeFromAudioSampleBuffer(block, 0, 4800), "PDC source write failed");
        }
        writer.reset(); const auto hash = stored(store_.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project model; model.id = "pdc"; model.assets.emplace(hash, project::AudioAsset { 48000, 2, { 48000 * 20 } });
        for (const auto* id : { "a", "b", "bus", "fx", "midi" }) {
            project::Track track; track.name = id;
            const std::string name(id); if (name == "bus" || name == "fx") track.kind = project::TrackKind::bus;
            if (name == "midi") track.kind = project::TrackKind::midi;
            if (name == "a" || name == "b") { track.pan = name == "a" ? -1 : 1; track.gainDb = -6; }
            if (name != "midi") {
                const auto pluginId = name + "-delay"; track.pluginChain = { pluginId };
                const int delay = name == "a" ? 128 : name == "b" ? 768 : name == "bus" ? 256 : 512;
                model.plugins.emplace(pluginId, project::Plugin { project::PluginFormat::vst3, identity, {}, {
                    { delayParameter_, static_cast<double>(delay) / 2048 }, { gainParameter_, name == "fx" ? 0.5 : 1.0 } } });
            }
            model.tracks.emplace(id, track); model.trackOrder.push_back(id); project::Route route; route.sourceTrackId = id; if (name == "a") route.destinationTrackId = "bus";
            model.routes.emplace(name + "-out", route);
            if (name == "a" || name == "b") model.audioClips.emplace(name + "-clip", project::AudioClip { id, hash, {}, {}, { 48000 * 20 } });
        }
        model.routes.emplace("a-send", project::Route { "a", "fx", project::RouteKind::send, 0, false });
        session_ = std::make_unique<session::ProjectSession>(model, "pdc-generation", [this](const project::ProjectSnapshot& source) -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            ++preparations_; return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, source, store_, registry_));
        });
        auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface(); te::HostedAudioDeviceInterface::Parameters configuration;
        configuration.sampleRate = 48000; configuration.blockSize = 256; configuration.inputChannels = 2; configuration.outputChannels = 2; configuration.inputLatencyNumSamples = 128; configuration.outputLatencyNumSamples = 256;
        hosted.initialise(configuration); hosted.prepareToPlay(48000, 256); engine::flushDeviceUpdates(*engine_);
        wave_ = std::make_unique<engine::AudioRecording>(*engine_, diagnostics_); wave_->onFinished = [this](engine::AudioRecordingResult result) { waveResult_ = std::move(result); };
        midi_ = std::make_unique<engine::MidiRecording>(*engine_); midi_->onFinished = [this](engine::MidiRecordingResult result) { midiResult_ = std::move(result); };
        startAudio(); runtime().edit().getTransport().ensureContextAllocated();
        juce::MessageManager::callAsync([weak = juce::WeakReference(this)] {
            if (!weak) return; engine::flushDeviceUpdates(*weak->engine_); weak->runtime().edit().dispatchPendingUpdatesSynchronously();
            auto& transport = weak->runtime().edit().getTransport(); transport.looping = false; transport.play(false);
        });
    }
    void offlineAndReopen()
    {
        const auto source = session_->editor().snapshot(); auto captured = stored(storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots()));
        storage::RecoveryStore recovery(folder_.getChildFile("song").getFullPathName().toStdString()); storage::RecoveryRecord checkpoint;
        checkpoint.source = stored(storage::materialiseProjectSnapshot(captured, source, store_)); checkpoint.kind = storage::RecoveryKind::pluginSnapshot;
        const auto recoveryRecord = stored(recovery.read(stored(recovery.save(checkpoint)).sequence));
        stored(storage::saveProjectSnapshot(captured, source, store_, {})); const auto saved = stored(store_.load());
        require(*recoveryRecord.source.project == saved.project, "SQLite recovery differs from the exact captured plugin snapshot");
        require(saved.project.plugins.at("a-delay").bypassed && saved.project.plugins.at("fx-delay").bypassed, "Bypass state was not saved");
        stored(session_->open(*recoveryRecord.source.project, "pdc-reopened")); require(engine::pluginLatencyFingerprint(runtime().edit()).at("a-delay") == 1024, "Snapshot/reopen lost live latency state");
        auto& edit = runtime().edit(); const auto file = folder_.getChildFile("bypassed.wav"); te::Renderer::Parameters settings(edit);
        settings.destFile = file; settings.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat(); settings.bitDepth = 24; settings.sampleRateForAudio = 48000; settings.blockSizeForAudio = 128;
        settings.time = { tracktion::TimePosition::fromSeconds(0), tracktion::TimePosition::fromSeconds(2) }; settings.tracksToDo = te::toBitSet(te::getAllTracks(edit));
        settings.usePlugins = true; settings.useMasterPlugins = true; settings.canRenderInMono = false;
        {
            te::Edit::ScopedRenderStatus rendering(edit, true); te::Renderer::RenderTask task("Bypassed PDC render", settings, nullptr, nullptr); const auto deadline = juce::Time::getMillisecondCounterHiRes() + 10000;
            while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) require(task.errorMessage.isEmpty() && juce::Time::getMillisecondCounterHiRes() < deadline, "PDC render failed or timed out");
            require(task.errorMessage.isEmpty() && file.existsAsFile(), "PDC WAV not created");
        }
        juce::WavAudioFormat wav; std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        require(reader && reader->lengthInSamples == 96000 && reader->numChannels == 2, "PDC WAV metadata differs");
        juce::AudioBuffer<float> audio(2, 96000); require(reader->read(&audio, 0, 96000, 0, true, true), "Cannot read PDC WAV"); aligned(audio, 12000, 72000, 2);
    }
    void startWave()
    {
        runtime().edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0)); engine::AudioDeviceConfiguration configuration; configuration.channels = 1;
        const auto result = wave_->start(runtime().edit(), "a", folder_.getChildFile("takes"), configuration, true, false);
        require(result.wasOk(), result.getErrorMessage().toStdString()); waveInput_.store(true); marker_ = samples_.load(); startAudio();
    }
    void startMidi()
    {
        runtime().edit().getTransport().setPosition(tracktion::TimePosition::fromSeconds(0)); engine::flushDeviceUpdates(*engine_); juce::String input;
        for (auto& device : engine_->getDeviceManager().getMidiInDevices()) if (te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*device)) input = device->getDeviceID();
        require(input.isNotEmpty(), "Hosted MIDI input missing");
        const auto result = midi_->start(runtime().edit(), session_->editor().snapshot(), input, "midi", true); require(result.wasOk(), result.getErrorMessage().toStdString());
        midiInput_.store(true); marker_ = samples_.load(); startAudio();
    }
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() - started_ < 35000, "PDC workflow deadline exceeded");
            const int samples = samples_.load(std::memory_order_acquire);
            if (phase_ == 0) { prepare(); ++phase_; return; }
            if (phase_ >= 1 && phase_ <= 4 && samples - marker_ < 48000) return;
            switch (phase_) {
                case 1:
                    require(engine::pluginLatencyFingerprint(runtime().edit()) == project::PluginLatencySamples { { "a-delay", 128 }, { "b-delay", 768 }, { "bus-delay", 256 }, { "fx-delay", 512 } }, "Controlled initial latency settings were not applied through the host");
                    {
                        engine::InputLatencyGuard guard; guard.arm(runtime().edit()); const auto baseline = engine::pluginLatencyFingerprint(runtime().edit());
                        plugin("a-delay").getAudioPluginInstance()->updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withLatencyChanged(true));
                        require(guard.changed() && guard.poll(runtime().edit()) && engine::pluginLatencyFingerprint(runtime().edit()) == baseline, "Transient host latency notification was lost before polling");
                        guard.reset(); require(!guard.changed(), "Input latency listener did not detach/reset");
                    }
                    checkLive(1.5); changeLatency("a-delay", 1024); ++phase_; break;
                case 2:
                    require(std::abs(plugin("a-delay").getLatencySeconds() - 1024.0 / 48000) < 0.000001, "Native latency notification did not update the plugin graph");
                    checkLive(1.5); bypass("a-delay"); ++phase_; break;
                case 3: {
                    checkLive(1.5); bypass("fx-delay"); const auto source = session_->editor().snapshot(); auto* processor = plugin("a-delay").getAudioPluginInstance();
                    const auto* context = runtime().edit().getTransport().getCurrentPlaybackContext();
                    storage::RecoveryRecord checkpoint; checkpoint.source = source;
                    (void)stored(storage::RecoveryStore(folder_.getChildFile("song").getFullPathName().toStdString()).save(checkpoint));
                    stored(session_->checkpoint(source, "pdc-checkpoint"));
                    require(preparations_ == 1 && processor == plugin("a-delay").getAudioPluginInstance()
                        && context == runtime().edit().getTransport().getCurrentPlaybackContext() && runtime().edit().getTransport().isPlaying()
                        && runtime().pluginSnapshots().runtime().identity.generation == "pdc-checkpoint", "Checkpoint interrupted/recreated live runtime or mismatched plugin capture identity");
                    ++phase_; break;
                }
                case 4: checkLive(2); runtime().stop(); ++phase_; break;
                case 5:
                    if (runtime().edit().getTransport().isPlaying() || runtime().edit().getTransport().isStopping()) return;
                    stopAudio(); offlineAndReopen(); beforeInput_ = session_->editor().snapshot(); startWave(); ++phase_; break;
                case 6:
                    if (samples - marker_ < 24000) return;
                    require(wave_->recording() && runtime().edit().getTransport().isRecording(), "Wave latency guard test never recorded");
                    changeLatency("b-delay", 1536); ++phase_; break;
                case 7:
                    if (!waveResult_) return;
                    require(waveResult_->fault == engine::RecordingFault::pluginLatencyChanged && !waveResult_->takes.empty() && waveResult_->takes.front().file.existsAsFile(), "Wave latency change did not stop with the original take preserved");
                    {
                        juce::WavAudioFormat wav; std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(waveResult_->takes.front().file.createInputStream().release(), true));
                        require(reader && reader->sampleRate == 48000 && reader->lengthInSamples > 4096, "Interrupted WAV cannot be reopened");
                        juce::AudioBuffer<float> audio(1, 4096); require(reader->read(&audio, 0, 4096, 0, true, false) && audio.getMagnitude(0, 4096) > 0.04f, "Interrupted WAV lost actual input samples");
                    }
                    wave_->detach(); stopAudio(); waveInput_.store(false); startMidi(); ++phase_; break;
                case 8:
                    if (samples - marker_ < 30000) return;
                    require(midi_->recording() && runtime().edit().getTransport().isRecording(), "MIDI latency guard test never recorded"); changeLatency("b-delay", 256); ++phase_; break;
                case 9:
                    if (!midiResult_) return;
                    require(midiResult_->error && midiResult_->error->code == "midi_latency_changed" && midiResult_->interrupted && midiResult_->commands.commands.empty() && !midiResult_->backups.empty(), "MIDI latency change published uncertain notes or lost its original SMF");
                    require(midiResult_->backups.front().bytes.size() > 16 && std::string(midiResult_->backups.front().bytes.data(), 4) == "MThd", "Preserved MIDI backup is invalid");
                    {
                        const auto& bytes = midiResult_->backups.front().bytes; juce::MemoryInputStream stream(bytes.data(), bytes.size(), false); juce::MidiFile file;
                        require(file.readFrom(stream), "Interrupted MIDI backup cannot be decoded"); int notes = 0;
                        for (int track = 0; track < file.getNumTracks(); ++track) for (int event = 0; event < file.getTrack(track)->getNumEvents(); ++event) if (file.getTrack(track)->getEventPointer(event)->message.isNoteOn()) ++notes;
                        require(notes >= 1, "Interrupted MIDI backup lost actual note input");
                    }
                    midi_->detach(); stopAudio(); require(session_->editor().snapshot().project == beforeInput_.project && session_->editor().snapshot().revision == beforeInput_.revision, "Interrupted input changed model or Undo");
                    stopTimer(); completion_(true, "Real-time PDC across parallel bus/send paths, latency changes, dry-latency bypass, retained instances, snapshot/reopen/offline render, and audio/MIDI latency-change interruption passed"); ++phase_; break;
                default: break;
            }
        } catch (const std::exception& error) { stopTimer(); stopAudio(); completion_(false, juce::String::fromUTF8(error.what())); }
    }
    juce::File plugin_; std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-pdc-" + juce::Uuid().toString());
    storage::ProjectStore store_ { std::filesystem::u8path(folder_.getChildFile("song").getFullPathName().toStdString()) };
    engine::RecordingDiagnostics diagnostics_; std::unique_ptr<te::Engine> engine_; engine::PluginRegistry registry_;
    std::unique_ptr<session::ProjectSession> session_; std::unique_ptr<engine::AudioRecording> wave_; std::unique_ptr<engine::MidiRecording> midi_;
    std::optional<engine::AudioRecordingResult> waveResult_; std::optional<engine::MidiRecordingResult> midiResult_; project::ProjectSnapshot beforeInput_;
    juce::AudioBuffer<float> captured_ { 2, 48000 * 30 }; std::atomic<int> samples_ { 0 }; std::atomic_bool stopping_ { false }, waveInput_ { false }, midiInput_ { false }; std::thread audio_;
    int phase_ = 0, marker_ = 0, preparations_ = 0; double started_ = juce::Time::getMillisecondCounterHiRes();
    std::string delayParameter_, gainParameter_;
    JUCE_DECLARE_WEAK_REFERENCEABLE(Workflow)
};
}
std::unique_ptr<juce::Timer> startPdcWorkflow(juce::File plugin, std::function<void(bool, juce::String)> completion) { return std::make_unique<Workflow>(std::move(plugin), std::move(completion)); }
}
