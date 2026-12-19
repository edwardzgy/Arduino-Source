/*  User Script Runner
 *
 *  From: https://github.com/PokemonAutomation/
 *
 */

#ifndef PokemonAutomation_PokemonPokopia_UserScriptRunner_H
#define PokemonAutomation_PokemonPokopia_UserScriptRunner_H

#include "Common/Cpp/Options/ButtonOption.h"
#include "Common/Cpp/Options/EnumDropdownOption.h"
#include "Common/Cpp/Options/PathOption.h"
#include "Common/Cpp/Options/StringOption.h"
#include "Common/Cpp/Options/TextEditOption.h"
#include "CommonFramework/Notifications/EventNotificationsTable.h"
#include "NintendoSwitch/NintendoSwitch_SingleSwitchProgram.h"
#include "NintendoSwitch/Options/NintendoSwitch_GoHomeWhenDoneOption.h"

namespace PokemonAutomation{

template <typename Type> class ControllerContext;

namespace NintendoSwitch{

class ProController;
using ProControllerContext = ControllerContext<ProController>;

namespace PokemonPokopia{


class UserScriptRunner_Descriptor : public SingleSwitchProgramDescriptor{
public:
    UserScriptRunner_Descriptor();

    class Stats;
    virtual std::unique_ptr<StatsTracker> make_stats() const override;
};


class UserScriptRunner
    : public SingleSwitchProgramInstance
    , private ButtonListener
{
public:
    using Descriptor = UserScriptRunner_Descriptor;
    ~UserScriptRunner();
    UserScriptRunner();

    virtual void program(SingleSwitchProgramEnvironment& env, ProControllerContext& context) override;

private:
    virtual void on_press(ButtonCell& button) override;

private:
    enum class ScriptSource{
        EXTERNAL_FILE,
        INLINE_EDITOR,
    };

    DeferredStopButtonOption STOP_AFTER_CURRENT;
    EnumDropdownOption<ScriptSource> SCRIPT_SOURCE;
    PathOption SCRIPT_PATH;
    ButtonOption CREATE_STARTER_BUTTON;
    StringOption PYTHON_EXECUTABLE;
    StringOption SCRIPT_ARGS;
    TextEditOption INLINE_SCRIPT;
    GoHomeWhenDoneOption GO_HOME_WHEN_DONE;

    EventNotificationOption NOTIFICATION_STATUS_UPDATE;
    EventNotificationsOption NOTIFICATIONS;
};



}
}
}
#endif
