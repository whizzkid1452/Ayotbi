#include "MixerWorkflow.h"
#include "engine/TracktionProjectRuntime.h"
#include "engine/DeviceUpdates.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

namespace ayotbi::desktop::testing {
namespace {
namespace te = tracktion::engine;
constexpr int audioBlockSize = 256;

void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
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
};
class Properties final : public te::PropertyStorage {
public:
    explicit Properties(juce::File folder) : PropertyStorage("AyotbiMixerTest"), folder_(std::move(folder)) {}
    juce::File getAppCacheFolder() override { return folder_; }
    juce::File getAppPrefsFolder() override { return folder_; }
private:
    juce::File folder_;
};
class MixerWorkflow final : public juce::Timer {
public:
    explicit MixerWorkflow(std::function<void(bool, juce::String)> completion) : completion_(std::move(completion))
    {
        try { prepare(); startTimerHz(100); }
        catch (const std::exception& error) { juce::MessageManager::callAsync([this, report = juce::String::fromUTF8(error.what())] { completion_(false, report); }); }
    }
    ~MixerWorkflow() override { stopTimer(); stopAudio(); session_.reset(); engine_.reset(); folder_.deleteRecursively(); }
private:
    engine::TracktionProjectRuntime& runtime() { return dynamic_cast<engine::TracktionProjectRuntime&>(session_->runtime()); }
    void stopAudio() { stopping_.store(true); if (audio_.joinable()) audio_.join(); }
    void prepare()
    {
        require(folder_.createDirectory().wasOk(), "Cannot create mixer test folder");
        engine_ = std::make_unique<te::Engine>(std::make_unique<Properties>(folder_.getChildFile("engine")), nullptr, std::make_unique<Behaviour>());
        engine_->getPropertyStorage().setProperty(te::SettingID::hasEnabledMidiDefaultDevs, true);
        const auto file = folder_.getChildFile("dc.wav"); juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(file.createOutputStream().release(), 48000, 2, 24, {}, 0));
        require(writer != nullptr, "Cannot create DC fixture writer");
        juce::AudioBuffer<float> block(2, 4800);
        for (int channel = 0; channel < 2; ++channel) juce::FloatVectorOperations::fill(block.getWritePointer(channel), 0.25f, 4800);
        for (int index = 0; index < 100; ++index) require(writer->writeFromAudioSampleBuffer(block, 0, 4800), "DC fixture write failed");
        writer.reset(); const auto hash = stored(store_.importContent(storage::ContentKind::audio, file.getFullPathName().toStdString()));
        project::Project project; project.id = "mixer"; project.name = "Mixer";
        project.assets.emplace(hash, project::AudioAsset { 48000, 2, { 480000 } });
        for (const auto* id : { "a", "b" }) {
            project.tracks.emplace(id, project::Track { id }); project.trackOrder.push_back(id);
            project.routes.emplace(std::string(id) + "-out", project::Route { id });
            project.audioClips.emplace(std::string(id) + "-clip", project::AudioClip { id, hash, {}, {}, { 480000 } });
        }
        original_ = project;
        session_ = std::make_unique<session::ProjectSession>(project, "mixer-generation", [this](const project::ProjectSnapshot& source)
            -> storage::StoreResult<std::unique_ptr<session::ProjectRuntime>> {
            ++preparations_;
            return std::unique_ptr<session::ProjectRuntime>(std::make_unique<engine::TracktionProjectRuntime>(*engine_, source, store_, engine::PluginRegistry {}));
        });
        auto& hosted = engine_->getDeviceManager().getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters parameters;
        parameters.sampleRate = 48000; parameters.blockSize = audioBlockSize; parameters.inputChannels = 0; parameters.outputChannels = 2;
        hosted.initialise(parameters); hosted.prepareToPlay(48000, audioBlockSize);
        require(engine_->getDeviceManager().deviceManager.getCurrentAudioDeviceType() == "Hosted Device", "Mixer test opened a physical driver");
        edit_ = &runtime().edit();
        engine_->getDeviceManager().deviceManager.sendChangeMessage();
        engine::flushDeviceUpdates(*engine_);
        (void)runtime().readLevels("a"); (void)runtime().readLevels("b");
        edit_->dispatchPendingUpdatesSynchronously();

