#include "RenderPanel.h"
#include "WorkspaceColours.h"
#include "SamtdiPublishPanel.h"
#include "render/RenderJob.h"
#include "project/TrackFolderEdit.h"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace ayotbi::desktop {
namespace {

constexpr int stackedWidth = 760;
constexpr int optionsHeight = 258;
constexpr int mixingStemsOption = 3;
constexpr int firstTrackOption = 4;

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

class RenderPanel final : public juce::Component, private juce::Timer {
public:
    explicit RenderPanel(DesktopController& controller) : controller_(controller)
    {
        const bool listening = controller_.renderListening();
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", listening ? 330 : 500);
        getProperties().set("detailStackedWidth", stackedWidth);
        getProperties().set("detailStackedHeight", listening ? 330 : 500 + optionsHeight);
        for (auto* label : { &title_, &rangeLabel_, &stemLabel_, &parentLabel_, &packageLabel_, &notice_, &status_, &filesLabel_ }) {
            addAndMakeVisible(label);
            label->setColour(juce::Label::textColourId, workspaceColours::text);
        }
        title_.setFont(workspaceColours::titleFont());
        rangeLabel_.setFont(workspaceColours::strongFont());
        stemLabel_.setFont(workspaceColours::strongFont());
        packageLabel_.setFont(workspaceColours::strongFont());
        rangeLabel_.setText(tr("렌더 범위와 파일 형식"), juce::dontSendNotification);
        stemLabel_.setText(tr("믹스와 스템"), juce::dontSendNotification);
        parentLabel_.setText(tr("출력 부모 폴더"), juce::dontSendNotification);
        packageLabel_.setText(tr("렌더 패키지 청취"), juce::dontSendNotification);
        filesLabel_.setText(tr("예정 파일 · 포함할 신호"), juce::dontSendNotification);
        const char* captions[] { "시작 (초)", "끝 (초)", "잔향 (초)", "포맷", "샘플레이트", "비트 깊이", "채널", "블록 크기", "제한 시간 (초)" };
        for (std::size_t i = 0; i < fieldLabels_.size(); ++i) {
            auto& label = fieldLabels_[i];
            addAndMakeVisible(label);
            label.setFont(workspaceColours::captionFont());
            label.setColour(juce::Label::textColourId, workspaceColours::secondary);
            label.setText(tr(captions[i]), juce::dontSendNotification);
        }
        addAndMakeVisible(files_);
        files_.setReadOnly(true);
        files_.setMultiLine(true);
        files_.setTitle(tr("예정 파일과 신호"));
        files_.setFont(workspaceColours::numericFont(workspaceColours::bodySize));
        notice_.setColour(juce::Label::textColourId, workspaceColours::secondary);
        status_.setTitle(tr("렌더 진행 및 검증 결과"));
        for (auto* field : { &begin_, &end_, &tail_, &timeout_, &parent_, &package_ }) addAndMakeVisible(field);
        addAndMakeVisible(normalise_);
        addAndMakeVisible(dither_);
        timeout_.setText("900");
        begin_.setTitle(tr("렌더 시작 초")); end_.setTitle(tr("렌더 끝 초")); timeout_.setTitle(tr("렌더 제한 시간 초"));
        tail_.setText("0");
        tail_.setTitle(tr("출력 잔향 초"));
        parent_.setTitle(tr("렌더 출력 부모 폴더 경로")); package_.setTitle(tr("렌더 청취 폴더 경로"));
        parent_.setText(juce::File::getSpecialLocation(juce::File::userDesktopDirectory).getFullPathName());
        for (auto* box : { &format_, &rate_, &depth_, &channels_, &block_, &stems_ }) addAndMakeVisible(box);
        addChildComponent(mixingSource_);
        addChildComponent(mixingReturn_);
        mixingSource_.setTitle(tr("원음·처리음 트랙"));
        mixingSource_.setTextWhenNothingSelected(tr("원음·처리음 트랙 선택"));
        mixingReturn_.setTitle(tr("리턴 버스"));
        mixingReturn_.setTextWhenNothingSelected(tr("리턴 버스 선택"));
        mixingSource_.onChange = [this] { updateFileList(); };
        mixingReturn_.onChange = [this] { updateFileList(); };
        format_.addItemList({ "WAV", "AIFF", "FLAC" }, 1);
        format_.setSelectedId(1);
        format_.setTitle(tr("오디오 파일 포맷"));
        format_.onChange = [this] {
            const bool wav = selectedFormat() == project::RenderFormat::wav;
            depth_.setItemEnabled(3, wav);
            if (!wav && depth_.getSelectedId() == 3) depth_.setSelectedId(2);

            updateFileList();
            timerCallback();
        };
        rate_.addItemList({ "44100 Hz", "48000 Hz", "96000 Hz" }, 1); rate_.setSelectedId(2);
        depth_.addItemList({ tr("16 PCM"), tr("24 PCM"), tr("32 Float") }, 1); depth_.setSelectedId(2);
        channels_.addItemList({ tr("모노"), tr("스테레오") }, 1); channels_.setSelectedId(2);
        block_.addItemList({ "128", "256", "512", "1024" }, 1); block_.setSelectedId(3);
        stems_.onChange = [this] { updateFileList(); resized(); timerCallback(); };
        depth_.onChange = [this] { timerCallback(); };
        rate_.setTitle(tr("출력 샘플레이트")); depth_.setTitle(tr("출력 비트 깊이")); channels_.setTitle(tr("출력 채널")); block_.setTitle(tr("렌더 블록 크기")); stems_.setTitle(tr("트랙별 파일 선택"));
        for (auto* button : { &save_, &export_, &cancel_, &listen_, &preview_, &play_, &stop_, &rewind_, &chooseParent_, &choosePackage_ }) addAndMakeVisible(button);
        for (auto* button : { &export_, &play_ }) {
            button->setColour(juce::TextButton::buttonColourId, workspaceColours::accent);
            button->setColour(juce::TextButton::textColourOffId, workspaceColours::accentText);
        }
#if JUCE_MAC
        addAndMakeVisible(publish_);
        publish_.onClick = [this] {
            if (!juce::File::isAbsolutePath(package_.getText()))
                return;

            const juce::File folder(package_.getText());
            if (folder.getChildFile("render.json").existsAsFile())
                showSamtdiPublishPanel(*this, folder);
        };
#endif
        save_.onClick = [this] { controller_.requestSave(); };
        export_.onClick = [this] { startExport(); };
        cancel_.onClick = [this] { controller_.cancelRender(); };
        listen_.onClick = [this] {
            if (juce::File::isAbsolutePath(package_.getText())) controller_.openRenderedProject(juce::File(package_.getText()));
            else status_.setText(tr("청취할 렌더 폴더의 절대 경로를 입력해주세요."), juce::dontSendNotification);
        };
        preview_.onClick = [this] {
            if (juce::File::isAbsolutePath(package_.getText())) controller_.previewRender(juce::File(package_.getText()));
            else status_.setText(tr("미리 들을 렌더 폴더의 절대 경로를 입력해주세요."), juce::dontSendNotification);
        };
        play_.onClick = [this] { controller_.playPause(); };
        stop_.onClick = [this] { controller_.stop(); };
        rewind_.onClick = [this] { controller_.stop(); controller_.seek(0); };
        chooseParent_.onClick = [this] { choose(false); }; choosePackage_.onClick = [this] { choose(true); };
        waveFormats_.registerBasicFormats();
        addChildComponent(position_);
        position_.setTitle(tr("렌더 재생 위치 (초)"));
        position_.setSliderStyle(juce::Slider::LinearHorizontal);
        position_.setTextBoxStyle(juce::Slider::TextBoxRight, true, 82, 24);
        position_.setTextValueSuffix(tr(" 초"));
        position_.setNumDecimalPlacesToDisplay(3);
        position_.onValueChange = [this] { controller_.seek(position_.getValue()); };
        setSize(820, listening ? 330 : 500);
        showMode(listening);
        if (listening) {
            package_.setText(controller_.folder().getFullPathName());
            waveform_.setSource(new juce::FileInputSource(controller_.listeningMixFile()));
        }
        timerCallback();
        startTimerHz(5);
    }
    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(workspaceColours::surface);
        if (!controller_.renderListening() || waveformBounds_.isEmpty()) return;

