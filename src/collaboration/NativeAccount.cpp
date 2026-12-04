#include "NativeAccount.h"

#include "ayotbi/BuildInfo.h"

#include "version/RemoteSync.h"

#include <juce_cryptography/juce_cryptography.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <regex>

#if JUCE_MAC
#include "render/RenderJob.h"
#include <curl/curl.h>
#include <fstream>
#endif

#if JUCE_MAC
#include <Security/Security.h>
#elif JUCE_WINDOWS
#include <windows.h>
#include <bcrypt.h>
#endif

namespace ayotbi::collaboration {
namespace {

using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr auto callbackPath = "/ayotbi/oauth/callback";
constexpr auto replyLimit = 1024 * 1024;
constexpr auto headerLimit = 8192;
constexpr auto loginLifetime = std::chrono::minutes(10);

juce::String base64url(const void* bytes, std::size_t size)
{
    return juce::Base64::toBase64(bytes, size).replaceCharacter('+', '-').replaceCharacter('/', '_').trimCharactersAtEnd("=");
}

juce::String secureToken()
{
    std::array<unsigned char, 32> bytes {};
#if JUCE_MAC
    if (SecRandomCopyBytes(kSecRandomDefault, bytes.size(), bytes.data()) != errSecSuccess)
        throw AccountError("random_unavailable");
#elif JUCE_WINDOWS
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw AccountError("random_unavailable");
#endif
    return base64url(bytes.data(), bytes.size());
}

bool tokenFormat(const juce::String& value)
{
    return value.length() == 43 && value.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
}

Json request(const juce::String& origin, const juce::String& path, const juce::String& token, const Json* payload = nullptr,
    const juce::String& idempotency = {}, int timeoutMs = 8000, int* replyStatus = nullptr)
{
    int status = 0;
    auto url = juce::URL(origin + path);
    const bool post = payload != nullptr;
    const auto body = post ? payload->dump() : std::string();
    const auto headers = juce::String("Accept: application/json\r\n") +
        (token.isNotEmpty() ? "Authorization: Bearer " + token + "\r\n" : juce::String()) +
        (post ? "Content-Type: application/json\r\n" : "") +
        (idempotency.isNotEmpty() ? "Idempotency-Key: " + idempotency + "\r\n" : juce::String());
    if (post)
        url = url.withPOSTData(juce::String(body));

    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withHttpRequestCmd(post ? "POST" : "GET").withExtraHeaders(headers)
        .withConnectionTimeoutMs(timeoutMs).withNumRedirectsToFollow(0).withStatusCode(&status);
    auto stream = url.createInputStream(options);
    if (replyStatus) *replyStatus = status;
    if (status == 401)
        throw AccountError("session_rejected");
    if (status == 410 && post)
        throw AccountError("upload_session_expired");
    if (!stream || status < 200 || status >= 300)
        throw AccountError(status == 0 ? "network_unavailable" : "server_rejected");
    if (status == 204)
        return nullptr;

    juce::MemoryBlock bytes;
    stream->readIntoMemoryBlock(bytes, replyLimit + 1);
    if (bytes.isEmpty() || bytes.getSize() > replyLimit)
        throw AccountError("invalid_response");

    auto json = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (json.is_discarded())
        throw AccountError("invalid_response");

    return json;
}

RemoteAccount readAccountWithToken(const juce::String& origin, const juce::String& token)
{
    if (!tokenFormat(token))
        throw AccountError("no_session");

    const auto identity = request(origin, "/v1/me", token);
    const auto projects = request(origin, "/v1/projects", token);
    try {
        RemoteAccount account { juce::String(identity.at("email").get<std::string>()), {} };
        if (identity.at("kind") != "native" || !projects.is_array())
            throw AccountError("invalid_response");

        for (const auto& item : projects)
            account.projects.push_back({ juce::String(item.at("id").get<std::string>()),
                juce::String(item.at("title").get<std::string>()), juce::String(item.at("role").get<std::string>()) });

        return account;
    } catch (const Json::exception&) {
        throw AccountError("invalid_response");
    }
}

juce::String readHeaders(juce::StreamingSocket& socket, const std::atomic_bool& cancelled)
{
    std::array<char, 1024> buffer {};
    std::string requestBytes;
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    while (!cancelled && Clock::now() < deadline && requestBytes.size() < headerLimit) {
        if (const int ready = socket.waitUntilReady(true, 100); ready <= 0) {
            if (ready < 0) break;
            continue;
        }

        const auto count = socket.read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (count <= 0) break;
        requestBytes.append(buffer.data(), static_cast<std::size_t>(count));
        if (requestBytes.find("\r\n\r\n") != std::string::npos)
            return juce::String::fromUTF8(requestBytes.data(), static_cast<int>(requestBytes.size()));
    }

    return {};
}

juce::String readCode(const juce::String& headers, const juce::String& redirect, const juce::String& state, bool nativeCode)
{
    const auto lines = juce::StringArray::fromLines(headers);
    const auto requestLine = lines[0];
    if (!requestLine.startsWith(juce::String("GET ") + callbackPath + "?") || !requestLine.endsWith(" HTTP/1.1"))
        return {};

    const auto address = redirect.fromFirstOccurrenceOf("://", false, false).upToFirstOccurrenceOf("/", false, false);
    int hosts = 0;
    for (const auto& line : lines) {
        if (line.isEmpty()) break;
        if (!line.startsWithIgnoreCase("Host:")) continue;
        if (line.fromFirstOccurrenceOf(":", false, false).trim() != address) return {};
        ++hosts;
    }
    if (hosts != 1)
        return {};

    const juce::URL url("http://" + address + requestLine.substring(4, requestLine.length() - 9));
    const auto& names = url.getParameterNames();
    const auto& values = url.getParameterValues();
    if (names.indexOf("state") < 0 || values[names.indexOf("state")] != state ||
        std::count(names.begin(), names.end(), "state") != 1) return {};
    if (!nativeCode && names.indexOf("error") >= 0 && names.indexOf("code") < 0)
        throw AccountError("login_cancelled");

    const auto index = names.indexOf("code");
    if (index < 0 || std::count(names.begin(), names.end(), "code") != 1) return {};

    const auto code = values[index];
    if (nativeCode && (names.size() != 2 || !tokenFormat(code))) return {};
    return code;
}

void respondToBrowser(juce::StreamingSocket& socket, bool accepted)
{
    const auto body = juce::String::fromUTF8(accepted ? "요청을 받았습니다. Ayotbi로 돌아가 로그인 결과를 확인하세요." : "유효하지 않은 로그인 요청입니다.");
    const auto status = accepted ? "200 OK" : "400 Bad Request";
    const auto response = juce::String("HTTP/1.1 ") + status +
        "\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
        "Connection: close\r\nContent-Length: " + juce::String(body.getNumBytesAsUTF8()) + "\r\n\r\n" + body;
    if (socket.waitUntilReady(false, 100) == 1)
        (void) socket.write(response.toRawUTF8(), static_cast<int>(response.getNumBytesAsUTF8()));
}

}

juce::String configuredOrigin()
{
    return juce::SystemStats::getEnvironmentVariable("AYOTBI_COLLABORATION_ORIGIN",
        juce::String(build::collaborationOrigin.data())).trim();
}

bool validOrigin(const juce::String& raw)
{
    return version::validRemoteOrigin(raw.toStdString());
}

juce::String draftCommitMessage(const Json& changes)
{
    const auto origin = configuredOrigin();
    if (!validOrigin(origin)) throw AccountError("assistant_unconfigured");

    const auto token = readCredential(origin);
    if (!tokenFormat(token)) throw AccountError("no_session");

    int status = 0;
    try {
        // Allow the model to finish within its own deadline before the client gives up.
        constexpr int assistantTimeoutMs = 50000;
        const auto reply = request(origin, "/v1/assistant/commit-message", token, &changes, {}, assistantTimeoutMs, &status);
        const auto& value = reply.at("message").get_ref<const std::string&>();
        if (value.size() > 72 * 4 || value.find('\0') != std::string::npos)
            throw AccountError("invalid_response");

        const auto message = juce::String::fromUTF8(value.data(), static_cast<int>(value.size())).trim();
        if (message.isEmpty() || message.length() > 72 || message.containsAnyOf("\r\n"))
            throw AccountError("invalid_response");

        return message;
    } catch (const AccountError&) {
        if (status == 403) throw AccountError("session_rejected");
        if (status == 404 || status == 503) throw AccountError("assistant_unavailable");
        if (status == 429) throw AccountError("assistant_daily_limit");
        throw;
    } catch (const Json::exception&) {
        throw AccountError("invalid_response");
    }
}

LoopbackOAuth::LoopbackOAuth() : verifier_(secureToken()), state_(secureToken())
{
    if (!listener_.createListener(0, "127.0.0.1") || listener_.getBoundPort() <= 0)
        throw AccountError("callback_unavailable");

    redirect_ = "http://127.0.0.1:" + juce::String(listener_.getBoundPort()) + callbackPath;
    const auto hash = juce::SHA256(verifier_.toRawUTF8(), verifier_.getNumBytesAsUTF8()).getRawData();
    challenge_ = base64url(hash.getData(), hash.getSize());
}

juce::URL LoopbackOAuth::addProof(juce::URL url) const
{
    return url.withParameter("redirect_uri", redirect_).withParameter("state", state_)
        .withParameter("code_challenge", challenge_).withParameter("code_challenge_method", "S256");
}

juce::String LoopbackOAuth::waitForCode(const std::atomic_bool& cancelled, bool nativeCode)
{
    const auto deadline = Clock::now() + loginLifetime;
    while (!cancelled && Clock::now() < deadline) {
        const auto ready = listener_.waitUntilReady(true, 100);
        if (ready == 0) continue;
        if (ready < 0) throw AccountError("callback_unavailable");

        const std::unique_ptr<juce::StreamingSocket> connection(listener_.waitForNextConnection());
        if (!connection) throw AccountError("callback_unavailable");

        juce::String code;
        try {
            code = readCode(readHeaders(*connection, cancelled), redirect_, state_, nativeCode);
        } catch (const AccountError&) {
            respondToBrowser(*connection, false);
            throw;
        }
        respondToBrowser(*connection, code.isNotEmpty());
        if (code.isNotEmpty()) {
            listener_.close();
            return code;
        }
    }

    listener_.close();
    throw AccountError(cancelled ? "login_cancelled" : "login_expired");
}

NativeLogin::NativeLogin(juce::String origin, juce::String invitation)
    : origin_(std::move(origin)), invitation_(std::move(invitation))
{
    if (!validOrigin(origin_) || (invitation_.isNotEmpty() && !tokenFormat(invitation_)))
        throw AccountError("invalid_login_settings");
}

juce::URL NativeLogin::browserUrl() const
{
    auto url = oauth_.addProof(juce::URL(origin_ + "/v1/native/authorize"));
    return invitation_.isEmpty() ? url : url.withParameter("invite", invitation_);
}

RemoteAccount NativeLogin::finish(const std::atomic_bool& cancelled)
{
    const auto code = oauth_.waitForCode(cancelled, true);
    const Json exchange { { "code", code.toStdString() }, { "redirect_uri", oauth_.redirect().toStdString() },
        { "code_verifier", oauth_.verifier().toStdString() } };
    const auto response = request(origin_, "/v1/native/token", {}, &exchange);
    juce::String token;
    try {
        if (response.at("token_type") != "Bearer") throw AccountError("invalid_response");
        token = juce::String(response.at("access_token").get<std::string>());
    } catch (const Json::exception&) {
        throw AccountError("invalid_response");
    }

    const Json empty = Json::object();
    try {
        auto account = readAccountWithToken(origin_, token);
        if (cancelled) throw AccountError("login_cancelled");
        writeCredential(origin_, token);
        return account;
    } catch (...) {
        try { (void) request(origin_, "/v1/auth/logout", token, &empty); }
        catch (...) { /* The token is not stored and expires on the server. */ }
        throw;
    }
}

RemoteAccount readAccount(const juce::String& origin)
{
    if (!validOrigin(origin)) throw AccountError("invalid_login_settings");

    try {
        return readAccountWithToken(origin, readCredential(origin));
    } catch (const AccountError& error) {
        if (std::string_view(error.what()) == "session_rejected")
            eraseCredential(origin);
        throw;
    }
}

std::vector<ReviewSummary> readReviewSummaries(const juce::String& origin, const juce::String& projectId)
{
    static const std::regex uuid(R"(^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$)");
    if (!validOrigin(origin) || !std::regex_match(projectId.toStdString(), uuid))
        throw AccountError("invalid_login_settings");

    const auto token = readCredential(origin);
    if (!tokenFormat(token)) throw AccountError("no_session");
    const auto json = request(origin, "/v1/projects/" + projectId + "/reviews", token);
    if (!json.is_array()) throw AccountError("invalid_response");

    std::vector<ReviewSummary> summaries;
    try {
        for (const auto& item : json) {
            const auto id = item.at("id").get<std::string>();
            if (!std::regex_match(id, uuid)) throw AccountError("invalid_response");
            summaries.push_back({ juce::String(id), juce::String(item.at("title").get<std::string>()),
                juce::String(item.at("state").get<std::string>()), juce::String(item.at("source_ref").get<std::string>()),
                juce::String(item.at("base_oid").get<std::string>()), juce::String(item.at("head_oid").get<std::string>()) });
        }
    } catch (const Json::exception&) {
        throw AccountError("invalid_response");
    }

    return summaries;
}

void revokeAccount(const juce::String& origin)
{
    if (!validOrigin(origin)) throw AccountError("invalid_login_settings");

    const auto token = readCredential(origin);
    if (tokenFormat(token)) {
        const Json empty = Json::object();
        try {
            (void) request(origin, "/v1/auth/logout", token, &empty);
        } catch (const AccountError& error) {
            if (std::string_view(error.what()) != "session_rejected") throw;
        }
    }

    eraseCredential(origin);
}

#if JUCE_MAC
namespace {

bool publishUuid(const juce::String& value)
{
    static const std::regex uuid(R"(^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$)");
    return std::regex_match(value.toStdString(), uuid);
}

juce::String publishId(const juce::String& key)
{
    auto hash = juce::SHA256(key.toRawUTF8(), static_cast<std::size_t>(key.getNumBytesAsUTF8())).toHexString();
    return hash.substring(0, 8) + "-" + hash.substring(8, 12) + "-5" + hash.substring(13, 16)
        + "-a" + hash.substring(17, 20) + "-" + hash.substring(20, 32);
}

struct UploadTransfer {
    std::ifstream file;
    const std::atomic_bool& cancelled;
    std::atomic_int& progress;
};

std::size_t readUpload(char* output, std::size_t size, std::size_t count, void* context)
{
    auto& transfer = *static_cast<UploadTransfer*>(context);
    if (transfer.cancelled.load())
        return CURL_READFUNC_ABORT;

    const auto capacity = size * count;
    const auto read = transfer.file.read(output, static_cast<std::streamsize>(capacity)).gcount();
    return transfer.file.bad() ? CURL_READFUNC_ABORT : static_cast<std::size_t>(read);
}

int reportUpload(void* context, curl_off_t, curl_off_t, curl_off_t total, curl_off_t sent)
{
    auto& transfer = *static_cast<UploadTransfer*>(context);
    if (total > 0)
        transfer.progress.store(static_cast<int>(100 * sent / total));
    return transfer.cancelled.load() ? 1 : 0;
}

void putRenderFile(const Json& upload, const juce::File& file, const std::atomic_bool& cancelled, std::atomic_int& progress)
{
    const auto signedUrl = upload.at("url").get<std::string>();
    const juce::URL target { juce::String(signedUrl) };
    const auto base = target.getScheme() + "://" + target.getDomain()
        + (target.getPort() > 0 ? ":" + juce::String(target.getPort()) : juce::String());
    if (!validOrigin(base) || signedUrl.find_first_of("\r\n") != std::string::npos)
        throw AccountError("invalid_upload_destination");

    UploadTransfer transfer { std::ifstream(file.getFullPathName().toStdString(), std::ios::binary), cancelled, progress };
    if (!transfer.file)
        throw AccountError("render_read_failed");

    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK)
        throw AccountError("network_unavailable");
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> client(curl_easy_init(), curl_easy_cleanup);
    if (!client)
        throw AccountError("network_unavailable");

