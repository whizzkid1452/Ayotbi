#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cmath>

class TestDelay final : public juce::AudioProcessor, private juce::AudioProcessorParameter::Listener {
public:
    TestDelay() : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
    {
        addParameter(gain_ = new juce::AudioParameterFloat(juce::ParameterID { "gain", 1 }, "Gain", 0.0f, 1.0f, 1.0f));
        addParameter(delay_ = new juce::AudioParameterInt(juce::ParameterID { "delay-samples", 1 }, "Delay samples", 0, 2048, 128,
            juce::AudioParameterIntAttributes().withAutomatable(false)));
        delay_->addListener(this);
        setLatencySamples(128);
    }
    ~TestDelay() override { delay_->removeListener(this); }
    const juce::String getName() const override { return "Ayotbi Test Delay"; }
    void prepareToPlay(double, int) override { for (auto& channel : history_) channel.fill(0); cursor_ = 0; setLatencySamples(delay_->get()); }
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        const auto delay = static_cast<std::size_t>(delay_->get()); const float gain = gain_->get();
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample) {
            const auto read = (cursor_ + history_[0].size() - delay) % history_[0].size();
            for (int channel = 0; channel < std::min(2, buffer.getNumChannels()); ++channel) {
                auto& history = history_[static_cast<std::size_t>(channel)]; history[cursor_] = buffer.getSample(channel, sample); buffer.setSample(channel, sample, history[read] * gain);
            }
            cursor_ = (cursor_ + 1) % history_[0].size();
        }
    }
    bool isBusesLayoutSupported(const BusesLayout& layout) const override { return layout.getMainInputChannelSet() == juce::AudioChannelSet::stereo() && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo(); }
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
        state.reset(); juce::MemoryOutputStream stream(state, false); stream.writeInt(delay_->get()); stream.writeFloat(gain_->get());
    }
    void setStateInformation(const void* data, int bytes) override
    {
        if (bytes != 8) return;
        juce::MemoryInputStream stream(data, static_cast<std::size_t>(bytes), false); const int delay = stream.readInt(); const float gain = stream.readFloat();
        if (delay < 0 || delay > 2048 || !std::isfinite(gain) || gain < 0 || gain > 1) return;
        delay_->setValueNotifyingHost(static_cast<float>(delay) / 2048); gain_->setValueNotifyingHost(gain); setLatencySamples(delay);
    }
private:
    juce::AudioParameterFloat* gain_ = nullptr;
    juce::AudioParameterInt* delay_ = nullptr;
    void parameterValueChanged(int, float) override { setLatencySamples(delay_->get()); }
    void parameterGestureChanged(int, bool) override {}
    std::array<std::array<float, 4096>, 2> history_ {};
    std::size_t cursor_ = 0;
};
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestDelay(); }
