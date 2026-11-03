#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>

class TestGain final : public juce::AudioProcessor {
public:
    TestGain() : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                                .withOutput("Output", juce::AudioChannelSet::stereo(), true))
    {
        addParameter(gain = new juce::AudioParameterFloat(juce::ParameterID { "gain", 1 }, "Gain", 0.0f, 1.0f, 0.5f));
    }
    const juce::String getName() const override { return "Ayotbi Test Gain"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { buffer.applyGain(gain->get()); }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        return layout.getMainInputChannelSet() == layout.getMainOutputChannelSet()
            && (layout.getMainOutputChannelSet() == juce::AudioChannelSet::mono()
                || layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo());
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
        juce::MemoryOutputStream(state, false).writeFloat(gain->get());
    }
    void setStateInformation(const void* data, int size) override
    {
        if (size != 4) return;
        const auto value = juce::MemoryInputStream(data, static_cast<std::size_t>(size), false).readFloat();
        if (std::isfinite(value) && value >= 0 && value <= 1) gain->setValueNotifyingHost(value);
    }
private:
    juce::AudioParameterFloat* gain = nullptr;
};
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestGain(); }
