#include "PluginLatencyPanel.h"

#include "WorkspaceColours.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace ayotbi::desktop {
namespace {
juce::String text(const char* value) { return juce::String::fromUTF8(value); }
class PluginRow final : public juce::Component {
public:
    PluginRow(DesktopController& controller, project::Id id) : controller_(controller), id_(std::move(id))
    {
        addAndMakeVisible(bypass_);
        bypass_.setButtonText(text("우회"));
        for (auto* button : { &editor_, &parameters_, &preset_, &earlier_, &later_, &replace_, &remove_ })
            addAndMakeVisible(button);
        addChildComponent(sidechain_);

        editor_.onClick = [this] { controller_.openPluginEditor(id_, source_); };
        parameters_.onClick = [this] { chooseParameter(); };
        preset_.onClick = [this] { choosePresetAction(); };
        sidechain_.onClick = [this] { chooseSidechainSource(); };
        bypass_.onClick = [this] { controller_.setPluginBypassed(id_, bypass_.getToggleState(), source_); };
        earlier_.onClick = [this] { controller_.movePlugin(trackId_, id_, project::PluginChainDirection::earlier, source_); };
        later_.onClick = [this] { controller_.movePlugin(trackId_, id_, project::PluginChainDirection::later, source_); };
        replace_.onClick = [this] { chooseReplacement(); };
        remove_.onClick = [this] { controller_.removePlugin(trackId_, id_, source_); };
    }
    void sync(const project::ProjectSnapshot& source, const engine::PluginLatency& latency)
    {
        source_ = source;
        trackId_ = latency.trackId;
        const auto owner = source.project->tracks.find(trackId_);
        name_ = latency.name;
        if (owner != source.project->tracks.end()) {
            const auto& chain = owner->second.pluginChain;
            const auto slot = std::find(chain.begin(), chain.end(), id_);
            name_ = juce::String(std::distance(chain.begin(), slot) + 1) + text(" · ") + owner->second.name + text(" · ") + latency.name;
        }

        delay_ = juce::String(latency.samples) + text(" 샘플");
        if (latency.sampleRateHz > 0) delay_ += text(" · ") + juce::String(latency.samples * 1000.0 / latency.sampleRateHz, 3) + " ms";
        else delay_ += text(" · 재생 준비 전 보고값");
        const auto& project = *source.project;
        const auto& plugin = project.plugins.at(id_);
        bypass_.setTitle(name_ + text(" 우회"));
        bypass_.setToggleState(plugin.bypassed, juce::dontSendNotification);
        const bool available = !controller_.busy() && !controller_.inputActive()
            && owner != source.project->tracks.end() && !owner->second.frozen;
        bypass_.setEnabled(available);
        editor_.setTitle(name_ + text(" 편집기 열기"));
        editor_.setEnabled(available);
        parameters_.setEnabled(available);
        preset_.setEnabled(available && !controller_.playing() && !controller_.editingLocked()
            && plugin.format == project::PluginFormat::vst3);

        const bool canRoute = available && !controller_.playing() && !controller_.editingLocked();
        sidechainAvailable_ = controller_.hasPluginSidechainInput(id_);
        sidechain_.setVisible(sidechainAvailable_ || plugin.sidechainSource.has_value());
        sidechain_.setEnabled(canRoute);
        sidechain_.setTitle(name_ + text(" 사이드체인 입력 선택"));
        sidechain_.setButtonText(plugin.sidechainSource
            ? juce::String(project.tracks.at(*plugin.sidechainSource).name) : text("연결 없음"));
        sidechain_.setTooltip(sidechain_.getButtonText());
        syncInstrumentOutputs(project, canRoute);

        earlier_.setTitle(name_ + text(" 위로 이동"));
        later_.setTitle(name_ + text(" 아래로 이동"));
        replace_.setTitle(name_ + text(" 교체"));
        remove_.setTitle(name_ + text(" 삭제"));
        earlier_.setEnabled(available && controller_.canMovePlugin(trackId_, id_, project::PluginChainDirection::earlier, source));
        later_.setEnabled(available && controller_.canMovePlugin(trackId_, id_, project::PluginChainDirection::later, source));
        replace_.setEnabled(available && !controller_.pluginReplacements(id_, source).empty());
        remove_.setEnabled(available);
        repaint();
    }
    int preferredHeight() const
    {
        const int connectionRows = static_cast<int>(outputs_.size()) + (sidechain_.isVisible() ? 1 : 0);
        return 66 + connectionRows * 28;
    }

