#include "project/RenderPlan.h"
#include "project/RoutingEdit.h"
#include "project/TakeEdit.h"
#include "project/TimeGrid.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ayotbi::project;
namespace {
int checks = 0;
void require(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
void run()
{
    Project model; model.id = "render-test";
    for (const auto* id : { "a", "b", "bus" }) {
        Track track; track.name = id; track.kind = std::string(id) == "bus" ? TrackKind::bus : TrackKind::audio;
        model.tracks.emplace(id, track); model.trackOrder.push_back(id); model.routes.emplace(std::string(id) + "-out", Route { id });
    }
    model.routes.at("a-out").destinationTrackId = "bus"; model.tracks.at("b").solo = true;
    const auto original = model;
    RenderSettings settings; settings.beginSeconds = 0.123456; settings.endSeconds = 1.234567; settings.stems = { "a", "bus" };
    const auto result = planRender(model, settings); require(std::holds_alternative<RenderPlan>(result), "Valid settings rejected");
    const auto plan = std::get<RenderPlan>(result);
    require(plan.firstFrame == 5926 && plan.frames == 53333 && plan.settings.endSeconds == 59259.0 / 48000, "Sample boundary rounding differs");
    require(plan.estimatedBytes == (53333ULL * 2 * 3 + 65536) * 3, "Disk estimate omits stems/header");
    auto finished = settings;
    finished.tailSeconds = 0.312503;
    finished.normalisePeak = true;
    finished.dither = true;
    const auto withTail = std::get<RenderPlan>(planRender(model, finished));
    require(withTail.frames == plan.frames + 15000 && withTail.firstFrame == plan.firstFrame
        && withTail.settings.endSeconds == plan.settings.endSeconds && withTail.settings.tailSeconds == 0.3125
        && withTail.settings.normalisePeak && withTail.settings.dither, "Tail did not preserve sample-aligned source range and settings");
    auto isolated = isolateRenderTrack(model, "a");
    require(isolated.tracks.at("a").solo && !isolated.tracks.at("b").solo && !isolated.tracks.at("bus").solo, "Stem retained unrelated solo");
    require(model == original && isolated.routes == model.routes, "Stem changed source/routing");
    require(routingAudibility(isolated).tracks.contains("a") && routingAudibility(isolated).tracks.contains("bus") && !routingAudibility(isolated).tracks.contains("b"), "Stem bus path is wrong");
    const auto bad = [&](RenderSettings value) { require(std::holds_alternative<ValidationIssues>(planRender(model, value)), "Invalid settings accepted"); };
    auto value = settings;
    value.tailSeconds = -0.1; bad(value);
    value.tailSeconds = std::numeric_limits<double>::infinity(); bad(value);
    value.tailSeconds = 86400; bad(value);
    value = settings; value.bitDepth = 32; value.dither = true; bad(value);
    value = settings; value.sampleRateHz = 192000; bad(value); value = settings; value.channels = 0; bad(value);
    value = settings; value.bitDepth = 20; bad(value); value = settings; value.blockSize = 64; bad(value);
    value = settings; value.beginSeconds = -1; bad(value); value = settings; value.endSeconds = value.beginSeconds; bad(value);
    value = settings; value.endSeconds = std::numeric_limits<double>::infinity(); bad(value);
    value = settings; value.beginSeconds = std::numeric_limits<double>::quiet_NaN(); bad(value);
    value = settings; value.endSeconds = 86401; bad(value); value = settings; value.endSeconds = value.beginSeconds + 0.0000001; bad(value);
    value = settings; value.timeoutSeconds = 0; bad(value); value = settings; value.timeoutSeconds = 21601; bad(value);
    value = settings; value.stems = { "a", "a" }; bad(value); value = settings; value.stems = { "missing" }; bad(value);
    value = settings; value.sampleRateHz = 96000; value.bitDepth = 32; value.beginSeconds = 0; value.endSeconds = 86400; bad(value);
    for (const int rate : { 44100, 48000, 96000 }) for (const int depth : { 16, 24, 32 }) for (const int channels : { 1, 2 }) {
        value = settings; value.sampleRateHz = rate; value.bitDepth = depth; value.channels = channels;
        require(std::holds_alternative<RenderPlan>(planRender(model, value)), "Supported WAV format rejected");
    }
    for (const auto format : { RenderFormat::aiff, RenderFormat::flac }) {
        value = settings;
        value.format = format;
        for (const int depth : { 16, 24 }) {
            value.bitDepth = depth;
            require(std::holds_alternative<RenderPlan>(planRender(model, value)), "Supported lossless format rejected");
        }
        value.bitDepth = 32;
        bad(value);
    }
    Editor timeEditor(original, "time-map");
    const auto applyTime = [&](auto planned) {
        const auto source = timeEditor.snapshot();
        return timeEditor.execute({ "time-" + std::to_string(source.revision), source.generation, source.revision,
            std::get<Apply>(std::move(planned)) }).accepted;
    };
    require(applyTime(planTempoEdit(original, 60, { 1920 }, "tempo2")), "Mid-song tempo edit failed");
    require(applyTime(planMeterEdit(*timeEditor.snapshot().project, 6, 8, { 3840 }, "meter2")), "Mid-song meter edit failed");
    require(applyTime(planTempoEdit(*timeEditor.snapshot().project, 120, { 5280 }, "tempo3")), "Tempo inside 6/8 failed");

    auto timeMap = timeEditor.snapshot();
    const auto& mapped = *timeMap.project;
    require(std::holds_alternative<RenderPlan>(planRender(mapped, settings)), "Valid mixed tempo/meter render rejected");
    require(secondsAtTicks(mapped, { 5760 }) == 4.75 && ticksAtSeconds(mapped, 4.75) == Ticks { 5760 },
        "Time after the changes did not round-trip");
    const auto secondBar = barAt(mapped, { 3840 });
    require(secondBar && secondBar->index == 1 && secondBar->length == Ticks { 2880 }
        && snapTimelineTicks(mapped, { 5500 }, GridDivision::bar) == Ticks { 6720 },
        "Meter change did not reset bar positioning and snap");
    require(std::holds_alternative<ValidationIssues>(planMeterEdit(mapped, 3, 4, { 4800 }, "off-bar")),
        "An off-bar meter change was accepted");
    require(std::holds_alternative<ValidationIssues>(planRemoveTimePoint(mapped, TimeMapKind::tempo, {})),
        "Removing the initial tempo was accepted");
    require(applyTime(planRemoveTimePoint(mapped, TimeMapKind::tempo, { 5280 })), "Removing a later tempo failed");
    const auto removed = timeEditor.snapshot();
    require(removed.project->tempoMap.size() == 2 && timeEditor.execute({ "undo-time", removed.generation, removed.revision, Undo {} }).accepted
        && timeEditor.snapshot().project->tempoMap == mapped.tempoMap, "Removing a tempo did not round-trip through Undo");

    require(applyTime(planMeterEdit(*timeEditor.snapshot().project, 7, 8, { 3840 })), "7/8 rejected in the second bar");
    const auto irregular = timeEditor.snapshot();
    const auto followingBar = barAt(*irregular.project, { 7200 });
    require(followingBar && followingBar->index == 2 && followingBar->start == Ticks { 7200 }
        && followingBar->length == Ticks { 3360 }, "7/8 bar numbering collapsed");
    const auto& oddMeter = *irregular.project;
    require(gridStep(oddMeter, GridDivision::quarterTriplet) == Ticks { 640 }
        && gridStep(oddMeter, GridDivision::eighthTriplet) == Ticks { 320 }
        && gridStep(oddMeter, GridDivision::sixteenthTriplet) == Ticks { 160 }
        && gridStep(oddMeter, GridDivision::thirtySecondTriplet) == Ticks { 80 }, "Triplet duration differs");
    require(snapTimelineTicks(oddMeter, { 7310 }, GridDivision::eighthTriplet) == Ticks { 7200 }
        && snapTimelineTicks(oddMeter, { 10485 }, GridDivision::quarterTriplet) == Ticks { 10560 },
        "Triplets did not restart at the irregular bar or snap to its next boundary");
    require(snapTimelineTicks(oddMeter, { 7450 }, GridDivision::adaptive, 30) == Ticks { 7200 }
        && snapTimelineTicks(oddMeter, { 7450 }, GridDivision::adaptive, 240) == Ticks { 7440 },
        "Adaptive snapping did not follow zoom in the same bar");
    const auto slowFastBar = barAt(oddMeter, { 3840 });
    require(slowFastBar && timelineGridDivision(oddMeter, *slowFastBar, GridDivision::adaptive, 64) == GridDivision::eighth,
        "Adaptive division must stay legible on the fast side of a mid-bar tempo point");

    require(std::holds_alternative<ValidationIssues>(planMeterEdit(*irregular.project, 5, 4)),
        "Changing the first meter orphaned an existing bar boundary");
    require(std::holds_alternative<Apply>(planMeterEdit(original, 5, 4))
        && std::holds_alternative<Apply>(planMeterEdit(original, 13, 16)), "Custom meter rejected");

    auto unsupported = original;
    unsupported.timeSignatures.front().numerator = 33;
    require(std::holds_alternative<ValidationIssues>(planRender(unsupported, settings)), "Unsupported numerator render accepted");
    unsupported.timeSignatures.front().numerator = 7;
    unsupported.timeSignatures.front().denominator = 32;
    require(std::holds_alternative<ValidationIssues>(planRender(unsupported, settings)), "Unsupported denominator render accepted");

    auto coarse = original;
    coarse.ticksPerQuarter = 961;
    require(std::holds_alternative<ValidationIssues>(planMeterEdit(coarse, 6, 8)),
        "Meter with fractional ticks per beat was accepted");

    model = original; const std::string hash(64, 'a'); model.assets.emplace(hash, AudioAsset { 44100, 2, { 441000 } });
    model.audioClips.emplace("audio", AudioClip { "a", hash, { 1920 }, {}, { 441000 } });
    require(projectEndSeconds(model) == 11, "Audio source rate/tick position lost");

    model.audioClips.emplace("alternate", AudioClip { "a", hash, { 3840 }, { 44100 }, { 88200 } });
    Editor editor(model, "comp-generation");
    const auto edit = [&](TakeEdit change) {
        const auto source = editor.snapshot();
        auto planned = planTakeEdit(*source.project, change);
        require(std::holds_alternative<Apply>(planned), "Valid take edit did not plan");
        const auto result = editor.execute({ "comp-" + std::to_string(source.revision), source.generation, source.revision,
            std::get<Apply>(std::move(planned)) });
        require(result.accepted, "Planned take edit did not apply");
    };
    edit(CreateTakeGroup { "take-group", "audio", { "audio", "alternate" } });
    const auto whole = editor.snapshot().project;
    require(whole->schemaVersion == 4 && whole->audioClips.empty() && projectEndSeconds(*whole) == 11,
        "Grouping did not retain the original whole take or mute its alternative");
    auto tempo = *whole;
    tempo.tempoMap.front().bpm = 75;
    require(projectEndSeconds(tempo) == 11.6, "Changing BPM trimmed an entire selected take");

    edit(ReplaceCompRange { "take-group", { "alternate", { 4320 }, { 5280 } } });
    const auto comp = editor.snapshot().project;
    const auto clips = compileCompClips(*comp);
    require(clips.audio.size() == 3 && clips.audio.at("take-group/comp/1").position == Ticks { 4320 }
        && clips.audio.at("take-group/comp/1").sourceOffset == Samples { 55125 }
        && clips.audio.at("take-group/comp/1").sourceLength == Samples { 22050 },
        "Comp boundaries did not map back to the selected source samples");
    require(std::get<Project>(readProjectJson(std::get<std::string>(writeProjectJson(*comp)))) == *comp, "Comp did not round-trip");
    require(std::holds_alternative<ValidationIssues>(planTakeEdit(*comp,
        ReplaceCompRange { "take-group", { "alternate", { 1920 }, { 2880 } } })), "Out-of-range comp accepted");
    edit(DissolveTakeGroup { "take-group" });
    require(editor.snapshot().project->audioClips == model.audioClips && editor.snapshot().project->takeGroups.empty(),
        "Dissolve lost the original clips");
    auto source = editor.snapshot();
    require(editor.execute({ "undo-comp", source.generation, source.revision, Undo {} }).accepted
        && editor.snapshot().project == comp, "Undo did not restore the complete comp");

}
}
int main()
{
    try { run(); std::cout << checks << " render plan checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
