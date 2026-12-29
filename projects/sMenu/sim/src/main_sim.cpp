// Desktop host for the sLaunch menu.
//
// This is the simulator's equivalent of sMenu/source/main.cpp: it owns the
// event loop, feeds the menu its input and its app list, and does nothing else.
// The menu itself is the real one - sim/ compiles the shipping Menu.cpp against
// the libnx shim in sim/include/switch.h.
//
// What it deliberately does NOT do is act on the actions the menu returns.
// Launching a game, opening a system applet or rebooting are all requests to a
// daemon that does not exist here, so they are logged and the menu carries on.
// That is the honest simulation: you can see every screen and every transition,
// and nothing pretends to have launched.

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <switch.h>

#include <sl/menu/gfx/Gfx.hpp>
#include <sl/menu/ui/Menu.hpp>
#include <sl/smi/Protocol.hpp>

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// switch_stub.cpp: the clock, stopped and moved by hand.
void SimClockStop();
void SimClockStep(unsigned ms);
void SimClockRun();

using sl::menu::ui::Menu;
using sl::menu::ui::Btn;
using sl::menu::ui::AppEntry;

namespace {

    constexpr const char *kAppListCache = "sdmc:/slaunch/cache/applist.txt";

    // The same file sMenu writes on the console, read back verbatim. This is
    // what makes the simulator show YOUR library: sync-sd.sh copies the cache
    // off the card and the menu then behaves as it does on hardware, down to
    // which titles are gamecards and which want updates.
    std::vector<AppEntry> LoadAppList() {
        std::vector<AppEntry> e;
        FILE *fp = fopen(kAppListCache, "r");
        if (!fp) return e;
        char line[320];
        while (fgets(line, sizeof(line), fp)) {
            line[strcspn(line, "\r\n")] = '\0';
            char *t1 = strchr(line,   '\t'); if (!t1) continue; *t1 = '\0';
            char *t2 = strchr(t1 + 1, '\t'); if (!t2) continue; *t2 = '\0';
            char *t3 = strchr(t2 + 1, '\t'); if (!t3) continue; *t3 = '\0';
            const u64 id = strtoull(line, nullptr, 16);
            if (id) e.push_back({ id, std::string(t3 + 1),
                                  atoi(t1 + 1) != 0, atoi(t2 + 1) != 0 });
        }
        fclose(fp);
        return e;
    }

    const char *ActionName(Menu::Action a) {
        switch (a) {
            case Menu::Action::LaunchApp:        return "LaunchApp";
            case Menu::Action::ResumeApp:        return "ResumeApp";
            case Menu::Action::TerminateApp:     return "TerminateApp";
            case Menu::Action::OpenAlbum:        return "OpenAlbum";
            case Menu::Action::OpenUserPage:     return "OpenUserPage";
            case Menu::Action::OpenNetConnect:   return "OpenNetConnect";
            case Menu::Action::OpenMiiEdit:      return "OpenMiiEdit";
            case Menu::Action::OpenWebBrowser:   return "OpenWebBrowser";
            case Menu::Action::OpenControllers:  return "OpenControllers";
            case Menu::Action::OpenHomebrewMenu: return "OpenHomebrewMenu";
            case Menu::Action::PowerSleep:       return "PowerSleep";
            case Menu::Action::PowerReboot:      return "PowerReboot";
            case Menu::Action::PowerShutdown:    return "PowerShutdown";
            case Menu::Action::PowerPayload:     return "PowerPayload";
            case Menu::Action::LaunchHomebrew:   return "LaunchHomebrew";
            case Menu::Action::LaunchHomebrewApp:return "LaunchHomebrewApp";
            case Menu::Action::FinishSetup:      return "FinishSetup";
            case Menu::Action::Quit:             return "Quit";
            default:                             return "None";
        }
    }

