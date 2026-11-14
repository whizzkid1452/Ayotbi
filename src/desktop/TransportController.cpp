#include "DesktopController.h"

#include <cmath>

namespace ayotbi::desktop {
namespace {

std::optional<tracktion::TimeRange> loopTimeRange(const project::Project& project, const PlaybackLoop& loop)
{
    if (loop.begin.value < 0 || loop.end <= loop.begin) return {};

    const auto begin = project::secondsAtTicks(project, loop.begin);
    const auto end = project::secondsAtTicks(project, loop.end);
    if (!std::isfinite(begin) || !std::isfinite(end) || end <= begin || end > 86400.0) return {};

    return tracktion::TimeRange { tracktion::TimePosition::fromSeconds(begin), tracktion::TimePosition::fromSeconds(end) };
}

}

std::optional<PlaybackLoop> DesktopController::playbackLoop() const
{
    const auto source = snapshot();
    if (!playbackLoop_ || playbackLoop_->folder != folder_ || playbackLoop_->projectId != source.project->id
        || !loopTimeRange(*source.project, playbackLoop_->range)) return {};

    return playbackLoop_->range;
}

TransportSettings DesktopController::transportSettings() const
{
    return { gridDivision_, metronome_, countIn_, playbackLoop(), punchRange().has_value() };
}

void DesktopController::restoreTransportSettings(const TransportSettings& settings)
{
    const auto source = snapshot();
    const auto& project = *source.project;
    gridDivision_ = project::gridStep(project, settings.grid) ? settings.grid : project::GridDivision::sixteenth;
    metronome_ = settings.metronome;
    countIn_ = settings.countIn;
    playbackLoop_.reset();
    punchEnabled_ = false;

    if (settings.loop && loopTimeRange(project, *settings.loop)) {
        const auto& range = *settings.loop;
        playbackLoop_ = WorkspaceLoop { project.id, folder_, range };
        punchEnabled_ = !range.enabled && settings.punch && project::validPunchRange(project, { range.begin, range.end });
    }

    applyPlaybackLoop();
    applyMetronome();
}

bool DesktopController::setPlaybackLoop(project::Ticks begin, project::Ticks end)
{
    if (editingLocked() || busy() || inputActive()) return false;

    const auto source = snapshot();
    const bool keepPunch = punchRange().has_value();
    const PlaybackLoop range { begin, end, !keepPunch };
    if (!loopTimeRange(*source.project, range)) {
        changed(juce::String::fromUTF8("루프의 끝은 시작보다 뒤에 있어야 합니다."));
        return false;
    }

    playbackLoop_ = WorkspaceLoop { source.project->id, folder_, range };
    punchEnabled_ = keepPunch;
    applyPlaybackLoop();
    changed(juce::String::fromUTF8(keepPunch ? "펀치 구간 설정됨" : "루프 구간 설정됨"));
    return true;
}

void DesktopController::togglePlaybackLoop()
{
    if (editingLocked() || busy() || inputActive()) return;

    const auto current = playbackLoop();
    if (!current) {
        const auto bar = project::gridStep(*snapshot().project, project::GridDivision::bar);
        if (bar) setPlaybackLoop({}, { bar->value * 4 });
        return;
    }

    playbackLoop_->range.enabled = !current->enabled;
    if (playbackLoop_->range.enabled) punchEnabled_ = false;
    applyPlaybackLoop();
    changed(playbackLoop_->range.enabled ? juce::String::fromUTF8("루프 켜짐") : juce::String::fromUTF8("루프 꺼짐"));
}

std::optional<project::PunchRange> DesktopController::punchRange() const
{
    const auto loop = playbackLoop();
    if (!punchEnabled_ || !loop) return {};

    const project::PunchRange range { loop->begin, loop->end };
    return project::validPunchRange(*snapshot().project, range) ? std::optional(range) : std::nullopt;
}

void DesktopController::togglePunchRecording()
{
    if (editingLocked() || busy() || inputActive()) return;

    const auto loop = playbackLoop();
    if (!loop) {
        changed(juce::String::fromUTF8("타임라인 눈금에서 Shift+드래그로 펀치 구간을 지정해주세요."));
        return;
    }

    punchEnabled_ = !punchEnabled_;
    if (punchEnabled_) playbackLoop_->range.enabled = false;
    applyPlaybackLoop();
    changed(juce::String::fromUTF8(punchEnabled_ ? "펀치 녹음 켜짐 · 지정 구간만 등록합니다." : "펀치 녹음 꺼짐"));
}

void DesktopController::applyPlaybackLoop()
{
    auto& transport = runtime().edit().getTransport();
    const auto loop = playbackLoop();
    if (!loop || inputActive()) {
        transport.looping = false;
        return;
    }

    if (const auto range = loopTimeRange(*snapshot().project, *loop))
        transport.setLoopRange(*range);
    transport.looping = loop->enabled;
}

void DesktopController::setMetronome(MetronomeMode mode)
{
    if (editingLocked() || inputActive() || metronome_ == mode) return;

    metronome_ = mode;
    applyMetronome();
    if (onChange) onChange();
}

void DesktopController::setRecordingCountIn(engine::RecordingCountIn countIn)
{
    if (editingLocked() || inputActive() || countIn_ == countIn) return;

    countIn_ = countIn;
    if (onChange) onChange();
}

void DesktopController::applyMetronome()
{
    auto& edit = runtime().edit();
    edit.clickTrackEmphasiseBars = true;
    edit.clickTrackRecordingOnly = metronome_ == MetronomeMode::recordingOnly;
    edit.clickTrackEnabled = metronome_ != MetronomeMode::off;
}

}
