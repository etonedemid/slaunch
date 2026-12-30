// sMenu - sLaunch SDL2 menu, a library applet served into an applet slot by
// sSystem via ECS. It renders the UI and, since a library applet cannot launch
// titles or system applets itself, asks the sSystem daemon (which runs as
// qlaunch) to do so over the SMI protocol.

#include <sl/menu/dbg/Crash.hpp>
#include <switch.h>
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <ctime>
#include <vector>
#include <string>
#include <memory>
#include <new>
#include <exception>
#include <csignal>
#include <malloc.h>
#include <unordered_map>
#include <sys/stat.h>

#include <sl/smi/Protocol.hpp>
#include <sl/os/Applications.hpp>
#include <sl/menu/dbg/Debug.hpp>
#include <sl/menu/smi/Commands.hpp>
#include <sl/menu/smi/MessageHandler.hpp>
#include <sl/menu/gfx/Gfx.hpp>
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <sl/menu/usb/Mtp.hpp>
#ifdef SL_QEXT
#include <SDL3_mixer/SDL_mixer.h>
#include <sl/menu/audio/Music.hpp>
#include <sl/menu/smi/QextBackend.hpp>
#ifdef SL_QEXT
#include <sl/menu/qext/GameToast.hpp>
#endif
#endif

using namespace sl;
using menu::ui::Menu;
using menu::ui::Btn;

#ifndef SL_QEXT
extern "C" {
    // Explicitly declare we are a library applet. A raw NSO launched into an
    // applet slot by qlaunch (not via hbloader's homebrew ABI) has no env for
    // libnx to auto-detect this from, so without it libnx never runs the applet
    // focus/foreground handshake -- appletGetFocusState() stays 0 and the
    // compositor shows our layer black no matter what we render. uMenu sets the
    // same thing for the same reason.
    AppletType __nx_applet_type = AppletType_LibraryApplet;

    // 0 = let libnx auto-size the heap to the applet slot's available memory.
    // A fixed 128MB request cannot be satisfied in a library-applet slot, so
    // svcSetHeapSize fails and the process never starts (confirmed on HW: a
    // tiny NSO with auto-sizing loaded fine where the 5.4MB one with a forced
    // 128MB heap did not).
    u64 __nx_heap_size = 0;
}
#endif

static Menu *g_UI            = nullptr;
static bool  g_NeedAppReload = true;
static bool  g_Running       = true;
// Set in __appInit once hidsysActivateHomeButton actually succeeds; see its
// own comment there. The main loop's HOME poll is skipped entirely otherwise.
static bool  g_HomeAvailable = false;

// Background app loader (so HOME shows the menu immediately, then fills in).
static Thread                       g_LoadThread = {};
static std::vector<menu::ui::AppEntry> g_LoadResult;
static std::vector<u64>             g_CachedIds;    // ids of the currently-shown list
static Mutex                        g_LoadMutex = {};
static std::atomic<bool>            g_LoadDone{false};
static std::atomic<bool>            g_LoadNoChange{false}; // list unchanged -> keep cache
static bool                         g_LoadRunning = false;

// First-run setup is per account: it picks a language, a theme and an icon
// pack, and those are the new account's to choose. The marker therefore lives
// in the account's own config folder (see UserCfg.hpp).
static std::string SetupMarkerPath() { return menu::cfg::Path("setup_done"); }
// Dropped while anti-aliasing is being brought up, cleared once a frame lands.
static constexpr const char *AaMarker = "sdmc:/slaunch/config/aa_pending";

static u64 g_BootTick0 = 0;   // set at the top of __appInit; boot.log is ms-stamped

static u64 BootMs() {
    if (!g_BootTick0) return 0;
    return (armGetSystemTick() - g_BootTick0) * 1000 / armGetSystemTickFreq();
}

static void BootLog(const char *fmt, ...) {
    mkdir("sdmc:/slaunch", 0777);
    FILE *fp = fopen("sdmc:/slaunch/boot.log", "a");
    if (!fp) return;
    fprintf(fp, "[+%4llums] ", (unsigned long long)BootMs());
    va_list ap; va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    va_end(ap);
    fputc('\n', fp);
    fclose(fp);
}

// Out of memory. The menu is built without exceptions, so a failed new (or any
// libstdc++ throw) is std::terminate -> abort -> exit, and an exiting qlaunch
// is am's fatal 2128-0100: the whole console goes down. A reserve held from
// boot is given up the first time new fails, which lets that allocation
// succeed; the next frame trims the art caches and takes the reserve back.
namespace {
    constexpr size_t kMemReserve = 8u << 20;
    std::atomic<void *> g_MemReserve{ nullptr };
    std::atomic<bool> g_MemLow{ false };
}
static void OnNewFail() {
    if (void *r = g_MemReserve.exchange(nullptr)) { free(r); g_MemLow.store(true); return; }
    std::set_new_handler(nullptr);   // nothing left to give: the next failure terminates
}
static void OnTerminate() {
#ifdef SL_QEXT
    BootLog("fatal: std::terminate (%s), malloc heap %u MB, arena %lu of %lu MB used",
            g_MemLow.load() ? "out of memory" : "not memory", (unsigned)mallinfo().uordblks >> 20,
            (qext_arena_size() - qext_arena_free_bytes()) >> 20, qext_arena_size() >> 20);
#else
    BootLog("fatal: std::terminate (%s), malloc heap %u MB",
            g_MemLow.load() ? "out of memory" : "not memory", (unsigned)mallinfo().uordblks >> 20);
#endif
    svcBreak(BreakReason_Panic, 0, 0);   // a crash report with this stack, not a silent exit
    abort();
}
// Any abort (an assert, a library giving up): newlib's would exit quietly,
// which takes the console down with no trace. Break instead, so Atmosphere
// writes qlaunch's crash report with the stack that called it.
static void OnAbort(int) {
    BootLog("fatal: abort, malloc heap %u MB", (unsigned)mallinfo().uordblks >> 20);
    svcBreak(BreakReason_Panic, 0, 0);
}
static void MemGuardArm() {
    if (!g_MemReserve.load()) g_MemReserve.store(malloc(kMemReserve));
    std::set_new_handler(OnNewFail);
    std::set_terminate(OnTerminate);
    signal(SIGABRT, OnAbort);
}

// Rewrite antialias=1 to antialias=0 in the settings file. Used when the
// setting has just been disarmed: without it a renderer that fails every time
// would alternate - black screen, recover, black screen - because the stored
// setting still asks for it. Turning it off for real means the menu comes back
// and Theming shows the true state, and the user can arm it again deliberately.
static void DisableAntialiasSetting() {
    const std::string path = menu::cfg::Path("settings.txt");
    FILE *fp = fopen(path.c_str(), "r");
    if (!fp) return;
    std::string all, line;
    while (menu::cfg::ReadLine(fp, line)) all += (line.compare(0, 10, "antialias=") == 0 ? "antialias=0" : line) + "\n";
    fclose(fp);
    if (menu::cfg::Writer out(path); out) fwrite(all.data(), 1, all.size(), out);
}

static bool IsFirstRun() {
    struct stat st;
    return stat(SetupMarkerPath().c_str(), &st) != 0;
}
static void MarkSetupDone() {
    menu::cfg::EnsureDir();
    FILE *fp = fopen(SetupMarkerPath().c_str(), "w");
    if (fp) { fputs("1\n", fp); fclose(fp); }
}

// ---------------------------------------------------------------------------
enum SwitchJoyButton {
    JOY_A = 0, JOY_B = 1, JOY_X = 2, JOY_Y = 3,
    JOY_L = 6, JOY_R = 7, JOY_ZL = 8, JOY_ZR = 9, JOY_PLUS = 10, JOY_MINUS = 11,
    JOY_DLEFT = 12, JOY_DUP = 13, JOY_DRIGHT = 14, JOY_DDOWN = 15,
};
static Btn TranslateButton(int b) {
    switch (b) {
        case JOY_A: return Btn::A;   case JOY_B: return Btn::B;
        case JOY_X: return Btn::X;   case JOY_Y: return Btn::Y;
        case JOY_L: return Btn::L;   case JOY_R: return Btn::R;
        case JOY_PLUS: return Btn::Plus;  case JOY_MINUS: return Btn::Minus;
        case JOY_DUP: return Btn::Up;     case JOY_DDOWN: return Btn::Down;
        case JOY_DLEFT: return Btn::Left; case JOY_DRIGHT: return Btn::Right;
        default: return Btn::None;
    }
}

