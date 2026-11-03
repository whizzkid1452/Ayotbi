#include <ayotbi/BuildInfo.h>
#include <tracktion_engine/tracktion_engine.h>

#include <cmath>
#include <iostream>
#include <set>

namespace ayotbi::probe {
namespace te = tracktion::engine;

struct Options {
    enum class Mode { list, selfTest, run } mode = Mode::run;
    juce::String type;
    juce::String output;
    juce::String input;
    double sampleRate = 48000.0;
    int bufferSize = 128;
    int seconds = 5;
    bool monitor = false;
};

juce::Result parseOptions(const juce::StringArray& args, Options& options)
{
    if (args.size() == 1 && args[0] == "--list") {
        options.mode = Options::Mode::list;
        return juce::Result::ok();
    }
    if (args.size() == 1 && args[0] == "--self-test") {
        options.mode = Options::Mode::selfTest;
        return juce::Result::ok();
    }

    std::set<juce::String> seen;
    for (int i = 0; i < args.size(); ++i) {
        const auto name = args[i];
        if (!seen.insert(name).second)
            return juce::Result::fail("Duplicate option: " + name);
        if (name == "--monitor") {
            options.monitor = true;
            continue;
        }
        if (name != "--type" && name != "--output" && name != "--input"
            && name != "--sample-rate" && name != "--buffer-size" && name != "--seconds")
            return juce::Result::fail("Unknown option: " + name);
        if (++i >= args.size() || args[i].startsWith("--"))
            return juce::Result::fail("Missing value for " + name);
        const auto value = args[i].unquoted();
        if (value.isEmpty())
            return juce::Result::fail("Empty value for " + name);

        if (name == "--type") options.type = value;
        else if (name == "--output") options.output = value;
        else if (name == "--input") options.input = value;
        else {
            if (!value.containsOnly("0123456789") || value.length() > 7)
                return juce::Result::fail("Expected a positive integer for " + name);
            const auto number = value.getIntValue();
            if (name == "--sample-rate") options.sampleRate = number;
            else if (name == "--buffer-size") options.bufferSize = number;
            else options.seconds = number;
        }
    }

    if (options.type.isEmpty() || options.output.isEmpty())
        return juce::Result::fail("Specify --type and --output, or use --list or --self-test");
    if (options.sampleRate < 8000.0 || options.sampleRate > 384000.0)
        return juce::Result::fail("Sample rate must be between 8000 and 384000 Hz");
    if (options.bufferSize < 16 || options.bufferSize > 8192)
        return juce::Result::fail("Buffer size must be between 16 and 8192 samples");
    if (options.seconds < 1 || options.seconds > 1800)
        return juce::Result::fail("Duration must be between 1 and 1800 seconds");
    if (options.monitor && options.input.isEmpty())
        return juce::Result::fail("Monitoring requires an explicit --input");
    return juce::Result::ok();
}

juce::DynamicObject::Ptr makeReport()
{
    auto report = juce::DynamicObject::Ptr(new juce::DynamicObject());
    report->setProperty("schemaVersion", 1);
    report->setProperty("juceRevision", juce::String(build::juceRevision.data()));
    report->setProperty("tracktionRevision", juce::String(build::tracktionRevision.data()));
    report->setProperty("os", juce::SystemStats::getOperatingSystemName());
    return report;
}

void printReport(const juce::DynamicObject::Ptr& report)
{
    std::cout << juce::JSON::toString(juce::var(report.get())).toStdString() << '\n';
}

class IsolatedStorage final : public te::PropertyStorage {
public:
    explicit IsolatedStorage(juce::File directory)
        : PropertyStorage("AyotbiAudioProbe"), root(std::move(directory)) {}
    juce::File getAppCacheFolder() override { return root; }
    juce::File getAppPrefsFolder() override { return root; }
private:
    juce::File root;
};

class ProbeBehaviour final : public te::EngineBehaviour {
public:
    bool autoInitialiseDeviceManager() override { return false; }
    bool shouldOpenAudioInputByDefault() override { return false; }
};

class Application final : public juce::JUCEApplication, private juce::Timer {
public:
    const juce::String getApplicationName() override { return "Ayotbi Audio Probe"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String& commandLine) override
    {
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        if (auto result = parseOptions(args, options); result.failed()) {
            fail(result.getErrorMessage(), 2);
            return;
        }
        if (options.mode == Options::Mode::list) {
            listDevices();
            quit();
            return;
        }

        scratch = juce::File::getSpecialLocation(juce::File::tempDirectory)
                      .getChildFile("ayotbi-probe-" + juce::Uuid().toString());
        if (auto result = scratch.createDirectory(); result.failed()) {
            fail(result.getErrorMessage());
            return;
        }
        engine = std::make_unique<te::Engine>(std::make_unique<IsolatedStorage>(scratch),
                                              nullptr, std::make_unique<ProbeBehaviour>());
        if (options.mode == Options::Mode::selfTest) {
            auto report = makeReport();
            const bool opened = engine->getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr;
            report->setProperty("deviceOpened", opened);
            report->setProperty("engineVersionReported", te::Engine::getVersion());
            report->setProperty("status", opened ? "failed" : "passed");
            printReport(report);
            setApplicationReturnValue(opened ? 1 : 0);
            quit();
            return;
        }
        if (auto result = startProbe(); result.failed()) {
            fail(result.getErrorMessage());
            return;
        }
        startedAt = juce::Time::getMillisecondCounterHiRes();
        startTimer(100);
    }

