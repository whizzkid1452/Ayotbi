#include "MeterMenu.h"

#include <algorithm>
#include <array>

namespace ayotbi::desktop {
namespace {

constexpr std::array presets { std::pair { 3, 4 }, std::pair { 4, 4 }, std::pair { 5, 4 },
    std::pair { 6, 8 }, std::pair { 7, 8 } };

bool canEditMeter(const DesktopController& controller)
{
    return !controller.busy() && !controller.inputActive() && !controller.editingLocked();
}

void showMeterInput(juce::Component& parent, const project::TimeSignature& meter,
    std::function<void(int, int)> apply)
{
    juce::StringArray denominators;
    int selected = 0;
    for (const auto value : project::meterDenominators) {
        if (value == meter.denominator) selected = denominators.size();
        denominators.add(juce::String(value));
    }

    auto* dialog = new juce::AlertWindow(juce::String::fromUTF8("박자표 직접 입력"),
        juce::String::fromUTF8("마디의 박 수와 한 박의 음표 길이를 선택하세요."),
        juce::MessageBoxIconType::NoIcon, &parent);
    dialog->addTextEditor("numerator", juce::String(meter.numerator), juce::String::fromUTF8("분자 (1~")
        + juce::String(project::maxMeterNumerator) + ")");
    dialog->getTextEditor("numerator")->setInputRestrictions(2, "0123456789");
    dialog->addComboBox("denominator", denominators, juce::String::fromUTF8("분모"));
    dialog->getComboBoxComponent("denominator")->setSelectedItemIndex(selected);
    dialog->addButton(juce::String::fromUTF8("적용"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(juce::String::fromUTF8("취소"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [dialog, applyMeter = std::move(apply)](int result) {
            if (result != 1) return;

            const auto numerator = dialog->getTextEditorContents("numerator").getIntValue();
            const auto denominator = dialog->getComboBoxComponent("denominator")->getText().getIntValue();
            applyMeter(numerator, denominator);
        }), true);
}

}

juce::PopupMenu makeMeterMenu(juce::Component& owner, DesktopController& controller,
    const project::ProjectSnapshot& source, project::Ticks position, bool enabled)
{
    const auto& meters = source.project->timeSignatures;
    const auto next = std::ranges::upper_bound(meters, position, {}, &project::TimeSignature::position);
    const auto& current = next == meters.begin() ? meters.front() : *std::prev(next);
    const auto safe = juce::Component::SafePointer(&owner);
    const auto apply = [safe, &controller, source, position](int numerator, int denominator) {
        if (safe && canEditMeter(controller)) controller.editMeter(numerator, denominator, source, position);
    };

    juce::PopupMenu menu;
    for (const auto& [numerator, denominator] : presets) {
        const bool checked = current.position == position && current.numerator == numerator
            && current.denominator == denominator;
        menu.addItem(juce::String(numerator) + "/" + juce::String(denominator), enabled, checked,
            [apply, numerator, denominator] { apply(numerator, denominator); });
    }

    menu.addSeparator();
    menu.addItem(juce::String::fromUTF8("직접 입력…"), enabled, false, [safe, &controller, apply, current] {
        if (safe && canEditMeter(controller)) showMeterInput(*safe, current, apply);
    });
    return menu;
}

}