// ---------------------------------------------------------------------------
// Icon cache (uLaunch-style): the JPEG embedded in a title's control data is
// written to slaunch/cache/icons/<id>.jpg so the menu's icon UI modes can load
// it as a texture without re-querying NS every frame. "Fetch and compare": we
// only rewrite when the file is missing or its size differs from the icon NS
// just returned, so an unchanged title costs one stat() and no write.
static constexpr const char *IconCacheDir = "sdmc:/slaunch/cache/icons";

#ifdef SL_QEXT
// Titles come from the loader's registry, which also holds plugins' virtual
// titles, and decodes the compressed names of firmware 21+. Icons still land in
// the cache the layouts load them from. Not thread-safe: main thread only.
//
// The loader answers an icon's size by reading the title's whole control data
// from NS, and NS keeps only a few dozen of those cached: with more titles than
// that, asking for every icon on each reload missed every time and froze the
// menu for seconds after closing a game (issue #25). So an icon is asked for
// only when its file is missing, or when NS's record of the title has changed
// since this run last looked (an update installed while the menu was up).
static std::unordered_map<u64, u64> g_IconStamp;   // title id -> record's last_updated
static std::vector<menu::ui::AppEntry> LoadAppEntries() {
    std::vector<u64> ids;
    const int count = qext_title_count();
    for (int i = 0; i < count; i++)
        if (!qext_title_is_virtual(qext_title_id(i))) ids.push_back(qext_title_id(i));
    std::vector<NsApplicationView> views;
    os::ListApplicationViews(ids, views);
    std::unordered_map<u64, u32> flags;
    for (size_t i = 0; i < views.size() && i < ids.size(); i++)
        flags[ids[i]] = *reinterpret_cast<const u32*>(reinterpret_cast<const u8*>(&views[i]) + 0xC);
    std::unordered_map<u64, u64> stamps;
    {
        std::vector<NsApplicationRecord> records;
        os::ListApplicationRecords(records);
        for (const NsApplicationRecord &r : records) stamps[r.application_id] = r.last_updated;
    }

    mkdir("sdmc:/slaunch", 0777);
    mkdir("sdmc:/slaunch/cache", 0777);
    mkdir(IconCacheDir, 0777);

    std::vector<menu::ui::AppEntry> entries;
    entries.reserve(count);
    std::vector<u8> icon;
    for (int i = 0; i < count; i++) {
        const u64 id = qext_title_id(i);
        char name[0x201] = {};
        if (qext_title_name(i, name, sizeof(name)) <= 0)
            snprintf(name, sizeof(name), "0x%016llX", (unsigned long long)id);

        char path[64];
        snprintf(path, sizeof(path), "%s/%016llX.jpg", IconCacheDir, (unsigned long long)id);
        const auto sf = stamps.find(id);
        const u64 stamp = sf == stamps.end() ? 0 : sf->second;
        const auto seen = g_IconStamp.find(id);
        if (seen == g_IconStamp.end() || seen->second != stamp) {   // else checked already, unchanged
            struct stat st;
            const bool have = stat(path, &st) == 0;
            const int size = have && seen == g_IconStamp.end() ? 0 : qext_title_icon_size(i);
            if (size > 0 && (!have || st.st_size != size)) {
                icon.resize(size);
                const int got = qext_title_icon(i, icon.data(), size);
                if (got > 0) {
                    if (FILE *fp = fopen(path, "wb")) { fwrite(icon.data(), 1, got, fp); fclose(fp); }
                }
            }
            g_IconStamp[id] = stamp;
        }
        const auto f = flags.find(id);
        const u32 fl = f == flags.end() ? 0 : f->second;
        entries.push_back({ id, name, (fl & BIT(2)) != 0, (fl & BIT(4)) != 0 });
    }
    return entries;
}

#else
static void CacheAppIcon(u64 app_id, const NsApplicationControlData &ctrl, u64 ctrl_size) {
    const size_t icon_len = os::IconSize(ctrl_size);
    if (icon_len == 0) return; // icon-less title

    char path[64];
    snprintf(path, sizeof(path), "%s/%016llX.jpg", IconCacheDir,
             (unsigned long long)app_id);

    struct stat st;
    if (stat(path, &st) == 0 && (size_t)st.st_size == icon_len)
        return; // already cached and unchanged

    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fwrite(ctrl.icon, 1, icon_len, fp);
    fclose(fp);
}

// Title-name cache (app_id -> display name). nsGetApplicationControlData is a
// synchronous per-title read that dominates menu start-up when a big library is
// installed; caching the resolved names lets a repeat launch skip it for every
// title we have already seen. New/uncached titles are the only ones that hit NS.
static constexpr const char *NameCachePath = "sdmc:/slaunch/cache/names.txt";

static std::unordered_map<u64, std::string> LoadNameCache() {
    std::unordered_map<u64, std::string> m;
    FILE *fp = fopen(NameCachePath, "r");
    if (!fp) return m;
    char line[320];
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');       // split on the FIRST '=' (names may contain '=')
        if (!eq) continue;
        *eq = '\0';
        u64 id = strtoull(line, nullptr, 16);
        if (id != 0) m[id] = eq + 1;
    }
    fclose(fp);
    return m;
}

static void SaveNameCache(const std::vector<std::pair<u64, std::string>> &entries) {
    FILE *fp = fopen(NameCachePath, "w");
    if (!fp) return;
    for (auto &e : entries)
        fprintf(fp, "%016llX=%s\n", (unsigned long long)e.first, e.second.c_str());
    fclose(fp);
}

// ---------------------------------------------------------------------------
// The heavy part of a reload: enumerate installed titles and resolve their
// names/icons. No UI or global state is touched, so this is safe to run on a
// worker thread while the menu keeps rendering a "Loading" screen (see main()).
static std::vector<menu::ui::AppEntry> LoadAppEntries() {
    std::vector<NsApplicationRecord> records;
    if (R_FAILED(os::ListApplicationRecords(records)) || records.empty())
        return {};

    std::vector<u64> ids;
    ids.reserve(records.size());
    for (auto &r : records) ids.push_back(r.application_id);
    std::vector<NsApplicationView> views;
    os::ListApplicationViews(ids, views);

    mkdir("sdmc:/slaunch", 0777);
    mkdir("sdmc:/slaunch/cache", 0777);
    mkdir(IconCacheDir, 0777);

    // Prior run's resolved names; a title with a cached name AND a cached icon
    // needs no NS control fetch this launch.
    std::unordered_map<u64, std::string> nameCache = LoadNameCache();
    std::vector<std::pair<u64, std::string>> freshCache;
    freshCache.reserve(records.size());
    bool hitNs = false;

    // Heap, not stack: NsApplicationControlData is ~144KB, too big for a worker
    // thread's stack. Reused across titles (GetApplicationControl memsets it).
    auto ctrl = std::make_unique<NsApplicationControlData>();

    std::vector<menu::ui::AppEntry> entries;
    entries.reserve(records.size());
    for (size_t i = 0; i < records.size(); i++) {
        u64 app_id = records[i].application_id;

        // uLaunch shows *every* application record -- we never drop one. The
        // view flags are only for the cosmetic gamecard/update badge. Note:
        // NsApplicationView.flags is a u32 at offset 0xC (index 3); the old
        // code read index 4 (garbage), so its can_launch filter hid every game.
        bool gamecard = false, needs_upd = false;
        if (i < views.size()) {
            u32 f = *reinterpret_cast<const u32*>(
                        reinterpret_cast<const u8*>(&views[i]) + 0xC);
            gamecard  = (f & BIT(2)) != 0;
            needs_upd = (f & BIT(4)) != 0;
        }

        // Fast path: reuse the cached name when its icon is already on disk. Only
        // fall back to the (expensive) NS control fetch for new/uncached titles.
        std::string name;
        char iconPath[64];
        snprintf(iconPath, sizeof(iconPath), "%s/%016llX.jpg", IconCacheDir,
                 (unsigned long long)app_id);
        struct stat ist;
        const bool iconCached = (stat(iconPath, &ist) == 0 && ist.st_size > 0);
        auto cached = nameCache.find(app_id);

        if (iconCached && cached != nameCache.end()) {
            name = cached->second;
        } else {
            u64 ctrl_size = 0;
            if (R_SUCCEEDED(os::GetApplicationControl(app_id, *ctrl, ctrl_size))) {
                name = os::GetAppName(ctrl->nacp);
                CacheAppIcon(app_id, *ctrl, ctrl_size); // extract JPEG for the icon UI
            } else {
                char tmp[32]; snprintf(tmp, sizeof(tmp), "0x%016llX", (unsigned long long)app_id);
                name = tmp;
            }
            hitNs = true;
        }

        freshCache.emplace_back(app_id, name);
        entries.push_back({ app_id, std::move(name), gamecard, needs_upd });
    }

    // Rewrite the name cache when we resolved anything new or the library set
    // changed size (prunes uninstalled titles).
    if (hitNs || freshCache.size() != nameCache.size())
        SaveNameCache(freshCache);

    return entries;
}