        audio_ = std::thread([this, &hosted] {
            juce::AudioBuffer<float> audio(2, audioBlockSize); juce::MidiBuffer midi; auto next = std::chrono::steady_clock::now();
            while (!stopping_.load()) {
                audio.clear(); midi.clear(); hosted.processBlock(audio, midi);
                const int offset = count_.load(std::memory_order_relaxed);
                if (offset + audioBlockSize <= capture_.getNumSamples()) {
                    for (int channel = 0; channel < 2; ++channel) capture_.copyFrom(channel, offset, audio, channel, 0, audioBlockSize);
                    count_.store(offset + audioBlockSize, std::memory_order_release);
                }
                next += std::chrono::microseconds(5333); std::this_thread::sleep_until(next);
            }
        });
        edit_->getTransport().ensureContextAllocated();
        juce::MessageManager::callAsync([this] {
            engine::flushDeviceUpdates(*engine_); edit_->dispatchPendingUpdatesSynchronously();
            edit_->getTransport().looping = false; edit_->getTransport().play(false); (void)runtime().readLevels({});
        });
    }
    void apply(project::EditAction action, std::optional<project::Id> group = {})
    {
        marker_ = count_.load(std::memory_order_acquire);
        const auto source = session_->editor().snapshot();
        const auto result = session_->execute({ "edit-" + std::to_string(++requests_), source.generation, source.revision, std::move(action), 1, group });
        require(result.accepted, result.errors.empty() ? "Mixer edit failed" : result.errors.front().message);
        require(&runtime().edit() == edit_ && preparations_ == 1 && edit_->getTransport().isPlaying(), "Mixer update rebuilt the graph or stopped playback");
        require(runtime().pluginSnapshots().runtime().identity.revision == session_->editor().snapshot().revision, "Mixer runtime revision differs from the model");
    }
    void setTrack(double gain, double pan = 0, bool mute = false, bool solo = false, std::optional<project::Id> group = {})
    {
        auto track = session_->editor().snapshot().project->tracks.at("a"); track.gainDb = gain; track.pan = pan; track.muted = mute; track.solo = solo;
        apply(project::Apply { { project::Put<project::Track> { "a", track, project::PutMode::replace } } }, group);
    }
    void setMaster(double gain)
    {
        const auto source = session_->editor().snapshot();
        apply(project::Apply { { project::SetSettings { source.project->name, source.project->ticksPerQuarter, source.project->sampleRateHz, gain } } });
    }
    void output(double left, double right)
    {
        const int end = count_.load(std::memory_order_acquire);
        for (int channel = 0; channel < 2; ++channel) {
            double total = 0;
            for (int sample = end - 512; sample < end; ++sample) total += capture_.getSample(channel, sample);
            const double expected = channel == 0 ? left : right;
            require(std::abs(total / 512 - expected) < 0.002,
                "Mixer output differs (playing=" + std::to_string(edit_->getTransport().isPlaying()) + ", position=" + std::to_string(edit_->getTransport().getPosition().inSeconds()) + ") at phase " + std::to_string(phase_) + " channel " + std::to_string(channel) + ": " + std::to_string(total / 512));
        }
    }
    void verifyRamp(double before, double after)
    {
        const int end = count_.load(std::memory_order_acquire); double jump = 0; int intermediate = 0, rampSamples = 0;
        for (int sample = marker_ + 1; sample < end; ++sample) {
            const double value = capture_.getSample(0, sample);
            const auto difference = std::abs(value - capture_.getSample(0, sample - 1));
            jump = std::max(jump, difference); if (difference > 0.0000001) ++rampSamples;
            if (value > std::min(before, after) + 0.002 && value < std::max(before, after) - 0.002) ++intermediate;
        }
        require(jump < 0.001 && intermediate > 1800 && std::abs(rampSamples - 2400) <= 2,
            "Mixer transition differs from 50ms: changed samples=" + std::to_string(rampSamples) + ", maximum jump=" + std::to_string(jump));
    }
    void timerCallback() override
    {
        try {
            require(juce::Time::getMillisecondCounterHiRes() - started_ < 15000, "Mixer workflow exceeded deadline");
            const int samples = count_.load(std::memory_order_acquire);
            if (phase_ == 0 && samples < 24000) return;
            if (phase_ > 0 && phase_ < 14 && samples - marker_ < 4864) return;

            if (phase_ < 14 && !meterWindowReady(samples)) return;
            const auto a = runtime().readLevels("a"), b = runtime().readLevels("b"), master = runtime().readLevels({});

            const double quiet = 0.25 * std::pow(10.0, -6.0 / 20), quieter = 0.25 * std::pow(10.0, -9.0 / 20);
            switch (phase_) {
                case 0:
                    output(0.5, 0.5);
                    require(std::abs(a.decibels[0] + 12.0412) < 0.1 && std::abs(master.decibels[0] + 6.0206) < 0.1 && !master.overloaded, "Post-fader/master meters are incorrect or falsely clipped");
                    setTrack(-6, 0, false, false, "gain-gesture"); ++phase_; break;
                case 1:
                    output(quiet + 0.25, quiet + 0.25); verifyRamp(0.5, quiet + 0.25);
                    require(std::abs(a.decibels[0] + 18.0412) < 0.1, "Track meter ignored the new gain");
                    setTrack(-9, 0, false, false, "gain-gesture"); ++phase_; break;
                case 2:
                    output(quieter + 0.25, quieter + 0.25); apply(project::Undo {});
                    require(*session_->editor().snapshot().project == original_ && !session_->editor().canUndo(), "One Undo did not restore the continuous mixer gesture"); ++phase_; break;
                case 3:
                    output(0.5, 0.5); setTrack(0, 0.003); ++phase_; break;
                case 4:
                    output(0.49925, 0.50075);
                    require(std::abs(engine::mixerFader(*te::getAudioTracks(*edit_)[0])->getPan() - 0.003f) < 0.000001f, "Engine pan dead zone changed the stored pan value");
                    setTrack(0, -1); ++phase_; break;
                case 5:
                    output(0.75, 0.25); verifyRamp(0.49925, 0.75); apply(project::Undo {}); ++phase_; break;
                case 6:
                    output(0.49925, 0.50075); apply(project::Undo {}); ++phase_; break;
                case 7:
                    output(0.5, 0.5); setTrack(0, 0, true); ++phase_; break;
                case 8:
                    output(0.25, 0.25); require(a.decibels[0] <= -99 && b.decibels[0] > -13, "Mute meters did not reflect audible tracks");
                    setTrack(0, 0, false, true); ++phase_; break;
                case 9:
                    output(0.25, 0.25); require(b.decibels[0] <= -99 && a.decibels[0] > -13, "Solo did not mute the other track meter");
                    apply(project::Undo {}); ++phase_; break;
                case 10:
                    output(0.25, 0.25); apply(project::Undo {}); ++phase_; break;
                case 11:
                    output(0.5, 0.5); setMaster(-6); ++phase_; break;
                case 12: {
                    output(quiet * 2, quiet * 2); verifyRamp(0.5, quiet * 2);
                    auto track = session_->editor().snapshot().project->tracks.at("a"); track.pan = -1;
                    const auto source = session_->editor().snapshot();
                    apply(project::Apply { { project::Put<project::Track> { "a", track, project::PutMode::replace },
                        project::SetSettings { source.project->name, source.project->ticksPerQuarter, source.project->sampleRateHz, 6 } } }); ++phase_; break;
                }
                case 13: {
                    const double gain = std::pow(10.0, 6.0 / 20); output(0.75 * gain, 0.25 * gain);
                    require(master.overloaded && master.decibels[0] > 3, "Actual full-scale overload was not reported");
                    const auto before = session_->editor().snapshot(); auto invalid = before.project->tracks.at("a"); invalid.gainDb = -61;
                    const auto rejected = session_->execute({ "invalid-gain", before.generation, before.revision, project::Apply { { project::Put<project::Track> { "a", invalid, project::PutMode::replace } } } });
                    require(!rejected.accepted && rejected.errors.front().code == "mixer_range" && session_->editor().snapshot().project == before.project && preparations_ == 1, "Invalid mixer gain changed the model/runtime");
                    runtime().stop(); ++phase_; break;
                }
                case 14:
                    if (edit_->getTransport().isStopping() || edit_->getTransport().isPlaying()) return;
                    stopAudio(); saveAndReopen(); stopTimer();
                    completion_(true, "Live graph preservation, 50ms gain/pan ramps, continuous-gesture Undo, exact pan, mute/solo, real meters, clipping and saved mixer state passed"); ++phase_; break;
                default: break;
            }
        } catch (const std::exception& error) { stopTimer(); stopAudio(); completion_(false, juce::String::fromUTF8(error.what())); }
    }

