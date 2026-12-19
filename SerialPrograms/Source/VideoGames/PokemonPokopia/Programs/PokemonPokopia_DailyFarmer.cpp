/*  Daily Farmer
 *
 *  From: https://github.com/PokemonAutomation/
 *
 */

//#include "CommonFramework/Logging/Logger.h"
#include <chrono>
#include <format>
#include <string>
#include "CommonFramework/Exceptions/OperationFailedExceptionWithScreenshot.h"
#include "CommonFramework/VideoPipeline/VideoFeed.h"
#include "CommonFramework/ProgramStats/StatsTracking.h"
#include "CommonFramework/Tools/ErrorDumper.h"
#include "CommonFramework/Notifications/ProgramNotifications.h"
#include "CommonTools/Async/InferenceRoutines.h"
#include "CommonTools/Images/SolidColorTest.h"
#include "CommonTools/StartupChecks/VideoResolutionCheck.h"
#include "NintendoSwitch/NintendoSwitch_Settings.h"
#include "NintendoSwitch/Commands/NintendoSwitch_Commands_PushButtons.h"
#include "NintendoSwitch/Programs/NintendoSwitch_GameEntry.h"
#include "NintendoSwitch/Programs/DateSpam/NintendoSwitch_HomeToDateTime.h"
#include "NintendoSwitch/Programs/DateManip/NintendoSwitch_DateManip.h"
#include "VideoGames/PokemonPokopia/Inference/PokemonPokopia_PCDetection.h"
#include "Pokemon/Pokemon_Strings.h"

#include "VideoGames/PokemonPokopia/Programs/PokemonPokopia_PCNavigation.h"
#include "VideoGames/PokemonPokopia/Programs/PokemonPokopia_DailyFarmer.h"

namespace PokemonAutomation{
namespace NintendoSwitch{
namespace PokemonPokopia{

using namespace Pokemon;

namespace{

// Detects the indigo-blue bottom dialog shown when completing the 5th stamp of the week
// (e.g. "5 stamps collected! Redeem during ..." / "You can re-stamp before ...").
// Measured RGB=[57, 68, 158] -> color ratio (0.203, 0.239, 0.558), stddev ~ 0.3.
class FullCardDialogDetector : public StaticScreenDetector{
public:
    FullCardDialogDetector(Color color = COLOR_RED)
        : m_color(color)
        , m_box(0.195000, 0.830000, 0.022500, 0.130000)
    {}

    virtual void make_overlays(VideoOverlaySet& items) const override{
        items.add(m_color, m_box);
    }