#endif

// Persisted copy of the fully-resolved list, so a relaunch shows games on the
// first frame instead of re-enumerating. Format per line: hexid<TAB>gc<TAB>upd<TAB>name.
static constexpr const char *AppListCache = "sdmc:/slaunch/cache/applist.txt";

static void SaveAppList(const std::vector<menu::ui::AppEntry> &e) {
    mkdir("sdmc:/slaunch", 0777);
    mkdir("sdmc:/slaunch/cache", 0777);
    FILE *fp = fopen(AppListCache, "w");
    if (!fp) return;
    for (auto &a : e)
        fprintf(fp, "%016llX\t%d\t%d\t%s\n", (unsigned long long)a.app_id,
                a.is_gamecard ? 1 : 0, a.needs_update ? 1 : 0, a.name.c_str());
    fclose(fp);
}

static std::vector<menu::ui::AppEntry> LoadAppList() {
    std::vector<menu::ui::AppEntry> e;
    FILE *fp = fopen(AppListCache, "r");
    if (!fp) return e;
    char line[320];
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *t1 = strchr(line,   '\t'); if (!t1) continue; *t1 = '\0';
        char *t2 = strchr(t1 + 1, '\t'); if (!t2) continue; *t2 = '\0';
        char *t3 = strchr(t2 + 1, '\t'); if (!t3) continue; *t3 = '\0';
        u64 id = strtoull(line, nullptr, 16);
        if (id) e.push_back({ id, std::string(t3 + 1), atoi(t1 + 1) != 0, atoi(t2 + 1) != 0 });
    }
    fclose(fp);
    return e;
}

#ifndef SL_QEXT
// One cheap NS call: just the installed title ids, for change detection.
static std::vector<u64> CurrentAppIds() {
    std::vector<NsApplicationRecord> records;
    std::vector<u64> ids;
    if (R_SUCCEEDED(os::ListApplicationRecords(records)))
        for (auto &r : records) ids.push_back(r.application_id);
    return ids;
}

static void LoadAppsTrampoline(void *) {
    // Cheap check first: if the installed title set matches what we're already
    // showing, do nothing (no per-app work). Only re-resolve when it changed.
    std::vector<u64> ids = CurrentAppIds();
    if (!ids.empty() && ids == g_CachedIds) {
        g_LoadNoChange.store(true, std::memory_order_release);
    } else {
        auto result = LoadAppEntries();
        SaveAppList(result);
        mutexLock(&g_LoadMutex);
        g_LoadResult = std::move(result);
        mutexUnlock(&g_LoadMutex);
    }
    g_LoadDone.store(true, std::memory_order_release);
}

#endif

// The daemon sends this when the SD card is physically pulled while powered on.
// Show the full-screen warning; the daemon reboots the console shortly after.
#ifndef SL_QEXT
static void OnSdEjected()      { if (g_UI) g_UI->ShowSdRemoved(); }
#endif
static void OnAppListChanged() { g_NeedAppReload = true; }
// The daemon says the console is going to sleep: draw nothing until it says
// it woke up (or am reports a resume, or any input arrives - a lost
// SleepFinished must not leave the menu frozen). Presenting while vi and
// nvservices power down is what took vi down on wake (issue #13).
static bool g_Asleep = false;
static void OnSleepRequested() {
    g_Asleep = true;
    BootLog("applet: sleep requested, presenting paused");
#ifdef SL_QEXT
    menu::qext::toast::Hold();   // a pop-up over a game draws on a thread of its own
#endif
}
static void OnSleepFinished()  { if (g_Asleep) BootLog("applet: woke up, presenting again"); g_Asleep = false; }
static void OnAppletHook(AppletHookType hook, void *) {
    if (hook == AppletHookType_OnResume) {
        if (g_Asleep && g_UI) g_UI->Lock(false);   // woke with the menu up
        OnSleepFinished();
    }
}

#ifndef SL_QEXT
// ---------------------------------------------------------------------------
// libnx internals: normally called by libnx's default __appInit, which we
// override -- so we must call them ourselves. __nx_win_init() creates the
// default nwindow (the display layer) that SDL's switch backend needs.
extern "C" {
    void __libnx_init_time(void);
    void __nx_win_init(void);
    void __nx_win_exit(void);
}

extern "C" void __appInit() {
    g_BootTick0 = armGetSystemTick();   // base for boot.log ms stamps
    smInitialize();
    fsInitialize();
    fsdevMountSdmc();             // sdmc: available -> BootLog works from here
    BootLog("appinit: sd mounted");
    timeInitialize();
    __libnx_init_time();
    setsysInitialize();
    setInitialize();
    // Set the real firmware version, or version-gated service init (ns, ...)
    // misbehaves/hangs thinking it is running on 0.0.0.
    SetSysFirmwareVersion fw = {};
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
        hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro) | BIT(31));
    BootLog("appinit: setsys/hosver");
    appletInitialize();                          BootLog("appinit: applet");
    hidInitialize();
    hidInitializeTouchScreen();                  BootLog("appinit: hid");
    accountInitialize(AccountServiceType_System);
    nsInitialize();                              BootLog("appinit: account/ns");
    psmInitialize();
    plInitialize(PlServiceType_User);            BootLog("appinit: pl");
    // Networking for the widgets (weather/chat). Best-effort: if this fails the
    // widgets just show nothing, the menu is unaffected.
    nifmInitialize(NifmServiceType_User);
    socketInitializeDefault();                   BootLog("appinit: net");
    // HOME button as an in-menu shortcut (Deck: open the side menu; every
    // other mode: resume the suspended game). Best-effort like the network
    // init above: this is a system-level hook nothing else here needs, so a
    // failure just means the shortcut never fires - g_HomeAvailable stays
    // false and the main loop's poll is skipped entirely - rather than any
    // part of the menu itself being at risk.
    g_HomeAvailable = R_SUCCEEDED(hidsysInitialize()) &&
                      R_SUCCEEDED(hidsysActivateHomeButton());
    BootLog("appinit: hidsys home button %s", g_HomeAvailable ? "OK" : "unavailable");
    __nx_win_init();                             BootLog("appinit: win (done)");
}
extern "C" void __appExit() {
    __nx_win_exit();
    hidsysExit();
    btmsysExit();   // opened on first use by the Bluetooth screen (no-op if never)
    socketExit(); nifmExit();
    plExit(); psmExit(); nsExit(); accountExit(); hidExit(); appletExit();
    setExit(); setsysExit(); timeExit();
    fsdevUnmountAll(); fsExit(); smExit();
}
#endif // !SL_QEXT