    // Keyboard mapping. Chosen so the whole menu is reachable one-handed:
    // arrows/WASD move, Z/Enter is A, X/Backspace is B.
    Btn KeyToBtn(SDL_Keycode k) {
        switch (k) {
            case SDLK_UP:    case SDLK_W: return Btn::Up;
            case SDLK_DOWN:  case SDLK_S: return Btn::Down;
            case SDLK_LEFT:  case SDLK_A: return Btn::Left;
            case SDLK_RIGHT: case SDLK_D: return Btn::Right;
            case SDLK_Z: case SDLK_RETURN:    return Btn::A;
            case SDLK_X: case SDLK_BACKSPACE: return Btn::B;
            case SDLK_C: return Btn::X;
            case SDLK_V: return Btn::Y;
            case SDLK_Q: return Btn::L;
            case SDLK_E: return Btn::R;
            case SDLK_1: return Btn::Minus;
            case SDLK_2: return Btn::Plus;
            default:     return Btn::None;
        }
    }

    // Read the full render target back and write a PNG. The target is
    // 1280*ss x 720*ss, so this is a genuinely high-resolution capture rather
    // than an upscaled 720p one.
    void Screenshot(SDL_Renderer *r, int ss) {
        SDL_Surface *shot = SDL_RenderReadPixels(r, nullptr);
        if (!shot) {
            fprintf(stderr, "[sim] SDL_RenderReadPixels: %s\n", SDL_GetError());
            return;
        }
        const int w = shot->w, h = shot->h;
        mkdir("shots", 0777);
        char path[128];
        for (int i = 1; i < 10000; i++) {
            snprintf(path, sizeof(path), "shots/slaunch-%04d.png", i);
            struct stat st;
            if (stat(path, &st) != 0) break;
        }
        if (IMG_SavePNG(shot, path))
            printf("[sim] wrote %s (%dx%d, %dx supersample)\n", path, w, h, ss);
        else
            fprintf(stderr, "[sim] IMG_SavePNG: %s\n", SDL_GetError());
        SDL_DestroySurface(shot);
    }

    void Usage(const char *argv0) {
        printf("usage: %s [options]\n"
               "  --scale N        supersample factor 1-4 (default 2)\n"
               "  --font PATH      TTF to use as the console shared font\n"
               "  --user NAME      nickname shown in the header\n"
               "  --battery N      battery percent\n"
               "  --charging       show the charging indicator\n"
               "  --offline        report no network connection\n"
               "  --oobe           start in the setup wizard\n"
               "  --suspended ID   mark a title as the running game (hex app id)\n"
               "  --help\n", argv0);
    }

}   // namespace

int main(int argc, char **argv) {
    int  scale      = 2;
    bool oobe       = false;
    bool charging   = false;
    bool offline    = false;
    int  battery    = 78;
    u64  suspended  = 0;
    bool shot_mode  = false;
    bool want_shot  = false;
    int  settle     = -1;          // -1 = derive it, see below
    const char *nav = nullptr;
    const char *font = nullptr;
    const char *user = "Simulator";
    const char *sd   = nullptr;
    bool frametimes  = false;

    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&](const char *def) { return (i + 1 < argc) ? argv[++i] : def; };
        if      (a == "--scale")     scale     = atoi(next("2"));
        else if (a == "--font")      font      = next(nullptr);
        else if (a == "--user")      user      = next("Simulator");
        else if (a == "--battery")   battery   = atoi(next("78"));
        else if (a == "--suspended") suspended = strtoull(next("0"), nullptr, 16);
        else if (a == "--charging")  charging  = true;
        else if (a == "--offline")   offline   = true;
        else if (a == "--oobe")      oobe      = true;
        else if (a == "--shot")      shot_mode = true;
        else if (a == "--settle")    settle     = atoi(next("0"));
        else if (a == "--nav")       nav        = next("");
        else if (a == "--sd")        sd         = next(nullptr);
        else if (a == "--frametimes") frametimes = true;
        else if (a == "--help")      { Usage(argv[0]); return 0; }
        else { fprintf(stderr, "[sim] unknown option: %s\n", a.c_str()); Usage(argv[0]); return 1; }
    }

    // The welcome screen holds the first few seconds and swallows input, so
    // scripted presses start after it and the capture waits for them to finish.
    // Deriving this rather than making the caller guess is the difference
    // between --nav working first time and silently capturing the wrong screen.
    // All of this is in milliseconds, not frames.
    //
    // The welcome screen dismisses itself on a timer and swallows input until
    // it does, so scripted presses have to start after it. Counting frames
    // instead looked right under WSLg and then desynced on Windows, where the
    // frame rate differs - the presses were eaten by a welcome screen that was
    // still up, and the capture landed on the wrong screen entirely.
    constexpr u64 kNavStartMs = 5000;   // welcome screen, plus margin
    constexpr u64 kNavEveryMs = 220;    // long enough for a slide to settle
    const int nav_len = nav ? (int)strlen(nav) : 0;
    if (settle < 0)
        settle = (int)(kNavStartMs + (u64)nav_len * kNavEveryMs + 800);

    // WSL usually has no ALSA device, and SDL_mixer prints a wall of errors
    // before failing. The menu already copes with the mixer not opening, so the
    // only thing lost is the noise. An explicit SDL_AUDIO_DRIVER still wins
    // (the environment overrides a default-priority hint).
    // Windows has working audio, so there the menu's music and sound effects
    // play as they do on the console.