    virtual bool detect(const ImageViewRGB32& screen) override{
        return is_solid(
            extract_box_reference(screen, m_box),
            {0.203, 0.239, 0.558},
            0.15,
            10.0
        );
    }

private:
    const Color m_color;
    const ImageFloatBox m_box;
};

class FullCardDialogWatcher : public DetectorToFinder<FullCardDialogDetector>{
public:
    FullCardDialogWatcher(
        Color color = COLOR_RED,
        std::chrono::milliseconds hold_duration = std::chrono::milliseconds(200)
    )
        : DetectorToFinder("FullCardDialogWatcher", hold_duration, color)
    {}
};

bool is_on_pc_main_menu(ConsoleHandle& console){
    const ImageFloatBox boxes[] = {
        PC_STAMP_CARD_BOX,
        PC_PALETTE_STAMP_CARD_BOX,
        PC_CHALLENGES_BOX,
        PC_SHOP_BOX,
        PC_LINK_PLAY_BOX,
        PC_GET_ITEMS_BOX,
        PC_PALETTE_LINK_PLAY_BOX,
        PC_PALETTE_GET_ITEMS_BOX,
        PC_PALETTE_APPRAISE_BOX,
    };
    VideoSnapshot screen = console.video().snapshot();
    for (const ImageFloatBox& box : boxes){
        SelectionArrowDetector detector(
            COLOR_YELLOW, &console.overlay(),
            SelectionArrowType::DOWN,
            box
        );
        if (detector.detect(screen)){
            return true;
        }
    }
    return false;
}

bool wait_for_pc_main_menu(
    ConsoleHandle& console,
    ProControllerContext& context,
    std::chrono::milliseconds timeout
){
    SelectionArrowWatcher stamp_card(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_STAMP_CARD_BOX, 150ms);
    SelectionArrowWatcher palette_stamp_card(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_PALETTE_STAMP_CARD_BOX, 150ms);
    SelectionArrowWatcher challenges(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_CHALLENGES_BOX, 150ms);
    SelectionArrowWatcher shop(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_SHOP_BOX, 150ms);
    SelectionArrowWatcher link_play(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_LINK_PLAY_BOX, 150ms);
    SelectionArrowWatcher get_items(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_GET_ITEMS_BOX, 150ms);
    SelectionArrowWatcher palette_link_play(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_PALETTE_LINK_PLAY_BOX, 150ms);
    SelectionArrowWatcher palette_get_items(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_PALETTE_GET_ITEMS_BOX, 150ms);
    SelectionArrowWatcher palette_appraise(COLOR_YELLOW, &console.overlay(), SelectionArrowType::DOWN, PC_PALETTE_APPRAISE_BOX, 150ms);

    int ret = wait_until(
        console, context,
        timeout,
        {
            stamp_card,
            palette_stamp_card,
            challenges,
            shop,
            link_play,
            get_items,
            palette_link_play,
            palette_get_items,
            palette_appraise,
        }
    );
    return ret >= 0;
}

} // namespace


DailyFarmer_Descriptor::DailyFarmer_Descriptor()
    : SingleSwitchProgramDescriptor(
        "PokemonPokopia:DailyFarmer",
        STRING_POKEMON + " Pokopia", "Daily Farmer",
        "Programs/PokemonPokopia/DailyFarmer.html",
        "Farm Stamps, Coins, and Recipes by time skipping",
        PanelQualityStanding::THIRD_PARTY_UNVETTED,
        ProgramControllerClass::StandardController_NoRestrictions,
        FeedbackType::REQUIRED,
        AllowCommandsWhenRunning::DISABLE_COMMANDS
    )
{}
class DailyFarmer_Descriptor::Stats : public StatsTracker{
public:
    Stats()
        : skips(m_stats["Skips"])
        , stamps(m_stats["Stamps"])
        , recipes_purchased(m_stats["Recipes Purchased"])
        , errors(m_stats["Errors"])
    {
        m_display_order.emplace_back("Skips");
        m_display_order.emplace_back("Stamps");
        m_display_order.emplace_back("Recipes Purchased");
        m_display_order.emplace_back("Errors", HIDDEN_IF_ZERO);
    }