// ---------------------------------------------------------------------------
// Menu actions -> SMI requests to the sSystem daemon.
// Only one library applet can be active at a time, and an application takes
// over the whole screen. So to launch a game or open a system applet, the menu
// sends the request and then EXITS; the daemon carries out the action once our
// slot is free, and relaunches the menu afterwards (uLaunch's model).
// What the menu last handed off to, so a crash report found on the next start
// can be put to a name. Homebrew runs under hbloader and a borrowed program id,
// so the report alone cannot say which .nro it was. See CheckCrashReports.
// Applet homebrew (and hbmenu) run in the album slot - sSystem's
// ecs::HbloaderProgramId - and full-RAM homebrew under its donor game's id.
constexpr u64 kAlbumSlotProgramId = 0x010000000000100DULL;
static void RecordLaunch(u64 program_id, const char *nro) {
    if (FILE *fp = fopen("sdmc:/slaunch/cache/last_launch.txt", "w")) {
        fprintf(fp, "time=%lld\nid=%016llX\nnro=%s\n", (long long)time(nullptr),
                (unsigned long long)program_id, nro ? nro : "");
        fclose(fp);
    }
}

// The menu's slot has to be free before the daemon can use it, so a separate
// process quits here. Inside the loader the menu stays resident: it only lets go
// of what the next thing on screen needs (USB, the speakers), and the loader
// stops calling loop() until the menu is back.
#ifdef SL_QEXT
static bool g_Suspended = false;
static bool g_GameUp = false;   // what it went to is a game, not an applet
static void HandOff(u64 game = 0, bool donor = false) {
    if (g_Suspended) return;
    g_Suspended = true;
    g_GameUp = game != 0 || donor;
    // Its threads would run on the game's cores: all of it stops, except the
    // gateway when a game's Rich Presence has to stay up.
    if (g_UI) g_UI->DiscordSuspend(game);
    menu::usb::MtpStop();
    appletSetAutoSleepDisabled(false);
    // Close the audio device, not just pause it: a game that starts with the
    // menu's audio renderer still open can take the audio service down (fatal
    // 2162-0002, issue #38). A launch has already closed it, before it asked.
    menu::audio::SuspendOutput();
}
// In-process a reboot, shutdown or payload request only comes back if it
// failed, after closing the game: the menu stays up and says why.
static void PowerReturned(bool &has_suspended, u64 &suspended_id) {
    suspended_id  = qext_suspended_title();
    has_suspended = suspended_id != 0;
    if (!has_suspended) g_UI->ClearSuspendedApp();
    g_UI->ShowPendingError();
}
#else
static void HandOff(u64 = 0, bool = false) { g_Running = false; }
static void PowerReturned(bool &, u64 &) { HandOff(); }
#endif

