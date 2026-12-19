/*  Daily Farmer
 *
 *  From: https://github.com/PokemonAutomation/
 *
 */

#ifndef PokemonAutomation_PokemonPokopia_DailyFarmer_H
#define PokemonAutomation_PokemonPokopia_DailyFarmer_H

#include "Common/Cpp/DateTime.h"
#include "Common/Cpp/Options/SimpleIntegerOption.h"
#include "Common/Cpp/Options/ButtonOption.h"
#include "CommonFramework/Notifications/EventNotificationsTable.h"
#include "NintendoSwitch/NintendoSwitch_SingleSwitchProgram.h"
#include "NintendoSwitch/Options/NintendoSwitch_GoHomeWhenDoneOption.h"

namespace PokemonAutomation{

template <typename Type> class ControllerContext;

namespace NintendoSwitch{

class ProController;
using ProControllerContext = ControllerContext<ProController>;

namespace PokemonPokopia{


class DailyFarmer_Descriptor : public SingleSwitchProgramDescriptor{
public:
    DailyFarmer_Descriptor();

    class Stats;
    virtual std::unique_ptr<StatsTracker> make_stats() const override;
};

enum class DateSkipMode{
    NEXT_FRIDAY,
    TOMMORROW,
    SMART_STAMP_CYCLE
};

enum class StayInPCStampResult{
    STAMP_ADDED,
    FULL_CARD_COMPLETED,
    CARD_ALREADY_FULL,
};

class DailyFarmer : public SingleSwitchProgramInstance{
public:
    using Descriptor = DailyFarmer_Descriptor;
    DailyFarmer();

    virtual void program(SingleSwitchProgramEnvironment& env, ProControllerContext& context) override;

private:
    // Go from in game to the date change menu
    void go_to_date_menu(SingleSwitchProgramEnvironment& env, ProControllerContext& context);

    // Go to date menu and change the switch date and return to the game
    // Either skip to the next Friday, next day, or smart Fri->Tue(+1)/Tue->Fri(+3) stamp cycle
    void date_skip(SingleSwitchProgramEnvironment& env, ProControllerContext& context, DateSkipMode mode);

    // Add today's stamp to the stamp collection
    // Exit the PC when done (legacy overworld mode)
    void add_todays_stamp(SingleSwitchProgramEnvironment& env, ProControllerContext& context);

    // Stay-in-PC mode: wait for new date refresh, open Stamp Card from PC Main Menu, handle Friday
    // payout & 5th-stamp full-card dialogs, verify stamp actually succeeded, and return safely to
    // PC Main Menu without ever exiting the PC.
    StayInPCStampResult collect_stamp_stay_in_pc(SingleSwitchProgramEnvironment& env, ProControllerContext& context);

private:
    DeferredStopButtonOption STOP_AFTER_CURRENT;
    SimpleIntegerOption<uint32_t> NUM_SKIPS;
    BooleanCheckBoxOption STAY_IN_PC;
    SimpleIntegerOption<uint32_t> POST_RETURN_DELAY_MS;
    BooleanCheckBoxOption COLLECT_STAMPS;
    GoHomeWhenDoneOption GO_HOME_WHEN_DONE;

    EventNotificationOption NOTIFICATION_STATUS_UPDATE;
    EventNotificationsOption NOTIFICATIONS;
};



}
}
}
#endif