    void paint(juce::Graphics& g) override
    {
        namespace colours = workspaceColours;
        g.fillAll(colours::raised);
        g.setColour(colours::text);
        g.setFont(colours::strongFont(colours::labelSize));
        g.drawFittedText(name_, nameBounds_, juce::Justification::centredLeft, 1);
        g.setColour(colours::secondary);
        g.setFont(colours::captionFont());
        g.drawFittedText(delay_, delayBounds_, juce::Justification::centredRight, 1);

        if (sidechain_.isVisible())
            g.drawText(sidechainAvailable_ ? text("사이드체인 입력") : text("사이드체인 입력 · 비활성"),
                sidechainLabel_, juce::Justification::centredLeft);
        for (const auto& [index, output] : outputs_)
            g.drawFittedText(output.label, output.labelBounds, juce::Justification::centredLeft, 1);
    }

    void resized() override
    {
        constexpr int gap = 6;
        auto area = getLocalBounds().reduced(10, 6);
        auto metadata = area.removeFromTop(22);
        delayBounds_ = metadata.removeFromRight(156);
        metadata.removeFromRight(gap);
        nameBounds_ = metadata;
        area.removeFromTop(gap);

        auto actions = area.removeFromTop(workspaceColours::controlHeight);
        const std::array<juce::Button*, 8> buttons {
            &bypass_, &editor_, &parameters_, &preset_, &earlier_, &later_, &replace_, &remove_
        };
        const int width = (actions.getWidth() - 7 * gap) / static_cast<int>(buttons.size());
        for (auto* button : buttons) {
            button->setBounds(actions.removeFromLeft(width));
            actions.removeFromLeft(gap);
        }
        area.removeFromTop(gap);

        if (sidechain_.isVisible()) layoutConnection(area, sidechainLabel_, sidechain_);
        for (auto& [index, output] : outputs_) layoutConnection(area, output.labelBounds, output.destination);
    }

private:
    struct OutputControl {
        juce::String label;
        juce::Rectangle<int> labelBounds;
        juce::TextButton destination;
        bool active = false;
    };

    static void layoutConnection(juce::Rectangle<int>& area, juce::Rectangle<int>& label, juce::TextButton& button)
    {
        auto row = area.removeFromTop(24);
        label = row.removeFromLeft(row.getWidth() / 2).withTrimmedRight(8);
        button.setBounds(row);
        area.removeFromTop(4);
    }

    void syncInstrumentOutputs(const project::Project& project, bool writable)
    {
        struct OutputChoice {
            juce::String label;
            std::optional<project::Id> destination;
            bool active = false;
        };
        std::map<int, OutputChoice> choices;
        for (const auto& port : controller_.instrumentOutputs(id_))
            choices.emplace(port.index, OutputChoice { port.name, {}, true });

        for (const auto& [id, route] : project.routes) {
            if (!route.instrumentOutput || route.instrumentOutput->pluginId != id_) continue;
            choices[route.instrumentOutput->busIndex].destination = route.destinationTrackId;
        }

        std::erase_if(outputs_, [&](const auto& item) { return !choices.contains(item.first); });
        for (const auto& [index, choice] : choices) {
            auto [position, inserted] = outputs_.try_emplace(index);
            auto& output = position->second;
            if (inserted) {
                addAndMakeVisible(output.destination);
                output.destination.onClick = [this, index] { chooseInstrumentOutput(index); };
            }

            output.label = text("보조 출력 ") + juce::String(index + 1);
            if (choice.label.isNotEmpty()) output.label += text(" · ") + choice.label;
            if (!choice.active) output.label += text(" · 비활성");
            output.active = choice.active;
            output.destination.setButtonText(choice.destination
                ? juce::String(project.tracks.at(*choice.destination).name) : text("연결 없음"));
            output.destination.setTitle(name_ + text(" · ") + output.label + text(" 목적지"));
            output.destination.setTooltip(output.destination.getButtonText());
            output.destination.setEnabled(writable && (choice.active || choice.destination.has_value()));
        }
    }

