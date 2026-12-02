#pragma once

#include "ClipSelection.h"
#include "TakeEdit.h"

namespace ayotbi::project {

enum class SongFormAction { insert, remove, duplicate, move };

struct SongFormEdit {
    SongFormAction action;
    TakeRange range;
    Ticks destination;
};

[[nodiscard]] ClipEditPlan planSongFormEdit(const Project&, const SongFormEdit&, const std::function<Id()>& newId);
[[nodiscard]] ClipEditPlan planPrependBars(const Project&, int bars, const std::function<Id()>& newId);

}
