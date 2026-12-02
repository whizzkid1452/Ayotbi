#include "ShortcutSettings.h"

#include <utility>

namespace ayotbi::desktop {
namespace {

using Key = juce::KeyPress;
using Mod = juce::ModifierKeys;
using Action = ShortcutAction;
constexpr int shortcutModifiers = Mod::ctrlModifier | Mod::shiftModifier | Mod::altModifier | Mod::commandModifier;

juce::String tr(const char* value) { return juce::String::fromUTF8(value); }

using Scope = ShortcutContext;
constexpr auto scope(Scope context) { return static_cast<unsigned>(context); }
constexpr auto global = scope(Scope::workspace);
constexpr auto timeline = scope(Scope::timeline);
constexpr auto piano = scope(Scope::pianoRoll);
constexpr auto automation = scope(Scope::automation);
constexpr int command = Mod::commandModifier, option = Mod::altModifier, shift = Mod::shiftModifier;
#if JUCE_MAC
constexpr int control = Mod::ctrlModifier;
#else
// Windows has one Control modifier. Use Alt+Shift for Logic's separate Control modifier.
constexpr int control = Mod::altModifier | Mod::shiftModifier;
#endif

enum class Group { transport, projects, edits, tracks, views, ayotbi };
constexpr std::array groupNames { "재생과 녹음", "프로젝트", "편집", "트랙", "보기", "어엿비" };

struct ShortcutDefinition {
    Action action;
    const char* id;
    const char* label;
    Group group;
    unsigned contexts;
    Key defaultKey;
};

const std::array<ShortcutDefinition, static_cast<std::size_t>(Action::count)> bindings {{
    { Action::playPause, "playPause", "재생·정지", Group::transport, global, Key(Key::spaceKey) },
    { Action::record, "record", "녹음", Group::transport, global, Key('R') },
    { Action::goToBeginning, "goToBeginning", "처음으로 이동", Group::transport, global, Key(Key::returnKey) },
    { Action::stop, "stop", "정지", Group::transport, global, Key(Key::numberPad0) },
    { Action::rewind, "rewind", "한 마디 뒤로", Group::transport, global, Key(',') },
    { Action::forward, "forward", "한 마디 앞으로", Group::transport, global, Key('.') },
    { Action::fastRewind, "fastRewind", "여덟 마디 뒤로", Group::transport, global, Key(',', shift, 0) },
    { Action::fastForward, "fastForward", "여덟 마디 앞으로", Group::transport, global, Key('.', shift, 0) },
    { Action::goToPosition, "goToPosition", "재생 위치 입력", Group::transport, global, Key('/') },
    { Action::cycle, "cycle", "루프 켜기·끄기", Group::transport, global, Key('C') },
    { Action::cycleFromSelection, "cycleFromSelection", "선택한 클립으로 루프 설정", Group::transport, timeline, Key('U', command, 0) },
    { Action::goToLeftLocator, "goToLeftLocator", "루프 시작으로 이동", Group::transport, global, Key(',', control | shift, 0) },
    { Action::goToRightLocator, "goToRightLocator", "루프 끝으로 이동", Group::transport, global, Key('.', control | shift, 0) },
    { Action::metronome, "metronome", "메트로놈 켜기·끄기", Group::transport, global, Key('K') },
    { Action::autopunch, "autopunch", "펀치 녹음 켜기·끄기", Group::transport, global, Key('P', control | option | command, 0) },
    { Action::addMarker, "addMarker", "마커 추가", Group::transport, global, Key('\'', option, 0) },
    { Action::addMarkerExact, "addMarkerExact", "재생 위치에 마커 추가", Group::transport, global, Key('\'', option | control, 0) },
    { Action::previousMarker, "previousMarker", "이전 마커와 루프 구간으로 이동", Group::transport, global, Key(',', option, 0) },
    { Action::nextMarker, "nextMarker", "다음 마커와 루프 구간으로 이동", Group::transport, global, Key('.', option, 0) },
    { Action::newProject, "newProject", "프로젝트 템플릿", Group::projects, global, Key('N', command, 0) },
    { Action::newEmptyProject, "newEmptyProject", "빈 프로젝트 만들기", Group::projects, global, Key('N', command | shift, 0) },
    { Action::openProject, "openProject", "프로젝트 열기", Group::projects, global, Key('O', command, 0) },
    { Action::save, "save", "저장", Group::projects, global, Key('S', command, 0) },
    { Action::saveAs, "saveAs", "다른 이름으로 저장", Group::projects, global, Key('S', command | shift, 0) },
    { Action::importAudio, "importAudio", "오디오 가져오기", Group::projects, global, Key('I', command | shift, 0) },
    { Action::bounce, "bounce", "오디오 바운스", Group::projects, global, Key('B', command, 0) },
    { Action::undo, "undo", "실행 취소", Group::edits, global, Key('Z', command, 0) },
    { Action::redo, "redo", "다시 실행", Group::edits, global, Key('Z', command | shift, 0) },
    { Action::selectAll, "selectAll", "전체 선택", Group::edits, timeline | piano, Key('A', command, 0) },
    { Action::deselectAll, "deselectAll", "선택 해제", Group::edits, timeline | piano, Key('D', shift, 0) },
    { Action::invertSelection, "invertSelection", "선택 반전", Group::edits, timeline | piano, Key('I', shift, 0) },
    { Action::deleteSelection, "deleteSelection", "선택 삭제", Group::edits, timeline | piano | automation, Key(Key::backspaceKey) },
    { Action::cut, "cut", "클립 오려두기", Group::edits, timeline, Key('X', command, 0) },
    { Action::copy, "copy", "클립 복사", Group::edits, timeline, Key('C', command, 0) },
    { Action::paste, "paste", "클립 붙여넣기", Group::edits, timeline, Key('V', command, 0) },
    { Action::repeatSelection, "repeatSelection", "클립 반복 복제", Group::edits, timeline, Key('R', command, 0) },
    { Action::splitAtPlayhead, "splitAtPlayhead", "재생 위치에서 클립 분할", Group::edits, timeline, Key('T', command, 0) },
    { Action::previousItem, "previousItem", "이전 클립·노트 선택", Group::edits, timeline | piano, Key(Key::leftKey) },
    { Action::nextItem, "nextItem", "다음 클립·노트 선택", Group::edits, timeline | piano, Key(Key::rightKey) },
    { Action::nudgeLeft, "nudgeLeft", "선택한 클립·노트를 왼쪽으로 이동", Group::edits, timeline | piano, Key(Key::leftKey, option, 0) },
    { Action::nudgeRight, "nudgeRight", "선택한 클립·노트를 오른쪽으로 이동", Group::edits, timeline | piano, Key(Key::rightKey, option, 0) },
    { Action::transposeUp, "transposeUp", "선택한 노트를 반음 높이기", Group::edits, piano, Key(Key::upKey, option, 0) },
    { Action::transposeDown, "transposeDown", "선택한 노트를 반음 낮추기", Group::edits, piano, Key(Key::downKey, option, 0) },
    { Action::octaveUp, "octaveUp", "선택한 노트를 한 옥타브 높이기", Group::edits, piano, Key(Key::upKey, option | shift, 0) },
    { Action::octaveDown, "octaveDown", "선택한 노트를 한 옥타브 낮추기", Group::edits, piano, Key(Key::downKey, option | shift, 0) },
    { Action::quantize, "quantize", "선택한 노트 퀀타이즈", Group::edits, piano, Key('Q') },
    { Action::previousTrack, "previousTrack", "이전 트랙 선택", Group::tracks, timeline, Key(Key::upKey) },
    { Action::nextTrack, "nextTrack", "다음 트랙 선택", Group::tracks, timeline, Key(Key::downKey) },
    { Action::newAudioTrack, "newAudioTrack", "오디오 트랙 추가", Group::tracks, global, Key('A', option | command, 0) },
    { Action::newInstrumentTrack, "newInstrumentTrack", "악기·MIDI 트랙 추가", Group::tracks, global, Key('S', option | command, 0) },
    { Action::deleteTrack, "deleteTrack", "선택한 트랙 삭제", Group::tracks, timeline, Key(Key::backspaceKey, command, 0) },
    { Action::muteTrack, "muteTrack", "선택한 트랙 음소거", Group::tracks, timeline, Key('M') },
    { Action::soloTrack, "soloTrack", "선택한 트랙 솔로", Group::tracks, timeline, Key('S') },
    { Action::armTrack, "armTrack", "선택한 트랙 녹음 준비", Group::tracks, timeline, Key('R', control, 0) },
    { Action::bounceTrack, "bounceTrack", "제자리 트랙 바운스", Group::tracks, timeline, Key('B', control | command, 0) },
    { Action::zoomTrackIn, "zoomTrackIn", "선택한 트랙 높이 확대", Group::tracks, timeline, Key(Key::downKey, option | command, 0) },
    { Action::zoomTrackOut, "zoomTrackOut", "선택한 트랙 높이 축소", Group::tracks, timeline, Key(Key::upKey, option | command, 0) },
    { Action::resetTrackZoom, "resetTrackZoom", "선택한 트랙 높이 복원", Group::tracks, timeline, Key(Key::backspaceKey, option | command, 0) },
    { Action::browser, "browser", "소리 탐색", Group::views, global, Key('B') },
    { Action::browserSearch, "browserSearch", "소리 탐색에서 검색", Group::views, global, Key('F', command, 0) },
    { Action::mixer, "mixer", "믹서 표시·숨기기", Group::views, global, Key('X') },
    { Action::pianoRoll, "pianoRoll", "피아노롤 표시·숨기기", Group::views, global, Key('P') },
    { Action::showAutomation, "showAutomation", "자동화 표시·숨기기", Group::views, global, Key('A') },
    { Action::assistant, "assistant", "AI 채팅 표시·숨기기", Group::views, global, Key('/', option | command, 0) },
    { Action::keyboard, "keyboard", "컴퓨터 키보드 연주 표시·숨기기", Group::views, global, Key('K', command, 0) },
    { Action::shortcutSettings, "shortcutSettings", "단축키 설정", Group::views, global, Key('K', option, 0) },
    { Action::zoomIn, "zoomIn", "가로 확대", Group::views, global, Key(Key::rightKey, command, 0) },
    { Action::zoomOut, "zoomOut", "가로 축소", Group::views, global, Key(Key::leftKey, command, 0) },
    { Action::zoomVerticalIn, "zoomVerticalIn", "트랙 높이 확대", Group::views, timeline, Key(Key::downKey, command, 0) },
    { Action::zoomVerticalOut, "zoomVerticalOut", "트랙 높이 축소", Group::views, timeline, Key(Key::upKey, command, 0) },
    { Action::resetZoom, "resetZoom", "기본 가로 배율", Group::ayotbi, global, Key('0', command, 0) },
    { Action::commandPalette, "commandPalette", "명령 팔레트", Group::ayotbi, global, Key('P', command | shift, 0) },
    { Action::sourceControl, "sourceControl", "소스 제어", Group::ayotbi, global, Key('G', Mod::ctrlModifier | shift, 0) },
    { Action::sidebar, "sidebar", "사이드바 표시", Group::ayotbi, global, Key('B', command | option, 0) },
    { Action::detail, "detail", "디테일 뷰 표시", Group::ayotbi, global, Key('L', command | option, 0) },
    { Action::switchDetail, "switchDetail", "클립·장치 전환", Group::ayotbi, global, Key(Key::tabKey, shift, 0) },
}};

std::size_t index(Action action) { return static_cast<std::size_t>(action); }

bool overlaps(const ShortcutDefinition& a, const ShortcutDefinition& b)
{
    return a.contexts == global || b.contexts == global || (a.contexts & b.contexts) != 0;
}

Key canonical(const Key& key)
{
    auto code = key.getKeyCode();
    const auto modifiers = key.getModifiers().getRawFlags() & shortcutModifiers;
    if (code == Key::deleteKey && modifiers == 0) code = Key::backspaceKey;
    if (modifiers == shift) {
        if (code == '<') code = ',';
        else if (code == '>') code = '.';
    }
    if (code > 0 && code < 128)
        code = static_cast<int>(juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code)));