    void chooseParameter()
    {
        const auto choices = controller_.pluginParameters(id_);
        juce::PopupMenu menu;
        for (const auto& [id, name] : choices) {
            menu.addItem(name.isEmpty() ? juce::String(id) : name,
                [safe = juce::Component::SafePointer(this), id, name] {
                    if (safe) safe->editParameter(id, name);
                });
        }
        if (choices.empty()) menu.addItem(1, text("공개 파라미터 없음"), false);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(parameters_));
    }

    void editParameter(const std::string& key, const juce::String& name)
    {
        const auto value = controller_.pluginParameterValue(id_, key);
        if (!value) return;

        auto dialog = std::make_shared<juce::AlertWindow>(name, text("0부터 1 사이의 값을 입력하세요."),
            juce::MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("value", juce::String(*value, 4));
        dialog->addButton(text("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(text("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        dialog->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer(this), dialog, key, source = source_](int result) {
                if (!safe || result != 1 || safe->controller_.busy() || safe->controller_.inputActive()
                    || safe->controller_.snapshot().generation != source.generation) return;

                const auto input = dialog->getTextEditorContents("value").trim();
                if (input.removeCharacters(".").isEmpty() || !input.containsOnly("0123456789.")
                    || input.indexOfChar('.') != input.lastIndexOfChar('.')) return;

                const auto value = static_cast<float>(input.getDoubleValue());
                safe->controller_.setPluginParameter(safe->id_, key, value, source);
            }), false);
    }

