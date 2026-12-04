#include "UiSnapshot.h"
#include "MissingPluginFixture.h"

#include "desktop/PianoRoll.h"
#include "desktop/Workspace.h"
#include "desktop/QuickPick.h"
#include "desktop/SampleMetadata.h"
#include "storage/JuceFilePath.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace ayotbi::desktop::testing {
namespace {

juce::String tr(const char* text) { return juce::String::fromUTF8(text); }

auto firstTrackClip(const project::Project& project)
{
    if (project.trackOrder.empty()) return project.audioClips.end();
    return std::ranges::find_if(project.audioClips, [&](const auto& item) {
        return item.second.trackId == project.trackOrder.front();
    });
}

juce::TextButton* findButton(juce::Component& parent, const juce::String& label)
{
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible()) continue;
        if (auto* button = dynamic_cast<juce::TextButton*>(child); button && button->getButtonText() == label) return button;
        if (auto* button = findButton(*child, label)) return button;
    }
    return nullptr;
}

juce::TextEditor* findTextEditor(juce::Component& parent, const juce::String& id)
{
    for (auto* child : parent.getChildren()) {
        if (!child->isVisible()) continue;
        if (child->getComponentID() == id) return dynamic_cast<juce::TextEditor*>(child);
        if (auto* editor = findTextEditor(*child, id)) return editor;
    }

    return nullptr;
}

class UiSnapshot final : public juce::Timer {
public:
    UiSnapshot(juce::File output, std::function<void(bool, juce::String)> completion)
        : output_(std::move(output)), completion_(std::move(completion)),
          folder_(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ayotbi-ui-snapshot-" + juce::Uuid().toString()))
    {
        output_.createDirectory();
        if (juce::SystemStats::getEnvironmentVariable("AYOTBI_REGION_DROP_SNAPSHOT", {}) == "1") {
            Workspace::settingsFolder = "Ayotbi Region Drop Snapshot";
            workspace_ = std::make_unique<Workspace>(folder_);
            workspace_->setSize(1360, 820);
            workspace_->setVisible(true);
            workspace_->controller().createDemo();
            startTimer(100);
            return;
        }

        Workspace::settingsFolder = "Ayotbi UI Snapshot";
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Application Support/Ayotbi UI Snapshot").deleteRecursively();
        seedSampleLibrary();
        workspace_ = std::make_unique<Workspace>(folder_);
        shots_ = {
            { "project-start", [](Workspace&) {} },
            { "user-shortcuts", [](Workspace& w) {
                auto menu = w.getMenuForIndex(5, {});
                for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                    const auto& entry = item.getItem();
                    if (entry.text.upToFirstOccurrenceOf("\t", false, false) == tr("단축키 설정") && entry.action)
                        entry.action();
                }
            } }
        };
        workspace_->addToDesktop(juce::ComponentPeer::windowHasTitleBar);
        workspace_->setTopLeftPosition(40, 40);
        workspace_->setVisible(true);
        startTimer(100);
    }