    const auto& signedHeaders = upload.at("headers");
    if (!signedHeaders.is_object())
        throw AccountError("invalid_response");
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
    for (const auto& [name, values] : signedHeaders.items()) {
        if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != std::string::npos
            || !values.is_array())
            throw AccountError("invalid_response");
        for (const auto& entry : values) {
            const auto value = entry.get<std::string>();
            if (value.find_first_of("\r\n") != std::string::npos)
                throw AccountError("invalid_response");
            auto* appended = curl_slist_append(headers.get(), (name + ": " + value).c_str());
            if (!appended)
                throw AccountError("network_unavailable");
            headers.release();
            headers.reset(appended);
        }
    }

    auto* handle = client.get();
    curl_easy_setopt(handle, CURLOPT_URL, signedUrl.c_str());
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 900L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_UPLOAD, 1L);
    curl_easy_setopt(handle, CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(file.getSize()));
    curl_easy_setopt(handle, CURLOPT_READFUNCTION, &readUpload);
    curl_easy_setopt(handle, CURLOPT_READDATA, &transfer);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, &reportUpload);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &transfer);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, +[](char*, std::size_t size, std::size_t count, void*) { return size * count; });

    const auto result = curl_easy_perform(handle);
    long status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    if (cancelled.load())
        throw AccountError("publish_cancelled");
    if (result != CURLE_OK || status < 200 || status >= 300)
        throw AccountError("render_transfer_failed");
}

}

