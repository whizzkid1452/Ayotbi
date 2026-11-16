#pragma once

#include "DesktopController.h"

namespace ayotbi::desktop {

// Sidebar view for finding audio files on disk, auditioning them and placing them in the arrangement.
class BrowserPanel final : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener, private juce::Timer {
public:
    BrowserPanel(DesktopController&, juce::PropertiesFile& settings);
    ~BrowserPanel() override;

    // Returns the track that new audio should go to, if the arrangement has one selected.
    std::function<project::Id()> targetTrack;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void chooseAudio();

private:
    void timerCallback() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow(int row) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    void returnKeyPressed(int row) override;
    void insertSound(int row);
    void previewSound();
    void chooseSoundFolder();
    void refreshSounds();
    void refreshState();

    DesktopController& controller_;
    juce::PropertiesFile& settings_;
    juce::StringArray favourites_;
    juce::Label title_, soundFolder_, soundEmpty_;
    juce::TextEditor soundSearch_;
    juce::TextButton chooseSoundFolder_ { juce::String::fromUTF8("폴더 열기") };
    juce::TextButton favouritesOnly_ { juce::String::fromUTF8("즐겨찾기만") };
    juce::TextButton audition_ { juce::String::fromUTF8("미리 듣기") };
    juce::TextButton favourite_ { juce::String::fromUTF8("즐겨찾기") };
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") };
    juce::TimeSliceThread soundScan_ { "Sound library" };
    juce::WildcardFileFilter soundFilter_ { "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3", "*", "Audio" };
    juce::DirectoryContentsList soundFiles_ { &soundFilter_, soundScan_ };
    juce::ListBox soundList_ { juce::String::fromUTF8("오디오 파일"), this };
    std::vector<juce::File> soundResults_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

}