    std::atomic<uint64_t>& skips;
    std::atomic<uint64_t>& stamps;
    std::atomic<uint64_t>& recipes_purchased;
    std::atomic<uint64_t>& errors;
};
std::unique_ptr<StatsTracker> DailyFarmer_Descriptor::make_stats() const{
    return std::unique_ptr<StatsTracker>(new Stats());
}


DailyFarmer::DailyFarmer()
    : STOP_AFTER_CURRENT("Reset")
    , NUM_SKIPS(
        "<b>Number of Day Skips to Run:</b><br>"
        "Zero will run until 'Stop after Current Reset' is pressed or the program is manually stopped.",
        LockMode::UNLOCK_WHILE_RUNNING,
        500,
        0
    )
    , STAY_IN_PC(
        "<b>Stay in PC Menu (Recommended / No Home Reset):</b><br>"
        "Start inside the PC Main Menu. Skips dates (+1 day Fri-Mon, +3 days Tue->Fri) without exiting the PC, "
        "preventing the daily home-reset blackout.",
        LockMode::LOCK_WHILE_RUNNING,
        true
    )
    , POST_RETURN_DELAY_MS(
        "<b>Wait After Returning to Game (ms):</b><br>"
        "Wait briefly on PC Main Menu after changing Switch date so the game detects the new day before opening Stamp Card.",
        LockMode::UNLOCK_WHILE_RUNNING,
        1200,
        0,
        10000
    )
    , COLLECT_STAMPS(
        "<b>Collect Stamps:</b><br>"
        "Whether or not to collect stamps to farm coins",
        LockMode::UNLOCK_WHILE_RUNNING,
        true
    )
    , GO_HOME_WHEN_DONE(false)
    , NOTIFICATION_STATUS_UPDATE("Status Update", true, false, std::chrono::seconds(3600))
    , NOTIFICATIONS({
        &NOTIFICATION_STATUS_UPDATE,
        &NOTIFICATION_PROGRAM_FINISH,
        &NOTIFICATION_ERROR_FATAL,
    })
{
    PA_ADD_OPTION(STOP_AFTER_CURRENT);
    PA_ADD_OPTION(NUM_SKIPS);
    PA_ADD_OPTION(STAY_IN_PC);
    PA_ADD_OPTION(POST_RETURN_DELAY_MS);
    PA_ADD_OPTION(COLLECT_STAMPS);
    PA_ADD_OPTION(GO_HOME_WHEN_DONE);
    PA_ADD_OPTION(NOTIFICATIONS);
}

void DailyFarmer::go_to_date_menu(SingleSwitchProgramEnvironment& env, ProControllerContext& context){
    DateChangeWatcher date_change_watcher(env.console);

    go_home(env.console, context);
    home_to_date_time(env.console, context, true);

    int ret = run_until<ProControllerContext>(
        env.console, context,
        [&](ProControllerContext& context){
            pbf_press_button(context, BUTTON_A, 80ms, 1000ms);
        },
        { date_change_watcher }
    );
    if (ret == 0){
        env.console.log("Successfully navigated to date change menu");
        context.wait_for(250ms);    //  Wait for it to finish loading.
        return;
    }

    OperationFailedExceptionWithScreenshot::fire(
        ErrorReportMode::SEND_ERROR_REPORT,
        "Failed to navigate to date change menu",
        env.console
    );
}

void DailyFarmer::date_skip(SingleSwitchProgramEnvironment& env, ProControllerContext& context, DateSkipMode mode){
    go_to_date_menu(env, context);

    DateReader date_reader(env.console);

    VideoSnapshot date_time_snapshot = env.console.video().snapshot();
    std::pair<DateFormat, DateTime> current_date = date_reader.read_date(env.logger(), date_time_snapshot);

    const std::chrono::year_month_day current_ymd{
        std::chrono::year(current_date.second.year),
        std::chrono::month(current_date.second.month),
        std::chrono::day(current_date.second.day)
    };
    const std::chrono::sys_days current_sys_days{current_ymd};
    const std::chrono::weekday current_weekday{current_sys_days};
    env.console.log("Current weekday: " + std::format("{:%A}", current_weekday));

    int days_to_increment = 1;
    if (mode == DateSkipMode::NEXT_FRIDAY){
        days_to_increment = current_weekday == std::chrono::Friday
            ? 7
            : static_cast<int>((std::chrono::Friday - current_weekday).count());
    }else if (mode == DateSkipMode::SMART_STAMP_CYCLE){
        // Stamp week runs Fri(D1) -> Sat(D2) -> Sun(D3) -> Mon(D4) -> Tue(D5 full card) -> +3 days next Fri (redeem + new D1).
        // Wed(+2) / Thu(+1) automatically align to next Friday.
        if (current_weekday == std::chrono::Tuesday){
            days_to_increment = 3;
        }else if (current_weekday == std::chrono::Wednesday){
            days_to_increment = 2;
        }else{
            days_to_increment = 1;
        }
    }else{
        days_to_increment = 1;
    }

    const std::chrono::year_month_day next_ymd{current_sys_days + std::chrono::days(days_to_increment)};
    env.console.log("Next date: " + std::format("{:%Y-%m-%d}", next_ymd));

    DateTime next_date(
        static_cast<uint16_t>(static_cast<int>(next_ymd.year())),
        static_cast<uint8_t>(static_cast<unsigned>(next_ymd.month())),
        static_cast<uint8_t>(static_cast<unsigned>(next_ymd.day())),
        current_date.second.hour,
        current_date.second.minute,
        current_date.second.second
    );
    date_reader.set_date(env.program_info(), env.console, context, next_date);
    pbf_press_button(context, BUTTON_A, 160ms, 240ms);
    context.wait_for_all_requests();

    pbf_press_button(context, BUTTON_HOME, 160ms, ConsoleSettings::instance().SETTINGS_TO_HOME_DELAY0);
    resume_game_from_home(env.console, context, false);
}

void DailyFarmer::add_todays_stamp(SingleSwitchProgramEnvironment& env, ProControllerContext& context){
    DailyFarmer_Descriptor::Stats& stats = env.current_stats<DailyFarmer_Descriptor::Stats>();
    // Technically this replacement shouldn't ever happen since the program should skip to Friday and redeem after 5 stamps
    SelectionArrowWatcher replace_stamp_selection_watcher(
        COLOR_YELLOW, &env.console.overlay(),
        SelectionArrowType::DOWN,
        STAMP_CARD_BOX
    );
    bool stamp_added = add_stamp(env.console, context, replace_stamp_selection_watcher);
    if (stamp_added){
        stats.stamps++;
        env.update_stats();
        env.console.log("Added today's stamp");
    }
    else {
        // If this is reached something went wrong but should be recoverable
        env.console.log("Failed to add today's stamp, exiting PC. Please report this as a bug");
    }
    exit_pc(env.console, context);
}

StayInPCStampResult DailyFarmer::collect_stamp_stay_in_pc(SingleSwitchProgramEnvironment& env, ProControllerContext& context){
    DailyFarmer_Descriptor::Stats& stats = env.current_stats<DailyFarmer_Descriptor::Stats>();

    // Confirm we are back on PC Main Menu after returning from Switch Home
    if (!wait_for_pc_main_menu(env.console, context, 10s)){
        OperationFailedExceptionWithScreenshot::fire(
            ErrorReportMode::SEND_ERROR_REPORT,
            "Stay-in-PC mode: Expected PC Main Menu after returning to game.",
            env.console
        );
    }

    // Give Pokopia time to detect the new Switch system date before opening Stamp Card
    if (POST_RETURN_DELAY_MS > 0){
        context.wait_for(std::chrono::milliseconds(static_cast<uint32_t>(POST_RETURN_DELAY_MS)));
    }

    bool stamp_added = false;
    bool full_card_completed = false;
    bool card_already_full = false;

    for (int retry = 0; retry < 10 && !stamp_added && !card_already_full; retry++){
        if (retry > 0){
            env.console.log(
                "Stamp not refreshed yet (retry " + std::to_string(retry) +
                "/10), waiting on PC Main Menu before re-entering Stamp Card..."
            );
            context.wait_for(1500ms);
        }

        open_menu_option(env.console, context, PCMenuOption::STAMP_CARD);

        SelectionArrowWatcher add_stamp_watcher(
            COLOR_YELLOW, &env.console.overlay(),
            SelectionArrowType::RIGHT,
            ADD_STAMP_BOX,
            250ms
        );
        BlueDialogWatcher blue_dialog_watcher(COLOR_BLUE, 200ms);
        FullCardDialogWatcher full_card_dialog_watcher(COLOR_RED, 200ms);

        // Wait up to 7s per step so Friday payout animations (~4-5s) and late date-change refresh
        // notifications NEVER time out prematurely.
        WallClock enter_deadline = current_time() + 30s;
        bool ready_to_stamp = false;
        while (current_time() < enter_deadline){
            context.wait_for_all_requests();
            int ret = wait_until(
                env.console, context,
                7000ms,
                {
                    add_stamp_watcher,
                    blue_dialog_watcher,
                    full_card_dialog_watcher,
                }
            );
            if (ret == 0){
                ready_to_stamp = true;
                break;
            }else if (ret == 1 || ret == 2){
                env.console.log("Detected stamp/payout/date-change dialog, pressing A...");
                pbf_press_button(context, BUTTON_A, 120ms, 500ms);
                continue;
            }else{
                // Still grayed out after 7s -> back out to PC Main Menu and retry
                env.console.log("Add Stamp button still disabled after 7s; will back out to PC Main Menu and retry.");
                break;
            }
        }

        if (ready_to_stamp){
            // Small settle delay so button press is always registered
            context.wait_for(250ms);
            env.console.log("Detected 'Add Stamp!' button, adding stamp...");

            SelectionArrowWatcher replace_stamp_selection_watcher(
                COLOR_YELLOW, &env.console.overlay(),
                SelectionArrowType::DOWN,
                STAMP_CARD_BOX,
                200ms
            );

            // Press A and explicitly verify the stamp succeeded (or full-card / replace prompt appeared)
            for (int press_try = 0; press_try < 4; press_try++){
                context.wait_for_all_requests();
                pbf_press_button(context, BUTTON_A, 160ms, 300ms);
                context.wait_for(1200ms);

                // Check if card was already full (stamp replacement arrow appeared)
                int rep = wait_until(
                    env.console, context,
                    1200ms,
                    {
                        replace_stamp_selection_watcher,
                        full_card_dialog_watcher,
                        blue_dialog_watcher,
                    }
                );
                if (rep == 0){
                    env.console.log("Stamp replacement prompt detected (card already full).");
                    card_already_full = true;
                    break;
                }else if (rep == 1){
                    env.console.log("5th-stamp full-card dialog detected right after stamping!");
                    stamp_added = true;
                    full_card_completed = true;
                    break;
                }else if (rep == 2){
                    env.console.log("Blue dialog detected after pressing A; advancing and re-checking...");
                    pbf_press_button(context, BUTTON_A, 120ms, 500ms);
                    // Re-check whether Add Stamp button is still there (e.g. date-change popup intercepted A)
                    int still_ready = wait_until(env.console, context, 1500ms, { add_stamp_watcher });
                    if (still_ready == 0){
                        env.console.log("Add Stamp button still present after popup; pressing A again...");
                        continue;
                    }
                    stamp_added = true;
                    break;
                }

                // Neither replace nor dialog appeared: confirm ADD_STAMP_BOX is truly gone
                int still_there = wait_until(env.console, context, 1500ms, { add_stamp_watcher });
                if (still_there != 0){
                    stamp_added = true;
                    break;
                }
                env.console.log("Add Stamp button still visible after pressing A; retrying A...");
            }

            if (stamp_added){
                stats.stamps++;
                env.update_stats();
                env.console.log("Verified today's stamp added (Stay-in-PC mode).");

                // Clear any post-stamp dialogs (e.g. 5th-stamp indigo full-card dialogs)
                WallClock dialog_deadline = current_time() + 15s;
                while (current_time() < dialog_deadline){
                    context.wait_for_all_requests();
                    int ret = wait_until(
                        env.console, context,
                        2000ms,
                        {
                            full_card_dialog_watcher,
                            blue_dialog_watcher,
                        }
                    );
                    if (ret == 0){
                        full_card_completed = true;
                        env.console.log("Detected 5th-stamp full-card dialog, pressing A...");
                        pbf_press_button(context, BUTTON_A, 120ms, 500ms);
                        continue;
                    }else if (ret == 1){
                        env.console.log("Detected post-stamp blue dialog, pressing A...");
                        pbf_press_button(context, BUTTON_A, 120ms, 500ms);
                        continue;
                    }
                    break;
                }
            }
        }

        // Safely return to PC Main Menu by pressing B one step at a time, stopping immediately
        // as soon as any PC Main Menu selection arrow is visible (never exits PC to overworld).
        bool back_in_pc = false;
        for (int b_try = 0; b_try < 8; b_try++){
            context.wait_for_all_requests();
            if (is_on_pc_main_menu(env.console)){
                back_in_pc = true;
                break;
            }
            {
                VideoSnapshot screen = env.console.video().snapshot();
                BlueDialogDetector bd(COLOR_BLUE);
                FullCardDialogDetector fd(COLOR_RED);
                if (bd.detect(screen) || fd.detect(screen)){
                    if (fd.detect(screen)){
                        full_card_completed = true;
                    }
                    pbf_press_button(context, BUTTON_A, 120ms, 500ms);
                    continue;
                }
            }
            pbf_press_button(context, BUTTON_B, 120ms, 400ms);
            if (wait_for_pc_main_menu(env.console, context, 2000ms)){
                back_in_pc = true;
                break;
            }
        }

        if (!back_in_pc){
            OperationFailedExceptionWithScreenshot::fire(
                ErrorReportMode::SEND_ERROR_REPORT,
                "Stay-in-PC mode: Failed to return safely to PC Main Menu.",
                env.console
            );
        }
    }

    if (card_already_full){
        return StayInPCStampResult::CARD_ALREADY_FULL;
    }
    if (!stamp_added){
        OperationFailedExceptionWithScreenshot::fire(
            ErrorReportMode::SEND_ERROR_REPORT,
            "Stay-in-PC mode: Failed to add today's stamp after 10 retries (button stayed disabled). Stopping to prevent missed stamp.",
            env.console
        );
    }
    return full_card_completed
        ? StayInPCStampResult::FULL_CARD_COMPLETED
        : StayInPCStampResult::STAMP_ADDED;
}

void DailyFarmer::program(SingleSwitchProgramEnvironment& env, ProControllerContext& context){
    assert_16_9_720p_min(env.logger(), env.console);

    DailyFarmer_Descriptor::Stats& stats = env.current_stats<DailyFarmer_Descriptor::Stats>();

    DeferredStopButtonOption::ResetOnExit reset_on_exit(STOP_AFTER_CURRENT);

    if (STAY_IN_PC){
        env.console.log("Starting DailyFarmer in Stay-in-PC mode...");
        if (!wait_for_pc_main_menu(env.console, context, 5s)){
            OperationFailedExceptionWithScreenshot::fire(
                ErrorReportMode::SEND_ERROR_REPORT,
                "Stay-in-PC mode must be started while inside the PC Main Menu.",
                env.console
            );
        }

        bool jump_to_next_friday = false;
        while (NUM_SKIPS == 0 || stats.skips < NUM_SKIPS){
            if (STOP_AFTER_CURRENT.should_stop()){
                break;
            }

            DateSkipMode mode = jump_to_next_friday
                ? DateSkipMode::NEXT_FRIDAY
                : DateSkipMode::SMART_STAMP_CYCLE;
            jump_to_next_friday = false;

            date_skip(env, context, mode);
            stats.skips++;
            env.update_stats();

            if (COLLECT_STAMPS){
                StayInPCStampResult result = collect_stamp_stay_in_pc(env, context);
                if (result == StayInPCStampResult::FULL_CARD_COMPLETED ||
                    result == StayInPCStampResult::CARD_ALREADY_FULL){
                    env.console.log("Card has 5 stamps -> next skip will jump directly to next Friday!");
                    jump_to_next_friday = true;
                }
            }
        }
    }else{
        while (NUM_SKIPS == 0 || stats.skips < NUM_SKIPS){
            if (STOP_AFTER_CURRENT.should_stop()){
                break;
            }

            date_skip(env, context, DateSkipMode::NEXT_FRIDAY);
            env.console.log("Date skipped to the next Friday");

            if (COLLECT_STAMPS){
                for (int i = 0; i < 5; i++){
                    if (STOP_AFTER_CURRENT.should_stop()){
                        break;
                    }
                    mash_until_overworld(env.console, context);
                    stats.skips++;
                    env.update_stats();
                    if (NUM_SKIPS > 0 && stats.skips >= NUM_SKIPS){
                        break;
                    }
                    access_pc_from_overworld(env.console, context, true);
                    add_todays_stamp(env, context);
                    if (i < 4){
                        date_skip(env, context, DateSkipMode::TOMMORROW);
                    }
                }
            }
        }
    }

    send_program_finished_notification(env, NOTIFICATION_PROGRAM_FINISH);
    GO_HOME_WHEN_DONE.run_end_of_program(context);
}



}
}
}
