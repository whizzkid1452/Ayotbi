#include "BrowserPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

}

BrowserPanel::BrowserPanel(DesktopController& controller, juce::PropertiesFile& settings) : controller_(controller), settings_(settings)
{
    favourites_.addLines(settings_.getValue("favouriteSounds"));
    for (auto* component : std::initializer_list<juce::Component*> { &title_, &import_, &soundFolder_, &soundSearch_,
             &chooseSoundFolder_, &soundList_, &audition_, &favourite_, &favouritesOnly_, &soundEmpty_ })
        addAndMakeVisible(component);

    title_.setText(tr("소리 탐색"), juce::dontSendNotification);
    title_.setFont(strongFont(captionSize));
    title_.setColour(juce::Label::textColourId, secondary);
    soundEmpty_.setColour(juce::Label::textColourId, secondary);
    soundEmpty_.setFont(bodyFont());
    soundEmpty_.setJustificationType(juce::Justification::centredTop);
    soundEmpty_.setInterceptsMouseClicks(false, false);
    soundFolder_.setFont(bodyFont());
    soundFolder_.setColour(juce::Label::textColourId, secondary);
    soundFolder_.setText(tr("오디오 폴더 선택"), juce::dontSendNotification);

    audition_.onClick = [this] { previewSound(); };
    audition_.setTooltip(tr("선택한 파일을 미리 듣습니다."));
    favourite_.onClick = [this] {
        const auto row = soundList_.getSelectedRow();
        if (row < 0 || row >= getNumRows()) return;

        const auto path = soundResults_[static_cast<std::size_t>(row)].getFullPathName();
        if (favourites_.contains(path)) favourites_.removeString(path);
        else favourites_.add(path);
        settings_.setValue("favouriteSounds", favourites_.joinIntoString("\n"));
        refreshSounds();
    };
    favourite_.setTooltip(tr("선택한 파일을 즐겨찾기에 추가하거나 뺍니다."));
    favouritesOnly_.setClickingTogglesState(true);
    favouritesOnly_.onClick = [this] { refreshSounds(); };
    favouritesOnly_.setTooltip(tr("즐겨찾기한 파일만 표시합니다."));
    soundList_.setRowHeight(22);
    soundList_.setColour(juce::ListBox::backgroundColourId, sidebar);
    soundSearch_.setTitle(tr("소리 이름 검색"));
    soundSearch_.setTextToShowWhenEmpty(tr("파일 이름 검색"), disabled);
    soundSearch_.onTextChange = [this] { refreshSounds(); };
    chooseSoundFolder_.onClick = [this] { chooseSoundFolder(); };
    chooseSoundFolder_.setTooltip(tr("소리를 찾을 폴더를 고릅니다."));
    import_.onClick = [this] { chooseAudio(); };
    import_.setTooltip(tr("오디오 파일을 골라 재생 위치에 가져옵니다."));
    soundFiles_.addChangeListener(this);
    soundScan_.startThread();
    refreshState();
    startTimerHz(10);
}

BrowserPanel::~BrowserPanel()
{
    stopTimer();
    soundFiles_.removeChangeListener(this);
    soundFiles_.clear();
    soundScan_.stopThread(1000);
    soundList_.setModel(nullptr);
}

void BrowserPanel::visibilityChanged()
{
    if (!isVisible()) controller_.stopPreview();
}

void BrowserPanel::paint(juce::Graphics& g)
{
    g.fillAll(sidebar);
}

void BrowserPanel::resized()
{
    auto area = getLocalBounds().reduced(12, 8);
    title_.setBounds(area.removeFromTop(26));
    area.removeFromTop(4);
    soundSearch_.setBounds(area.removeFromTop(controlHeight + 2));
    area.removeFromTop(6);
    auto buttons = area.removeFromTop(controlHeight);
    chooseSoundFolder_.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 3));
    buttons.removeFromLeft(6);
    favouritesOnly_.setBounds(buttons);
    area.removeFromTop(4);
    soundFolder_.setBounds(area.removeFromTop(20));

    import_.setBounds(area.removeFromBottom(controlHeight + 4));
    area.removeFromBottom(6);
    auto actions = area.removeFromBottom(controlHeight);
    audition_.setBounds(actions.removeFromLeft(actions.getWidth() / 2 - 3));
    actions.removeFromLeft(6);
    favourite_.setBounds(actions);
    area.removeFromBottom(6);
    soundList_.setBounds(area);
    soundEmpty_.setBounds(area.reduced(6, 22));
}

