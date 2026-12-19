/*  User Script Runner
 *
 *  From: https://github.com/PokemonAutomation/
 *
 */

#include <algorithm>
#include <chrono>
#include <format>
#include <string>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include "Common/Cpp/Exceptions.h"
#include "CommonFramework/Exceptions/OperationFailedExceptionWithScreenshot.h"
#include "CommonFramework/ImageTools/ImageStats.h"
#include "CommonFramework/Notifications/ProgramNotifications.h"
#include "CommonFramework/ProgramStats/StatsTracking.h"
#include "CommonFramework/VideoPipeline/VideoFeed.h"
#include "CommonTools/Async/InferenceRoutines.h"
#include "CommonTools/Images/SolidColorTest.h"
#include "CommonTools/StartupChecks/VideoResolutionCheck.h"
#include "NintendoSwitch/Commands/NintendoSwitch_Commands_PushButtons.h"
#include "NintendoSwitch/Controllers/NintendoSwitch_ControllerButtons.h"
#include "NintendoSwitch/NintendoSwitch_Settings.h"
#include "NintendoSwitch/Programs/DateManip/NintendoSwitch_DateManip.h"
#include "NintendoSwitch/Programs/DateSpam/NintendoSwitch_HomeToDateTime.h"
#include "NintendoSwitch/Programs/NintendoSwitch_GameEntry.h"
#include "Pokemon/Pokemon_Strings.h"
#include "VideoGames/PokemonPokopia/Inference/PokemonPokopia_PCDetection.h"
#include "VideoGames/PokemonPokopia/Inference/PokemonPokopia_SelectionArrowDetector.h"
#include "VideoGames/PokemonPokopia/Programs/PokemonPokopia_PCNavigation.h"
#include "VideoGames/PokemonPokopia/Programs/PokemonPokopia_UserScriptRunner.h"

namespace PokemonAutomation{
namespace NintendoSwitch{
namespace PokemonPokopia{

using namespace Pokemon;

namespace{

const char* STARTER_BRIDGE_CODE = R"PY(# -*- coding: utf-8 -*-
"""
PA User Script Runner Python SDK (pa_bridge.py)
自动与 Pokémon Automation 内置采集卡、串口手柄与 Switch 2 跳日引擎通信。
"""
import json
import os
import sys

_PREFIX = "@PA@"


class PABridge:
    def __init__(self):
        self._out = sys.stdout
        self._in = sys.stdin

    def _call(self, payload: dict) -> dict:
        self._out.write(_PREFIX + json.dumps(payload, ensure_ascii=False) + "\n")
        self._out.flush()
        line = self._in.readline()
        if not line:
            raise RuntimeError("PA bridge closed (program stopped).")
        resp = json.loads(line)
        if not resp.get("ok", False):
            raise RuntimeError(resp.get("error", "Unknown PA command error"))
        return resp

    def log(self, msg: str):
        self._call({"cmd": "log", "msg": str(msg)})

    def stat(self, key: str, delta: int = 1):
        self._call({"cmd": "stat", "key": key, "delta": int(delta)})

    def should_stop(self) -> bool:
        return bool(self._call({"cmd": "should_stop"}).get("stop", False))

    def wait(self, ms: int):
        self._call({"cmd": "wait", "ms": int(ms)})

    def wait_all(self):
        self._call({"cmd": "wait_all"})

    def press(self, button: str, hold_ms: int = 120, wait_ms: int = 300):
        self._call({"cmd": "press", "button": button, "hold_ms": int(hold_ms), "wait_ms": int(wait_ms)})

    def dpad(self, direction: str, hold_ms: int = 120, wait_ms: int = 300):
        self._call({"cmd": "dpad", "dir": direction, "hold_ms": int(hold_ms), "wait_ms": int(wait_ms)})

    def stick(self, stick: str, x: float, y: float, hold_ms: int = 200, wait_ms: int = 200):
        self._call({"cmd": "stick", "stick": stick, "x": float(x), "y": float(y), "hold_ms": int(hold_ms), "wait_ms": int(wait_ms)})

    def mash(self, button: str, duration_ms: int = 1000):
        self._call({"cmd": "mash", "button": button, "duration_ms": int(duration_ms)})

    def snapshot(self, path: str = "") -> str:
        resp = self._call({"cmd": "snapshot", "path": path})
        return resp["path"]

