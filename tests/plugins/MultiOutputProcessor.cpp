#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>

class TestMultiOutput final : public juce::AudioProcessor {
public:
    TestMultiOutput() : AudioProcessor(BusesProperties()
        .withOutput("Main", juce::AudioChannelSet::stereo(), true)
        .withOutput("Aux Stereo", juce::AudioChannelSet::stereo(), false)
        .withOutput("Aux Mono", juce::AudioChannelSet::mono(), false))
    {
        addParameter(level_ = new juce::AudioParameterFloat(juce::ParameterID { "level", 1 }, "Level", 0.0f, 1.0f, 1.0f));
    }

    const juce::String getName() const override { return "Ayotbi Test Multi Output"; }

    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        const auto stereo = layout.getChannelSet(false, 1);
        const auto mono = layout.getChannelSet(false, 2);
        return layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (stereo.isDisabled() || stereo == juce::AudioChannelSet::stereo())
            && (mono.isDisabled() || mono == juce::AudioChannelSet::mono());
    }

    void prepareToPlay(double, int) override { active_ = false; }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override
    {
        audio.clear();
        auto main = getBusBuffer(audio, false, 0);
        auto stereo = getBusBuffer(audio, false, 1);
        auto mono = getBusBuffer(audio, false, 2);
        const auto level = level_->get();
        const auto fill = [&](int offset, int end) {
            if (!active_ || end <= offset) return;

            for (int channel = 0; channel < main.getNumChannels(); ++channel)
                juce::FloatVectorOperations::fill(main.getWritePointer(channel, offset), 0.1f * level, end - offset);
            for (int channel = 0; channel < stereo.getNumChannels(); ++channel)
                juce::FloatVectorOperations::fill(stereo.getWritePointer(channel, offset), (channel == 0 ? 0.2f : 0.225f) * level, end - offset);
            if (mono.getNumChannels() == 1)
                juce::FloatVectorOperations::fill(mono.getWritePointer(0, offset), 0.05f * level, end - offset);
        };

        int offset = 0;
        for (const auto event : midi) {
            fill(offset, event.samplePosition);
            const auto message = event.getMessage();
            if (message.isNoteOn()) active_ = true;
            if (message.isNoteOff() || message.isAllNotesOff()) active_ = false;

            offset = event.samplePosition;
        }
        fill(offset, audio.getNumSamples());
    }

    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& state) override
    {
        state.reset();
        juce::MemoryOutputStream stream(state, false);
        stream.writeFloat(level_->get());
    }

    void setStateInformation(const void* data, int bytes) override
    {
        if (bytes != 4) return;

        juce::MemoryInputStream stream(data, static_cast<std::size_t>(bytes), false);
        const auto level = stream.readFloat();
        if (std::isfinite(level) && level >= 0.0f && level <= 1.0f)
            level_->setValueNotifyingHost(level);
    }

private:
    juce::AudioParameterFloat* level_ = nullptr;
    bool active_ = false;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestMultiOutput(); }
