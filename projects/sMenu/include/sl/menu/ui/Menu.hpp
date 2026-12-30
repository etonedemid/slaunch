#pragma once
#include <map>
#include <switch.h>
#include <sl/os/Applications.hpp>
#include <sl/menu/ui/FileJob.hpp>
#include <sl/menu/ui/Cases.hpp>
#include <sl/menu/ui/Theme.hpp>
#include <sl/menu/gfx/Gfx.hpp>
#include <sl/menu/gfx/IconCache.hpp>
#include <sl/menu/gfx/Video.hpp>
#include <sl/menu/audio/Music.hpp>
#include <sl/menu/audio/Sound.hpp>
#include <sl/menu/hb/Homebrew.hpp>
#include <sl/menu/hb/Shortcuts.hpp>
#include <sl/menu/hb/Vista.hpp>
#include <sl/menu/play/PlayStats.hpp>
#include <sl/menu/widgets/Widgets.hpp>
#include <sl/menu/news/News.hpp>
#include <sl/menu/dbg/Debug.hpp>
#include <sl/menu/cfg/UserCfg.hpp>
#include <sl/menu/cfg/Import.hpp>
#include <sl/migrate/Launchers.hpp>
#include <sl/menu/usb/Mtp.hpp>
#include <sl/menu/net/Ota.hpp>
#include <sl/menu/mii/MiiScene.hpp>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <initializer_list>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <set>

// SDL2 menu for sLaunch.
// Screen state machine: Oobe -> Main / Themes / ThemeEditor, with an optional
// modal confirmation dialog. Input arrives as logical buttons (see Btn) that
// the host loop translates from SDL joystick events.

namespace sl::menu::ui {

    enum class Btn { None, Up, Down, Left, Right, A, B, X, Y, Plus, Minus, L, R };

    // New kinds are appended, never inserted: the numeric value is written into
    // the hidden-entries config as "s<n>", so renumbering would silently
    // re-point a user's existing hide list at the wrong entries.
    enum class ItemKind {
        Game, Theming, Themes, Fonts, Controllers, Album, UserPage,
        // Settings is retired - it opened the NetConnect applet, which is what
        // the Network entry does properly - but the value stays where it is:
        // the hide list is written by number, and two icon lookups still name it.
        WebBrowser, MiiEdit, HomebrewMenu, Homebrew, Settings, Power,
        RandomGame,
        MusicPlayer,   // opens the menu-music screen; its own XMB category
        // Icon-only kind: never added to m_items and never selectable, it exists
        // so the Media category header can have artwork of its own instead of
        // borrowing the Album entry's.
        MediaCat,
        // Network status / Wi-Fi. Appended, like every kind before it: these are
        // persisted by number in the hidden-entries setting as s<n>.
        Wifi,
        // A tile on the wall that hosts one of the Lua home widgets. Unlike every
        // other kind this one is not built in: the user adds it, and which ones
        // exist comes from the tile config. Its `name` is the widget's name,
        // which is also what ItemKey uses to tie the two together.
        WidgetTile,
        FileManager,   // browse and manage the SD card (Menu_Files.cpp)
        Bluetooth,     // radio on/off and audio device pairing (Menu_Screens.cpp)
        Collection,    // a user collection; A opens it (opt-in, Theming)
        Discord,       // the Discord screen (Menu_Discord.cpp), qext build only
        GameLibrary,   // NXE: the panel the console's games sit behind; A opens them as a list
        VideoLibrary,  // NXE: the album's clips only
    };

    // What the box-art worker is doing (see Menu::DrawFetchStatus). Stages run
    // top to bottom; the last three are outcomes.
    enum class FetchStage { Idle, Lookup, Index, Scan, Save, Sgdb, Shots, Eshop,
                            Added, NotFound, Failed };

    // Horizontal alignment of the main list text.
    enum class TextAlign { Left, Center, Right };

    // One segment of a button-prompt hint bar: one to three button icons
    // (for combos like "L/R" or "A/Left/Right"), drawn side by side, then a
    // translated label. `icons` are stems under sdmc:/slaunch/icons/buttons/
    // ("a", "b", "l", "r", "up", "down", "left", "right", "plus", "minus",
    // "dpad", "rstick"); `label` is a T() key, same as any other UI string.
    struct MiiEntry { std::string hex, name; u8 cid[16]; };   // a Mii in Mii Edit, as studio data
    struct HintSeg { std::initializer_list<const char*> icons; const char *label; };

    // Main-screen layout. List is the original text carousel; Line is a
    // horizontal cover carousel (EmulationStation style); Grid is a page of icon
    // tiles; Cover is a fullscreen single-cover pager; Shelf is an Xbox-360-style
    // row of uniform covers with a highlighted selection card; XMB mimics the
    // PSP/PS3 cross-media bar with category icons across the top and vertical
    // sub-items below. Line, Grid, Cover, and Shelf render the cached app icons.
    // Deck is the SteamOS gamepad layout: one big hero, a row of covers beside
    // it, and a row of news or widget cards under both, with the whole library
    // one button away. Appended like every mode before it - the active one is
    // persisted by number. Metro is the Xbox 360's last dashboard: pivot tabs
    // over panels of tiles, a card view of the library and the Guide on HOME.
    // Cover (one big cover at a time) is retired; its number stays taken, and
    // a saved Cover opens as Line. Entropy is the desktop of that name on the
    // HOME Menu's arrangement (Menu_Entropy.cpp).
    enum class UiMode { List, Line, Grid, Cover, Shelf, XMB, Flow, Deck, Metro, Blades, NXE, Entropy, Count };
    // The next layout to choose, `dir` steps along, past the retired one.
    inline UiMode StepUiMode(UiMode m, int dir) {
        const int n = (int)UiMode::Count;
        do m = (UiMode)(((int)m + dir + n) % n); while (m == UiMode::Cover);
        return m;
    }

    struct MenuItem {
        ItemKind    kind;
        u64         app_id = 0;
        std::string name;
        bool        is_gamecard  = false;
        bool        needs_update = false;
        bool        is_favourite = false;
        std::string hb_path;   // ItemKind::Homebrew: the .nro to launch
        // Argv to hand that .nro. Empty means "just its own path", which is the
        // hbmenu convention and what a plain homebrew launch has always sent;
        // a launcher shortcut puts the core and the ROM in here instead.
        std::string hb_argv;
        // XMB column this entry claims, overriding the one its kind would put it
        // in. Only launcher shortcuts set it - that is what makes a playlist a
        // column of its own rather than more entries under Homebrew.
        std::string category;
        u64         hb_icon = 0;
    };

    // Order games are listed in (favourites are always pinned above the rest).
    // New modes go on the end: the active one is persisted by number.
    enum class SortMode { Default, TitleAsc, TitleDesc, GamecardFirst,
                          RecentlyPlayed, MostPlayed, Count };

    struct AppEntry {
        u64         app_id;
        std::string name;
        bool        is_gamecard;
        bool        needs_update;
    };

    // What a list row shows besides its words: a colour, that it deletes, that it
    // does nothing just now, that it is the one playing.
    struct RowMark { bool swatch = false, danger = false, off = false, hot = false; SDL_Color col{}; };

    class Menu {
    public:
        enum class Action {
            None, LaunchApp, ResumeApp, TerminateApp,
            OpenAlbum, OpenUserPage, OpenNetConnect, OpenMiiEdit,
            OpenWebBrowser, OpenControllers, OpenHomebrewMenu,
            PowerSleep, PowerReboot, PowerShutdown, PowerPayload,
            LaunchHomebrew, LaunchHomebrewApp, FinishSetup, Quit,
            SwitchUser,
        };

        // Path of the .nro to launch, valid when OnButton returns LaunchHomebrew[App].
        const std::string &HomebrewPath() const { return m_hb_launch_path; }
        // Argv for that launch; empty for a plain .nro, in which case the daemon
        // falls back to the quoted path the way hbmenu does.
        const std::string &HomebrewArgv() const { return m_hb_launch_argv; }
        u64 HomebrewDonor() const { return m_hb_donor; }
        // The Vita game a LaunchApp is for, when the title is Vista's icon.
        const std::string &VitaGame() const { return m_vita_game; }
        // Looks for games Vista installed or removed; cheap when nothing changed.
        void RefreshVita();

        // Payload to chainload, valid when OnButton returns PowerPayload.
        const std::string &PayloadPath() const { return m_payload_path; }

        ~Menu();

        void Init(gfx::Gfx *gfx, AccountUid user, u64 suspended_app_id, bool start_oobe);

        // Heavier init (widgets: Lua parse + network) run after the first frame is
        // on screen, so a HOME press shows the menu sooner. Call each frame; no-ops
        // after the first call.
        // Post-first-frame init. This used to run inline on the main thread and
        // was the several-second stall you saw after frame one: curl's global
        // init, a Lua parse per widget, opening the mixer, pulling in the MP3 /
        // OGG / FLAC decoders and reading ~1.4 MB of WAV off the SD - none of it
        // needed to show or drive the menu.
        //
        // It now starts a worker and returns immediately; PollDeferred folds the
        // result in when it lands. None of the work touches the renderer (Gfx is
        // only ever passed into Widgets::Render, never held), which is what makes
        // moving it off the main thread safe.
        void InitDeferred();       // starts the worker, returns at once
        void PollDeferred();       // main thread: join + finish up once it is done
        static void DeferredTrampoline(void *self);
        // True once the worker has been joined and its results are safe to read.
        // Everything the worker builds - widgets, mixer, sound chunks - is gated
        // on this, because the main thread must not read them mid-construction.
        bool IsDeferredReady() const { return m_deferred_joined; }

        void SetApps(std::vector<AppEntry> apps);

        // Handle one logical button press. Returns an action (+ app id for launch).
        Action OnButton(Btn b, u64 &out_app_id);

        // Touch input from the host loop. phase: 0 = down, 1 = move, 2 = up.
        // Drives keyboard/color-picker taps, long-press drag for home widgets,
        // and double-tap-to-launch on the main screen. Returns an action (e.g.
        // LaunchApp) the same way OnButton does.
        Action OnTouch(int phase, int x, int y, u64 &out_app_id);
        Action TouchScreen(int phase, int x, int y, u64 &out_app_id);   // what is under the hints and pop-ups

        // The physical HOME button (main.cpp polls hidsys for it and calls
        // this on a fresh press; see its own comment there for why this is
        // separate from OnButton rather than one more Btn value). Deck mode:
        // opens the side menu, same as Minus. Every other mode: resumes the
        // suspended game, if there is one - a quick way back into it that
        // doesn't care what screen is currently up. Does nothing otherwise.
        Action OnHomeButton(u64 &out_app_id);

        // The lock screen (Menu_Lock.cpp): shown on waking (and at a cold
        // boot) when it is on, over every layout. resume: a game had the
        // screen when the console slept, so unlocking goes back to it.
        // Returns false when the lock is off (nothing shown).
        void MemoryLow() { m_mem_low = true; }   // new failed: drop every cache it can
        bool Lock(bool resume);
        bool Locked() const { return m_locked || m_lock_mode != 0; }
#ifdef SL_SIMULATOR
        bool SimOpen(const std::string &name);   // sim/src/sim_screens.cpp
#endif
#ifdef SL_QEXT
        void ShowPendingError() { ShowPowerError(); }   // the menu is not restarted to show it
#endif

        void Render();

        void SetSuspendedApp(u64 app_id);
        void ClearSuspendedApp();
        // HOME pressed while a game had the screen, and the game still runs:
        // Metro's Guide comes up over it (issue #36).
        // `frame` is the game's last picture, when there is one; the menu takes it.
        void OnHomeFromGame(SDL_Surface *frame = nullptr);
        // The same in two steps, for the loader runs the menu some frames before
        // the screen is its own: HomePressed while the game is still on it, then
        // OnHomeOpen. Until that the menu only shows the game's picture, and does
        // nothing with buttons meant for the game.
        void HomePressed(SDL_Surface *frame) { m_return_hold = true; OnHomeFromGame(frame); }
        void OnHomeOpen();
        void OnGameEnded() { StartReturn(nullptr); }   // it ended by itself
        bool WantsHomeFrame() const;

        // The daemon signals this when the SD card is pulled out while powered on.
        // The menu then shows a full-screen warning until the daemon reboots (all
        // menu content is served from the SD card, so we must not keep running).
        void ShowSdRemoved() { m_sd_removed = true; }
        // The host loads the app list on a worker thread; this shows a "Loading"
        // message on the home screen until it's ready.
        void SetLoading(bool v) { m_loading = v; }
        // Right stick, pushed in every frame by main(). Only Flow reads it.
        void SetRightStick(float x, float y) { m_rstick_x = x; m_rstick_y = y; }
        // Whether the right stick may move the cursor like the left one: not in
        // Flow, which uses it to look around and spin the selected box.
        bool RightStickNavigates() const { return m_ui_mode != UiMode::Flow; }
        // ZL and ZR both held, polled each frame: a second of it blows the
        // layout up (Menu_Boom.cpp).
        void SetTriggers(bool both) { m_trig_held = both; }
        bool UsbTransfer() const { return m_usb_mtp; }   // start the MTP server at all
        void SetUser(AccountUid uid, const char *nickname);
        void SetStatus(const char *msg);

        // The input loop marks whether a directional press is a fresh press or
        // an auto-repeat; the list wraps only on a fresh press at an end.
        void SetNavFresh(bool fresh) { m_nav_fresh = fresh; }

        // Developer overlay (L + R + Minus). Drawn over whatever screen is up,
        // and it never consumes input, so the menu behaves identically with it
        // on - what it measures is the menu as it normally runs.
        void ToggleDebugOverlay();

        // True once the menu has asked the daemon to show the keyboard; the host
        // loop should then let the applet exit so qlaunch can show swkbd.
        bool WantsExit() const { return m_want_exit; }

        // An action the menu deferred rather than returning from OnButton, and
        // which is now ready. The launch bounce needs this: dispatching a launch
        // exits the applet immediately, so there would be no frames left to
        // animate in. The host polls this after Render and dispatches it exactly
        // as it dispatches an OnButton result. Returns None when there is
        // nothing waiting, and clears itself when it returns anything else.
        Action TakePendingAction(u64 &out_app_id);

    private:
        enum class Screen { Oobe, Welcome, Main, Theming, Themes, ThemeEditor, ColorPicker,
                            Fonts, Widgets, WidgetOptions, Keyboard, Music, Homebrew, About,
                            SysEntries, Power, Payloads, Album, FlowMenu, FlowSettings, Files,
                            Network, CoverPicker, Bluetooth,
                            // Deck: its side menu, the full-library grid, and the
                            // reader a news card opens into.
                            DeckMenu, DeckLibrary, DeckNews,
                            MetroGames,     // Metro's "my games" card view
                            Discord,
                            MiiPicker };
        enum class Dialog { None, ConfirmCloseForLaunch, ConfirmCloseGame, ConfirmPower,
                            ConfirmRetroArch, ConfirmDelete, ConfirmThemeDelete, ConfirmUpdate,
                            ConfirmForget, ConfirmSignOut,
                            ConfirmImport, ConfirmImportDiscord, ConfirmUninstall,
                            CrashReport,    // a notice: one OK, no choice
                            ImportDone };   // a notice too, whose OK restarts the menu
        bool DialogIsNotice() const { return m_dialog == Dialog::CrashReport || m_dialog == Dialog::ImportDone; }