    return Key(code, modifiers, 0);
}

bool assignable(const Key& key)
{
    if (!key.isValid()) return true;

    const auto code = key.getKeyCode();
    const auto modifiers = key.getModifiers().getRawFlags();
    if (code == Key::escapeKey || (code == Key::tabKey && modifiers != Mod::shiftModifier)) return false;
    return key != Key(Key::F10Key, Mod::shiftModifier, 0);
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
        for (std::size_t group = 0; group < groupNames.size(); ++group) {
            actions_.addSectionHeading(tr(groupNames[group]));
            for (const auto& definition : bindings)
                if (static_cast<std::size_t>(definition.group) == group)
                    actions_.addItem(tr(definition.label), static_cast<int>(index(definition.action) + 1));
        }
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
        update(tr("Logic Pro U.S. 기본 키 · 동작을 골라 변경할 수 있습니다."));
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
    Action selected() const { return static_cast<Action>(actions_.getSelectedId() - 1); }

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

const ShortcutSettings& ShortcutSettings::defaults()
{
    static const ShortcutSettings settings;
    return settings;
}

void ShortcutSettings::reset()
{
    overrides_ = {};
    applyOverrides();
}

void ShortcutSettings::applyOverrides()
{
    for (const auto& definition : bindings) {
        const auto i = index(definition.action);
        keys_[i] = overrides_[i].value_or(definition.defaultKey);
        if (overrides_[i].has_value()) continue;

        for (const auto& other : bindings) {
            const auto& custom = overrides_[index(other.action)];
            if (custom && *custom == keys_[i] && overlaps(definition, other)) {
                keys_[i] = {};
                break;
            }
        }
    }
}

void ShortcutSettings::load(const juce::PropertiesFile& settings)
{
    overrides_ = {};
    for (const auto& definition : bindings) {
        const auto saved = settings.getValue("shortcut." + juce::String(definition.id));
        if (saved.isEmpty()) continue;

        const auto parsed = saved == "none" ? Key {} : Key::createFromDescription(saved);
        // JUCE accepts arbitrary text as a key, so verify that the stored description round-trips.
        if (saved != "none" && (!parsed.isValid() || !parsed.getTextDescription().equalsIgnoreCase(saved))) continue;

        const auto key = canonical(parsed);
        if (!assignable(key)) continue;

        bool conflicts = false;
        for (const auto& other : bindings) {
            const auto& custom = overrides_[index(other.action)];
            if (key.isValid() && custom && *custom == key && overlaps(definition, other)) {
                conflicts = true;
                break;
            }
        }
        if (!conflicts) overrides_[index(definition.action)] = key;
    }

    applyOverrides();
}

void ShortcutSettings::save(juce::PropertiesFile& settings) const
{
    for (const auto& definition : bindings) {
        const auto& custom = overrides_[index(definition.action)];
        const auto property = "shortcut." + juce::String(definition.id);
        if (!custom) settings.removeValue(property);
        else settings.setValue(property, custom->isValid() ? custom->getTextDescription() : juce::String("none"));
    }
}

juce::String ShortcutSettings::assign(Action action, const Key& input)
{
    const auto key = canonical(input);
    if (!assignable(key)) return tr("화면 탐색이나 닫기에 사용하는 키입니다.");

    const auto i = index(action);
    if (key.isValid()) {
        for (const auto& other : bindings)
            if (other.action != action && overlaps(bindings.at(i), other) && keyFor(other.action) == key)
                return tr("이미 지정된 동작  ") + tr(other.label);
    }

    overrides_.at(i) = key == bindings.at(i).defaultKey ? std::nullopt : std::optional(key);
    applyOverrides();
    return {};
}

std::optional<Action> ShortcutSettings::actionFor(const Key& input, ShortcutContext context) const
{
    const auto key = canonical(input);
    if (!key.isValid()) return std::nullopt;

    for (const auto& definition : bindings)
        if ((definition.contexts & scope(context)) != 0 && keyFor(definition.action) == key)
            return definition.action;

    return std::nullopt;
}

Key ShortcutSettings::keyFor(Action action) const { return keys_.at(index(action)); }

std::unique_ptr<juce::Component> createShortcutSettingsPanel(ShortcutSettings& settings, std::function<void()> onChange)
{
    return std::make_unique<ShortcutPanel>(settings, std::move(onChange));
}

}
