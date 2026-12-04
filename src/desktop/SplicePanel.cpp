#include "SplicePanel.h"

#include "WorkspaceColours.h"

namespace ayotbi::desktop {
namespace {

juce::String tr(const char* message) { return juce::String::fromUTF8(message); }

juce::String errorMessage(std::string_view code)
{
    if (code == "not_connected" || code == "session_expired") return tr("Splice 계정을 다시 연결해 주세요.");
    if (code == "login_cancelled") return tr("Splice 연결을 취소했습니다.");
    if (code == "login_expired") return tr("로그인 시간이 지났습니다. 다시 연결해 주세요.");
    if (code == "network_unavailable") return tr("네트워크 연결을 확인해 주세요.");
    if (code == "credential_store_unavailable") return tr("시스템 자격 증명 저장소를 열 수 없습니다.");
    if (code == "subscription_required") return tr("Splice 샘플을 받으려면 다운로드 가능한 구독이 필요합니다.");
    if (code == "credits_unavailable") return tr("Splice 크레딧 잔액을 확인해 주세요.");
    if (code == "tool_rejected") return tr("Splice가 요청을 처리하지 못했습니다. 다운로드라면 구독과 크레딧을 확인해 주세요.");
    if (code == "audio_unavailable" || code == "invalid_audio_url") return tr("오디오 파일을 받지 못했습니다. Splice에서 샘플을 확인해 주세요.");
    if (code == "audio_storage_unavailable") return tr("오디오 파일을 디스크에 저장하지 못했습니다.");
    return tr("Splice 응답을 처리하지 못했습니다. 잠시 후 다시 시도해 주세요.");
}

}

SplicePanel::SplicePanel(DesktopController& controller) : controller_(controller)
{
    setComponentID("splice-sample-browser");
    for (auto* child : std::initializer_list<juce::Component*> { &query_, &account_, &search_, &preview_,
        &similar_, &page_, &download_, &status_, &results_ }) addAndMakeVisible(child);

    query_.setTitle(tr("Splice 검색어"));
    query_.setComponentID("splice-sample-query");
    query_.setTextToShowWhenEmpty(tr("소리 검색"), workspaceColours::disabled);
    query_.setTooltip(tr("예: 90 BPM의 셰이커 루프"));
    query_.setInputRestrictions(1000);
    query_.onTextChange = [this] {
        queuedSearchGeneration_.reset();
        refresh();
    };
    query_.onReturnKey = [this] { search(); };
    search_.setButtonText(tr("검색"));
    search_.onClick = [this] { search(); };
    account_.onClick = [this] { changeAccount(); };
    preview_.setButtonText(tr("듣기"));
    preview_.onClick = [this] { preview(); };
    similar_.setButtonText(tr("유사 검색"));
    similar_.setTooltip(tr("선택한 샘플과 비슷한 소리를 검색합니다."));
    similar_.onClick = [this] { similar(); };
    page_.setButtonText(tr("Splice 열기"));
    page_.setTooltip(tr("Splice에서 샘플을 열고 미리 들을 수 있습니다."));
    page_.onClick = [this] {
        if (const auto* sample = selected(); sample && splice::isSplicePage(sample->pageUrl))
            juce::URL(sample->pageUrl).launchInDefaultBrowser();
    };
    download_.onClick = [this] { confirmDownload(); };

    status_.setFont(workspaceColours::bodyFont());
    status_.setColour(juce::Label::textColourId, workspaceColours::secondary);
    status_.setMinimumHorizontalScale(1.0f);
    results_.setRowHeight(48);
    results_.setColour(juce::ListBox::backgroundColourId, workspaceColours::sidebar);
    refresh();
}

SplicePanel::~SplicePanel()
{
    if (active_) active_->store(true);
    results_.setModel(nullptr);
}

void SplicePanel::open(const juce::String& prompt)
{
    if (prompt.isNotEmpty()) {
        query_.setText(prompt, false);
        query_.setCaretPosition(0);
    }
    if (!loaded_ && !active_) {
        start(tr("Splice 연결 확인 중…"), [](const auto&) -> Outcome {
            const bool connected = splice::hasAccount();
            return [connected](auto& self) {
                self.loaded_ = true;
                self.connected_ = connected;
                self.status_.setText(connected ? tr("샘플을 검색해 보세요.") : tr("검색하려면 Splice 계정을 연결해 주세요."), juce::dontSendNotification);
            };
        });
    }

    if (prompt.isEmpty()) return;

    if (!connected_ || active_) queuedSearchGeneration_ = controller_.snapshot().generation;
    else search();
}

void SplicePanel::resized()
{
    auto area = getLocalBounds();
    account_.setBounds(area.removeFromTop(28));
    area.removeFromTop(6);
    auto searchRow = area.removeFromTop(30);
    search_.setBounds(searchRow.removeFromRight(52));
    searchRow.removeFromRight(4);
    query_.setBounds(searchRow);
    status_.setBounds(area.removeFromTop(48));
    download_.setBounds(area.removeFromBottom(30));
    area.removeFromBottom(4);
    auto actions = area.removeFromBottom(28);
    const auto buttonWidth = (actions.getWidth() - 8) / 3;
    page_.setBounds(actions.removeFromLeft(buttonWidth));
    actions.removeFromLeft(4);
    similar_.setBounds(actions.removeFromLeft(buttonWidth));
    actions.removeFromLeft(4);
    preview_.setBounds(actions);
    area.removeFromBottom(6);
    results_.setBounds(area);
}

void SplicePanel::start(const juce::String& status, Operation work)
{
    if (active_) return;

    const auto stop = std::make_shared<std::atomic_bool>(false);
    const auto safe = juce::Component::SafePointer(this);
    active_ = stop;
    status_.setText(status, juce::dontSendNotification);
    refresh();

    if (juce::Thread::launch([safe, stop, work = std::move(work)] {
        Outcome outcome;
        try {
            outcome = work(*stop);
        } catch (const std::exception& error) {
            const auto code = std::string(error.what());
            outcome = [code](auto& self) {
                if (code == "not_connected" || code == "session_expired") {
                    self.connected_ = false;
                    self.downloads_.clear();
                    self.clearResults();
                }
                self.status_.setText(errorMessage(code), juce::dontSendNotification);
            };
        }

        juce::MessageManager::callAsync([safe, stop, outcome = std::move(outcome)] {
            if (!safe || safe->active_ != stop) return;

            safe->active_.reset();
            safe->connecting_ = false;
            outcome(*safe);
            if (safe->queuedSearchGeneration_ && safe->connected_) {
                const bool current = *safe->queuedSearchGeneration_ == safe->controller_.snapshot().generation;
                safe->queuedSearchGeneration_.reset();
                if (current && safe->isShowing()) safe->search();
            }
            safe->refresh();
        });
    })) return;

    active_.reset();
    connecting_ = false;
    status_.setText(tr("Splice 작업을 시작하지 못했습니다."), juce::dontSendNotification);
    refresh();
}

void SplicePanel::changeAccount()
{
    if (connecting_ && active_) {
        active_->store(true);
        refresh();
        return;
    }
    if (active_) return;

    if (connected_) {
        start(tr("계정 연결 해제 중…"), [](const auto&) -> Outcome {
            splice::disconnect();
            return [](auto& self) {
                self.connected_ = false;
                self.queuedSearchGeneration_.reset();
                self.downloads_.clear();
                self.clearResults();
                self.controller_.stopPreview();
                self.status_.setText(tr("Splice 계정 연결을 해제했습니다."), juce::dontSendNotification);
            };
        });
        return;
    }

    connecting_ = true;
    const auto safe = juce::Component::SafePointer(this);
    start(tr("브라우저에서 Splice 로그인을 완료해 주세요."), [safe](const auto& cancelled) -> Outcome {
        splice::connect(cancelled, [safe](juce::URL url) {
            juce::MessageManager::callAsync([safe, url = std::move(url)] {
                if (!safe || !safe->active_ || safe->active_->load()) return;
                if (!url.launchInDefaultBrowser()) safe->active_->store(true);
            });
        });
        return [](auto& self) {
            self.loaded_ = true;
            self.connected_ = true;
            self.status_.setText(tr("Splice 계정을 연결했습니다."), juce::dontSendNotification);
        };
    });
}

void SplicePanel::search()
{
    const auto query = query_.getText().trim();
    if (query.isEmpty() || active_ || !connected_) return;

    fetchResults([query] { return splice::search(query); });
}

void SplicePanel::similar()
{
    const auto* sample = selected();
    if (!sample || active_ || !connected_) return;

    fetchResults([seed = *sample] { return splice::similar(seed); });
}

void SplicePanel::fetchResults(std::function<std::vector<splice::Sample>()> fetch)
{
    queuedSearchGeneration_.reset();
    clearResults();
    const auto generation = controller_.snapshot().generation;
    start(tr("Splice 샘플 검색 중…"), [fetch = std::move(fetch), generation](const auto&) -> Outcome {
        auto found = fetch();
        return [found = std::move(found), generation](auto& self) mutable {
            if (self.controller_.snapshot().generation != generation) {
                self.status_.setText(tr("다른 프로젝트가 열렸습니다. 샘플을 다시 검색해 주세요."), juce::dontSendNotification);
                return;
            }

            self.resultsGeneration_ = generation;
            self.samples_ = std::move(found);
            self.results_.updateContent();
            if (!self.samples_.empty()) self.results_.selectRow(0);

            const auto count = static_cast<int>(self.samples_.size());
            self.status_.setText(count == 0 ? tr("검색 결과가 없습니다.") : juce::String(count) + tr("개 샘플"), juce::dontSendNotification);
        };
    });
}

void SplicePanel::preview()
{
    if (controller_.previewing()) {
        controller_.stopPreview();
        refresh();
        return;
    }

    const auto* sample = selected();
    if (!sample || active_) return;

    if (const auto downloaded = downloads_.find(sample->id); downloaded != downloads_.end()) {
        controller_.previewAudio(downloaded->second);
        return;
    }

}

void SplicePanel::confirmDownload()
{
    const auto* sample = selected();
    if (!sample || active_ || controller_.busy() || controller_.inputActive() || controller_.editingLocked()) return;

    if (const auto cached = downloads_.find(sample->id); cached != downloads_.end() && cached->second.existsAsFile()) {
        download(*sample);
        return;
    }

    auto options = juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::QuestionIcon)
        .withTitle(tr("Splice 샘플 다운로드")).withMessage(sample->name + "\n\n" +
            tr("새 샘플은 Splice 크레딧 1개가 사용될 수 있습니다. 다운로드 후 재생 위치에 추가합니다."))
        .withButton(tr("다운로드 및 추가")).withButton(tr("취소")).withAssociatedComponent(this);
    const auto safe = juce::Component::SafePointer(this);
    const auto generation = controller_.snapshot().generation;
    juce::AlertWindow::showAsync(options, [safe, sample = *sample, generation](int result) {
        if (result == 1 && safe && safe->controller_.snapshot().generation == generation)
            safe->download(sample);
    });
}