    void chooseInstrumentOutput(int index)
    {
        const auto control = outputs_.find(index);
        if (control == outputs_.end()) return;

        const auto& project = *source_.project;
        const project::InstrumentOutput address { id_, index };
        const auto existing = std::ranges::find_if(project.routes, [&](const auto& entry) {
            return entry.second.instrumentOutput == address;
        });
        const auto selected = existing == project.routes.end() ? std::optional<project::Id> {} : existing->second.destinationTrackId;
        const auto connect = [safe = juce::Component::SafePointer<PluginRow>(this), source = source_, index](std::optional<project::Id> bus) {
            if (safe) safe->controller_.setInstrumentOutput(safe->id_, index, std::move(bus), source);
        };

        juce::PopupMenu choices;
        choices.addItem(text("연결 해제"), selected.has_value(), false, [connect] { connect({}); });
        if (control->second.active) {
            choices.addSeparator();
            for (const auto& trackId : project.trackOrder) {
                const auto& track = project.tracks.at(trackId);
                if (track.kind != project::TrackKind::bus) continue;

                choices.addItem(juce::String(track.name), track.enabled, selected == trackId,
                    [connect, trackId] { connect(trackId); });
            }
            if (choices.getNumItems() < 3)
                choices.addItem(1, text("라우팅에서 버스 트랙을 추가하세요"), false);
        }
        choices.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(control->second.destination));
    }

    void chooseSidechainSource()
    {
        const auto selected = source_.project->plugins.at(id_).sidechainSource;
        const auto safe = juce::Component::SafePointer<PluginRow>(this);
        const auto setSource = [safe, source = source_](std::optional<project::Id> key) {
            if (safe) safe->controller_.setPluginSidechain(safe->id_, std::move(key), source);
        };

        juce::PopupMenu menu;
        menu.addItem(text("연결 해제"), selected.has_value(), false, [setSource] { setSource({}); });
        if (sidechainAvailable_) {
            menu.addSeparator();
            for (const auto& id : source_.project->trackOrder) {
                if (id == trackId_) continue;

                const auto& track = source_.project->tracks.at(id);
                menu.addItem(juce::String(track.name), track.enabled, selected == id, [setSource, id] { setSource(id); });
            }
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(sidechain_));
    }

    void choosePresetAction()
    {
        const auto safe = juce::Component::SafePointer<PluginRow>(this);
        juce::PopupMenu menu;
        menu.addItem(text("프리셋 저장…"), [safe] { if (safe) safe->choosePresetFile(true); });
        menu.addItem(text("프리셋 불러오기…"), [safe] { if (safe) safe->choosePresetFile(false); });
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(preset_));
    }

    void choosePresetFile(bool save)
    {
        const auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        presetFile_ = std::make_unique<juce::FileChooser>(text(save ? "VST3 프리셋 저장" : "VST3 프리셋 불러오기"),
            save ? directory.getChildFile("Preset.ayotbi-preset") : directory, "*.ayotbi-preset");
        const auto flags = juce::FileBrowserComponent::canSelectFiles
            | (save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                    : juce::FileBrowserComponent::openMode);
        presetFile_->launchAsync(flags, [safe = juce::Component::SafePointer<PluginRow>(this), source = source_, save](const juce::FileChooser& chooser) {
            if (!safe) return;

            const auto file = chooser.getResult();
            if (file == juce::File {}) return;

            if (save) safe->controller_.exportPluginPreset(safe->id_, file, source);
            else safe->controller_.applyPluginPreset(safe->id_, file, source);
        });
    }

    void chooseReplacement()
    {
        const auto choices = controller_.pluginReplacements(id_, source_);
        juce::PopupMenu menu;
        std::vector<std::string> identities;
        for (const auto& description : choices) {
            identities.push_back(plugins::pluginIdentity(description));
            menu.addItem(static_cast<int>(identities.size()), description.name);
        }
        if (identities.empty()) return;

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(replace_),
            [safe = juce::Component::SafePointer<PluginRow>(this), source = source_, track = trackId_,
                identities = std::move(identities)](int choice) {
                if (!safe || choice <= 0 || choice > static_cast<int>(identities.size())) return;

                safe->controller_.replacePlugin(track, safe->id_, identities[static_cast<std::size_t>(choice - 1)], source);
            });
    }

    DesktopController& controller_;
    project::Id id_, trackId_;
    project::ProjectSnapshot source_;
    juce::ToggleButton bypass_;
    juce::TextButton parameters_ { text("파라미터") }, preset_ { text("프리셋") };
    juce::TextButton sidechain_;
    bool sidechainAvailable_ = false;
    std::map<int, OutputControl> outputs_;
    juce::Rectangle<int> nameBounds_, delayBounds_, sidechainLabel_;
    juce::TextButton editor_ { text("편집기") }, earlier_ { text("위로") }, later_ { text("아래로") };
    juce::TextButton replace_ { text("교체") }, remove_ { text("삭제") };
    juce::String name_, delay_;
    std::unique_ptr<juce::FileChooser> presetFile_;
};
class PluginPanel final : public juce::Component, private juce::Timer {
public:
    explicit PluginPanel(DesktopController& controller, TrackSelection selection = {})
        : controller_(controller), selection_(std::move(selection))
    {
        setSize(1000, 520); addAndMakeVisible(viewport_); viewport_.setViewedComponent(&rows_, false);
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 240);
        for (auto* label : { &maximum_, &driver_, &status_ }) { addAndMakeVisible(label); label->setColour(juce::Label::textColourId, workspaceColours::secondary); label->setFont(workspaceColours::bodyFont()); }
        for (auto* button : { &scan_, &connect_, &undo_, &redo_, &play_, &save_ }) addAndMakeVisible(button);
        for (auto* combo : { &tracks_, &effects_ }) addAndMakeVisible(combo);
        tracks_.setTitle(text("오디오 효과를 넣을 트랙")); effects_.setTitle(text("검사된 오디오 효과"));
        tracks_.onChange = [this] { if (selection_.select && !selectedTrack().empty()) selection_.select(selectedTrack()); };
        scan_.onClick = [this] {
            chooser_ = std::make_unique<juce::FileChooser>(text("오디오 효과 VST3 선택"), juce::File {}, "*.vst3");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectDirectories,
                [safe = juce::Component::SafePointer<PluginPanel>(this), track = selectedTrack()](const juce::FileChooser& chooser) {
                    if (safe && chooser.getResult().exists()) safe->controller_.scanEffect(chooser.getResult(), track);
                });
        };
        connect_.onClick = [this] {
            const int index = effects_.getSelectedId() - 1;
            if (index >= 0 && index < static_cast<int>(effectIds_.size())) controller_.connectEffect(selectedTrack(), effectIds_[static_cast<std::size_t>(index)]);
            timerCallback();
        };
        undo_.onClick = [this] { controller_.execute(project::Undo {}); timerCallback(); }; redo_.onClick = [this] { controller_.execute(project::Redo {}); timerCallback(); };
        play_.onClick = [this] { controller_.playPause(); timerCallback(); }; save_.onClick = [this] { controller_.requestSave(); timerCallback(); };
        for (auto* duplicate : std::initializer_list<juce::Component*> { &undo_, &redo_, &play_, &save_, &status_ }) duplicate->setVisible(false);
        tracks_.setTooltip(text("장치 체인을 볼 트랙입니다. 편곡에서 트랙을 선택해도 바뀝니다."));
        scan_.setTooltip(text("VST3 오디오 효과를 검사해 목록에 추가합니다."));
        timerCallback(); startTimerHz(5);
    }
    ~PluginPanel() override { stopTimer(); viewport_.setViewedComponent(nullptr, false); }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(workspaceColours::surface);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(12, 6);
        auto top = area.removeFromTop(workspaceColours::controlHeight);
        scan_.setBounds(top.removeFromRight(92));
        top.removeFromRight(6);
        connect_.setBounds(top.removeFromRight(92));
        top.removeFromRight(6);
        tracks_.setBounds(top.removeFromLeft(top.getWidth() / 2).withTrimmedRight(6));
        effects_.setBounds(top);
        area.removeFromTop(4);
        maximum_.setBounds(area.removeFromTop(20));
        driver_.setBounds(area.removeFromTop(20));
        area.removeFromTop(4);
        viewport_.setBounds(area);
        layoutRows();
    }

