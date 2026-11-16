#pragma once

#include "Icons.h"

namespace ayotbi::desktop {

struct QuickPickItem {
    juce::String label, description, detail;
    std::function<void()> run;
    bool separator = false;   // a group label line, not selectable
    bool enabled = true;
};

// A VS Code style quick input: a filter field above a keyboard-driven list, shown at the top of the window.
// In input mode (no items) Enter accepts the typed text instead.
class QuickPick final : public juce::Component, private juce::ListBoxModel, private juce::TextEditor::Listener,
    private juce::FocusChangeListener {
public:
    // Shows a picker over the host component. Any picker already open on the host is closed first.
    static void show(juce::Component& host, const juce::String& placeholder, std::vector<QuickPickItem> items);
    static void ask(juce::Component& host, const juce::String& placeholder, const juce::String& prompt,
        std::function<void(const juce::String&)> accept, std::function<juce::String(const juce::String&)> validate = {});
    static void closeAll(juce::Component& host);

    ~QuickPick() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void parentSizeChanged() override { place(); }
    bool keyPressed(const juce::KeyPress&) override;

private:
    QuickPick(const juce::String& placeholder, std::vector<QuickPickItem>);
    void place();
    void filter();
    void accept(int row);
    void dismiss();
    int getNumRows() override { return static_cast<int>(visible_.size()); }
    void paintListBoxItem(int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent&) override;
    void returnKeyPressed(int row) override { accept(row); }
    void textEditorTextChanged(juce::TextEditor&) override { filter(); }
    void textEditorReturnKeyPressed(juce::TextEditor&) override { accept(list_.getSelectedRow()); }
    void textEditorEscapeKeyPressed(juce::TextEditor&) override { dismiss(); }
    void globalFocusChanged(juce::Component*) override;
    [[nodiscard]] int selectableFrom(int row, int direction) const;

    class FilterField final : public juce::TextEditor {
    public:
        std::function<bool(const juce::KeyPress&)> onKey;
        bool keyPressed(const juce::KeyPress& key) override { return (onKey && onKey(key)) || TextEditor::keyPressed(key); }
    };

    std::vector<QuickPickItem> items_;
    std::vector<std::size_t> visible_;
    FilterField input_;
    juce::ListBox list_;
    juce::Label prompt_;
    juce::String promptText_;
    std::function<void(const juce::String&)> acceptText_;
    std::function<juce::String(const juce::String&)> validate_;
    bool closing_ = false;
};

}
