#include "RenderPanel.h"
#include <cmath>
#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {
juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

class RenderPanel final : public juce::Component, private juce::Timer {
public:
    explicit RenderPanel(DesktopController& controller) : controller_(controller)
    {
        setSize(820, 655);
        for (auto* label : { &title_, &rangeLabel_, &formatLabel_, &stemLabel_, &parentLabel_, &packageLabel_, &notice_, &status_ }) {
            addAndMakeVisible(label); label->setColour(juce::Label::textColourId, workspaceColours::text);
        }
        title_.setText(tr("오디오 내보내기 · 트랙별 렌더 · 읽기 전용 청취"), juce::dontSendNotification);
        rangeLabel_.setText(tr("시작 / 끝 / 잔향 (초)"), juce::dontSendNotification);
        formatLabel_.setText(tr("포맷 / Hz / 비트 / 채널 / 블록 / 제한 시간(초)"), juce::dontSendNotification);
        stemLabel_.setText(tr("트랙별 파일"), juce::dontSendNotification);
        parentLabel_.setText(tr("출력 부모 폴더"), juce::dontSendNotification);
        packageLabel_.setText(tr("청취할 렌더 폴더"), juce::dontSendNotification);
        notice_.setText(tr("범위는 샘플 경계로 반올림합니다. 잔향 구간에는 뒤쪽 클립을 넣지 않습니다.\n트랙별 파일은 버스·보내기 효과를 포함합니다. 비선형 버스에서는 파일의 합이 전체 믹스와 다를 수 있습니다.\n청취 열기는 원본 JSON과 오디오 해시를 확인하며, 플러그인 없이 원본을 읽기 전용으로 보여줍니다."), juce::dontSendNotification);
        for (auto* field : { &begin_, &end_, &tail_, &timeout_, &parent_, &package_ }) addAndMakeVisible(field);
        addAndMakeVisible(normalise_);
        addAndMakeVisible(dither_);
        begin_.setText("0"); end_.setText(juce::String(std::max(1.0, project::projectEndSeconds(*controller_.snapshot().project)), 6)); timeout_.setText("900");
        begin_.setTitle(tr("렌더 시작 초")); end_.setTitle(tr("렌더 끝 초")); timeout_.setTitle(tr("렌더 제한 시간 초"));
        tail_.setText("0");
        tail_.setTitle(tr("출력 잔향 초"));
        parent_.setTitle(tr("렌더 출력 부모 폴더 경로")); package_.setTitle(tr("렌더 청취 폴더 경로"));
        parent_.setText(juce::File::getSpecialLocation(juce::File::userDesktopDirectory).getFullPathName());
        for (auto* box : { &format_, &rate_, &depth_, &channels_, &block_, &stems_ }) addAndMakeVisible(box);
        format_.addItemList({ "WAV", "AIFF", "FLAC" }, 1);
        format_.setSelectedId(1);
        format_.setTitle(tr("오디오 파일 포맷"));
        format_.onChange = [this] {
            const bool wav = selectedFormat() == project::RenderFormat::wav;
            depth_.setItemEnabled(3, wav);
            if (!wav && depth_.getSelectedId() == 3) depth_.setSelectedId(2);

            timerCallback();
        };
        rate_.addItemList({ "44100 Hz", "48000 Hz", "96000 Hz" }, 1); rate_.setSelectedId(2);
        depth_.addItemList({ tr("16 PCM"), tr("24 PCM"), tr("32 Float") }, 1); depth_.setSelectedId(2);
        channels_.addItemList({ tr("모노"), tr("스테레오") }, 1); channels_.setSelectedId(2);
        block_.addItemList({ "128", "256", "512", "1024" }, 1); block_.setSelectedId(3);
        stems_.addItem(tr("전체 믹스만"), 1); stems_.addItem(tr("모든 오디오·MIDI 트랙"), 2);
        for (const auto& id : controller_.snapshot().project->trackOrder) {
            trackOptions_.push_back(id); stems_.addItem(tr("개별: ") + juce::String(controller_.snapshot().project->tracks.at(id).name), static_cast<int>(trackOptions_.size()) + 2);
        }
        stems_.setSelectedId(1);
        rate_.setTitle(tr("출력 샘플레이트")); depth_.setTitle(tr("출력 비트 깊이")); channels_.setTitle(tr("출력 채널")); block_.setTitle(tr("렌더 블록 크기")); stems_.setTitle(tr("트랙별 파일 선택"));
        for (auto* button : { &save_, &export_, &cancel_, &listen_, &preview_, &play_, &stop_, &chooseParent_, &choosePackage_ }) addAndMakeVisible(button);
        save_.onClick = [this] { controller_.save(); };
        export_.onClick = [this] { startExport(); };
        cancel_.onClick = [this] { controller_.cancelRender(); };
        listen_.onClick = [this] {
            if (juce::File::isAbsolutePath(package_.getText())) controller_.openRenderedProject(juce::File(package_.getText()));
            else status_.setText(tr("청취할 렌더 폴더의 절대 경로를 입력해주세요."), juce::dontSendNotification);
        };
        preview_.onClick = [this] {
            if (juce::File::isAbsolutePath(package_.getText())) controller_.previewRender(juce::File(package_.getText()));
        };
        play_.onClick = [this] { controller_.playPause(); }; stop_.onClick = [this] { controller_.stop(); controller_.seek(0); };
        chooseParent_.onClick = [this] { choose(false); }; choosePackage_.onClick = [this] { choose(true); };
        startTimerHz(5); timerCallback();
    }
    void paint(juce::Graphics& graphics) override { graphics.fillAll(workspaceColours::surface); }
    void resized() override
    {
        title_.setBounds(20, 14, 780, 36); rangeLabel_.setBounds(20, 62, 150, 28);
        begin_.setBounds(180, 62, 150, 28); end_.setBounds(346, 62, 150, 28); tail_.setBounds(512, 62, 150, 28);
        formatLabel_.setBounds(20, 102, 760, 28);
        format_.setBounds(24, 136, 100, 30);
        rate_.setBounds(134, 136, 118, 30); depth_.setBounds(262, 136, 118, 30); channels_.setBounds(390, 136, 105, 30);
        block_.setBounds(505, 136, 94, 30); timeout_.setBounds(609, 136, 114, 30);
        normalise_.setBounds(24, 178, 205, 30);
        dither_.setBounds(244, 178, 160, 30);
        stemLabel_.setBounds(20, 222, 150, 28); stems_.setBounds(180, 222, 490, 30);
        parentLabel_.setBounds(20, 266, 150, 28); parent_.setBounds(180, 266, 490, 30); chooseParent_.setBounds(684, 266, 104, 30);
        save_.setBounds(24, 314, 170, 32); export_.setBounds(208, 314, 170, 32); cancel_.setBounds(392, 314, 120, 32);
        notice_.setBounds(20, 360, 780, 90);
        packageLabel_.setBounds(20, 464, 150, 28); package_.setBounds(180, 464, 490, 30); choosePackage_.setBounds(684, 464, 104, 30);
        listen_.setBounds(24, 510, 210, 32); play_.setBounds(248, 510, 106, 32); stop_.setBounds(368, 510, 106, 32);
        preview_.setBounds(486, 510, 222, 32);
        status_.setBounds(20, 560, 780, 80);
    }
private:
    project::RenderFormat selectedFormat() const
    {
        constexpr project::RenderFormat formats[] { project::RenderFormat::wav, project::RenderFormat::aiff, project::RenderFormat::flac };
        const auto selected = format_.getSelectedItemIndex();
        return selected >= 0 ? formats[selected] : project::RenderFormat::wav;
    }