private:
    void layoutRows()
    {
        constexpr int rowGap = 8;
        int height = 0;
        for (const auto& row : pluginRows_) height += row->preferredHeight() + rowGap;
        const int bar = height > viewport_.getHeight() ? viewport_.getScrollBarThickness() : 0;
        const int width = std::max(420, viewport_.getWidth() - bar);
        rows_.setSize(width, height);

        int y = 0;
        for (const auto& row : pluginRows_) {
            row->setBounds(0, y, width, row->preferredHeight());
            row->resized();
            y += row->getHeight() + rowGap;
        }
    }

    project::Id selectedTrack() const { const int index = tracks_.getSelectedId() - 1; return index >= 0 && index < static_cast<int>(trackIds_.size()) ? trackIds_[static_cast<std::size_t>(index)] : project::Id {}; }
    void refreshChoices(const project::ProjectSnapshot& source)
    {
        const auto shared = selection_.track();
        if (trackIds_ != source.project->trackOrder || generation_ != source.generation || revision_ != source.revision
            || shared != lastTrackSelection_) {
            const auto previous = shared != lastTrackSelection_ && !shared.empty() ? shared : selectedTrack();
            lastTrackSelection_ = shared;
            trackIds_ = source.project->trackOrder;
            tracks_.clear(juce::dontSendNotification);
            for (std::size_t index = 0; index < trackIds_.size(); ++index) {
                tracks_.addItem(juce::String(source.project->tracks.at(trackIds_[index]).name), static_cast<int>(index) + 1);
                if (trackIds_[index] == previous) tracks_.setSelectedId(static_cast<int>(index) + 1, juce::dontSendNotification);
            }
            if (!tracks_.getSelectedId() && !trackIds_.empty()) tracks_.setSelectedId(1, juce::dontSendNotification);
        }
        const auto descriptions = controller_.effects(); std::vector<std::string> ids;
        for (const auto& description : descriptions) ids.push_back(plugins::pluginIdentity(description));
        if (ids != effectIds_) {
            const auto previous = effects_.getSelectedId() > 0 && effects_.getSelectedId() <= static_cast<int>(effectIds_.size()) ? effectIds_[static_cast<std::size_t>(effects_.getSelectedId() - 1)] : std::string {};
            effectIds_ = std::move(ids); effects_.clear(juce::dontSendNotification);
            for (std::size_t index = 0; index < descriptions.size(); ++index) { effects_.addItem(descriptions[index].name, static_cast<int>(index) + 1); if (effectIds_[index] == previous) effects_.setSelectedId(static_cast<int>(index) + 1, juce::dontSendNotification); }
            if (!effects_.getSelectedId() && !effectIds_.empty()) effects_.setSelectedId(1, juce::dontSendNotification);
        }
    }
    void timerCallback() override
    {
        const auto source = controller_.snapshot(); refreshChoices(source); const auto result = controller_.pluginLatencyStatus();
        if (const auto* error = std::get_if<storage::StoreError>(&result)) {
            maximum_.setText(text("플러그인 지연 보고 실패"), juce::dontSendNotification); driver_.setText({}, juce::dontSendNotification); status_.setText(juce::String(error->message), juce::dontSendNotification); return;
        }
        const auto& report = std::get<PluginLatencyStatus>(result); std::vector<project::Id> ids;
        for (const auto& plugin : report.plugins) ids.push_back(plugin.id);
        if (ids != pluginIds_ || source.generation != generation_) {
            pluginRows_.clear(); pluginIds_ = std::move(ids);
            for (const auto& id : pluginIds_) {
                auto row = std::make_unique<PluginRow>(controller_, id);
                rows_.addAndMakeVisible(*row);
                pluginRows_.push_back(std::move(row));
            }
        }
        for (std::size_t index = 0; index < pluginRows_.size(); ++index) pluginRows_[index]->sync(source, report.plugins[index]);
        layoutRows();

        auto maximum = text("최대 플러그인 경로 추정: ") + juce::String(report.paths.masterSamples) + text(" 샘플");
        const bool prepared = report.sampleRateHz > 0 && std::all_of(report.plugins.begin(), report.plugins.end(), [&](const auto& plugin) { return std::abs(plugin.sampleRateHz - report.sampleRateHz) < 0.01; });
        maximum += prepared ? text(" · ") + juce::String(report.paths.masterSamples * 1000.0 / report.sampleRateHz, 3) + " ms" : text(" · 장치 준비 후 ms 표시");
        maximum_.setText(maximum, juce::dontSendNotification);
        driver_.setText(report.sampleRateHz > 0 ? text("드라이버 보고 · 입력 ") + (report.inputSamples ? juce::String(*report.inputSamples) : text("보고 없음"))
            + text(" · 출력 ") + (report.outputSamples ? juce::String(*report.outputSamples) : text("보고 없음")) + text(" 샘플 · ") + juce::String(report.sampleRateHz, 0) + " Hz" : text("드라이버: 장치 닫힘"), juce::dontSendNotification);
        const bool available = !controller_.busy() && !controller_.inputActive();
        const auto selected = source.project->tracks.find(selectedTrack());
        const bool canAttach = available && selected != source.project->tracks.end() && !selected->second.frozen;
        scan_.setEnabled(canAttach);
        connect_.setEnabled(canAttach && !effectIds_.empty());
        undo_.setEnabled(available && controller_.canUndo()); redo_.setEnabled(available && controller_.canRedo()); status_.setText(controller_.status(), juce::dontSendNotification);
        play_.setEnabled(available); play_.setButtonText(controller_.playing() ? text("정지") : text("재생")); save_.setEnabled(available);
        generation_ = source.generation; revision_ = source.revision;
    }
    DesktopController& controller_;
    TrackSelection selection_;
    project::Id lastTrackSelection_;
    juce::Viewport viewport_;
    juce::Component rows_;
    std::vector<std::unique_ptr<PluginRow>> pluginRows_; std::vector<project::Id> pluginIds_, trackIds_; std::vector<std::string> effectIds_;
    project::Id generation_; project::Revision revision_ = 0;
    juce::Label maximum_, driver_, status_; juce::ComboBox tracks_, effects_;
    juce::TextButton scan_ { text("효과 검사") }, connect_ { text("효과 연결") }, undo_ { text("실행 취소") }, redo_ { text("다시 실행") };
    juce::TextButton play_ { text("재생") }, save_ { text("저장") };
    std::unique_ptr<juce::FileChooser> chooser_;
};
class PluginWindow final : public juce::DialogWindow {
public:
    explicit PluginWindow(DesktopController& controller) : DialogWindow(text("플러그인·지연"), workspaceColours::surface, true)
    { setUsingNativeTitleBar(true); setContentOwned(new PluginPanel(controller), true); centreWithSize(getWidth(), getHeight()); setVisible(true); }
    void closeButtonPressed() override { setVisible(false); }
};
}
std::unique_ptr<juce::Component> createPluginLatencyPanel(DesktopController& controller, TrackSelection selection)
{
    return std::make_unique<PluginPanel>(controller, std::move(selection));
}

std::unique_ptr<juce::DialogWindow> createPluginLatencyWindow(DesktopController& controller) { return std::make_unique<PluginWindow>(controller); }
}
