#include "DesktopController.h"
#include <cmath>

namespace ayotbi::desktop {
bool DesktopController::editMixer(const project::Id& trackId, MixerValues values,
    const project::ProjectSnapshot& expected, std::optional<project::Id> group)
{
    const auto current = snapshot();
    if (expected.generation != current.generation || expected.revision != current.revision) {
        changed(juce::String::fromUTF8("조절 중 프로젝트가 바뀌었습니다. 다시 조절해주세요.")); return false;
    }
    const auto found = current.project->tracks.find(trackId);
    if (found == current.project->tracks.end() || !std::isfinite(values.gainDb) || !std::isfinite(values.pan)
        || values.gainDb < -60 || values.gainDb > 6 || values.pan < -1 || values.pan > 1) {
        changed(juce::String::fromUTF8("트랙 또는 믹서 값의 범위가 유효하지 않습니다.")); return false;
    }
    auto track = found->second;
    track.gainDb = values.gainDb; track.pan = values.pan; track.muted = values.muted; track.solo = values.solo;
    return execute(project::Apply { { project::Put<project::Track> { trackId, track, project::PutMode::replace } } }, std::move(group));
}
bool DesktopController::editMasterGain(double gainDb, const project::ProjectSnapshot& expected, std::optional<project::Id> group)
{
    const auto current = snapshot();
    if (expected.generation != current.generation || expected.revision != current.revision || !std::isfinite(gainDb) || gainDb < -60 || gainDb > 6) {
        changed(juce::String::fromUTF8("마스터 값 또는 조절 대상이 바뀌었습니다. 다시 조절해주세요.")); return false;
    }
    return execute(project::Apply { { project::SetSettings { current.project->name, current.project->ticksPerQuarter,
        current.project->sampleRateHz, gainDb } } }, std::move(group));
}
engine::MeterLevel DesktopController::readLevels(const project::Id& track) { return runtime().readLevels(track); }
}