        // Brings a setup over from the HOME menu before slaunch - uLaunch,
        // CardsNX or HomeNX - and clears what of it could come back over
        // slaunch. The menu offers it once per account when the main screen
        // first comes up, and Theming offers it any time. See Menu_Import.cpp.
        bool m_import_checked = false;   // looked for one this run
        bool m_import_avail   = false;   // Theming shows the row
        bool m_import_discord = false;   // yes to the Discord sign-in
        int  m_import_step    = 0;       // 1: a frame of "Bringing...", 2: do it
        std::vector<cfg::import::Source> m_import_src;
        std::vector<sl::migrate::Fix>    m_import_fixes;
        void   CheckImport();
        bool   FindImport();             // anything to bring over or clear up
        void   AskImport();
        Action OnImportAnswer(bool yes);
        void   RunImport();
        void   MarkImportAsked();
        // Once per start: anything that crashed since the menu last looked
        // left a report in atmosphere/crash_reports (fatal_reports for a
        // fatal error), and gets a dialog saying so. See the definition.
        bool m_crash_checked = false;
        void CheckCrashReports();

        void RebuildItems();

        // Chooses and plays the cue for a press, from what the handler did.
        void   PlayButtonSfx(Btn b, Action a);
        // Raised by a handler when its press deserves the confirmation cue
        // rather than the ordinary click; cleared before every dispatch.
        bool   m_sfx_confirm = false;

        // A file under this account's config folder,
        // "sdmc:/slaunch/config/users/<account id>/<filename>". See UserCfg.hpp
        // for which settings are per account and which belong to the console.
        std::string GetUserConfigPath(const char *filename) const;
        void        EnsureUserConfigDir() const;

        // The per-screen routing OnButton and OnTouch both funnel through, so
        // a tap gets the same PlayButtonSfx() cue a button press does. See the
        // definition for why this is split out of OnButton.
        Action DispatchButton(Btn b, u64 &out_app_id);
        Action RouteButton(Btn b, u64 &out_app_id);   // the routing alone, without the sound

        Action OnButtonOobe(Btn b);
        Action OnButtonMain(Btn b, u64 &out_app_id);
        // What an A press on m_items[m_cursor] does; also called directly by
        // DeckMenu/FlowMenu for their own selection. See its own definition.
        Action ActivateSelected(u64 &out_app_id);
        // The same for an entry that need not be in m_items: Metro has tiles for
        // system entries the user hid from the list.
        Action ActivateItem(MenuItem it, u64 &out_app_id);
        Action OnButtonOptions(Btn b, u64 &out_app_id);
        Action OnButtonTheming(Btn b);
        Action OnButtonAbout(Btn b);
        void   DrawAbout();

        // network screen
        // nifm answers over IPC, so the values are polled on a timer and cached
        // rather than read per frame.
        Action OnButtonNetwork(Btn b);
        // Bluetooth: the radio, and pairing audio devices (headphones,
        // speakers). Controllers pair through the Controllers entry.
        struct BtDevice {
            BtdrvAddress addr; std::string name; bool connected = false;
            std::string Label() const;   // its name, or its address if it has none
        };
        struct BtStatus {
            bool ok = false;           // btm:sys available
            bool audio = false;        // 13.0.0+: audio devices can be paired
            bool radio = false, searching = false;
            std::vector<BtDevice> paired, found;
        };
        BtStatus m_bt{};
        BtdrvAddress m_bt_forget{};   // the one the dialog asks about
        int      m_bt_cursor = 0;
        u64      m_bt_tick = 0;
        bool     m_bt_init = false;
        void   RefreshBluetooth(bool force);
        int    BtRowCount() const;
        void   DrawBluetooth();
        Action OnButtonBluetooth(Btn b);
        void   DrawNetwork();
        void   RefreshNetwork(bool force);
        struct NetStatus {
            bool        connected = false;
            bool        ethernet  = false;
            bool        wifi_on   = true;
            int         strength  = 0;      // 0-3
            std::string name;               // SSID / profile name
            std::string ip;
        };
        NetStatus m_net{};
        int       m_net_cursor = 0;
        u64       m_net_tick   = 0;

        // power screen
        // Replaces the old "+ sleeps immediately": sleep, restart, power off, and
        // (when payloads are present on the SD) chainloading one of them.
        Action OnButtonPower(Btn b);
        void   DrawPower();
        void   EnterPower();          // scan payloads, build the rows, show it
        void   BuildPowerRows();      // which rows are offered right now
        Action OnButtonPayloads(Btn b);
        void   DrawPayloads();
        void   ScanPayloads();        // .bin files under the usual payload folders
        // Ask before anything that closes a running game / drops the console.
        void   AskPower(Action act, const char *prompt);
        void   ShowPowerError();      // one-shot reason left by a failed chainload
        std::vector<int>         m_power_rows;      // row ids currently shown
        int                      m_power_cursor  = 0;
        std::vector<std::string> m_payloads;        // full paths of the .bin files
        std::vector<std::string> m_payload_names;   // display names, same order
        int                      m_payload_cursor  = 0;
        bool                     m_payloads_scanned = false;
        std::string              m_payload_path;    // set on Action::PowerPayload
        Action      m_power_confirm = Action::None; // what ConfirmPower will run
        std::string m_dialog_title;
        std::string m_dialog_note;                  // optional line under it

        // play statistics (pdm)
        // Total play time / last played per title, for the two play-based sorts
        // and the info line on the main screen. Queried on a worker so the pdm
        // round-trips never sit on a frame.
        static void PlayStatsTrampoline(void *self);
        void StartPlayStats();        // no-op while one is already running
        void PollPlayStats();         // main thread: swap results in when it ends
        void LoadPlayCache();         // last run's numbers, for the first frame
        void SavePlayCache() const;
        const play::PlayInfo *Play(u64 app_id) const;
        Thread m_play_thread{};
        std::vector<u64>            m_play_ids;      // worker input (ids snapshot)
        std::vector<play::PlayInfo> m_play_result;   // worker output
        std::unordered_map<u64, play::PlayInfo> m_play;  // live stats by title id
        bool m_play_running = false;
        bool m_play_dirty   = true;   // app list changed -> re-query
        std::atomic<bool> m_play_done{false};

        // Post-setup welcome screen: greets the user by name over the opening
        // jingle, then hands off to the main menu (A skips).
        Action OnButtonWelcome(Btn b);
        void   DrawWelcome();
        void   EnterWelcome();        // pick a greeting, start the timer
        u64    m_welcome_start = 0;   // tick the welcome screen was entered
        int    m_welcome_msg   = 0;   // index into the greeting pool (picked on entry)
        bool   m_welcome_enabled = true;   // setting (persisted)

        // Which system entries are hidden from the main menu (bit per ItemKind).
        // Theming is never hideable, so the toggles stay reachable.
        u32  m_sys_hidden = 0;
        bool IsSysHidden(ItemKind k) const;
        void ToggleSysHidden(ItemKind k);
        void LoadSysEntries();
        void SaveSysEntries();
        Action OnButtonSysEntries(Btn b);
        void   DrawSysEntries();
        int  m_sys_cursor = 0;

        // "Random game": rolls through the library, lands on one, launches it.
        // Blocking (a few seconds) so it can return the launch action directly.
        u64  RollRandomGame();
        void DrawRollFrame(const std::vector<const MenuItem *> &pool, int idx, bool settled);
        // Shown once per console boot: these tag which boot we already greeted,
        // so returning from a game doesn't replay it.
        bool   BootWelcomePending() const;
        void   MarkBootWelcomed() const;

        // Optional online update check (opt-out in OOBE + Theming > About). Runs a
        // worker on menu start when enabled; sets m_upd_available if GitHub's latest
        // release is newer than this build. Never blocks the UI.
        static void UpdateCheckTrampoline(void *self);
        void StartUpdateCheck();
        void PollUpdateCheck();
        void CheckUpdatesNow();           // About's A: check now and say what came of it
        void AskUpdate();                 // the question, with the size when known
        void MarkUpdateSeen();            // answered: not asked about this release again
        Thread m_upd_thread{};
        bool   m_upd_running   = false;
        bool   m_upd_checked   = false;   // GitHub answered (set on the worker, read after m_upd_done)
        u64    m_upd_tick      = 0;       // last try, for the retry while offline
        bool   m_upd_manual    = false;   // CheckUpdatesNow's, answered when it ends
        std::atomic<bool> m_upd_done{false};
        bool   m_check_updates = true;    // setting (persisted)
        bool   m_upd_available = false;
        std::string m_upd_latest;         // e.g. "v0.6.0" when an update is found
        std::string m_upd_zip;            // its "-sd.zip", for the update below
        std::vector<ota::Entry> m_upd_plan;   // what it would download, worked out before asking
        u64    m_upd_bytes     = 0;       // and how much that is

        // The update itself, in the menu (Menu_Update.cpp): only the files that
        // changed, no installer. A pop-up over the layout, in the layout's look.
        enum class OtaStep { Off, Busy, Done, Same, Failed };   // Busy: m_ota_pr.stage says which part
        static bool CanOta();             // this build installs the release's layout
        void   StartOta();
        void   PollOta();
        static void OtaTrampoline(void *self);
        Action OnButtonUpdate(Btn b);
        void   DrawUpdate();
        OtaStep m_ota = OtaStep::Off;
        std::string m_ota_err;
        std::vector<ota::Entry> m_ota_files;
        ota::Progress m_ota_pr;
        Thread m_ota_thread{};
        bool   m_ota_running = false;
        std::atomic<bool> m_ota_finished{false}, m_ota_ok{false};
        u64    m_ota_tick = 0;            // when it opened, for the animations
        int    m_about_scroll  = 0;       // first visible changelog line in About
        struct AboutLine { bool head; std::string text; };
        std::vector<AboutLine> m_about_lines;     // the changelog as drawn: long lines wrapped
        std::string            m_about_lines_for; // the language, font and width that is for
        const std::vector<AboutLine> &AboutLines();
        // Anonymous online count (opt-out, Theming). While the menu is up it
        // posts a random install id and the version every few minutes; the
        // server only counts distinct ids. Nothing else is sent.
        static void PingTrampoline(void *self);
        void   PollPing();
        Thread m_ping_thread{};
        bool   m_ping_running = false;
        std::atomic<bool> m_ping_done{false};
        u64    m_ping_tick    = 0;
        bool   m_online_count = true;     // setting (persisted)
        // A layout's small line about the selected game (its counter, play
        // time...): align -1 starts at x, 0 centers on it, 1 ends there.
        void   TextAligned(gfx::FontSize fs, int x, int y, SDL_Color c, const std::string &s, int align = -1);
        bool   m_discord_alerts = true;    // setting (persisted): connect at start for DM/mention banners
        bool   m_discord_game_alerts = true; // setting (persisted): those banners over a running game too
        bool   m_discord_rpc = true;       // setting (persisted): "Playing <game>" on Discord
        // setting (persisted): "" = notify.wav/.mp3, "off", else a file in kNotifySoundDir
        std::string m_discord_sound;
        void PlayNotifySound();
        bool   m_fm_pick = false;          // Files is choosing a file to send on Discord
        // Files is choosing a picture for one of a game's art slots (CustomArt):
        // the slot's file name, the game, and the screen to go back to.
        const char *m_fm_art = nullptr;
        u64    m_fm_art_id = 0;
        Screen m_fm_art_back = Screen::Main;
        void   PickArtFile(int kind);                    // kArtKinds index
        void   ApplyArtFile(const std::string &src);     // copy it into custom/<id>/
        void   DropArtFor(u64 id);                       // forget every cached picture of a game
#ifdef SL_QEXT
        struct DiscordUi *m_dc = nullptr;  // Menu_Discord.cpp
        void   OpenDiscord();
        Action OnButtonDiscord(Btn b);
        void   DrawDiscord();
        void   PollDiscord();
        void   DiscordExit();
        void   DiscordKeyboardDone(bool ok);
        void   DiscordBuildLists();
        void   DiscordBuildChat();
        void   DrawDiscordQr(const std::string &text, int x, int y, int size);
        // Chat row `row` (an Audio or Video one): fetch it, then play it. A
        // video plays full screen on m_album_video (DrawDiscordVideo).
        void   DiscordPlay(int row);
        void   DrawDiscordVideo();
        SDL_Texture *DiscordPicture(const std::string &url, int w = 40, int h = 40, const std::string &alt = "");
        // Draws it (the current frame, for a GIF); false while it loads.
        bool   DiscordDraw(const std::string &url, int x, int y, int w, int h, Uint8 a = 255,
                           const std::string &alt = "");
        void   DiscordAttach(const std::string &path);   // a file picked in Files
        void   OnTouchDiscord(int phase, int x, int y);
        void   DiscordSignOut();
        bool   DiscordDrags() const;   // a finger going down does nothing yet
        // Text with its emoji drawn as pictures, cut to maxw with "..." (0: no cut);
        // returns the width drawn. Everything Discord names goes through it.
        int    DiscordText(gfx::FontSize fs, int x, int y, SDL_Color c, const std::string &text, int maxw = 0);
        void   DrawDiscordBanner();                      // a DM or mention, over any screen
        bool   DiscordBannerTouch(int x, int y);         // a tap on it opens that chat
        bool   m_ban_swallow = false;                    // the rest of that touch goes nowhere
        bool   m_dc_tried = false;                       // the background connect for alerts
        u64    m_rpc_id = 0;                             // the game in the Rich Presence
        void   DiscordSetGame(u64 app_id);
    public:
        void   DiscordSuspend(u64 game = 0);   // a game (its id) or applet is taking over
        void   DiscordResume();                // the menu is on screen again
    private:
        void   GameToastStart();               // pop-ups over the game (qext/GameToast)
#endif
        bool   m_usb_mtp = true;          // setting (persisted): USB file transfer (MTP)
        Action OnButtonThemes(Btn b);
        Action OnButtonEditor(Btn b);
        Action OnButtonColorPicker(Btn b);
        Action OnButtonFonts(Btn b);
        Action OnButtonWidgets(Btn b);
        Action OnButtonWidgetOptions(Btn b);
        Action OnButtonMusic(Btn b);
        Action OnButtonHomebrew(Btn b, u64 &out_app_id);
        // Starts a title, or goes back to it if it is the one running. `vita`: the
        // game Vista's icon starts into. `bounce`: Flow and Metro animate it first.
        Action LaunchTitle(u64 id, const std::string &vita, bool bounce, u64 &out_app_id);
        // Starts a .nro as an application if a donor is set, else as an applet;
        // Vista and its games as titles, which is the only way they run.
        Action LaunchNro(const std::string &path, const std::string &argv, bool applet,
                         bool bounce, u64 &out_app_id);
        void OpenHomebrewBrowser();       // scan (lazily) + show the .nro list

        // Album (screenshot browser)
        // Screenshots live under sdmc:/Nintendo/Album/<year>/<month>/<day>/.
        // Exactly one image is ever decoded at a time - the selected one - and
        // it is freed the moment the cursor moves off it. A console can hold
        // thousands of 1280x720 JPEGs, so a thumbnail cache here would be a
        // straightforward way to run the menu out of memory.
        Action OnButtonAlbum(Btn b);
        void   OpenAlbumViewer(bool videos = false);   // scan + show the browser; videos: clips only
        // tiles (UiMode::Grid)
        // A Windows 8 / Windows Phone start screen: flat tiles on a fixed unit
        // grid, some of them live. Games are one unit; the Album and Music tiles
        // are two wide and show content rather than an icon.
        struct TileRect { int item; int x, y, w, h; };
        void BuildTiles(std::vector<TileRect> &out) const;
        int  TileNeighbour(int dir) const;   // 0 left, 1 right, 2 up, 3 down
        int  TileRowOf(int item) const;      // packed row an entry landed on
        int  TileRowCount() const;
        int  TileFirstInRow(int row) const;  // leftmost entry on a row
        int  TileMaxScroll() const;          // rows the view can travel

