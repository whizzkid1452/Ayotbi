#pragma once

#include "DesktopController.h"
#include "Icons.h"
#include "SampleMetadata.h"
#include "SplicePanel.h"

namespace ayotbi::desktop {

// Sidebar view for finding audio files. Places (favourites, recent imports and user folders) sit above a searchable
// file list. Files can be auditioned, auditioned automatically on selection, double-clicked in, or dragged onto the
// arrangement.
class BrowserPanel final : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener, private juce::Timer {
public:
    static constexpr const char* dragPrefix = "ayotbi-sound:";

    BrowserPanel(DesktopController&, juce::PropertiesFile& settings);
    ~BrowserPanel() override;

    // Returns the track that new audio should go to, if the arrangement has one selected.
    std::function<project::Id()> targetTrack;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void chooseAudio();
    void focusSearch();
    void openSplice(const juce::String& prompt = {});
    [[nodiscard]] juce::String selectedSpliceSampleContext() const { return splice_.selectedSampleContext(); }
    [[nodiscard]] juce::PopupMenu savedSearchMenu();
    // Records a file that reached the project so it appears under recent imports.
    void noteImported(const juce::File&);

private:
    class Places;
    enum class Source { favourites, recent, folder };

    void timerCallback() override;
    void setSpliceMode(bool);
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow(int row) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    void returnKeyPressed(int row) override;
    void selectedRowsChanged(int lastRowSelected) override;
    juce::var getDragSourceDescription(const juce::SparseSet<int>& rows) override;
    void insertSound(int row);
    void previewSound();
    void startSamplePreview(const juce::File&);
    void addFolder();
    void removeFolder(int place);
    void selectPlace(int place);
    void refreshSounds();
    void editSampleMetadata();
    void editSampleFilter();
    void saveSearchAs();
    void runSearch(const SampleSearch&);
    void updateSearches(SampleSearches);
    [[nodiscard]] const SampleMetadata& metadata(const juce::File&) const;
    void refreshState();
    void storePlaces();
    [[nodiscard]] Source sourceOf(int place) const;

    DesktopController& controller_;
    juce::PropertiesFile& settings_;
    SampleLibrary sampleLibrary_;
    SampleFilter sampleFilter_;
    SampleSearches searches_;
    juce::StringArray favourites_, recent_, folders_;
    int place_ = 0;
    std::unique_ptr<Places> placesModel_;
    juce::ListBox places_;
    juce::Label title_, placesTitle_, soundEmpty_;
    IconButton addFolder_ { Icon::plus, juce::String::fromUTF8("폴더 추가") };
    juce::TextEditor soundSearch_;
    juce::TextButton switchSource_ { "Splice" };
    SplicePanel splice_;
    bool spliceMode_ = false;
    juce::TextButton savedSearches_ { juce::String::fromUTF8("저장된 검색") };
    juce::TextButton filter_ { juce::String::fromUTF8("필터…") };
    juce::TextButton editMetadata_ { juce::String::fromUTF8("태그·BPM·키…") };
    juce::TextButton audition_ { juce::String::fromUTF8("미리 듣기") };
    juce::TextButton favourite_ { juce::String::fromUTF8("즐겨찾기") };
    juce::TextButton autoPreview_ { juce::String::fromUTF8("자동") };
    juce::ToggleButton matchPreview_ { juce::String::fromUTF8("곡 템포·키에 맞춰 듣기") };
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") };
    juce::TimeSliceThread soundScan_ { "Sound library" };
    juce::WildcardFileFilter soundFilter_ { "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3", "*", "Audio" };
    juce::DirectoryContentsList soundFiles_ { &soundFilter_, soundScan_ };
    juce::ListBox soundList_ { juce::String::fromUTF8("오디오 파일"), this };
    std::vector<juce::File> soundResults_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

}
