#include "MediaRepairPanel.h"

#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

class MediaRepairPanel final : public juce::Component, private juce::Timer {
public:
    explicit MediaRepairPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(700, 230);
        addAndMakeVisible(assets_);
        addAndMakeVisible(fileName_);
        addAndMakeVisible(metadata_);
        addAndMakeVisible(relink_);
        addAndMakeVisible(status_);
        assets_.setTitle(tr("누락 미디어 선택"));
        fileName_.setReadOnly(true);
        fileName_.setTitle(tr("프로젝트에 등록된 파일 이름"));
        assets_.onChange = [this] { showSelected(); };
        relink_.onClick = [this] { chooseSource(); };
        timerCallback();
        startTimerHz(5);
    }

    void resized() override
    {
        assets_.setBounds(20, 16, 660, 32);
        fileName_.setBounds(20, 60, 660, 32);
        metadata_.setBounds(20, 102, 660, 24);
        relink_.setBounds(20, 142, 175, 32);
        status_.setBounds(20, 183, 660, 28);
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(workspaceColours::surface);
    }

private:
    const storage::MissingAudio* selected() const
    {
        const auto index = assets_.getSelectedItemIndex();
        if (index < 0 || static_cast<std::size_t>(index) >= records_.size()) return nullptr;

        return &records_[static_cast<std::size_t>(index)];
    }

    void showSelected()
    {
        const auto* asset = selected();
        if (!asset) {
            fileName_.setText({}, false);
            metadata_.setText({}, juce::dontSendNotification);
            return;
        }

        fileName_.setText(juce::String(asset->hash) + ".wav", false);
        const auto duration = static_cast<double>(asset->asset.length.value) / asset->asset.sampleRateHz;
        metadata_.setText(juce::String(asset->asset.sampleRateHz) + " Hz · " + juce::String(asset->asset.channels)
            + tr("채널 · ") + juce::String(duration, 3) + tr("초"), juce::dontSendNotification);
    }

    void chooseSource()
    {
        const auto* asset = selected();
        if (!asset || controller_.busy()) return;

        chooser_ = std::make_unique<juce::FileChooser>(tr("프로젝트에 사용한 원본 WAV 선택"),
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.wav");
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe = juce::Component::SafePointer<MediaRepairPanel>(this), hash = asset->hash](const juce::FileChooser& chooser) {
                if (safe && chooser.getResult().existsAsFile()) safe->controller_.relinkMissingAudio(hash, chooser.getResult());
            });
    }

    void timerCallback() override
    {
        const auto& report = controller_.missingMedia();
        std::vector<std::string> keys;
        if (report)
            for (const auto& item : report->assets) keys.push_back(item.hash);

        if (keys != keys_) {
            const auto* previous = selected();
            const auto selectedHash = previous ? previous->hash : std::string {};
            keys_ = std::move(keys);
            records_ = report ? report->assets : std::vector<storage::MissingAudio> {};
            assets_.clear(juce::dontSendNotification);
            int selection = records_.empty() ? 0 : 1;
            for (std::size_t i = 0; i < records_.size(); ++i) {
                const auto& asset = records_[i];
                const auto id = static_cast<int>(i + 1);
                juce::StringArray tracks;
                for (const auto& track : asset.tracks) tracks.add(juce::String::fromUTF8(track.c_str()));

                const auto label = tracks.isEmpty() ? tr("프로젝트 자산") : tracks.joinIntoString(", ");
                assets_.addItem(label + " · " + juce::String(asset.hash.substr(0, 12)), id);
                if (asset.hash == selectedHash) selection = id;
            }
            assets_.setSelectedId(selection, juce::dontSendNotification);
            showSelected();
        }

        relink_.setEnabled(selected() != nullptr && !controller_.busy());
        status_.setText(controller_.status(), juce::dontSendNotification);
    }

    DesktopController& controller_;
    juce::ComboBox assets_;
    juce::TextEditor fileName_;
    juce::Label metadata_, status_;
    juce::TextButton relink_ { tr("원본 WAV 선택…") };
    std::vector<std::string> keys_;
    std::vector<storage::MissingAudio> records_;
    std::unique_ptr<juce::FileChooser> chooser_;
};