    double number(const juce::TextEditor& field)
    {
        const auto text = field.getText().trim().toStdString(); std::size_t end = 0; const double value = std::stod(text, &end);
        if (end != text.size() || !std::isfinite(value)) throw std::invalid_argument("유효한 숫자를 입력해주세요."); return value;
    }
    void startExport()
    {
        try {
            if (!juce::File::isAbsolutePath(parent_.getText())) throw std::invalid_argument("출력 부모 폴더의 절대 경로를 입력해주세요.");
            project::RenderSettings settings; settings.beginSeconds = number(begin_); settings.endSeconds = number(end_);
            const double timeout = number(timeout_);
            if (timeout < 1 || timeout > 21600 || std::floor(timeout) != timeout) throw std::invalid_argument("제한 시간은 1~21600초 정수로 입력해주세요.");
            settings.timeoutSeconds = static_cast<int>(timeout);
            const int rates[] { 44100, 48000, 96000 }, depths[] { 16, 24, 32 }, blocks[] { 128, 256, 512, 1024 };
            settings.sampleRateHz = rates[rate_.getSelectedItemIndex()]; settings.bitDepth = depths[depth_.getSelectedItemIndex()];
            settings.channels = channels_.getSelectedId(); settings.blockSize = blocks[block_.getSelectedItemIndex()];
            settings.format = selectedFormat();
            settings.tailSeconds = number(tail_);
            settings.normalisePeak = normalise_.getToggleState();
            settings.dither = settings.bitDepth < 32 && dither_.getToggleState();
            const auto& model = *controller_.snapshot().project;
            if (stems_.getSelectedId() == 2) {
                for (const auto& id : model.trackOrder)
                    if (model.tracks.at(id).kind != project::TrackKind::bus) settings.stems.push_back(id);
            } else if (stems_.getSelectedId() > 2) {
                settings.stems.push_back(trackOptions_.at(static_cast<std::size_t>(stems_.getSelectedId() - 3)));
            }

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
        export_.setButtonText((controller_.dirty() ? tr("저장 후 ") : juce::String {})
            + format_.getText() + tr(" 내보내기"));
        save_.setEnabled(!controller_.busy() && !locked && !controller_.inputActive());
        export_.setEnabled(!controller_.busy() && !locked && !controller_.inputActive()); cancel_.setEnabled(active);
        preview_.setEnabled(!controller_.busy() && !controller_.inputActive() && !controller_.playing());
        listen_.setEnabled(!controller_.busy() && !controller_.inputActive()); play_.setEnabled(!active); stop_.setEnabled(!active);
        for (auto* field : { &begin_, &end_, &tail_, &timeout_, &parent_ }) field->setEnabled(!active);
        normalise_.setEnabled(!active);
        dither_.setEnabled(!active && depth_.getSelectedId() != 3);
        for (auto* box : { &format_, &rate_, &depth_, &channels_, &block_, &stems_ }) box->setEnabled(!active);
        const auto output = controller_.lastRenderFolder();
        if (output != shownOutput_) { shownOutput_ = output; package_.setText(output.getFullPathName()); }
        const auto text = active ? controller_.renderStatus() + " " + juce::String(static_cast<int>(100 * controller_.renderProgress())) + "%"
            : controller_.status() + (controller_.status() == controller_.renderStatus() ? juce::String() : "\n" + controller_.renderStatus());
        if (text != shownStatus_) { shownStatus_ = text; status_.setText(text, juce::dontSendNotification); }
    }
    DesktopController& controller_;
    juce::Label title_, rangeLabel_, formatLabel_, stemLabel_, parentLabel_, packageLabel_, notice_, status_;
    juce::TextEditor begin_, end_, tail_, timeout_, parent_, package_;
    juce::ToggleButton normalise_ { tr("피크 -1 dBFS 노멀라이즈") }, dither_ { tr("PCM 디더") };
    juce::ComboBox format_, rate_, depth_, channels_, block_, stems_;
    juce::TextButton save_ { tr("프로젝트 저장") }, export_ { tr("WAV 내보내기") }, cancel_ { tr("렌더 취소") },
        listen_ { tr("렌더 청취로 열기") }, preview_ { tr("현재 곡에서 출력 듣기") }, play_ { tr("재생·정지") }, stop_ { tr("처음으로") }, chooseParent_ { tr("폴더 선택") }, choosePackage_ { tr("폴더 선택") };
    std::vector<project::Id> trackOptions_;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::File shownOutput_;
    juce::String shownStatus_;
};

}

std::unique_ptr<juce::Component> createRenderPanel(DesktopController& controller)
{
    return std::make_unique<RenderPanel>(controller);
}

}
