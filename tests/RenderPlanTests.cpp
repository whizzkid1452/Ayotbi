#include "project/RenderPlan.h"
#include "project/RoutingEdit.h"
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
    auto isolated = isolateRenderTrack(model, "a");
    require(isolated.tracks.at("a").solo && !isolated.tracks.at("b").solo && !isolated.tracks.at("bus").solo, "Stem retained unrelated solo");
    require(model == original && isolated.routes == model.routes, "Stem changed source/routing");
    require(routingAudibility(isolated).tracks.contains("a") && routingAudibility(isolated).tracks.contains("bus") && !routingAudibility(isolated).tracks.contains("b"), "Stem bus path is wrong");
    const auto bad = [&](RenderSettings value) { require(std::holds_alternative<ValidationIssues>(planRender(model, value)), "Invalid settings accepted"); };
    auto value = settings; value.sampleRateHz = 192000; bad(value); value = settings; value.channels = 0; bad(value);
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
    model.tempoMap.push_back({ "tempo2", { 960 }, 90 }); require(std::holds_alternative<ValidationIssues>(planRender(model, settings)), "Unsupported tempo render accepted");
    model = original; const std::string hash(64, 'a'); model.assets.emplace(hash, AudioAsset { 44100, 2, { 441000 } });
    model.audioClips.emplace("audio", AudioClip { "a", hash, { 1920 }, {}, { 441000 } });
    require(projectEndSeconds(model) == 11, "Audio source rate/tick position lost");
}
}
int main()
{
    try { run(); std::cout << checks << " render plan checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