class UnusedMediaPanel final : public juce::Component {
public:
    explicit UnusedMediaPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(700, 220);
        for (auto* item : std::initializer_list<juce::Component*> { &hint_, &files_, &collect_, &restore_, &status_ })
            addAndMakeVisible(*item);

        hint_.setText(tr("프로젝트와 복구 기록에서 사용하지 않는 WAV를 보관함에 옮깁니다."), juce::dontSendNotification);
        files_.setTitle(tr("보관한 WAV"));
        files_.setTextWhenNothingSelected(tr("보관한 WAV 없음"));
        files_.onChange = [this] { restore_.setEnabled(!updating_ && files_.getSelectedId() != 0); };
        collect_.onClick = [this] { update(UnusedMediaAction::quarantine); };
        restore_.onClick = [this] {
            const auto index = files_.getSelectedItemIndex();
            if (index >= 0 && static_cast<std::size_t>(index) < archived_.size())
                update(UnusedMediaAction::restore, archived_[static_cast<std::size_t>(index)].hash);
        };
        update(UnusedMediaAction::list);
    }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced(20, 12);
        hint_.setBounds(bounds.removeFromTop(34));
        bounds.removeFromTop(7);
        files_.setBounds(bounds.removeFromTop(32));
        bounds.removeFromTop(12);
        auto actions = bounds.removeFromTop(32);
        collect_.setBounds(actions.removeFromLeft(188));
        actions.removeFromLeft(8);
        restore_.setBounds(actions.removeFromLeft(190));
        bounds.removeFromTop(8);
        status_.setBounds(bounds.removeFromTop(36));
    }

private:
    void update(UnusedMediaAction action, std::string hash = {})
    {
        if (updating_) return;

        updating_ = true;
        collect_.setEnabled(false);
        restore_.setEnabled(false);
        controller_.updateUnusedMedia(action, std::move(hash), [safe = juce::Component::SafePointer(this)](auto listing) {
            if (!safe) return;

            safe->updating_ = false;
            safe->collect_.setEnabled(true);
            if (const auto* error = std::get_if<storage::StoreError>(&listing)) {
                safe->status_.setText(juce::String::fromUTF8(error->message.c_str()), juce::dontSendNotification);
                safe->restore_.setEnabled(safe->files_.getSelectedId() != 0);
                return;
            }

            safe->archived_ = std::get<std::vector<storage::ArchivedAudio>>(std::move(listing));
            safe->files_.clear(juce::dontSendNotification);
            for (std::size_t i = 0; i < safe->archived_.size(); ++i) {
                const auto& file = safe->archived_[i];
                safe->files_.addItem(juce::String(file.hash) + ".wav · "
                    + juce::File::descriptionOfSizeInBytes(static_cast<juce::int64>(file.bytes)), static_cast<int>(i + 1));
            }
            safe->files_.setSelectedId(safe->archived_.empty() ? 0 : 1, juce::dontSendNotification);
            safe->restore_.setEnabled(!safe->archived_.empty());
            safe->status_.setText(safe->controller_.status(), juce::dontSendNotification);
        });
    }

    DesktopController& controller_;
    juce::Label hint_, status_;
    juce::ComboBox files_;
    juce::TextButton collect_ { tr("미사용 WAV 보관") }, restore_ { tr("선택한 WAV 복원") };
    std::vector<storage::ArchivedAudio> archived_;
    bool updating_ = false;
};

}

std::unique_ptr<juce::Component> createMediaRepairPanel(DesktopController& controller)
{
    return std::make_unique<MediaRepairPanel>(controller);
}

std::unique_ptr<juce::Component> createUnusedMediaPanel(DesktopController& controller)
{
    return std::make_unique<UnusedMediaPanel>(controller);
}

}
