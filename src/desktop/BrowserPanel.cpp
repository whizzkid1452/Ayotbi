#include "BrowserPanel.h"
#include "WorkspaceColours.h"

#include <algorithm>

namespace ayotbi::desktop {
namespace {

using namespace workspaceColours;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

constexpr int fixedPlaces = 2;
constexpr int recentLimit = 30;

template<typename Read, typename Apply>
void showSampleDialog(juce::AlertWindow& dialog, std::initializer_list<const char*> fields, Read read, Apply apply)
{
    auto* window = &dialog;
    const auto submit = tr("적용");
    window->addButton(submit, 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const auto validate = [window, submit, read] { window->getButton(submit)->setEnabled(read().has_value()); };
    for (const auto* field : fields) window->getTextEditor(field)->onTextChange = validate;

    validate();
    window->enterModalState(true, juce::ModalCallbackFunction::create([read, apply](int choice) {
        if (choice != 1) return;

        if (auto value = read()) apply(std::move(*value));
    }), true);
}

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
    : controller_(controller), settings_(settings), sampleLibrary_(readSampleLibrary(settings)),
      searches_(readSampleSearches(settings)), placesModel_(std::make_unique<Places>(*this)), places_(tr("장소"), placesModel_.get()), splice_(controller)
{
    favourites_.addLines(settings_.getValue("favouriteSounds"));
    recent_.addLines(settings_.getValue("recentSounds"));
    folders_.addLines(settings_.getValue("soundFolders"));
    for (auto* list : { &favourites_, &recent_, &folders_ }) list->removeEmptyStrings();
    place_ = juce::jlimit(0, fixedPlaces + folders_.size() - 1, settings_.getIntValue("soundPlace", folders_.isEmpty() ? 0 : fixedPlaces));

    for (auto* component : std::initializer_list<juce::Component*> { &title_, &placesTitle_, &places_, &addFolder_, &import_,
             &soundSearch_, &savedSearches_, &filter_, &editMetadata_, &soundList_, &audition_, &favourite_, &autoPreview_, &matchPreview_, &soundEmpty_ })
        addAndMakeVisible(component);

    addAndMakeVisible(switchSource_);
    addChildComponent(splice_);
    switchSource_.setComponentID("splice-source-toggle");
    switchSource_.onClick = [this] { if (spliceMode_) setSpliceMode(false); else openSplice(); };
    splice_.targetTrack = [this] { return targetTrack ? targetTrack() : project::Id {}; };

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
    matchPreview_.setToggleState(settings_.getBoolValue("soundMatchPreview", false), juce::dontSendNotification);
    matchPreview_.setTooltip(tr("기록한 BPM과 조성을 사용해 현재 재생 위치의 템포와 곡 조성에 맞춰 듣습니다."));
    matchPreview_.onClick = [this] {
        settings_.setValue("soundMatchPreview", matchPreview_.getToggleState());
        controller_.stopPreview();
        if (autoPreview_.getToggleState()) selectedRowsChanged(soundList_.getSelectedRow());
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
    soundList_.setComponentID("sample-results");
    soundList_.setRowHeight(38);
    soundList_.setColour(juce::ListBox::backgroundColourId, sidebar);
    soundList_.setTooltip(tr("더블클릭하면 재생 위치에 가져오고, 편곡으로 끌어 놓으면 놓은 위치에 가져옵니다."));
    soundSearch_.setTitle(tr("파일 이름 또는 태그 검색"));
    soundSearch_.setTextToShowWhenEmpty(tr("파일 이름 또는 태그 검색"), disabled);
    soundSearch_.onTextChange = [this] { refreshSounds(); };
    savedSearches_.onClick = [this] {
        savedSearchMenu().showMenuAsync(juce::PopupMenu::Options().withTargetComponent(savedSearches_));
    };
    filter_.setTooltip(tr("태그, BPM 범위, 조성을 함께 적용해 현재 장소의 파일을 거릅니다."));
    filter_.onClick = [this] { editSampleFilter(); };
    editMetadata_.setTooltip(tr("선택한 파일의 태그, BPM, 조성을 기록합니다."));
    editMetadata_.onClick = [this] { editSampleMetadata(); };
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

void BrowserPanel::focusSearch()
{
    if (spliceMode_) splice_.focusSearch();
    else soundSearch_.grabKeyboardFocus();
}

void BrowserPanel::openSplice(const juce::String& prompt)
{
    setSpliceMode(true);
    splice_.open(prompt);
}

void BrowserPanel::setSpliceMode(bool active)
{
    if (spliceMode_ == active) return;

    spliceMode_ = active;
    controller_.stopPreview();
    switchSource_.setButtonText(active ? tr("로컬 파일") : "Splice");
    title_.setText(active ? "Splice" : tr("소리 탐색"), juce::dontSendNotification);
    for (auto* child : std::initializer_list<juce::Component*> { &placesTitle_, &places_, &addFolder_, &import_,
        &soundSearch_, &savedSearches_, &filter_, &editMetadata_, &soundList_, &audition_, &favourite_, &autoPreview_, &matchPreview_, &soundEmpty_ })
        child->setVisible(!active);

    splice_.setVisible(active);
    if (!active) refreshState();
    resized();
    repaint();
}

void BrowserPanel::paint(juce::Graphics& g)
{
    g.fillAll(sidebar);
    if (spliceMode_) return;

    g.setColour(separator);
    g.fillRect(12, places_.getBottom() + 5, getWidth() - 24, 1);
}

void BrowserPanel::resized()
{
    auto area = getLocalBounds().reduced(12, 8);
    auto header = area.removeFromTop(26);
    switchSource_.setBounds(header.removeFromRight(76));
    title_.setBounds(header);
    if (spliceMode_) {
        area.removeFromTop(6);
        splice_.setBounds(area);
        return;
    }
    auto placesHeader = area.removeFromTop(22);
    addFolder_.setBounds(placesHeader.removeFromRight(22));
    placesTitle_.setBounds(placesHeader);
    const auto placeRows = juce::jlimit(3, 7, fixedPlaces + folders_.size());
    places_.setBounds(area.removeFromTop(placeRows * 24));
    area.removeFromTop(12);
    auto search = area.removeFromTop(controlHeight + 2);
    savedSearches_.setBounds(search.removeFromRight(76));
    search.removeFromRight(4);
    soundSearch_.setBounds(search);
    area.removeFromTop(6);
    auto metadata = area.removeFromTop(controlHeight);
    filter_.setBounds(metadata.removeFromLeft(metadata.getWidth() / 2 - 3));
    metadata.removeFromLeft(6);
    editMetadata_.setBounds(metadata);
    area.removeFromTop(6);

    import_.setBounds(area.removeFromBottom(controlHeight + 4));
    area.removeFromBottom(6);
    auto actions = area.removeFromBottom(controlHeight);
    autoPreview_.setBounds(actions.removeFromRight(52));
    actions.removeFromRight(6);
    audition_.setBounds(actions.removeFromLeft(actions.getWidth() / 2 - 3));
    actions.removeFromLeft(6);
    favourite_.setBounds(actions);
    area.removeFromBottom(4);
    matchPreview_.setBounds(area.removeFromBottom(controlHeight));
    area.removeFromBottom(6);
    soundList_.setBounds(area);
    soundEmpty_.setBounds(area.reduced(6, 22));
}

void BrowserPanel::timerCallback()
{
    if (spliceMode_) return;

    audition_.setButtonText(controller_.previewing() ? tr("듣기 정지") : tr("미리 듣기"));
    const bool soundSelected = soundList_.getSelectedRow() >= 0;
    audition_.setEnabled(soundSelected || controller_.previewing());
    favourite_.setEnabled(soundSelected);
    editMetadata_.setEnabled(soundSelected);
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

const SampleMetadata& BrowserPanel::metadata(const juce::File& file) const
{
    static const SampleMetadata empty;
    const auto found = sampleLibrary_.find(file.getFullPathName());
    return found == sampleLibrary_.end() ? empty : found->second;
}

void BrowserPanel::editSampleMetadata()
{
    const auto row = soundList_.getSelectedRow();
    if (row < 0 || row >= getNumRows()) return;

    const auto file = soundResults_[static_cast<std::size_t>(row)];
    const auto& existing = metadata(file);
    auto* dialog = new juce::AlertWindow(tr("샘플 태그·BPM·키"), file.getFileName(), juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("tags", existing.tags.joinIntoString(", "), tr("태그 (쉼표로 구분)"));
    dialog->addTextEditor("bpm", existing.bpm ? juce::String(*existing.bpm) : juce::String(), tr("BPM (20~300)"));
    dialog->getTextEditor("bpm")->setInputRestrictions(12, "0123456789.");
    dialog->addComboBox("key", sampleKeyChoices(), tr("조성"));
    dialog->getComboBoxComponent("key")->setSelectedItemIndex(sampleKeyIndex(existing.key), juce::dontSendNotification);
    const auto read = [dialog]() -> std::optional<SampleMetadata> {
        const auto text = dialog->getTextEditorContents("bpm").trim();
        const auto bpm = sampleBpm(text);
        if (text.isNotEmpty() && !bpm) return {};

        const auto key = sampleKeyAt(dialog->getComboBoxComponent("key")->getSelectedItemIndex());
        return SampleMetadata { sampleTags(dialog->getTextEditorContents("tags")), bpm, key };
    };
    showSampleDialog(*dialog, { "bpm" }, read, [safe = juce::Component::SafePointer(this), file](SampleMetadata sample) {
        if (!safe) return;

        const auto path = file.getFullPathName();
        if (sample.empty()) safe->sampleLibrary_.erase(path);
        else safe->sampleLibrary_.insert_or_assign(path, std::move(sample));
        if (!writeSampleLibrary(safe->settings_, safe->sampleLibrary_))
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("샘플 정보 저장"), tr("설정 파일에 저장하지 못했습니다."));
        safe->refreshSounds();
    });
}

void BrowserPanel::editSampleFilter()
{
    auto* dialog = new juce::AlertWindow(tr("샘플 필터"), tr("비운 조건은 적용하지 않습니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("tags", sampleFilter_.tags.joinIntoString(", "), tr("모두 포함할 태그 (쉼표로 구분)"));
    dialog->addTextEditor("minimum", sampleFilter_.minimumBpm ? juce::String(*sampleFilter_.minimumBpm) : juce::String(), tr("최소 BPM"));
    dialog->addTextEditor("maximum", sampleFilter_.maximumBpm ? juce::String(*sampleFilter_.maximumBpm) : juce::String(), tr("최대 BPM"));
    for (const auto* field : { "minimum", "maximum" }) dialog->getTextEditor(field)->setInputRestrictions(12, "0123456789.");
    dialog->addComboBox("key", sampleKeyChoices(), tr("조성"));
    dialog->getComboBoxComponent("key")->setSelectedItemIndex(sampleKeyIndex(sampleFilter_.key), juce::dontSendNotification);
    const auto read = [dialog]() -> std::optional<SampleFilter> {
        const auto low = dialog->getTextEditorContents("minimum").trim();
        const auto high = dialog->getTextEditorContents("maximum").trim();
        const auto minimum = sampleBpm(low);
        const auto maximum = sampleBpm(high);
        if ((low.isNotEmpty() && !minimum) || (high.isNotEmpty() && !maximum)
            || (minimum && maximum && *minimum > *maximum)) return {};

        const auto key = sampleKeyAt(dialog->getComboBoxComponent("key")->getSelectedItemIndex());
        return SampleFilter { sampleTags(dialog->getTextEditorContents("tags")), minimum, maximum, key };
    };
    showSampleDialog(*dialog, { "minimum", "maximum" }, read, [safe = juce::Component::SafePointer(this)](SampleFilter filter) {
        if (!safe) return;

        safe->sampleFilter_ = std::move(filter);
        safe->filter_.setToggleState(safe->sampleFilter_.active(), juce::dontSendNotification);
        safe->refreshSounds();
    });
}

juce::PopupMenu BrowserPanel::savedSearchMenu()
{
    const auto safe = juce::Component::SafePointer(this);
    juce::PopupMenu menu, remove;
    menu.addItem(tr("현재 검색 저장…"), [safe] { if (safe) safe->saveSearchAs(); });
    if (!searches_.empty()) menu.addSeparator();
    for (const auto& [name, search] : searches_) {
        const bool present = !juce::File::isAbsolutePath(search.place) || juce::File(search.place).isDirectory();
        menu.addItem(name + (present ? juce::String {} : tr(" · 폴더 없음")), present, false,
            [safe, search] { if (safe) safe->runSearch(search); });
        remove.addItem(name, [safe, name] {
            if (!safe) return;
            auto next = safe->searches_;
            next.erase(name);
            safe->updateSearches(std::move(next));
        });
    }
    if (!searches_.empty()) menu.addSubMenu(tr("저장된 검색 삭제"), remove);
    return menu;
}

void BrowserPanel::saveSearchAs()
{
    const auto source = sourceOf(place_);
    const auto place = source == Source::folder ? folders_[place_ - fixedPlaces]
        : juce::String(source == Source::recent ? "recent" : "favourites");
    SampleSearch search { soundSearch_.getText(), place, sampleFilter_ };
    auto* dialog = new juce::AlertWindow(tr("현재 검색 저장"), tr("현재 장소와 검색어, 태그·BPM·조성을 함께 저장합니다."),
        juce::MessageBoxIconType::NoIcon, getTopLevelComponent());
    dialog->addTextEditor("name", search.query, tr("검색 이름"));
    const auto safe = juce::Component::SafePointer(this);
    const auto read = [dialog, safe]() -> std::optional<juce::String> {
        const auto name = dialog->getTextEditorContents("name").trim();
        if (!safe || name.isEmpty() || safe->searches_.contains(name)) return {};
        return name;
    };
    showSampleDialog(*dialog, { "name" }, read, [safe, search = std::move(search)](juce::String name) {
        if (!safe) return;
        auto next = safe->searches_;
        next.emplace(std::move(name), search);
        safe->updateSearches(std::move(next));
    });
}

void BrowserPanel::runSearch(const SampleSearch& search)
{
    int place = search.place == "favourites" ? 0 : 1;
    if (juce::File::isAbsolutePath(search.place)) {
        if (!juce::File(search.place).isDirectory()) return;
        if (!folders_.contains(search.place)) {
            folders_.add(search.place);
            storePlaces();
            places_.updateContent();
            resized();
        }
        place = fixedPlaces + folders_.indexOf(search.place);
    }

    sampleFilter_ = search.filter;
    filter_.setToggleState(sampleFilter_.active(), juce::dontSendNotification);
    soundSearch_.setText(search.query, false);
    selectPlace(place);
}

void BrowserPanel::updateSearches(SampleSearches next)
{
    if (!writeSampleSearches(settings_, next)) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
            tr("검색식 저장"), tr("설정 파일에 저장하지 못했습니다."));
        return;
    }
    searches_ = std::move(next);
}

void BrowserPanel::refreshSounds()
{
    const auto search = soundSearch_.getText().trim();
    std::vector<juce::File> matches;
    const auto add = [&](const juce::File& file) {
        const auto& sample = metadata(file);
        const auto textMatches = file.getFileName().containsIgnoreCase(search)
            || std::ranges::any_of(sample.tags, [&](const auto& tag) { return tag.containsIgnoreCase(search); });
        if (textMatches && sampleFilter_.matches(sample)) matches.push_back(file);
    };
    const auto source = sourceOf(place_);
    if (source != Source::folder) {
        for (const auto& path : source == Source::favourites ? favourites_ : recent_) {
            if (!juce::File::isAbsolutePath(path)) continue;

            add(juce::File(path));
        }
    } else {
        const auto count = soundFiles_.getNumFiles();
        for (int index = 0; index < count; ++index) {
            const auto file = soundFiles_.getFile(index);
            if (file != juce::File {}) add(file);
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
    soundEmpty_.setVisible(!spliceMode_ && soundResults_.empty());
    if (!soundResults_.empty()) return;

    const auto source = sourceOf(place_);
    auto message = tr("표시할 오디오 파일이 없습니다.");
    if (source == Source::folder && soundFiles_.isStillLoading()) message = tr("오디오 파일을 찾는 중…");
    else if (sampleFilter_.active() || soundSearch_.getText().trim().isNotEmpty()) message = tr("검색 조건에 맞는 오디오 파일이 없습니다.");
    else if (source == Source::favourites) message = tr("파일을 고르고 ‘즐겨찾기’를 누르면 여기에 모입니다.");
    else if (source == Source::recent) message = tr("가져온 오디오 파일이 여기에 쌓입니다.");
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
    if (row < 0 || row >= getNumRows()) return;

    const auto& sample = metadata(soundResults_[static_cast<std::size_t>(row)]);
    juce::StringArray details;
    if (sample.bpm) details.add(juce::String(*sample.bpm) + " BPM");
    if (sample.key) details.add(sampleKeyLabel(*sample.key));
    for (const auto& tag : sample.tags) details.add(tag);

    const auto areaWidth = std::max(0, width - 12);
    g.setColour(workspaceColours::text);
    g.setFont(bodyFont());
    g.drawFittedText(getNameForRow(row), 6, 0, areaWidth, details.isEmpty() ? height : 21, juce::Justification::centredLeft, 1);
    if (!details.isEmpty()) {
        g.setColour(secondary);
        g.setFont(captionFont());
        g.drawFittedText(details.joinIntoString(tr(" · ")), 6, 21, areaWidth, height - 21, juce::Justification::centredLeft, 1);
    }
}

void BrowserPanel::selectedRowsChanged(int row)
{
    if (!autoPreview_.getToggleState() || row < 0 || row >= getNumRows()) return;
    startSamplePreview(soundResults_[static_cast<std::size_t>(row)]);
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
    controller_.importFile(file, DesktopController::ImportPlacement { target, controller_.snapArrangementPosition(*source.project, *position) });
}

void BrowserPanel::previewSound()
{
    if (controller_.previewing()) {
        controller_.stopPreview();
        return;
    }

    const auto row = soundList_.getSelectedRow();
    if (row < 0 || row >= getNumRows()) return;

    startSamplePreview(soundResults_[static_cast<std::size_t>(row)]);
}

void BrowserPanel::startSamplePreview(const juce::File& file)
{
    if (matchPreview_.getToggleState()) controller_.previewMatchedSample(file, metadata(file));
    else controller_.previewAudio(file);
}

}
