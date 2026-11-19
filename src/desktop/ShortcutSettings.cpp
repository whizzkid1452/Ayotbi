#include "ShortcutSettings.h"

#include <algorithm>
#include <utility>

namespace ayotbi::desktop {
namespace {

using Key = juce::KeyPress;
using Mod = juce::ModifierKeys;
using Action = ShortcutAction;
constexpr int shortcutModifiers = Mod::ctrlModifier | Mod::shiftModifier | Mod::altModifier | Mod::commandModifier;

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

struct ShortcutDefinition {
    Action action;
    const char* id;
    const char* label;
    Key defaultKey;
};

const std::array bindings {
    ShortcutDefinition { Action::playPause, "playPause", "재생·정지", Key(Key::spaceKey) },
    ShortcutDefinition { Action::save, "save", "저장", Key('S', Mod::commandModifier, 0) },
    ShortcutDefinition { Action::undo, "undo", "실행 취소", Key('Z', Mod::commandModifier, 0) },
    ShortcutDefinition { Action::redo, "redo", "다시 실행", Key('Z', Mod::commandModifier | Mod::shiftModifier, 0) },
    ShortcutDefinition { Action::commandPalette, "commandPalette", "명령 팔레트", Key('P', Mod::commandModifier | Mod::shiftModifier, 0) },
    ShortcutDefinition { Action::browser, "browser", "소리 탐색", Key('B', Mod::commandModifier | Mod::altModifier, 0) },
    ShortcutDefinition { Action::sourceControl, "sourceControl", "소스 제어", Key('G', Mod::ctrlModifier | Mod::shiftModifier, 0) },
    ShortcutDefinition { Action::sidebar, "sidebar", "사이드바 표시", Key('B', Mod::commandModifier, 0) },
    ShortcutDefinition { Action::detail, "detail", "디테일 뷰 표시", Key('L', Mod::commandModifier | Mod::altModifier, 0) },
    ShortcutDefinition { Action::switchDetail, "switchDetail", "클립·장치 전환", Key(Key::tabKey, Mod::shiftModifier, 0) },
    ShortcutDefinition { Action::zoomIn, "zoomIn", "확대", Key('=', Mod::commandModifier, 0) },
    ShortcutDefinition { Action::zoomOut, "zoomOut", "축소", Key('-', Mod::commandModifier, 0) },
    ShortcutDefinition { Action::resetZoom, "resetZoom", "기본 배율", Key('0', Mod::commandModifier, 0) },
};

std::size_t index(Action action) { return static_cast<std::size_t>(action); }

Key canonical(const Key& key)
{
    auto code = key.getKeyCode();
    if (code > 0 && code < 128)
        code = static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code)));

    return Key(code, key.getModifiers().getRawFlags() & shortcutModifiers, 0);
}

bool assignable(const Key& key)
{
    if (!key.isValid()) return true;

    const auto code = key.getKeyCode();
    const auto modifiers = key.getModifiers();
    if (code == Key::tabKey) return modifiers.getRawFlags() == Mod::shiftModifier;
    if (code == Key::escapeKey || code == Key::deleteKey || code == Key::backspaceKey || code == Key::returnKey) return false;
    if (modifiers.isCommandDown() && juce::String("ACDVX").containsChar(static_cast<juce::juce_wchar>(code))) return false;
    if (code >= Key::F1Key && code <= Key::F24Key) return true;

    return code == Key::spaceKey || modifiers.isCtrlDown() || modifiers.isCommandDown();
}

class ShortcutPanel final : public juce::Component {
public:
    ShortcutPanel(ShortcutSettings& settings, std::function<void()> onChange)
        : settings_(settings), onChange_(std::move(onChange))
    {
        setSize(680, 218);
        setWantsKeyboardFocus(true);
        for (auto* item : std::initializer_list<juce::Component*> { &actions_, &binding_, &edit_, &clear_, &reset_, &status_ })
            addAndMakeVisible(*item);

        actions_.setTitle(tr("단축키 동작"));
        for (const auto& definition : bindings) actions_.addItem(tr(definition.label), static_cast<int>(index(definition.action) + 1));
        actions_.setSelectedId(1, juce::dontSendNotification);
        actions_.onChange = [this] {
            capturing_ = false;
            update();
        };
        edit_.onClick = [this] {
            capturing_ = true;
            grabKeyboardFocus();
            status_.setText(tr("새 키 조합을 누르세요. Esc로 취소합니다."), juce::dontSendNotification);
        };
        clear_.onClick = [this] { assign({}); };
        reset_.onClick = [this] {
            settings_.reset();
            onChange_();
            update(tr("기본 단축키로 되돌렸습니다."));
        };
        update(tr("동작을 고른 뒤 단축키를 변경할 수 있습니다."));
    }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced(20, 15);
        actions_.setBounds(bounds.removeFromTop(32));
        bounds.removeFromTop(10);
        binding_.setBounds(bounds.removeFromTop(30));
        bounds.removeFromTop(10);
        auto buttons = bounds.removeFromTop(32);
        edit_.setBounds(buttons.removeFromLeft(136));
        buttons.removeFromLeft(8);
        clear_.setBounds(buttons.removeFromLeft(104));
        buttons.removeFromLeft(8);
        reset_.setBounds(buttons.removeFromLeft(136));
        bounds.removeFromTop(8);
        status_.setBounds(bounds.removeFromTop(37));
    }

    bool keyPressed(const Key& key) override
    {
        if (!capturing_) return false;
        if (key == Key::escapeKey) {
            capturing_ = false;
            update(tr("단축키 변경을 취소했습니다."));
        } else {
            assign(key);
        }

        return true;
    }