        graphics.setColour(workspaceColours::background);
        graphics.fillRect(waveformBounds_);
        const auto length = waveform_.getTotalLength();
        if (length <= 0) return;
        graphics.setColour(workspaceColours::noteFill);
        waveform_.drawChannels(graphics, waveformBounds_.reduced(0, 3), 0, length, 1.0f);
        const auto fraction = juce::jlimit(0.0, 1.0, controller_.positionSeconds() / length);
        const auto x = waveformBounds_.getX() + (waveformBounds_.getWidth() - 1) * fraction;
        graphics.setColour(workspaceColours::accent);
        graphics.drawVerticalLine(juce::roundToInt(x), waveformBounds_.getY(), waveformBounds_.getBottom());
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 10);
        title_.setBounds(area.removeFromTop(26));
        status_.setBounds(area.removeFromTop(38));
        if (!controller_.renderListening()) {
            juce::Rectangle<int> left, right;
            if (getWidth() < stackedWidth) {
                left = area.removeFromTop(optionsHeight);
                right = area.removeFromTop(optionsHeight);
            } else {
                auto options = area.removeFromTop(optionsHeight);
                left = options.removeFromLeft(options.getWidth() / 2);
                options.removeFromLeft(20);
                right = options;
            }
            rangeLabel_.setBounds(left.removeFromTop(24));
            const std::array<juce::Component*, 9> fields { &begin_, &end_, &tail_, &format_, &rate_, &depth_, &channels_, &block_, &timeout_ };
            for (std::size_t i = 0; i < fields.size(); i += 3) {
                auto row = left.removeFromTop(54);
                for (std::size_t j = 0; j < 3; ++j) {
                    auto cell = row.removeFromLeft(row.getWidth() / static_cast<int>(3 - j)).withTrimmedRight(5);
                    fieldLabels_[i + j].setBounds(cell.removeFromTop(18));
                    fields[i + j]->setBounds(cell.removeFromTop(28));
                }
            }
            auto toggles = left.removeFromTop(30);
            normalise_.setBounds(toggles.removeFromLeft(toggles.getWidth() / 2));
            dither_.setBounds(toggles);

            stemLabel_.setBounds(right.removeFromTop(24));
            stems_.setBounds(right.removeFromTop(28));
            if (mixingStemsSelected()) {
                auto selection = right.removeFromTop(28);
                auto source = selection.removeFromLeft(selection.getWidth() / 2);
                mixingSource_.setBounds(source.withTrimmedRight(5));
                mixingReturn_.setBounds(selection);
            }
            filesLabel_.setBounds(right.removeFromTop(20));
            files_.setBounds(right.removeFromTop(62));
            parentLabel_.setBounds(right.removeFromTop(22));
            auto folder = right.removeFromTop(28);
            chooseParent_.setBounds(folder.removeFromRight(82));
            parent_.setBounds(folder.withTrimmedRight(5));
            right.removeFromTop(8);
            distribute(right.removeFromTop(30), { &save_, &export_, &cancel_ });
        }
        if (controller_.renderListening()) {
            waveformBounds_ = area.removeFromTop(64);
            position_.setBounds(area.removeFromTop(28));
        }
        packageLabel_.setBounds(area.removeFromTop(24));
        auto path = area.removeFromTop(28);
        choosePackage_.setBounds(path.removeFromRight(82));
        package_.setBounds(path.withTrimmedRight(5));
        area.removeFromTop(6);
        auto actions = area.removeFromTop(30);
        if (controller_.renderListening()) distribute(actions, { &rewind_, &play_, &stop_, &listen_ });
        else {
#if JUCE_MAC
            distribute(actions, { &listen_, &preview_, &publish_ });
#else
            distribute(actions, { &listen_, &preview_ });
#endif
        }
        notice_.setBounds(area.removeFromTop(64));
    }

