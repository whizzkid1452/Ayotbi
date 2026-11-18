#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {

// The document's musical positions are quarter-note ticks in every meter.
class ProjectEngineBehaviour : public tracktion::engine::EngineBehaviour {
public:
    bool lengthOfOneBeatDependsOnTimeSignature() override { return false; }
};

}
