#include "BrowserPanel.h"
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

constexpr int fixedPlaces = 2;
constexpr int recentLimit = 30;

}

class BrowserPanel::Places final : public juce::ListBoxModel {
public:
    explicit Places(BrowserPanel& owner) : owner_(owner) {}

    int getNumRows() override { return fixedPlaces + owner_.folders_.size(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool) override
    {
        const bool active = row == owner_.place_;
        if (active) g.fillAll(selectionFill);
        const auto colour = active ? workspaceColours::text : secondary;
        if (row == 0) {
            g.setColour(colour);
            g.setFont(bodyFont());
            g.drawText(juce::String::fromUTF8("★"), 8, 0, 16, height, juce::Justification::centred);
        } else {
            drawIcon(g, row == 1 ? Icon::refresh : Icon::browser,
                juce::Rectangle<float>(8.0f, 0.0f, 16.0f, static_cast<float>(height)).withSizeKeepingCentre(14.0f, 14.0f), colour);
        }
        g.setColour(colour);
        g.setFont(active ? strongFont() : bodyFont());
        g.drawText(getNameForRow(row), 30, 0, width - 36, height, juce::Justification::centredLeft, true);
    }

    juce::String getNameForRow(int row) override
    {
        if (row == 0) return tr("즐겨찾기");
        if (row == 1) return tr("최근 가져온 파일");
        const auto index = row - fixedPlaces;
        return index >= 0 && index < owner_.folders_.size() ? juce::File(owner_.folders_[index]).getFileName() : juce::String();
    }

    void listBoxItemClicked(int row, const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu() && row >= fixedPlaces) {
            juce::PopupMenu menu;
            menu.addItem(tr("목록에서 폴더 빼기"), [safe = juce::Component::SafePointer(&owner_), row] { if (safe) safe->removeFolder(row); });
            menu.addItem(tr("Finder에서 보기"), [path = owner_.folders_[row - fixedPlaces]] { juce::File(path).revealToUser(); });
            menu.showMenuAsync({});
            return;
        }
        owner_.selectPlace(row);
    }

    juce::String getTooltipForRow(int row) override
    {
        const auto index = row - fixedPlaces;
        return index >= 0 && index < owner_.folders_.size() ? owner_.folders_[index] + tr(" · 오른쪽 클릭으로 목록에서 뺍니다.") : getNameForRow(row);
    }

private:
    BrowserPanel& owner_;
};

BrowserPanel::BrowserPanel(DesktopController& controller, juce::PropertiesFile& settings)
    : controller_(controller), settings_(settings), placesModel_(std::make_unique<Places>(*this)), places_(tr("장소"), placesModel_.get())
{
    favourites_.addLines(settings_.getValue("favouriteSounds"));
    recent_.addLines(settings_.getValue("recentSounds"));
    folders_.addLines(settings_.getValue("soundFolders"));
    for (auto* list : { &favourites_, &recent_, &folders_ }) list->removeEmptyStrings();
    place_ = juce::jlimit(0, fixedPlaces + folders_.size() - 1, settings_.getIntValue("soundPlace", folders_.isEmpty() ? 0 : fixedPlaces));

    for (auto* component : std::initializer_list<juce::Component*> { &title_, &placesTitle_, &places_, &addFolder_, &import_,
             &soundSearch_, &soundList_, &audition_, &favourite_, &autoPreview_, &soundEmpty_ })
        addAndMakeVisible(component);

    for (auto* label : { &title_, &placesTitle_ }) {
        label->setFont(strongFont(captionSize));
        label->setColour(juce::Label::textColourId, secondary);
    }
    title_.setText(tr("소리 탐색"), juce::dontSendNotification);
    placesTitle_.setText(tr("장소"), juce::dontSendNotification);
    soundEmpty_.setColour(juce::Label::textColourId, secondary);
    soundEmpty_.setFont(bodyFont());
    soundEmpty_.setJustificationType(juce::Justification::centredTop);
    soundEmpty_.setInterceptsMouseClicks(false, false);
    places_.setRowHeight(24);
    places_.setColour(juce::ListBox::backgroundColourId, sidebar);
    places_.updateContent();

    addFolder_.onClick = [this] { addFolder(); };
    audition_.onClick = [this] { previewSound(); };
    audition_.setTooltip(tr("선택한 파일을 미리 듣습니다."));
    autoPreview_.setClickingTogglesState(true);
    autoPreview_.setToggleState(settings_.getBoolValue("soundAutoPreview", false), juce::dontSendNotification);
    autoPreview_.setTooltip(tr("자동 미리 듣기 · 켜면 파일을 고를 때마다 바로 들려줍니다."));
    autoPreview_.onClick = [this] {
        settings_.setValue("soundAutoPreview", autoPreview_.getToggleState());
        if (!autoPreview_.getToggleState()) controller_.stopPreview();
    };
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
    soundList_.setRowHeight(22);
    soundList_.setColour(juce::ListBox::backgroundColourId, sidebar);
    soundList_.setTooltip(tr("더블클릭하면 재생 위치에 가져오고, 편곡으로 끌어 놓으면 놓은 위치에 가져옵니다."));
    soundSearch_.setTitle(tr("소리 이름 검색"));
    soundSearch_.setTextToShowWhenEmpty(tr("파일 이름 검색"), disabled);
    soundSearch_.onTextChange = [this] { refreshSounds(); };
    import_.onClick = [this] { chooseAudio(); };
    import_.setTooltip(tr("오디오 파일을 골라 재생 위치에 가져옵니다."));
    soundFiles_.addChangeListener(this);
    soundScan_.startThread();
    selectPlace(place_);
    startTimerHz(10);
}