    void shutdown() override
    {
        stopTimer();
        edit.reset();
        engine.reset();
        if (scratch.isDirectory())
            scratch.deleteRecursively();
    }

private:
    void fail(const juce::String& message, int code = 1)
    {
        stopTimer();
        auto report = makeReport();
        report->setProperty("status", "failed");
        report->setProperty("error", message);
        printReport(report);
        setApplicationReturnValue(code);
        quit();
    }

    void listDevices()
    {
        juce::AudioDeviceManager manager;
        juce::Array<juce::var> types;
        for (auto* type : manager.getAvailableDeviceTypes()) {
            type->scanForDevices();
            auto item = juce::DynamicObject::Ptr(new juce::DynamicObject());
            item->setProperty("type", type->getTypeName());
            item->setProperty("inputs", type->getDeviceNames(true));
            item->setProperty("outputs", type->getDeviceNames(false));
            types.add(juce::var(item.get()));
        }
        auto report = makeReport();
        report->setProperty("status", "listed");
        report->setProperty("deviceOpened", false);
        report->setProperty("types", types);
        printReport(report);
    }

    juce::Result startProbe()
    {
        auto& devices = engine->getDeviceManager();
        auto& manager = devices.deviceManager;
        juce::AudioIODeviceType* selectedType = nullptr;
        for (auto* type : manager.getAvailableDeviceTypes())
            if (type->getTypeName() == options.type)
                selectedType = type;
        if (selectedType == nullptr)
            return juce::Result::fail("Audio device type is unavailable: " + options.type);
        selectedType->scanForDevices();
        if (!selectedType->getDeviceNames(false).contains(options.output))
            return juce::Result::fail("Output device is unavailable: " + options.output);
        if (options.input.isNotEmpty() && !selectedType->getDeviceNames(true).contains(options.input))
            return juce::Result::fail("Input device is unavailable: " + options.input);

        // Initialise with no channels so a saved/default device never opens a microphone.
        devices.initialise(0, 0);
        manager.setCurrentAudioDeviceType(options.type, false);
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.outputDeviceName = options.output;
        setup.inputDeviceName = options.input;
        setup.sampleRate = options.sampleRate;
        setup.bufferSize = options.bufferSize;
        setup.useDefaultOutputChannels = false;
        setup.outputChannels.setRange(0, 2, true);
        setup.useDefaultInputChannels = false;
        if (options.input.isNotEmpty()) setup.inputChannels.setBit(0);
        const auto error = manager.setAudioDeviceSetup(setup, false);
        if (error.isNotEmpty()) return juce::Result::fail(error);
        auto* device = manager.getCurrentAudioDevice();
        if (device == nullptr) return juce::Result::fail("Audio device did not open");
        if (std::abs(device->getCurrentSampleRate() - options.sampleRate) > 0.01
            || device->getCurrentBufferSizeSamples() != options.bufferSize)
            return juce::Result::fail("Device changed the requested sample rate or buffer size");
        if (options.input.isEmpty() && !device->getActiveInputChannels().isZero())
            return juce::Result::fail("Unexpected active audio input");

        devices.dispatchPendingUpdates();
        edit = te::Edit::createSingleTrackEdit(*engine);
        if (edit == nullptr) return juce::Result::fail("Could not create the probe edit");

        if (options.monitor) {
            for (auto* input : devices.getWaveInputDevices()) {
                input->setEnabled(true);
                input->setMonitorMode(te::InputDevice::MonitorMode::on);
            }
            devices.dispatchPendingUpdates();
            edit->getTransport().ensureContextAllocated();
            auto* track = te::getAudioTracks(*edit)[0];
            track->getVolumePlugin()->setVolumeDb(-12.0f);
            int assigned = 0;
            for (auto* instance : edit->getAllInputDevices()) {
                if (instance->getInputDevice().getDeviceType() != te::InputDevice::waveDevice)
                    continue;
                auto result = instance->setTarget(track->itemID, true, &edit->getUndoManager(), 0);
                if (!result.has_value()) return juce::Result::fail(result.error());
                ++assigned;
            }
            if (assigned == 0) return juce::Result::fail("No input could be routed for monitoring");
            edit->restartPlayback();
        }

        edit->getTransport().play(false);
        devices.restCPUStatistics();
        initialXruns = manager.getXRunCount();
        return juce::Result::ok();
    }

