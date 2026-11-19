#include "TrackFolderEdit.h"
#include "AudioClipEdit.h"
#include "MidiEdit.h"
#include "TakeEdit.h"

#include <algorithm>
#include <iterator>
#include <limits>

namespace ayotbi::project {
namespace {

template <class Visitor>
void visitParents(const Project& project, std::optional<Id> folder, const Visitor& visit)
{
    while (folder) {
        const auto& entry = project.trackFolders.at(*folder);
        if (!visit(*folder, entry)) return;

        folder = entry.parentId;
    }
}

ValidationIssues missing(const Id& id, const char* kind)
{
    return { { id, "missing_object", kind } };
}

std::optional<Id> linkedFolder(const Project& project, const Id& track)
{
    std::optional<Id> group;
    visitParents(project, project.tracks.at(track).folderId, [&](const Id& id, const TrackFolder& folder) {
        if (folder.linkedEditing) group = id;
        return true;
    });
    return group;
}

}

std::vector<TrackRow> arrangementTrackRows(const Project& project)
{
    using Children = std::vector<std::pair<Id, bool>>;
    std::map<std::optional<Id>, Children> children;
    std::map<Id, std::size_t> slot;
    for (std::size_t index = 0; index < project.trackOrder.size(); ++index) {
        const auto& track = project.trackOrder[index];
        const auto& folder = project.tracks.at(track).folderId;
        children[folder].emplace_back(track, false);
        slot.emplace(track, index);
        visitParents(project, folder, [&](const Id& id, const TrackFolder&) {
            return slot.try_emplace(id, index).second;
        });
    }
    for (const auto& [id, folder] : project.trackFolders) {
        children[folder.parentId].emplace_back(id, true);
        slot.try_emplace(id, std::numeric_limits<std::size_t>::max());
    }
    for (auto& [parent, entries] : children) {
        (void)parent;
        std::ranges::stable_sort(entries, {}, [&](const auto& entry) { return slot.at(entry.first); });
    }

    std::vector<TrackRow> rows;
    const auto append = [&](const auto& self, const std::optional<Id>& parent, int depth) -> void {
        const auto found = children.find(parent);
        if (found == children.end()) return;

        for (const auto& [id, isFolder] : found->second) {
            rows.push_back({ id, depth, isFolder });
            if (isFolder && !project.trackFolders.at(id).collapsed) self(self, id, depth + 1);
        }
    };
    append(append, std::nullopt, 0);
    return rows;
}

std::vector<Id> tracksInFolder(const Project& project, const Id& folder)
{
    std::vector<Id> tracks;
    for (const auto& track : project.trackOrder)
        visitParents(project, project.tracks.at(track).folderId, [&](const Id& id, const TrackFolder&) {
            if (folder != id) return true;

            tracks.push_back(track);
            return false;
        });
    return tracks;
}

ClipEditPlan setTrackFolder(const Project& project, const Id& trackId, std::optional<Id> folder)
{
    const auto found = project.tracks.find(trackId);
    if (found == project.tracks.end()) return missing(trackId, "Track does not exist");
    if (folder && !project.trackFolders.contains(*folder)) return missing(*folder, "Track folder does not exist");

    auto track = found->second;
    track.folderId = std::move(folder);
    return Apply { { Put<Track> { trackId, std::move(track), PutMode::replace } } };
}

ClipEditPlan removeTrackFolder(const Project& project, const Id& folder)
{
    const auto found = project.trackFolders.find(folder);
    if (found == project.trackFolders.end()) return missing(folder, "Track folder does not exist");

    const auto& parent = found->second.parentId;
    Apply edit;
    for (const auto& [id, child] : project.trackFolders) {
        if (child.parentId != folder) continue;

        auto folderToMove = child;
        folderToMove.parentId = parent;
        edit.commands.emplace_back(Put<TrackFolder> { id, std::move(folderToMove), PutMode::replace });
    }
    for (const auto& [id, child] : project.tracks) {
        if (child.folderId != folder) continue;

        auto track = child;
        track.folderId = parent;
        edit.commands.emplace_back(Put<Track> { id, std::move(track), PutMode::replace });
    }
    edit.commands.emplace_back(Erase<TrackFolder> { folder });
    return edit;
}

std::set<Id> linkedClips(const Project& project, const Id& anchor)
{
    std::set<Id> selection;
    const auto select = [&](const auto& clip) {
        selection.insert(anchor);
        const auto folder = linkedFolder(project, clip.trackId);
        if (!folder) return;

        const auto members = tracksInFolder(project, *folder);
        const std::set<Id> tracks(members.begin(), members.end());
        const auto append = [&](const auto& entries) {
            for (const auto& [id, entry] : entries)
                if (entry.position == clip.position && tracks.contains(entry.trackId))
                    selection.insert(id);
        };
        append(project.audioClips);
        append(project.midiClips);
    };
    if (const auto audio = project.audioClips.find(anchor); audio != project.audioClips.end()) select(audio->second);
    else if (const auto midi = project.midiClips.find(anchor); midi != project.midiClips.end()) select(midi->second);

    return selection;
}

ClipEditPlan splitClipsAt(const Project& project, const std::set<Id>& clips, Ticks position, const std::function<Id()>& newId)
{
    if (clips.empty()) return ValidationIssues { { "clips", "empty_selection", "Select clips to split" } };

    Apply edit;
    std::map<Id, std::size_t> splitPatterns;
    for (const auto& id : clips) {
        auto plan = project.audioClips.contains(id)
            ? planAudioClipEdit(project, SplitAudioClip { id, newId(), position })
            : planMidiEdit(project, SplitMidiClip { id, newId(), newId(), newId(), position });
        if (const auto* error = std::get_if<ValidationIssues>(&plan)) return *error;

        const auto midi = project.midiClips.find(id);
        if (midi != project.midiClips.end() && !midi->second.loop) ++splitPatterns[midi->second.patternId];

        auto& commands = std::get<Apply>(plan).commands;
        edit.commands.insert(edit.commands.end(), std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
    }
    for (const auto& [pattern, count] : splitPatterns) {
        if (count < 2) continue; // The single-clip planner already removes its own unused pattern.

        const auto uses = std::ranges::count_if(project.midiClips, [&](const auto& entry) {
            return entry.second.patternId == pattern;
        });
        if (static_cast<std::size_t>(uses) == count && !usedByTake(project, pattern))
            edit.commands.emplace_back(Erase<Pattern> { pattern });
    }
    return edit;
}

}