static void DispatchAction(Menu::Action action, u64 launch_id,
                           bool &has_suspended, u64 &suspended_id) {
    switch (action) {
        case Menu::Action::LaunchApp:
            // Vista's icon starts into whichever Vita game is put in place for it.
            // One of those is never a resume: the menu asks for that by name.
            if (!menu::hb::vista::Prepare(launch_id, g_UI->VitaGame())) {
                g_UI->SetStatus("Could not write to the SD card");
                break;
            }
            RecordLaunch(launch_id, nullptr);
            menu::audio::SuspendOutput();   // before the game can start (HandOff)
            if (has_suspended && launch_id == suspended_id && g_UI->VitaGame().empty())
                menu::smi::ResumeApp();
            else
                menu::smi::LaunchApp(launch_id);
            HandOff(launch_id);
            break;
        case Menu::Action::ResumeApp:
            RecordLaunch(suspended_id, nullptr);
            menu::audio::SuspendOutput();
            menu::smi::ResumeApp();
            HandOff(suspended_id);
            break;
        case Menu::Action::TerminateApp:
            // Just closes the running game; the menu stays up.
            menu::smi::TerminateApp();
            has_suspended = false; suspended_id = 0;
            g_UI->ClearSuspendedApp();
            break;
        case Menu::Action::OpenAlbum:
            RecordLaunch(kAlbumSlotProgramId, nullptr);   // the real Album, in the same slot
            menu::smi::OpenAlbum();
            HandOff();
            break;
        case Menu::Action::OpenUserPage:     menu::smi::OpenUserPage();     HandOff(); break;
        case Menu::Action::OpenNetConnect:   menu::smi::OpenNetConnect();   HandOff(); break;
        // The account picker, then the menu starts again as whoever was picked.
        case Menu::Action::SwitchUser: sl::smi::SendMenuCommand(sl::smi::SystemMessage::SwitchUser); break;
        case Menu::Action::OpenMiiEdit:      menu::smi::OpenMiiEdit();      HandOff(); break;
        case Menu::Action::OpenWebBrowser:   menu::smi::OpenWebBrowser();   HandOff(); break;
        case Menu::Action::OpenControllers:  menu::smi::OpenControllers();  HandOff(); break;
        case Menu::Action::OpenHomebrewMenu:
            RecordLaunch(kAlbumSlotProgramId, "Homebrew menu");
            menu::smi::OpenHomebrewMenu();
            HandOff();
            break;
        case Menu::Action::LaunchHomebrew:
            RecordLaunch(kAlbumSlotProgramId, g_UI->HomebrewPath().c_str());
            menu::smi::OpenHomebrew(g_UI->HomebrewPath().c_str(),
                                    g_UI->HomebrewArgv().c_str());
            HandOff();
            break;
        case Menu::Action::LaunchHomebrewApp:
            RecordLaunch(g_UI->HomebrewDonor(), g_UI->HomebrewPath().c_str());
            menu::smi::LaunchHomebrewApp(g_UI->HomebrewDonor(), g_UI->HomebrewPath().c_str(),
                                         g_UI->HomebrewArgv().c_str());
            HandOff(0, true);
            break;
        // Sleep is instant and the menu is still there when the console wakes.
        // The other three tear the system down, so - like a game launch - the menu
        // sends the request and quits, leaving the daemon to carry it out.
        case Menu::Action::PowerSleep:
#ifdef SL_QEXT
            OnSleepRequested();   // nothing presents under a sleeping vi (issue #13)
#endif
            menu::smi::PowerSleep();
            break;
        case Menu::Action::PowerReboot:      menu::smi::PowerReboot();      PowerReturned(has_suspended, suspended_id); break;
        case Menu::Action::PowerShutdown:    menu::smi::PowerShutdown();    PowerReturned(has_suspended, suspended_id); break;
        case Menu::Action::PowerPayload:
            menu::smi::RebootToPayload(g_UI->PayloadPath().c_str());
            PowerReturned(has_suspended, suspended_id);
            break;
        case Menu::Action::FinishSetup:
            MarkSetupDone();
            g_UI->SetStatus("Setup complete. Welcome!");
            break;
        case Menu::Action::Quit: g_Running = false; break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// One run of the menu, from the first frame to the last. A separate applet
// process holds this for its lifetime; the loader calls the three steps below
// from its own main loop, so none of it can live on a stack.
struct MenuRun {
    menu::gfx::Gfx gfx;
    SDL_Joystick *joy = nullptr;
    Menu *ui = nullptr;
    bool has_suspended = false;
    u64  suspended_id = 0;
    int  crashes = 0;
    AppletHookCookie sleep_hook = {};
    int held_v = 0, held_h = 0;     // current held direction (-1/0/+1)
    u64 next_v = 0, next_h = 0;     // tick of the next repeat
    u64 start_v = 0, start_h = 0;   // tick the hold began (for accel)
    u64 next_verify = 0;            // periodic app-list re-verify
    bool first_frame_logged = false;
    bool aa_confirmed = false;
    u64  next_usb_check = 0;
    bool usb_connected = false;
};
static MenuRun *g_Run = nullptr;

static bool MenuBoot() {
    MemGuardArm();
    MenuRun &r = *(g_Run = new MenuRun);

    // sSystem hands us the selected user + suspended-app state at launch.
    smi::SystemStatus status = {};
#ifdef SL_QEXT
    // Nobody hands this over in-process: the loader knows both already.
    // The account picked last (Switch account), else the console's last one.
    status.selected_user = menu::qext::SelectedUser();
    if (!accountUidIsValid(&status.selected_user)) accountGetLastOpenedUser(&status.selected_user);
    status.suspended_app_id  = qext_suspended_title();
    status.has_suspended_app = status.suspended_app_id != 0;
#else
    {
        // The daemon pushes a LibAppletArgs common-args storage (0x20 bytes)
        // FIRST, then our SystemStatus. Pop a couple of InData storages and read
        // whichever one matches SystemStatus by size (the common-args blob is a
        // different size), so we don't mistake the args header for the status
        // (that left the whole status zeroed -> no user, no suspended highlight).
        for (int i = 0; i < 3; i++) {
            AppletStorage st;
            if (R_FAILED(appletPopInData(&st))) break;
            s64 sz = 0;
            appletStorageGetSize(&st, &sz);
            if (sz == (s64)sizeof(status))
                appletStorageRead(&st, 0, &status, sizeof(status));
            appletStorageClose(&st);
        }
    }
#endif

    BootLog("applet: main enter (status user_valid=%d suspended=%d id=%016llX)",
            (int)accountUidIsValid(&status.selected_user), (int)status.has_suspended_app,
            (unsigned long long)status.suspended_app_id);

    menu::ui::g_sd_ok = true; // applet NPDM grants SD access

    // Everything below this line reads settings, so the account has to be
    // chosen first. The daemon normally hands one over; when it cannot (no
    // account was selected, or an older daemon), fall back to the first one on
    // the console rather than to a console-wide file - Menu::Init resolves it
    // the same way, so the nickname on the top bar and the settings underneath
    // it always belong to the same person.
    {
        AccountUid uid = status.selected_user;
        if (!accountUidIsValid(&uid)) {
            s32 count = 0;
            AccountUid uids[ACC_USER_LIST_SIZE];
            if (R_SUCCEEDED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &count)) && count > 0)
                uid = uids[0];
        }
        status.selected_user = uid;
        menu::cfg::SetUser(uid);
        // Games are launched as whoever the daemon believes is selected. It
        // only ever learned that at boot, so a console whose boot-time pick
        // came back empty launched every game with no user - the game then
        // cannot mount its save and aborts (2002-1002, issue #6).
        if (accountUidIsValid(&uid)) menu::smi::SetUser(uid);
        // One-shot: an install from before per-account settings hands its
        // config to whoever boots the menu first. No-op afterwards.
        menu::cfg::MigrateLegacy();
        BootLog("applet: config dir %s", menu::cfg::Dir().c_str());
    }

    // Crashes in a row (Crash.cpp counts them). From kSafeModeCrashes on, this
    // run leaves out what has the most room to go wrong - anti-aliasing and
    // the Lua widgets - so a bad setting or widget cannot crash-loop the
    // console. Nothing is written to the settings: the next clean run is back
    // to normal.
    int &crashes = r.crashes;
    if (FILE *cf = fopen(menu::dbg::kCrashCountPath, "r")) {
        if (fscanf(cf, "%d", &crashes) != 1) crashes = 0;
        fclose(cf);
    }
    const bool safe_mode = crashes >= menu::dbg::kSafeModeCrashes;
    if (crashes) BootLog("applet: %d crash(es) in a row before this run%s", crashes,
                         safe_mode ? " - safe mode" : "");

    menu::gfx::Gfx &gfx = r.gfx;
    // Read straight from the config rather than through Menu: the renderer has
    // to be built with this already decided, and Menu is not constructed until
    // after Gfx is up.
    //
    // Guarded by a marker file, because this setting changes how the renderer
    // itself is built and a renderer that comes up wrong takes the whole menu
    // with it - and the menu is the only way to turn the setting back off. The
    // marker is dropped before the attempt and removed once a frame has
    // actually reached the screen; finding one still there means the last run
    // never got that far, so the setting disarms itself rather than leaving a
    // console that can only be recovered by editing the SD card on a PC.
    {
        bool want_aa = false;
        FILE *fp = fopen(menu::cfg::Path("settings.txt").c_str(), "r");
        if (fp) {
            char line[128];
            while (fgets(line, sizeof(line), fp)) {
                int v = 0;
                if (sscanf(line, "antialias=%d", &v) == 1) { want_aa = (v != 0); break; }
            }
            fclose(fp);
        }
        if (want_aa) {
            struct stat st;
            if (stat(AaMarker, &st) == 0) {
                BootLog("applet: anti-aliasing disarmed (last run drew no frame)");
                want_aa = false;
                remove(AaMarker);
                DisableAntialiasSetting();
            } else {
                mkdir("sdmc:/slaunch/config", 0777);
                if (FILE *m = fopen(AaMarker, "w")) { fputs("1\n", m); fclose(m); }
            }
        }
        gfx.SetAntialias(want_aa && !safe_mode);
    }
    if (!gfx.Init()) {
        BootLog("applet: gfx.Init FAILED: %s", SDL_GetError());
        return false; // sSystem will relaunch us
    }
    BootLog("applet: gfx.Init OK, entering loop");
    menu::dbg::StartProfiler();

    // SDL3 opens by instance ID, not by index: the first pad SDL knows of.
    SDL_Joystick *&joy = r.joy;
    if (SDL_JoystickID *ids = SDL_GetJoysticks(nullptr)) {
        if (ids[0]) joy = SDL_OpenJoystick(ids[0]);
        SDL_free(ids);
    }

    // Re-arm the touchscreen after SDL_Init (which reconfigures HID for its own
    // pad handling and can leave the touch screen unconfigured for our reads).
    hidInitializeTouchScreen();

    // On the heap so MenuShutdown can destroy it (which frees icon/widget
    // textures) while the SDL renderer is still alive, before gfx.Exit().
    Menu &ui = *(r.ui = new Menu);
    g_UI = &ui;
    ui.SetSafeMode(safe_mode);
    ui.Init(&gfx, status.selected_user, status.suspended_app_id, IsFirstRun());
    BootLog("applet: ui.Init done");
    if (safe_mode)
        ui.SetStatus(menu::ui::T("The menu crashed and restarted: widgets and anti-aliasing are off until it runs cleanly"));

    // Instant: show last run's cached game list on the very first frame. The
    // background loader then just verifies the ids and only re-resolves if the
    // installed set actually changed. g_NeedAppReload (true) drives that check.
    {
        auto cached = LoadAppList();
        if (!cached.empty()) {
            g_CachedIds.clear();
            for (auto &a : cached) g_CachedIds.push_back(a.app_id);
            ui.SetApps(std::move(cached));
        } else {
            ui.SetLoading(true);
        }
    }
    BootLog("applet: cached app list in");

    r.has_suspended = status.has_suspended_app;
    r.suspended_id  = status.suspended_app_id;
    if (r.has_suspended) ui.SetSuspendedApp(r.suspended_id);

#ifndef SL_QEXT
    appletHook(&r.sleep_hook, OnAppletHook, nullptr);
#endif

    g_NeedAppReload = true;
    r.next_verify = armGetSystemTick();
    return true;
}