        // Wall shape. The counts are the user's; everything else is derived from
        // them so the tiles always square up inside the band.
        int  TileCols()    const { return m_tile_cols; }
        int  TileRowsVis() const { return m_tile_rows; }
        int  TileUnit()    const;    // one square unit, sized to fit
        int  TilePitch()   const;
        int  TileWideW()   const;    // two units and the gap between them
        int  TileLeft()    const;    // x of column 0
        int  TileTop()     const;    // y of row 0 at scroll 0
        int  TileRowsOf(int h) const;
        void SetTileCols(int n);
        void SetTileRows(int n);
        // Anti-aliasing. Read by main() straight from the config before Gfx is
        // created, because it decides how the renderer is built; the copy here
        // is only so Theming can show and change it.
        bool m_antialias = false;
        int  m_tile_cols = 9;
        int  m_tile_rows = 4;

        // per-entry tile customisation
        // Size and colour, keyed by ItemKey and persisted to config/tiles.txt.
        // A key with no matching entry anywhere else is also how a widget tile
        // is remembered - the config is the only record that it exists.
        struct TileCfg {
            int       w = 0, h = 0;      // units; 0 means "use the kind's default"
            bool      has_color = false;
            SDL_Color color {};
            int       name = 0;          // label: 0 follows m_tile_names, 1 shown, 2 hidden
        };
        bool      TileNameShown(const std::string &key) const;
        std::unordered_map<std::string, TileCfg> m_tilecfg;
        void      LoadTileCfg();
        void      SaveTileCfg();
        TileCfg  &TileCfgFor(const std::string &key);
        void      TileSpan(const MenuItem &it, int &w, int &h) const;
        void      CycleTileSize(const std::string &key);
        const char *TileSizeLabel(const std::string &key) const;

        // Displayed colours, eased toward the configured ones each frame so a
        // recolour arrives as a fade rather than a jump.
        std::unordered_map<std::string, SDL_Color> m_tile_shown;
        SDL_Color TileShownColor(const std::string &key, SDL_Color target);

        // Widget tiles render through a scratch target at the width widgets are
        // authored for, then scale into whatever box they were given. One
        // texture serves every widget tile, because each is drawn and blitted
        // before the next one starts.
        SDL_Texture *m_tile_wscratch = nullptr;
        void FreeWidgetTileTextures();
        int  WidgetIndexByName(const std::string &n);
        void DrawWidgetTile(const TileRect &r, const MenuItem &it, Uint8 a);
        // Any widget, scaled to fit a box (the wall's tiles, Blades' legend band).
        void DrawWidgetIn(widgets::IWidget *w, const TileRect &r, Uint8 a);
        // The layouts where widgets float over the home screen, dragged about by
        // touch. Deck, Metro and Blades place them themselves, or not at all.
        bool WidgetsFloat() const {
            return m_deferred_joined && m_widgets.AnyEnabled() && m_ui_mode != UiMode::Deck &&
                   m_ui_mode != UiMode::Metro && m_ui_mode != UiMode::Blades && m_ui_mode != UiMode::Entropy;
        }
        void AddWidgetTile(int widget_index);
        // By value: it rebuilds the entry list, which is where the caller's
        // reference would have been living.
        void RemoveWidgetTile(std::string name);
        void DrawTileFace(const TileRect &r, const MenuItem &it, bool sel, Uint8 a, int pass = -1);
        SDL_Color TileColor(int idx) const;  // theme accent, hue-shifted per tile
        void UpdateLiveAlbum();              // advance the cycling picture tile

        // The picture tile holds one image and cross-fades to the next, so at
        // most two are ever decoded - a tile is 304x148, so this is cheap.
        SDL_Texture *m_tile_pic      = nullptr;
        SDL_Texture *m_tile_pic_next = nullptr;
        int          m_tile_pic_idx  = -1;
        u64          m_tile_pic_tick = 0;
        float        m_tile_pic_fade = 1.0f;

        void   ScanAlbum();               // fill m_album from the SD
        void   EnsureAlbumTexture();      // decode the selected shot, free the old
        void   FreeAlbumTexture();
        // Video clips (.mp4) in the album are played back in the menu on NVDEC
        // (gfx::VideoPlayer) rather than handed to the system Album applet.
        // PlayAlbumVideo mutes the background music for the clip's duration and
        // returns false if it cannot be opened; StopAlbumVideo restores the
        // music to whatever state it was in before the clip started.
        bool   PlayAlbumVideo(const std::string &path);
        void   PreviewAlbumVideo(const std::string &path);   // silent, in the list panel
        void   StopAlbumVideo();
        std::vector<std::string> m_album; // screenshot paths, newest last
        int          m_album_cursor  = 0;
        // Animated position of the list, chasing m_album_cursor. Wrapping from
        // the last shot back to the first is snapped rather than animated, so
        // the list does not fly the whole length of the library to get there.
        float        m_album_scroll  = 0.0f;
        bool         m_album_scanned = false;
        bool         m_album_full    = false;  // fullscreen view of the selection
        SDL_Texture *m_album_tex     = nullptr;
        int          m_album_tex_idx = -1;     // which m_album entry m_album_tex is
        // Album clip playback (see PlayAlbumVideo / StopAlbumVideo). Owns its own
        // decode thread + GPU texture, independent of m_video_player (the
        // wallpaper), so a clip can play on top of a video wallpaper.
        gfx::VideoPlayer m_album_video;
        bool         m_album_video_active = false;   // a clip is currently playing
        std::string  m_album_video_path;             // which m_album entry is open
        bool         m_album_video_ok     = false;   // ...and whether it opened
        bool         m_album_music_was_on = true;    // music state before the clip
        // Full screen viewer state (see AlbumShow / DrawAlbumViewerUi).
        bool         m_album_slideshow  = false;
        bool         m_album_ui_pinned  = false;     // photo info bar kept up
        u64          m_album_ui_tick    = 0;         // last input, for the fade
        u64          m_album_slide_tick = 0;         // when the current slide began
        void         AlbumShow(int i);
        void         AlbumPokeUi();
        void         DrawAlbumViewerUi();
        void LoadHbPins();                // pinned homebrew paths (main-menu entries)
        void SaveHbPins();
        // Pinned .nro -> name + cached icon; resolved on a worker (StartResolvePins).
        bool IsHbPinned(const std::string &path) const;
        void ToggleHbPin(const std::string &path);
        // Homebrew favourites (by .nro path): a favourited pin joins the games'
        // favourites group at the top of the menu, with the same leading star.
        bool IsHbFavourite(const std::string &path) const;
        void ToggleHbFavourite(const std::string &path);
        void LoadHbFavourites();
        void SaveHbFavourites();
        void LoadHbDonor();               // the game slot used to run homebrew as an app
        void SaveHbDonor();
        Action OnButtonKeyboard(Btn b);
        void DrawKeyboard();
        // Which on-screen key is at (x,y)? Fills row/col to match DrawKeyboard's
        // layout (row kKbSpecialRow is the special row). Returns false on a miss.
        bool KbKeyAt(int x, int y, int &row, int &col) const;
        Action OnButtonDialog(Btn b, u64 &out_app_id);

        // Theme editor helpers.
        void ScanWallpapers();      // list background images under slaunch/themes

        // Icon packs
        void ScanIconPacks();       // discover packs under slaunch/icon_packs
        void LoadIconPackSetting(); // read saved icon pack selection
        void SaveIconPackSetting(); // persist icon pack selection
        // back is where B/A return to, and preview drives the theme live-refresh
        // that only makes sense while editing a theme's own colours.
        void OpenColorPicker(SDL_Color *target, Screen back = Screen::ThemeEditor,
                             bool preview = true);
        void CycleBackground(int dir);  // Gradient <-> Ribbon
        void CycleWallpaper(int dir);    // cycle photo overlay independently

        // Favourites + sorting.
        bool IsFavourite(u64 app_id) const;
        void ToggleFavourite(u64 app_id);
        void LoadFavourites();
        void SaveFavourites();
        void LoadSort();
        void SaveSort();
        void LoadOrder();           // custom entry order (applied in Default sort)
        void SaveOrder();
        void MoveSelected(int dir); // move mode: shift the held entry by dir (+1/-1)
        std::string ItemKey(const MenuItem &it) const; // stable per-entry order key
        void SelectByKey(const std::string &key);      // move cursor to that entry
        bool SelectApp(u64 app_id); // move cursor to the item for app_id; false if absent
        void BuildOptions();
        int  UnplacedWidgets();   // widgets not already on the wall        // populate the X-menu for the current selection

        // Appearance settings (text alignment) + custom game names.
        void LoadSettings();
        void SaveSettings();
        void LoadNames();
        void SaveNames();
        const std::string *CustomName(u64 app_id) const;
        SDL_Texture *HbCustomIcon(const MenuItem &it);
        void DropHbCustom(const std::string &key);      // forget its picture so the next draw reloads it
        std::string HbStem(const MenuItem &it) const;   // lowercase file name of the .nro or ROM, no extension
        std::string m_pick_hb_stem, m_pick_hb_key;      // picker target is homebrew when the stem is set
        static constexpr const char *kHbCustomDir = "sdmc:/slaunch/icons_custom/homebrew/";
        std::unordered_map<std::string, std::string> m_hb_names;   // homebrew ItemKey -> custom name (hb_names.txt)
        void SetCustomName(u64 app_id, const char *name);
        void RenameSelected();      // software-keyboard rename of the selected game

        // Keyboard bridge (swkbd runs in the daemon; see Protocol.hpp).

        // Fit text into a pixel width, appending "..." when it has to be cut.
        // Cuts on a UTF-8 boundary (so a multi-byte glyph is never split in
        // half) and finds the cut by bisection, which keeps a long name to a
        // handful of width probes instead of one per dropped byte - each probe
        // otherwise rasterises and caches a throwaway string.
        std::string Ellipsize(const std::string &s, int maxw, gfx::FontSize fs) const;

        void DrawBackground();
        void DrawThemeBackdrop();
        void DrawBackdrop();   // the same, for a picture that stands on its own: Blades' too
        void DrawTopBar(const char *center_title);
        // XMB header: title hard left, clock and battery hard right. Takes an
        // already-localized title, since its two callers get theirs from
        // different places.
        void DrawXmbHeader(const char *title);
        // "Downloading..." only - the one hint that isn't a button prompt.
        // Everything else goes through the icon overload below.
        void DrawHint(const char *hint);
        void DrawHint(std::initializer_list<HintSeg> segs);
        // Tappable "go back" corner, drawn on every non-Main screen; see the
        // definition and the kBackTap* constants for why it exists.
        void DrawBackTap();
        void BackTapBox(int &x, int &y) const;   // its corner: drawn and hit-tested from here
        void DrawStatusHint(std::initializer_list<HintSeg> segs); // fresh status line (if any) + hint
        // Shared main-menu-style carousel used by the sub-screens too. Each row
        // is a label plus an optional right-hand value string.
        void DrawCarousel(const std::vector<std::string> &labels,
                          const std::vector<std::string> &values,
                          int cursor, float &scroll_pos);
        // XMB-styled variant of the above, used for every sub-screen while the
        // main layout is XMB so the whole menu reads as one thing.
        // alpha scales the whole column, so a caller sliding a category row can
        // cross-fade the list under it the way the main screen does.
        void DrawCarouselXmb(const std::vector<std::string> &labels,
                             const std::vector<std::string> &values,
                             int cursor, float &scroll_pos, Uint8 alpha = 255);
        void DrawOobe();
        void DrawMain();
        void DrawMainList();        // original text carousel
        void DrawMainLine();        // horizontal cover carousel (EmulationStation)
        void DrawMainGrid();        // page of icon tiles
        void DrawMainShelf();       // Xbox-360-style uniform cover row
        void DrawMainShelfPs();     // PS4-style flat tile row (Shelf's default)
        void DrawMainXmb();          // PSP/PS3 cross-media bar
        // The Xbox 360's first two dashboards, both views of XMB's bar (Menu_Xbox.cpp).
        void DrawMainBlades();
        void DrawMainNxe();
        bool XboxStep();                              // eases the bar; false = nothing to draw
        std::string XboxInfo(const MenuItem &sel);    // play time, running, update
        // What Blades says about the selected game: from Nintendo's store
        // search, and Wikidata for what the store lacks (all of it for a
        // port's forwarder) and the critics' score, fetched once on a worker
        // and kept in slaunch/covers/<title id>_info.txt. nullptr until it is in.
        struct GameInfo {
            std::string genre, maker, players, esrb, source;   // source: whose score
            int year = 0, score = -1, recommend = -1;
        };
        const GameInfo *BladesInfo(const MenuItem &it);
        // The selected game's page beside the list, as the 360's were: a black
        // glass sheet, the picture and name, its stars, then labelled rows.
        void DrawBladesGameInfo(const MenuItem &it, const GameInfo *gi, int x, int y, int w, int h, Uint8 a);
        static void InfoTrampoline(void *self);
        std::map<u64, GameInfo> m_info;               // main thread only, by title id
        std::set<u64> m_info_tried;                   // asked for this run, found or not
        Thread m_info_thread{};
        bool   m_info_running = false;
        std::atomic<bool> m_info_done{false};
        u64    m_info_id = 0;                         // the worker's request...
        std::string m_info_name;
        GameInfo m_info_result;                       // ...and its answer
        bool   m_info_ok = false;
        int  BladesColAt(int x, int y) const;
        int  BladesItemAt(int x, int y) const;
        int  NxeColAt(int x, int y) const;
        int  NxeItemAt(int x, int y) const;
        int  XboxItemPitch() const;                   // finger travel per entry
        int  m_xb_hint_x = 120;                       // where the main screen's button legend starts
        int  m_xb_hint_y = 0;                         // its line, 0 = the usual one
        bool m_xb_hint_flip = false;                  // word first, button last, ending at m_xb_hint_x
        // Skins: a folder of the user's own images in sdmc:/slaunch/skins/<blades|nxe>/<name>
        // that Blades and NXE draw from in place of their built-in look. See SKINS.md.
        struct XboxSkin;
        XboxSkin   *m_xskin = nullptr;                // the loaded one (current layout's)
        std::string m_skin_blades, m_skin_nxe = "dashboard";   // setting (persisted): folder name, "" = built-in
        std::string m_xb_font;                        // the skin's font.ttf, "" = Selawik
        XboxSkin   &Skin();                           // the current layout's, loaded on first use
        void        XboxSkinDrop();                   // free it; the next Skin() reloads
        void        LayoutLeft(UiMode old);           // free and reset what only that layout used
        void        XboxSoundsReload();               // the layout's sounds, after a skin or layout change
        std::string XboxSoundPack() const;            // where the Xbox layouts' sounds come from
        std::string &XboxSkinName() { return m_ui_mode == UiMode::NXE ? m_skin_nxe : m_skin_blades; }
        SDL_Texture *SkinButton(char k);              // the skin's A/B/X/Y glyph, or null
        // Builds skins/<layout>/dashboard from the .xzp packages the user put in
        // skins/import/<blades|nxe>. Returns how many skins it made (0: nothing there).
        int         XboxSkinImport(std::string *made_names = nullptr);
        bool        m_xb_imported = false;            // looked for packages this session
        // The layouts that browse m_xmb_cols.
        bool XmbModel() const { return m_ui_mode == UiMode::XMB || m_ui_mode == UiMode::Blades || m_ui_mode == UiMode::NXE; }
        bool XboxOld() const  { return m_ui_mode == UiMode::Blades || m_ui_mode == UiMode::NXE; }
        // Blades carries its look across every screen: the same frame, header,
        // lists and pop-ups, in the colour of the blade that is open.
        bool BladesUi() const;                        // the Blades look applies to this screen
        bool BladesWide() const;                      // ...as one blade across the whole screen
        void BladesSpan(int &left, int &right) const; // where a screen's contents go
        int  BladesTitleY() const;                    // the header's text line
        int  BladesHintY() const;                     // the legend's
        SDL_Color BladesColorOf(int col);             // a blade's colour: the skin's, or its own
        // Blades and Metro bring their own colours. Every screen reads its
        // colours from the theme, so theirs stand in for it while their look applies.
        void LayoutThemeSync();
        void BladesTheme(Theme &t);
        void MetroTheme(Theme &t) const;
        bool MetroUi() const;                         // Metro in its own colours, on this screen
        int  MetroListRowAt(int y, float scroll, int rows) const;   // the row under a finger
        Theme m_layout_theme{};
        void XbCard(float x, float y, float w, float h, float r, float shadow, SDL_Color fill, Uint8 a = 255);
        void DrawBladesFrame();
        void DrawBladesHeader(const char *title);
        void DrawCarouselBlades(const std::vector<std::string> &labels,
                                const std::vector<std::string> &values, int cursor, float &scroll_pos);
        int  BladesListRowAt(int y, float scroll, int rows) const;   // the row under a finger
        int  BladesPopup(int cw, int ch, const std::string &title);  // dim, card, title bar; returns its x
        void DrawBladesOptions();
        void DrawBladesDialog();
        // NXE, everywhere: the same idea as Blades, on NXE's dark glass.
        bool NxeUi() const;
        void NxeTheme(Theme &t);
        void DrawNxeFrame();
        void DrawNxeHeader(const char *title);
        void DrawCarouselNxe(const std::vector<std::string> &labels,
                             const std::vector<std::string> &values, int cursor, float &scroll_pos);
        int  NxeListRowAt(int y, float scroll, int rows) const;
        int  NxePopup(int cw, int ch, const std::string &title);     // returns its x
        void DrawNxeRow(int x, int y, int w, bool sel, const char *label);
        void DrawNxeOptions();
        void DrawNxeDialog();
        void NxePanel(const MenuItem &it, float x, float y, float w, float h, float a, float lit, bool front);
        SDL_Texture *NxeIcon(const char *name);
        void DrawNxeLibrary();
        void DrawMainFlow();         // WiiFlow-style 3D coverflow
        int  FlowItemAt(int px, int py) const;  // box under a touch, or -1
        float m_rstick_x = 0.0f, m_rstick_y = 0.0f;