    ~UiSnapshot() override
    {
        stopTimer();
        workspace_.reset();
        folder_.deleteRecursively();
    }

private:
    void seedSampleLibrary()
    {
        const auto wavFolder = folder_.getChildFile("samples");
        if (wavFolder.createDirectory().failed()) return;

        const auto kick = wavFolder.getChildFile("Night Kick.wav");
        const auto loop = wavFolder.getChildFile("Glass Loop.wav");
        juce::WavAudioFormat wav;
        juce::AudioBuffer<float> frames(1, 1024);
        frames.clear();
        for (const auto& file : { kick, loop }) {
            auto stream = file.createOutputStream();
            if (!stream) return;
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.release(), 48000, 1, 24, {}, 0));
            if (!writer || !writer->writeFromAudioSampleBuffer(frames, 0, frames.getNumSamples())) return;
        }

        juce::PropertiesFile::Options options;
        options.applicationName = "Ayotbi";
        options.filenameSuffix = "settings";
        options.folderName = Workspace::settingsFolder;
        options.osxLibrarySubFolder = "Application Support";
        juce::PropertiesFile preferences(options);
        preferences.setValue("soundPlace", 1);
        preferences.setValue("soundMatchPreview", true);
        preferences.setValue("recentSounds", kick.getFullPathName() + "\n" + loop.getFullPathName());
        const SampleLibrary metadata {
            { kick.getFullPathName(), { { "Drum", "Kick" }, 124.0, project::MusicalKey { 0, project::Scale::major } } },
            { loop.getFullPathName(), { { "Loop", "Texture" }, 98.0, project::MusicalKey { 9, project::Scale::naturalMinor } } }
        };
        if (!writeSampleLibrary(preferences, metadata)) juce::Logger::writeToLog("Cannot seed snapshot sample metadata");
    }

    enum class Phase { startup, demo, saved, initialised, committed, edited, capturing };

    struct Shot {
        juce::String name;
        std::function<void(Workspace&)> prepare;
        std::function<bool(Workspace&)> afterLoad {};
        std::function<bool(Workspace&)> ready {};
    };

    void timerCallback() override
    {
        if (juce::Time::getMillisecondCounterHiRes() - lastCaptureProgressMs_ > 120000.0) {
            finish(false, "UI snapshot timed out in phase " + juce::String(static_cast<int>(phase_)));
            return;
        }

        auto& controller = workspace_->controller();
        if (phase_ != Phase::capturing && controller.busy()) return;
        if (shots_.empty()) {
            captureRegionDrop();
            return;
        }

        switch (phase_) {
            case Phase::startup:
                if (shot_ < shots_.size()) {
                    capture();
                    return;
                }
                shot_ = 0;
                controller.createDemo();
                phase_ = Phase::demo;
                return;
            case Phase::demo:
                if (controller.snapshot().project->tracks.empty()) return;
                controller.save();
                phase_ = Phase::saved;
                return;
            case Phase::saved:
                if (controller.dirty() || !controller.storedDocumentHash()) return;
                controller.initialiseVersions();
                phase_ = Phase::initialised;
                return;
            case Phase::initialised:
                if (!controller.versionRepository() || !controller.versionRepository()->initialised) return;
                controller.commitVersion({ "Ayotbi", "snapshot@ayotbi.local" }, tr("데모 편곡 첫 버전").toStdString());
                phase_ = Phase::committed;
                return;
            case Phase::committed: {
                if (!controller.versionRepository() || !controller.versionRepository()->head) return;
                const auto source = controller.snapshot();
                const auto& order = source.project->trackOrder;
                if (order.size() >= 2) {
                    controller.renameTrack(order[0], tr("리드 보컬"), source);
                    const auto edited = controller.snapshot();
                    const auto& track = edited.project->tracks.at(order[1]);
                    controller.editMixer(order[1], { track.gainDb - 4.5, track.pan, track.muted, track.solo }, edited);
                    const auto clips = controller.snapshot();
                    if (const auto clip = firstTrackClip(*clips.project); clip != clips.project->audioClips.end())
                        controller.editClip(project::GainAudioClip { clip->first, -3.0 }, clips);
                }
                phase_ = Phase::edited;
                waitTicks_ = 10;
                return;
            }
            case Phase::edited:
                if (--waitTicks_ > 0) return;
                if (juce::SystemStats::getEnvironmentVariable("AYOTBI_ASSIST_SNAPSHOT", {}) == "1") {
                    captureAssistant();
                    return;
                }
                if (juce::SystemStats::getEnvironmentVariable("AYOTBI_SPLICE_SNAPSHOT", {}) == "1") {
                    shots_ = { { "sample-browser-local", [](Workspace& w) { w.showSidebar(SidebarView::browser); } } };
                    const auto sample = juce::SystemStats::getEnvironmentVariable("AYOTBI_SPLICE_TEST_AUDIO", {});
                    if (sample.isNotEmpty()) {
                        const auto before = controller.snapshot();
                        const auto track = std::ranges::find_if(before.project->trackOrder, [&](const auto& id) {
                            return before.project->tracks.at(id).kind == project::TrackKind::audio;
                        });
                        if (!juce::File(sample).existsAsFile() || track == before.project->trackOrder.end()) {
                            finish(false, "Cannot open the Splice sample fixture");
                            return;
                        }

                        const DesktopController::ImportPlacement placement { *track, { 3840 } };
                        shots_.push_back({ "sample-browser-imported", [file = juce::File(sample), placement](Workspace& w) {
                            w.controller().importFile(file, placement);
                        }, [before, placement](Workspace& w) {
                            auto& controller = w.controller();
                            const auto after = controller.snapshot();
                            if (after.project->audioClips.size() != before.project->audioClips.size() + 1) return false;

                            const auto clip = std::ranges::find_if(after.project->audioClips, [&](const auto& entry) {
                                return !before.project->audioClips.contains(entry.first) && entry.second.trackId == placement.track
                                    && entry.second.position == placement.position;
                            });
                            if (clip == after.project->audioClips.end() || !controller.execute(project::Undo {})) return false;
                            if (controller.snapshot().project->audioClips.contains(clip->first)) return false;
                            return controller.execute(project::Redo {});
                        } });
                    }
                    shots_.push_back(
                        { "sample-browser-splice", [](Workspace& w) {
                            if (auto* button = findButton(w, "Splice"); button && button->onClick) button->onClick();
                        }, [](Workspace& w) {
                            return findButton(w, tr("로컬 파일")) != nullptr;
                        } });
                    shots_.push_back({ "sample-browser-recommendation", [](Workspace& w) {
                        if (auto* button = findButton(w, tr("AI 채팅")); button && button->onClick) button->onClick();
                        if (auto* input = findTextEditor(w, "ai-edit-input")) input->setText(tr("이 곡에 어울리는 셰이커 루프"));
                        if (auto* recommend = findButton(w, tr("Splice 추천")); recommend && recommend->onClick) recommend->onClick();
                    }, [](Workspace& w) {
                        const auto* query = findTextEditor(w, "splice-sample-query");
                        return query && query->getText().contains("120.0 BPM");
                    } });
                    phase_ = Phase::capturing;
                    shot_ = 0;
                    size_ = 0;
                    prepared_ = false;
                    return;
                }
                shots_ = {
                    { "sample-drop-target", [this](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        auto& timeline = w.timeline();
                        const auto file = folder_.getChildFile("samples/Night Kick.wav");
                        const juce::Point<int> point { Timeline::headerWidth + juce::roundToInt(timeline.zoom()), timeline.trackTop(1) + 8 };
                        timeline.itemDragEnter({ BrowserPanel::dragPrefix + file.getFullPathName(), nullptr, point });
                    } },
                    { "arrangement", [](Workspace& w) {
                        w.timeline().itemDragExit({ {}, nullptr, {} });
                        w.showSidebar(SidebarView::browser);
                    } },
                    { "project-recovery", [](Workspace& w) {
                        auto menu = w.getMenuForIndex(0, {});
                        for (juce::PopupMenu::MenuItemIterator entry(menu); entry.next();) {
                            const auto& item = entry.getItem();
                            if (item.text == tr("자동 저장·복구") && item.action) {
                                item.action();
                                break;
                            }
                        }
                    } },
                    { "song-form", [](Workspace& w) {
                        auto& projectController = w.controller();
                        projectController.execute(project::Apply { {
                            project::Put<project::TimelineMarker> { "snapshot-intro", { tr("인트로").toStdString(), {} } },
                            project::Put<project::TimelineMarker> { "snapshot-verse", { tr("벌스").toStdString(), { 3840 } } },
                            project::Put<project::TimelineMarker> { "snapshot-chorus", { tr("코러스").toStdString(), { 7680 } } }
                        } });
                        const auto source = projectController.snapshot();
                        projectController.applyClipCommands(project::planSongFormEdit(*source.project,
                            { project::SongFormAction::duplicate, { { 3840 }, { 7680 } }, {} },
                            [] { return juce::Uuid().toString().toStdString(); }), source);

                        auto& timeline = w.timeline();
                        const auto event = [&](double seconds) {
                            const juce::Point<float> point { static_cast<float>(Timeline::headerWidth + seconds * timeline.zoom()), 16.0f };
                            const auto now = juce::Time::getCurrentTime();
                            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), point,
                                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                0, 0, 0, 0, 0, &timeline, &timeline, now, point, now, 1, false);
                        };
                        timeline.mouseDown(event(4.0));
                        timeline.mouseDrag(event(6.0));
                        timeline.mouseUp(event(6.0));
                    } },
                    { "track-folders-expanded", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        auto& controller = w.controller();
                        if (controller.snapshot().project->markers.contains("snapshot-intro")) {
                            controller.execute(project::Undo {});
                            controller.execute(project::Undo {});
                            w.timeline().keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
                        }
                        const auto source = controller.snapshot();
                        const auto& order = source.project->trackOrder;
                        if (order.size() < 2) return;

                        auto audio = source.project->tracks.at(order[0]);
                        auto texture = source.project->tracks.at(order[1]);
                        audio.folderId = "snapshot-vocal-folder";
                        texture.folderId = "snapshot-layer-folder";
                        controller.execute(project::Apply { {
                            project::Put<project::TrackFolder> { "snapshot-vocal-folder", { tr("보컬 편곡").toStdString(), {}, false, true } },
                            project::Put<project::TrackFolder> { "snapshot-layer-folder", { tr("레이어").toStdString(), "snapshot-vocal-folder" } },
                            project::Put<project::Track> { order[0], std::move(audio), project::PutMode::replace },
                            project::Put<project::Track> { order[1], std::move(texture), project::PutMode::replace }
                        } });
                    } },
                    { "linked-clip-detail", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto source = controller.snapshot();
                        const auto& project = *source.project;
                        const auto& firstTrack = project.trackOrder.at(0);
                        const auto first = firstTrackClip(project);
                        if (first == project.audioClips.end()) return;
                        auto aligned = first->second;
                        aligned.trackId = project.trackOrder.at(1);
                        controller.execute(project::Apply { { project::Put<project::AudioClip> { "snapshot-aligned-mic", aligned } } });
                        auto& timeline = w.timeline();
                        const auto rows = project::arrangementTrackRows(project);
                        const auto row = std::ranges::find(rows, firstTrack, &project::TrackRow::id);
                        if (row == rows.end()) return;
                        const auto index = static_cast<std::size_t>(row - rows.begin());
                        const juce::Point<float> point { static_cast<float>(Timeline::headerWidth + timeline.zoom()
                            * project::secondsAtTicks(project, first->second.position) + 24), static_cast<float>(timeline.trackTop(index) + 18) };
                        const auto now = juce::Time::getCurrentTime();
                        const juce::MouseEvent click(juce::Desktop::getInstance().getMainMouseSource(), point, juce::ModifierKeys::leftButtonModifier,
                            0, 0, 0, 0, 0, &timeline, &timeline, now, point, now, 1, false);
                        timeline.mouseDown(click);
                        timeline.mouseUp(click);
                        w.openDetail(Workspace::DetailTab::clip);
                    }, [](Workspace& w) {
                        return w.timeline().selectedClips().contains("snapshot-aligned-mic") && w.timeline().selectedClips().size() > 1;
                    } },
                    { "track-folders-collapsed", [](Workspace& w) {
                        auto& controller = w.controller();
                        if (controller.snapshot().project->audioClips.contains("snapshot-aligned-mic")) {
                            controller.execute(project::Undo {});
                            w.keyPressed(juce::KeyPress('L', juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier, 0));
                        }
                        const auto source = controller.snapshot();
                        const auto found = source.project->trackFolders.find("snapshot-vocal-folder");
                        if (found == source.project->trackFolders.end()) return;

                        auto folder = found->second;
                        folder.collapsed = true;
                        controller.execute(project::Apply { {
                            project::Put<project::TrackFolder> { found->first, std::move(folder), project::PutMode::replace }
                        } });
                    } },
                    { "source-control", [](Workspace& w) {
                        auto& controller = w.controller();
                        if (controller.snapshot().project->trackFolders.contains("snapshot-vocal-folder")) {
                            controller.execute(project::Undo {});
                            controller.execute(project::Undo {});
                        }
                        w.showSidebar(SidebarView::sourceControl);
                    } },
                    { "sidebar-closed", [](Workspace& w) { w.showSidebar(SidebarView::none); } },
                    { "detail-clip", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        const auto source = w.controller().snapshot();
                        if (const auto clip = firstTrackClip(*source.project); clip != source.project->audioClips.end())
                            w.timeline().selectClip(clip->first);
                        w.openDetail(Workspace::DetailTab::clip);
                    } },
                    { "keyboard-clip-focus", [](Workspace& w) {
                        auto& timeline = w.timeline();
                        timeline.grabKeyboardFocus();
                        timeline.keyPressed(juce::KeyPress(juce::KeyPress::leftKey));
                    } },
                    { "keyboard-piano-roll", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto source = controller.snapshot();
                        project::Track keys;
                        keys.kind = project::TrackKind::midi;
                        keys.name = "Keys";
                        auto order = source.project->trackOrder;
                        order.push_back("snapshot-keys");
                        project::Route output;
                        output.sourceTrackId = "snapshot-keys";
                        project::Pattern pattern { { 3840 }, {
                            { "C4", { { 240 }, { 720 }, 60, 96 } }, { "E4", { { 1200 }, { 720 }, 64, 90 } },
                            { "G4", { { 2160 }, { 720 }, 67, 92 } } } };
                        controller.execute(project::Apply { {
                            project::Put<project::Track> { "snapshot-keys", std::move(keys) }, project::SetTrackOrder { std::move(order) },
                            project::Put<project::Route> { "snapshot-keys-out", output }, project::Put<project::Pattern> { "snapshot-phrase", pattern },
                            project::Put<project::MidiClip> { "snapshot-keys-clip", { "snapshot-keys", "snapshot-phrase", {}, {}, { 3840 } } }
                        } });
                        auto& timeline = w.timeline();
                        timeline.selectClip("snapshot-keys-clip");
                        w.openDetail(Workspace::DetailTab::clip);
                        timeline.grabKeyboardFocus();
                        w.keyPressed(juce::KeyPress('P'));
                        if (auto* roll = dynamic_cast<PianoRoll*>(juce::Component::getCurrentlyFocusedComponent()))
                            roll->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));
                    } },
                    { "warp-marker-editor", [](Workspace& w) {
                        if (w.controller().snapshot().project->tracks.contains("snapshot-keys")) {
                            w.controller().execute(project::Undo {});
                            const auto restored = w.controller().snapshot();
                            const auto clip = firstTrackClip(*restored.project);
                            if (clip != restored.project->audioClips.end()) w.timeline().selectClip(clip->first);
                            w.openDetail(Workspace::DetailTab::clip);
                        }
                        const auto source = w.controller().snapshot();
                        const auto clip = firstTrackClip(*source.project);
                        if (clip == source.project->audioClips.end()) return;
                        const auto length = clip->second.sourceLength.value;
                        const auto id = clip->first;
                        for (int quarter : { 1, 3 }) {
                            const auto frame = length * quarter / 4;
                            const auto current = w.controller().snapshot();
                            const auto seconds = project::audioClipSecondsAtSample(*current.project, current.project->audioClips.at(id), frame);
                            const auto beat = project::ticksAtSeconds(*current.project, seconds);
                            if (!beat || !w.controller().applyClipCommands(project::planWarpMarker(*current.project, id,
                                { clip->second.sourceOffset.value + frame }, beat), current)) {
                                juce::Logger::writeToLog("Warp pin failed at frame " + juce::String(static_cast<juce::int64>(frame))
                                    + tr(" · ") + w.controller().status());
                                return;
                            }
                        }
                        auto* button = findButton(w, tr("Warp 마커…"));
                        if (!button) { juce::Logger::writeToLog("Cannot find the manual warp button"); return; }
                        button->onClick();
                    }, [](Workspace& w) {
                        auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::ModalComponentManager::getInstance()->getModalComponent(0));
                        if (!dialog) return false;
                        const auto source = w.controller().snapshot();
                        const auto clip = firstTrackClip(*source.project);
                        if (clip == source.project->audioClips.end()) return false;

                        const auto frame = clip->second.sourceLength.value / 2;
                        const auto pos = project::audioClipSecondsAtSample(*source.project, clip->second, frame);
                        const auto beat = project::ticksAtSeconds(*source.project, pos);
                        if (!beat) return false;

                        auto* frameField = dialog->getTextEditor("frame");
                        frameField->grabKeyboardFocus();
                        frameField->setText(juce::String(static_cast<juce::int64>(clip->second.sourceOffset.value + frame)));
                        auto* beatField = dialog->getTextEditor("beat");
                        beatField->grabKeyboardFocus();
                        beatField->setText(juce::String(1.0 + static_cast<double>(beat->value) / source.project->ticksPerQuarter - 0.125, 6));
                        return true;
                    } },
                    { "manual-warp", [](Workspace&) {
                        if (auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::ModalComponentManager::getInstance()->getModalComponent(0)))
                            dialog->getButton(tr("마커 적용"))->triggerClick();
                    }, [](Workspace& w) {
                        const auto source = w.controller().snapshot();
                        const auto clip = firstTrackClip(*source.project);
                        if (clip != source.project->audioClips.end() && clip->second.warp.size() == 5) {
                            const auto& centre = clip->second.warp[2];
                            const auto unwarped = clip->second.warp.back().beat.value / 2;
                            if (centre.beat.value == unwarped - source.project->ticksPerQuarter / 8) return true;
                        }
                        juce::Logger::writeToLog("Warp marker was not applied in clip " + juce::String(w.timeline().selectedClip())
                            + " (anchors " + juce::String(clip == source.project->audioClips.end() ? 0 : static_cast<int>(clip->second.warp.size()))
                            + ") " + w.controller().status());
                        return false;
                    } },
                    { "detail-mixer", [](Workspace& w) {
                        for (int mark = 0; mark < 3; ++mark) w.controller().execute(project::Undo {});
                        w.showSidebar(SidebarView::browser);
                        w.openDetail(Workspace::DetailTab::mixer);
                    }, [](Workspace& w) {
                        const auto track = w.timeline().selectedTrack();
                        const auto clips = w.timeline().selectedClips();
                        const juce::KeyPress sidebar('B', juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier, 0);
                        const juce::KeyPress detail('L', juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier, 0);
                        if (!w.keyPressed(sidebar) || w.sidebarView() != SidebarView::none
                            || !w.keyPressed(sidebar) || w.sidebarView() != SidebarView::browser
                            || !w.keyPressed(detail) || !w.keyPressed(detail)) return false;

                        auto viewMenu = w.getMenuForIndex(3, {});
                        for (juce::PopupMenu::MenuItemIterator entry(viewMenu); entry.next();) {
                            const auto& item = entry.getItem();
                            if (item.text.upToFirstOccurrenceOf("\t", false, false) == tr("믹서"))
                                return item.isTicked && w.timeline().selectedTrack() == track && w.timeline().selectedClips() == clips;
                        }
                        return false;
                    } },
                    { "detail-device", [](Workspace& w) { w.openDetail(Workspace::DetailTab::device); } },
                    { "detail-automation-empty", [](Workspace& w) {
                        w.openDetail(Workspace::DetailTab::automation);
                    } },
                    { "detail-automation-lane", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto source = controller.snapshot();
                        if (source.project->trackOrder.empty()) return;

                        const auto track = source.project->trackOrder.front();
                        controller.editAutomation(project::CreateAutomationLane {
                            "snapshot-volume", { project::AutomationTarget::trackGain, track, {} },
                            { { "first", { {}, -6.0 } }, { "middle", { { 1920 }, -2.0 } }, { "last", { { 3840 }, -8.0 } } }
                        }, source);
                    }, [](Workspace& w) {
                        const auto source = w.controller().snapshot();
                        return source.project->automation.contains("snapshot-volume");
                    } },
                    { "multitrack-recording", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        const auto source = w.controller().snapshot();
                        for (const auto& id : source.project->trackOrder)
                            if (source.project->tracks.at(id).kind == project::TrackKind::audio)
                                w.timeline().onTrackInput(id, false);
                    }, [](Workspace& w) {
                        const auto menu = w.getMenuForIndex(4, {});
                        for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text == tr("입력·녹음")) return entry.isTicked;
                        }
                        return false;
                    } },
                    { "cycle-recording", [](Workspace& w) {
                        w.controller().setPlaybackLoop({}, { 3840 });
                        w.controller().togglePunchRecording();
                    } },
                    { "linked-comping", [](Workspace& w) {
                        auto& projectController = w.controller();
                        const auto source = projectController.snapshot();
                        project::Apply edit;
                        for (const auto& [id, clip] : source.project->audioClips) {
                            const auto rate = source.project->assets.at(clip.assetHash).sampleRateHz;
                            project::TakeGroup group;
                            group.trackId = clip.trackId;
                            group.captureGroup = "snapshot-linked-capture";
                            group.takeOrder = { id + "-first", id + "-next", id + "-last" };
                            for (std::size_t index = 0; index < group.takeOrder.size(); ++index) {
                                const auto offset = static_cast<std::int64_t>(index) * rate;
                                const auto length = index == 2 ? rate / 2 : rate;
                                group.audioTakes.emplace(group.takeOrder[index], project::AudioClip {
                                    clip.trackId, clip.assetHash, {}, { offset }, { length } });
                            }
                            group.sections = {
                                { group.takeOrder[0], {}, { 480 } },
                                { group.takeOrder[1], { 480 }, { 1440 } },
                                { group.takeOrder[0], { 1440 }, { 1920 } }
                            };
                            edit.commands.emplace_back(project::Put<project::TakeGroup> { "snapshot-comp-" + id, std::move(group) });
                        }
                        projectController.execute(std::move(edit));
                        w.openDetail(Workspace::DetailTab::takes);
                        const auto selectLead = [&](const auto& self, juce::Component& parent) -> bool {
                            if (auto* choice = dynamic_cast<juce::ComboBox*>(&parent); choice && choice->getTitle() == tr("테이크 그룹")) {
                                for (int index = 0; index < choice->getNumItems(); ++index) {
                                    if (!choice->getItemText(index).startsWith(tr("리드 보컬 ·"))) continue;

                                    choice->setSelectedItemIndex(index, juce::sendNotificationSync);
                                    return true;
                                }
                            }
                            for (auto* child : parent.getChildren())
                                if (self(self, *child)) return true;

                            return false;
                        };
                        selectLead(selectLead, w);
                    } },
                    { "branch-picker", [](Workspace& w) {
                        const auto fixture = w.controller().snapshot();
                        if (!fixture.project->takeGroups.empty()) w.controller().execute(project::Undo {});
                        auto transport = w.controller().transportSettings();
                        transport.loop.reset();
                        transport.punch = false;
                        w.controller().restoreTransportSettings(transport);
                        const auto source = w.controller().snapshot();
                        for (const auto& id : source.project->trackOrder)
                            if (source.project->tracks.at(id).kind == project::TrackKind::audio)
                                w.timeline().onTrackInput(id, false);
                        w.showSidebar(SidebarView::sourceControl);
                        w.showBranchPicker();
                    } },
                    { "midi-loop-takes", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto source = controller.snapshot();
                        const project::Id track = "snapshot-midi-cycle-track";
                        auto order = source.project->trackOrder;
                        order.push_back(track);
                        project::Track midi;
                        midi.kind = project::TrackKind::midi;
                        midi.name = "루프 미디";
                        project::Apply edit { {
                            project::Put<project::Track> { track, midi },
                            project::Put<project::Route> { "snapshot-midi-cycle-output", { track, {} } },
                            project::SetTrackOrder { std::move(order) }
                        } };
                        for (int pass = 0; pass < 3; ++pass) {
                            const auto suffix = std::to_string(pass + 1);
                            const project::Ticks length { pass == 2 ? 960 : 3840 };
                            const auto patternId = "snapshot-midi-pass-" + suffix;
                            project::Pattern pattern { length, { { "snapshot-pass-note-" + suffix, { { 240 }, { 360 }, 52 + pass, 90 } } } };
                            edit.commands.emplace_back(project::Put<project::Pattern> { patternId, std::move(pattern) });
                            edit.commands.emplace_back(project::Put<project::MidiClip> {
                                "snapshot-recorded-pass-" + suffix, { track, patternId, {}, {}, length } });
                        }
                        const auto selection = project::groupMidiCycle(edit, { {}, { 3840 } }, "snapshot-midi-cycle");
                        if (selection && controller.execute(std::move(edit)) && controller.onTakesCommitted)
                            controller.onTakesCommitted({ *selection });
                    }, [](Workspace& w) {
                        const auto& groups = w.controller().snapshot().project->takeGroups;
                        const auto group = groups.find("snapshot-midi-cycle");
                        return group != groups.end() && group->second.takeOrder.size() == 3
                            && group->second.sections.front().takeId == group->second.takeOrder[1];
                    } },
                    { "command-palette", [](Workspace& w) {
                        if (w.controller().snapshot().project->takeGroups.contains("snapshot-midi-cycle"))
                            w.controller().execute(project::Undo {});
                        w.showCommandPalette();
                    } },
                    { "pad-sampler", [](Workspace& w) {
                        auto& projectController = w.controller();
                        projectController.addMidiTrack();
                        w.timeline().selectTrack(projectController.snapshot().project->trackOrder.back());
                        const auto menu = w.getMenuForIndex(4, {});
                        for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text == tr("미디·악기") && !entry.isTicked && entry.action) entry.action();
                        }
                    }, [](Workspace& w) {
                        for (auto* child : w.getChildren()) {
                            auto* viewport = dynamic_cast<juce::Viewport*>(child);
                            if (!viewport || !viewport->isVisible() || !viewport->getViewedComponent()) continue;
                            for (auto* control : viewport->getViewedComponent()->getChildren()) {
                                if (control->getTitle() != tr("MIDI 녹음 트랙")) continue;

                                viewport->setViewPositionProportionately(0, 1);
                                return true;
                            }
                        }
                        return false;
                    } },
                    { "pad-sampler-kick", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        juce::ListBox* files = nullptr;
                        juce::DragAndDropTarget* pad = nullptr;
                        std::vector<juce::Component*> remaining { &w };
                        while (!remaining.empty()) {
                            auto* component = remaining.back();
                            remaining.pop_back();
                            if (component->getName() == tr("오디오 파일")) files = dynamic_cast<juce::ListBox*>(component);
                            if (component->getComponentID() == "drum-pad-36") pad = dynamic_cast<juce::DragAndDropTarget*>(component);
                            for (auto* child : component->getChildren()) remaining.push_back(child);
                        }
                        if (!files || !files->getModel() || !pad) return;

                        for (int i = 0; i < files->getModel()->getNumRows(); ++i) {
                            juce::SparseSet<int> rows;
                            rows.addRange({ i, i + 1 });
                            const auto description = files->getModel()->getDragSourceDescription(rows);
                            if (!description.toString().endsWith("/Night Kick.wav")) continue;

                            juce::DragAndDropTarget::SourceDetails source(description, files, {});
                            if (pad->isInterestedInDragSource(source)) pad->itemDropped(source);
                            break;
                        }
                    }, [](Workspace& w) {
                        const auto source = w.controller().snapshot();
                        return source.project->tracks.at(w.timeline().selectedTrack()).drumPads.contains(36);
                    } },
                    { "pad-sampler-assigned", [this](Workspace& w) {
                        auto& projectController = w.controller();
                        projectController.assignPadSample(folder_.getChildFile("samples/Glass Loop.wav"),
                            w.timeline().selectedTrack(), 38, projectController.snapshot());
                    }, [](Workspace& w) {
                        const auto track = w.timeline().selectedTrack();
                        auto& projectController = w.controller();
                        const auto source = projectController.snapshot();
                        const auto& pads = source.project->tracks.at(track).drumPads;
                        if (pads.size() != 2 || pads.at(36).name != "Night Kick" || pads.at(38).name != "Glass Loop") return false;

                        projectController.clearPadSample(track, 36);
                        const auto cleared = projectController.snapshot();
                        return !cleared.project->tracks.at(track).drumPads.contains(36)
                            && projectController.execute(project::Undo {}) && *projectController.snapshot().project == *source.project;
                    } },
                    { "midi-monitored-performance", [](Workspace& w) {
                        auto& controller = w.controller();
                        controller.prepareKeyboard();
                        for (const auto& device : controller.midiDeviceChoices()) {
                            if (device.name == "Ayotbi Keyboard") {
                                controller.startMidiInput(device.id, w.timeline().selectedTrack(), false);
                                break;
                            }
                        }
                    }, [](Workspace& w) {
                        auto& controller = w.controller();
                        if (!controller.midiInputActive() || !controller.performanceKeyboardAvailable()) return false;

                        for (auto* child : w.getChildren()) {
                            auto* viewport = dynamic_cast<juce::Viewport*>(child);
                            if (!viewport || !viewport->isVisible() || !viewport->getViewedComponent()) continue;
                            for (auto* control : viewport->getViewedComponent()->getChildren()) {
                                auto* button = dynamic_cast<juce::TextButton*>(control);
                                if (!button || button->getButtonText() != tr("MIDI 입력 듣기")) continue;

                                viewport->setViewPosition(0, button->getY() - button->getHeight());
                                controller.sendKeyboardNote(36, 0.8f, true, KeyboardSource::pad);
                                return true;
                            }
                        }
                        return false;
                    } },
                    { "midi-recovered-performance", [](Workspace& w) {
                        auto& controller = w.controller();
                        controller.releaseKeyboardNotes(KeyboardSource::pad);
                        controller.recoverMidiPerformance();
                    }, [](Workspace& w) {
                        const auto source = w.controller().snapshot();
                        const auto track = w.timeline().selectedTrack();
                        const auto clip = std::ranges::find_if(source.project->midiClips, [&](const auto& item) {
                            return item.second.trackId == track;
                        });
                        if (clip == source.project->midiClips.end() || w.controller().midiInputActive()) return false;

                        w.showSidebar(SidebarView::browser);
                        w.timeline().selectClip(clip->first);
                        w.openDetail(Workspace::DetailTab::clip);
                        return true;
                    } },
                    { "vst3-presets", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        auto& projectController = w.controller();
                        projectController.addMidiTrack();
                        const auto track = projectController.snapshot().project->trackOrder.back();
                        w.timeline().selectTrack(track);
                        w.openDetail(Workspace::DetailTab::device);
                        projectController.scanInstrument(plugins::bundledSine(), track);
                    } },
                    { "automation-modes", [](Workspace& w) {
                        w.openDetail(Workspace::DetailTab::automation);
                        const auto selectTouch = [&](const auto& self, juce::Component& parent) -> bool {
                            if (auto* combo = dynamic_cast<juce::ComboBox*>(&parent); combo && combo->getTitle() == tr("오토메이션 기록 모드")) {
                                combo->setSelectedId(static_cast<int>(AutomationRecordMode::touch), juce::sendNotificationSync);
                                return true;
                            }
                            for (auto* child : parent.getChildren())
                                if (self(self, *child)) return true;

                            return false;
                        };
                        selectTouch(selectTouch, w);
                    } },
                    { "sidechain", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto target = controller.snapshot().project->trackOrder.at(1);
                        w.showSidebar(SidebarView::browser);
                        w.timeline().selectTrack(target);
                        w.openDetail(Workspace::DetailTab::device);
                        controller.scanEffect(juce::File(AYOTBI_TEST_SIDECHAIN_BUNDLE), target);
                    }, [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto source = controller.snapshot();
                        const auto& tracks = source.project->trackOrder;
                        const auto& chain = source.project->tracks.at(tracks.at(1)).pluginChain;
                        return !chain.empty() && controller.setPluginSidechain(chain.back(), tracks.front(), source);
                    } },
                    { "instrument-outputs", [](Workspace& w) {
                        auto& controller = w.controller();
                        controller.addMidiTrack();
                        const auto target = controller.snapshot().project->trackOrder.back();
                        w.showSidebar(SidebarView::browser);
                        w.timeline().selectTrack(target);
                        w.openDetail(Workspace::DetailTab::device);
                        controller.editRouting(project::CreateBus { "snapshot-aux", "snapshot-aux-out", "Aux Stereo" }, controller.snapshot());
                        controller.scanInstrument(juce::File(AYOTBI_TEST_MULTI_OUTPUT_BUNDLE), target);
                    }, [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto target = w.timeline().selectedTrack();
                        const auto source = controller.snapshot();
                        const auto& chain = source.project->tracks.at(target).pluginChain;
                        return !chain.empty() && controller.setInstrumentOutput(chain.front(), 1, "snapshot-aux", source);
                    } },
                    { "track-bounce", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto target = controller.snapshot().project->trackOrder.front();
                        w.showSidebar(SidebarView::browser);
                        w.timeline().selectTrack(target);
                        const auto safe = juce::Component::SafePointer<Workspace>(&w);
                        controller.bounceTracks({ target }, false, [safe](project::Id clip) {
                            if (!safe) return;

                            safe->timeline().selectClip(std::move(clip));
                            safe->openDetail(Workspace::DetailTab::clip);
                        });
                    } },
                    { "track-freeze", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto target = controller.snapshot().project->trackOrder.at(1);
                        w.showSidebar(SidebarView::browser);
                        w.timeline().selectTrack(target);
                        w.openDetail(Workspace::DetailTab::device);
                        controller.setTrackFrozen(target, true);
                    }, [](Workspace& w) {
                        const auto target = w.timeline().selectedTrack();
                        return w.controller().snapshot().project->tracks.at(target).frozen.has_value();
                    } },
                    { "lossless-render-output", [](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        const auto projectMenu = w.getMenuForIndex(0, {});
                        for (juce::PopupMenu::MenuItemIterator item(projectMenu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text == tr("오디오 내보내기·청취") && entry.action) entry.action();
                        }
                        const auto selectFlac = [&](const auto& self, juce::Component& component) -> void {
                            if (auto* choice = dynamic_cast<juce::ComboBox*>(&component);
                                choice && choice->getTitle() == tr("오디오 파일 포맷")) {
                                choice->setSelectedId(3, juce::sendNotificationSync);
                                return;
                            }

                            for (auto* child : component.getChildren()) self(self, *child);
                        };
                        selectFlac(selectFlac, w);
                    } },
                    { "mixing-delivery-stems", [](Workspace& w) {
                        auto& controller = w.controller();
                        controller.editRouting(project::CreateBus { "mixing-fixture-return", "mixing-fixture-out",
                            "리버브 리턴" }, controller.snapshot());
                    }, [](Workspace& w) {
                        if (w.controller().busy()
                            || !w.controller().snapshot().project->tracks.contains("mixing-fixture-return")) return false;

                        const auto select = [](const auto& self, juce::Component& component, const char* title, int id) -> bool {
                            if (auto* choice = dynamic_cast<juce::ComboBox*>(&component);
                                choice && choice->getTitle() == tr(title)) {
                                if (choice->getNumItems() < id) return false;
                                choice->setSelectedId(id, juce::sendNotificationSync);
                                return true;
                            }

                            for (auto* child : component.getChildren()) {
                                if (self(self, *child, title, id)) return true;
                            }
                            return false;
                        };
                        return select(select, w, "트랙별 파일 선택", 3)
                            && select(select, w, "원음·처리음 트랙", 1)
                            && select(select, w, "리턴 버스", 1);
                    } },
                    { "render-listening", [this](Workspace& w) {
                        originalSong_ = w.controller().folder();
                        project::RenderSettings settings;
                        settings.format = project::RenderFormat::flac;
                        settings.endSeconds = 1.0;
                        w.controller().saveAndExportAudio(settings, folder_);
                    }, [](Workspace& w) {
                        auto& controller = w.controller();
                        if (!controller.lastRenderFolder().getChildFile("render.json").existsAsFile()) return false;
                        controller.openRenderedProject(controller.lastRenderFolder());
                        return controller.busy();
                    } },
                    { "workspace-layouts", [this](Workspace& w) {
                        w.controller().open(originalSong_);
                    }, [this](Workspace& w) {
                        if (w.controller().renderListening() || w.controller().folder() != originalSong_) return false;
                        w.showSidebar(SidebarView::browser);
                        w.openDetail(Workspace::DetailTab::mixer);
                        const auto menu = w.getMenuForIndex(3, {});
                        for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text == tr("작업 화면 세트…") && entry.action) entry.action();
                        }
                        return true;
                    } },
                    { "project-templates", [](Workspace& w) {
                        const auto menu = w.getMenuForIndex(0, {});
                        for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text.upToFirstOccurrenceOf("\t", false, false) == tr("프로젝트 템플릿…") && entry.action) entry.action();
                        }
                    } },
                    { "unused-media-archive", [](Workspace& w) {
                        auto& controller = w.controller();
                        const auto& model = *controller.snapshot().project;
                        if (model.assets.empty()) return;

                        const auto original = controller.audioFile(model.assets.begin()->first);
                        juce::MemoryBlock bytes;
                        if (!original.loadFileAsData(bytes) || bytes.getSize() <= 44) return;

                        auto* data = static_cast<char*>(bytes.getData());
                        data[bytes.getSize() - 1] ^= 1;
                        juce::TemporaryFile orphan(".wav");
                        if (!orphan.getFile().replaceWithData(data, bytes.getSize())) return;

                        storage::ProjectStore store(storage::filePath(controller.folder()));
                        auto imported = store.importContent(storage::ContentKind::audio, storage::filePath(orphan.getFile()));
                        if (!std::holds_alternative<std::string>(imported)) return;

                        const auto target = juce::Component::SafePointer<Workspace>(&w);
                        controller.updateUnusedMedia(UnusedMediaAction::quarantine, {}, [target](auto items) {
                            if (!target || !std::holds_alternative<std::vector<storage::ArchivedAudio>>(items)) return;

                            const auto menu = target->getMenuForIndex(0, {});
                            for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                                const auto& entry = item.getItem();
                                if (entry.text == tr("미사용 미디어 보관함") && entry.action) entry.action();
                            }
                        });
                    } },
                    { "missing-media", [portable = folder_.getChildFile("portable-snapshot")](Workspace& w) {
                        w.showSidebar(SidebarView::browser);
                        w.controller().packProject(portable);
                    }, [portable = folder_.getChildFile("portable-snapshot")](Workspace& w) {
                        storage::ProjectStore store(storage::filePath(portable));
                        const auto project = store.load();
                        const auto* packed = std::get_if<storage::StoredProject>(&project);
                        if (!packed || packed->project.audioClips.empty()) return false;

                        const auto& hash = packed->project.audioClips.begin()->second.assetHash;
                        if (!storage::juceFile(store.contentPath(storage::ContentKind::audio, hash)).deleteFile()) return false;

                        w.controller().open(portable);
                        return w.controller().busy();
                    } },
                    { "compare-editor", [](Workspace& w) { w.showSidebar(SidebarView::sourceControl); w.showComparison(); } },
                    { "missing-vst3", [this](Workspace& w) {
                        const auto shared = folder_.getChildFile("shared-song");
                        saveMissingPluginSong(shared);
                        w.controller().open(shared);
                    } },
                    { "independent-stems", [](Workspace& w) {
                        const auto menu = w.getMenuForIndex(0, {});
                        for (juce::PopupMenu::MenuItemIterator item(menu); item.next();) {
                            const auto& entry = item.getItem();
                            if (entry.text == tr("오디오 내보내기·청취") && entry.action) entry.action();
                        }
                        const auto chooseStems = [](auto&& self, juce::Component& parent) -> void {
                            if (auto* box = dynamic_cast<juce::ComboBox*>(&parent); box && box->getTitle() == tr("트랙별 파일 선택")) {
                                for (int i = 0; i < box->getNumItems(); ++i)
                                    if (box->getItemText(i).startsWith(tr("정상 스템만")))
                                        box->setSelectedId(box->getItemId(i), juce::sendNotificationSync);
                            }
                            for (auto* child : parent.getChildren()) self(self, *child);
                        };
                        chooseStems(chooseStems, w);
                    } },

                };
                phase_ = Phase::capturing;
                return;
            case Phase::capturing:
                capture();
                return;
        }
    }

    void captureRegionDrop()
    {
        auto& timeline = workspace_->timeline();
        const auto source = workspace_->controller().snapshot();
        if (source.project->audioClips.empty()) return;

        const auto clipOnFirstTrack = std::ranges::find_if(source.project->audioClips, [&](const auto& entry) {
            return entry.second.trackId == source.project->trackOrder.front();
        });
        if (clipOnFirstTrack == source.project->audioClips.end()) return;

        const auto& clip = clipOnFirstTrack->second;
        const auto beginX = static_cast<float>(Timeline::headerWidth + timeline.zoom()
            * project::secondsAtTicks(*source.project, clip.position) + 24);
        const auto beginY = static_cast<float>(timeline.trackTop(0) + timeline.trackHeightAt(0) / 2);
        const juce::Point<float> begin { beginX, beginY };
        const juce::Point<float> end { beginX + 144,
            static_cast<float>(timeline.trackTop(source.project->trackOrder.size()) + 36) };
        const auto now = juce::Time::getCurrentTime();
        const auto event = [&](juce::Point<float> point) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), point,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &timeline, &timeline, now, begin, now, 1, point != begin);
        };
        if (waitTicks_ == 0) {
            timeline.mouseDown(event(begin));
            timeline.mouseDrag(event(end));
            (void)workspace_->createComponentSnapshot(workspace_->getLocalBounds());
        }

        // Give the thumbnail cache time to repaint the fixture's waveforms.
        if (++waitTicks_ <= 5) return;

        const auto save = [&](const char* name) {
            const auto image = workspace_->createComponentSnapshot(workspace_->getLocalBounds());
            const auto file = output_.getChildFile(name);
            file.deleteFile();
            juce::FileOutputStream stream(file);
            return stream.openedOk() && juce::PNGImageFormat().writeImageToStream(image, stream);
        };
        const bool previewSaved = save("region-drop-preview.png");
        timeline.mouseUp(event(end));
        finish(previewSaved && save("region-drop-result.png"), "Saved region drop preview and result");
    }

    void captureAssistant()
    {
        const auto source = workspace_->controller().snapshot();
        const auto track = source.project->trackOrder.front();
        const auto gainDb = source.project->tracks.at(track).gainDb;
        const auto report = [](Workspace& w, const juce::String& text) {
            const auto* output = findTextEditor(w, "ai-edit-output");
            return output && output->getText().contains(text);
        };
        const auto currentGain = [track](Workspace& w) { return w.controller().snapshot().project->tracks.at(track).gainDb; };
        shots_ = {
            { "ai-edit-preview", [track](Workspace& w) {
                w.timeline().selectTrack(track);
                if (auto* button = findButton(w, tr("AI 채팅"))) button->triggerClick();
            }, {}, [=, submitted = false](Workspace& w) mutable {
                auto* input = findTextEditor(w, "ai-edit-input");
                if (!submitted && input && input->isEnabled() && input->onReturnKey) {
                    submitted = true;
                    input->setText(tr("선택한 보컬을 3dB 내려줘"), false);
                    input->onReturnKey();
                }

                return report(w, tr("→")) && currentGain(w) == gainDb;
            } },
            { "ai-edit-applied", [](Workspace& w) {
                if (auto* apply = findButton(w, tr("적용"))) apply->triggerClick();
            }, {}, [=](Workspace& w) {
                return report(w, tr("편집을 적용했습니다.")) && currentGain(w) == gainDb - 3.0;
            } },
            { "ai-edit-undone", [](Workspace& w) {
                const auto* output = findTextEditor(w, "ai-edit-output");
                if (output != nullptr) {
                    auto* panel = output->getParentComponent();
                    if (auto* undo = findButton(*panel, tr("실행 취소"))) undo->triggerClick();
                }
            }, {}, [=](Workspace& w) {
                return report(w, tr("편집을 되돌렸습니다.")) && currentGain(w) == gainDb;
            } },
        };
        phase_ = Phase::capturing;
    }

    void resizeDetail(int delta)
    {
        for (auto* component : workspace_->getChildren()) {
            auto* handle = dynamic_cast<ResizeHandle*>(component);
            if (!handle || !handle->isVisible() || handle->getHeight() != 6) continue;

            handle->onDragStart();
            handle->onDrag(delta);
            break;
        }
    }

    void capture()
    {
        static constexpr std::array sizes {
            std::pair { 1100, 620 }, std::pair { 1440, 864 }, std::pair { 1460, 760 }, std::pair { 2560, 1440 }
        };

        if (workspace_->controller().busy()) return;
        if (waitTicks_ > 0) { --waitTicks_; return; }

        if (shot_ >= shots_.size()) {
            finish(true, "UI snapshots written to " + output_.getFullPathName());
            return;
        }

        auto& shot = shots_[shot_];
        if (size_ == 0 && !prepared_) {
            QuickPick::closeAll(*workspace_);
            shot.prepare(*workspace_);
            if (shot.name == "detail-automation-empty") resizeDetail(-260);
            prepared_ = true;
            workspace_->setSize(sizes[0].first, sizes[0].second);
            waitTicks_ = 15;
            return;
        }

        if (shot.afterLoad) {
            const auto setup = std::exchange(shot.afterLoad, {});
            if (!setup(*workspace_)) {
                finish(false, "Cannot set up snapshot " + shot.name);
                return;
            }

            waitTicks_ = 4;
            return;
        }

        const auto [width, height] = sizes[size_];
        if (workspace_->getWidth() != width || workspace_->getHeight() != height) {
            workspace_->setSize(width, height);
            waitTicks_ = 4;
            return;
        }

        if (shot.ready && !shot.ready(*workspace_)) return;

        auto image = workspace_->createComponentSnapshot(workspace_->getLocalBounds(), true, 1.0f);
        if (shot.name == "warp-marker-editor") {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::ModalComponentManager::getInstance()->getModalComponent(0));
            if (!dialog) { finish(false, "Warp marker editor closed before capture"); return; }

            image = dialog->createComponentSnapshot(dialog->getLocalBounds());
        }
        const auto file = output_.getChildFile(shot.name + "-" + juce::String(width) + "x" + juce::String(height) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream(file);
        if (!stream.openedOk() || !juce::PNGImageFormat().writeImageToStream(image, stream)) {
            finish(false, "Cannot write " + file.getFullPathName());
            return;
        }

        lastCaptureProgressMs_ = juce::Time::getMillisecondCounterHiRes();
        if (++size_ == sizes.size()) {
            if (shot.name == "detail-automation-lane") {
                resizeDetail(260);
                workspace_->openDetail(Workspace::DetailTab::device);
                workspace_->controller().execute(project::Undo {});
            }
            size_ = 0;
            prepared_ = false;
            ++shot_;
        }
    }

    void finish(bool passed, juce::String report)
    {
        stopTimer();
        if (completion_) {
            auto completion = std::move(completion_);
            completion(passed, std::move(report));
        }
    }

    juce::File output_;
    std::function<void(bool, juce::String)> completion_;
    juce::File folder_, originalSong_;
    std::unique_ptr<Workspace> workspace_;
    Phase phase_ = Phase::startup;
    std::vector<Shot> shots_;
    std::size_t shot_ = 0, size_ = 0;
    bool prepared_ = false;
    int waitTicks_ = 0;
    double lastCaptureProgressMs_ = juce::Time::getMillisecondCounterHiRes();
};

}

std::unique_ptr<juce::Timer> startUiSnapshot(juce::File output, std::function<void(bool, juce::String)> completion)
{
    return std::make_unique<UiSnapshot>(std::move(output), std::move(completion));
}

}
