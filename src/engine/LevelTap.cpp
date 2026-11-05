#include "LevelTap.h"
#include <cmath>

namespace ayotbi::engine {
LevelTap::~LevelTap() { bind(nullptr); }
void LevelTap::bind(tracktion::engine::LevelMeasurer* source)
{
    if (source_.get() == source) return;
    if (source_) source_->removeClient(client_);
    client_.reset(); source_ = source;
    if (source_) source_->addClient(client_);
}
MeterLevel LevelTap::read()
{
    MeterLevel result;
    if (!source_) return result;
    const int channels = client_.getNumChannelsUsed();
    for (int channel = 0; channel < std::min(2, channels); ++channel) {
        const auto value = client_.getAndClearAudioLevel(channel).dB;
        result.decibels[static_cast<std::size_t>(channel)] = std::isfinite(value) ? juce::jlimit(-100.0f, 24.0f, value) : -100.0f;
        result.overloaded = result.overloaded || (std::isfinite(value) && value >= 0.0f);
    }
    if (channels == 1) result.decibels[1] = result.decibels[0];
    return result;
}
}