    def box_stats(self, x: float, y: float, w: float, h: float) -> dict:
        return self._call({"cmd": "box_stats", "x": float(x), "y": float(y), "w": float(w), "h": float(h)})

    def date_skip(self, mode: str = "smart_stamp", year: int = 0, month: int = 0, day: int = 0) -> dict:
        return self._call({"cmd": "date_skip", "mode": mode, "year": int(year), "month": int(month), "day": int(day)})

    def pokopia_detect(self) -> dict:
        return self._call({"cmd": "pokopia_detect"})

    def pokopia_open_stamp_card(self):
        self._call({"cmd": "pokopia_open_stamp_card"})
)PY";

const char* STARTER_USER_SCRIPT = R"PY(# -*- coding: utf-8 -*-
"""
新建用户脚本模板（无需重新编译 PA，改完保存后在 PA 里直接点 Start 生效！）
"""
from pa_bridge import PABridge

pa = PABridge()
pa.log("User script started!")
state = pa.pokopia_detect()
pa.log(f"Current Pokopia state: {state}")
pa.wait(500)
pa.log("User script finished!")
)PY";

class ProcessGuard{
public:
    explicit ProcessGuard(QProcess& proc) : m_proc(proc) {}
    ~ProcessGuard(){
        if (m_proc.state() != QProcess::NotRunning){
            m_proc.kill();
            m_proc.waitForFinished(1500);
        }
    }
private:
    QProcess& m_proc;
};

bool write_text_file(const QString& path, const char* content){
    QFileInfo fi(path);
    QDir dir = fi.dir();
    if (!dir.exists()){
        dir.mkpath(".");
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)){
        return false;
    }
    f.write(content);
    f.close();
    return true;
}

bool parse_dpad(const QString& name, DpadPosition& out){
    QString u = name.trimmed().toUpper();
    if (u == "UP" || u == "DPAD_UP"){ out = DPAD_UP; return true; }
    if (u == "UP_RIGHT" || u == "DPAD_UP_RIGHT"){ out = DPAD_UP_RIGHT; return true; }
    if (u == "RIGHT" || u == "DPAD_RIGHT"){ out = DPAD_RIGHT; return true; }
    if (u == "DOWN_RIGHT" || u == "DPAD_DOWN_RIGHT"){ out = DPAD_DOWN_RIGHT; return true; }
    if (u == "DOWN" || u == "DPAD_DOWN"){ out = DPAD_DOWN; return true; }
    if (u == "DOWN_LEFT" || u == "DPAD_DOWN_LEFT"){ out = DPAD_DOWN_LEFT; return true; }
    if (u == "LEFT" || u == "DPAD_LEFT"){ out = DPAD_LEFT; return true; }
    if (u == "UP_LEFT" || u == "DPAD_UP_LEFT"){ out = DPAD_UP_LEFT; return true; }
    return false;
}

bool parse_button(const QString& name, Button& out){
    QString u = name.trimmed().toUpper();
    if (u == "A" || u == "BUTTON_A"){ out = BUTTON_A; return true; }
    if (u == "B" || u == "BUTTON_B"){ out = BUTTON_B; return true; }
    if (u == "X" || u == "BUTTON_X"){ out = BUTTON_X; return true; }
    if (u == "Y" || u == "BUTTON_Y"){ out = BUTTON_Y; return true; }
    if (u == "L" || u == "BUTTON_L"){ out = BUTTON_L; return true; }
    if (u == "R" || u == "BUTTON_R"){ out = BUTTON_R; return true; }
    if (u == "ZL" || u == "BUTTON_ZL"){ out = BUTTON_ZL; return true; }
    if (u == "ZR" || u == "BUTTON_ZR"){ out = BUTTON_ZR; return true; }
    if (u == "PLUS" || u == "BUTTON_PLUS" || u == "+"){ out = BUTTON_PLUS; return true; }
    if (u == "MINUS" || u == "BUTTON_MINUS" || u == "-"){ out = BUTTON_MINUS; return true; }
    if (u == "HOME" || u == "BUTTON_HOME"){ out = BUTTON_HOME; return true; }
    if (u == "CAPTURE" || u == "BUTTON_CAPTURE"){ out = BUTTON_CAPTURE; return true; }
    if (u == "LCLICK" || u == "BUTTON_LCLICK"){ out = BUTTON_LCLICK; return true; }
    if (u == "RCLICK" || u == "BUTTON_RCLICK"){ out = BUTTON_RCLICK; return true; }
    if (u == "C" || u == "BUTTON_C"){ out = BUTTON_C; return true; }
    return false;
}

QJsonObject run_pokopia_detect(ConsoleHandle& console){
    QJsonObject res;
    VideoSnapshot screen = console.video().snapshot();
    if (!screen){
        res["ok"] = false;
        res["error"] = "No video frame available";
        return res;
    }

    const ImageFloatBox pc_boxes[] = {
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

    bool pc_main_menu = false;
    bool pc_stamp_focused = false;
    for (size_t i = 0; i < sizeof(pc_boxes) / sizeof(pc_boxes[0]); i++){
        SelectionArrowDetector det(COLOR_YELLOW, nullptr, SelectionArrowType::DOWN, pc_boxes[i]);
        if (det.detect(screen)){
            pc_main_menu = true;
            if (i == 0 || i == 1){
                pc_stamp_focused = true;
            }
            break;
        }
    }

    SelectionArrowDetector add_stamp_det(COLOR_YELLOW, nullptr, SelectionArrowType::RIGHT, ADD_STAMP_BOX);
    SelectionArrowDetector replace_stamp_det(COLOR_YELLOW, nullptr, SelectionArrowType::DOWN, STAMP_CARD_BOX);
    BlueDialogDetector blue_dlg_det(COLOR_BLUE);
    const ImageFloatBox dlg_box(0.195000, 0.830000, 0.022500, 0.130000);
    bool full_card_dialog = is_solid(extract_box_reference(screen, dlg_box), {0.203, 0.239, 0.558}, 0.15, 10.0);

    res["ok"] = true;
    res["pc_main_menu"] = pc_main_menu;
    res["pc_stamp_card_focused"] = pc_stamp_focused;
    res["add_stamp_ready"] = add_stamp_det.detect(screen);
    res["replace_stamp"] = replace_stamp_det.detect(screen);
    res["blue_dialog"] = blue_dlg_det.detect(screen);
    res["full_card_dialog"] = full_card_dialog;
    return res;
}

QJsonObject run_date_skip_cmd(
    SingleSwitchProgramEnvironment& env,
    ProControllerContext& context,
    const QJsonObject& req
){
    QString mode = req.value("mode").toString("smart_stamp").toLower();

    DateChangeWatcher date_change_watcher(env.console);
    go_home(env.console, context);
    home_to_date_time(env.console, context, true);

    int ret = run_until<ProControllerContext>(
        env.console, context,
        [&](ProControllerContext& ctx){
            pbf_press_button(ctx, BUTTON_A, 80ms, 1000ms);
        },
        { date_change_watcher }
    );
    if (ret != 0){
        QJsonObject err;
        err["ok"] = false;
        err["error"] = "Failed to navigate to Switch date change menu";
        return err;
    }
    context.wait_for(250ms);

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

    std::chrono::year_month_day next_ymd = current_ymd;
    if (mode == "set"){
        int y = req.value("year").toInt(current_date.second.year);
        int m = req.value("month").toInt(current_date.second.month);
        int d = req.value("day").toInt(current_date.second.day);
        next_ymd = std::chrono::year_month_day{
            std::chrono::year(y),
            std::chrono::month(static_cast<unsigned>(m)),
            std::chrono::day(static_cast<unsigned>(d))
        };
    }else{
        int days_to_increment = 1;
        if (mode == "next_friday"){
            days_to_increment = current_weekday == std::chrono::Friday
                ? 7
                : static_cast<int>((std::chrono::Friday - current_weekday).count());
        }else if (mode == "smart_stamp"){
            if (current_weekday == std::chrono::Tuesday){
                days_to_increment = 3;
            }else if (current_weekday == std::chrono::Wednesday){
                days_to_increment = 2;
            }else{
                days_to_increment = 1;
            }
        }else if (mode == "add_days"){
            days_to_increment = req.value("days").toInt(1);
        }else{
            days_to_increment = 1;
        }
        next_ymd = std::chrono::year_month_day{current_sys_days + std::chrono::days(days_to_increment)};
    }

    const std::chrono::sys_days next_sys_days{next_ymd};
    const std::chrono::weekday next_weekday{next_sys_days};

    std::string prev_str = std::format("{:%Y-%m-%d}", current_ymd);
    std::string next_str = std::format("{:%Y-%m-%d}", next_ymd);
    std::string prev_wd = std::format("{:%A}", current_weekday);
    std::string next_wd = std::format("{:%A}", next_weekday);

    env.console.log("UserScript date_skip: " + prev_str + " (" + prev_wd + ") -> " + next_str + " (" + next_wd + ")");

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

    QJsonObject res;
    res["ok"] = true;
    res["prev"] = QString::fromStdString(prev_str);
    res["next"] = QString::fromStdString(next_str);
    res["weekday"] = QString::fromStdString(prev_wd);
    res["next_weekday"] = QString::fromStdString(next_wd);
    return res;
}

} // namespace


UserScriptRunner_Descriptor::UserScriptRunner_Descriptor()
    : SingleSwitchProgramDescriptor(
        "PokemonPokopia:UserScriptRunner",
        STRING_POKEMON + " Pokopia", "User Script Runner",
        "",
        "Load, import, or edit Python user scripts directly inside PA (zero recompile needed).",
        PanelQualityStanding::THIRD_PARTY_UNVETTED,
        ProgramControllerClass::StandardController_NoRestrictions,
        FeedbackType::REQUIRED,
        AllowCommandsWhenRunning::DISABLE_COMMANDS
    )
{}

class UserScriptRunner_Descriptor::Stats : public StatsTracker{
public:
    Stats()
        : skips(m_stats["Skips"])
        , stamps(m_stats["Stamps"])
        , loops(m_stats["Loops"])
        , errors(m_stats["Errors"])
    {
        m_display_order.emplace_back("Skips");
        m_display_order.emplace_back("Stamps");
        m_display_order.emplace_back("Loops");
        m_display_order.emplace_back("Errors", HIDDEN_IF_ZERO);
    }

