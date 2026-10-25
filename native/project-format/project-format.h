#pragma once
#include "../project-package/project-package.h"
#include <functional>
#include <map>
namespace ayotbi {
// inspect prepares/destroys a worker proxy on the message thread. resolve scans
// child processes on the file worker. Paths never enter the portable document.
struct ProjectPluginAccess {
  std::function<juce::var(const juce::String &, const juce::String &, juce::String &)> inspect;
  std::function<juce::String(const juce::var &, juce::String &)> resolve;
};
class ProjectFormatV2 {
public:
  static juce::Result write(const juce::File &, const juce::File &activeDirectory,
                            const juce::var &nativeDocument, const ProjectPluginAccess &,
                            const std::atomic<bool> * = nullptr);
  static juce::Result prepare(const juce::File &, const juce::File &parent,
                              PreparedProjectPackage &, const ProjectPluginAccess &,
                              const std::atomic<bool> * = nullptr);
  static bool validAssetMetadata(const juce::var &);
  static juce::var defaultAssetMetadata();
};
ProjectPluginAccess nativeProjectPluginAccess(std::shared_ptr<std::atomic<bool>> cancelled = {});
} // namespace ayotbi
