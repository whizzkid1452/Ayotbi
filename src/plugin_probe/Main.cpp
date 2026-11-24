#include "ChildRunner.h"
#include "ProbeParameter.h"
#include <ayotbi/BuildInfo.h>
#if !JUCE_WINDOWS
#include <csignal>
#endif
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace ayotbi::plugins {
using Object = juce::DynamicObject::Ptr;
Object object() { return new juce::DynamicObject(); }
juce::var value(const Object& o) { return juce::var(o.get()); }
void print(const Object& o) { std::cout << juce::JSON::toString(value(o)).toStdString() << '\n'; }
Object error(const juce::String& message)
{
    auto report = object(); report->setProperty("status", "failed"); report->setProperty("error", message); return report;
}
juce::AudioPluginFormat* findFormat(juce::AudioPluginFormatManager& manager, const juce::String& name)
{
    for (auto* format : manager.getFormats()) if (format->getName() == name) return format;
    return nullptr;
}

juce::Result process(juce::AudioPluginInstance& plugin, double& peak)
{
    const auto channels = juce::jmax(plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels());
    if (channels < 1 || channels > 64) return juce::Result::fail("Unsupported channel count");
    juce::AudioBuffer<float> audio(channels, 128);
    juce::MidiBuffer midi;
    peak = 0;
    for (int block = 0; block < 8; ++block) {
        audio.clear();
        midi.clear();
        for (int channel = 0; channel < plugin.getTotalNumInputChannels(); ++channel)
            juce::FloatVectorOperations::fill(audio.getWritePointer(channel), 0.25f, 128);
        plugin.processBlock(audio, midi);
        for (int channel = 0; channel < plugin.getTotalNumOutputChannels(); ++channel)
            for (int sample = 0; sample < 128; ++sample) {
                const auto v = audio.getSample(channel, sample);
                if (!std::isfinite(v)) return juce::Result::fail("Plugin emitted non-finite audio");
                peak = juce::jmax(peak, std::abs(static_cast<double>(v)));
            }
    }
    return juce::Result::ok();
}

Object probeInstance(juce::AudioPluginFormatManager& manager, const juce::PluginDescription& description)
{
    auto* format = findFormat(manager, description.pluginFormatName);
    if (!format || format->requiresUnblockedMessageThreadDuringCreation(description))
        return error("Asynchronous-only formats such as AUv3 are outside this probe");
    juce::String failure;
    auto first = manager.createPluginInstance(description, 48000, 128, failure);
    if (!first) return error("First instance: " + failure);
    first->setNonRealtime(true);
    first->prepareToPlay(48000, 128);
    const auto& parameters = first->getParameters();
    if (const auto change = ayotbi::probe::selectProbeParameter(*first))
        change->parameter->setValueNotifyingHost(change->value);
    double beforePeak = 0;
    const auto processed = process(*first, beforePeak);
    if (processed.failed()) { first->releaseResources(); return error(processed.getErrorMessage()); }
    juce::MemoryBlock state;
    first->getStateInformation(state);
    juce::Array<float> values;
    for (auto* parameter : parameters) {
        const auto parameterValue = parameter->getValue();
        if (!std::isfinite(parameterValue)) { first->releaseResources(); return error("Non-finite parameter value"); }
        values.add(parameterValue);
    }
    first->releaseResources();
    first.reset();
    if (state.getSize() > 64 * 1024 * 1024) return error("Plugin state exceeds 64 MiB");

    auto second = manager.createPluginInstance(description, 48000, 128, failure);
    if (!second) return error("Restored instance: " + failure);
    // Restore the full state once; do not reapply the parameter cache afterwards.
    second->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    second->setNonRealtime(true);
    second->prepareToPlay(48000, 128);
    double afterPeak = 0;
    const auto restored = process(*second, afterPeak);
    if (restored.failed()) { second->releaseResources(); return error(restored.getErrorMessage()); }
    const auto& afterParameters = second->getParameters();
    double parameterDifference = 0;
    int differentParameter = -1;
    if (afterParameters.size() != values.size()) parameterDifference = 1;
    else for (int i = 0; i < values.size(); ++i) {
        const auto restoredValue = afterParameters[i]->getValue();
        if (!std::isfinite(restoredValue)) { second->releaseResources(); return error("Non-finite restored parameter value"); }
        const auto difference = std::abs(static_cast<double>(values[i] - restoredValue));
        if (difference > parameterDifference) {
            parameterDifference = difference;
            differentParameter = i;
        }
    }
    auto result = object();
    result->setProperty("status", parameterDifference <= 0.00001 ? "passed" : "failed");
    if (afterParameters.size() != values.size()) {
        result->setProperty("error", "Parameter count changed after full state restoration");
    } else if (parameterDifference > 0.00001) {
        auto* parameter = afterParameters[differentParameter];
        result->setProperty("error", "Parameters differ after full state restoration");
        auto mismatch = object();
        mismatch->setProperty("name", parameter->getName(128));
        if (auto* hosted = second->getHostedParameter(differentParameter)) mismatch->setProperty("id", hosted->getParameterID());
        mismatch->setProperty("captured", values[differentParameter]);
        mismatch->setProperty("restored", parameter->getValue());
        result->setProperty("largestParameterMismatch", value(mismatch));
    }
    result->setProperty("name", description.name);
    result->setProperty("format", description.pluginFormatName);
    auto observedDescription = description;
    observedDescription.numInputChannels = second->getTotalNumInputChannels();
    observedDescription.numOutputChannels = second->getTotalNumOutputChannels();
    result->setProperty("descriptionXml", observedDescription.createXml()->toString());
    result->setProperty("sampleRateHz", 48000);
    result->setProperty("blockSize", 128);
    result->setProperty("blocksPerInstance", 8);
    result->setProperty("stateBytes", static_cast<juce::int64>(state.getSize()));
    result->setProperty("parameterCount", values.size());
    result->setProperty("maxParameterDifferenceAfterRestore", parameterDifference);
    result->setProperty("beforePeak", beforePeak);
    result->setProperty("afterPeak", afterPeak);
    result->setProperty("latencySamples", second->getLatencySamples());
    second->releaseResources();
    return result;
}

Object scanCandidate(const juce::String& formatName, const juce::String& candidate)
{
    juce::AudioPluginFormatManager manager;
    manager.addDefaultFormats();
    auto* format = findFormat(manager, formatName);
    if (!format) return error("Unknown or unavailable format: " + formatName);
    juce::OwnedArray<juce::PluginDescription> descriptions;
    format->findAllTypesForFile(descriptions, candidate);
    if (descriptions.isEmpty() || descriptions.size() > 256) return error("Candidate returned no supported types or too many types");
    juce::Array<juce::var> plugins;
    bool passed = true;
    for (const auto* description : descriptions) {
        auto result = probeInstance(manager, *description);
        passed = passed && result->getProperty("status").toString() == "passed";
        plugins.add(value(result));
    }
    auto report = object();
    report->setProperty("status", passed ? "passed" : "failed");
    report->setProperty("plugins", plugins);
    return report;
}

Object runChild(const juce::StringArray& arguments, int timeoutMs)
{
    const auto scratch = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("ayotbi-plugin-" + juce::Uuid().toString());
    if (scratch.createDirectory().failed()) return error("Cannot create isolated scan directory");
    const auto output = scratch.getChildFile("result.json");
    auto command = juce::StringArray { juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName() };
    command.addArray(arguments); command.add("--result"); command.add(output.getFullPathName());
    const auto process = runChildProcess(command, timeoutMs);
    Object report;
    if (!process.started) report = error("Cannot launch scanner process");
    else if (!process.stopped) {
        report = error("Scanner could not be terminated");
        report->setProperty("status", "termination_failed");
    } else if (process.timedOut) {
        report = error("Scanner timed out and was terminated");
        report->setProperty("status", "timeout");
    } else if (process.exitCode != 0 || process.signal != 0) {
        report = error("Scanner exited abnormally");
        report->setProperty("exitCode", process.exitCode);
        report->setProperty("signal", process.signal);
    } else if (!output.existsAsFile() || output.getSize() > 8 * 1024 * 1024) {
        report = error("Scanner produced no report or exceeded 8 MiB");
    } else {
        juce::var parsed;
        const auto result = juce::JSON::parse(output.loadFileAsString(), parsed);
        auto* data = parsed.getDynamicObject();
        if (result.failed() || !data || !data->getProperty("status").isString()
            || (data->getProperty("status").toString() != "passed" && data->getProperty("status").toString() != "failed"))
            report = error("Scanner produced malformed output");
        else report = data;
    }
    if (!process.started || process.stopped) scratch.deleteRecursively();
    return report;
}

class Application final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Ayotbi Plugin Probe"; }
    const juce::String getApplicationVersion() override { return juce::String(build::version.data()); }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String& commandLine) override
    {
        auto args = juce::StringArray::fromTokens(commandLine, true);
        for (auto& arg : args) arg = arg.unquoted();
        if (args.size() == 1 && args[0] == "--self-test") { selfTest(); quit(); return; }
        if (args.size() == 4 && args[0] == "--test-worker" && args[2] == "--result") {
            const auto mode = args[1];
            if (mode == "exit") std::_Exit(86);
#if !JUCE_WINDOWS
            if (mode == "signal") {
                // A valid report followed by a crash must still be rejected.
                juce::File(args[3]).replaceWithText("{\"status\":\"passed\"}");
                std::raise(SIGKILL);
            }
#endif
            if (mode == "hang") juce::Thread::sleep(10000);
            const auto output = juce::File(args[3]);
            output.replaceWithText(mode == "malformed" ? "{broken" : "{\"status\":\"passed\"}");
            quit(); return;
        }
        if (args.size() == 7 && args[0] == "--worker" && args[1] == "--format" && args[3] == "--candidate" && args[5] == "--result") {
            auto report = scanCandidate(args[2], args[4]);
            if (!juce::File(args[6]).replaceWithText(juce::JSON::toString(value(report)))) setApplicationReturnValue(2);
            quit(); return;
        }
        if (args.size() == 3 && args[0] == "--list" && args[1] == "--format") {
            juce::AudioPluginFormatManager manager; manager.addDefaultFormats();
            if (auto* format = findFormat(manager, args[2])) {
                auto report = object(); report->setProperty("format", args[2]);
                const auto candidates = format->searchPathsForPlugins(format->getDefaultLocationsToSearch(), true, false);
                juce::Array<juce::var> entries; for (const auto& candidate : candidates) entries.add(candidate);
                report->setProperty("candidates", entries); print(report);
            } else { print(error("Unknown or unavailable format")); setApplicationReturnValue(2); }
            quit(); return;
        }
        if (args.size() >= 5 && args[0] == "--scan" && args[1] == "--format") {
            const auto format = args[2];
            juce::StringArray candidates;
            int timeout = 10000;
            bool timeoutSet = false, valid = true;
            for (int i = 3; i < args.size(); i += 2) {
                if (i + 1 >= args.size()) { valid = false; break; }
                if (args[i] == "--candidate" && args[i + 1].isNotEmpty()) candidates.add(args[i + 1]);
                else if (args[i] == "--timeout-ms" && !timeoutSet && args[i + 1].containsOnly("0123456789") && args[i + 1].length() <= 5) {
                    timeout = args[i + 1].getIntValue(); timeoutSet = true;
                    valid = timeout >= 100 && timeout <= 60000;
                } else valid = false;
                if (!valid) break;
            }
            if (valid && !candidates.isEmpty() && candidates.size() <= 256) {
                juce::Array<juce::var> results, failures;
                for (const auto& candidate : candidates) {
                    auto report = runChild({ "--worker", "--format", format, "--candidate", candidate }, timeout);
                    report->setProperty("candidate", candidate); report->setProperty("format", format);
                    results.add(value(report));
                    if (report->getProperty("status").toString() != "passed") failures.add(candidate);
                }
                auto report = object(); report->setProperty("schemaVersion", 1);
                report->setProperty("juceRevision", juce::String(build::juceRevision.data()));
                report->setProperty("results", results); report->setProperty("failedCandidates", failures);
                print(report); setApplicationReturnValue(failures.isEmpty() ? 0 : 1); quit(); return;
            }
        }
        print(error("Usage: --list --format VST3|AudioUnit; --scan --format <name> --candidate <path-or-id> [--candidate ...] [--timeout-ms 100..60000]; --self-test"));
        setApplicationReturnValue(2); quit();
    }
    void shutdown() override {}
private:
    void selfTest()
    {
        auto report = object();
        bool passed = true;
        juce::StringArray modes { "exit", "hang", "malformed", "ok" };
#if !JUCE_WINDOWS
        modes.insert(1, "signal");
#endif
        for (const auto& mode : modes) {
            auto result = runChild({ "--test-worker", mode }, juce::String(mode) == "hang" ? 1000 : 5000);
            const auto status = result->getProperty("status").toString();
            passed = passed && (juce::String(mode) == "ok" ? status == "passed" : juce::String(mode) == "hang" ? status == "timeout" : status == "failed");
            report->setProperty(mode, value(result));
        }
        report->setProperty("status", passed ? "passed" : "failed"); print(report);
        setApplicationReturnValue(passed ? 0 : 1);
    }
};
}
START_JUCE_APPLICATION(ayotbi::plugins::Application)
