#include "PluginPreset.h"
#include "FileIO.h"

#include <nlohmann/json.hpp>
#include <picosha2.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace ayotbi::storage {
namespace {

using Json = nlohmann::json;

constexpr std::string_view signature = "AYOTBI-VST3-PRESET 1\n";
constexpr std::size_t maxStateBytes = 64 * 1024 * 1024;
constexpr std::size_t maxMetadataBytes = 4 * 1024 * 1024;

void validate(const CapturedPluginState& preset)
{
    if (preset.format != project::PluginFormat::vst3 || preset.identifier.empty() || preset.bytes.size() > maxStateBytes)
        throw std::invalid_argument("VST3 프리셋의 장치 식별자 또는 상태 크기를 확인해주세요.");

    const bool validParameters = std::ranges::all_of(preset.parameters, [](const auto& parameter) {
        return !parameter.first.empty() && std::isfinite(parameter.second) && parameter.second >= 0 && parameter.second <= 1;
    });
    if (!validParameters) throw std::invalid_argument("VST3 프리셋의 정규화 파라미터가 유효하지 않습니다.");
}

std::string hashState(const std::vector<char>& bytes)
{
    return picosha2::hash256_hex_string(bytes.begin(), bytes.end());
}

}

StoreResult<std::monostate> writePluginPreset(const std::filesystem::path& destination, const CapturedPluginState& preset)
{
    try {
        validate(preset);
        const auto metadata = Json {
            { "identifier", preset.identifier },
            { "parameters", preset.parameters },
            { "length", preset.bytes.size() },
            { "sha256", hashState(preset.bytes) }
        }.dump();
        if (metadata.size() > maxMetadataBytes) return StoreError { "preset_metadata_size", "프리셋 파라미터 정보가 너무 큽니다.", {} };

        std::string content(signature);
        content += std::to_string(metadata.size()) + "\n" + metadata;
        content.append(preset.bytes.begin(), preset.bytes.end());
        const auto path = std::filesystem::absolute(destination);
        detail::atomicWrite(path.parent_path(), path, content);
        return std::monostate {};
    } catch (const std::exception& error) {
        return StoreError { "preset_write", error.what(), {} };
    }
}

StoreResult<CapturedPluginState> readPluginPreset(const std::filesystem::path& source)
{
    try {
        const auto content = detail::readText(source, signature.size() + 16 + maxMetadataBytes + maxStateBytes);
        const std::string_view file(content);
        if (!file.starts_with(signature)) throw std::invalid_argument("Ayotbi VST3 프리셋 서명이 일치하지 않습니다.");

        const auto sizeEnd = file.find('\n', signature.size());
        if (sizeEnd == std::string_view::npos) throw std::invalid_argument("프리셋 헤더가 잘렸습니다.");

        std::size_t metadataBytes = 0;
        const auto begin = file.data() + signature.size();
        const auto end = file.data() + sizeEnd;
        const auto parsed = std::from_chars(begin, end, metadataBytes);
        if (parsed.ec != std::errc {} || parsed.ptr != end || metadataBytes == 0
            || metadataBytes > maxMetadataBytes || metadataBytes > file.size() - sizeEnd - 1)
            throw std::invalid_argument("프리셋 메타데이터 길이가 유효하지 않습니다.");

        const auto metadata = Json::parse(file.substr(sizeEnd + 1, metadataBytes));
        if (!metadata.is_object() || metadata.size() != 4 || !metadata.at("parameters").is_object()
            || !metadata.at("length").is_number_unsigned())
            throw std::invalid_argument("프리셋 메타데이터 형식이 유효하지 않습니다.");

        const auto state = file.substr(sizeEnd + 1 + metadataBytes);
        if (state.size() > maxStateBytes || state.size() != metadata.at("length").get<std::size_t>())
            throw std::invalid_argument("프리셋 상태 길이가 일치하지 않습니다.");

        CapturedPluginState preset;
        preset.identifier = metadata.at("identifier").get<std::string>();
        preset.parameters = metadata.at("parameters").get<std::map<std::string, double>>();
        preset.bytes.assign(state.begin(), state.end());
        if (hashState(preset.bytes) != metadata.at("sha256").get<std::string>())
            throw std::invalid_argument("프리셋 상태 해시가 일치하지 않습니다.");

        validate(preset);
        return preset;
    } catch (const std::exception& error) {
        return StoreError { "preset_read", error.what(), {} };
    }
}

}
