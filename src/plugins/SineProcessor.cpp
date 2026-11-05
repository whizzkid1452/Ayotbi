#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cmath>

namespace {

class SineProcessor final : public juce::AudioProcessor {
public:
    SineProcessor() : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
    {
        gain_ = new juce::AudioParameterFloat("gain", "Gain", 0.0f, 1.0f, 0.4f);
        addParameter(gain_);
    }
    const juce::String getName() const override { return "Ayotbi Sine"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.025; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool isBusesLayoutSupported(const BusesLayout& layout) const override
    {
        return layout.getMainInputChannelSet().isDisabled() && (layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            || layout.getMainOutputChannelSet() == juce::AudioChannelSet::mono());
    }
    void prepareToPlay(double sampleRate, int) override
    {
        sampleRate_ = sampleRate;
        for (int pitch = 0; pitch < 128; ++pitch) increments_[static_cast<std::size_t>(pitch)] = juce::MidiMessage::getMidiNoteInHertz(pitch) / sampleRate;
        reset();
    }
    void reset() override { voices_.fill({}); sustain_.fill(false); }
    void releaseResources() override { reset(); }
    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        audio.clear();
        int cursor = 0;
        for (const auto event : midi) {
            // This instrument handles short note/channel messages. Copying a
            // long SysEx message would allocate storage in the audio callback.
            if (event.numBytes <= 0 || event.numBytes > 3) continue;
            const int end = juce::jlimit(cursor, audio.getNumSamples(), event.samplePosition);
            render(audio, cursor, end);
            handle(event.getMessage()); cursor = end;
        }
        render(audio, cursor, audio.getNumSamples());
        midi.clear();
    }
    void getStateInformation(juce::MemoryBlock& state) override { state.reset(); juce::MemoryOutputStream(state, false).writeFloat(gain_->get()); }
    void setStateInformation(const void* data, int size) override
    {
        if (size != 4) return;
        const float value = juce::MemoryInputStream(data, static_cast<std::size_t>(size), false).readFloat();
        if (std::isfinite(value)) *gain_ = juce::jlimit(0.0f, 1.0f, value);
    }

private:
    struct Voice {
        int pitch = 0, channel = 0;
        float velocity = 0, envelope = 0;
        double phase = 0;
        bool held = false;
        std::uint64_t serial = 0;
    };
    void handle(const juce::MidiMessage& message)
    {
        if (message.isNoteOn()) {
            auto selected = std::find_if(voices_.begin(), voices_.end(), [](const Voice& voice) { return voice.channel == 0; });
            if (selected == voices_.end()) selected = std::min_element(voices_.begin(), voices_.end(), [](const Voice& a, const Voice& b) { return a.serial < b.serial; });
            *selected = Voice { message.getNoteNumber(), message.getChannel(), message.getFloatVelocity(), 0, 0, true, ++serial_ };
        } else if (message.isNoteOff()) {
            for (auto& voice : voices_) if (voice.pitch == message.getNoteNumber() && voice.channel == message.getChannel()) voice.held = false;
        } else if (message.isAllNotesOff() || message.isAllSoundOff()) {
            for (auto& voice : voices_) if (voice.channel == message.getChannel()) voice = {};
            sustain_[static_cast<std::size_t>(message.getChannel() - 1)] = false;
        } else if (message.isController() && message.getControllerNumber() == 64)
            sustain_[static_cast<std::size_t>(message.getChannel() - 1)] = message.getControllerValue() >= 64;
    }
    void render(juce::AudioBuffer<float>& audio, int begin, int end)
    {
        const float attack = static_cast<float>(1.0 / (sampleRate_ * 0.005));
        const float release = static_cast<float>(1.0 / (sampleRate_ * 0.025));
        const float gain = gain_->get() * 0.15f;
        for (int sample = begin; sample < end; ++sample) {
            float value = 0;
            for (auto& voice : voices_) {
                if (!voice.channel) continue;
                const bool held = voice.held || sustain_[static_cast<std::size_t>(voice.channel - 1)];
                voice.envelope = juce::jlimit(0.0f, 1.0f, voice.envelope + (held ? attack : -release));
                if (!held && voice.envelope <= 0) { voice = {}; continue; }
                value += static_cast<float>(std::sin(voice.phase * juce::MathConstants<double>::twoPi)) * voice.velocity * voice.envelope * gain;
                voice.phase += increments_[static_cast<std::size_t>(voice.pitch)];
                voice.phase -= std::floor(voice.phase);
            }
            for (int channel = 0; channel < audio.getNumChannels(); ++channel) audio.setSample(channel, sample, value);
        }
    }
    std::array<Voice, 32> voices_ {};
    std::array<bool, 16> sustain_ {};
    std::array<double, 128> increments_ {};
    juce::AudioParameterFloat* gain_ = nullptr;
    double sampleRate_ = 48000;
    std::uint64_t serial_ = 0;
};

}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SineProcessor(); }