private:
    struct ExportRange {
        double begin, end;
        bool operator==(const ExportRange&) const = default;
    };

    void refreshExportRange(const project::ProjectSnapshot& source)
    {
        const auto& model = *source.project;
        std::optional<ExportRange> loopRange;
        if (const auto loop = controller_.playbackLoop(); loop && loop->enabled)
            loopRange = ExportRange { project::secondsAtTicks(model, loop->begin), project::secondsAtTicks(model, loop->end) };

        if (rangeGeneration_ == source.generation && exportLoopRange_ == loopRange) return;

        rangeGeneration_ = source.generation;
        exportLoopRange_ = loopRange;
        begin_.setText(loopRange ? juce::String(loopRange->begin, 6) : "0", false);
        const auto end = loopRange ? loopRange->end : std::max(1.0, project::projectEndSeconds(model));
        end_.setText(juce::String(end, 6), false);
    }

    static void distribute(juce::Rectangle<int> row, std::initializer_list<juce::Component*> controls)
    {
        auto remaining = static_cast<int>(controls.size());
        for (auto* control : controls)
            control->setBounds(row.removeFromLeft(row.getWidth() / remaining--).reduced(2, 0));
    }

    bool mixingStemsSelected() const { return stems_.getSelectedId() == mixingStemsOption; }

    static project::Id selectedTrack(const juce::ComboBox& box, const std::vector<project::Id>& tracks)
    {
        const auto index = box.getSelectedItemIndex();
        return index < 0 ? project::Id {} : tracks.at(static_cast<std::size_t>(index));
    }

    project::RenderSettings outputSelection() const
    {
        project::RenderSettings settings;
        settings.format = selectedFormat();
        const auto& model = *controller_.snapshot().project;
        if (stems_.getSelectedId() == independentStemsId) {
            settings.includeMix = false;
            settings.stems = independentTracks_;
        } else if (stems_.getSelectedId() == 2) {
            for (const auto& id : model.trackOrder)
                if (model.tracks.at(id).kind != project::TrackKind::bus) settings.stems.push_back(id);
        } else if (mixingStemsSelected()) {
            settings.mixingStems = project::MixingStems { selectedTrack(mixingSource_, mixingSourceOptions_),
                selectedTrack(mixingReturn_, mixingReturnOptions_) };
        } else if (stems_.getSelectedId() >= firstTrackOption) {
            settings.includeMix = !partialProject_;
            settings.stems.push_back(trackOptions_.at(static_cast<std::size_t>(stems_.getSelectedId() - firstTrackOption)));
        }
        return settings;
    }

    void updateFileList()
    {
        const auto settings = outputSelection();
        const auto& model = *controller_.snapshot().project;
        if (settings.mixingStems) {
            if (settings.mixingStems->sourceTrackId.empty() || settings.mixingStems->returnBusId.empty()) {
                files_.setText(tr("원음·처리음 트랙과 리턴 버스를 선택해주세요."), false);
                return;
            }

            const auto source = juce::String(model.tracks.at(settings.mixingStems->sourceTrackId).name);
            const auto bus = juce::String(model.tracks.at(settings.mixingStems->returnBusId).name);
            files_.setText(juce::String(render::outputFileName(settings, 0)) + tr(" · 원음 · ") + source
                + "\n" + juce::String(render::outputFileName(settings, 1)) + tr(" · 처리음 · ") + source
                + "\n" + juce::String(render::outputFileName(settings, 2)) + tr(" · 리턴 · ") + bus, false);
            return;
        }

        juce::StringArray names;
        for (std::size_t i = 0; i < settings.outputCount(); ++i) {
            const auto track = settings.trackForOutput(i);
            names.add(juce::String(render::outputFileName(settings, i)) + tr(" · ")
                + (track ? juce::String::fromUTF8(model.tracks.at(*track).name.c_str()) : tr("전체 믹스")));
        }
        files_.setText(names.joinIntoString("\n"), false);
    }

    void refreshTracks(const project::ProjectSnapshot& source)
    {
        if (shownProject_ == source.project) return;
        shownProject_ = source.project;
        const auto selected = stems_.getSelectedId();
        const auto previousTrack = selected >= firstTrackOption && selected != independentStemsId
            ? trackOptions_.at(static_cast<std::size_t>(selected - firstTrackOption)) : project::Id {};
        const auto previousSource = selectedTrack(mixingSource_, mixingSourceOptions_);
        const auto previousReturn = selectedTrack(mixingReturn_, mixingReturnOptions_);
        stems_.clear(juce::dontSendNotification);
        stems_.addItem(tr("전체 믹스만"), 1);
        stems_.addItem(tr("모든 오디오·MIDI 트랙"), 2);
        stems_.addItem(tr("믹싱 전달용 원음·처리음·리턴"), mixingStemsOption);
        mixingSource_.clear(juce::dontSendNotification);
        mixingReturn_.clear(juce::dontSendNotification);
        mixingSourceOptions_.clear();
        mixingReturnOptions_.clear();
        trackOptions_ = source.project->trackOrder;
        const auto& missing = controller_.missingPluginInstances();
        partialProject_ = !missing.empty();
        independentTracks_.clear();
        int next = selected >= 1 && selected < firstTrackOption ? selected : 1;
        for (std::size_t i = 0; i < trackOptions_.size(); ++i) {
            const auto& id = trackOptions_[i];
            const auto& track = source.project->tracks.at(id);
            const auto index = static_cast<int>(i) + firstTrackOption;
            const auto dependencies = project::missingRenderInputs(*source.project, missing, id);
            const auto name = juce::String::fromUTF8(track.name.c_str());
            const auto label = partialProject_ ? tr("스템만 · ") : tr("개별: ");
            stems_.addItem(label + name + (dependencies.empty() ? juce::String {} : tr(" · VST3 필요")), index);
            stems_.setItemEnabled(index, dependencies.empty());
            if (id == previousTrack && dependencies.empty()) next = index;
            if (partialProject_ && dependencies.empty()) independentTracks_.push_back(id);

            const bool bus = track.kind == project::TrackKind::bus;
            auto& box = bus ? mixingReturn_ : mixingSource_;
            auto& ids = bus ? mixingReturnOptions_ : mixingSourceOptions_;
            ids.push_back(id);
            const auto optionId = static_cast<int>(ids.size());
            const bool available = project::missingMixingStemInputs(*source.project, missing, id).empty();
            box.addItem(name + (available ? juce::String {} : tr(" · VST3 필요")), optionId);
            box.setItemEnabled(optionId, available);
            if (available && id == (bus ? previousReturn : previousSource))
                box.setSelectedId(optionId, juce::dontSendNotification);
        }
        if (!independentTracks_.empty()) {
            stems_.addItem(tr("정상 스템만 (전체 믹스 제외)"), independentStemsId);
            if (selected == independentStemsId || selected == 0) next = independentStemsId;
        }
        stems_.setSelectedId(next, juce::dontSendNotification);
        updateFileList();
    }

    void showMode(bool listening)
    {
        title_.setText(tr(listening ? "읽기 전용 청취" : "오디오 내보내기"), juce::dontSendNotification);
        notice_.setText(tr(listening ? "검증한 렌더를 재생합니다. 프로젝트 메뉴에서 곡을 열거나 최근 프로젝트를 선택하면 편집으로 돌아갑니다."
            : "끝 지점 뒤의 새 클립은 제외하고 기존 신호의 잔향을 포함합니다. 스템에는 버스·보내기 효과가 들어갑니다. 청취를 열 때 원본과 오디오 해시를 검증합니다."), juce::dontSendNotification);
        for (auto* item : std::initializer_list<juce::Component*> { &rangeLabel_, &stemLabel_, &parentLabel_, &filesLabel_, &files_,
                 &begin_, &end_, &tail_, &format_, &rate_, &depth_, &channels_, &block_, &timeout_, &normalise_, &dither_, &stems_,
                 &parent_, &chooseParent_, &save_, &export_, &cancel_, &preview_ })
            item->setVisible(!listening);
        for (auto& label : fieldLabels_) label.setVisible(!listening);
        for (auto* button : { &rewind_, &play_, &stop_ }) button->setVisible(listening);
        position_.setVisible(listening);
        resized();
    }

    project::RenderFormat selectedFormat() const
    {
        constexpr project::RenderFormat formats[] { project::RenderFormat::wav, project::RenderFormat::aiff, project::RenderFormat::flac };
        const auto selected = format_.getSelectedItemIndex();
        return selected >= 0 ? formats[selected] : project::RenderFormat::wav;
    }

    double number(const juce::TextEditor& field, std::optional<double> loopSeconds = {})
    {
        if (loopSeconds && field.getText() == juce::String(*loopSeconds, 6)) return *loopSeconds;

        const auto text = field.getText().trim().toStdString();
        std::size_t end = 0;
        const auto value = std::stod(text, &end);
        if (end != text.size() || !std::isfinite(value)) throw std::invalid_argument("유효한 숫자를 입력해주세요.");

        return value;
    }
    void startExport()
    {
        try {
            if (!juce::File::isAbsolutePath(parent_.getText())) throw std::invalid_argument("출력 부모 폴더의 절대 경로를 입력해주세요.");
            refreshExportRange(controller_.snapshot());
            auto settings = outputSelection();
            settings.beginSeconds = number(begin_, exportLoopRange_ ? std::optional(exportLoopRange_->begin) : std::nullopt);
            settings.endSeconds = number(end_, exportLoopRange_ ? std::optional(exportLoopRange_->end) : std::nullopt);
            const double timeout = number(timeout_);
            if (timeout < 1 || timeout > 21600 || std::floor(timeout) != timeout) throw std::invalid_argument("제한 시간은 1~21600초 정수로 입력해주세요.");
            settings.timeoutSeconds = static_cast<int>(timeout);
            const int rates[] { 44100, 48000, 96000 }, depths[] { 16, 24, 32 }, blocks[] { 128, 256, 512, 1024 };
            settings.sampleRateHz = rates[rate_.getSelectedItemIndex()]; settings.bitDepth = depths[depth_.getSelectedItemIndex()];
            settings.channels = channels_.getSelectedId(); settings.blockSize = blocks[block_.getSelectedItemIndex()];
            settings.tailSeconds = number(tail_);
            settings.normalisePeak = !settings.mixingStems && normalise_.getToggleState();
            settings.dither = settings.bitDepth < 32 && dither_.getToggleState();
            controller_.saveAndExportAudio(std::move(settings), juce::File(parent_.getText()));
        } catch (const std::exception& error) { status_.setText(tr(error.what()), juce::dontSendNotification); }
    }
    void choose(bool package)
    {
        chooser_ = std::make_unique<juce::FileChooser>(package ? tr("render.json이 있는 폴더 선택") : tr("출력 부모 폴더 선택"));
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safe = juce::Component::SafePointer(this), package](const juce::FileChooser& chooser) {
                if (safe && chooser.getResult().isDirectory()) (package ? safe->package_ : safe->parent_).setText(chooser.getResult().getFullPathName());
            });
    }
    void timerCallback() override
    {
        const bool active = controller_.rendering(), locked = controller_.editingLocked();
        const bool listening = controller_.renderListening();
        if (listening) {
            const auto length = waveform_.getTotalLength();
            position_.setEnabled(length > 0);
            if (length > 0 && !position_.isMouseButtonDown()) {
                position_.setRange(0, length);
                position_.setValue(controller_.positionSeconds(), juce::dontSendNotification);
            }
            repaint(waveformBounds_);
        } else {
            const auto source = controller_.snapshot();
            refreshTracks(source);
            if (!active) refreshExportRange(source);
        }
        play_.setButtonText(tr(controller_.playing() ? "일시정지" : "재생"));
        export_.setButtonText((controller_.dirty() ? tr("저장 후 ") : juce::String {})
            + format_.getText() + tr(" 내보내기"));
        save_.setEnabled(!controller_.busy() && !locked && !controller_.inputActive());
        const bool handoff = !listening && mixingStemsSelected();
        const bool ready = !handoff || (mixingSource_.getSelectedId() != 0 && mixingReturn_.getSelectedId() != 0);
        mixingSource_.setVisible(handoff);
        mixingReturn_.setVisible(handoff);
        mixingSource_.setEnabled(!active);
        mixingReturn_.setEnabled(!active);
        export_.setEnabled(!controller_.busy() && !locked && !controller_.inputActive() && ready);
        cancel_.setEnabled(active);
        preview_.setEnabled(!controller_.busy() && !controller_.inputActive() && !controller_.playing());
        listen_.setEnabled(!controller_.busy() && !controller_.inputActive()); play_.setEnabled(!active); stop_.setEnabled(!active);
        for (auto* field : { &begin_, &end_, &tail_, &timeout_, &parent_ }) field->setEnabled(!active);
        normalise_.setEnabled(!active && !handoff);
        if (!listening) {
            notice_.setText(tr(handoff
                ? "세 파일은 같은 지점에서 시작합니다. 마스터 처리를 제외하고 신호 레벨을 유지합니다. 패키지를 열면 처리음을 재생합니다."
                : "끝 지점 뒤의 새 클립은 제외하고 기존 신호의 잔향을 포함합니다. 스템에는 버스·보내기 효과가 들어갑니다. 청취를 열 때 원본과 오디오 해시를 검증합니다."),
                juce::dontSendNotification);
        }
        dither_.setEnabled(!active && depth_.getSelectedId() != 3);
        for (auto* box : { &format_, &rate_, &depth_, &channels_, &block_, &stems_ }) box->setEnabled(!active);
        chooseParent_.setEnabled(!active);
        const auto output = controller_.lastRenderFolder();
        if (!listening && output != shownOutput_) { shownOutput_ = output; package_.setText(output.getFullPathName()); }
#if JUCE_MAC
        publish_.setVisible(!listening);
        publish_.setEnabled(!active && juce::File::isAbsolutePath(package_.getText()) &&
            juce::File(package_.getText()).getChildFile("render.json").existsAsFile());
#endif
        const auto text = active ? controller_.renderStatus() + " " + juce::String(static_cast<int>(100 * controller_.renderProgress())) + "%"
            : controller_.status() + (controller_.status() == controller_.renderStatus() ? juce::String() : "\n" + controller_.renderStatus());
        if (text != shownStatus_) { shownStatus_ = text; status_.setText(text, juce::dontSendNotification); }
    }
    DesktopController& controller_;
    juce::Label title_, rangeLabel_, stemLabel_, parentLabel_, packageLabel_, filesLabel_, notice_, status_;
    std::array<juce::Label, 9> fieldLabels_;
    juce::TextEditor files_;
    juce::TextEditor begin_, end_, tail_, timeout_, parent_, package_;
    project::Id rangeGeneration_;
    std::optional<ExportRange> exportLoopRange_;
    juce::ToggleButton normalise_ { tr("피크 -1 dBFS 노멀라이즈") }, dither_ { tr("PCM 디더") };
    static constexpr int independentStemsId = std::numeric_limits<int>::max();
    std::vector<project::Id> independentTracks_;
    bool partialProject_ = false;
    juce::ComboBox format_, rate_, depth_, channels_, block_, stems_, mixingSource_, mixingReturn_;
    juce::TextButton save_ { tr("프로젝트 저장") }, export_ { tr("WAV 내보내기") }, cancel_ { tr("렌더 취소") },
        listen_ { tr("렌더 청취로 열기") }, preview_ { tr("현재 곡에서 출력 듣기") }, play_ { tr("재생") }, stop_ { tr("정지") }, rewind_ { tr("처음으로") }, chooseParent_ { tr("폴더 선택") }, choosePackage_ { tr("폴더 선택") };
