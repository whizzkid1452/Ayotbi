#pragma once

#include "control/EditCommands.h"

namespace ayotbi::desktop {

class DesktopController;
class Timeline;

class ControlCommands final {
public:
    ControlCommands(DesktopController&, Timeline&);

    nlohmann::json dispatch(std::string_view method, const nlohmann::json&);
    [[nodiscard]] nlohmann::json assistantContext() const;

private:
    struct PreparedEdit {
        nlohmann::json intent;
        project::EditRequest request;
        std::string ticket;
    };

    nlohmann::json context(const nlohmann::json&) const;
    nlohmann::json preview(const nlohmann::json&);
    nlohmann::json apply(const nlohmann::json&);
    nlohmann::json history(const nlohmann::json&, project::EditAction);

    DesktopController& controller_;
    Timeline& timeline_;
    project::Id preparedGeneration_;
    std::map<project::Id, PreparedEdit> prepared_;
    std::map<project::Id, std::string> completedTickets_;
};

}