private:
    Action selected() const { return bindings.at(static_cast<std::size_t>(actions_.getSelectedItemIndex())).action; }

    void assign(const Key& key)
    {
        capturing_ = false;
        const auto error = settings_.assign(selected(), key);
        if (error.isNotEmpty()) {
            update(error);
            return;
        }

        onChange_();
        update(tr("단축키를 저장했습니다."));
    }

    void update(const juce::String& message = {})
    {
        const auto key = settings_.keyFor(selected());
        binding_.setText(tr("현재 단축키  ") + (key.isValid() ? key.getTextDescriptionWithIcons() : tr("지정 안 함")), juce::dontSendNotification);
        status_.setText(message, juce::dontSendNotification);
    }

    ShortcutSettings& settings_;
    std::function<void()> onChange_;
    juce::ComboBox actions_;
    juce::Label binding_, status_;
    juce::TextButton edit_ { tr("키 조합 변경") }, clear_ { tr("지우기") }, reset_ { tr("기본값 복원") };
    bool capturing_ = false;
};

}

ShortcutSettings::ShortcutSettings() { reset(); }

void ShortcutSettings::reset()
{
    for (const auto& definition : bindings) keys_.at(index(definition.action)) = definition.defaultKey;
}

void ShortcutSettings::load(const juce::PropertiesFile& settings)
{
    ShortcutSettings candidate;
    for (const auto& definition : bindings) {
        const auto saved = settings.getValue("shortcut." + juce::String(definition.id));
        if (saved.isEmpty()) continue;

        auto key = saved == "none" ? Key {} : canonical(Key::createFromDescription(saved));
        if (!assignable(key) || (!key.isValid() && saved != "none")) return;

        candidate.keys_.at(index(definition.action)) = key;
    }

    for (const auto& definition : bindings) {
        const auto key = candidate.keyFor(definition.action);
        if (key.isValid() && std::ranges::count(candidate.keys_, key) != 1) return;
    }

    keys_ = candidate.keys_;
}

void ShortcutSettings::save(juce::PropertiesFile& settings) const
{
    for (const auto& definition : bindings) {
        const auto key = keyFor(definition.action);
        const auto property = "shortcut." + juce::String(definition.id);
        if (key == definition.defaultKey) settings.removeValue(property);
        else settings.setValue(property, key.isValid() ? key.getTextDescription() : juce::String("none"));
    }
}

juce::String ShortcutSettings::assign(Action action, const Key& input)
{
    const auto key = canonical(input);
    if (!assignable(key)) return tr("텍스트 입력이나 편집에 쓰이는 키입니다. Command·Control 조합 또는 기능 키를 사용하세요.");

    if (key.isValid()) {
        for (const auto& definition : bindings)
            if (definition.action != action && keyFor(definition.action) == key)
                return tr("이미 지정된 동작  ") + tr(definition.label);
    }

    keys_.at(index(action)) = key;
    return {};
}

std::optional<Action> ShortcutSettings::actionFor(const Key& input) const
{
    const auto key = canonical(input);
    if (!key.isValid()) return std::nullopt;

    for (const auto& definition : bindings)
        if (keyFor(definition.action) == key) return definition.action;

    const auto modifiers = key.getModifiers().getRawFlags();
    const auto defaultZoom = bindings.at(index(Action::zoomIn)).defaultKey;
    if (keyFor(Action::zoomIn) == defaultZoom && (input.getTextCharacter() == '+' || key.getKeyCode() == '+')
        && (modifiers == Mod::commandModifier || modifiers == (Mod::commandModifier | Mod::shiftModifier)))
        return Action::zoomIn;

    return std::nullopt;
}

Key ShortcutSettings::keyFor(Action action) const { return keys_.at(index(action)); }

std::unique_ptr<juce::Component> createShortcutSettingsPanel(ShortcutSettings& settings, std::function<void()> onChange)
{
    return std::make_unique<ShortcutPanel>(settings, std::move(onChange));
}

}