// One frame: input, then draw. Returns early while asleep.
static void MenuFrame() {
    MenuRun &r = *g_Run;
    Menu &ui = *r.ui;
    if (g_MemLow.exchange(false)) {
        BootLog("mem: out of memory, reserve spent, malloc heap %u MB; trimming", (unsigned)mallinfo().uordblks >> 20);
        ui.MemoryLow();
    } else if (!g_MemReserve.load()) {
        MemGuardArm();   // the trim has had its frames to land
    }
    SDL_Joystick *joy = r.joy;
    bool &has_suspended = r.has_suspended;
    u64  &suspended_id  = r.suspended_id;
    int  &crashes       = r.crashes;
    int &held_v = r.held_v, &held_h = r.held_h;
    u64 &next_v = r.next_v, &next_h = r.next_h;
    u64 &start_v = r.start_v, &start_h = r.start_h;
    u64 &g_NextVerify = r.next_verify;
    bool &first_frame_logged = r.first_frame_logged;
    bool &aa_confirmed = r.aa_confirmed;
    u64  &next_usb_check = r.next_usb_check;
    bool &usb_connected = r.usb_connected;
    constexpr int Deadzone = 20000;

    auto run = [&](Menu::Action act, u64 launch_id) {
        if (act != Menu::Action::None)
            DispatchAction(act, launch_id, has_suspended, suspended_id);
    };

    // Directional auto-repeat: a held dpad/stick keeps scrolling after a short
    // initial delay, and accelerates the longer it is held. Action buttons stay
    // discrete (event-driven).
    const u64 freq        = armGetSystemTickFreq();
    const u64 RepeatDelay = (360 * freq) / 1000; // before the first repeat
    auto ms = [&](u64 m) { return (m * freq) / 1000; };

    {
#ifdef SL_QEXT
        // The loader signals install/uninstall/card changes. First load waits for
        // the first frame, so the cached list is what greets the user.
        if (qext_titles_changed()) g_NeedAppReload = true;
        if (g_NeedAppReload && first_frame_logged) {
            g_NeedAppReload = false;
            qext_refresh_titles();
            auto entries = LoadAppEntries();
            std::vector<u64> ids;
            for (auto &e : entries) ids.push_back(e.app_id);
            if (ids != g_CachedIds) {
                g_CachedIds = std::move(ids);
                SaveAppList(entries);
                ui.SetApps(std::move(entries));
            }
            ui.SetLoading(false);
        }
#else
        // Re-verify the installed set every ~2s: the daemon doesn't push gamecard
        // events, so poll instead. The check is cheap (one NS list + id compare)
        // and only does real work when something actually changed (card in/out,
        // install, uninstall).
        if (!g_LoadRunning && armGetSystemTick() >= g_NextVerify) {
            g_NeedAppReload = true;
            g_NextVerify = armGetSystemTick() + armGetSystemTickFreq() * 2;
        }
        // Load the app list on a worker thread so the menu draws immediately
        // (with a "Loading" screen) instead of hanging until it's done.
        if (g_NeedAppReload && !g_LoadRunning) {
            g_NeedAppReload = false;
            g_LoadDone.store(false, std::memory_order_relaxed);
            g_LoadNoChange.store(false, std::memory_order_relaxed);
            mutexLock(&g_LoadMutex);
            g_LoadResult.clear();
            mutexUnlock(&g_LoadMutex);
            if (R_SUCCEEDED(threadCreate(&g_LoadThread, LoadAppsTrampoline, nullptr,
                                         nullptr, 0x10000, 0x3B, -2))) {
                threadStart(&g_LoadThread);
                g_LoadRunning = true;
            } else {
                ui.SetApps(LoadAppEntries());   // fallback: synchronous
            }
        }
        if (g_LoadRunning && g_LoadDone.load(std::memory_order_acquire)) {
            threadWaitForExit(&g_LoadThread);
            threadClose(&g_LoadThread);
            g_LoadRunning = false;
            if (!g_LoadNoChange.load(std::memory_order_acquire)) {
                mutexLock(&g_LoadMutex);
                g_CachedIds.clear();
                for (auto &a : g_LoadResult) g_CachedIds.push_back(a.app_id);
                ui.SetApps(std::move(g_LoadResult));
                mutexUnlock(&g_LoadMutex);
            }
            ui.SetLoading(false);
        }
#endif
#ifndef SL_QEXT
        menu::smi::MessageCallbacks cbs;
        cbs.on_sd_ejected       = OnSdEjected;
        cbs.on_app_list_changed = OnAppListChanged;
        cbs.on_sleep_requested  = OnSleepRequested;
        cbs.on_sleep_finished   = OnSleepFinished;
        menu::smi::PollMessages(cbs);
#endif

        // Action buttons via events (no repeat); directions are polled below.
        // SDL maps touch to mouse events; keep the button state across frames --
        // a still finger sends no motion, so otherwise a held touch reads as a
        // release each frame and a long-press never accumulates.
        static bool mouse_down = false; static int mouse_x = 0, mouse_y = 0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) { g_Running = false; continue; }
            if (ev.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN) {
                OnSleepFinished();   // a button press means we are awake
                Btn b = TranslateButton(ev.jbutton.button);
                // L + R + Minus toggles the developer overlay. Checked on the
                // Minus press with L and R polled as held state, so the combo
                // cannot be hit by mashing and Minus keeps its normal meaning
                // on its own.
                if (b == Btn::Minus && joy &&
                    SDL_GetJoystickButton(joy, JOY_L) && SDL_GetJoystickButton(joy, JOY_R)) {
                    ui.ToggleDebugOverlay();
                    continue;
                }
                if (b == Btn::None || b == Btn::Up || b == Btn::Down ||
                    b == Btn::Left || b == Btn::Right)
                    continue;
                u64 launch_id = 0;
                run(ui.OnButton(b, launch_id), launch_id);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                mouse_down = true;  mouse_x = ev.button.x; mouse_y = ev.button.y;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                mouse_down = false;
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                mouse_x = ev.motion.x; mouse_y = ev.motion.y;
            }
        }

        // Touch: prefer libnx HID, fall back to the mouse-mapped touch. Coords
        // are already in 1280x720 render space.
        {
            static bool was_touching = false;
            static int  last_tx = 0, last_ty = 0;
            HidTouchScreenState ts = {0};
            bool now_touch = false; int nx = 0, ny = 0;
            if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0) {
                now_touch = true; nx = (int)ts.touches[0].x; ny = (int)ts.touches[0].y;
            } else if (mouse_down) {
                now_touch = true; nx = mouse_x; ny = mouse_y;
            }

            u64 tlaunch = 0;
            if (now_touch) {
                last_tx = nx; last_ty = ny;
                run(ui.OnTouch(was_touching ? 1 : 0, nx, ny, tlaunch), tlaunch);
                was_touching = true;
            } else if (was_touching) {
                run(ui.OnTouch(2, last_tx, last_ty, tlaunch), tlaunch);
                was_touching = false;
            }
        }

        // HOME button: edge-detected the same way the touch block above
        // tracks was_touching, since hidGetHomeButtonStates hands back a
        // sampled *state* (held or not) rather than a press event - firing on
        // every sample the bit is set would repeat it for as long as the
        // button stays down, not once per press.
#ifndef SL_QEXT
        if (g_HomeAvailable) {
            static bool was_home_down = false;
            HidHomeButtonState hs = {0};
            const bool home_down = hidGetHomeButtonStates(&hs, 1) > 0 && (hs.buttons & 1) != 0;
            if (home_down && !was_home_down) {
                u64 hlaunch = 0;
                run(ui.OnHomeButton(hlaunch), hlaunch);
            }
            was_home_down = home_down;
        }