        // Layout explosion (Menu_Boom.cpp). src: the piece's rect in the
        // capture atlas; hx,hy: where it sat on screen; x0,y0,a0: where it
        // was when reassembly began; ride: seconds left travelling with the
        // scroll before it falls; home_ok: from the first capture, so it has a
        // place to go back to. depth > 0: a 3D box (images, cards) that
        // tumbles about rx, ry and breaks on a hard hit; nocrack: seconds
        // before a fresh fragment may break again.
    public:
        struct BoomPiece {
            SDL_FRect src; float hx, hy, x, y, vx, vy, a, va, x0, y0, a0, delay, ride;
            float rx, ry, vrx, vry, rx0, ry0, depth, nocrack;
            bool home_ok, crack;
        };
    private:
        std::vector<BoomPiece> m_boom;
        std::unordered_set<u64> m_boom_keys;               // what is already flying
        std::unordered_map<u64, SDL_FPoint> m_boom_prev;   // last capture, for the scroll speed
        bool  m_trig_held = false, m_trig_spent = false, m_boom_scroll_done = false;
        u64   m_trig_tick = 0;
        int   m_boom_state = 0;                            // off, flying, back
        int   m_boom_scrolled = 0;                         // steps taken, undone on the way back
        Btn   m_boom_dir = Btn::Down;
        float m_boom_ox = 0, m_boom_oy = 0, m_boom_vx = 0, m_boom_vy = 0;
        u64   m_boom_tick = 0, m_boom_last = 0, m_boom_step = 0;
        void PollBoom();
        bool DrawBoom();                                   // true: it drew the frame
        void DrawBoomFire(float t);
        bool BoomCapture(bool blast);
        void StepBoom(float dt);
        void BoomReassemble();

        // Animated position of the flow row, in item units.
        float m_flow_scroll = 0.0f;
        // Momentum, shared by every layout.
        //
        // Each layout keeps its scroll position in a different member, so rather
        // than repeating the same fling five times, ActiveAxis() hands back
        // whichever one is live and the fling works through that.
        // wrap: this axis is endless, so a position past either end folds back
        // into the list instead of stopping there.
        struct ScrollAxis { float *pos = nullptr; int max = 0; bool wrap = false; };
        ScrollAxis ActiveAxis();
        void  SyncCursorFromScroll();   // scroll -> cursor, per layout
        void  StepFling();              // advance and decay, once a frame
        bool  ScrollBusy() const;       // finger down, or still coasting
        float m_fling_vel  = 0.0f;      // items per second
        u64   m_fling_tick = 0;         // last frame, for the fling step
        u64   m_drag_tick  = 0;         // last drag sample, for measuring speed
        // Camera yaw (look left/right) and dolly (stick Y pulls the row closer
        // or pushes it away, which reads as a field-of-view change).
        float m_flow_yaw    = 0.0f;
        float m_flow_dolly  = 0.0f;
        // Extra spin on the selected box, so you can turn it around and read the
        // back of the case. Driven by the right stick and springs back when let
        // go, so you never end up parked facing the wrong way.
        float m_flow_spin   = 0.0f;
        // Indices into m_items of just the launchable content. Flow is a shelf of
        // games, so the system entries live behind Minus instead of sitting in
        // the row pretending to be boxes.
        std::vector<int> m_flow_items;
        int  m_flow_menu_cursor = 0;
        void FlowRebuild();
        // Optional box wrap (back | spine | front) from
        // sdmc:/slaunch/covers/template.png. Never shipped with the menu: it is
        // user-supplied artwork, so nothing here depends on it existing. Without
        // it Flow draws flat covers; with it, boxes with a real spine.
        SDL_Texture *m_flow_wrap = nullptr;
        bool         m_flow_wrap_tried = false;
        void         EnsureFlowWrap();
        // Box front art, keyed by title id. A null value is cached too, so a
        // title with no cover costs one failed open rather than one per frame.
        std::unordered_map<u64, SDL_Texture *> m_covers;
        SDL_Texture *FlowCover(const MenuItem &it);
        SDL_Texture *FlowArt(const MenuItem &it);
        // An entry's box in Flow: half its size, its middle's height, and what it is.
        struct FlowBox { float half_w, half_h, depth, y; GameCase box; bool picked = false; };
        FlowBox FlowBoxFor(const MenuItem &it) const;
        // The name printed on a box that has no picture at all.
        SDL_Texture *FlowTitle(const MenuItem &it);
        std::unordered_map<std::string, SDL_Texture *> m_flow_titles;
        const GameCase &SystemCase(const std::string &system) const;
        std::unordered_map<std::string, std::string> m_boxes;   // ItemKey -> the box picked by hand (boxes.txt)
        void LoadBoxes();
        void SaveBoxes();
        // Deck's hero tile, keyed and cached the same way (a null entry for a
        // miss included) but a different file and a different crop - see
        // HeroArt's own definition, Menu_Deck.cpp.
        std::unordered_map<u64, SDL_Texture *> m_hero_art;
        SDL_Texture *HeroArt(const MenuItem &it);
        // Blurred cover behind an upright cover on the wide Deck tile (cached
        // for one entry; Blurred makes a new texture every call).
        SDL_Texture *DeckHeroFill(const MenuItem &it, SDL_Texture *cov);
        std::string  m_deck_fill_key;
        SDL_Texture *m_deck_fill = nullptr;
        int  DeckLibTabCount() const;
        int m_cover_budget  = 6;  // finished art to upload this frame
        // Set every time a cover is decoded, so the notice shows only while the
        // cache is actually being built and disappears on its own after.
        u64 m_cache_msg_tick = 0;
        int m_cache_built    = 0;

        // background hero decode
        // The two panels on the back of a case are heroes: 1920x620 at source,
        // two per title, and only ever seen if you turn a box round. That makes
        // them the least important thing the shelf draws and by some way the
        // dearest to decode, so they are decoded off the main thread and simply
        // appear when they are ready.
        //
        // Only the decode runs on the worker. Creating the texture needs the
        // renderer, so the surfaces come back and the main thread uploads them.
        Thread            m_shot_thread {};
        std::atomic<bool> m_shot_done { false };
        bool              m_shot_running = false;
        u64               m_shot_job_id  = 0;
        SDL_Surface      *m_shot_surf_a  = nullptr;
        SDL_Surface      *m_shot_surf_b  = nullptr;
        char              m_shot_path_a[96] = {};
        char              m_shot_path_b[96] = {};
        void   StartShotDecode(u64 app_id);
        void   PollShotDecode();
        static void ShotDecodeTrampoline(void *self);
        // The two panels printed across the top of a case's back. Cached the
        // same way as covers, with a null entry remembered so a title without
        // them costs one failed open rather than one per frame.
        struct FlowShots { SDL_Texture *a = nullptr, *b = nullptr; };
        std::unordered_map<u64, FlowShots> m_shots;
        const FlowShots &FlowBackShots(const MenuItem &it);

        // background art loader
        // Covers, box scans and hero art are read from the texture cache (or
        // decoded and cached) on one worker; the main thread only uploads the
        // finished surfaces. Art that is not ready yet is simply not drawn
        // for a frame or two, instead of the whole menu stopping for it.
        enum ArtKind { Art_Cover, Art_Wrap, Art_Hero };
        struct ArtJob { u64 id; int kind; u32 epoch; SDL_Surface *surf; bool built; };
        std::mutex              m_art_mx;
        std::condition_variable m_art_cv;
        std::deque<ArtJob>      m_art_q;       // newest at the back, served first
        std::vector<ArtJob>     m_art_done;
        bool                    m_art_quit = false;          // under m_art_mx
        std::set<std::pair<int, u64>> m_art_pending;         // main thread only
        u32                     m_art_epoch = 0;   // bumped when art on disk changes
        bool                    m_art_started = false;
        Thread                  m_art_thread {};
        // Warm-up: once the menu has settled, the worker goes through every
        // installed game and builds any cache entry that is missing or stale,
        // so a game is fast the first time you land on it too. Only while
        // nothing is waiting in m_art_q, and never during a USB transfer.
        std::vector<u64>        m_art_warm;                  // under m_art_mx
        bool                    m_art_hold = false;          // under m_art_mx
        bool                    m_art_warm_queued = false;   // this app list is queued
        void   QueueArt(int kind, u64 id);
        void   PollArt();
        void   StopArt();
        bool   StartArt();
        void   WarmArt();
        void   HoldArt(bool hold);
        static void ArtTrampoline(void *self);
        // One title's art of one kind: its cache entry read (or, on a miss,
        // built) and returned as an upload-ready surface. With `warm`, only
        // built when missing and never returned.
        static SDL_Surface *LoadArt(int kind, u64 id, bool warm, bool &built);

        // SteamGridDB cover fetch
        // One title at a time on a worker. Requests wait in m_fetch_q, newest
        // first, so a game passed while a fetch runs is fetched after it.
        // With the queue empty, PumpCoverFetch walks the library outward from
        // the selection, quietly. Results land in covers/<titleid>.jpg and are
        // picked up by FlowCover on the next frame.
        // The key is read from config/steamgriddb.txt and never ships with the
        // menu; with no key the whole feature stays dormant.
        // for_backdrop: wanted for the screenshot background, so screenshots
        // are fetched even when a box scan already exists, and tried once per
        // session on its own account rather than Flow's.
        void   StartCoverFetch(u64 app_id, const std::string &name, bool for_backdrop = false);
        std::unordered_set<u64> m_bd_fetch_tried;
        bool   m_cover_force_shots = false;
        void   PollCoverFetch();
        void   PumpCoverFetch();   // each frame: start the next request, or walk
        bool   TryCoverFetch(u64 app_id, const std::string &name, bool for_backdrop);
        struct FetchReq { u64 id; std::string name; bool backdrop; };
        std::deque<FetchReq> m_fetch_q;   // front goes next
        int    m_walk_from = -1;          // the selection the walk started from
        int    m_walk_step = 0;           // how far out from it the walk has looked
        bool   m_fetch_quiet = false;     // a walk fetch: no status bar
        static void CoverFetchTrampoline(void *self);
        // What the fetcher is doing, so it is visible rather than silent. The
        // worker only ever writes it and the main thread only ever reads it.
        enum class CoverState { Idle, NoKey, BadKey, Searching, NoMatch, NoArt, Failed, Filtered, Got };
        std::atomic<int> m_cover_state { (int)CoverState::Idle };
        // What the art worker is doing right now, for the status bar
        // (DrawFetchStatus). Stages run top to bottom; the last three are
        // outcomes, shown for a moment once the worker is done.
        std::atomic<int>      m_fetch_stage { (int)FetchStage::Idle };
        std::atomic<uint64_t> m_fetch_now { 0 }, m_fetch_total { 0 };
        u64                   m_fetch_end_tick = 0;
        std::string           m_fetch_title;       // main thread's copy of the name
        void DrawFetchStatus();
        // USB file transfer (usb::Mtp*): a tag in the top bar while a computer
        // is connected, and a card with the file and its progress while
        // something is moving. Menu_Files.cpp.
        usb::MtpStatus m_usb;
        u64    m_usb_active_tick = 0;          // last frame something was moving
        usb::MtpOp m_usb_last_op = usb::MtpOp::None;   // what it was
        u64    m_usb_rate_tick = 0, m_usb_rate_bytes = 0;
        double m_usb_rate = 0.0;               // bytes a second, smoothed
        u32    m_usb_changes = 0;              // received + deleted, to refresh Files
        bool   m_usb_moving = false;           // a file is moving right now
        bool   m_usb_dirty  = false;           // the card changed; refresh when it settles
        void   RefreshAfterUsb();
        void   PollUsb();
        void   DrawUsbStatus();
        void   DrawUsbTag(int right_x, int y);   // right-aligned to right_x
        void FetchArtFor(const MenuItem &it);
        // SteamGridDB is opt-in: GameTDB (no key) is the source of box art,
        // and SteamGridDB is only asked when this is on and a key is set.
        bool m_sgdb_enabled = false;
        u64              m_cover_ok_count = 0;
        std::string m_sgdb_key;         // empty = feature off
        bool        m_sgdb_key_loaded = false;
        Thread      m_cover_thread {};
        std::atomic<bool> m_cover_done { false };
        bool        m_cover_running = false;
        u64         m_cover_id   = 0;   // title being fetched
        std::string m_cover_name;       // its name, for the search
        bool        m_cover_ok   = false;
        bool        m_shots_ok   = false;   // screenshots landed this fetch
        bool        m_hero_ok    = false;   // hero art landed this fetch
        bool        m_wrap_ok    = false;   // a GameTDB box scan landed this fetch
        // GameTDB box scans: the whole printed insert (back | spine | front),
        // one per game, drawn on Flow's cases. Loaded for the few boxes near
        // the selection only - they are big - and dropped as it moves on.
        SDL_Texture *GameWrap(const MenuItem &it);
        bool         TdbFront(u64 app_id);   // cover came from the same scan
        std::unordered_map<u64, SDL_Texture *> m_game_wraps;
        std::unordered_map<u64, bool>          m_tdb_front;
        int         m_tdb_region = 0;       // index into kTdbRegions (Theming)
        // Titles already attempted this session, so a miss is not retried on
        // every cursor move.
        std::unordered_map<u64, bool> m_cover_tried;

        // Real screenshots come from Steam's store API, which needs no key at
        // all: search the name for an appid, then ask for that app's
        // screenshots. SteamGridDB has none of its own past grids, heroes,
        // logos and icons, so a screenshot is the only art that's actually
        // *from* the game - which is what the back-of-case panels want, and
        // why they take Steam's shots and nothing else; Nintendo's own titles,
        // which Steam does not carry, simply have no panels rather than a
        // misleading stand-in.
        //
        // Deck's hero tile wants the opposite trade-off - it is the single
        // biggest, most-looked-at thing on that screen, and SteamGridDB's
        // heroes (wide key art, 1920x620) read as a banner where a gameplay
        // screenshot reads as a random moment. Fetched and cached completely
        // separately from the panels above (m_hero_ok / HeroArt, Menu_Deck.cpp),
        // even though both ride the same cover-fetch worker.
        //
        // One failed request turns the source off for the rest of the session:
        // something unreachable rather than merely empty would otherwise cost
        // the full timeout on every title before falling back. RAWG was tried
        // first and had to be dropped for exactly that - it stopped answering
        // altogether.
        bool m_steam_dead = false;
        bool        RawgKeyPresent();