#if JUCE_MAC
    juce::TextButton publish_ { tr("사맛디에 게시") };
#endif
    juce::AudioFormatManager waveFormats_;
    juce::AudioThumbnailCache waveCache_ { 1 };
    juce::AudioThumbnail waveform_ { 512, waveFormats_, waveCache_ };
    juce::Rectangle<int> waveformBounds_;
    juce::Slider position_;
    std::vector<project::Id> trackOptions_, mixingSourceOptions_, mixingReturnOptions_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::shared_ptr<const project::Project> shownProject_;
    juce::File shownOutput_;
    juce::String shownStatus_;
};


class TrackRenderPanel final : public juce::Component, private juce::Timer, private juce::ChangeListener {
public:
    TrackRenderPanel(DesktopController& controller, TrackSelection selection, std::function<void(project::Id)> showClip)
        : controller_(controller), selection_(std::move(selection)), showClip_(std::move(showClip))
    {
        getProperties().set("detailFlexible", true);
        getProperties().set("detailMinimumHeight", 330);
        getProperties().set("detailStackedWidth", 700);
        getProperties().set("detailStackedHeight", 495);

        for (auto* label : { &previewLabel_, &trackStatus_, &result_, &renderStatus_ }) {
            addAndMakeVisible(label);
            label->setColour(juce::Label::textColourId, workspaceColours::secondary);
        }
        trackStatus_.setFont(workspaceColours::strongFont());
        tracks_.setTitle(tr("고정하거나 바운스할 트랙"));
        addAndMakeVisible(tracks_);
        tracks_.onChange = [this] {
            if (selection_.select && !selectedTrack().empty()) selection_.select(selectedTrack());
            refresh();
        };

        for (auto* button : { &freeze_, &bounce_, &folderBounce_, &cancel_, &reveal_ })
            addAndMakeVisible(button);
        freeze_.onClick = [this] {
            if (!trackSelectionCurrent()) {
                refresh();
                return;
            }

            const auto source = controller_.snapshot();
            const auto track = source.project->tracks.find(selectedTrack());
            if (track != source.project->tracks.end())
                controller_.setTrackFrozen(track->first, !track->second.frozen.has_value());
            refresh();
        };
        bounce_.onClick = [this] { bounce({ selectedTrack() }, false); };
        folderBounce_.onClick = [this] {
            const auto source = controller_.snapshot();
            const auto& project = *source.project;
            const auto track = project.tracks.find(selectedTrack());
            if (track != project.tracks.end() && track->second.folderId)
                bounce(project::tracksInFolder(project, *track->second.folderId), true);
        };
        cancel_.onClick = [this] { controller_.cancelRender(); };
        reveal_.onClick = [this] {
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<TrackRenderPanel>(this)] {
                if (!safe || !safe->showClip_
                    || !safe->controller_.snapshot().project->audioClips.contains(safe->resultClip_)) return;

                auto revealClip = safe->showClip_;
                revealClip(safe->resultClip_);
            });
        };

        formats_.registerBasicFormats();
        waveform_.addChangeListener(this);
        setSize(960, 330);
        refresh();
        startTimerHz(10);
    }

    ~TrackRenderPanel() override
    {
        stopTimer();
        waveform_.removeChangeListener(this);
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(workspaceColours::surface);
        graphics.setColour(workspaceColours::separator);
        graphics.drawRect(previewSection_);
        graphics.drawRect(actionsSection_);
        graphics.setColour(workspaceColours::background);
        graphics.fillRect(waveBounds_);

        const auto length = waveform_.getTotalLength();
        if (length > 0) {
            graphics.setColour(workspaceColours::noteFill);
            waveform_.drawChannels(graphics, waveBounds_.reduced(4), 0.0, length, 1.0f);
        } else {
            graphics.setColour(workspaceColours::secondary);
            graphics.setFont(workspaceColours::captionFont());
            graphics.drawFittedText(tr("표시할 오디오 파형이 없습니다."), waveBounds_.reduced(8), juce::Justification::centred, 2);
        }
    }

    void resized() override
    {
        constexpr int gap = 8;
        constexpr int row = workspaceColours::controlHeight;
        auto area = getLocalBounds().reduced(12, 8);
        tracks_.setBounds(area.removeFromTop(row));
        area.removeFromTop(gap);
        renderStatus_.setBounds(area.removeFromBottom(38));
        area.removeFromBottom(gap);

        const bool stacked = getWidth() < 700;
        previewSection_ = stacked ? area.removeFromTop(185) : area.removeFromLeft(area.getWidth() / 2);
        if (stacked) area.removeFromTop(gap);
        else area.removeFromLeft(gap);
        actionsSection_ = area;

        auto preview = previewSection_.reduced(gap);
        previewLabel_.setBounds(preview.removeFromTop(row));
        preview.removeFromTop(gap);
        waveBounds_ = preview;

        auto actions = actionsSection_.reduced(gap);
        trackStatus_.setBounds(actions.removeFromTop(row));
        result_.setBounds(actions.removeFromTop(38));
        actions.removeFromTop(gap);
        for (auto* button : { &freeze_, &bounce_, &folderBounce_ }) {
            button->setBounds(actions.removeFromTop(row));
            actions.removeFromTop(gap);
        }
        auto footer = actions.removeFromTop(row);
        cancel_.setBounds(footer.removeFromLeft(footer.getWidth() / 2).withTrimmedRight(gap));
        reveal_.setBounds(footer);
    }