#endif

        // Poll the current directional state from dpad + hat + left stick.
        int dir_v = 0, dir_h = 0;
        if (joy) {
            Uint8  hat = SDL_GetJoystickHat(joy, 0);
            Sint16 ay  = SDL_GetJoystickAxis(joy, 1);
            Sint16 ax  = SDL_GetJoystickAxis(joy, 0);
            bool up    = (hat & SDL_HAT_UP)    || ay < -Deadzone || SDL_GetJoystickButton(joy, JOY_DUP);
            bool down  = (hat & SDL_HAT_DOWN)  || ay >  Deadzone || SDL_GetJoystickButton(joy, JOY_DDOWN);
            bool left  = (hat & SDL_HAT_LEFT)  || ax < -Deadzone || SDL_GetJoystickButton(joy, JOY_DLEFT);
            bool right = (hat & SDL_HAT_RIGHT) || ax >  Deadzone || SDL_GetJoystickButton(joy, JOY_DRIGHT);
            dir_v = up ? -1 : down ? 1 : 0;
            dir_h = left ? -1 : right ? 1 : 0;

            // Right stick, passed through as a continuous value rather than as
            // button events: coverflow uses it to look around and to spin the
            // selected box, both of which want to be analogue.
            const Sint16 rx = SDL_GetJoystickAxis(joy, 2);
            const Sint16 ry = SDL_GetJoystickAxis(joy, 3);
            auto norm = [](Sint16 v) {
                if (v > -Deadzone && v < Deadzone) return 0.0f;
                const float f = (float)v / 32767.0f;
                return (f < -1.0f) ? -1.0f : (f > 1.0f ? 1.0f : f);
            };
            ui.SetRightStick(norm(rx), norm(ry));
            // The right stick also moves the cursor, like the left, whenever
            // nothing else is steering (and the layout does not use it itself).
            if (dir_v == 0 && dir_h == 0 && ui.RightStickNavigates()) {
                dir_v = ry < -Deadzone ? -1 : ry > Deadzone ? 1 : 0;
                dir_h = rx < -Deadzone ? -1 : rx > Deadzone ? 1 : 0;
            }
            ui.SetTriggers(SDL_GetJoystickButton(joy, JOY_ZL) && SDL_GetJoystickButton(joy, JOY_ZR));
        }
        const u64 now = armGetSystemTick();
        auto step = [&](int dir, int &held, u64 &next, u64 &start, Btn neg, Btn pos) {
            if (dir == 0) { held = 0; return; }
            const bool fresh = (dir != held);
            bool fire = false;
            if (fresh) {
                fire = true; start = now; next = now + RepeatDelay;
            } else if (now >= next) {
                fire = true;
                // Accelerate: the repeat interval shrinks the longer it is held.
                const u64 held_ms = ((now - start) * 1000) / freq;
                const u64 iv = held_ms < 700 ? 90 : held_ms < 1500 ? 55 : 32;
                next = now + ms(iv);
            }
            held = dir;
            if (fire) {
                u64 launch_id = 0;
                ui.SetNavFresh(fresh);
                run(ui.OnButton(dir < 0 ? neg : pos, launch_id), launch_id);
            }
        };
        step(dir_v, held_v, next_v, start_v, Btn::Up,   Btn::Down);
        step(dir_h, held_h, next_h, start_h, Btn::Left, Btn::Right);
        if (g_Asleep) { svcSleepThread(16'666'666ULL); return; }
        ui.Render();
        // An action the menu held back to animate first (the Flow launch
        // bounce). Dispatched exactly like an OnButton result.
        {
            u64 pending_id = 0;
            run(ui.TakePendingAction(pending_id), pending_id);
        }
        if (!first_frame_logged) {
            first_frame_logged = true;
            BootLog("applet: first frame drawn");
            sl::smi::SendMenuCommand(sl::smi::SystemMessage::MenuReady);
            if (ui.UsbTransfer())    // USB file transfer, for as long as the menu is up
                menu::usb::MtpStart();
        }
        // A computer plugged in: say so once, and keep the console awake while
        // it stays connected so a long copy is not cut off by auto-sleep.
        if (armGetSystemTick() >= next_usb_check) {
            next_usb_check = armGetSystemTick() + armGetSystemTickFreq();
            const bool usb = menu::usb::MtpConnected();
            if (usb != usb_connected) {
                usb_connected = usb;
                appletSetAutoSleepDisabled(usb);
                if (usb) ui.SetStatus(menu::ui::T("Connected to a computer: SD card open for file transfer"));
            }
        }
        // A frame has reached the screen, so whatever the renderer was built
        // with works. Clearing the marker is what lets anti-aliasing stay on
        // across runs; leaving it would disarm the setting every time.
        if (!aa_confirmed) { aa_confirmed = true; remove(AaMarker); }
        // A minute up is a run that did not crash: the count starts over.
        static const u64 start_tick = armGetSystemTick();
        if (crashes && armGetSystemTick() - start_tick > armGetSystemTickFreq() * 60) {
            remove(menu::dbg::kCrashCountPath);
            crashes = 0;
        }
        // First frame is up; now do the heavier init (widgets) off the hot path.
        ui.InitDeferred();
    }
}

static void MenuShutdown() {
    if (!g_Run) return;
    MenuRun &r = *g_Run;
    // Let go of USB before handing off: whatever runs next (homebrew like DBI
    // or Goldleaf especially) may want it for itself.
#ifdef SL_QEXT
    if (g_LoadRunning) {   // the process stays up, so its thread has to be joined
        threadWaitForExit(&g_LoadThread);
        threadClose(&g_LoadThread);
        g_LoadRunning = false;
    }
#else
    appletUnhook(&r.sleep_hook);
#endif
    menu::usb::MtpStop();
    if (r.usb_connected) appletSetAutoSleepDisabled(false);
    delete r.ui;           // before gfx.Exit(), so its textures free cleanly
    g_UI = nullptr;

    if (r.joy) SDL_CloseJoystick(r.joy);
    r.gfx.Exit();
    delete g_Run;
    g_Run = nullptr;
}

#ifdef SL_QEXT
static void GrowHeap() {
    // Library applets share this pool. On hardware the framework's 384 MB cap
    // starved player select (os::OutOfMemory) and its 96 MB floor ran the menu
    // itself out while scrolling (DkResult_OutOfMemory). No size is known to be
    // right on every firmware, so the file can override it (MB; a second number,
    // the old small-heap size, is ignored). The loader keeps blocks under 64 KB
    // in a 48 MB heap of their own and the rest in an arena that grows on demand
    // and shrinks back for applets (qext_heap_release; scripts/qext/loader.patch).
    unsigned heap_mb = 256;
    if (FILE *fp = fopen("sdmc:/slaunch/config/qext_heap_mb.txt", "r")) {
        fscanf(fp, "%u", &heap_mb);
        fclose(fp);
    }
    const int heap_rc = qext_heap_set_size(heap_mb);
    BootLog("qext: heap %u MB rc=0x%x", heap_mb, heap_rc);
}

extern "C" void __libnx_init_time(void);
extern "C" void qext_set_before_home(void (*hook)(void));

// The loader calls the hook below only for HOME over a running game, just before
// it brings the menu back with onOpen; this tells onOpen that was why.
static bool g_HomeFromGame = false;

// The game's last frame. For Metro's Guide it is written beside the path and renamed
// in, so it is never half there, while the menu keeps the flag file; the others get
// it in memory.
static std::atomic<bool> g_ShotLate{ false };   // HOME went on without it
static SDL_Surface *CaptureHomeFrame(bool guide) {
    constexpr size_t kMax = 0x80000;   // what the system's own capture uses
    u8 *buf = (u8 *)malloc(kMax);
    if (!buf) return nullptr;
    SDL_Surface *frame = nullptr;
    u64 size = 0;
    Result rc = capsscInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = capsscCaptureJpegScreenShot(&size, buf, kMax, ViLayerStack_Screenshot, 100'000'000);
        capsscExit();
    }
    if (g_ShotLate.load()) rc = MAKERESULT(Module_Libnx, LibnxError_Timeout);
    if (R_SUCCEEDED(rc) && size > 64 && size <= kMax && !guide) {
        // Whole, or libjpeg takes the menu down: it begins and ends as a JPEG does.
        bool whole = false;
        for (u64 i = size - 64; i + 1 < size; i++) whole = whole || (buf[i] == 0xFF && buf[i + 1] == 0xD9);
        if (whole && buf[0] == 0xFF && buf[1] == 0xD8) frame = IMG_Load_IO(SDL_IOFromConstMem(buf, size), true);
    } else if (R_SUCCEEDED(rc) && size > 0 && size <= kMax) {
        static constexpr const char *Tmp = "sdmc:/slaunch/cache/home_frame.tmp";
        if (FILE *fp = fopen(Tmp, "wb")) {
            bool ok = fwrite(buf, 1, size, fp) == size;
            ok = (fclose(fp) == 0) && ok;
            if (!ok || rename(Tmp, smi::HomeFramePath) != 0) remove(Tmp);
        }
    }
    free(buf);
    return frame;
}