std::vector<PublishItem> readPublishItems(const juce::String& origin, const juce::String& project, const std::atomic_bool& cancelled)
{
    if (!validOrigin(origin) || !publishUuid(project))
        throw AccountError("invalid_login_settings");

    const auto token = readCredential(origin);
    if (!tokenFormat(token))
        throw AccountError("no_session");

    const auto path = "/v1/projects/" + project + "/media?archived=false";
    std::vector<PublishItem> items;
    juce::String cursor;
    while (!cancelled.load()) {
        const auto page = request(origin, path + (cursor.isEmpty() ? juce::String() : "&before=" + cursor), token);
        if (!page.is_array())
            throw AccountError("invalid_response");
        for (const auto& item : page) {
            const juce::String id(item.at("id").get<std::string>());
            if (!publishUuid(id) || id == cursor)
                throw AccountError("invalid_response");
            items.push_back({ id, juce::String(item.at("title").get<std::string>()) });
        }
        if (page.size() < 100)
            return items;
        cursor = items.back().id;
    }
    throw AccountError("publish_cancelled");
}

juce::String publishRender(const PublishRenderRequest& input, const std::atomic_bool& cancelled, std::atomic_int& progress)
{
    if (!validOrigin(input.origin) || !publishUuid(input.project)
        || (input.item.isNotEmpty() && !publishUuid(input.item)))
        throw AccountError("invalid_login_settings");

    const auto token = readCredential(input.origin);
    if (!tokenFormat(token))
        throw AccountError("no_session");

    const auto verified = render::verifyPackage(input.folder, [&cancelled] { return cancelled.load(); });
    if (cancelled.load())
        throw AccountError("publish_cancelled");

    if (!verified.plan.settings.includeMix || verified.plan.settings.mixingStems)
        throw AccountError("invalid_publish_audio");

    const auto file = verified.listeningFile();
    const auto& audioHash = verified.listeningHash;
    if (!file.hasFileExtension("wav") || !file.existsAsFile() || file.getSize() <= 0 || file.getSize() > 500000000)
        throw AccountError("invalid_publish_audio");

    const auto snapshot = verified.sourceDocumentHash.value_or(verified.sourceHash);
    const auto path = "/v1/projects/" + input.project;
    const auto renderKey = snapshot + ":" + audioHash;
    auto item = input.item;
    if (item.isEmpty()) {
        const auto title = input.title.trim();
        if (title.isEmpty())
            throw AccountError("missing_publish_title");
        item = publishId(input.project + ":" + juce::String(renderKey) + ":" + title);
        const Json itemPayload { { "id", item.toStdString() }, { "title", title.toStdString() } };
        static_cast<void>(request(input.origin, path + "/media", token, &itemPayload));
    }

    if (cancelled.load())
        throw AccountError("publish_cancelled");
    const auto uploadId = publishId(item + ":" + juce::String(renderKey) + ":" + input.commit
        + ":" + input.review + ":" + input.retry);
    Json source { { "snapshot_id", snapshot }, { "audio_sha256", audioHash },
        { "settings", render::settingsJson(verified.plan.settings) } };
    if (input.commit.isNotEmpty())
        source["commit_oid"] = input.commit.toStdString();
    if (input.review.isNotEmpty())
        source["review_id"] = input.review.toStdString();
    const Json payload { { "request_id", uploadId.toStdString() }, { "filename", file.getFileName().toStdString() },
        { "bytes", file.getSize() }, { "source", std::move(source) } };

    const auto upload = request(input.origin, path + "/media/" + item + "/uploads", token, &payload);
    const juce::String id(upload.at("id").get<std::string>());
    if (id != uploadId)
        throw AccountError("invalid_response");

    if (!upload.contains("version_id")) {
        putRenderFile(upload, file, cancelled, progress);
        progress.store(101);
        const auto completion = Json::object();
        const auto registered = request(input.origin, path + "/uploads/" + id + "/complete", token, &completion, id);
        if (registered.at("id") != id.toStdString())
            throw AccountError("invalid_response");
    }

    return input.origin + "/projects/" + input.project + "/media/" + item + "/versions/" + id;
}
#endif

}