private:
    project::Id selectedTrack() const
    {
        const int index = tracks_.getSelectedItemIndex();
        return juce::isPositiveAndBelow(index, static_cast<int>(tracksIds_.size()))
            ? tracksIds_[static_cast<std::size_t>(index)] : project::Id {};
    }

    bool trackSelectionCurrent() const
    {
        const auto shared = selection_.track();
        return shared.empty() || shared == selectedTrack();
    }

    void updateTracks(const project::ProjectSnapshot& source, const project::Id& shared)
    {
        const auto selected = shared.empty() ? selectedTrack() : shared;
        tracksIds_ = source.project->trackOrder;
        tracks_.clear(juce::dontSendNotification);
        int selectedItem = 0;
        for (std::size_t index = 0; index < tracksIds_.size(); ++index) {
            const auto item = static_cast<int>(index) + 1;
            const auto& id = tracksIds_[index];
            tracks_.addItem(juce::String(source.project->tracks.at(id).name), item);
            if (id == selected) selectedItem = item;
        }
        if (selectedItem == 0 && !tracksIds_.empty()) selectedItem = 1;
        tracks_.setSelectedId(selectedItem, juce::dontSendNotification);
    }

    void refresh()
    {
        const auto source = controller_.snapshot();
        const auto shared = selection_.track();
        if (!observed_.project || source.generation != observed_.generation
            || source.revision != observed_.revision || shared != lastSelection_) {
            updateTracks(source, shared);
            observed_ = source;
            lastSelection_ = shared;
        }

        const auto& project = *source.project;
        const auto track = project.tracks.find(selectedTrack());
        const bool hasTrack = track != project.tracks.end();
        const bool arrangementTrack = hasTrack && track->second.kind != project::TrackKind::bus;
        const bool frozen = arrangementTrack && track->second.frozen.has_value();
        const bool canEdit = !controller_.busy() && !controller_.editingLocked()
            && !controller_.inputActive() && !controller_.automationRecording();
        freeze_.setEnabled(canEdit && arrangementTrack);
        freeze_.setButtonText(frozen ? tr("트랙 고정 해제") : tr("트랙 고정"));
        bounce_.setEnabled(canEdit && arrangementTrack && !frozen);
        folderBounce_.setEnabled(canEdit && hasTrack && track->second.folderId.has_value());
        cancel_.setEnabled(controller_.rendering());

        const auto output = project.audioClips.find(resultClip_);
        const bool hasOutput = output != project.audioClips.end() && resultTrack_ == selectedTrack();
        reveal_.setEnabled(hasOutput && static_cast<bool>(showClip_));
        if (frozen) trackStatus_.setText(tr("고정됨 · 원본 클립과 장치를 보존했습니다"), juce::dontSendNotification);
        else if (hasOutput) trackStatus_.setText(tr("바운스 완료 · Undo로 원본 복원"), juce::dontSendNotification);
        else trackStatus_.setText(arrangementTrack ? tr("편집 가능") : tr("오디오 또는 MIDI 트랙을 선택하세요"), juce::dontSendNotification);

        const auto renderStatus = controller_.rendering()
            ? controller_.renderStatus() + " " + juce::String(static_cast<int>(controller_.renderProgress() * 100)) + "%"
            : controller_.status();
        renderStatus_.setText(renderStatus, juce::dontSendNotification);
        if (frozen) showWave(tr("고정 WAV"), track->second.frozen->assetHash, project);
        else if (hasOutput) showWave(tr("바운스 결과 · ") + juce::String(project.tracks.at(output->second.trackId).name),
            output->second.assetHash, project);
        else {
            const auto id = selectedTrack();
            auto originalClips = project.audioClips | std::views::filter([&id](const auto& clip) {
                return clip.second.trackId == id;
            });
            const auto original = std::ranges::min_element(originalClips, {}, [](const auto& clip) { return clip.second.position; });
            if (original != originalClips.end()) showWave(tr("첫 클립의 원본 오디오"), original->second.assetHash, project);
            else showWave(tr("트랙 오디오"), {}, project);
        }
    }

    void showWave(juce::String name, const std::string& hash, const project::Project& project)
    {
        previewLabel_.setText(std::move(name), juce::dontSendNotification);
        const auto asset = project.assets.find(hash);
        if (asset != project.assets.end()) {
            const auto& info = asset->second;
            result_.setText(juce::String(info.sampleRateHz) + " Hz / " + juce::String(info.channels)
                + tr(" 채널 / ") + juce::String(static_cast<double>(info.length.value) / info.sampleRateHz, 2) + tr("초"),
                juce::dontSendNotification);
        } else {
            result_.setText({}, juce::dontSendNotification);
        }

        if (waveHash_ == hash) return;
        waveHash_ = hash;
        if (hash.empty()) waveform_.clear();
        else waveform_.setSource(new juce::FileInputSource(controller_.audioFile(hash)));
        repaint(waveBounds_);
    }

    void bounce(std::vector<project::Id> tracks, bool group)
    {
        if (!trackSelectionCurrent()) {
            refresh();
            return;
        }

        controller_.bounceTracks(std::move(tracks), group,
            [safe = juce::Component::SafePointer<TrackRenderPanel>(this), track = selectedTrack()](project::Id clip) {
                if (!safe) return;

                safe->resultClip_ = std::move(clip);
                safe->resultTrack_ = track;
                safe->refresh();
            });
        refresh();
    }

    void timerCallback() override { refresh(); }
    void changeListenerCallback(juce::ChangeBroadcaster*) override { repaint(waveBounds_); }

    DesktopController& controller_;
    TrackSelection selection_;
    std::function<void(project::Id)> showClip_;
    project::ProjectSnapshot observed_;
    project::Id lastSelection_, resultClip_, resultTrack_;
    std::vector<project::Id> tracksIds_;
    std::string waveHash_;
    juce::ComboBox tracks_;
    juce::Label previewLabel_, trackStatus_, result_, renderStatus_;
    juce::TextButton freeze_ { tr("트랙 고정") }, bounce_ { tr("제자리 바운스") }, folderBounce_ { tr("폴더 트랙 바운스") },
        cancel_ { tr("렌더 취소") }, reveal_ { tr("결과 클립 열기") };
    juce::Rectangle<int> previewSection_, actionsSection_, waveBounds_;
    juce::AudioFormatManager formats_;
    juce::AudioThumbnailCache cache_ { 8 };
    juce::AudioThumbnail waveform_ { 512, formats_, cache_ };
};

}

std::unique_ptr<juce::Component> createRenderPanel(DesktopController& controller)
{
    return std::make_unique<RenderPanel>(controller);
}

std::unique_ptr<juce::Component> createTrackRenderPanel(DesktopController& controller, TrackSelection selection,
    std::function<void(project::Id)> showClip)
{
    return std::make_unique<TrackRenderPanel>(controller, std::move(selection), std::move(showClip));
}

}
