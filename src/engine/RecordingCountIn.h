#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {

enum class RecordingCountIn { off = 1, oneBar, twoBars };

[[nodiscard]] inline tracktion::engine::Edit::CountIn countInMode(RecordingCountIn countIn, bool record)
{
    using Mode = tracktion::engine::Edit::CountIn;
    if (!record) return Mode::none;

    switch (countIn) {
        case RecordingCountIn::oneBar: return Mode::oneBar;
        case RecordingCountIn::twoBars: return Mode::twoBar;
        case RecordingCountIn::off: return Mode::none;
    }
    return Mode::none;
}

}
