#include "SpliceClient.h"

#include "collaboration/NativeAccount.h"

#include <array>
#include <nlohmann/json.hpp>

namespace ayotbi::splice {
namespace {

using Json = nlohmann::json;
using collaboration::CredentialService;

constexpr auto issuer = "https://mcp.splice.com";
constexpr auto endpoint = "https://mcp.splice.com/mcp";
constexpr auto scope = "openid profile email offline_access";
constexpr auto protocol = "2025-03-26";
constexpr int timeoutMs = 20000;
constexpr int responseLimit = 4 * 1024 * 1024;
constexpr int audioLimit = 100 * 1024 * 1024;

struct Response {
    Json body;
    juce::StringPairArray headers;
    int status = 0;
};

juce::String stringField(const Json& object, const char* key)
{
    const auto field = object.find(key);
    return field != object.end() && field->is_string() ? juce::String(field->get_ref<const std::string&>()) : juce::String();
}

juce::String header(const juce::StringPairArray& headers, const char* key)
{
    for (int index = 0; index < headers.size(); ++index)
        if (headers.getAllKeys()[index].equalsIgnoreCase(key)) return headers.getAllValues()[index];
    return {};
}

Json parseEventStream(juce::InputStream& stream, int requestId)
{
    juce::String data;
    int bytes = 0;
    while (!stream.isExhausted() && bytes < responseLimit) {
        const auto line = stream.readNextLine();
        bytes += static_cast<int>(line.getNumBytesAsUTF8()) + 1;
        if (line.startsWith("data:")) {
            if (data.isNotEmpty()) data += "\n";
            data += line.substring(5).trimStart();
            continue;
        }
        if (line.isNotEmpty() || data.isEmpty()) continue;

        auto message = Json::parse(data.toStdString(), nullptr, false);
        if (message.is_object() && message.contains("id") && message["id"] == requestId) return message;
        data.clear();
    }
    throw Error("invalid_response");
}

Response post(const juce::String& url, const juce::String& body, const juce::String& extra,
    const juce::String& contentType = "application/json", int requestId = 0)
{
    Response response;
    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withHttpRequestCmd("POST").withConnectionTimeoutMs(timeoutMs).withNumRedirectsToFollow(0)
        .withStatusCode(&response.status).withResponseHeaders(&response.headers)
        .withExtraHeaders("User-Agent: Ayotbi/1\r\nAccept: application/json, text/event-stream\r\nContent-Type: " + contentType + "\r\n" + extra);
    auto stream = juce::URL(url).withPOSTData(body).createInputStream(options);
    if (response.status == 401) return response;
    if (!stream || response.status < 200 || response.status >= 300)
        throw Error(response.status == 0 ? "network_unavailable" : "server_rejected");
    if (response.status == 202 || response.status == 204) return response;

    if (header(response.headers, "Content-Type").startsWithIgnoreCase("text/event-stream")) {
        response.body = parseEventStream(*stream, requestId);
        return response;
    }

    juce::MemoryBlock bytes;
    stream->readIntoMemoryBlock(bytes, responseLimit + 1);
    if (bytes.isEmpty() || bytes.getSize() > responseLimit) throw Error("invalid_response");

    response.body = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (!response.body.is_object()) throw Error("invalid_response");
    return response;
}

juce::String formBody(const std::initializer_list<std::pair<juce::String, juce::String>>& fields)
{
    juce::StringArray encoded;
    for (const auto& [key, value] : fields)
        encoded.add(key + "=" + juce::URL::addEscapeChars(value, true));
    return encoded.joinIntoString("&");
}

std::int64_t nowSeconds()
{
    return juce::Time::currentTimeMillis() / 1000;
}

Json credentials()
{
    const auto saved = collaboration::readCredential(issuer, CredentialService::splice);
    if (saved.isEmpty()) throw Error("not_connected");

    auto value = Json::parse(saved.toStdString(), nullptr, false);
    if (!value.is_object() || stringField(value, "client_id").isEmpty() || stringField(value, "access_token").isEmpty())
        throw Error("not_connected");
    return value;
}

Json saveToken(const Json& body, const juce::String& client, const juce::String& existingRefresh = {})
{
    const auto access = stringField(body, "access_token");
    if (access.isEmpty() || access.containsAnyOf("\r\n") || !stringField(body, "token_type").equalsIgnoreCase("Bearer"))
        throw Error("invalid_response");

    const auto refresh = stringField(body, "refresh_token");
    const auto expires = body.find("expires_in");
    const auto lifetime = expires != body.end() && expires->is_number_integer() ? expires->get<std::int64_t>() : 0;
    const Json value {
        { "client_id", client.toStdString() }, { "access_token", access.toStdString() },
        { "refresh_token", (refresh.isEmpty() ? existingRefresh : refresh).toStdString() },
        { "expires_at", lifetime > 0 && lifetime <= 31536000 ? nowSeconds() + lifetime : 0 }
    };
    collaboration::writeCredential(issuer, juce::String(value.dump()), CredentialService::splice);
    return value;
}

Json refreshToken(const Json& saved)
{
    const auto refresh = stringField(saved, "refresh_token");
    const auto client = stringField(saved, "client_id");
    if (refresh.isEmpty()) throw Error("session_expired");

    Response response;
    try {
        response = post(juce::String(issuer) + "/oauth/token", formBody({ { "grant_type", "refresh_token" },
            { "client_id", client }, { "refresh_token", refresh }, { "resource", endpoint } }), {}, "application/x-www-form-urlencoded");
    } catch (const Error& error) {
        if (std::string_view(error.what()) == "server_rejected") throw Error("session_expired");
        throw;
    }
    if (response.status == 401) throw Error("session_expired");
    return saveToken(response.body, client, refresh);
}

class McpSession final {
public:
    McpSession()
    {
        auto saved = credentials();
        const auto expiration = saved.value("expires_at", std::int64_t {});
        if (expiration > 0 && expiration <= nowSeconds() + 30) saved = refreshToken(saved);

        token_ = stringField(saved, "access_token");
        auto response = initialize();
        if (response.status == 401) {
            token_ = stringField(refreshToken(saved), "access_token");
            response = initialize();
        }
        if (response.status == 401) throw Error("session_expired");

        protocol_ = stringField(result(response), "protocolVersion");
        session_ = header(response.headers, "Mcp-Session-Id");
        if (protocol_.isEmpty() || protocol_.containsAnyOf("\r\n") || session_.containsAnyOf("\r\n"))
            throw Error("invalid_response");

        const auto initialized = send("notifications/initialized", Json::object(), false);
        if (initialized.status == 401) throw Error("session_expired");
    }