        // launch animation
        // Each layout has its own (Menu_Launch.cpp), so launching reads as a
        // deliberate act rather than the picture vanishing.
        // Appear fade, the mirror of the launch fade. The menu comes up over
        // whatever was on screen - usually the game you just left - so starting
        // black and lifting reads as the menu arriving rather than as a cut. It
        // also covers the first few frames, which are exactly the ones still
        // filling in icons and box art.
        u64    m_appear_tick   = 0;             // set on the first frame drawn
        // Dissolving in from the game's own last frame was tried and does not
        // work: capsscCaptureRawImageWithTimeout on ViLayerStack_LastFrame -
        // the stack the system keeps for exactly this - is refused from a
        // library applet, consistently and in 2ms. It is a system-applet
        // privilege, which sSystem has and the menu does not. Routing it through
        // the daemon would mean moving 3.7MB across, and the only channel is a
        // file on the card, which costs more than the effect is worth. So the
        // fade comes up from black.
        // Progress 0..1 rather than a start time. The first frames after a HOME
        // press are the slowest the menu ever draws - cache building, icons -
        // and a purely time-based fade simply elapsed between frame one and
        // frame two, so the whole thing came out as a single black frame and a
        // cut. Advancing this per frame, capped, guarantees it is actually seen.
        float m_appear_p    = 0.0f;
        u64   m_appear_prev = 0;


        u64    m_launch_tick   = 0;             // start tick; 0 when idle
        // The action has been handed to the host, but the animation state is
        // deliberately kept so the screen stays black until the applet exits.
        bool   m_launch_fired  = false;
        u64    m_launch_id     = 0;
        Action m_launch_action = Action::None;
        Action m_pending_action = Action::None; // waiting for the host to take it
        u64    m_pending_id     = 0;
        bool   m_launch_anim   = true;          // Theming > Launch animation
        // Where the selected entry stands, and its picture in this frame: a
        // layout says so as it draws it, and its animation starts from there.
        SDL_Rect     m_launch_from{};
        SDL_Texture *m_launch_art = nullptr;
        void   LaunchMark(const SDL_Rect &r, SDL_Texture *art = nullptr);
        void   StartLaunchAnim(Action a, u64 app_id);
        int    LaunchMs() const;
        // Progress 0..1, or -1 when no animation is running.
        float  LaunchAnimT() const;
        // How far it is between two points of that, eased; 0 when none is running.
        float  LaunchPart(float from, float to) const;
        void   DrawLaunch();
        // Coming back from a game: the same animation backwards, out of the
        // game's last picture (or black). It begins once the layout has settled
        // on the entry, which the picture covers; without one, only that fades.
        enum class Return { Off, Settle, Play, Fade };
        Return       m_return = Return::Off;
        float        m_return_p = 0.0f;
        u64          m_return_prev = 0;
        bool         m_return_hold = false;         // HomePressed, and not OnHomeOpen yet
        int          m_return_frames = 0;
        SDL_Rect     m_return_seen{};
        SDL_Surface *m_return_shot = nullptr;       // on its way into m_return_pic
        bool         m_return_new = false;
        SDL_Texture *m_return_pic = nullptr;
        std::string  m_left_key;                    // what was started last
        bool   Launching() const { return m_launch_tick != 0 || m_return == Return::Play; }
        void   StartReturn(SDL_Surface *frame);
        void   PollReturn();
        void   DrawLeft(float a);                   // the game's picture, or black
        void   LaunchTile(const MenuItem &it);      // Grid
        void   LaunchCapsule(const MenuItem &it);   // Deck
        void   DrawBladesLaunch();
        void   DrawEntropyLaunch(float t);

        // cover picker
        // Name matching picks one grid out of however many SteamGridDB holds,
        // and it is often not the one you would have chosen. This lists them all
        // and lets you take the one you want.
        //
        // Only the atomics cross the thread boundary. The url vectors are built
        // in full before m_pick_have is first released, and are not touched
        // afterwards, so reading them behind an acquire load of that counter is
        // safe without a lock.
        enum class PickState { Idle, Searching, Listing, Ready,
                               NoMatch, NoArt, Failed, NoKey, BadKey,
                               Applying, Applied };
        std::atomic<int>  m_pick_state { (int)PickState::Idle };
        std::atomic<int>  m_pick_have  { 0 };   // thumbnails on disk so far
        std::atomic<int>  m_pick_total { 0 };   // grids the search turned up
        std::atomic<bool> m_pick_done  { false };
        Thread            m_pick_thread {};
        bool              m_pick_running = false;
        bool              m_pick_apply   = false;  // worker is fetching the choice
        // Choosing must not wait for the listing to finish. The thumbnails are
        // downloaded one at a time, so insisting the worker be idle before A did
        // anything meant sitting through every remaining download - about ten
        // seconds - to take a cover already visible on screen. Pressing A now
        // asks the download loop to stop where it is and remembers the choice
        // until the worker has been joined.
        std::atomic<bool> m_pick_abort { false };
        bool              m_pick_want_apply = false;
        int               m_pick_choice  = 0;
        u64               m_pick_id      = 0;
        // What the picker chooses: the box front, the square icon, or the
        // wide background (hero) that Deck, Metro and the backdrop show.
        enum class PickKind { Cover, Icon, Hero };
        PickKind          m_pick_kind    = PickKind::Cover;
        std::string       m_pick_name;
        std::vector<std::string>   m_pick_urls;    // full size
        std::vector<std::string>   m_pick_thumbs;  // preview
        std::vector<SDL_Texture *> m_pick_tex;
        int   m_pick_cursor = 0;
        float m_pick_scroll = 0.0f;               // animated row offset

        void   EnterCoverPicker(PickKind kind);
        // Icons chosen in the picker live in slaunch/icons_custom/<id>.jpg (the
        // extracted ones are rewritten at boot), with the source URL beside
        // them in <id>.url for the Discord presence.
        std::unordered_set<u64> m_custom_icons;
        void   LeaveCoverPicker();
        void   PollCoverPicker();
        void   StartPickApply();   // spawn the worker that downloads the choice
        static void CoverPickTrampoline(void *self);
        Action OnButtonCoverPicker(Btn b);
        void   DrawCoverPicker();
        int    CoverPickAt(int x, int y) const;   // touch: cell under a point, or -1
        // Sort mode -> short label for the shelf header / options menu.
        const char *SortLabel() const;
        void DrawMainEmpty();       // "Loading..." / "No apps found" placeholder
        // Draw one app/entry as a square tile: cached icon if present, else a
        // themed placeholder with the name. Used by the Line and Grid modes.
        void DrawAppTile(const MenuItem &it, int x, int y, int size,
                         bool selected, Uint8 alpha, bool reflect = false);
        // Selection glow strength, gently pulsing, shared by every layout.
        static float SelectionGlow() {
            const float s = (float)armGetSystemTick() / (float)armGetSystemTickFreq();
            return 0.80f + 0.20f * sinf(s * 3.0f);
        }
        // The selected item's art, blurred, filling the screen behind a
        // layout; cross-fades when the selection settles somewhere new.
        void DrawSelectionBackdrop();
        std::string  m_bd_key;
        SDL_Texture *m_bd_cur = nullptr, *m_bd_old = nullptr;
        u64          m_bd_tick = 0, m_bd_moved = 0;
        bool         m_bd_pending = false;
        // Screenshot backgrounds: one decode at a time off the main thread
        // (a 1080p JPEG stalls a frame), and titles without one remembered.
        Thread            m_bdj_thread {};
        std::atomic<bool> m_bdj_done { false };
        bool              m_bdj_running = false;
        u64               m_bdj_id = 0;
        char              m_bdj_path[96] = {};
        SDL_Surface      *m_bdj_surf = nullptr;
        std::unordered_set<u64> m_bd_noshot;
        static void BackdropDecodeTrampoline(void *self);
        // Packed-layout queries, all answered from BuildTiles so scrolling,
        // touch and navigation can never disagree with what was drawn.
        // Item index under a touch point (or -1), for touch-to-select/launch.
        int  MainItemAt(int x, int y) const;   // dispatches by UI mode
        int  GridItemAt(int x, int y) const;
        int  ListItemAt(int x, int y) const;
        // Load (cached) the black/white icon for a non-game menu entry, or null.
        SDL_Texture *SystemIcon(ItemKind kind);
        void InvalidateSysIcons(); // clear the cached system icon textures
        // Load (cached) one button-prompt glyph from sdmc:/slaunch/icons/buttons/,
        // white-on-alpha so DrawHint can tint it to the theme like any other
        // hint text. Null (cached) on a missing file - a hint bar with a
        // dropped icon still fits its space, just without the glyph.
        SDL_Texture *HintIcon(const char *name);
        void DrawOptions();
        const char *OptionsTitle() const;   // the submenu's name, or the item's
        const char *m_options_name = nullptr;   // ...or this: Files' actions, shown as options
        // A rounded, shadowed panel (a plain rectangle where cards cannot draw).
        void PanelCard(float x, float y, float w, float h, float r, float sh, SDL_Color fill, Uint8 a = 255);
        // How each layout draws its menus (Menu_Look.cpp).
        enum class Look { List, Line, Grid, Shelf, ShelfPs, Flow, Deck, XMB, Metro, Blades, NXE, Entropy };
        Look MenuLook() const;
        bool ThemeSubject() const;          // a theme is picked or edited here
        bool OwnColours() const;            // the layout draws in its own colours, not the theme's
        bool SplitView() const;             // the layout on the left, the theme itself on the right...
        static constexpr int kSplitX = 880; // ...from here on
        int  ScreenRight() const { return SplitView() ? kSplitX : gfx::Gfx::Width; }
        void DrawLayoutBackdrop();
        void DrawThemeSample();
        const char *LayoutFace();           // Metro's, Blades' or NXE's letters
        void GradH(int x, int y, int w, int h, SDL_Color a, SDL_Color b);   // from a on the left to b on the right
        void LkOutline(const SDL_Rect &r, int px, SDL_Color c);
        void LkBeam(int cx, int y, int w, int h, SDL_Color c, Uint8 a);
        void LkSpan(int &l, int &r) const;  // where a screen's contents go, across
        void LkPlate(const SDL_Rect &r, Uint8 a = 255);     // what a row not picked stands on
        void LkPick(const SDL_Rect &r, Uint8 a = 255);      // the selection
        SDL_Color LkInk(bool sel);          // the words on a row...
        SDL_Color LkSoft(bool sel);         // ...and the quieter ones beside them
        void LkSheet(const SDL_Rect &r);    // the glass a block of a screen stands on, where the look has it
        void LkBar(const SDL_Rect &r, float f, bool boxed = false, Uint8 a = 255);
        void LkBox(const SDL_Rect &r, Uint8 a = 255);   // floats over a screen: a copy going on, a cable
        SDL_Color LkBoxInk(bool soft);
        bool LkMiddle() const;              // the look sets its words round the middle, not from the left
        bool PickLow() const { return MenuLook() >= Look::Metro || MenuLook() == Look::Line; }   // the cover picker ends above a legend that sits higher
        void LkFrame(const SDL_Rect &r);    // round a picture that is picked
        void LkField(const SDL_Rect &r);    // where text is typed
        SDL_Color LkFieldInk(bool hint);
        void LkKey(const SDL_Rect &r, const char *label, bool sel, bool on, bool wide);
        void LkScroll(int x, int y, int h, float top, int rows, int n);
        void LkSwatch(int x, int cy, SDL_Color c, SDL_Color edge, Uint8 a);
        // What a list row shows besides its words, set just before DrawCarousel.
        using RowMark = ui::RowMark;
        std::vector<RowMark> m_row_marks;
        RowMark MarkAt(int i) const;
        void LkWords(const SDL_Rect &r, const std::string &label, const std::string &value, bool sel, Uint8 a,
                     const RowMark &mk = RowMark{}, gfx::FontSize fs = gfx::FontSize::Normal);
        void LkTitle(const char *s);
        void LkSub(const std::string &s, bool path = false);   // the line that goes with the title
        int  m_lk_title_end = 0;
        void LkNotice(const std::string &msg, const std::string &sub = std::string());
        struct PageGeo { int x = 0, y = 0, w = 0, pitch = 0, h = 0, rows = 0; };
        PageGeo LkPage() const;
        int  PageRows(int full) const;
        static float PageTop(float scroll, int n, int rows);
        float LkWheel(float d) const;
        int  LkListRowAt(int x, int y, float scroll, int n) const;
        static constexpr int kAlbumRows = 9, kAlbumPitch = 44;
        float AlbumTop() const;             // the album row at the top of its list
        void LkList(const std::vector<std::string> &labels, const std::vector<std::string> &values, int cursor, float &scroll);
        void LkOptions();
        void LkDialog();
        void LkToast(float e, Uint8 a);
        void XbPick(const SDL_Rect &r, Uint8 a);   // Blades' and NXE's own (Menu_Xbox.cpp)
        void XbSheet(const SDL_Rect &r);
        SDL_Color XbInk(bool sel);
        int  PickerX() const { return ScreenRight() / 2 - 300; }   // the colour picker's sliders
        void DrawStatusToast();             // SetStatus's message, in the layout's own style
        void DrawTheming();
        std::vector<int> ThemingRows() const;   // visible Theming rows
        std::vector<int> EditorRows() const;    // visible theme editor rows
        void BackToTheming(int row);            // to Theming, on this TH_ row
        void RebuildKeep();                     // RebuildItems, staying on the same entry
        bool m_used = false;                     // a button or a finger has been at the menu
        int  NxeLibRowAt(int x, int y, float scroll, int n) const;   // NXE's Game Library: the row under a point, or -1
        int  NxeLibHdrAt(int x, int y) const;
        int  NxeLibPitch() const;
        SDL_Rect m_nxe_lib_hdr[2] = {};         // its Show and Sort, as drawn
        bool SgdbKeyPresent();                  // loads the key on first ask
        // SteamGridDB will actually be asked: switched on and given a key.
        bool SgdbActive() { return m_sgdb_enabled && SgdbKeyPresent(); }
        void DrawThemes();
        void DrawEditor();
        void DrawColorPicker();
        void DrawFonts();
        void DrawSdRemoved();       // full-screen "SD card removed" warning
        void DrawWidgets();         // list detected Lua widgets
        void DrawWidgetOptions();   // exposed options of the selected widget
        void DrawMusic();           // menu-music controls
        void DrawHomebrew();        // .nro browser
        void DrawAlbum();           // screenshot browser + fullscreen viewer
        // Deck layout
        void DrawMainDeck();        // hero + cover row + card row
        void DrawDeckMenu();        // side menu: everything that isn't a game
        void DrawDeckMenuClosing(float u);       // tail of closing it; see definition
        void DrawDeckMenuPanel(int xoff, Uint8 dimAlpha); // shared by both
        void DrawDeckLibrary();     // the whole library, as a grid of covers
        void DrawDeckNews();        // one story, read in place
        // Navigation for the Deck home screen. True when the press was dealt
        // with here; false lets OnButtonMain run its shared A/X/Plus handling,
        // which is what launches the selected game.
        bool DeckNav(Btn b, Action &out, u64 &out_app_id);
        Action OnButtonDeckMenu(Btn b, u64 &out_app_id);
        Action OnButtonDeckLibrary(Btn b, u64 &out_app_id);
        Action OnButtonDeckNews(Btn b);
        // Ask the feed for whatever the current tab needs. Cheap to call every
        // frame: the feed drops requests it has already served.
        void   DeckPollNews();
        const std::vector<news::Item> &DeckCards() const;
        // Card art, decoded once and cached by path.
        SDL_Texture *DeckArt(const std::string &path);
        void   DeckFreeArt();
        // Word-wrapped text into a fixed width, at most max_lines lines with the
        // last ellipsised. Returns the lines drawn, so a caller can advance.
        int    DeckWrapText(const std::string &s, int x, int y, int w,
                            gfx::FontSize fs, SDL_Color c, int max_lines);
        int    EnabledWidgetCount();
        // The home row: indices into m_items, most recently played first (that
        // is the entry the wide tile is for).
        void   DeckRow(std::vector<int> &out) const;
        int    DeckSlotX(int slot) const;    // left edge of a slot, unscrolled
        void   DeckSyncCursor();             // keep the selection on a real tile
        // The library grid, filtered by the selected tab: indices into m_items.
        void   DeckLibraryList(std::vector<int> &out) const;
        int    DeckLibraryAt(int px, int py) const;   // library cell, or -1
        int    DeckItemAt(int px, int py) const;      // hero/cover item, or -1
        // Taps the home screen handles itself: the tab row and the cards. True
        // when the tap was one of those, so the shared hit-test is not also run
        // on it. Touch for the Deck screens proper is in OnTouch.
        bool   DeckTap(int px, int py, u64 &out_app_id, Action &out);

