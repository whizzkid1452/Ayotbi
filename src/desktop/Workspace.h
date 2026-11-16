#pragma once

#include "GridSelector.h"
#include "Timeline.h"
#include "SourceControlPanel.h"
#include "TransportButton.h"

namespace ayotbi::desktop {

class Workspace final : public juce::Component, public juce::FileDragAndDropTarget, public juce::MenuBarModel,
    private juce::Timer, private juce::ListBoxModel, private juce::ChangeListener {
public:
    static constexpr int defaultWidth = 1460;
    static constexpr int defaultHeight = 760;

    explicit Workspace(juce::File folder, bool demo = false);
    ~Workspace() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray&, int, int) override;
    [[nodiscard]] bool canClose() const { return !controller_.busy() && !controller_.inputActive() && !controller_.hasPendingMidiBackup() && controller_.canCloseWithoutSaving(); }
    void save() { controller_.save(); }
    [[nodiscard]] DesktopController& controller() { return controller_; }
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int, const juce::String&) override;
    void menuItemSelected(int, int) override {}

private:
    void timerCallback() override;
    void refresh();
    void refreshProjectPreferences();
    void storeProjectPreferences();
    void chooseAudio();

    void refreshClipInspector();
    void refreshDockVisibility();
    void refreshSoundLibraryState();
    void layoutMenuBar(juce::Rectangle<int>);
    void layoutTransport(juce::Rectangle<int>&);
    void layoutDock(juce::Rectangle<int>&);
    void showTool(std::unique_ptr<juce::Component>, juce::TextButton* tab = nullptr);
    void closeTool();
    void showLibrary(bool visible);
    void chooseSoundFolder();
    void refreshSounds();
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow(int row) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    void returnKeyPressed(int row) override;
    void insertSound(int row);
    void previewSound();
    void chooseOpenProject();
    void selectInputTrack(const project::Id&, bool monitor);
    void toggleRecord();
    void openProject(const juce::File&);
    void applyFades();
    void applyClipGain();
    void applyCrossfade();
    juce::MenuBarComponent menuBar_ { this };
    DesktopController controller_;
    Timeline timeline_;
    SourceControlPanel sourceControl_;
    juce::Viewport viewport_, toolViewport_;
    std::unique_ptr<juce::Component> tool_;
    juce::TextButton* activeTab_ = nullptr;
    bool choosingClip_ = false;
    juce::TextButton closeTool_ { juce::String::fromUTF8("패널 닫기") };
    juce::TextButton clipTab_ { juce::String::fromUTF8("클립") };
    juce::Component libraryPane_;
    juce::Label libraryTitle_, soundFolder_, soundEmpty_;
    juce::TextButton audition_ { juce::String::fromUTF8("미리 듣기") };
    juce::TextButton favourite_ { juce::String::fromUTF8("즐겨찾기") };
    juce::TextButton favouritesOnly_ { juce::String::fromUTF8("즐겨찾기만") };
    juce::ApplicationProperties preferences_;
    juce::StringArray favourites_, recentProjects_;
    juce::TextEditor soundSearch_;
    juce::TextButton chooseSoundFolder_ { juce::String::fromUTF8("폴더 열기") };
    juce::TimeSliceThread soundScan_ { "Sound library" };
    juce::WildcardFileFilter soundFilter_ { "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3", "*", "Audio" };
    juce::DirectoryContentsList soundFiles_ { &soundFilter_, soundScan_ };
    juce::ListBox soundList_ { juce::String::fromUTF8("오디오 파일"), this };
    std::vector<juce::File> soundResults_;
    bool libraryVisible_ = true;
    project::Id toolGeneration_;
    juce::String projectPreferencesKey_;
    bool recentProjectRegistered_ = false;
    juce::TextButton import_ { juce::String::fromUTF8("오디오 가져오기") }, save_ { juce::String::fromUTF8("저장") },
        undo_ { juce::String::fromUTF8("실행 취소") }, redo_ { juce::String::fromUTF8("다시 실행") }, demo_ { juce::String::fromUTF8("데모 열기") };
    TransportButton play_ { TransportButton::Icon::play }, stop_ { TransportButton::Icon::stop },
        record_ { TransportButton::Icon::record }, click_ { TransportButton::Icon::metronome };
    MetronomeMode enabledClickMode_ = MetronomeMode::playbackAndRecording;
    project::Id armedTrack_;
    project::Id inputGeneration_;
    juce::TextButton markers_ { juce::String::fromUTF8("마커") };
    juce::TextButton takes_ { juce::String::fromUTF8("테이크") };
    GridSelector grid_ { controller_ };
    juce::Label status_, projectTitle_;
    juce::Label clipInfo_, fadeInLabel_, fadeOutLabel_, clipGainLabel_;
    juce::ComboBox clipSelector_;
    std::vector<project::Id> clipOptions_;
    juce::TextEditor fadeIn_, fadeOut_, clipGain_;
    juce::TextButton split_ { juce::String::fromUTF8("재생 위치에서 분할") },
        fades_ { juce::String::fromUTF8("페이드 적용") }, erase_ { juce::String::fromUTF8("클립 삭제") };
    juce::TextButton setClipGain_ { juce::String::fromUTF8("게인 적용") },
        crossfade_ { juce::String::fromUTF8("크로스페이드") };
    std::optional<project::AudioClip> shownClip_;
    project::Id shownId_;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::TextButton input_ { juce::String::fromUTF8("입력·녹음") };

    juce::TextButton render_ { juce::String::fromUTF8("WAV 내보내기·청취") };
    juce::TextButton recovery_ { juce::String::fromUTF8("자동 저장·복구") };
    juce::TextButton plugins_ { juce::String::fromUTF8("장치") };
    juce::TextButton automation_ { juce::String::fromUTF8("자동화") };
    juce::TextButton routing_ { juce::String::fromUTF8("라우팅") };
    juce::TextButton piano_ { juce::String::fromUTF8("피아노롤") };
    juce::TextButton midi_ { juce::String::fromUTF8("미디·악기") }, mixer_ { juce::String::fromUTF8("믹서") };
};

}
