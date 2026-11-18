#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>

class TestSidechain final : public juce::AudioProcessor {
public:
    TestSidechain() : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withInput("Key", juce::AudioChannelSet::stereo(), false)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
    {
        addParameter(depth_ = new juce::AudioParameterFloat(juce::ParameterID { "depth", 1 }, "Depth", 0.0f, 1.0f, 0.75f));
    }

    const juce::String getName() const override { return "Ayotbi Test Sidechain"; }

    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        return layout.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
            && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (layout.getChannelSet(true, 1).isDisabled() || layout.getChannelSet(true, 1) == juce::AudioChannelSet::stereo());
    }

    void prepareToPlay(double, int) override {}
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        auto main = getBusBuffer(buffer, false, 0);
        const auto key = getBusBuffer(buffer, true, 1);
        if (key.getNumChannels() != 2) return;

        const auto gain = 1.0f - depth_->get();
        for (int frame = 0; frame < main.getNumSamples(); ++frame) {
            const auto peak = std::max(std::abs(key.getSample(0, frame)), std::abs(key.getSample(1, frame)));
            if (peak > 0.05f)
                for (int channel = 0; channel < main.getNumChannels(); ++channel)
                    main.setSample(channel, frame, main.getSample(channel, frame) * gain);
        }
    }

    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool acceptsMidi() const override { return false; }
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
        stream.writeFloat(depth_->get());
    }

    void setStateInformation(const void* data, int bytes) override
    {
        if (bytes != 4) return;

        juce::MemoryInputStream stream(data, static_cast<std::size_t>(bytes), false);
        const auto depth = stream.readFloat();
        if (std::isfinite(depth) && depth >= 0.0f && depth <= 1.0f)
            depth_->setValueNotifyingHost(depth);
    }

private:
    juce::AudioParameterFloat* depth_ = nullptr;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestSidechain(); }