    void timerCallback() override
    {
        auto& devices = engine->getDeviceManager();
        auto* device = devices.deviceManager.getCurrentAudioDevice();
        if (device == nullptr || !device->isPlaying()) {
            fail("Audio device stopped before the probe completed");
            return;
        }
        if (std::abs(device->getCurrentSampleRate() - options.sampleRate) > 0.01
            || device->getCurrentBufferSizeSamples() != options.bufferSize) {
            fail("Audio device settings changed during the probe");
            return;
        }
        const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - startedAt) / 1000.0;
        if (elapsed < options.seconds) return;
        stopTimer();
        const auto stats = devices.getCPUStatistics();
        if (stats.numRuns == 0) {
            fail("The engine did not process any audio blocks");
            return;
        }
        auto report = makeReport();
        report->setProperty("status", "completed");
        report->setProperty("engineVersionReported", te::Engine::getVersion());
        report->setProperty("deviceType", options.type);
        report->setProperty("output", options.output);
        report->setProperty("input", options.input);
        report->setProperty("monitoring", options.monitor);
        report->setProperty("sampleRateHz", device->getCurrentSampleRate());
        report->setProperty("bufferSizeSamples", device->getCurrentBufferSizeSamples());
        report->setProperty("durationSeconds", elapsed);
        report->setProperty("processedBlocks", static_cast<juce::int64>(stats.numRuns));
        report->setProperty("timingScope", "tracktionProcessingBlock");
        report->setProperty("meanProcessingSeconds", stats.meanSeconds);
        report->setProperty("maxProcessingSeconds", stats.maximumSeconds);
        report->setProperty("blockDeadlineSeconds", options.bufferSize / options.sampleRate);
        report->setProperty("inputLatencySamples", device->getInputLatencyInSamples());
        report->setProperty("outputLatencySamples", device->getOutputLatencyInSamples());
        const auto xruns = devices.deviceManager.getXRunCount();
        report->setProperty("reportedXruns", initialXruns < 0 || xruns < 0
                            ? juce::var() : juce::var(std::max(0, xruns - initialXruns)));
        printReport(report);
        quit();
    }

    Options options;
    juce::File scratch;
    std::unique_ptr<te::Engine> engine;
    std::unique_ptr<te::Edit> edit;
    double startedAt = 0.0;
    int initialXruns = 0;
};
}

START_JUCE_APPLICATION(ayotbi::probe::Application)
