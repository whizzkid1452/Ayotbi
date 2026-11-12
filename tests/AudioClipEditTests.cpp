#include "project/AudioClipEdit.h"
#include "project/TimeGrid.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool condition, const char* message) { ++checks; if (!condition) throw std::runtime_error(message); }

Project fixture()
{
    Project project; project.id = "song"; project.name = "Clip edit";
    project.tracks.emplace("audio-a", Track { "A" }); project.tracks.emplace("audio-b", Track { "B" });
    project.trackOrder = { "audio-a", "audio-b" };
    project.routes.emplace("out-a", Route { "audio-a" }); project.routes.emplace("out-b", Route { "audio-b" });
    project.assets.emplace(std::string(64, 'a'), AudioAsset { 44100, 2, { 88200 } });
    project.audioClips.emplace("clip", AudioClip { "audio-a", std::string(64, 'a'), { 960 }, { 4410 }, { 44100 }, { 2205 }, { 2205 } });
    require(validateProject(project).empty(), "Fixture must be valid");
    return project;
}

Apply plan(const Project& project, const AudioClipEdit& edit)
{
    auto result = planAudioClipEdit(project, edit);
    require(std::holds_alternative<Apply>(result), "Expected valid clip edit");
    return std::get<Apply>(std::move(result));
}

void reject(const Project& project, const AudioClipEdit& edit)
{
    auto result = planAudioClipEdit(project, edit);
    require(std::holds_alternative<ValidationIssues>(result), "Invalid clip edit was accepted");
}