void SplicePanel::download(splice::Sample sample)
{
    if (active_ || controller_.busy() || controller_.inputActive() || controller_.editingLocked()) return;

    const auto source = controller_.snapshot();
    const auto tick = project::ticksAtSeconds(*source.project, std::max(0.0, controller_.positionSeconds()));
    if (!tick) return;

    auto track = targetTrack ? targetTrack() : project::Id {};
    const auto target = source.project->tracks.find(track);
    if (target == source.project->tracks.end() || target->second.kind != project::TrackKind::audio) track.clear();

    const DesktopController::ImportPlacement placement { track, controller_.snapArrangementPosition(*source.project, *tick) };
    if (const auto found = downloads_.find(sample.id); found != downloads_.end() && found->second.existsAsFile()) {
        insert(found->second, source.generation, placement);
        return;
    }

    start(tr("Splice 샘플 다운로드 중…"), [sample = std::move(sample), generation = source.generation, placement](const auto&) -> Outcome {
        const auto file = splice::download(sample);
        return [id = sample.id, file, generation, placement](auto& self) {
            self.downloads_[id] = file;
            self.insert(file, generation, placement);
        };
    });
}

void SplicePanel::insert(const juce::File& file, project::Id generation, DesktopController::ImportPlacement placement)
{
    const auto source = controller_.snapshot();
    if (source.generation != generation || controller_.busy() || controller_.inputActive() || controller_.editingLocked()) {
        status_.setText(tr("다운로드했습니다. 프로젝트에서 다시 추가해 주세요."), juce::dontSendNotification);
        return;
    }

    controller_.stopPreview();
    controller_.importFile(file, placement);
    status_.setText(tr("다운로드했습니다. 타임라인에 추가 중입니다."), juce::dontSendNotification);
}