BrowserPanel::~BrowserPanel()
{
    stopTimer();
    soundFiles_.removeChangeListener(this);
    soundFiles_.clear();
    soundScan_.stopThread(1000);
    soundList_.setModel(nullptr);
    places_.setModel(nullptr);
}

void BrowserPanel::visibilityChanged()
{
    if (!isVisible()) controller_.stopPreview();
}

void BrowserPanel::paint(juce::Graphics& g)
{
    g.fillAll(sidebar);
    g.setColour(separator);
    g.fillRect(12, places_.getBottom() + 5, getWidth() - 24, 1);
}

void BrowserPanel::resized()
{
    auto area = getLocalBounds().reduced(12, 8);
    title_.setBounds(area.removeFromTop(26));
    auto placesHeader = area.removeFromTop(22);
    addFolder_.setBounds(placesHeader.removeFromRight(22));
    placesTitle_.setBounds(placesHeader);
    const auto placeRows = juce::jlimit(3, 7, fixedPlaces + folders_.size());
    places_.setBounds(area.removeFromTop(placeRows * 24));
    area.removeFromTop(12);
    soundSearch_.setBounds(area.removeFromTop(controlHeight + 2));
    area.removeFromTop(6);

    import_.setBounds(area.removeFromBottom(controlHeight + 4));
    area.removeFromBottom(6);
    auto actions = area.removeFromBottom(controlHeight);
    autoPreview_.setBounds(actions.removeFromRight(52));
    actions.removeFromRight(6);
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

BrowserPanel::Source BrowserPanel::sourceOf(int place) const
{
    return place == 0 ? Source::favourites : place == 1 ? Source::recent : Source::folder;
}

void BrowserPanel::selectPlace(int place)
{
    place_ = juce::jlimit(0, fixedPlaces + folders_.size() - 1, place);
    settings_.setValue("soundPlace", place_);
    if (sourceOf(place_) == Source::folder) soundFiles_.setDirectory(juce::File(folders_[place_ - fixedPlaces]), false, true);
    else soundFiles_.clear();
    places_.repaint();
    refreshSounds();
}

void BrowserPanel::addFolder()
{
    chooser_ = std::make_unique<juce::FileChooser>(tr("소리 탐색에 추가할 폴더"), juce::File {});
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            const auto directory = chooser.getResult();
            if (!safe || !directory.isDirectory()) return;

            const auto path = directory.getFullPathName();
            if (!safe->folders_.contains(path)) safe->folders_.add(path);
            safe->storePlaces();
            safe->places_.updateContent();
            safe->resized();
            safe->selectPlace(fixedPlaces + safe->folders_.indexOf(path));
        });
}

void BrowserPanel::removeFolder(int place)
{
    const auto index = place - fixedPlaces;
    if (index < 0 || index >= folders_.size()) return;
    folders_.remove(index);
    storePlaces();
    places_.updateContent();
    resized();
    selectPlace(place_ == place ? 0 : place_ > place ? place_ - 1 : place_);
}

void BrowserPanel::storePlaces()
{
    settings_.setValue("soundFolders", folders_.joinIntoString("\n"));
    settings_.setValue("recentSounds", recent_.joinIntoString("\n"));
}

void BrowserPanel::noteImported(const juce::File& file)
{
    const auto path = file.getFullPathName();
    recent_.removeString(path);
    recent_.insert(0, path);
    while (recent_.size() > recentLimit) recent_.remove(recent_.size() - 1);
    storePlaces();
    if (sourceOf(place_) == Source::recent) refreshSounds();
}

void BrowserPanel::chooseAudio()
{
    chooser_ = std::make_unique<juce::FileChooser>(tr("오디오 파일 가져오기"), juce::File {}, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer(this)](const juce::FileChooser& chooser) {
            if (!safe || !chooser.getResult().existsAsFile()) return;
            safe->noteImported(chooser.getResult());
            safe->controller_.importFile(chooser.getResult());
        });
}

void BrowserPanel::refreshSounds()
{
    const auto search = soundSearch_.getText().trim();
    std::vector<juce::File> matches;
    const auto source = sourceOf(place_);
    if (source != Source::folder) {
        for (const auto& path : source == Source::favourites ? favourites_ : recent_) {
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

    const auto source = sourceOf(place_);
    auto message = tr("표시할 오디오 파일이 없습니다.");
    if (source == Source::favourites) message = tr("파일을 고르고 ‘즐겨찾기’를 누르면 여기에 모입니다.");
    else if (source == Source::recent) message = tr("가져온 오디오 파일이 여기에 쌓입니다.");
    else if (soundFiles_.isStillLoading()) message = tr("오디오 파일을 찾는 중…");
    if (folders_.isEmpty() && source != Source::folder) message += tr("\n\n+를 눌러 소리 폴더를 추가하세요.");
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

    g.setColour(workspaceColours::text);
    g.setFont(bodyFont());
    g.drawFittedText(getNameForRow(row), 6, 0, std::max(0, width - 12), height, juce::Justification::centredLeft, 1);
}

void BrowserPanel::selectedRowsChanged(int row)
{
    if (!autoPreview_.getToggleState() || row < 0 || row >= getNumRows()) return;
    controller_.stopPreview();
    controller_.previewAudio(soundResults_[static_cast<std::size_t>(row)]);
}

juce::var BrowserPanel::getDragSourceDescription(const juce::SparseSet<int>& rows)
{
    if (rows.size() != 1) return {};
    const auto row = rows[0];
    if (row < 0 || row >= getNumRows()) return {};
    return juce::String(dragPrefix) + soundResults_[static_cast<std::size_t>(row)].getFullPathName();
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

    const auto file = soundResults_[static_cast<std::size_t>(row)];
    noteImported(file);
    controller_.importFile(file, DesktopController::ImportPlacement { target, project::snapTimelineTicks(*source.project, *position, controller_.gridDivision()) });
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