// The system's capture has no say in whether HOME works: asked for on this thread, a
// call that did not come back would leave the game up and the button dead (issue #40).
// So another thread asks, and past the deadline HOME does without the picture.
static Thread g_ShotThread;
static bool g_ShotRunning = false, g_ShotGuide = false;
static SDL_Surface *g_ShotFrame = nullptr;
static bool HomeShotEnded(u64 wait_ns) {
    if (!g_ShotRunning) return true;
    if (R_FAILED(waitSingle(waiterForThread(&g_ShotThread), wait_ns))) return false;
    threadWaitForExit(&g_ShotThread);
    threadClose(&g_ShotThread);
    g_ShotRunning = false;
    return true;
}
static SDL_Surface *HomeFrame() {
    remove(smi::HomeFramePath);
    struct stat st;
    g_ShotGuide = stat(smi::HomeFrameFlag, &st) == 0;
    // Only where it will be shown, since it costs the HOME press its time.
    if (!g_ShotGuide && !(g_UI && g_UI->WantsHomeFrame())) return nullptr;
    if (!HomeShotEnded(0)) return nullptr;   // the last one is still out
    SDL_DestroySurface(g_ShotFrame);         // it came after all, too late
    g_ShotFrame = nullptr;
    g_ShotLate = false;
    if (R_FAILED(threadCreate(&g_ShotThread, [](void *) { g_ShotFrame = CaptureHomeFrame(g_ShotGuide); },
                              nullptr, nullptr, 0x20000, 0x2C, -2))) return nullptr;
    if (R_FAILED(threadStart(&g_ShotThread))) { threadClose(&g_ShotThread); return nullptr; }
    g_ShotRunning = true;
    if (!HomeShotEnded(400'000'000)) {
        g_ShotLate = true;
        BootLog("qext: the game's picture is late, HOME goes on without it");
        return nullptr;
    }
    SDL_Surface *frame = g_ShotFrame;
    g_ShotFrame = nullptr;
    return frame;
}
// The loader asks for the screen next and runs loop() from then on, but it is some
// frames, and a look through all the titles, until the screen is the menu's and
// onOpen comes. The menu has the picture up by then; drawing the home screen first
// made that flash, with the game over it again after.
static void OnBeforeHome() {
    const u64 t0 = armGetSystemTick();
    g_HomeFromGame = true;
    SDL_Surface *frame = HomeFrame();
    if (!g_Run) { SDL_DestroySurface(frame); return; }
    BootLog("qext: HOME over a game, its picture %s, %d ms", frame ? "taken" : "not taken",
            (int)((armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq()));
    g_UI->SetSuspendedApp(qext_suspended_title());
    g_UI->HomePressed(frame);
}

// The browser does not fit in the applet pool next to the menu, and the album,
// profile, Mii edit and applet homebrew get the same room, so for these the menu goes away completely and starts
// again from nothing when they end.
static bool g_Unloaded = false;
static void UnloadForApplet() {
    MenuShutdown();
    socketExit();          // buffers; onBoot's counterpart is in the reload below
    plExit();
    g_Suspended = false;
    g_Unloaded = true;
    // The loader's caches were last allocated above the running menu, where they
    // would pin the heap. Refreshing them now puts them in the space just freed.
    qext_refresh_titles();
    qext_album_refresh();
    const unsigned left = qext_heap_release();
    BootLog("qext: unloaded for an applet, heap %u MB", left);
    menu::qext::StartUnloadedApplet(left);
}

// qlaunch-ext's menu interface. The loader is the HOME Menu process and owns the
// applet messages; it calls these from its main loop, and stops calling loop()
// while a game or an applet has the screen.
extern "C" {

int onBoot(NWindow *win) {
    g_BootTick0 = armGetSystemTick();
    __libnx_init_time();   // the loader does not, and time() is 0 until it runs
    qext_set_before_home(OnBeforeHome);
    menu::qext::CleanUpLeftovers();
    // Services the loader does not open for itself. All refcounted.
    plInitialize(PlServiceType_User);
    socketInitializeDefault();
    hidInitializeTouchScreen();
    menu::gfx::Gfx::SetNWindow(win);
    GrowHeap();
    return MenuBoot() ? 0 : -1;
}

int loop(void) {
    // Back from an applet that needed the memory: same as a fresh start.
    if (g_Unloaded) {
        g_Unloaded = false;
        plInitialize(PlServiceType_User);
        socketInitializeDefault();
        GrowHeap();
        if (!MenuBoot()) return -1;
    }
    // Being called at all means the menu is what is on screen. Taking back what
    // HandOff gave up here (not only in onOpen) also covers a launch that failed.
    // Not before onOpen after HOME: the game may still have the audio, and opening
    // it takes long enough to hold up the first picture.
    if (g_Suspended && !g_HomeFromGame) {
        g_Suspended = false;
        g_UI->DiscordResume();
        if (g_UI->UsbTransfer()) menu::usb::MtpStart();
        if (!menu::audio::ResumeOutput()) BootLog("audio: device did not open again: %s", SDL_GetError());
    }
    MenuFrame();
    if (menu::qext::WantsUnload()) {
        UnloadForApplet();
        return 0;
    }
    // sLaunch Control's request (see MenuRestartRequestPath). sSystem watches for it
    // from outside the menu; here this is the only code that runs, so a menu frozen
    // inside MenuFrame never gets this far.
    static u64 next_request_check = 0;
    bool external_restart = false;
    if (armGetSystemTick() >= next_request_check) {
        next_request_check = armGetSystemTick() + armGetSystemTickFreq();
        struct stat st;
        external_restart = stat(smi::MenuRestartRequestPath, &st) == 0 &&
                           remove(smi::MenuRestartRequestPath) == 0;
        if (external_restart) BootLog("qext: external restart request");
    }
    if (!g_Running || menu::qext::TakeRestart() || external_restart) {
        MenuShutdown();
        g_Running = true;
        if (!MenuBoot()) return -1;
    }
    return 0;
}
void onShutdown(void) {
    HomeShotEnded(2'000'000'000);   // its code goes with the menu's
    MenuShutdown();
    qext_set_before_home(nullptr);
    if (!g_Unloaded) {     // otherwise already closed
        socketExit();
        plExit();
    }
}

void onReload(void) { g_NeedAppReload = true; }

// Our loader patch calls this as the console starts to sleep; onOpen ends it.
void onPowerButton(void) { OnSleepRequested(); }

// Back from a game, an applet or sleep.
void onOpen(void) {
    const bool home = g_HomeFromGame;   // taken whatever happens next, so it never goes stale
    g_HomeFromGame = false;
    const bool game_up = g_GameUp;
    g_GameUp = false;
    OnSleepFinished();   // the loader has just refreshed its titles; MenuFrame sees any change
    // Asked for while a game had the screen: sSystem ignores that case too, and
    // restarting the moment the user comes back would be a surprise.
    remove(smi::MenuRestartRequestPath);
    menu::qext::OnBackInMenu();   // also when unloaded: the loop then reloads the menu
    if (!g_Run) return;
    g_Run->suspended_id  = qext_suspended_title();
    g_Run->has_suspended = g_Run->suspended_id != 0;
    if (g_Run->has_suspended) g_UI->SetSuspendedApp(g_Run->suspended_id);
    else {
        g_UI->ClearSuspendedApp();
        g_UI->RefreshVita();   // it may have been Vista, installing something
    }
    g_UI->ShowPendingError();
    // Neither goes over an error it showed.
    if (home) g_UI->OnHomeOpen();
    if (game_up && !g_Run->has_suspended) g_UI->OnGameEnded();
}

// Our loader patch calls this after onOpen when the console wakes. inGame: a
// game had the screen when it slept; it goes back to it once unlocked, or
// straight away with the lock screen off.
void onWake(int inGame) {
    if (!g_Run) return;
    if (g_UI->Lock(inGame != 0) || !inGame || !g_Run->has_suspended) return;
    DispatchAction(Menu::Action::ResumeApp, 0, g_Run->has_suspended, g_Run->suspended_id);
}

void onHomeButton(void) {
    if (!g_Run) return;
    u64 id = 0;
    const Menu::Action a = g_UI->OnHomeButton(id);
    if (a != Menu::Action::None)
        DispatchAction(a, id, g_Run->has_suspended, g_Run->suspended_id);
}

} // extern "C"
#else
int main() {
    if (!MenuBoot()) return 0;
    while (g_Running && appletMainLoop()) MenuFrame();
    MenuShutdown();
    return 0;
}
#endif