        news::Feed m_news;
        int   m_deck_row  = 0;      // 0 covers, 1 tabs, 2 cards
        int   m_deck_tab  = 0;      // 0 this game, 1 Nintendo, 2 widgets
        int   m_deck_card = 0;
        int   m_deck_menu_cursor = 0;
        int   m_deck_lib_tab     = 0;
        int   m_deck_lib_cursor  = 0;
        float m_deck_lib_scroll  = 0.0f;
        float m_deck_scroll      = 0.0f;   // eased cover-row position
        int   m_deck_reading     = 0;      // card open in the reader
        // Set while a screen was opened from the Deck side menu, so B comes back
        // to it rather than dropping onto the home screen.
        bool  m_from_deck_menu = false;
        // Set while the home screen is being painted as the side menu's
        // backdrop, so it leaves the hint line to the menu on top of it.
        bool  m_deck_backdrop  = false;
        std::unordered_map<std::string, SDL_Texture *> m_news_art;
        u64 m_news_art_tick = 0;   // last card decode: one per frame, so a new feed fills in rather than stalls

        void DrawFlowMenu();        // Flow's Minus menu: everything that isn't a game
        void DrawFlowSettings();    // live tuning of the shelf layout
        Action OnButtonFlowSettings(Btn b);
        int  m_flowset_cursor = 0;
        void LoadFlowConfig();
        void SaveFlowConfig();
        // Set while a screen was opened from the Flow menu, so B goes back
        // there instead of dropping you onto the shelf.
        bool m_from_flow_menu = false;
        Screen BackTarget();
        Action OnButtonFlowMenu(Btn b, u64 &out_app_id);
        void DrawDialog();

        // Font selection
        void ScanFonts();          // discover installed .ttf/.otf under sdmc:/slaunch/fonts
        void LoadFontConfig();     // read + apply the saved selection
        void SaveFontConfig();
        void ApplyFont(int index); // 0 = default/system; else load the file
        void EnsurePreviewFont(int index); // load a font into the alt slot for preview

        // Wallpaper cache for the active theme.
        void EnsureWallpaper();

        gfx::Gfx    *m_gfx = nullptr;
        ThemeManager m_theme;

        SDL_Texture *m_wallpaper       = nullptr;
        SDL_Texture *m_wallpaper_blur  = nullptr;  // pre-baked low-res (blurred) copy
        std::string  m_wallpaper_path;              // current wallpaper file path
        int          m_wallpaper_theme = -1;
        // Active when the theme's wallpaper is a video file (.mp4) instead of
        // a still image - see IsVideoPath. Owns its own decode thread and GPU
        // texture; DrawBackground reads GetTexture() the same way it reads
        // m_wallpaper for a static image.
        gfx::VideoPlayer m_video_player;

        // Gaussian-blur an image file, baking the result into a new texture.
        // Reads the file as an SDL_Surface (CPU memory), blurs on CPU, uploads.
        // Caller owns the returned texture (free with m_gfx->FreeImage).
        SDL_Texture *BlurImage(const char *path);

        Screen m_screen = Screen::Main;
        Dialog m_dialog = Dialog::None;
        bool   m_dialog_legend = false;   // its own legend is being drawn, in place of the screen's

        // Screen-transition fade: Render() compares m_screen against
        // m_screen_seen every frame, and a mismatch (however m_screen got
        // changed - there are ~70 call sites across every mode and submenu)
        // stamps m_screen_trans_tick and starts the fade. One mechanism
        // catches every screen change without any of those call sites having
        // to know about it. 0 means no fade is running.
        Screen m_screen_seen      = Screen::Main;
        u64    m_screen_trans_tick = 0;
        // DeckMenu has its own slide instead (DrawDeckMenu, reading
        // m_screen_trans_tick itself) - set whenever it is either end of the
        // transition, so the generic full-screen darken doesn't also play
        // underneath the slide.
        bool   m_suppress_screen_fade = false;
        // Set when DeckMenu closes back to the Deck home screen (not when it
        // opens another screen instead), so Render() can keep drawing the
        // panel sliding back out over the now-current Main screen for one
        // more short window, instead of it just vanishing.
        u64    m_deck_menu_close_tick = 0;

        std::vector<AppEntry> m_apps;
        std::vector<MenuItem> m_items;

        // Favourites (app ids, pinned to the top) + current sort order.
        std::vector<u64> m_favourites;
        SortMode         m_sort = SortMode::Default;
        std::vector<std::string> m_order;     // custom entry order (Default sort), by key
        bool             m_move_mode = false; // reordering the held entry
        std::string      m_move_key;          // ItemKey of the entry being moved

        // Appearance: main-list text alignment + user-renamed games.
        TextAlign m_align = TextAlign::Left;
        bool      m_list_icons = true;         // show the icon column in List mode
        // Shelf draws portrait 2:3 tiles instead of square ones, using the
        // fetched box art when a game has it. Shares the cover cache with Flow.
        bool      m_shelf_vertical = false;
        // Shelf's look: the PS4 home screen's flat tile row (default) or the
        // Xbox 360's 3D library.
        bool      m_shelf_ps = true;
        // XMB's look: the PSP's bar (default) or the PS3's - see XmbRowY.
        bool      m_xmb_ps3 = false;
        // What fills the background behind Line, Cover and Shelf: nothing, the
        // selected game's icon blurred, or one of its screenshots (PS4 style).
        enum class Backdrop { Off, Icon, Screenshot };
        Backdrop  m_backdrop = Backdrop::Screenshot;
        // Whether moving past either end of the list loops round to the other.
        // On by default, which is how every layout has always behaved.
        bool      m_wrap_nav = true;
        // Screen furniture, both on by default. Hints are the control legend
        // along the bottom; the counter is the "3 / 47" position readout.
        // Status messages ("Saved", "Pinned") are not hints and always show.
        bool      m_show_hints   = true;
        bool      m_show_counter = true;
        // Whether launcher shortcuts join the other layouts too. XMB always
        // shows them - it gives them a column each, which is the whole point -
        // but a few thousand ROMs poured into the Grid or the Deck buries the
        // games they sit next to, so everywhere else is opt-in.
        // RetroArch playlists at all (beta, opt-in behind a warning).
        bool      m_retroarch = false;
        // Active name filter, empty when not searching. Deliberately not
        // persisted: a menu that opened still filtered, with no obvious way
        // back, would read as a menu that had lost your games.
        std::string m_search;
        // Collections (opt-in): named lists of ItemKeys, per user. Shown as
        // folder entries; opening one filters the list to its members, the
        // same way a search does. Not persisted, like the search.
        // playlist: a RetroArch playlist's folder, made by RebuildItems, never saved.
        struct Collection { std::string name; std::vector<std::string> keys; bool playlist = false; };
        bool        m_collections = false;   // setting (persisted)
        std::vector<Collection> m_colls;
        std::string m_coll_open;              // empty = not inside one
        std::string m_kb_key;                 // ItemKey for Kb_CollNew
        void LoadCollections();
        void SaveCollections();
        int  CollIndex(const std::string &name) const;
        void OpenCollection(const std::string &name);   // "" closes
        // Members of a folder leave the top level; each folder keeps its first
        // four for the mosaic face (built lazily, rebuilt as icons stream in).
        struct FolderArt { std::vector<MenuItem> peek; int count = 0;
                           SDL_Texture *tex = nullptr; int have = 0; SDL_Color plate{};
                           int covers = -1;      // members drawn by their box art (-1: built from icons)
                           bool done = false; };  // nothing left to wait for
        std::unordered_map<std::string, FolderArt> m_folder_art;
        // The one folder that may ask for its members' covers this frame. They
        // are large, and together only until its face is made.
        std::string m_face_slot;
        void KeepFaceCovers(std::unordered_set<u64> &ids) const;
        void StaleFaces();   // a picture changed: every folder looks at its members again
        std::vector<MenuItem> m_tucked;       // games filed in folders (Random still picks them)
        // Hidden games (ItemKeys, per user); Theming > Show hidden brings them back.
        std::unordered_set<std::string> m_hidden;
        bool m_show_hidden = false;           // session only
        void LoadHidden();
        void SaveHidden();
        // A game's or homebrew's icon, or a folder's mosaic; nullptr otherwise.
        SDL_Texture *ItemArt(const MenuItem &it);
        bool   ArtComing(const MenuItem &it);
        void   HomeAhead(int first, int last);
    public:
        // Started after repeated crashes: no Lua widgets this run.
        void SetSafeMode(bool on) { m_safe_mode = on; }
    private:
        // Keeps the per-title art caches (covers, Deck hero art, box wraps,
        // back panels) to the titles around the cursor in every layout, and
        // drops all of it when the heap runs low. See Menu.cpp.
        void TrimArt();
        bool m_mem_low = false;                // MemoryLow: trim as hard as it goes, now
        bool m_safe_mode = false;
        // Periodic memory snapshot; see the trace block in Render().
        bool m_memtrace_on   = false;
        u64  m_memtrace_tick = 0;
        void OpenSearch();   // built-in keyboard, seeded with the current filter
        bool SearchListsEntries() const;   // Files, Music and the like, not only games
        int  ShelfTileW() const { return m_shelf_vertical ? 152 : 208; }
        int  ShelfTileH() const { return m_shelf_vertical ? 228 : 208; }
        int  ShelfPitch() const { return ShelfTileW() + kShelfGapPx; }
        static constexpr int kShelfGapPx = 20;
        UiMode    m_ui_mode = UiMode::Shelf;  // main-screen layout (default)
        // Language override; "auto" follows the console. Applied through
        // LocaleInit, which rebuilds the string table in place.
        char      m_lang[8] = "auto";
        int       m_lang_idx = 0;             // index into kLangs
        bool      m_loading = false;          // app list still loading in the background
        gfx::IconCache m_icons;               // app icon texture cache (Line/Grid)
        audio::Music   m_music;               // background menu music
        audio::Sound   m_sfx;                 // UI sound effects (nav, welcome)
        gfx::IconCache m_hb_icons;            // homebrew .nro icon cache
        // Pictures dropped in sdmc:/slaunch/icons_custom/homebrew/, named after the
        // .nro or ROM ("ftpd.png"): lowercase stem -> file name, scanned at start.
        std::unordered_map<std::string, std::string> m_hb_custom_files;
        std::unordered_map<std::string, SDL_Texture *> m_hb_custom;   // ItemKey -> picture (nullptr cached)

        // Custom icon packs: users drop PNGs (same names as built-in) into
        // sdmc:/slaunch/icon_packs/<pack_name>/.  Index 0 = "Built-in" (default).
        std::vector<std::string> m_icon_packs;   // discovered pack names
        int  m_icon_pack_idx = 0;                 // 0 = built-in
        std::vector<hb::HbEntry> m_hb;        // scanned homebrew (browser)
        std::vector<hb::HbEntry> m_hb_pins;   // homebrew pinned to the main menu (resolved)
        std::vector<std::string> m_hb_favs;   // pinned homebrew marked as favourites (paths)
        std::string    m_hb_launch_path;      // set on LaunchHomebrew[App]
        std::string    m_hb_launch_argv;      // ditto; empty = just the path
        u64  m_hb_donor = 0;                  // donor game id for "run as app"
        int  m_hb_cursor = 0;
        bool m_hb_scanned = false;
        // The homebrew scan (parse NROs / extract icons) runs on a worker thread so
        // opening the browser never hangs the UI. The thread fills m_hb_scan_result;
        // the main thread swaps it into m_hb once m_hb_scan_done flips.
        Thread m_hb_thread{};
        std::vector<hb::HbEntry> m_hb_scan_result;
        bool m_hb_scan_running = false;
        std::atomic<bool> m_hb_scan_done{false};
        static void HbScanTrampoline(void *self);
        void StartHbScan();   // kick off the worker (no-op if already running/done)
        void PollHbScan();    // main thread: swap results in when the worker finishes

        // Launcher shortcuts (RetroArch playlists + shortcuts.txt). Read on the
        // same worker as the NRO scan rather than one of their own: both are SD
        // reads wanted at the same moment, and one thread doing them in turn
        // beats two contending for the card.
        std::vector<hb::Shortcut> m_shortcuts;
        std::vector<hb::Shortcut> m_shortcut_scan_result;
        // Art for a shortcut lives outside the icon cache (RetroArch's own
        // thumbnails), so the cache is handed this to resolve those keys.
        std::unordered_map<u64, std::string> m_shortcut_art;
        void IndexShortcutArt();
        // Vista's games, listed whenever there are any: read by the deferred
        // worker into m_vita_scan, then kept current by RefreshVita.
        std::vector<hb::Shortcut> m_vita, m_vita_scan;
        // Width / height of the box art seen: by hb_icon, and the last one by
        // system, for a game with no art or whose art has not loaded yet.
        std::unordered_map<u64, float> m_box_aspect;
        std::unordered_map<std::string, float> m_system_aspect;
        mutable std::unordered_map<std::string, GameCase> m_system_case;   // CaseForSystem's answers
        void AdoptShortcuts(std::vector<hb::Shortcut> &&found);

        // Pinned-homebrew resolve (name + icon) also runs on a worker so it never
        // sits on the menu-start path; the main thread folds names/icons back in.
        Thread m_pin_thread{};
        std::vector<hb::HbEntry> m_pin_result;
        bool m_pin_running = false;
        std::atomic<bool> m_pin_done{false};
        static void ResolvePinsTrampoline(void *self);
        void StartResolvePins();   // background resolve of m_hb_pins (no-op if empty/running)
        void PollResolvePins();    // main thread: fold resolved names/icons into m_hb_pins
        std::unordered_map<int, SDL_Texture*> m_sys_icons; // Icons
        std::unordered_map<std::string, SDL_Texture*> m_hint_icons; // button-prompt glyphs
        std::vector<std::pair<u64, std::string>> m_names; // app_id -> custom name
        int  m_theming_cursor = 0;
        // What Theming's rows show of the system's and the card's settings,
        // asked for when the screen opens and after every change.
        struct { std::string sleep, sleep_tv, auto_user; bool ask_user = false, stale = true; } m_th_asked;
        bool m_jumped_to_suspended = false;
        // Set when the deferred worker is *started*, not when it finishes - it
        // gates the play-stats query, which is its own worker and is happy to
        // run alongside. Use m_deferred_joined for anything that needs the
        // worker's results to exist.
        bool m_deferred_done = false;
        Thread m_deferred_thread {};
        std::atomic<bool> m_deferred_flag { false };  // worker -> main: finished
        bool m_deferred_started = false;
        bool m_deferred_joined  = false;
        bool m_deferred_audio   = false;  // worker's Music::Init result
        bool m_want_exit = false;   // asked the daemon to show the keyboard
        bool m_sd_removed = false;  // SD pulled while on -> show warning, await reboot