void BrowserPanel::timerCallback()
{
    audition_.setButtonText(controller_.previewing() ? tr("듣기 정지") : tr("미리 듣기"));
    const bool soundSelected = soundList_.getSelectedRow() >= 0;
    audition_.setEnabled(soundSelected || controller_.previewing());
    favourite_.setEnabled(soundSelected);
    import_.setEnabled(!controller_.busy() && !controller_.inputActive() && !controller_.editingLocked());
}

void BrowserPanel::chooseSoundFolder()
{
    chooser_ = std::make_unique<juce::FileChooser>(tr("소리 탐색 폴더"), soundFiles_.getDirectory());
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            const auto directory = chooser.getResult();
            if (!safe || !directory.isDirectory()) return;

            safe->soundFolder_.setText(directory.getFileName(), juce::dontSendNotification);
            safe->soundFolder_.setTooltip(directory.getFullPathName());
            safe->soundFiles_.setDirectory(directory, false, true);
            safe->refreshSounds();
        });
}

void BrowserPanel::chooseAudio()
{
    chooser_ = std::make_unique<juce::FileChooser>(tr("오디오 파일 가져오기"), juce::File {}, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (safe && chooser.getResult().existsAsFile()) safe->controller_.importFile(chooser.getResult());
        });
}

void BrowserPanel::refreshSounds()
{
    const auto search = soundSearch_.getText().trim();
    std::vector<juce::File> matches;
    if (favouritesOnly_.getToggleState()) {
        for (const auto& path : favourites_) {
            if (!juce::File::isAbsolutePath(path)) continue;

            const auto file = juce::File(path);
            if (file.getFileName().containsIgnoreCase(search)) matches.push_back(file);
        }
    } else {
        const auto count = soundFiles_.getNumFiles();
        for (int index = 0; index < count; ++index) {
            const auto file = soundFiles_.getFile(index);
            if (file != juce::File {} && file.getFileName().containsIgnoreCase(search))
                matches.push_back(file);
        }
    }

    if (matches == soundResults_) {
        refreshState();
        soundList_.repaint();
        return;
    }

    soundResults_ = std::move(matches);
    soundList_.deselectAllRows();
    soundList_.updateContent();
    soundList_.repaint();
    refreshState();
}

void BrowserPanel::refreshState()
{
    soundEmpty_.setVisible(soundResults_.empty());
    if (!soundResults_.empty()) return;

    auto message = tr("폴더를 열어 소리를 찾아보세요.");
    if (favouritesOnly_.getToggleState()) message = tr("표시할 즐겨찾기가 없습니다.");
    else if (soundFiles_.isStillLoading()) message = tr("오디오 파일을 찾는 중…");
    else if (soundFiles_.getDirectory().isDirectory()) message = tr("표시할 오디오 파일이 없습니다.");
    soundEmpty_.setText(message, juce::dontSendNotification);
}

void BrowserPanel::changeListenerCallback(juce::ChangeBroadcaster*)
{
    refreshSounds();
}

int BrowserPanel::getNumRows()
{
    return static_cast<int>(soundResults_.size());
}

juce::String BrowserPanel::getNameForRow(int row)
{
    if (row < 0 || row >= getNumRows()) return {};

    const auto& file = soundResults_[static_cast<std::size_t>(row)];
    return (favourites_.contains(file.getFullPathName()) ? tr("★ ") : juce::String()) + file.getFileName();
}

void BrowserPanel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (selected) g.fillAll(selectionFill);

    g.setColour(text);
    g.setFont(bodyFont());
    g.drawFittedText(getNameForRow(row), 6, 0, std::max(0, width - 12), height, juce::Justification::centredLeft, 1);
}

void BrowserPanel::listBoxItemDoubleClicked(int row, const juce::MouseEvent&)
{
    insertSound(row);
}

void BrowserPanel::returnKeyPressed(int row)
{
    insertSound(row);
}

void BrowserPanel::insertSound(int row)
{
    if (row < 0 || row >= getNumRows()) return;

    const auto source = controller_.snapshot();
    const auto position = project::ticksAtSeconds(*source.project, std::max(0.0, controller_.positionSeconds()));
    if (!position) return;

    auto target = targetTrack ? targetTrack() : project::Id {};
    const auto track = source.project->tracks.find(target);
    if (track == source.project->tracks.end() || track->second.kind != project::TrackKind::audio) target.clear();

    controller_.importFile(soundResults_[static_cast<std::size_t>(row)],
        DesktopController::ImportPlacement { target, project::snapTimelineTicks(*source.project, *position, controller_.gridDivision()) });
}

void BrowserPanel::previewSound()
{
    if (controller_.previewing()) {
        controller_.stopPreview();
        return;
    }

    const auto row = soundList_.getSelectedRow();
    if (row < 0 || row >= getNumRows()) return;

    controller_.previewAudio(soundResults_[static_cast<std::size_t>(row)]);
}

}