    std::atomic<uint64_t>& skips;
    std::atomic<uint64_t>& stamps;
    std::atomic<uint64_t>& loops;
    std::atomic<uint64_t>& errors;
};

std::unique_ptr<StatsTracker> UserScriptRunner_Descriptor::make_stats() const{
    return std::unique_ptr<StatsTracker>(new Stats());
}


UserScriptRunner::~UserScriptRunner(){
    CREATE_STARTER_BUTTON.remove_listener(*this);
}

UserScriptRunner::UserScriptRunner()
    : STOP_AFTER_CURRENT("Iteration")
    , SCRIPT_SOURCE(
        "<b>Script Source:</b><br>"
        "Choose an external .py file (recommended for importing/editing scripts) or run the inline editor below.",
        {
            {ScriptSource::EXTERNAL_FILE, "external-file", "External Python File (.py)"},
            {ScriptSource::INLINE_EDITOR, "inline-editor", "Inline Python Script (Edit Below)"},
        },
        LockMode::LOCK_WHILE_RUNNING,
        ScriptSource::EXTERNAL_FILE
    )
    , SCRIPT_PATH(
        "<b>Python Script File:</b><br>"
        "Click '...' to import any .py script. Edits take effect immediately on next Start (no recompile).",
        LockMode::LOCK_WHILE_RUNNING,
        "UserScripts/pokopia_stamp_farmer.py",
        "Python Scripts (*.py);;All Files (*.*)",
        "UserScripts/pokopia_stamp_farmer.py"
    )
    , CREATE_STARTER_BUTTON(
        "<b>New Script Helper:</b><br>"
        "Creates UserScripts/pa_bridge.py and a starter script UserScripts/new_user_script.py.",
        ButtonCell::ENABLED,
        "Create Starter Script"
    )
    , PYTHON_EXECUTABLE(
        false,
        "<b>Python Executable:</b>",
        LockMode::LOCK_WHILE_RUNNING,
        "python",
        "python"
    )
    , SCRIPT_ARGS(
        false,
        "<b>Optional Script Arguments:</b><br>"
        "Space-separated arguments passed to the script (e.g. --skips 0 --post-delay 1.5).",
        LockMode::LOCK_WHILE_RUNNING,
        "",
        "--skips 0"
    )
    , INLINE_SCRIPT(
        "<b>Inline Python Script:</b><br>"
        "Used when Script Source is set to 'Inline Python Script'.",
        LockMode::LOCK_WHILE_RUNNING,
        STARTER_USER_SCRIPT,
        "from pa_bridge import PABridge\npa = PABridge()\n"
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
    PA_ADD_OPTION(SCRIPT_SOURCE);
    PA_ADD_OPTION(SCRIPT_PATH);
    PA_ADD_OPTION(CREATE_STARTER_BUTTON);
    PA_ADD_OPTION(PYTHON_EXECUTABLE);
    PA_ADD_OPTION(SCRIPT_ARGS);
    PA_ADD_OPTION(INLINE_SCRIPT);
    PA_ADD_OPTION(GO_HOME_WHEN_DONE);
    PA_ADD_OPTION(NOTIFICATIONS);

    CREATE_STARTER_BUTTON.add_listener(*this);
}

void UserScriptRunner::on_press(ButtonCell& button){
    (void)button;
    write_text_file("UserScripts/pa_bridge.py", STARTER_BRIDGE_CODE);
    QString starter = "UserScripts/new_user_script.py";
    if (!QFileInfo::exists(starter)){
        write_text_file(starter, STARTER_USER_SCRIPT);
    }
    std::string cur = SCRIPT_PATH;
    if (cur.empty()){
        SCRIPT_PATH.set(starter.toStdString());
    }
}

void UserScriptRunner::program(SingleSwitchProgramEnvironment& env, ProControllerContext& context){
    assert_16_9_720p_min(env.logger(), env.console);

    UserScriptRunner_Descriptor::Stats& stats = env.current_stats<UserScriptRunner_Descriptor::Stats>();
    DeferredStopButtonOption::ResetOnExit reset_on_exit(STOP_AFTER_CURRENT);

    // Ensure UserScripts/pa_bridge.py always exists so any user script can `from pa_bridge import PABridge`
    if (!QFileInfo::exists("UserScripts/pa_bridge.py")){
        write_text_file("UserScripts/pa_bridge.py", STARTER_BRIDGE_CODE);
    }

    QString target_script;
    if (SCRIPT_SOURCE.get() == ScriptSource::INLINE_EDITOR){
        target_script = QDir::current().absoluteFilePath("TempFiles/inline_user_script.py");
        std::string inline_code = INLINE_SCRIPT;
        if (!write_text_file(target_script, inline_code.c_str())){
            OperationFailedExceptionWithScreenshot::fire(
                ErrorReportMode::NO_ERROR_REPORT,
                "Failed to write inline script to TempFiles/inline_user_script.py",
                env.console
            );
        }
    }else{
        std::string path_str = SCRIPT_PATH;
        QString raw_path = QString::fromStdString(path_str).trimmed();
        QFileInfo fi(raw_path);
        if (!fi.exists() || !fi.isFile()){
            OperationFailedExceptionWithScreenshot::fire(
                ErrorReportMode::NO_ERROR_REPORT,
                "User script file not found: " + path_str,
                env.console
            );
        }
        target_script = fi.absoluteFilePath();
    }

    std::string py_str = PYTHON_EXECUTABLE;
    QString python_exe = QString::fromStdString(py_str).trimmed();
    if (python_exe.isEmpty()){
        python_exe = "python";
    }

    QStringList args;
    args << "-u" << target_script;
    std::string extra_args_str = SCRIPT_ARGS;
    QString extra_args = QString::fromStdString(extra_args_str).trimmed();
    if (!extra_args.isEmpty()){
        args << QProcess::splitCommand(extra_args);
    }

    QProcess proc;
    ProcessGuard guard(proc);

    QProcessEnvironment proc_env = QProcessEnvironment::systemEnvironment();
    QString user_scripts_dir = QDir::current().absoluteFilePath("UserScripts");
    QString script_dir = QFileInfo(target_script).absolutePath();
    QString sep = QString(QDir::listSeparator());
    QString existing_pypath = proc_env.value("PYTHONPATH");
    QString new_pypath = user_scripts_dir + sep + script_dir;
    if (!existing_pypath.isEmpty()){
        new_pypath += sep + existing_pypath;
    }
    proc_env.insert("PYTHONPATH", new_pypath);
    proc_env.insert("PYTHONIOENCODING", "utf-8");
    proc_env.insert("PYTHONUTF8", "1");
    proc_env.insert("PA_SCRIPT_DIR", script_dir);
    proc_env.insert("PA_TEMP_DIR", QDir::current().absoluteFilePath("TempFiles"));
    proc.setProcessEnvironment(proc_env);
    proc.setWorkingDirectory(QDir::currentPath());

    env.console.log("Starting User Script: " + target_script.toStdString());
    proc.start(python_exe, args);
    if (!proc.waitForStarted(5000)){
        OperationFailedExceptionWithScreenshot::fire(
            ErrorReportMode::NO_ERROR_REPORT,
            "Failed to start Python executable: " + python_exe.toStdString(),
            env.console
        );
    }

    QByteArray stdout_buf;
    const QByteArray prefix("@PA@");

    auto flush_stderr = [&](){
        QByteArray err_bytes = proc.readAllStandardError();
        if (!err_bytes.isEmpty()){
            QString err_text = QString::fromUtf8(err_bytes);
            for (const QString& line : err_text.split('\n')){
                QString t = line.trimmed();
                if (!t.isEmpty()){
                    env.console.log("[Script stderr] " + t.toStdString(), COLOR_RED);
                }
            }
        }
    };

    auto send_reply = [&](const QJsonObject& obj){
        QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        payload.append('\n');
        proc.write(payload);
        proc.waitForBytesWritten(3000);
    };

    auto handle_command = [&](const QJsonObject& req) -> QJsonObject {
        QString cmd = req.value("cmd").toString().toLower();
        QJsonObject res;
        res["ok"] = true;

        try{
            if (cmd == "log"){
                env.console.log("[Script] " + req.value("msg").toString().toStdString());
            }else if (cmd == "stat"){
                QString key = req.value("key").toString().toLower();
                int delta = req.value("delta").toInt(1);
                if (delta > 0){
                    if (key == "skips"){ stats.skips += static_cast<uint64_t>(delta); }
                    else if (key == "stamps"){ stats.stamps += static_cast<uint64_t>(delta); }
                    else if (key == "loops"){ stats.loops += static_cast<uint64_t>(delta); }
                    else if (key == "errors"){ stats.errors += static_cast<uint64_t>(delta); }
                    env.update_stats();
                }
            }else if (cmd == "should_stop"){
                res["stop"] = STOP_AFTER_CURRENT.should_stop();
            }else if (cmd == "wait"){
                int ms = std::max(0, req.value("ms").toInt(100));
                context.wait_for(std::chrono::milliseconds(ms));
            }else if (cmd == "wait_all"){
                context.wait_for_all_requests();
            }else if (cmd == "press"){
                QString bname = req.value("button").toString();
                int hold_ms = std::max(16, req.value("hold_ms").toInt(120));
                int wait_ms = std::max(0, req.value("wait_ms").toInt(300));
                Button btn = BUTTON_NONE;
                DpadPosition dpad = DPAD_NONE;
                if (parse_button(bname, btn)){
                    pbf_press_button(context, btn, std::chrono::milliseconds(hold_ms), std::chrono::milliseconds(wait_ms));
                    context.wait_for_all_requests();
                }else if (parse_dpad(bname, dpad)){
                    pbf_press_dpad(context, dpad, std::chrono::milliseconds(hold_ms), std::chrono::milliseconds(wait_ms));
                    context.wait_for_all_requests();
                }else{
                    res["ok"] = false;
                    res["error"] = "Unknown button: " + bname;
                }
            }else if (cmd == "dpad"){
                QString dname = req.value("dir").toString();
                int hold_ms = std::max(16, req.value("hold_ms").toInt(120));
                int wait_ms = std::max(0, req.value("wait_ms").toInt(300));
                DpadPosition dpad = DPAD_NONE;
                if (parse_dpad(dname, dpad)){
                    pbf_press_dpad(context, dpad, std::chrono::milliseconds(hold_ms), std::chrono::milliseconds(wait_ms));
                    context.wait_for_all_requests();
                }else{
                    res["ok"] = false;
                    res["error"] = "Unknown dpad direction: " + dname;
                }
            }else if (cmd == "stick"){
                QString which = req.value("stick").toString("left").toLower();
                double x = std::max(-1.0, std::min(1.0, req.value("x").toDouble(0.0)));
                double y = std::max(-1.0, std::min(1.0, req.value("y").toDouble(0.0)));
                int hold_ms = std::max(16, req.value("hold_ms").toInt(200));
                int wait_ms = std::max(0, req.value("wait_ms").toInt(200));
                if (which == "right"){
                    pbf_move_right_joystick(context, {x, y}, std::chrono::milliseconds(hold_ms), std::chrono::milliseconds(wait_ms));
                }else{
                    pbf_move_left_joystick(context, {x, y}, std::chrono::milliseconds(hold_ms), std::chrono::milliseconds(wait_ms));
                }
                context.wait_for_all_requests();
            }else if (cmd == "mash"){
                QString bname = req.value("button").toString("A");
                int dur_ms = std::max(50, req.value("duration_ms").toInt(1000));
                Button btn = BUTTON_NONE;
                if (parse_button(bname, btn)){
                    pbf_mash_button(context, btn, std::chrono::milliseconds(dur_ms));
                    context.wait_for_all_requests();
                }else{
                    res["ok"] = false;
                    res["error"] = "Unknown button for mash: " + bname;
                }
            }else if (cmd == "snapshot"){
                QString save_path = req.value("path").toString().trimmed();
                if (save_path.isEmpty()){
                    save_path = QDir::current().absoluteFilePath("TempFiles/user_script_snap.bmp");
                }
                VideoSnapshot screen = env.console.video().snapshot();
                if (!screen){
                    res["ok"] = false;
                    res["error"] = "No video frame available";
                }else if (!screen->save(save_path.toStdString())){
                    res["ok"] = false;
                    res["error"] = "Failed to save snapshot to: " + save_path;
                }else{
                    res["path"] = save_path;
                    res["width"] = static_cast<int>(screen->width());
                    res["height"] = static_cast<int>(screen->height());
                }
            }else if (cmd == "box_stats"){
                double x = req.value("x").toDouble(0.0);
                double y = req.value("y").toDouble(0.0);
                double w = req.value("w").toDouble(0.1);
                double h = req.value("h").toDouble(0.1);
                VideoSnapshot screen = env.console.video().snapshot();
                if (!screen){
                    res["ok"] = false;
                    res["error"] = "No video frame available";
                }else{
                    ImageFloatBox box(x, y, w, h);
                    ImageStats st = image_stats(extract_box_reference(screen, box));
                    res["r"] = st.average.r;
                    res["g"] = st.average.g;
                    res["b"] = st.average.b;
                    res["sr"] = st.stddev.r;
                    res["sg"] = st.stddev.g;
                    res["sb"] = st.stddev.b;
                    res["count"] = static_cast<double>(st.count);
                }
            }else if (cmd == "date_skip"){
                res = run_date_skip_cmd(env, context, req);
            }else if (cmd == "pokopia_detect"){
                res = run_pokopia_detect(env.console);
            }else if (cmd == "pokopia_open_stamp_card"){
                open_menu_option(env.console, context, PCMenuOption::STAMP_CARD);
            }else{
                res["ok"] = false;
                res["error"] = "Unknown command: " + cmd;
            }
        }catch (const OperationCancelledException&){
            throw;
        }catch (const std::exception& e){
            res["ok"] = false;
            res["error"] = QString::fromUtf8(e.what());
        }
        return res;
    };

    while (true){
        context.throw_if_cancelled();
        flush_stderr();

        proc.waitForReadyRead(100);
        stdout_buf.append(proc.readAllStandardOutput());

        qsizetype nl = stdout_buf.indexOf('\n');
        while (nl != -1){
            QByteArray raw_line = stdout_buf.left(nl).trimmed();
            stdout_buf.remove(0, nl + 1);

            if (raw_line.startsWith(prefix)){
                QByteArray json_bytes = raw_line.mid(prefix.size());
                QJsonParseError parse_err;
                QJsonDocument doc = QJsonDocument::fromJson(json_bytes, &parse_err);
                if (parse_err.error != QJsonParseError::NoError || !doc.isObject()){
                    QJsonObject err;
                    err["ok"] = false;
                    err["error"] = "Invalid JSON command: " + parse_err.errorString();
                    send_reply(err);
                }else{
                    QJsonObject reply = handle_command(doc.object());
                    send_reply(reply);
                }
            }else if (!raw_line.isEmpty()){
                env.console.log("[Script] " + QString::fromUtf8(raw_line).toStdString());
            }

            context.throw_if_cancelled();
            nl = stdout_buf.indexOf('\n');
        }

        if (proc.state() == QProcess::NotRunning){
            flush_stderr();
            break;
        }
    }

    int exit_code = proc.exitCode();
    if (exit_code != 0){
        stats.errors++;
        env.update_stats();
        OperationFailedExceptionWithScreenshot::fire(
            ErrorReportMode::NO_ERROR_REPORT,
            "User script exited with non-zero code: " + std::to_string(exit_code),
            env.console
        );
    }

    env.console.log("User script finished cleanly.");
    send_program_finished_notification(env, NOTIFICATION_PROGRAM_FINISH);
    GO_HOME_WHEN_DONE.run_end_of_program(context);
}



}
}
}
