#include "MidiStepWorkflow.h"

#include "desktop/PianoRollPanel.h"

#include <algorithm>
#include <stdexcept>

namespace ayotbi::desktop::testing {
namespace {

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

template <class Component, class Matches>
Component* findControl(juce::Component& panel, const Matches& matches)
{
    for (auto* child : panel.getChildren()) {
        if (auto* component = dynamic_cast<Component*>(child); component && matches(*component)) return component;
        if (auto* component = findControl<Component>(*child, matches)) return component;
    }
    return nullptr;
}

class MidiStepWorkflow final : public juce::Timer {
public:
    explicit MidiStepWorkflow(std::function<void(bool, juce::String)> done)
        : done_(std::move(done)), folder_(juce::File::getSpecialLocation(juce::File::tempDirectory)
              .getChildFile("ayotbi-step-" + juce::Uuid().toString())),
          controller_(std::make_unique<DesktopController>(folder_, folder_.getChildFile("catalogue.xml"))),
          name_("Ayotbi Step " + juce::Uuid().toString()),
          output_(juce::MidiOutput::createNewDevice(name_))
    {
        controller_->addMidiTrack();
        const auto source = controller_->snapshot();
        controller_->editMidi(project::CreateMidiClip { "step-clip", "step-pattern", source.project->trackOrder.front(), {}, { 3840 } }, source);
        panel_ = createPianoRollPanel(*controller_, "step-clip");
        panel_->addToDesktop(juce::ComponentPeer::windowHasTitleBar);
        panel_->setVisible(true);
        startTimerHz(25);
    }

    ~MidiStepWorkflow() override
    {
        stopTimer();
        panel_.reset();
        output_.reset();
        controller_.reset();
        folder_.deleteRecursively();
    }

private:
    void timerCallback() override
    {
        try {
            require(output_ != nullptr || stage_ == Stage::unplugged, "Could not create a virtual external MIDI source");
            require(juce::Time::getMillisecondCounter() - start_ < 12000, "MIDI step test timed out");
            const auto snapshot = controller_->snapshot();
            const auto& notes = snapshot.project->patterns.at("step-pattern").notes;
            switch (stage_) {
            case Stage::connect: {
                auto* step = findControl<juce::ToggleButton>(*panel_, [](const auto& control) {
                    return control.getButtonText() == juce::String::fromUTF8("스텝 입력");
                });
                keyboard_ = findControl<juce::ComboBox>(*panel_, [](const auto& control) {
                    return control.getTitle() == juce::String::fromUTF8("스텝 입력 MIDI 건반");
                });
                require(step && keyboard_, "Step controls are missing");

                if (!step->isEnabled()) return;
                for (int index = 0; index < keyboard_->getNumItems(); ++index) {
                    if (keyboard_->getItemText(index) != name_) continue;

                    step->setToggleState(true, juce::dontSendNotification);
                    step->onClick();
                    keyboard_->setSelectedItemIndex(index, juce::sendNotificationSync);
                    beforeChord_ = snapshot.revision;
                    output_->sendMessageNow(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(65)));
                    output_->sendMessageNow(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(95)));
                    output_->sendMessageNow(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(84)));
                    output_->sendMessageNow(juce::MidiMessage::noteOff(1, 60));
                    windowBegan_ = juce::Time::getMillisecondCounter();
                    stage_ = Stage::held;
                    return;
                }
                return;
            }
            case Stage::held:
                require(notes.empty() && snapshot.revision == beforeChord_, "Step committed while some chord keys were held");
                if (juce::Time::getMillisecondCounter() - windowBegan_ < 260) return;

                output_->sendMessageNow(juce::MidiMessage::noteOff(2, 60));
                output_->sendMessageNow(juce::MidiMessage::noteOff(1, 64));
                stage_ = Stage::chord;
                return;
            case Stage::chord: {
                if (notes.empty()) return;

                require(notes.size() == 2 && snapshot.revision == beforeChord_ + 1, "The chord was not one atomic step");
                const auto first = std::ranges::find_if(notes, [](const auto& note) { return note.second.pitch == 60; });
                const auto second = std::ranges::find_if(notes, [](const auto& note) { return note.second.pitch == 64; });
                require(first != notes.end() && second != notes.end() && first->second.velocity == 95 && second->second.velocity == 84,
                    "External pitches or velocities changed");
                const auto grid = project::gridStep(*snapshot.project, controller_->gridDivision());
                require(grid && first->second.position.value == 0 && second->second.position.value == 0
                    && first->second.length == *grid && second->second.length == *grid
                    && project::ticksAtSeconds(*snapshot.project, controller_->positionSeconds()) == grid, "A chord must advance the cursor once");
                require(controller_->execute(project::Undo {}) && controller_->snapshot().project->patterns.at("step-pattern").notes.empty(),
                    "One Undo did not remove the whole chord");
                require(controller_->execute(project::Redo {}), "Redo did not restore the chord");
                windowBegan_ = juce::Time::getMillisecondCounter();
                stage_ = Stage::singleReady;
                return;
            }
            case Stage::singleReady:
                if (juce::Time::getMillisecondCounter() - windowBegan_ < 260) return;

                output_->sendMessageNow(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(76)));
                output_->sendMessageNow(juce::MidiMessage::noteOff(1, 67));
                stage_ = Stage::single;
                return;
            case Stage::single:
                if (notes.size() == 2) return;

                require(notes.size() == 3, "Single external note did not advance one step");
                output_->sendMessageNow(juce::MidiMessage::noteOn(1, 72, static_cast<juce::uint8>(100)));
                output_.reset();
                stage_ = Stage::unplugged;
                return;
            case Stage::unplugged:
                if (keyboard_->getSelectedId() != 0) return;

                require(notes.size() == 3, "Unplugging the MIDI source committed a pending note");
                finish(true, "External single note, chord velocity, cursor advance, Undo and disconnect passed");
                return;
            }
        } catch (const std::exception& error) {
            finish(false, juce::String::fromUTF8(error.what()));
        }
    }

    void finish(bool passed, juce::String message)
    {
        stopTimer();
        auto done = std::move(done_);
        done(passed, std::move(message));
    }

    enum class Stage { connect, held, chord, singleReady, single, unplugged };
    Stage stage_ = Stage::connect;
    std::function<void(bool, juce::String)> done_;
    juce::File folder_;
    std::unique_ptr<DesktopController> controller_;
    juce::String name_;
    std::unique_ptr<juce::MidiOutput> output_;
    std::unique_ptr<juce::Component> panel_;
    juce::ComboBox* keyboard_ = nullptr;
    project::Revision beforeChord_ = 0;
    juce::uint32 windowBegan_ = 0;
    const juce::uint32 start_ = juce::Time::getMillisecondCounter();
};

}

std::unique_ptr<juce::Timer> startMidiStepWorkflow(std::function<void(bool, juce::String)> done)
{
    return std::make_unique<MidiStepWorkflow>(std::move(done));
}

}
