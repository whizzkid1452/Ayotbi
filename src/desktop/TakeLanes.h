#pragma once

#include "DesktopController.h"

#include <juce_audio_utils/juce_audio_utils.h>

namespace ayotbi::desktop {

class TakeLanes final : public juce::Component, private juce::ChangeListener {
public:
    explicit TakeLanes(DesktopController&);
    ~TakeLanes() override;

    void setGroup(project::ProjectSnapshot, project::Id, std::vector<project::Id> order);
    void selectTake(project::Id);
    [[nodiscard]] int contentHeight() const;
    std::function<void(const project::Id&)> onSelect;
    std::function<void(project::TakeSection)> onSwipe;

    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

private:
    struct Lane {
        project::Id id;
        project::TakeRange time;
    };
    struct Swipe {
        std::size_t lane;
        project::Ticks anchor, position;
    };
    void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(); }
    void paintAudio(juce::Graphics&, juce::Rectangle<int>, const project::AudioClip&);
    void paintMidi(juce::Graphics&, juce::Rectangle<int>, const project::MidiClip&) const;
    [[nodiscard]] project::Ticks tickAt(int x, const Lane&) const;
    [[nodiscard]] double scale() const;
    [[nodiscard]] int xAt(project::Ticks) const;
    [[nodiscard]] int xAtSeconds(double) const;
    [[nodiscard]] juce::Rectangle<int> laneBounds(std::size_t index) const;
    juce::AudioThumbnail& thumbnail(const std::string& hash);

    DesktopController& controller_;
    project::ProjectSnapshot source_;
    project::Id group_, selected_;
    std::vector<Lane> lanes_;
    std::optional<Swipe> swipe_;
    double beginSeconds_ = 0.0, endSeconds_ = 0.0;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 32 };
    std::map<std::string, std::unique_ptr<juce::AudioThumbnail>> thumbnails_;
    static constexpr int labelWidth = 92, rulerHeight = 22, laneHeight = 46;
};

}
