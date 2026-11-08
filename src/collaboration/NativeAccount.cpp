#include "NativeAccount.h"

#include "version/RemoteSync.h"

#include <juce_cryptography/juce_cryptography.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <regex>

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

Json request(const juce::String& origin, const juce::String& path, const juce::String& token, const Json* payload = nullptr)
{
    int status = 0;
    auto url = juce::URL(origin + path);
    const bool post = payload != nullptr;
    const auto body = post ? payload->dump() : std::string();
    const auto headers = juce::String("Accept: application/json\r\n") +
        (token.isNotEmpty() ? "Authorization: Bearer " + token + "\r\n" : juce::String()) +
        (post ? "Content-Type: application/json\r\n" : "");
    if (post)
        url = url.withPOSTData(juce::String(body));

    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withHttpRequestCmd(post ? "POST" : "GET").withExtraHeaders(headers)
        .withConnectionTimeoutMs(8000).withNumRedirectsToFollow(0).withStatusCode(&status);
    auto stream = url.createInputStream(options);
    if (status == 401)
        throw AccountError("session_rejected");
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

juce::String readCode(const juce::String& headers, const juce::String& redirect, const juce::String& state)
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
    if (names.size() != 2 || names.indexOf("code") < 0 || names.indexOf("state") < 0 ||
        values[names.indexOf("state")] != state || !tokenFormat(values[names.indexOf("code")]))
        return {};

    return values[names.indexOf("code")];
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

bool validOrigin(const juce::String& raw)
{
    return version::validRemoteOrigin(raw.toStdString());
}

NativeLogin::NativeLogin(juce::String origin, juce::String invitation)
    : origin_(std::move(origin)), verifier_(secureToken()), state_(secureToken()), invitation_(std::move(invitation))
{
    if (!validOrigin(origin_) || (invitation_.isNotEmpty() && !tokenFormat(invitation_)))
        throw AccountError("invalid_login_settings");
    if (!listener_.createListener(0, "127.0.0.1") || listener_.getBoundPort() <= 0)
        throw AccountError("callback_unavailable");

    redirect_ = "http://127.0.0.1:" + juce::String(listener_.getBoundPort()) + callbackPath;
    const auto hash = juce::SHA256(verifier_.toRawUTF8(), verifier_.getNumBytesAsUTF8()).getRawData();
    challenge_ = base64url(hash.getData(), hash.getSize());
}

juce::URL NativeLogin::browserUrl() const
{
    auto url = juce::URL(origin_ + "/v1/native/authorize").withParameter("redirect_uri", redirect_)
        .withParameter("state", state_).withParameter("code_challenge", challenge_)
        .withParameter("code_challenge_method", "S256");
    return invitation_.isEmpty() ? url : url.withParameter("invite", invitation_);
}

RemoteAccount NativeLogin::finish(const std::atomic_bool& cancelled)
{
    const auto deadline = Clock::now() + loginLifetime;
    juce::String code;
    while (!cancelled && Clock::now() < deadline) {
        const auto ready = listener_.waitUntilReady(true, 100);
        if (ready == 0) continue;
        if (ready < 0) throw AccountError("callback_unavailable");

        const std::unique_ptr<juce::StreamingSocket> connection(listener_.waitForNextConnection());
        if (!connection) throw AccountError("callback_unavailable");

        code = readCode(readHeaders(*connection, cancelled), redirect_, state_);
        respondToBrowser(*connection, code.isNotEmpty());
        if (code.isNotEmpty()) break;
    }

    listener_.close();
    if (cancelled) throw AccountError("login_cancelled");
    if (code.isEmpty()) throw AccountError("login_expired");

    const Json exchange { { "code", code.toStdString() }, { "redirect_uri", redirect_.toStdString() },
        { "code_verifier", verifier_.toStdString() } };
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

}