    bool meterWindowReady(int samples)
    {
        if (!meterWindowStart_) {
            // The meters accumulate peaks, including any samples from the gain ramp.
            (void)runtime().readLevels("a");
            (void)runtime().readLevels("b");
            (void)runtime().readLevels({});
            meterWindowStart_ = count_.load(std::memory_order_acquire);
            return false;
        }

        // One block may already be in flight while clearing the meters.
        if (samples - *meterWindowStart_ < 2 * audioBlockSize) return false;
        meterWindowStart_.reset();
        return true;
    }

    void saveAndReopen()
    {
        const auto source = session_->editor().snapshot();
        auto captured = stored(storage::captureProjectSnapshot(session_->editor(), runtime().pluginSnapshots()));
        stored(storage::saveProjectSnapshot(captured, source, store_, {})); const auto saved = stored(store_.load());
        require(saved.project == *source.project, "Saved mixer values differ from the authoritative model");
        stored(session_->open(saved.project, "mixer-reopened"));
        require(preparations_ == 2 && std::abs(runtime().edit().getMasterVolumePlugin()->getVolumeDb() - 6) < 0.001f
            && engine::mixerFader(*te::getAudioTracks(runtime().edit())[0])->getPan() == -1, "Reopened mixer state differs");
        const auto stopped = runtime().readLevels({}); require(!stopped.overloaded && stopped.decibels[0] <= -99, "New runtime inherited stale meters/clipping");
    }
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-mixer-" + juce::Uuid().toString());
    storage::ProjectStore store_ { std::filesystem::u8path(folder_.getChildFile("song").getFullPathName().toStdString()) };
    std::unique_ptr<te::Engine> engine_;
    std::unique_ptr<session::ProjectSession> session_;
    te::Edit* edit_ = nullptr;
    project::Project original_;
    juce::AudioBuffer<float> capture_ { 2, 48000 * 12 };
    std::atomic<int> count_ { 0 };
    std::atomic_bool stopping_ { false };
    std::thread audio_;
    std::optional<int> meterWindowStart_;
    int phase_ = 0, marker_ = 0, preparations_ = 0, requests_ = 0;
    double started_ = juce::Time::getMillisecondCounterHiRes();
};
}
std::unique_ptr<juce::Timer> startMixerWorkflow(std::function<void(bool, juce::String)> completion) { return std::make_unique<MixerWorkflow>(std::move(completion)); }
}