    juce::String call(const char* name, const Json& arguments)
    {
        const auto value = result(send("tools/call", Json { { "name", name }, { "arguments", arguments } }));
        const auto content = value.find("content");
        if (content == value.end() || !content->is_array()) throw Error("invalid_response");

        juce::StringArray text;
        for (const auto& block : *content)
            if (stringField(block, "type") == "text") text.add(stringField(block, "text"));

        const auto payload = text.joinIntoString("\n").trim();
        if (const auto error = value.find("isError"); error != value.end() && *error == true)
            throw Error(payload.containsIgnoreCase("subscription") || payload.containsIgnoreCase("plan") ? "subscription_required"
                : payload.containsIgnoreCase("credit") ? "credits_unavailable" : "tool_rejected");
        if (payload.isEmpty()) throw Error("invalid_response");

        return payload;
    }

private:
    Response initialize()
    {
        return send("initialize", Json { { "protocolVersion", protocol }, { "capabilities", Json::object() },
            { "clientInfo", { { "name", "Ayotbi" }, { "version", "1.0" } } } });
    }

    Response send(const char* method, const Json& params, bool reply = true)
    {
        auto extra = "Authorization: Bearer " + token_ + "\r\n";
        if (protocol_.isNotEmpty()) extra += "MCP-Protocol-Version: " + protocol_ + "\r\n";
        if (session_.isNotEmpty()) extra += "Mcp-Session-Id: " + session_ + "\r\n";

        Json message { { "jsonrpc", "2.0" }, { "method", method }, { "params", params } };
        const auto id = reply ? ++nextId_ : 0;
        if (reply) message["id"] = id;
        auto response = post(endpoint, juce::String(message.dump()), extra, "application/json", id);
        if (reply && response.status != 401 &&
            (!response.body.contains("id") || response.body["id"] != id)) throw Error("invalid_response");
        return response;
    }

