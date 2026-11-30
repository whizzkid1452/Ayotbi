#pragma once

#include "control/ControlWire.h"

namespace ayotbi::desktop {

class ControlServer final : private juce::Thread {
public:
    using Dispatch = std::function<control::Json(std::string_view, const control::Json&)>;

    explicit ControlServer(Dispatch, juce::File directory = {});
    ~ControlServer() override;
    [[nodiscard]] const std::string& instanceId() const { return instanceId_; }

private:
    void run() override;
    void serve(juce::StreamingSocket&);

    juce::StreamingSocket listener_;
    juce::File descriptor_;
    std::string token_, instanceId_;
    const Dispatch dispatch_;
};

}
