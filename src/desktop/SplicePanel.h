#pragma once

#include "DesktopController.h"
#include "splice/SpliceClient.h"

#include <map>

namespace ayotbi::desktop {

class SplicePanel final : public juce::Component, private juce::ListBoxModel {
public:
    explicit SplicePanel(DesktopController&);
    ~SplicePanel() override;

    std::function<project::Id()> targetTrack;
    void open(const juce::String& prompt = {});
    void focusSearch() { query_.grabKeyboardFocus(); }
    [[nodiscard]] juce::String selectedSampleContext() const;
    void resized() override;

private:
    using Outcome = std::function<void(SplicePanel&)>;
    using Operation = std::function<Outcome(const std::atomic_bool&)>;

    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow(int row) override;
    void selectedRowsChanged(int) override;
    void start(const juce::String& status, Operation);
    void changeAccount();
    void search();
    void similar();
    void fetchResults(std::function<std::vector<splice::Sample>()>);
    void preview();
    void confirmDownload();
    void download(splice::Sample);
    void insert(const juce::File&, project::Id generation, DesktopController::ImportPlacement);
    void refresh();
    void clearResults();
    [[nodiscard]] const splice::Sample* selected() const;

    DesktopController& controller_;
    std::shared_ptr<std::atomic_bool> active_;
    std::vector<splice::Sample> samples_;
    std::map<juce::String, juce::File> downloads_;
    bool loaded_ = false;
    bool connected_ = false;
    bool connecting_ = false;
    std::optional<project::Id> queuedSearchGeneration_;
    project::Id resultsGeneration_;
    juce::TextEditor query_;
    juce::TextButton account_, search_, preview_, similar_, page_, download_;
    juce::Label status_;
    juce::ListBox results_ { "Splice", this };
};

}
