#pragma once

#include "DesktopController.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace ayotbi::desktop {

class Timeline final : public juce::Component, private juce::ChangeListener {
public:
    explicit Timeline(DesktopController&);
    ~Timeline() override;
    void refresh(int minimumWidth, int minimumHeight);
    void setZoom(double pixelsPerSecond);
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    [[nodiscard]] double zoom() const { return pixelsPerSecond_; }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(); }
    juce::AudioThumbnail& thumbnail(const std::string& hash);
    DesktopController& controller_;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 32 };
    std::map<std::string, std::unique_ptr<juce::AudioThumbnail>> thumbnails_;
    project::Id generation_;
    double pixelsPerSecond_ = 90;
    static constexpr int headerWidth = 220;
    static constexpr int rulerHeight = 40;
    static constexpr int trackHeight = 116;
};

}