        // Home screen widgets
        widgets::Widgets m_widgets;

        dbg::Overlay m_debug;
        dbg::Counters DebugCounters() const;   // cache/entry counts for the overlay

        // Options overlay for the selected item.
        // arg carries which thing the action applies to when the label alone is
        // not enough - the "Add widget" entries, one per unplaced widget.
        struct OptionEntry { std::string label; int action; int arg = 0; };
        std::vector<OptionEntry> m_options;
        // Which submenu the overlay is showing instead of the entry's own
        // options. B steps back out of one instead of closing the overlay.
        enum OptSub { Sub_None = 0, Sub_Widgets, Sub_Collections, Sub_Customize, Sub_Tile, Sub_More,
                      Sub_Box, Sub_Profile };   // NXE's profile tile: Mii, account, Mii Edit
        int m_options_sub = Sub_None;
        bool m_options_open   = false;
        int  m_options_cursor = 0;

        int   m_cursor = 0;
        int   m_scroll = 0;
        float m_scroll_pos = 0.0f; // animated carousel position, eases to m_cursor
        float m_sub_scroll = 0.0f; // animated position for the sub-screen carousels
        bool  m_nav_fresh  = true; // is the current directional press fresh?

        // Grid anim
        float m_grid_scroll = 0.0f;
        float m_grid_hl_x   = -1.0f;
        float m_grid_hl_y   = 0.0f;

        // XMB (PSP cross-media bar)
        // The bar is a fixed set of columns in the PSP's own order; each holds
        // the indices of the m_items that belong to it. Built once whenever the
        // item list changes, so navigating and drawing never rescan m_items
        // (they used to, per item per frame).
        // PSP order, near enough: Settings, then Media, then the things you
        // actually run. Media holds both screenshots and music rather than
        // splitting them into a column each - with one entry apiece that was two
        // near-empty columns where one reads better. Empty categories are
        // dropped by XmbRebuild.
        enum class XmbCat { Settings, Media, User, Network, Game, Homebrew, Count };
        struct XmbColumn {
            XmbCat           cat;
            // Set only for a shortcut category, which has no XmbCat of its own:
            // when non-empty it is the column's name, and the column borrows the
            // Game headline icon. Everything else leaves it empty and is named
            // by XmbCatName(cat) exactly as before.
            std::string      label;
            std::vector<int> items;   // indices into m_items, in list order
        };
        std::vector<XmbColumn> m_xmb_cols;      // non-empty columns only, PSP order
        int   m_xmb_col         = -1;   // index into m_xmb_cols (-1 = not placed yet)
        int   m_xmb_item        = 0;    // index into m_xmb_cols[m_xmb_col].items
        float m_xmb_col_scroll  = 0.0f; // animated bar position
        float m_xmb_item_scroll = 0.0f; // animated column position

        static char XmbInitial(const std::string &name);
        const char *XmbShoulderHint() const;   // "Letter" or "Jump"
        int  XmbLetterJump(int dir) const;   // next/prev initial in the open column
        static XmbCat XmbCatOf(const MenuItem &it);
        static const char *XmbCatName(XmbCat c);
        static ItemKind    XmbCatIconKind(XmbCat c);
        bool  m_xmb_placed = false; // the bar has been positioned by the user
        void XmbRebuild();          // regroup m_items into m_xmb_cols
        void XmbOpenDefaultColumn();// first show: start on Games
        void XmbSyncFromCursor();   // point the bar at whatever m_cursor selects
        void XmbApplyCursor();      // m_cursor = the item the bar has selected
        int  XmbItemAt(int x, int y) const;   // item index under a touch, or -1
        int  XmbColAt(int x, int y) const;    // column under a touch, or -1
        int   XmbTabY() const;                // centre y of the category row
        float XmbRowY(float d) const;         // centre y of the row d from the cursor
        float XmbFade(int cy) const;          // 0..1 brightness of a row at cy (0: not drawn)
        // One bare icon on the bar: artwork for games, a tinted glyph otherwise.
        void DrawXmbIcon(const MenuItem &it, int cx, int cy, int size, Uint8 alpha);
        int m_theme_cursor   = 0;
        int m_edit_cursor    = 0;
        float m_edit_scroll  = 0.0f; // animated scroll position for the editor
        int m_editing_theme  = -1; // global index of the custom theme being edited
        int m_oobe_step      = 0;
        static constexpr int kOobeSteps = 6;
        // System modules set to start at boot (atmosphere/contents/*/flags/
        // boot2.flag), by name where they say one. Many hook into qlaunch and
        // are the usual cause of crashes and freezes reported against sLaunch,
        // so setup warns about them and existing installs get a one-time notice.
        std::vector<std::string> BootModules();
        std::vector<std::string> m_boot_modules;   // scanned when setup reaches the warning
        bool m_sysmod_checked = false;
        void CheckSysmoduleNotice();
        float        m_oobe_gallery = 0.0f;    // layout gallery position
        float        m_oobe_list    = 0.0f;    // theme list position
        SDL_Texture *m_oobe_prev[(int)UiMode::Count] = {};   // layout screenshots, loaded lazily
        bool         m_oobe_prev_tried[(int)UiMode::Count] = {};
        SDL_Texture *OobePreview(int mode);
        void         FreeOobePreviews();
        std::vector<std::string> WrapText(gfx::FontSize fs, const std::string &text, int width, int max = 0);
        // Animated position of the setup step row, which is drawn as an XMB
        // category row; it lags m_oobe_step so advancing a step slides.
        float m_oobe_scroll  = 0.0f;

        // Music + Widgets submenus
        // File manager (Menu_Files.cpp)
        struct FmEntry { std::string name; bool dir = false; long long size = -1; };
        using FmOp = FileJob::Op;
        enum class FmAction { Copy, Cut, Paste, Rename, Delete, NewFolder, AddToMenu, RemoveFromMenu };
        std::string            m_fm_path;
        std::vector<FmEntry>   m_fm_list;
        int                    m_fm_cursor = 0;
        float                  m_fm_scroll = 0.0f;
        bool                   m_fm_menu_open = false;
        std::string            m_fm_target;            // what the open question or keyboard is about
        bool                   m_fm_stale = false;     // the folder changed behind the list
        int                    m_fm_menu_cursor = 0;
        std::string            m_fm_clip;             // copied / cut path, or empty
        bool                   m_fm_clip_cut = false;
        SDL_Texture           *m_fm_view = nullptr;   // a picture being shown
        // Background copy / move / delete.
        Thread                 m_fm_thread{};
        bool                   m_fm_running = false, m_fm_ok = false;
        FmOp                   m_fm_op = FmOp::None;
        std::string            m_fm_src, m_fm_dst;
        FileJob                m_fm_job;
        std::atomic<bool>      m_fm_done{false};
        void   OpenFileManager();
        void   FmScan();
        void   FmRescan();   // the same folder again, keeping the entry you are on
        void   FmGo(const std::string &path, const std::string &select);
        void   FmStart(FmOp op, const std::string &src, const std::string &dst);
        void   FmPoll();
        static void FmWorkerTrampoline(void *self);
        std::vector<FmAction> FmActions() const;
        static const char *FmActionName(FmAction a);
        void   FmDo(FmAction a);
        void   FmKeyboardDone(bool rename, const std::string &text);
        void   FmConfirmDelete();
        Action OnButtonFiles(Btn b, u64 &out_app_id);
        int    FmRowAt(int y) const;            // the row at a height, or -1
        void   DrawFiles();

        int   m_music_cursor = 0;       // selected row of the music library
        float m_music_scroll = 0.0f;    // list position, chasing the cursor
        bool  m_from_theming_music = false;   // B goes back to Theming, not home
        void  OpenMusicPlayer(bool from_theming);
        bool  OnTouchMusic(int phase, int x, int y);   // the seek bar and the cover; true when it was one of them
        void  OnTouchAlbumFull(int x, int y);
        static std::string FormatTime(double seconds);   // m:ss / h:mm:ss
        // Cover of the current track (audio::Music::CoverArt), decoded once per
        // track change. The index is cached even when there is no art, so a
        // track without any is not re-read every frame.
        SDL_Texture *MusicArt();
        SDL_Texture *m_music_art     = nullptr;
        int          m_music_art_idx = -1;
        int m_widget_cursor  = 0;  // cursor in the widget list
        int m_widget_sel     = 0;  // widget whose options are being edited
        int m_widgetopt_cursor = 0;

        // Soft-keyboard state.
        int  m_kb_purpose = 0;   // sl::smi::Kb_* constants
        bool m_kb_to_picker = false;   // SteamGridDB key asked for by the cover picker
        u64  m_kb_app     = 0;   // context (app_id, theme index, or widget index)
        int  m_kb_opt     = 0;   // widget option index (Kb_WidgetOption)
        std::string m_kb_text; // current input buffer

        // touch: a touch on a widget grabs it for dragging
        bool m_drag_active   = false;
        int  m_drag_widget   = -1;
        // What the last frame drew that a tap can press: the hints, each as its
        // button, and the rows of an open pop-up. Recorded as they are drawn, so
        // a layout that places them elsewhere needs nothing here.
        struct TapBox { int x0, y0, x1, y1, id; };
        std::vector<TapBox> m_hint_hits, m_popup_rows;
        void HintButton(const char *icon, int x, int w, int y);
        void PopupBegin();                       // a pop-up covers the screen's own hints and rows
        void PopupRow(int i, int x, int y, int w, int h);
        static int RowsThatFit(int n, int chrome, int row_h);   // of n rows, beside chrome pixels of box
        static int FirstRow(int cursor, int vis, int n);        // the first of them, the cursor's among them
        Btn  HintAt(int x, int y) const;
        int  PopupRowAt(int x, int y) const;     // or -1
        bool PopupOpen() const;
        Action PopupTouch(int phase, int x, int y, u64 &out_app_id);

        // The rows of a settings list, whatever screen and layout draws it.
        bool ListState(int &at, int &n, float &scroll) const;
        int  ListRowAt(int x, int y) const;      // or -1
        int  ListPitch() const;
        void ListMove(int target);
        bool RowNeedsRight() const;              // A does nothing on it, Right changes it
        int  FlowSetRows() const;
        Action ListTouch(int phase, int x, int y, u64 &out_app_id);
        // A drag as direction presses, one for every px (or py) pixels.
        bool DragKeys(int phase, int x, int y, int px, int py, u64 &out_app_id);
        // A touch belongs to what it went down on: when another screen or pop-up
        // has come up since, the rest of it is nobody's.
        int  TouchContext() const;
        int  m_touch_ctx     = 0;
        Btn  m_touch_hint = Btn::None;           // the hint it is on, pressed when it lifts there
        bool m_touch_swallow = false;            // it did its work on the way down
        bool m_touch_moved   = false;            // a drag, not a tap
        bool m_touch_side    = false;            // ...sideways
        int  m_touch_row     = -1;               // row (or slider) it went down on
        int  m_touch_from    = 0;                // list position it went down at
        bool m_touching      = false;
        int  m_touch_lx = 0, m_touch_ly = 0;   // last touch position
        int  m_touch_widget  = -1;             // widget under the touch, or -1
        // touch scrolling on main menu and submenus
        bool m_touch_scroll_active = false;
        int  m_touch_start_x = 0, m_touch_start_y = 0;
        float m_touch_scroll_start = 0.0f;      // scroll_pos at touch start
        int  m_kb_row    = 0;  // 0-3 char rows, 4 special
        int  m_kb_col    = 0;
        bool m_kb_upper  = false;

        // Theme editor: available background images + the live Color picker.
        std::vector<std::string> m_wallpapers;   // image paths under slaunch/themes
        SDL_Color *m_pick_target   = nullptr;    // Color being edited
        SDL_Color  m_pick_original = {};         // for cancel/revert
        int        m_pick_channel  = 0;          // 0=R 1=G 2=B
        Screen     m_pick_return   = Screen::ThemeEditor;
        bool       m_pick_preview  = true;       // re-select the theme on each nudge
        bool       m_pick_tile     = false;      // editing a tile colour, so persist it

        // Fonts: names[0]/paths[0] = "Default (System)".
        std::vector<std::string> m_font_names;
        std::vector<std::string> m_font_paths;
        int m_font_cursor  = 0;
        int m_font_applied = 0;
        int m_font_preview = -1; // index currently loaded into the gfx alt slot

        u64 m_pending_launch = 0;
        std::string m_vita_game;    // what LaunchTitle was last asked for; see VitaGame
        u64 m_uninstall_app  = 0;   // the game ConfirmUninstall asks about
        void UninstallGame();
        int m_dialog_cursor  = 0; // 0 = Yes, 1 = No

        u64        m_suspended = 0;
        AccountUid m_user      = {};
        char       m_nickname[33] = "Player";
        char       m_status[128]  = "";
        u64        m_status_tick  = 0;
        u64        m_status_secs  = 3;   // how long the current status stays up
        bool       m_upd_told     = false;   // home notice shown for m_upd_latest