    Json result(const Response& response) const
    {
        if (response.status == 401) throw Error("session_expired");
        if (response.body.contains("error")) throw Error("tool_rejected");
        const auto field = response.body.find("result");
        if (field == response.body.end() || !field->is_object()) throw Error("invalid_response");
        return *field;
    }

    juce::String token_, protocol_, session_;
    int nextId_ = 0;
};

bool httpsHost(const juce::String& address, const juce::String& domain)
{
    if (!address.startsWith("https://")) return false;

    const auto authority = address.substring(8).upToFirstOccurrenceOf("/", false, false);
    if (authority.containsAnyOf("@\\?#% \r\n\t")) return false;

    return authority == domain || authority.endsWith("." + domain);
}

bool assetUrl(const juce::String& url)
{
    const auto host = juce::URL::createWithoutParsing(url).getDomain();
    return url.startsWith("https://spliceproduction.s3.us-west-1.amazonaws.com/")
        && host == "spliceproduction.s3.us-west-1.amazonaws.com";
}

bool validAssetId(const juce::String& id)
{
    if (id.length() != 36 || id[8] != '-' || id[13] != '-' || id[18] != '-' || id[23] != '-') return false;

    const auto raw = id.removeCharacters("-");
    return raw.length() == 32 && raw.containsOnly("0123456789abcdefABCDEF");
}

juce::String readField(const juce::StringArray& lines, const juce::String& label)
{
    for (const auto& line : lines)
        if (line.startsWith(label)) return line.substring(label.length()).trim();
    return {};
}

std::vector<Sample> readSamples(const juce::String& text)
{
    const auto lines = juce::StringArray::fromLines(text);
    if (lines.contains("No results found.")) return {};

    std::vector<Sample> samples;
    for (int index = 0; index < lines.size(); ++index) {
        if (!lines[index].startsWith("### ")) continue;

        const auto title = lines[index].substring(4);
        const auto separator = title.indexOf(". ");
        if (separator <= 0 || !title.substring(0, separator).containsOnly("0123456789")) continue;

        juce::StringArray fields;
        while (index + 1 < lines.size() && !lines[index + 1].startsWith("### "))
            fields.add(lines[++index]);

        Sample sample { readField(fields, "**Asset UUID:**"), title.substring(separator + 2).trim(), {}, readField(fields, "**Link:**") };
        if (!validAssetId(sample.id) || sample.name.isEmpty()) throw Error("invalid_response");

        if (!fields.isEmpty() && !fields[0].startsWith("**")) sample.details = fields[0].trim();
        if (!isSplicePage(sample.pageUrl)) sample.pageUrl.clear();
        samples.push_back(std::move(sample));
    }

    if (samples.empty()) throw Error("invalid_response");
    return samples;
}

juce::File mediaFile(const juce::String& url, const Sample& sample)
{
    if (!assetUrl(url) || url.containsAnyOf("@\r\n\t ")) throw Error("invalid_audio_url");

    int status = 0;
    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withConnectionTimeoutMs(timeoutMs).withNumRedirectsToFollow(0).withStatusCode(&status);
    auto stream = juce::URL::createWithoutParsing(url).createInputStream(options);
    if (status != 200 || !stream) throw Error("audio_unavailable");

    const auto directory = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Ayotbi/Splice Samples").getChildFile(sample.id);
    if (directory.createDirectory().failed()) throw Error("audio_storage_unavailable");

    auto name = juce::File::createLegalFileName(sample.name).substring(0, 100);
    auto extension = sample.name.fromLastOccurrenceOf(".", true, false).toLowerCase();
    const juce::StringArray audioExtensions { ".wav", ".aiff", ".aif", ".mp3", ".flac", ".ogg", ".m4a" };
    if (!audioExtensions.contains(extension)) extension = ".wav";
    if (name.endsWithIgnoreCase(extension)) name = name.dropLastCharacters(extension.length());
    if (name.isEmpty()) name = "Splice";

    const auto destination = directory.getChildFile(name + extension);
    juce::TemporaryFile temporary(destination);
    auto output = temporary.getFile().createOutputStream();
    if (!output) throw Error("audio_storage_unavailable");

    std::array<char, 32768> buffer;
    int total = 0;
    while (!stream->isExhausted()) {
        const auto count = stream->read(buffer.data(), static_cast<int>(buffer.size()));
        if (count <= 0) break;

        total += count;
        if (total > audioLimit || !output->write(buffer.data(), static_cast<std::size_t>(count)))
            throw Error("audio_storage_unavailable");
    }
    const auto length = stream->getTotalLength();
    if (total == 0 || (length >= 0 && total != length)) throw Error("audio_unavailable");

    output->flush();
    if (output->getStatus().failed()) throw Error("audio_storage_unavailable");

    output.reset();
    if (!temporary.overwriteTargetFileWithTemporary()) throw Error("audio_storage_unavailable");
    return destination;
}

}

bool hasAccount()
{
    return collaboration::readCredential(issuer, CredentialService::splice).isNotEmpty();
}

void connect(const std::atomic_bool& cancelled, const std::function<void(juce::URL)>& authorize)
{
    collaboration::LoopbackOAuth loopback;
    const Json registration { { "client_name", "Ayotbi" }, { "redirect_uris", { loopback.redirect().toStdString() } },
        { "grant_types", { "authorization_code", "refresh_token" } }, { "response_types", { "code" } },
        { "token_endpoint_auth_method", "none" } };
    const auto registered = post(juce::String(issuer) + "/oauth/register", juce::String(registration.dump()), {});
    const auto client = stringField(registered.body, "client_id");
    if (client.isEmpty()) throw Error("invalid_response");
    if (cancelled) throw Error("login_cancelled");

    authorize(loopback.addProof(juce::URL(juce::String(issuer) + "/oauth/authorize")
        .withParameter("response_type", "code").withParameter("client_id", client)
        .withParameter("scope", scope).withParameter("resource", endpoint)));
    const auto code = loopback.waitForCode(cancelled);
    const auto response = post(juce::String(issuer) + "/oauth/token", formBody({ { "grant_type", "authorization_code" },
        { "client_id", client }, { "redirect_uri", loopback.redirect() }, { "code", code },
        { "code_verifier", loopback.verifier() }, { "resource", endpoint } }), {}, "application/x-www-form-urlencoded");
    if (cancelled) throw Error("login_cancelled");
    if (response.status == 401) throw Error("session_expired");

    (void) saveToken(response.body, client);
}

void disconnect()
{
    collaboration::eraseCredential(issuer, CredentialService::splice);
}

bool isSplicePage(const juce::String& url)
{
    return httpsHost(url, "splice.com");
}

std::vector<Sample> search(const juce::String& query)
{
    return readSamples(McpSession().call("describe_a_sound", { { "query", query.toStdString() } }));
}

std::vector<Sample> similar(const Sample& sample)
{
    if (!validAssetId(sample.id)) throw Error("invalid_response");

    return readSamples(McpSession().call("find_similar_sounds", { { "asset_uuid", sample.id.toStdString() } }));
}

juce::File download(const Sample& sample)
{
    if (!validAssetId(sample.id)) throw Error("invalid_response");

    const auto result = juce::StringArray::fromLines(McpSession().call("download_asset", { { "asset_uuid", sample.id.toStdString() } }));
    if (readField(result, "**Asset UUID:**") != sample.id || readField(result, "**Asset Type:**") != "sample")
        throw Error("invalid_response");

    return mediaFile(readField(result, "**Download URL:**"), sample);
}

}
