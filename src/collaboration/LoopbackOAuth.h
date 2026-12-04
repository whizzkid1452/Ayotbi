#pragma once

#include <atomic>
#include <juce_core/juce_core.h>

namespace ayotbi::collaboration {

class LoopbackOAuth final {
public:
    LoopbackOAuth();
    [[nodiscard]] const juce::String& redirect() const { return redirect_; }
    [[nodiscard]] const juce::String& verifier() const { return verifier_; }
    [[nodiscard]] juce::URL addProof(juce::URL url) const;
    [[nodiscard]] juce::String waitForCode(const std::atomic_bool& cancelled, bool nativeCode = false);

private:
    juce::StreamingSocket listener_;
    juce::String redirect_, verifier_, state_, challenge_;
};

}