        // Metro: the Xbox 360 dashboard (Menu_Metro.cpp)
        // Pivot tabs over a strip of panels, one open at a time with its
        // neighbours peeking in at the edges; each panel is a fixed set of tiles
        // laid out the way the 2012 dashboard laid them out. Built from m_items
        // every frame, so it follows the list without a cache to keep in step.
        enum MetroPanel { MP_Search, MP_Home, MP_Social, MP_Games, MP_Media, MP_Apps,
                          MP_Settings, MP_Count };
        enum MetroSpecial { MS_None, MS_Kind, MS_Pins, MS_Recent, MS_MyGames, MS_Search,
                            MS_About, MS_Gamer, MS_Spotlight };
        struct MetroTile {
            int x = 0, y = 0, w = 0, h = 0;   // panel space
            int item = -1;                    // m_items index, or -1
            int special = MS_None;
            ItemKind kind = ItemKind::Game;   // MS_Kind: the entry it opens
            std::string caption;
        };
        void   MetroBuild(int panel, std::vector<MetroTile> &out) const;
        void   MetroTap(int x, int y, u64 &out_app_id, Action &out);   // touch: focus, then open
        Action MetroGamesTap(int x0, int y0, int x, int y, u64 &out_app_id);   // my games: tap, swipe
        void   MetroRecent(std::vector<int> &out) const;   // games, last played first
        int    MetroFindKind(ItemKind k) const;
        int    MetroPanelX(int panel) const;
        void   DrawMainMetro();
        void   MetroDrawTile(const MetroTile &t, int x, int y, float scale, Uint8 a, bool focus);
        void   MetroDrawBackdrop();
        void   MetroDrawHints(std::initializer_list<std::pair<char, const char *>> hints, int y);
        void   MetroDrawUser();
        SDL_Texture *MetroFill(const MenuItem &it, SDL_Texture *src);
        SDL_Texture *MetroAvatar();
        bool   MetroNav(Btn b, Action &out, u64 &out_app_id);
        Action MetroActivate(const MetroTile &t, u64 &out_app_id);
        void   MetroSync();   // m_cursor follows the focused tile
        // Selawik: 0 light, 1 semilight, 2 semibold; FontSize when missing.
        void   MText(int face, int pt, int x, int y, SDL_Color c, const char *s);
        int    MWidth(int face, int pt, const char *s);
        std::string MFit(int face, int pt, const std::string &s, int maxw);
        std::vector<std::string> MWrap(int face, int pt, const std::string &s, int width, int max = 0);
        void   MetroPalette();
        // The rest of the menu in Metro's clothes: every sub-screen draws its
        // header, list and prompts through these when Metro is the layout.
        void   DrawMetroHeader(const char *title);
        void   DrawCarouselMetro(const std::vector<std::string> &labels,
                                 const std::vector<std::string> &values,
                                 int cursor, float &scroll_pos);
        void   MetroHintSegs(std::initializer_list<HintSeg> segs);
        void   DrawMetroOptions();
        void   DrawMetroDialog();
        bool   m_tile_names = true;       // Grid: names under the tiles by default
        bool   m_metro_themed = false;    // theme colours instead of the 360's
        bool   m_nxe_themed = false;      // NXE the same way: theme colours, grey panels in one tint
        SDL_Color m_nxe_tint { 150, 210, 40, 255 };   // ...the panels' tint
        SDL_Color m_nxe_icon { 255, 255, 255, 255 };  // ...and the one colour every icon takes
        bool   m_pick_nxe = false;        // the colour picker is editing one of those
        SDL_Color m_mt_accent{}, m_mt_on{}, m_mt_fg{};
        int    m_metro_panel = MP_Home;
        int    m_metro_last[MP_Count] = {};   // focused tile, per panel
        bool   m_metro_hdr   = false;         // the pivot header has focus
        bool   m_metro_on_item = false;       // the tile in focus is m_cursor's, as last drawn
        static constexpr float kMetroSnap = -1e9f;   // a target can be below 0 (search)
        float  m_metro_cam   = kMetroSnap;    // panel strip scroll; kMetroSnap = jump, no slide
        float  m_metro_hdr_x = 0.0f;
        u64    m_metro_focus_tick = 0;        // focus zoom starts here
        int    m_metro_spot  = 0;             // spotlight rotation
        u64    m_metro_spot_tick = 0;
        bool   m_metro_booted = false;
        std::string m_metro_search_seen;
        SDL_Texture *m_metro_bg = nullptr;
        SDL_Texture *m_metro_avatar = nullptr;
        bool   m_metro_avatar_tried = false;
        // The account's Mii, full body (NXE's profile panel): rendered once by
        // Mii Studio from the Mii's data, cached on the SD card.
        // which: 0 the whole body (NXE, Metro), 1 the head (Blades' gamer card).
        SDL_Texture *MiiRender(int which);
        SDL_Texture *MiiBody() { return MiiRender(0); }
        // The Mii standing in a size square at (x, y), feet near its foot (the
        // studio render's framing): the 3D one when its files are on the card,
        // else the studio picture. false when there is no Mii to draw.
        bool MiiDraw(int x, int y, int size, Uint8 alpha);
        bool MiiHave() { return Mii3DReady() || (m_mii3d_state.load() == 3 && MiiBody()); }
        bool Mii3DReady();
        static void Mii3DLoad(void *self);
        static void MiiTrampoline(void *self);
        SDL_Texture *m_mii_tex[2] = {};
        bool   m_mii_tried[2] = {}, m_mii_running = false;
        int    m_mii_job = 0;                         // which one the worker is fetching
        std::atomic<bool> m_mii_done{false};
        Thread m_mii_thread{};
        std::string m_mii_hex, m_mii_url, m_mii_path;
        bool   m_mii_hex_read = false;
        u8     m_mii_cid[16] = {};                    // the Mii's create id, to find it in miiimg
        u64    m_mii_retry = 0;                       // tick before which a failed render is not fetched again
        // Entropy (Menu_Entropy.cpp): the desktop's look on the HOME Menu's
        // arrangement, in the colours of one of its themes or of slaunch's.
        struct Hud {
            SDL_Color box{}, text{}, pale{}, dim{}, faint{}, well{}, focus{}, focusText{}, hot{}, hotText{}, bad{};
            SDL_Color sky[8]{};                       // the wallpaper's and the game pictures', dark to light
        } m_hud;
        struct EntTheme { std::string key, name, dir; std::vector<std::string> files, pictures; };
        struct EntTear  { u64 key = 0, since = 0, seen = 0; };
        std::string m_ent_theme = "entropy", m_ent_sky;   // settings; no sky: the theme's own, or the first
        bool   m_ent_filter = true, m_ent_dither = true;   // game icons in the theme's colours, and in coarse pixels
        std::vector<EntTheme> m_ent_themes;           // what the card has; the last follows slaunch's theme
        std::vector<std::string> m_ent_skies;
        std::string m_ent_skies_for, m_hud_key, m_ent_bg_key;
        SDL_Texture *m_ent_bg = nullptr, *m_ent_logo = nullptr;
        std::map<std::string, SDL_Texture *> m_ent_icons;
        // The small icons of one size stand together in one texture, so a row
        // of them is one draw on the console instead of one each.
        struct EntSheet { int times = 0; SDL_Texture *tex = nullptr; std::vector<std::pair<std::string, bool>> names; };   // bool: there is one
        std::vector<EntSheet> m_ent_sheets;
        // Letters held back while the main screen draws, and then drawn
        // together, for the same reason. Nothing there covers a letter.
        struct EntLate { int x, y; SDL_Color c; std::string s; int pt; };
        std::vector<EntLate> m_ent_late;
        bool m_ent_hold = false;
        std::map<std::string, EntTear> m_ent_torn;
        // The rows of a home screen as the HOME Menu has it (Line, Entropy), as
        // places in m_items: the games, the system's own, and Line's account.
        std::vector<int> m_home_row[3];
        int    m_home_last[3] = { 0, 0, 0 };          // where the cursor was in each
        int    m_home_want = 0;                        // the first plate in sight, and the way there
        float  m_home_scroll = 0.0f;
        bool   m_home_placed = false;                  // opened on the first game, or moved by hand
        void   HomeFollow(int &row, int &at);
        int    HomeShown() const;                     // whole tiles on the screen
        int    HomePitch() const;
        bool   m_ent_online = false;
        u64    m_ent_net_tick = 0;
        void   NetPoll();                             // both of these, every few seconds

        // Line (Menu_Line.cpp): the HOME Menu's arrangement. Its style, under Theming.
        enum LnColors { LC_Theme, LC_White, LC_Black, LC_Count };
        int    m_ln_colors = LC_Theme;
        int    m_ln_size = 1;                         // icons: small, medium, large
        int    m_ln_buttons = 0;                      // round, square, no plate
        bool   m_ln_round = true, m_ln_names = false; // icons with round corners; a name under each
        int    m_ln_focus = -1, m_ln_status_x = 0;    // what the frame is round, and where the clock begins
        u64    m_ln_focus_tick = 0;
        bool   LineUi() const;
        void   LineTheme(Theme &t);
        void   LineStep(int row, int dir);            // a style row of Theming's
        int    LnTileSize() const;
        int    LnTileY() const;
        SDL_Color LnFocus() const, LnPlate() const, LnFace() const;
        void   LnRing(const SDL_FRect &r, float radius, Uint8 a = 255);
        void   LnTile(const MenuItem &it, int x, int y, int size, bool shade = true);
        void   LnCap(const char *icon, int x, int cy, SDL_Color ink);
        void   LnButton(const MenuItem &it, int x, int y, int size);
        void   LnBtnPlace(int &x0, int &pitch) const;
        void   DrawLineHeader(const char *title);
        int    LineItemAt(int x, int y) const;
        bool   EntropyUi() const;                     // the look applies to this screen
        const std::vector<EntTheme> &EntThemes();
        int    EntThemeAt();
        static std::string EntLower(const std::string &s);
        std::string EntThemeName();
        void   EntThemeStep(int dir);
        const std::vector<std::string> &EntSkyList();
        int    EntSkyAt(const std::vector<std::string> &v) const;
        std::string EntSkyName();
        void   EntSkyStep(int dir);
        void   EntHudSync();                          // m_hud, from the theme
        void   EntropyTheme(Theme &t) const;
        void   EntArtSync();
        void   EntFreeArt();
        enum class EntPic { Icon, Sky, Sprite };      // white to tint; levels; levels on nothing
        SDL_Texture *EntPixels(const char *path, int times, EntPic kind);
        SDL_Surface *EntSurface(const char *path, int times, EntPic kind) const;
        void   EntIcon(const char *name, int x, int y, int px, SDL_Color c);
        void   EntRelease();
        int    EntWidth(const std::string &s, int pt = 20);
        void   EntText(int x, int y, SDL_Color c, const std::string &s, int pt = 20);
        std::string EntFit(const std::string &s, int w, int pt = 20);
        void   EntDashes(int x, int y, int w, int seed, float keep = 0.36f);
        void   EntScrap(int x, int y, int w, int h, int seed, bool floating = false);
        void   EntFrame(int x, int y, int w, int h, int px, SDL_Color c);
        int    EntTitle(int x, int y, const std::string &s, bool plain, int max_w, int pt = 20);
        int    EntMeter(int x, int y, float v, int cells);
        void   EntLine(const SDL_Rect &r, const std::string &name, const std::string &value, bool lit,
                       const char *icon, SDL_Texture *art = nullptr, bool marked = false);
        void   EntKey(int x, int y, int w, int h, const std::string &label, bool lit, bool on);
        void   EntCaret(int x, int y, int pt);
        void   EntPanel(int x, int y, int w, int h, const std::string &title);
        void   EntPlateName(int x, int y, const std::string &name);
        int    EntArtSize(int size) const;            // of a picture `size` large, before it is drawn
        SDL_Rect EntWindow() const;
        void   EntChoice(int x, int y, int w, int h, const std::string &name, const std::string &value,
                         bool lit, bool danger = false, int pt = 20);
        void   EntTorn(const char *id, u64 key, const SDL_Rect &r, const std::function<void(int)> &draw);
        void   HomeRows();
        bool   HomeAt(int &row, int &at) const;
        int    HomeMaxScroll() const;
        void   HomeSyncCursor();
        void   EntSysPlace(int &x0, int &pitch) const;
        int    EntItemAt(int x, int y) const;
        int    EntListRowAt(int y, float scroll, int rows) const;
        bool   HomeNav(Btn b);
        bool   HomeMove(Btn b);
        void   DrawMainEntropy();
        void   DrawEntropyBackdrop();
        void   DrawEntropyHeader(const char *title);
        void   EntropyHintSegs(std::initializer_list<HintSeg> segs);
        void   DrawEntropyBack();
        void   DrawEntropyFilter(const std::string &what, const std::string &back);
        void   DrawEntropyFetch(const std::string &line, float frac);
        void   DrawCarouselEntropy(const std::vector<std::string> &labels, const std::vector<std::string> &values,
                                   int cursor, float &scroll_pos);
        void   DrawEntropyOptions();
        void   DrawEntropyDialog();
        void   DrawEntropyToast();
        void   DrawEntropyProgress(const std::string &title, const std::string &line, const std::string &sub,
                                   float frac, bool busy, bool failed);
        void   DrawEntropyLock();
        void   FreeThemeBackdrop();                   // the theme's wallpaper and video, when a layout has its own
        // Lock screen. m_lock_mode: 0 unlocking, 1 new passcode, 2 its repeat.
        bool   m_lock_on = false;
        uint64_t m_lock_hash = 0;                     // 0: no passcode
        bool   m_locked = false, m_lock_resume = false;
        int    m_lock_mode = 0;
        std::string m_lock_in, m_lock_first;          // presses so far (U D L R X Y l r)
        u64    m_lock_shake = 0, m_lock_since = 0;    // ticks: wrong code, shown
        void   LockLoad();
        void   LockSave();
        void   LockSetPasscode();                     // from the settings row
        Action OnButtonLock(Btn b);
        void   DrawLock();
        // The 3D Mii (mii/MiiScene): loaded on a thread, drawn in the scene.
        mii::Scene m_mii3d;
        std::atomic<int> m_mii3d_state{0};            // 0 not tried, 1 loading, 2 ready, 3 none
        Thread m_mii3d_thread{};
        SDL_Texture *m_mii3d_tex = nullptr;           // its atlas
        std::vector<mii::Vertex> m_mii3d_verts;
        bool m_mii3d_started = false;                 // its thread is to be joined
        // Which Mii stands in: 0 the account's own (else the first in Mii
        // Edit), n the nth Mii in Mii Edit. Per user (settings mii_pick).
        std::vector<MiiEntry> m_mii_list;
        int  m_mii_account = -1;                      // the account's own in m_mii_list
        bool m_mii_list_read = false;
        int  m_mii_pick = 0;
        void MiiEnsureList();
        std::string MiiChosenHex(u8 *cid);
        std::string MiiPickName(int pick);
        void MiiReset();                              // drop the drawn Mii; it reloads as chosen
        // The Mii picker (Theming > Mii), after the Xbox 360's "Choose an
        // avatar": a page of five in a row, the selected one hovering in a
        // beam of light, silhouettes at the ends for the pages either side.
        // Only the page's Miis are loaded, one at a time, at half texture size.
        struct MiiPickSlot {
            int idx = -1;                             // picker entry, -1 free
            bool failed = false;
            mii::Scene scene;
            mii::Image small;                         // the halved atlas, until uploaded
            SDL_Texture *tex = nullptr;
            std::vector<mii::Vertex> verts;
            float fade = 0, up = 0;                   // up: into the beam
        };
        static constexpr int kMiiPickSlots = 5, kMiiPickPage = 5;
        MiiPickSlot m_mp_slot[kMiiPickSlots];
        Thread m_mp_thread{};
        std::atomic<int> m_mp_state{0};               // 0 idle, 1 loading, 2 done
        int   m_mp_job = -1, m_mp_cursor = 0;
        bool  m_mp_open = false;
        int   m_mp_greeted = -1;                      // the entry that last waved on being selected                      // slots may hold Miis (freed when the screen is left)
        float m_mp_pos = 0;
        std::string m_mp_hex;                         // the job's Mii
        static void MiiPickLoad(void *self);
        void  OpenMiiPicker();
        Screen m_mp_from = Screen::Theming;   // where B goes back to
        void  CloseMiiPicker();
        void  MiiPickFree();
        void  DrawMiiPicker();
        Action OnButtonMiiPicker(Btn b);
        int   MiiPickAt(int x) const;                 // the row place under x
        std::unordered_map<u64, SDL_Texture *> m_metro_fill;
        // The Guide: a panel of tabs over whatever is behind it, on HOME.
        enum { MG_Games, MG_User, MG_Media, MG_Settings, MG_Count };
        static constexpr int kGuideTabId = 100;   // its tabs among the recorded rows
        enum { GA_Home, GA_Resume, GA_Close, GA_MyGames, GA_Launch, GA_Kind };
        struct MetroGuideRow { std::string label; int act; int arg; };
        void   MetroGuideRows(int tab, std::vector<MetroGuideRow> &out) const;
        void   MetroOpenGuide(bool over_game);
        void   DrawMetroGuide();
        bool   MetroGuideNav(Btn b, Action &out, u64 &out_app_id);
        bool   m_metro_guide = false;
        bool   m_metro_guide_game = false;   // opened over a game: B goes back to it
        SDL_Texture *m_metro_frame = nullptr;   // the game, captured by the daemon on HOME
        bool   m_metro_frame_tried = false;
        int    m_metro_gtab = MG_User, m_metro_grow = 0;
        u64    m_metro_guide_tick = 0;
        // "my games": the library as cards, with the show-me and sort pickers.
        void   MetroLibList(std::vector<int> &out) const;
        void   MetroOpenLib(int filter);
        void   DrawMetroGames();
        Action OnButtonMetroGames(Btn b, u64 &out_app_id);
        int    m_metro_lib_filter = 0, m_metro_lib_sort = 0;
        int    m_metro_lib_cur = 0;
        int    m_metro_lib_hdr = -1;          // -1 the cards, 0 show me, 1 sort
        float  m_metro_lib_scroll = 0.0f;

        static constexpr int VisibleRows = 9;
    };

} // namespace sl::menu::ui