void run()
{
    const auto original = fixture();
    Editor editor(original, "activation");
    int request = 0;
    const auto execute = [&](EditAction action) {
        const auto result = editor.execute({ "request-" + std::to_string(++request), "activation", editor.snapshot().revision, std::move(action) });
        require(result.accepted, "Planned edit was rejected by the editor");
    };
    execute(plan(original, MoveAudioClip { "clip", "audio-b", { 1920 } }));
    require(editor.snapshot().project->audioClips.at("clip").trackId == "audio-b", "Move did not change the track");
    require(editor.snapshot().project->audioClips.at("clip").sourceOffset.value == 4410, "Move changed the source range");
    execute(Undo {}); require(*editor.snapshot().project == original, "Move must undo exactly");
    execute(plan(original, SplitAudioClip { "clip", "right", { 1920 } }));
    const auto split = editor.snapshot().project;
    const auto& left = split->audioClips.at("clip"); const auto& right = split->audioClips.at("right");
    require(left.sourceLength.value == 22050 && right.sourceLength.value == 22050, "Split must use the original 44.1kHz sample rate");
    require(right.sourceOffset.value == left.sourceOffset.value + left.sourceLength.value, "Split source ranges must be contiguous");
    require(left.fadeIn.value == 2205 && left.fadeOut.value == 0 && right.fadeIn.value == 0 && right.fadeOut.value == 2205, "Split must preserve only outer fades");
    require(split->assets == original.assets, "Split must preserve the original asset");
    execute(Undo {}); require(*editor.snapshot().project == original, "Both split clips must undo together");
    execute(Redo {}); require(*editor.snapshot().project == *split, "Split Redo must restore stable IDs");
    execute(Undo {});
    execute(plan(original, TrimAudioClip { "clip", { 1200 }, { 8820 }, { 1000 } }));
    const auto trimmed = editor.snapshot().project->audioClips.at("clip");
    require(trimmed.sourceLength.value == 1000 && trimmed.sourceOffset.value == 8820, "Trim must keep explicit sample units");
    require(trimmed.fadeIn.value + trimmed.fadeOut.value <= 1000, "Trim must fit existing fades into the new range");
    execute(Undo {}); require(*editor.snapshot().project == original, "Trim must undo exactly");
    execute(plan(original, FadeAudioClip { "clip", { 4410 }, { 8820 } }));
    require(editor.snapshot().project->audioClips.at("clip").fadeOut.value == 8820, "Fade lengths must reach the model");
    execute(Undo {}); require(*editor.snapshot().project == original, "Fade edit must undo exactly");
    execute(plan(original, GainAudioClip { "clip", -12 }));
    require(editor.snapshot().project->audioClips.at("clip").gainDb == -12, "Clip gain edit did not reach the model");
    execute(Undo {});
    require(*editor.snapshot().project == original, "Clip gain Undo must restore the source clip");
    reject(original, GainAudioClip { "clip", 7 });
    reject(original, GainAudioClip { "clip", std::numeric_limits<double>::quiet_NaN() });

    auto overlap = original;
    const auto rightHash = std::string(64, 'b');
    overlap.assets.emplace(rightHash, AudioAsset { 48000, 1, { 48000 } });
    overlap.audioClips.emplace("next", AudioClip { "audio-a", rightHash, { 1920 }, { 0 }, { 48000 }, { 0 }, { 1200 } });
    Editor crossfadeEditor(overlap, "crossfade");
    auto crossfade = planAudioCrossfade(overlap, "next", "clip");
    require(std::holds_alternative<Apply>(crossfade), "Crossfade must accept either selection order");
    require(crossfadeEditor.execute({ "apply", "crossfade", 0, std::get<Apply>(std::move(crossfade)) }).accepted,
        "Crossfade must commit both clips together");
    const auto faded = crossfadeEditor.snapshot().project;
    require(faded->audioClips.at("clip").fadeOut.value == 22050 && faded->audioClips.at("next").fadeIn.value == 24000,
        "The same timeline overlap must use each source sample rate");
    require(faded->audioClips.at("clip").fadeIn.value == 2205 && faded->audioClips.at("next").fadeOut.value == 1200,
        "Crossfade must preserve the outer fades");
    require(crossfadeEditor.execute({ "undo", "crossfade", 1, Undo {} }).accepted
        && *crossfadeEditor.snapshot().project == overlap, "One Undo must restore both clips");
    overlap.audioClips.at("next").position = { 2880 };
    require(std::holds_alternative<ValidationIssues>(planAudioCrossfade(overlap, "clip", "next")),
        "Touching clip edges have no crossfade overlap");

    reject(original, MoveAudioClip { "missing", "audio-a", { 0 } });
    reject(original, MoveAudioClip { "clip", "missing", { 0 } });
    reject(original, MoveAudioClip { "clip", "audio-a", { -1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { -1 }, { 1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 0 }, { 0 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 88200 }, { 1 } });
    reject(original, TrimAudioClip { "clip", { 0 }, { 1 }, { std::numeric_limits<std::int64_t>::max() } });
    reject(original, SplitAudioClip { "clip", "clip", { 1920 } });
    reject(original, SplitAudioClip { "clip", "right", { 960 } });
    reject(original, SplitAudioClip { "clip", "right", { 2880 } });
    reject(original, SplitAudioClip { "clip", "right", { std::numeric_limits<std::int64_t>::max() } });
    reject(original, FadeAudioClip { "clip", { -1 }, { 0 } });
    reject(original, FadeAudioClip { "clip", { 44100 }, { 1 } });
    require(gridStep(original, GridDivision::sixteenth) == Ticks { 240 }
        && gridStep(original, GridDivision::bar) == Ticks { 3840 }, "Grid uses the project tick resolution");
    require(gridStep(original, GridDivision::off) == Ticks { 0 }
        && snapTicks({ 359 }, { 0 }) == Ticks { 359 }, "Disabling snap preserves the requested tick");
    require(snapTicks({ 359 }, { 240 }) == Ticks { 240 } && snapTicks({ 360 }, { 240 }) == Ticks { 480 }
        && snapTicks({ -360 }, { 240 }) == Ticks { -480 }, "Nearest grid is symmetric with ties away from zero");
    auto oddResolution = original;
    oddResolution.ticksPerQuarter = 961;
    require(!gridStep(oddResolution, GridDivision::sixteenth) && gridStep(oddResolution, GridDivision::quarter) == Ticks { 961 },
        "An unavailable subdivision must not alter the project tick resolution");

    require(std::holds_alternative<ValidationIssues>(planTempoEdit(original, 301))
        && std::holds_alternative<ValidationIssues>(planTempoEdit(original, std::numeric_limits<double>::quiet_NaN())),
        "Tempo edit rejects values outside the host range");
    execute(std::get<Apply>(planTempoEdit(original, 60)));
    const auto atNewTempo = editor.snapshot().project;
    require(atNewTempo->audioClips == original.audioClips && atNewTempo->assets == original.assets
        && secondsAtTicks(*atNewTempo, { 960 }) == 1.0, "Tempo moves audio by beats while preserving the source range");
    execute(Undo {});
    require(*editor.snapshot().project == original, "Tempo Undo restores the time map and source clips");

    auto tempo = original;
    tempo.tempoMap.push_back({ "tempo-b", { 1920 }, 60 });
    require(std::abs(secondsAtTicks(tempo, { 3840 }) - 3) < 0.000001, "Tempo-aware time conversion is incorrect");
    require(ticksAtSeconds(tempo, 3) == Ticks { 3840 }, "Inverse tempo conversion is incorrect");
    require(!ticksAtSeconds(tempo, -1) && !ticksAtSeconds(tempo, std::numeric_limits<double>::infinity()), "Time conversion must reject invalid seconds");
    require(!ticksAtSeconds(tempo, 1e300), "Time conversion must reject overflow");
    require(std::isnan(secondsAtTicks(tempo, { -1 })), "Negative ticks must not become a valid time");
}
}

int main()
{
    try { run(); std::cout << checks << " clip edit checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
