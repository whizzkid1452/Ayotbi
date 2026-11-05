#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include <array>

namespace ayotbi::engine {
struct MeterLevel { std::array<float, 2> decibels { -100, -100 }; bool overloaded = false; };
class LevelTap final {
public:
    ~LevelTap();
    void bind(tracktion::engine::LevelMeasurer*);
    [[nodiscard]] MeterLevel read();
private:
    juce::WeakReference<tracktion::engine::LevelMeasurer> source_;
    tracktion::engine::LevelMeasurer::Client client_;
};
}
