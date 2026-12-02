#pragma once

#include <juce_core/juce_core.h>
#include <nlohmann/json_fwd.hpp>

#include <atomic>
#include <memory>
#include <stdexcept>
#include <vector>

namespace ayotbi::collaboration {

struct AccountError final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct RemoteProject {
    juce::String id, title, role;
};

struct RemoteAccount {
    juce::String email;
    std::vector<RemoteProject> projects;
};

struct ReviewSummary {
    juce::String id, title, state, branch, base, head;
};

[[nodiscard]] std::vector<ReviewSummary> readReviewSummaries(const juce::String& origin, const juce::String& projectId);

class NativeLogin final {
public:
    NativeLogin(juce::String origin, juce::String invitation);
    [[nodiscard]] juce::URL browserUrl() const;
    [[nodiscard]] RemoteAccount finish(const std::atomic_bool& cancelled);

private:
    juce::String origin_, redirect_, verifier_, state_, challenge_, invitation_;
    juce::StreamingSocket listener_;
};

[[nodiscard]] juce::String configuredOrigin();
[[nodiscard]] bool validOrigin(const juce::String&);
[[nodiscard]] juce::String readCredential(const juce::String& origin);
void writeCredential(const juce::String& origin, const juce::String& token);
void eraseCredential(const juce::String& origin);

[[nodiscard]] RemoteAccount readAccount(const juce::String& origin);
void revokeAccount(const juce::String& origin);
[[nodiscard]] juce::String draftCommitMessage(const nlohmann::json& changes);

#if JUCE_MAC
struct PublishItem {
    juce::String id, title;
};

struct PublishRenderRequest {
    juce::String origin, project, item, title, commit, review, retry;
    juce::File folder;
};

[[nodiscard]] std::vector<PublishItem> readPublishItems(const juce::String& origin, const juce::String& project,
    const std::atomic_bool& cancelled);
[[nodiscard]] juce::String publishRender(const PublishRenderRequest&, const std::atomic_bool& cancelled, std::atomic_int& progress);
#endif

}
