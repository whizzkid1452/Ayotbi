#pragma once
#include "project/AutomationEdit.h"
#include <tracktion_engine/tracktion_engine.h>

namespace ayotbi::engine {
[[nodiscard]] tracktion::engine::AutomatableParameter::Ptr automationParameter(tracktion::engine::Edit&, const project::AutomationAddress&);
void configureAutomation(tracktion::engine::Edit&, const project::Project&);
class AutomationWrite final {
public:
    AutomationWrite(tracktion::engine::Edit&, project::AutomationAddress);
    ~AutomationWrite();
    AutomationWrite(const AutomationWrite&) = delete;
    AutomationWrite& operator=(const AutomationWrite&) = delete;
    void setValue(double);
private:
    project::AutomationAddress address_;
    tracktion::engine::AutomatableParameter::Ptr parameter_;
    float previous_;
    bool bypass_;
};
}