void SplicePanel::clearResults()
{
    results_.deselectAllRows();
    samples_.clear();
    results_.updateContent();
}

juce::String SplicePanel::selectedSampleContext() const
{
    if (resultsGeneration_ == controller_.snapshot().generation)
        if (const auto* sample = selected()) return sample->name + " " + sample->details;
    return {};
}

int SplicePanel::getNumRows() { return static_cast<int>(samples_.size()); }

const splice::Sample* SplicePanel::selected() const
{
    const auto row = results_.getSelectedRow();
    return row >= 0 && static_cast<std::size_t>(row) < samples_.size() ? &samples_[static_cast<std::size_t>(row)] : nullptr;
}

juce::String SplicePanel::getNameForRow(int row)
{
    return row >= 0 && row < getNumRows() ? samples_[static_cast<std::size_t>(row)].name : juce::String();
}

void SplicePanel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selectedRow)
{
    if (row < 0 || row >= getNumRows()) return;

    const auto& sample = samples_[static_cast<std::size_t>(row)];
    if (selectedRow) g.fillAll(workspaceColours::selectionFill);
    g.setColour(workspaceColours::text);
    g.setFont(workspaceColours::strongFont());
    g.drawText(sample.name, 8, 4, width - 16, 20, juce::Justification::centredLeft, true);
    g.setColour(workspaceColours::secondary);
    g.setFont(workspaceColours::bodyFont());
    g.drawText(sample.details, 8, 24, width - 16, height - 28, juce::Justification::centredLeft, true);
}

void SplicePanel::selectedRowsChanged(int) { refresh(); }

void SplicePanel::refresh()
{
    const auto* sample = selected();
    const auto downloaded = sample && downloads_.contains(sample->id) && downloads_.at(sample->id).existsAsFile();
    const auto idle = !active_;
    account_.setButtonText(connecting_ ? tr("연결 취소") : connected_ ? tr("Splice 연결 해제") : tr("Splice 계정 연결"));
    account_.setEnabled(idle || (connecting_ && !active_->load()));
    search_.setEnabled(idle && connected_ && query_.getText().trim().isNotEmpty());
    results_.setEnabled(idle);
    query_.setReadOnly(!idle);
    preview_.setEnabled(idle && (controller_.previewing() || downloaded));
    preview_.setTooltip(tr("다운로드한 샘플을 재생합니다. 다운로드 전에는 Splice에서 들을 수 있습니다."));
    similar_.setEnabled(idle && sample && connected_);
    page_.setEnabled(idle && sample && sample->pageUrl.isNotEmpty());
    download_.setButtonText(downloaded ? tr("타임라인에 추가") : tr("다운로드 및 추가"));
    download_.setEnabled(idle && sample && connected_);
}

}