#ifndef _WIN32
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_DEFAULT);
#endif

#ifdef _WIN32
    // Winsock needs starting before any socket call, which libnx does not.
    // Without it the chat widget's socket() fails outright instead of failing
    // to connect, which is a different bug to be looking at.
    { WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa); }
#endif

    // Simulated console state, before anything reads it.
    if (font) simsw::SetFontPath(font);
    simsw::SetNickname(user);
    simsw::SetBattery(battery, charging);
    if (offline) simsw::SetNetwork(false, false, 0, "", "");

    // Work from the simulated card root rather than from the source tree.
    //
    // Every path in the menu begins with "sdmc:/", and Linux is perfectly happy
    // to have a directory actually called that - so changing into a root which
    // contains one makes every one of those paths resolve, with no path
    // rewriting anywhere in the menu.
    //
    // Keeping that root outside the repo matters twice over: a colon is not a
    // legal character in a Windows filename, so an in-tree copy is a hazard for
    // anything on the Windows side that walks the checkout, and a card's worth
    // of icons and box art is far quicker to read from the Linux filesystem
    // than across the Windows interop mount.
    {
#ifdef _WIN32
        // On Windows the card sits next to the executable as a plain "sdmc"
        // folder - no colon, because Windows will not allow one in a name, so
        // the paths are rewritten on the way into the C library instead (see
        // include/sim_win_compat.h).
        const std::string root = sd ? std::string(sd) : std::string(".");
        const char *card = "sdmc";
#else
        // On Linux the directory really is called "sdmc:" and every path in the
        // menu resolves against it with no rewriting at all.
        const char *home = getenv("HOME");
        const std::string root = sd ? std::string(sd)
                                    : std::string(home ? home : ".") + "/.slaunch-sim";
        const char *card = "sdmc:";
#endif
        if (chdir(root.c_str()) != 0) {
            fprintf(stderr, "[sim] cannot enter %s\n"
                            "      Run sim/sync-sd.sh to build it.\n", root.c_str());
            return 1;
        }
        struct stat st;
        if (stat(card, &st) != 0) {
            fprintf(stderr, "[sim] %s has no '%s' directory.\n"
                            "      Run sim/sync-sd.sh to populate it.\n",
                    root.c_str(), card);
            return 1;
        }
#ifdef _WIN32
        SimWinSetRoot(card);
#endif
        printf("[sim] card: %s/%s\n", root.c_str(), card);
    }

    // Same as the console: pick the account before anything reads a setting,
    // so the sim exercises the per-account paths rather than a special case.
    AccountUid uid{};
    accountListAllUsers(&uid, 1, nullptr);
    sl::menu::cfg::SetUser(uid);
    sl::menu::cfg::MigrateLegacy();
    printf("[sim] config: %s\n", sl::menu::cfg::Dir().c_str());

    static const char *kAaMarker = "sdmc:/slaunch/config/aa_pending";
    bool aa_confirmed = false;
    sl::menu::gfx::Gfx gfx;
    gfx.SetSupersample(scale);

    // Same start-up the console does, so the marker guard is exercised here
    // rather than only on hardware. At --scale 1 the anti-aliasing setting is
    // read from the card and armed exactly as main.cpp arms it; the marker is
    // cleared further down once a frame has been presented.
    if (scale == 1) {
        bool want_aa = false;
        if (FILE *fp = fopen(sl::menu::cfg::Path("settings.txt").c_str(), "r")) {
            char line[128];
            while (fgets(line, sizeof(line), fp)) {
                int v = 0;
                if (sscanf(line, "antialias=%d", &v) == 1) { want_aa = (v != 0); break; }
            }
            fclose(fp);
        }
        if (want_aa) {
            struct stat st;
            if (stat(kAaMarker, &st) == 0) {
                printf("[sim] anti-aliasing disarmed (last run drew no frame)\n");
                want_aa = false;
                remove(kAaMarker);
                // Same as the console: make the disarm stick.
                if (FILE *cf = fopen(sl::menu::cfg::Path("settings.txt").c_str(), "r")) {
                    std::string all; char ln[192];
                    while (fgets(ln, sizeof(ln), cf))
                        all += (strncmp(ln, "antialias=", 10) == 0) ? "antialias=0\n" : ln;
                    fclose(cf);
                    if ((cf = fopen(sl::menu::cfg::Path("settings.txt").c_str(), "w"))) {
                        fwrite(all.data(), 1, all.size(), cf); fclose(cf);
                    }
                }
            } else if (FILE *m = fopen(kAaMarker, "w")) {
                fputs("1\n", m);
                fclose(m);
            }
        }
        gfx.SetAntialias(want_aa);
        printf("[sim] anti-aliasing %s\n", want_aa ? "on" : "off");
    }
    gfx.SetWindowTitle("sLaunch simulator");
    if (!gfx.Init()) { fprintf(stderr, "[sim] gfx.Init failed\n"); return 1; }
    printf("[sim] font: %s\n", simsw::FontPath());
    printf("[sim] %dx%d output (%dx supersample). F12 = screenshot, F11 = OOBE, Esc = quit.\n",
           1280 * gfx.Supersample(), 720 * gfx.Supersample(), gfx.Supersample());

    // The menu is scoped so its destructor frees textures while the renderer is
    // still alive, exactly as main.cpp does on the console.
    {
        Menu ui;
        sl::menu::ui::g_sd_ok = true;

        ui.Init(&gfx, uid, suspended, oobe);
        if (suspended) ui.SetSuspendedApp(suspended);

        auto apps = LoadAppList();
        if (apps.empty()) {
            printf("[sim] %s is empty or missing - the menu will show no games.\n",
                   kAppListCache);
            ui.SetLoading(false);
        } else {
            printf("[sim] %zu titles from the transplanted card cache\n", apps.size());
            ui.SetApps(std::move(apps));
        }

        SDL_Joystick *joy = nullptr;   // SDL3 opens by instance ID: the first pad
        if (SDL_JoystickID *ids = SDL_GetJoysticks(nullptr)) {
            if (ids[0]) joy = SDL_OpenJoystick(ids[0]);
            SDL_free(ids);
        }

        // Auto-repeat, matching the console host: one initial delay then an
        // accelerating repeat, so held-direction behaviour is the same thing
        // being tested here as ships.
        const u64 freq        = armGetSystemTickFreq();
        const u64 RepeatDelay = (360 * freq) / 1000;
        auto ms = [&](u64 m) { return (m * freq) / 1000; };
        int held_v = 0, held_h = 0;
        u64 next_v = 0, next_h = 0, start_v = 0, start_h = 0;

        // By reference: the id is filled in by the call that gives the action, and a
        // PC compiler may read a plain argument before it makes that call.
        auto run = [&](Menu::Action a, const u64 &id) {
            if (a == Menu::Action::None) return;
            // Nothing here can launch anything; see the file header.
            printf("[sim] action: %s%s", ActionName(a), id ? " id=" : "");
            if (id) printf("%016llX", (unsigned long long)id);
            if (a == Menu::Action::LaunchApp && !ui.VitaGame().empty()) printf(" vita=%s", ui.VitaGame().c_str());
            printf("\n");
            if (a == Menu::Action::LaunchApp) sl::menu::hb::vista::Prepare(id, ui.VitaGame());
        };

        // Frame timing. The mean says almost nothing about how a menu feels;
        // the worst frame is the one you notice, so that is what is reported.
        u64 ft_prev = armGetSystemTick();
        u64 ft_max = 0, ft_total = 0, ft_count = 0, ft_over100 = 0;

        const char *video = SDL_GetCurrentVideoDriver();
        const bool no_vsync = video && !strcmp(video, "offscreen");
        bool running = true;
        // Scripted navigation, paced in wall-clock time so it behaves the same
        // whatever frame rate the host runs at. One press every kNavEveryMs so
        // the menu's own slide animations run between them, exactly as they
        // would under a human; firing them all at once would capture a menu
        // that never settled anywhere.
        const u64  t0    = armGetSystemTick();
        const u64  freq_ms = armGetSystemTickFreq() / 1000;
        size_t     nav_i = 0;
        auto elapsed_ms = [&]() { return (armGetSystemTick() - t0) / freq_ms; };
        bool mouse_down = false;
        int  mouse_x = 0, mouse_y = 0;
        bool was_touching = false;
        int  last_tx = 0, last_ty = 0;
        u64  trig_until = 0;             // --nav 't' holds both triggers until then
        int  film = 0;                   // --nav '~': pictures left to take on the stopped clock
        int  home_wait = 0;              // --nav 'g': frames until the screen is the menu's (OnHomeOpen)
        float nav_stick = 0.0f;          // --nav '<' and '>' lean the right stick

        while (running) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) { running = false; continue; }
                if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                    const SDL_Keycode k = ev.key.key;
                    if (k == SDLK_ESCAPE)  { running = false; continue; }
                    if (k == SDLK_F12)     { Screenshot(gfx.Renderer(), gfx.Supersample()); continue; }
                    if (k == SDLK_F10)     { ui.ToggleDebugOverlay(); continue; }
                    // Directions are polled below so they auto-repeat; taking
                    // them here as well would double every press.
                    const Btn b = KeyToBtn(k);
                    if (b == Btn::None || b == Btn::Up || b == Btn::Down ||
                        b == Btn::Left || b == Btn::Right) continue;
                    u64 id = 0;
                    run(ui.OnButton(b, id), id);
                } else if (ev.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN) {
                    static const Btn kJoy[] = {
                        Btn::A, Btn::B, Btn::X, Btn::Y, Btn::None, Btn::None,
                        Btn::L, Btn::R, Btn::None, Btn::None, Btn::Plus, Btn::Minus,
                    };
                    const int n = ev.jbutton.button;
                    const Btn b = (n >= 0 && n < (int)(sizeof(kJoy) / sizeof(kJoy[0])))
                                      ? kJoy[n] : Btn::None;
                    if (b == Btn::None) continue;
                    u64 id = 0;
                    run(ui.OnButton(b, id), id);
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    mouse_down = true; mouse_x = ev.button.x; mouse_y = ev.button.y;
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    mouse_down = false;
                } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                    mouse_x = ev.motion.x; mouse_y = ev.motion.y;
                }
            }

            // The mouse stands in for the touchscreen. SDL reports window
            // pixels; the menu works in 1280x720, so divide by the supersample
            // factor or every tap lands at the wrong place at scale > 1.
            {
                const int ss = gfx.Supersample();
                u64 id = 0;
                if (mouse_down) {
                    last_tx = mouse_x / ss; last_ty = mouse_y / ss;
                    run(ui.OnTouch(was_touching ? 1 : 0, last_tx, last_ty, id), id);
                    was_touching = true;
                } else if (was_touching) {
                    run(ui.OnTouch(2, last_tx, last_ty, id), id);
                    was_touching = false;
                }
            }

            // Directions: keyboard state plus a real pad if one is plugged in.
            int dir_v = 0, dir_h = 0;
            {
                const bool *ks = SDL_GetKeyboardState(nullptr);
                bool up    = ks[SDL_SCANCODE_UP]    || ks[SDL_SCANCODE_W];
                bool down  = ks[SDL_SCANCODE_DOWN]  || ks[SDL_SCANCODE_S];
                bool left  = ks[SDL_SCANCODE_LEFT]  || ks[SDL_SCANCODE_A];
                bool right = ks[SDL_SCANCODE_RIGHT] || ks[SDL_SCANCODE_D];
                if (joy) {
                    constexpr int Dead = 20000;
                    const Uint8  hat = SDL_GetJoystickHat(joy, 0);
                    const Sint16 ay  = SDL_GetJoystickAxis(joy, 1);
                    const Sint16 ax  = SDL_GetJoystickAxis(joy, 0);
                    up    |= (hat & SDL_HAT_UP)    || ay < -Dead;
                    down  |= (hat & SDL_HAT_DOWN)  || ay >  Dead;
                    left  |= (hat & SDL_HAT_LEFT)  || ax < -Dead;
                    right |= (hat & SDL_HAT_RIGHT) || ax >  Dead;

                    auto norm = [](Sint16 v) {
                        if (v > -Dead && v < Dead) return 0.0f;
                        const float f = (float)v / 32767.0f;
                        return f < -1.0f ? -1.0f : (f > 1.0f ? 1.0f : f);
                    };
                    ui.SetRightStick(norm(SDL_GetJoystickAxis(joy, 2)),
                                     norm(SDL_GetJoystickAxis(joy, 3)));
                }
                dir_v = up ? -1 : down ? 1 : 0;
                dir_h = left ? -1 : right ? 1 : 0;
                bool trig = ks[SDL_SCANCODE_T] || elapsed_ms() < trig_until;
                if (joy) trig |= SDL_GetJoystickButton(joy, 8) && SDL_GetJoystickButton(joy, 9);
                ui.SetTriggers(trig);
            }

            const u64 now = armGetSystemTick();
            auto step = [&](int dir, int &held, u64 &next, u64 &start, Btn neg, Btn pos) {
                if (dir == 0) { held = 0; return; }
                const bool fresh = (dir != held);
                bool fire = false;
                if (fresh) { fire = true; start = now; next = now + RepeatDelay; }
                else if (now >= next) {
                    fire = true;
                    const u64 held_ms = ((now - start) * 1000) / freq;
                    const u64 iv = held_ms < 700 ? 90 : held_ms < 1500 ? 55 : 32;
                    next = now + ms(iv);
                }
                held = dir;
                if (fire) {
                    u64 id = 0;
                    ui.SetNavFresh(fresh);
                    run(ui.OnButton(dir < 0 ? neg : pos, id), id);
                }
            };
            step(dir_v, held_v, next_v, start_v, Btn::Up,   Btn::Down);
            step(dir_h, held_h, next_h, start_h, Btn::Left, Btn::Right);

            if (nav && nav[nav_i] && film == 0 &&
                elapsed_ms() >= kNavStartMs + (u64)nav_i * kNavEveryMs) {
                Btn b = Btn::None;
                if (nav[nav_i] == '@') {          // @x,y tap, @x,y:x2,y2 drag
                    int x0 = 0, y0 = 0, x1, y1, used = 0;
                    if (sscanf(nav + nav_i, "@%d,%d%n", &x0, &y0, &used) == 2) {
                        const char *p = nav + nav_i + used;
                        x1 = x0; y1 = y0;
                        int more = 0;
                        if (*p == ':' && sscanf(p, ":%d,%d%n", &x1, &y1, &more) == 2) p += more;
                        u64 id = 0;
                        run(ui.OnTouch(0, x0, y0, id), id);
                        for (int k = 1; k <= 8 && (x1 != x0 || y1 != y0); k++)
                            run(ui.OnTouch(1, x0 + (x1 - x0) * k / 8, y0 + (y1 - y0) * k / 8, id), id);
                        run(ui.OnTouch(2, x1, y1, id), id);
                        const int eaten = (int)(p - (nav + nav_i));
                        nav += eaten - 1;         // counted as one step
                    }
                }
                if (nav[nav_i] == '{') {          // {screen}: opens it; counted as one step
                    if (const char *e = strchr(nav + nav_i, '}')) {
                        ui.SimOpen(std::string(nav + nav_i + 1, e));
                        nav += e - (nav + nav_i);
                    }
                }
                if (nav[nav_i] == '<' || nav[nav_i] == '>') {
                    nav_stick = std::clamp(nav_stick + (nav[nav_i] == '>' ? 0.25f : -0.25f), -1.0f, 1.0f);
                    ui.SetRightStick(nav_stick, 0.0f);
                }
                if (nav[nav_i] == '*') want_shot = true;
                else switch (nav[nav_i]) {
                    case 'l': b = Btn::Left;  break;
                    case 'r': b = Btn::Right; break;
                    case 'u': b = Btn::Up;    break;
                    case 'd': b = Btn::Down;  break;
                    case 'a': b = Btn::A;     break;
                    case '~': b = Btn::A; film = 17; SimClockStop(); break;   // A, then a picture every 50 ms
                    case 'b': b = Btn::B;     break;
                    case 'x': b = Btn::X;     break;
                    case 'y': b = Btn::Y;     break;
                    case 'p': b = Btn::Plus;  break;
                    case 'm': b = Btn::Minus; break;
                    case '[': b = Btn::L;     break;
                    case ']': b = Btn::R;     break;
                    case 't': trig_until = elapsed_ms() + 1300; break;   // hold ZL+ZR
                    case 'h': { u64 id = 0; run(ui.OnHomeButton(id), id); break; }   // HOME
                    // HOME over the running game (--suspended): what the console's
                    // onOpen does once the loader has captured the game's frame.
                    case 'g':
                    case '^':   // the same, or the game quitting, then a picture every 50 ms
                        if (suspended) {
                            ui.SetSuspendedApp(suspended);
                            ui.HomePressed(IMG_Load(sl::smi::HomeFramePath));
                            home_wait = 8;   // the loader's frames before onOpen
                        }
                        if (nav[nav_i] == '^') { film = 19 + home_wait; SimClockStop(); }
                        break;
                    case 'q': case '%':   // the game quit
                        ui.ClearSuspendedApp(); suspended = 0;
                        ui.OnGameEnded();
                        if (nav[nav_i] == '%') { film = 19; SimClockStop(); }
                        break;
                    default:  break;
                }
                nav_i++;
                if (b != Btn::None) {
                    u64 id = 0;
                    ui.SetNavFresh(true);
                    run(ui.OnButton(b, id), id);
                }
            }

            {
                const u64 now_t = armGetSystemTick();
                const u64 dt = (now_t - ft_prev) * 1000 / armGetSystemTickFreq();
                ft_prev = now_t;
                if (ft_count > 0) {          // skip the first, which includes init
                    if (dt > ft_max) ft_max = dt;
                    if (dt > 100) ft_over100++;
                    ft_total += dt;
                }
                ft_count++;
            }

            ui.Render();
            // SDL_VIDEO_DRIVER=offscreen has no vsync. Left to run free it queues so
            // many frames that freeing one texture waits seconds for the graphics card.
            if (no_vsync) SDL_Delay(8);
            // A frame has reached the screen, so the renderer came up fine.
            if (!aa_confirmed) { aa_confirmed = true; remove(kAaMarker); }
            // Actions the menu deferred in order to animate first; see
            // Menu::TakePendingAction.
            {
                u64 pending_id = 0;
                run(ui.TakePendingAction(pending_id), pending_id);
            }
            ui.InitDeferred();
            if (home_wait > 0 && --home_wait == 0) ui.OnHomeOpen();

            // Scripted capture: let the animations settle first, or the
            // screenshot catches the menu mid-slide.
            if (film > 0) {
                Screenshot(gfx.Renderer(), gfx.Supersample());
                SimClockStep(50);
                if (--film == 0) SimClockRun();
            }
            if (want_shot) { want_shot = false; Screenshot(gfx.Renderer(), gfx.Supersample()); }
            if (shot_mode && elapsed_ms() >= (u64)settle) {
                Screenshot(gfx.Renderer(), gfx.Supersample());
                running = false;
            }
        }

        if (frametimes && ft_count > 1) {
            printf("[sim] frame max %llums  mean %llums  over-100ms %llu of %llu\n",
                   (unsigned long long)ft_max,
                   (unsigned long long)(ft_total / (ft_count - 1)),
                   (unsigned long long)ft_over100,
                   (unsigned long long)(ft_count - 1));
        }

        {
            const auto ts = gfx.Textures();
            printf("[sim] textures: %ld created, %ld pool slots, "
                   "%ld cached (%.1f MB)\n",
                   ts.creates, ts.slots, ts.cached, ts.cached_bytes / 1048576.0);
        }

        if (joy) SDL_CloseJoystick(joy);
    }

    gfx.Exit();
    return 0;
}
