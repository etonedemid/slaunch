#include <sl/menu/ui/Menu.hpp>
#include <unordered_set>
#include <sl/menu/ui/Locale.hpp>
#include <sl/menu/net/Http.hpp>
#include <sl/smi/Protocol.hpp>
#include <SDL3_image/SDL_image.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <algorithm>
#include <sys/stat.h>
#include <dirent.h>
#include <sl/menu/ui/Search.hpp>
#include "Menu_Internal.hpp"
#include <malloc.h>
#ifndef SL_SIMULATOR
extern "C" { extern char *fake_heap_start, *fake_heap_end; }   // libnx's heap bounds
#endif

namespace sl::menu::ui {

    // One-time cleanup: Steam news and back-of-case screenshots fetched before
    // net::SteamAppFor took whichever game Steam's search listed first, so a
    // title that is not on Steam could be carrying another game's. Dropping
    // them makes the next visit fetch again, matched properly. A marker file
    // keeps this to a single pass.
    static void ForgetUnmatchedSteamArt() {
        const char *marker = "sdmc:/slaunch/cache/steam_match_v2";   // v2: sequels no longer match
        struct stat st {};
        if (!g_sd_ok || stat(marker, &st) == 0) return;
        auto sweep = [](const char *dir, auto match) {
            DIR *d = opendir(dir);
            if (!d) return;
            while (struct dirent *e = readdir(d))
                if (match(std::string(e->d_name)))
                    remove((std::string(dir) + "/" + e->d_name).c_str());
            closedir(d);
        };
        auto ends = [](const std::string &n, const char *suf) {
            const size_t k = strlen(suf);
            return n.size() > k && n.compare(n.size() - k, k, suf) == 0;
        };
        sweep("sdmc:/slaunch/covers", [&](const std::string &n) {
            return ends(n, "_s0.jpg") || ends(n, "_s1.jpg");
        });
        sweep("sdmc:/slaunch/cache/news", [](const std::string &n) {
            return n.compare(0, 6, "steam_") == 0;
        });
        if (FILE *f = fopen(marker, "w")) fclose(f);
    }

    void Menu::Init(gfx::Gfx *gfx, AccountUid user, u64 suspended_app_id, bool start_oobe) {
        PhaseReset();
        m_gfx       = gfx;
        m_user      = user;
        m_suspended = suspended_app_id;
        ForgetUnmatchedSteamArt();
        m_icons.Init(gfx);
        if (DIR *d = opendir("sdmc:/slaunch/icons_custom")) {
            while (dirent *e = readdir(d)) {
                const char *dot = strrchr(e->d_name, '.');
                if (dot && !strcmp(dot, ".jpg"))
                    m_custom_icons.insert(strtoull(e->d_name, nullptr, 16));
            }
            closedir(d);
        }
        m_icons.SetCustomFn([](u64 id) { return CustomArt(id, "icon"); });
        m_icons.SetPathFn([this](u64 id) {
            if (!m_custom_icons.count(id)) return std::string();
            char p[64];
            snprintf(p, sizeof(p), "sdmc:/slaunch/icons_custom/%016llX.jpg", (unsigned long long)id);
            return std::string(p);
        });
        m_hb_icons.Init(gfx, hb::IconDir);
        m_hb_icons.KeepShape();       // RetroArch's box art is among them
        if (DIR *d = opendir(kHbCustomDir)) {
            while (dirent *e = readdir(d)) {
                std::string n = e->d_name;
                const size_t dot = n.find_last_of('.');
                if (dot == std::string::npos || dot == 0) continue;
                std::string ext = n.substr(dot), stem = n.substr(0, dot);
                for (char &c : ext) c = (char)tolower((unsigned char)c);
                for (char &c : stem) c = (char)tolower((unsigned char)c);
                if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp")
                    m_hb_custom_files[stem] = n;
            }
            closedir(d);
        }
        // Shortcut art is RetroArch's thumbnail folder, not anything sLaunch
        // extracted, so those keys resolve to a path of their own. Any other
        // key returns empty and falls back to the cache directory.
        m_hb_icons.SetPathFn([this](u64 key) {
            auto it = m_shortcut_art.find(key);
            return it == m_shortcut_art.end() ? std::string() : it->second;
        });
        LocaleInit();   // load the system-language locale (English is the fallback)
        Phase("locale");

        // Resolve the user's nickname; if the launcher handed us an invalid uid,
        // fall back to the first account so the top bar isn't stuck on "Player".
        if (!accountUidIsValid(&m_user)) {
            s32 count = 0;
            AccountUid uids[ACC_USER_LIST_SIZE];
            if (sys::ListUsers(uids, ACC_USER_LIST_SIZE, &count) && count > 0)
                m_user = uids[0];
        }
        AccountProfile profile;
        AccountProfileBase base = {};
        if (accountUidIsValid(&m_user) && R_SUCCEEDED(accountGetProfile(&profile, m_user))) {
            accountProfileGet(&profile, nullptr, &base);
            accountProfileClose(&profile);
            if (base.nickname[0]) {
                strncpy(m_nickname, base.nickname, 32);
                m_nickname[32] = '\0';
            }
        }

        // Point the config layer at whoever this is before the first file is
        // read. main already did this - it needs settings before Menu exists -
        // but Init may have resolved a different uid just above, and the sim
        // comes in through here only.
        cfg::SetUser(m_user);
        cfg::NoteNickname(m_nickname);
        Phase("account");

        m_theme.Load();
        m_theme_cursor = m_theme.CurrentIndex();
        Phase("theme.Load");

        ScanFonts();
        Phase("ScanFonts");
        LoadFontConfig();   // applies the saved font (or default)
        Phase("LoadFontConfig");

        LoadFavourites();
        LoadCollections();
        LoadHidden();
        LoadSort();
        LoadOrder();
        LoadTileCfg();
        LoadHbPins();
        LoadHbFavourites();
        LoadHbDonor();
        LoadSettings();
        LockLoad();
        if (start_oobe) m_locked = false;   // nothing to protect yet
        { struct stat st;
          m_memtrace_on = (stat("sdmc:/slaunch/config/memtrace.txt", &st) == 0); }
        LoadSysEntries();
        LoadNames();
        LoadBoxes();
        Phase("config files");
        ScanIconPacks();
        Phase("ScanIconPacks");
        LoadIconPackSetting();
        LoadFlowConfig();
        LoadPlayCache();    // last run's play times, refreshed from pdm after frame 1
        Phase("play cache");
        ShowPowerError();   // a chainload the daemon could not carry out
        // Widget loading (Lua parse + curl init) is deferred to InitDeferred so it
        // doesn't sit on the suspend->first-frame critical path.

        // Welcome screen: after setup, and once per console boot. The menu applet
        // restarts every time you come back from a game, so we tag the boot we
        // greeted. armGetSystemTick() counts from power-on, so (wall clock -
        // uptime) is a stable id within a boot and differs across boots.
        if (start_oobe) {
            m_screen = Screen::Oobe;
        } else if (m_welcome_enabled && m_suspended == 0 && BootWelcomePending()) {
            EnterWelcome();
            MarkBootWelcomed();
        } else {
            m_screen = Screen::Main;
        }
        RebuildItems();
        // So the very first Render() does not read a mismatch against the
        // Screen::Main default above and fire a spurious transition fade on
        // top of the appear fade it already draws.
        m_screen_seen = m_screen;
    }
    bool Menu::BootWelcomePending() const {
        FILE *fp = fopen(kWelcomedPath, "r");
        if (!fp) return true;                 // never greeted -> this boot counts
        long long stored = 0;
        const bool got = (fscanf(fp, "%lld", &stored) == 1);
        fclose(fp);
        if (!got) return true;
        // Same boot if the recorded boot id is within a few seconds of ours.
        const long long d = BootId() - stored;
        return (d > 5 || d < -5);
    }
    void Menu::MarkBootWelcomed() const {
        mkdir("sdmc:/slaunch", 0777);
        mkdir("sdmc:/slaunch/cache", 0777);
        FILE *fp = fopen(kWelcomedPath, "w");
        if (!fp) return;
        fprintf(fp, "%lld\n", BootId());
        fclose(fp);
    }
    // Everything here runs on a worker. None of it touches the renderer: Widgets
    // only ever receives a Gfx* as a Render() argument and never stores one, and
    // the mixer is a separate subsystem from SDL_video.
    void Menu::DeferredTrampoline(void *self) {
        Menu *m = static_cast<Menu *>(self);
        if (!m->m_safe_mode) m->m_widgets.Init();  // curl global init + Lua parse
        m->m_news.Init();                          // whatever news the card holds
        m->m_vita_scan = hb::vista::Games();       // before the rebuild in PollDeferred
        m->m_deferred_audio = m->m_music.Init();   // mixer + decoders
        // ~1.4 MB of WAV off the SD. Metro has a set of its own if the card
        // holds one (sdmc:/slaunch/sounds/metro), read at start like the rest.
        m->m_sfx.Init(m->m_deferred_audio,
                      m->XboxOld() ? m->XboxSoundPack().c_str()
                      : m->m_ui_mode == UiMode::Metro ? kMetroSoundDir : nullptr);
        m->m_deferred_flag.store(true, std::memory_order_release);
    }
    void Menu::InitDeferred() {
        if (m_deferred_started) return;
        m_deferred_started = true;
        m_deferred_done    = true;

        if (R_SUCCEEDED(threadCreate(&m_deferred_thread, &Menu::DeferredTrampoline,
                                     this, nullptr, 0x20000, 0x3B, -2))) {
            threadStart(&m_deferred_thread);
        } else {
            // No thread available: do it inline. Slow, but a menu with sound
            // beats a menu that silently lost half its init.
            DeferredTrampoline(this);
        }
    }
    void Menu::PollDeferred() {
        if (!m_deferred_started || m_deferred_joined) return;
        if (!m_deferred_flag.load(std::memory_order_acquire)) return;

        threadWaitForExit(&m_deferred_thread);
        threadClose(&m_deferred_thread);
        m_deferred_joined = true;
        m_vita = std::move(m_vita_scan);
        IndexShortcutArt();

        // Widget tiles cannot be built until the widgets themselves exist, so
        // the entry list is rebuilt now that they do.
        {
            const std::string keep = m_items.empty() ? std::string()
                                                     : ItemKey(m_items[m_cursor]);
            RebuildItems();
            if (!keep.empty()) SelectByKey(keep);
        }

        // Welcome chime only on a fresh open (no game suspended behind us), so it
        // isn't heard every single time you HOME out of a game. On the boot
        // welcome screen the opening jingle takes its place (audio only comes up
        // on the worker, so it cannot be played from Init).
        if (m_deferred_audio && m_suspended == 0) {
            if (m_screen == Screen::Welcome) {
                m_sfx.Play(audio::Sfx::Startup);
                m_welcome_start = armGetSystemTick();   // hold for the jingle
            } else {
                m_sfx.Play(audio::Sfx::Welcome);
            }
        }
        // Resolve pinned homebrew names/icons on a worker thread (never blocks the
        // menu-start path); they show fallback names until it lands.
        StartResolvePins();
        // Optional: check GitHub for a newer release (off the main thread).
        StartUpdateCheck();
    }
    Menu::~Menu() {
        // Let the homebrew workers finish before we tear down (they write into
        // members and would outlive them otherwise).
        if (m_hb_scan_running) {
            threadWaitForExit(&m_hb_thread);
            threadClose(&m_hb_thread);
            m_hb_scan_running = false;
        }
        if (m_mii3d_state.load() == 1) {   // the 3D Mii still loading into m_mii3d
            threadWaitForExit(&m_mii3d_thread);
            threadClose(&m_mii3d_thread);
        }
        if (m_pin_running) {
            threadWaitForExit(&m_pin_thread);
            threadClose(&m_pin_thread);
            m_pin_running = false;
        }
        if (m_upd_running) {
            threadWaitForExit(&m_upd_thread);
            threadClose(&m_upd_thread);
            m_upd_running = false;
        }
        if (m_ping_running) {
            threadWaitForExit(&m_ping_thread);
            threadClose(&m_ping_thread);
            m_ping_running = false;
        }
        if (m_mii_running) {
            threadWaitForExit(&m_mii_thread);
            threadClose(&m_mii_thread);
            m_mii_running = false;
        }
        if (m_mii3d_started) {
            threadWaitForExit(&m_mii3d_thread);
            threadClose(&m_mii3d_thread);
            m_mii3d_started = false;
        }
        if (m_mp_state.load() != 0) {
            threadWaitForExit(&m_mp_thread);
            threadClose(&m_mp_thread);
            m_mp_state.store(0);
        }
        if (m_info_running) {
            threadWaitForExit(&m_info_thread);
            threadClose(&m_info_thread);
            m_info_running = false;
        }
#ifdef SL_QEXT
        DiscordExit();
#endif
        if (m_play_running) {
            threadWaitForExit(&m_play_thread);
            threadClose(&m_play_thread);
            m_play_running = false;
        }
        // The deferred worker builds the mixer, the sound chunks and the widget
        // list, so it has to be finished before any of those are torn down
        // below - closing the mixer out from under a thread still opening it is
        // a crash on exit that would only ever reproduce on a slow SD.
        if (m_cover_running) {
            threadWaitForExit(&m_cover_thread);
            threadClose(&m_cover_thread);
            m_cover_running = false;
        }
        StopArt();   // holds surfaces too, and must not outlive the renderer
        // The hero decoder holds surfaces of its own, and outliving the renderer
        // would leak them at best.
        if (m_bdj_running) {
            threadWaitForExit(&m_bdj_thread);
            threadClose(&m_bdj_thread);
            m_bdj_running = false;
            if (m_bdj_surf) { SDL_DestroySurface(m_bdj_surf); m_bdj_surf = nullptr; }
        }
        if (m_shot_running) {
            threadWaitForExit(&m_shot_thread);
            threadClose(&m_shot_thread);
            m_shot_running = false;
            if (m_shot_surf_a) { SDL_DestroySurface(m_shot_surf_a); m_shot_surf_a = nullptr; }
            if (m_shot_surf_b) { SDL_DestroySurface(m_shot_surf_b); m_shot_surf_b = nullptr; }
        }
        if (m_deferred_started && !m_deferred_joined) {
            threadWaitForExit(&m_deferred_thread);
            threadClose(&m_deferred_thread);
            m_deferred_joined = true;
        }
        // Videos first: a clip with sound is hooked into the mixer, and its
        // unhook needs the mixer Music::Exit() destroys.
        m_video_player.Close();
        m_album_video.Close();
        // Free SFX chunks before Music::Exit() closes the mixer, then stop the
        // network thread.
        m_sfx.Exit();
        m_music.Exit();
        m_widgets.Exit();
        // Free textures while the renderer is still alive (main() runs gfx.Exit()
        // only after the Menu is destroyed).
        m_icons.Exit();
        m_hb_icons.Exit();
        DeckFreeArt();      // news card art, decoded on the render thread
        if (m_wallpaper)   { m_gfx->FreeImage(m_wallpaper);   m_wallpaper = nullptr; }
        if (m_wallpaper_blur) { m_gfx->FreeImage(m_wallpaper_blur); m_wallpaper_blur = nullptr; }
        FreeAlbumTexture();   // a capture is resident whenever the viewer is open
        if (m_flow_wrap) { m_gfx->FreeImage(m_flow_wrap); m_flow_wrap = nullptr; }
        FreeWidgetTileTextures();
        if (m_tile_pic)      { m_gfx->FreeImage(m_tile_pic);      m_tile_pic = nullptr; }
        if (m_music_art)     { m_gfx->FreeImage(m_music_art);     m_music_art = nullptr; }
        if (m_bd_cur)        { m_gfx->FreeImage(m_bd_cur);        m_bd_cur = nullptr; }
        if (m_bd_old)        { m_gfx->FreeImage(m_bd_old);        m_bd_old = nullptr; }
        if (m_fm_view)       { m_gfx->FreeImage(m_fm_view);       m_fm_view = nullptr; }
        if (m_fm_running)    { m_fm_job.Cancel(); threadWaitForExit(&m_fm_thread);
                               threadClose(&m_fm_thread); m_fm_running = false; }
        FreeOobePreviews();
        EntFreeArt();
        if (m_tile_pic_next) { m_gfx->FreeImage(m_tile_pic_next); m_tile_pic_next = nullptr; }
        for (auto &kv : m_covers)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_covers.clear();
        for (auto &kv : m_hb_custom)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_hb_custom.clear();
        for (auto &kv : m_flow_titles) m_gfx->FreeImage(kv.second);
        m_flow_titles.clear();
        for (auto &kv : m_game_wraps)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_game_wraps.clear();
        for (auto &kv : m_hero_art)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_hero_art.clear();
        for (auto &kv : m_shots) {
            if (kv.second.a) m_gfx->FreeImage(kv.second.a);
            if (kv.second.b) m_gfx->FreeImage(kv.second.b);
        }
        m_shots.clear();
        for (auto &kv : m_sys_icons)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_sys_icons.clear();
        for (auto &kv : m_hint_icons)
            if (kv.second) m_gfx->FreeImage(kv.second);
        m_hint_icons.clear();
    }
    void Menu::RebuildItems() {
        m_items.clear();

        // A homebrew's own name from X > Rename, set as it is built so sorting sees it.
        auto hb_name = [&](MenuItem &it) {
            auto n = m_hb_names.find(ItemKey(it));
            if (n != m_hb_names.end()) it.name = n->second;
        };
        // Split games into favourites and the rest, each ordered by sort mode.
        std::vector<MenuItem> favs, rest;
        for (auto &a : m_apps) {
            MenuItem it;
            it.kind = ItemKind::Game;
            it.app_id = a.app_id;
            const std::string *custom = CustomName(a.app_id);
            it.name = custom ? *custom : a.name;
            it.is_gamecard  = a.is_gamecard;
            it.is_favourite = IsFavourite(a.app_id);
            (it.is_favourite ? favs : rest).push_back(std::move(it));
        }
        auto sort_group = [&](std::vector<MenuItem> &v) {
            auto title = [](const MenuItem &x, const MenuItem &y) {
                return strcasecmp(x.name.c_str(), y.name.c_str());
            };
            // Play-stat sorts: entries with no record (homebrew, never-launched
            // games) keep their relative order at the bottom rather than mixing
            // into the middle as zeroes.
            auto by_stat = [&](const MenuItem &x, const MenuItem &y, bool recent) {
                const play::PlayInfo *px = Play(x.app_id), *py = Play(y.app_id);
                const u64 vx = !px ? 0 : (recent ? px->last_played : px->seconds);
                const u64 vy = !py ? 0 : (recent ? py->last_played : py->seconds);
                if (vx != vy) return vx > vy;
                return title(x, y) < 0;
            };
            switch (m_sort) {
                case SortMode::TitleAsc:
                    std::sort(v.begin(), v.end(),
                              [&](const MenuItem &x, const MenuItem &y){ return title(x, y) < 0; });
                    break;
                case SortMode::TitleDesc:
                    std::sort(v.begin(), v.end(),
                              [&](const MenuItem &x, const MenuItem &y){ return title(x, y) > 0; });
                    break;
                case SortMode::GamecardFirst:
                    // Physical carts grouped on top, each group A-Z.
                    std::sort(v.begin(), v.end(),
                              [&](const MenuItem &x, const MenuItem &y){
                                  if (x.is_gamecard != y.is_gamecard) return x.is_gamecard;
                                  return title(x, y) < 0;
                              });
                    break;
                case SortMode::RecentlyPlayed:
                    std::stable_sort(v.begin(), v.end(),
                              [&](const MenuItem &x, const MenuItem &y){ return by_stat(x, y, true); });
                    break;
                case SortMode::MostPlayed:
                    std::stable_sort(v.begin(), v.end(),
                              [&](const MenuItem &x, const MenuItem &y){ return by_stat(x, y, false); });
                    break;
                default: break;   // Default: keep the built arrangement (custom
                                  // move-order is applied to the whole list below)
            }
        };
        // Pinned homebrew (name + cached icon resolved by ResolvePins; fallback
        // file-base name until then). Favourited pins join the favourites group so
        // they sort to the very top with the games; the rest sit just below.
        std::vector<MenuItem> hb_pinned;
        for (auto &p : m_hb_pins) {
            MenuItem it;
            it.kind        = ItemKind::Homebrew;
            it.hb_path     = p.path;
            it.name        = p.name;
            it.hb_icon     = p.icon_key;
            it.is_favourite = IsHbFavourite(p.path);
            hb_name(it);
            (it.is_favourite ? favs : hb_pinned).push_back(std::move(it));
        }

        sort_group(favs);   // games + favourited homebrew, ordered by sort mode
        sort_group(rest);

        // Favourites pinned at the very top for quick access.
        for (auto &it : favs) m_items.push_back(std::move(it));

        // RetroArch playlists outside XMB: a folder each, remade from the scan
        // every time and never saved. XMB gives each a column instead. Kept
        // after the user's own folders so their indices never move.
        m_colls.erase(std::remove_if(m_colls.begin(), m_colls.end(),
                      [](const Collection &c) { return c.playlist; }), m_colls.end());
        if (m_retroarch) StartHbScan();
        // What launcher shortcuts there are to list, still sorted by category:
        // RetroArch's are opt-in, Vista's are there when Vista has games.
        std::vector<const hb::Shortcut *> cuts;
        if (m_retroarch) for (const auto &sc : m_shortcuts) cuts.push_back(&sc);
        const size_t retro = cuts.size();
        for (const auto &sc : m_vita) cuts.push_back(&sc);
        std::inplace_merge(cuts.begin(), cuts.begin() + retro, cuts.end(),
            [](const hb::Shortcut *a, const hb::Shortcut *b) {
                return strcasecmp(a->category.c_str(), b->category.c_str()) < 0;
            });
        if (!XmbModel()) {
            for (const auto *sc : cuts) {
                if (sc->category.empty()) continue;   // stays loose on the top level
                if (m_colls.empty() || !m_colls.back().playlist ||
                    m_colls.back().name != sc->category)
                    m_colls.push_back({ sc->category, {}, true });
                m_colls.back().keys.push_back("h" + sc->argv);   // its ItemKey
            }
        }
        // The setting covers the user's folders; playlist ones always show.
        auto shown = [&](int ci) {
            return ci >= 0 && (m_collections || m_colls[ci].playlist);
        };

        // Collection folders, right under the favourites (none while inside one).
        if (m_coll_open.empty())
            for (int c = 0; c < (int)m_colls.size(); c++) {
                if (!shown(c)) continue;
                MenuItem it; it.kind = ItemKind::Collection; it.name = m_colls[c].name;
                m_items.push_back(std::move(it));
            }

        // Remaining (non-favourite) pinned homebrew, just under the favourites.
        for (auto &it : hb_pinned) m_items.push_back(std::move(it));

        // Scanned homebrew - XMB only.
        //
        // XMB gives homebrew a category of its own, and a category holding only
        // what you happened to pin is a category with nothing in it. So in XMB
        // the whole scan goes in, minus anything already pinned above. The other
        // layouts are deliberately left alone: they list pinned homebrew and
        // nothing else, which is what they have always done and what keeps a
        // flat dump of every .nro on the card out of the main carousel.
        //
        // StartHbScan is lazy and a no-op once the scan has landed. Its
        // thread-creation failure path calls RebuildItems back, but it sets
        // m_hb_scanned first, so the re-entry returns here immediately and the
        // recursion is one level deep at most.
        if (XmbModel()) {
            StartHbScan();
            for (const auto &h : m_hb) {
                if (IsHbPinned(h.path)) continue;   // already added above
                MenuItem it;
                it.kind         = ItemKind::Homebrew;
                it.hb_path      = h.path;
                it.name         = h.name;
                it.hb_icon      = h.icon_key;
                it.is_favourite = IsHbFavourite(h.path);
                hb_name(it);
                m_items.push_back(std::move(it));
            }
        }

        // Launcher shortcuts (RetroArch playlists, shortcuts.txt, Vista). XMB gives
        // them a column each; the other layouts file them into the playlist
        // folders above, since a ROM library is easily larger than everything
        // else on this list put together.
        //
        // Appended in scan order, which ScanShortcuts already sorted by
        // category then name, so XmbRebuild can group them by walking once.
        for (const auto *sc : cuts) {
            MenuItem it;
            it.kind     = ItemKind::Homebrew;
            it.hb_path  = sc->nro;
            it.hb_argv  = sc->argv;
            it.name     = sc->name;
            it.category = sc->category;
            it.hb_icon  = sc->icon_key;
            hb_name(it);
            m_items.push_back(std::move(it));
        }

        // System shortcuts (hidden ones are skipped; Theming is never hideable).
        auto add = [&](ItemKind k, const char *name) {
            if (IsSysHidden(k)) return;
            MenuItem it; it.kind = k; it.name = name; m_items.push_back(std::move(it));
        };
        add(ItemKind::Theming,      T("Theming"));          // always shown
        add(ItemKind::RandomGame,   T("Random game"));
        add(ItemKind::Controllers,  T("Controllers"));
        add(ItemKind::Album,        T("Album"));
        add(ItemKind::MusicPlayer,  T("Music"));
        add(ItemKind::UserPage,     T("User Page"));
        add(ItemKind::WebBrowser,   T("Web Browser"));
#ifdef SL_QEXT
        add(ItemKind::Discord,      T("Discord"));
#endif
        add(ItemKind::MiiEdit,      T("Mii Edit"));
        add(ItemKind::Wifi,         T("Network"));
        add(ItemKind::Bluetooth,    T("Bluetooth"));
        add(ItemKind::Power,        T("Power"));
        add(ItemKind::HomebrewMenu, T("Homebrew menu"));
        add(ItemKind::FileManager,  T("Files"));

        // Widget tiles, sitting with the system shortcuts. They only exist once
        // the deferred worker has built the widgets, which is why RebuildItems
        // runs again when it lands.
        //
        // The tiled flag comes from the config whatever the layout, so a placed
        // widget keeps ticking and its tile is current the moment you switch
        // back. The ENTRY only exists on the wall: everywhere else it would be a
        // row you can land on that does nothing when you press A.
        if (m_deferred_joined) {
            for (int i = 0; i < m_widgets.Count(); i++) {
                widgets::IWidget *w = m_widgets.At(i);
                if (!w) continue;
                const bool placed = m_tilecfg.count("w" + w->Name()) != 0;
                m_widgets.SetTiled(i, placed);
                if (!placed || m_ui_mode != UiMode::Grid) continue;
                MenuItem it;
                it.kind = ItemKind::WidgetTile;
                it.name = w->Name();
                m_items.push_back(std::move(it));
            }
        }

        // The remaining (non-favourite) games.
        for (auto &it : rest) m_items.push_back(std::move(it));

        // Custom arrangement (from Move): reorder the whole list by the saved key
        // order. Seeded from the built arrangement, so it starts as a no-op and
        // only reflects entries the user has actually moved; new/unlisted entries
        // sort stably to the end in their default position. Default sort only.
        if (m_sort == SortMode::Default && !m_order.empty()) {
            // Rank each entry once up front. Looking the key up inside the
            // comparator instead (a scan of m_order per comparison, plus an
            // ItemKey string built per comparison) made this the slowest thing
            // in the menu on a large library.
            std::unordered_map<std::string, int> rank_of;
            rank_of.reserve(m_order.size());
            for (int i = 0; i < (int)m_order.size(); i++)
                rank_of.emplace(m_order[i], i);
            const int unranked = (int)m_order.size() + 1;

            std::vector<std::pair<int, const MenuItem *>> keyed;
            keyed.reserve(m_items.size());
            for (const auto &it : m_items) {
                auto f = rank_of.find(ItemKey(it));
                keyed.emplace_back(f == rank_of.end() ? unranked : f->second, &it);
            }
            std::stable_sort(keyed.begin(), keyed.end(),
                [](const auto &x, const auto &y){ return x.first < y.first; });

            std::vector<MenuItem> sorted;
            sorted.reserve(m_items.size());
            for (const auto &k : keyed) sorted.push_back(*k.second);
            m_items = std::move(sorted);
        }

        // Name filter. Applied here, after everything has been added, rather
        // than at each push_back: one place to get right, and the sort and
        // custom order above have already run on the full list so the matches
        // keep the order they would have had.
        //
        // System entries drop out while a search is active - you are looking for
        // something to play, and leaving Power and Theming in every result reads
        // as the search having failed. B clears the search and brings them back.
        // Inside a collection only its members stay, in the usual order.
        // Hidden games drop out everywhere, search and folders included, until
        // Theming > Show hidden games.
        if (!m_show_hidden && !m_hidden.empty())
            m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                [&](const MenuItem &it) {
                    return (it.kind == ItemKind::Game || it.kind == ItemKind::Homebrew) &&
                           m_hidden.count(ItemKey(it));
                }), m_items.end());

        // Folders: count each one's members and keep the first four for its
        // face, then take the members off the top level - a game filed in a
        // folder lives in the folder. A search still finds them.
        std::unordered_map<std::string, std::vector<std::string>> was_peek;
        for (auto f = m_folder_art.begin(); f != m_folder_art.end(); ) {
            if (!shown(CollIndex(f->first))) {
                if (f->second.tex) m_gfx->FreeImage(f->second.tex);
                f = m_folder_art.erase(f);
            } else {
                auto &w = was_peek[f->first];
                for (const auto &m : f->second.peek) w.push_back(ItemKey(m));
                f->second.peek.clear(); f->second.count = 0; ++f;
            }
        }
        m_tucked.clear();
        if (!m_colls.empty()) {
            std::unordered_map<std::string, std::vector<int>> in;
            for (int c = 0; c < (int)m_colls.size(); c++)
                if (shown(c)) for (const auto &k : m_colls[c].keys) in[k].push_back(c);
            for (const auto &it : m_items) {
                if (it.kind != ItemKind::Game && it.kind != ItemKind::Homebrew) continue;
                auto f = in.find(ItemKey(it));
                if (f == in.end()) continue;
                for (int c : f->second) {
                    FolderArt &fa = m_folder_art[m_colls[c].name];
                    fa.count++;
                    if (fa.peek.size() < 4) fa.peek.push_back(it);
                }
            }
            // A new front four (play order changed, a game added or removed)
            // redraws the face; otherwise ItemArt only redraws as icons arrive.
            for (auto &[name, fa] : m_folder_art) {
                std::vector<std::string> now;
                for (const auto &m : fa.peek) now.push_back(ItemKey(m));
                if (now != was_peek[name]) {
                    fa.have = 0;
                    if (now.empty() && fa.tex) { m_gfx->FreeImage(fa.tex); fa.tex = nullptr; }
                }
                fa.done = false;      // a member may have got its icon since
            }
            if (m_coll_open.empty() && m_search.empty())
                m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                    [&](const MenuItem &it) {
                        if ((it.kind != ItemKind::Game && it.kind != ItemKind::Homebrew) ||
                            !in.count(ItemKey(it))) return false;
                        m_tucked.push_back(it);
                        return true;
                    }), m_items.end());
        }

        const int coll = shown(CollIndex(m_coll_open)) ? CollIndex(m_coll_open) : -1;
        if (coll < 0) m_coll_open.clear();
        else {
            const auto &keys = m_colls[coll].keys;
            m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                [&](const MenuItem &it) {
                    return std::find(keys.begin(), keys.end(), ItemKey(it)) == keys.end();
                }), m_items.end());
        }

        if (!m_search.empty()) {
            const std::string want = search::Fold(m_search);
            auto game = [](const MenuItem &it) { return it.kind == ItemKind::Game || it.kind == ItemKind::Homebrew; };
            const bool entries = SearchListsEntries();
            m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                [&](const MenuItem &it) {
                    if (!game(it) && (!entries || it.kind == ItemKind::Collection || it.kind == ItemKind::WidgetTile))
                        return true;
                    return !search::Has(search::Fold(it.name), want);
                }), m_items.end());
            std::stable_partition(m_items.begin(), m_items.end(), game);
        }

        m_cursor = std::clamp(m_cursor, 0, std::max(0, (int)m_items.size() - 1));

        XmbRebuild();   // regroup the cross-media bar for the new list
        FlowRebuild();  // ...and the coverflow's games-only row
    }
    // Favourites + sorting
    bool Menu::IsFavourite(u64 app_id) const {
        return std::find(m_favourites.begin(), m_favourites.end(), app_id) != m_favourites.end();
    }
    void Menu::ToggleFavourite(u64 app_id) {
        auto it = std::find(m_favourites.begin(), m_favourites.end(), app_id);
        if (it != m_favourites.end()) m_favourites.erase(it);
        else                          m_favourites.push_back(app_id);
        SaveFavourites();
    }
    void Menu::LoadFavourites() {
        m_favourites.clear();
        FILE *fp = fopen(GetUserConfigPath("favourites.txt").c_str(), "r");
        if (!fp) return;
        char line[32];
        while (fgets(line, sizeof(line), fp)) {
            u64 id = strtoull(line, nullptr, 16);
            if (id) m_favourites.push_back(id);
        }
        fclose(fp);
    }
    void Menu::SaveFavourites() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("favourites.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        for (u64 id : m_favourites) fprintf(fp, "%016llX\n", (unsigned long long)id);
    }
    // collections.txt: "[Name]" starts a collection, then one ItemKey per line.
    void Menu::LoadCollections() {
        m_colls.clear();
        m_coll_open.clear();
        FILE *fp = fopen(GetUserConfigPath("collections.txt").c_str(), "r");
        if (!fp) return;
        std::string l;
        while (cfg::ReadLine(fp, l)) {
            if (l.size() > 2 && l.front() == '[' && l.back() == ']')
                m_colls.push_back({ l.substr(1, l.size() - 2), {} });
            else if (!l.empty() && !m_colls.empty())
                m_colls.back().keys.push_back(l);
        }
        fclose(fp);
    }
    void Menu::SaveCollections() {
        EnsureUserConfigDir();
        cfg::Writer fp(GetUserConfigPath("collections.txt"));
        if (!fp) return;
        for (const auto &c : m_colls) {
            if (c.playlist) continue;
            fprintf(fp, "[%s]\n", c.name.c_str());
            for (const auto &k : c.keys) fprintf(fp, "%s\n", k.c_str());
        }
    }
    int Menu::CollIndex(const std::string &name) const {
        if (name.empty()) return -1;
        for (int i = 0; i < (int)m_colls.size(); i++)
            if (m_colls[i].name == name) return i;
        return -1;
    }
    void Menu::OpenCollection(const std::string &name) {
        const std::string was = m_coll_open;
        m_coll_open = name;
        RebuildItems();
        m_cursor = 0;
        m_scroll_pos = 0.0f;
        m_xmb_col = -1; m_xmb_item = 0;
        m_home_placed = name.empty();
        XmbRebuild();
        if (name.empty() && !was.empty()) {     // back out onto the folder
            MenuItem f; f.kind = ItemKind::Collection; f.name = was;
            SelectByKey(ItemKey(f));
        }
    }
    // hidden.txt: one ItemKey per line.
    void Menu::LoadHidden() {
        m_hidden.clear();
        FILE *fp = fopen(GetUserConfigPath("hidden.txt").c_str(), "r");
        if (!fp) return;
        std::string text;
        while (cfg::ReadLine(fp, text)) {
            char *line = text.data();
            if (line[0]) m_hidden.insert(line);
        }
        fclose(fp);
    }
    void Menu::SaveHidden() {
        EnsureUserConfigDir();
        cfg::Writer fp(GetUserConfigPath("hidden.txt"));
        if (!fp) return;
        for (const auto &k : m_hidden) fprintf(fp, "%s\n", k.c_str());
    }
    void Menu::DropHbCustom(const std::string &key) {
        StaleFaces();   // folder faces too
        auto t = m_hb_custom.find(key);
        if (t == m_hb_custom.end()) return;
        if (t->second) m_gfx->FreeImage(t->second);
        m_hb_custom.erase(t);
    }
    std::string Menu::HbStem(const MenuItem &it) const {
        std::string src = it.hb_argv.empty() ? it.hb_path : it.hb_argv;
        while (!src.empty() && (src.back() == '"' || src.back() == ' ')) src.pop_back();
        const size_t slash = src.find_last_of('/');
        std::string stem = slash == std::string::npos ? src : src.substr(slash + 1);
        const size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos && dot > 0) stem.resize(dot);
        for (char &c : stem) c = (char)tolower((unsigned char)c);
        return stem;
    }
    // A homebrew's own picture from kHbCustomDir, matched by the file name of
    // the ROM (shortcuts) or the .nro. Loaded once on first sight.
    // ponytail: decoded on the main thread; a huge grid costs one frame once.
    SDL_Texture *Menu::HbCustomIcon(const MenuItem &it) {
        if (m_hb_custom_files.empty()) return nullptr;
        const std::string key = ItemKey(it);
        auto f = m_hb_custom.find(key);
        if (f != m_hb_custom.end()) return f->second;
        SDL_Texture *tex = nullptr;
        auto file = m_hb_custom_files.find(HbStem(it));
        if (file != m_hb_custom_files.end())
            {
                const std::string path = std::string(kHbCustomDir) + file->second;
                tex = m_hb_icons.Plain() ? m_gfx->LoadImage(path.c_str())
                                         : m_hb_icons.LoadAs(SDL_IOFromFile(path.c_str(), "rb"), 256);
            }
        m_hb_custom[key] = tex;
        return tex;
    }
    // Whether its picture is still being loaded: not the same as having none.
    bool Menu::ArtComing(const MenuItem &it) {
        if (it.kind == ItemKind::Game)     return !m_icons.Known(it.app_id);
        if (it.kind == ItemKind::Homebrew) return !HbCustomIcon(it) && !m_hb_icons.Known(it.hb_icon);
        return false;
    }
    // The pictures a row will need next, a few either side of what it shows.
    void Menu::HomeAhead(int first, int last) {
        const std::vector<int> &r = m_home_row[0];
        for (int k = 1; k <= 3; k++)
            for (const int i : { last + k, first - k })
                if (i >= 0 && i < (int)r.size() && m_items[r[i]].kind != ItemKind::Collection) ItemArt(m_items[r[i]]);
    }
    SDL_Texture *Menu::ItemArt(const MenuItem &it) {
        if (it.kind == ItemKind::Game)     return m_icons.Get(it.app_id);
        if (it.kind == ItemKind::Homebrew) {
            if (SDL_Texture *c = HbCustomIcon(it)) return c;
            return m_hb_icons.Get(it.hb_icon);
        }
        if (it.kind != ItemKind::Collection) return nullptr;
        auto f = m_folder_art.find(it.name);
        if (f == m_folder_art.end()) return nullptr;
        FolderArt &fa = f->second;
        // Rebuilt when another member's icon has streamed in (or the theme's
        // plate changed), so the face fills in rather than staying half empty.
        // Where the games inside are drawn by their box art (Flow, the tall
        // Shelf), the folder is made of that art too, so it shows what the
        // folder holds (issue #23); the face is drawn as tall as a box, which
        // gives each cell a box's shape. A member without its cover yet keeps
        // its icon.
        const bool boxes = m_ui_mode == UiMode::Flow || (m_ui_mode == UiMode::Shelf && m_shelf_vertical);
        const SDL_Color plate = IconPlate(m_theme.Current(), 255);
        const bool same_plate = fa.plate.r == plate.r && fa.plate.g == plate.g &&
                                fa.plate.b == plate.b;
        // A finished face leaves its members' pictures alone: a page of folders
        // asks for more of them than the icon cache holds, and they would push
        // each other out and load again every frame. Whatever changes a picture
        // calls StaleFaces.
        if (fa.done && same_plate && boxes == (fa.covers >= 0)) return fa.tex;
        if (boxes && m_face_slot.empty()) m_face_slot = it.name;
        const bool turn = boxes && m_face_slot == it.name;
        if (boxes && !turn && fa.tex && fa.have > 0 && same_plate && fa.covers >= 0) return fa.tex;   // good enough till then
        SDL_Texture *src[4]; float shape[4]; int n = 0, covers = boxes ? 0 : -1;
        bool done = true;
        for (const auto &m : fa.peek) {
            SDL_Texture *s = turn ? FlowCover(m) : nullptr;
            const int had = covers;
            if (s) covers++;
            else {
                s = ItemArt(m);
                const bool game = m.kind == ItemKind::Game;
                if (game && boxes && !m_covers.count(m.app_id)) done = false;   // its cover may still come
                if (!s && !(game ? m_icons.Known(m.app_id) : m_hb_icons.Known(m.hb_icon))) done = false;
            }
            if (!s) continue;
            shape[n] = m.kind == ItemKind::Homebrew && !HbCustomIcon(m) ? m_hb_icons.Stretch(m.hb_icon) : 1.0f;
            if (boxes) shape[n] = covers > had ? 1.0f : shape[n] * kFlowHalf / kFlowDefaults[0];
            src[n++] = s;
        }
        if (n > 0 && (n > fa.have || covers != fa.covers || !same_plate || !fa.tex)) {
            if (fa.tex) m_gfx->FreeImage(fa.tex);
            fa.tex = m_gfx->Mosaic(src, n, 256, plate, shape);
            fa.have = n; fa.plate = plate; fa.covers = covers;
        }
        fa.done = done && n == fa.have;
        if (fa.done) {
            fa.plate = plate; fa.covers = covers;       // of no pictures, too
            if (turn) m_face_slot.clear();              // the next folder's turn
        }
        return fa.tex;
    }
    void Menu::StaleFaces() {
        for (auto &kv : m_folder_art) { kv.second.have = 0; kv.second.done = false; }
    }
    void Menu::KeepFaceCovers(std::unordered_set<u64> &ids) const {
        const auto f = m_folder_art.find(m_face_slot);
        if (f == m_folder_art.end() || f->second.done) return;
        for (const auto &m : f->second.peek) ids.insert(m.app_id);
    }
    // Homebrew favourites are kept as .nro paths, one per line.
    bool Menu::IsHbFavourite(const std::string &path) const {
        return std::find(m_hb_favs.begin(), m_hb_favs.end(), path) != m_hb_favs.end();
    }
    void Menu::ToggleHbFavourite(const std::string &path) {
        auto it = std::find(m_hb_favs.begin(), m_hb_favs.end(), path);
        if (it != m_hb_favs.end()) m_hb_favs.erase(it);
        else                       m_hb_favs.push_back(path);
        SaveHbFavourites();
    }
    void Menu::LoadHbFavourites() {
        m_hb_favs.clear();
        FILE *fp = fopen(GetUserConfigPath("hb_favourites.txt").c_str(), "r");
        if (!fp) return;
        std::string text;
        while (cfg::ReadLine(fp, text)) {
            char *line = text.data();
            if (line[0]) m_hb_favs.push_back(line);
        }
        fclose(fp);
    }
    void Menu::SaveHbFavourites() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("hb_favourites.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        for (auto &p : m_hb_favs) fprintf(fp, "%s\n", p.c_str());
    }
    void Menu::LoadSort() {
        FILE *fp = fopen(GetUserConfigPath("sort.txt").c_str(), "r");
        if (!fp) return;
        int v = 0;
        if (fscanf(fp, "%d", &v) == 1 && v >= 0 && v < (int)SortMode::Count)
            m_sort = (SortMode)v;
        fclose(fp);
    }
    void Menu::SaveSort() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("sort.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        fprintf(fp, "%d\n", (int)m_sort);
    }
    // The coverflow, Deck's covers and Metro's cards show games alone.
    bool Menu::SearchListsEntries() const {
        return m_ui_mode != UiMode::Metro && m_ui_mode != UiMode::Flow && m_ui_mode != UiMode::Deck;
    }

    // Search opens the menu's own keyboard - no applet round trip, so the list
    // is still on screen behind it and coming back is a frame, not a relaunch.
    void Menu::OpenSearch() {
        m_kb_purpose = sl::smi::Kb_Search;
        m_kb_text    = m_search;      // seeded, so refining beats retyping
        m_kb_row = 0; m_kb_col = 0; m_kb_upper = false;
        m_screen = Screen::Keyboard;
    }

    // Stable per-entry key for the custom order: games by title id, homebrew by
    // .nro path, system shortcuts by kind. Kept text so order.txt is one key/line.
    std::string Menu::ItemKey(const MenuItem &it) const {
        char b[40];
        switch (it.kind) {
            case ItemKind::Game:
                snprintf(b, sizeof(b), "g%016llX", (unsigned long long)it.app_id);
                return b;
            case ItemKind::Homebrew:
                // Every ROM in a playlist runs the same core, so the .nro alone
                // would give a whole library one shared key - and with it one
                // shared favourite, name and place in the custom order. The
                // argv is what actually distinguishes them.
                return "h" + (it.hb_argv.empty() ? it.hb_path : it.hb_argv);
            case ItemKind::WidgetTile:
                return "w" + it.name;
            case ItemKind::Collection:
                return "c" + it.name;
            default:
                snprintf(b, sizeof(b), "s%d", (int)it.kind);
                return b;
        }
    }
    void Menu::SelectByKey(const std::string &key) {
        for (int i = 0; i < (int)m_items.size(); i++)
            if (ItemKey(m_items[i]) == key) {
                m_cursor = i;
                m_scroll_pos = (float)i;
                m_grid_scroll = (float)std::min(std::max(0, TileRowOf(i) - 1),
                                                TileMaxScroll());
                XmbSyncFromCursor();
                return;
            }
    }
    void Menu::LoadOrder() {
        m_order.clear();
        FILE *fp = fopen(GetUserConfigPath("order.txt").c_str(), "r");
        if (!fp) return;
        std::string text;
        while (cfg::ReadLine(fp, text)) {
            char *line = text.data();
            if (line[0]) m_order.push_back(line);
        }
        fclose(fp);
    }
    void Menu::SaveOrder() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("order.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        for (auto &k : m_order) fprintf(fp, "%s\n", k.c_str());
    }
    // Reorder the held entry one slot in the given direction, swapping with the
    // adjacent entry (any kind), then persist. Keeps the cursor on the moved item.
    void Menu::MoveSelected(int dir) {
        if (!m_move_mode || m_move_key.empty()) return;
        int cur = -1;
        for (int i = 0; i < (int)m_items.size(); i++)
            if (ItemKey(m_items[i]) == m_move_key) { cur = i; break; }
        const int nb = cur + dir;
        if (cur < 0 || nb < 0 || nb >= (int)m_items.size()) return;

        // Seed m_order from the full current arrangement the first time, so the
        // ranking is complete (a single move is otherwise ambiguous).
        if (m_order.empty())
            for (auto &it : m_items) m_order.push_back(ItemKey(it));

        auto pos = [&](const std::string &key) {
            for (int i = 0; i < (int)m_order.size(); i++) if (m_order[i] == key) return i;
            m_order.push_back(key); return (int)m_order.size() - 1;
        };
        std::swap(m_order[pos(m_move_key)], m_order[pos(ItemKey(m_items[nb]))]);
        RebuildItems();
        SelectByKey(m_move_key);   // keep the cursor on the moved entry
    }
    bool Menu::SelectApp(u64 app_id) {
        for (int i = 0; i < (int)m_items.size(); i++) {
            if (m_items[i].kind == ItemKind::Game && m_items[i].app_id == app_id) {
                m_cursor = i;
                m_scroll_pos = (float)i;
                m_grid_scroll = (float)std::min(std::max(0, TileRowOf(i) - 1),
                                                TileMaxScroll());
                XmbSyncFromCursor();
                return true;
            }
        }
        return false;
    }
    // The list again, with the cursor, the open options and a held entry on the
    // one they were on: the rows can come in at any moment, and by position they
    // would all be left pointing at a neighbour.
    void Menu::RebuildKeep() {
        // Before anyone has touched anything the menu opens on its first entry,
        // whatever that turns out to be.
        if (!m_used && m_cursor == 0) { RebuildItems(); return; }
        const std::string key = m_cursor >= 0 && m_cursor < (int)m_items.size() ? ItemKey(m_items[m_cursor]) : std::string();
        std::string deck;
        if (m_screen == Screen::DeckLibrary) {   // has a cursor of its own
            std::vector<int> lib;
            DeckLibraryList(lib);
            if (m_deck_lib_cursor >= 0 && m_deck_lib_cursor < (int)lib.size()) deck = ItemKey(m_items[lib[m_deck_lib_cursor]]);
        }
        const float list = m_scroll_pos - (float)m_cursor, xmb = m_xmb_item_scroll - (float)m_xmb_item, grid = m_grid_scroll;
        RebuildItems();
        if (!key.empty()) SelectByKey(key);
        // Now in no column (NXE's home shows one game): back to what the bar is on.
        if (XmbModel() && m_screen == Screen::Main) XmbApplyCursor();
        const bool there = !key.empty() && m_cursor < (int)m_items.size() && ItemKey(m_items[m_cursor]) == key;
        if (there) {   // where it was on the screen, too, or part way there
            m_scroll_pos = std::max(0.0f, (float)m_cursor + list);
            m_xmb_item_scroll = std::max(0.0f, (float)m_xmb_item + xmb);
            m_grid_scroll = std::clamp(grid, 0.0f, (float)TileMaxScroll());
        }
        if (m_options_open && !there) { m_options_open = false; m_options_sub = Sub_None; }
        if (m_move_mode && !m_items.empty()) SelectByKey(m_move_key);
        if (!deck.empty()) {
            std::vector<int> lib;
            DeckLibraryList(lib);
            for (int i = 0; i < (int)lib.size(); i++) if (ItemKey(m_items[lib[i]]) == deck) { m_deck_lib_cursor = i; break; }
        }
        if (there && m_screen == Screen::MetroGames) {   // so does that one
            std::vector<int> lib;
            MetroLibList(lib);
            const auto at = std::find(lib.begin(), lib.end(), m_cursor);
            if (at != lib.end()) m_metro_lib_cur = (int)(at - lib.begin());
        }
    }
    void Menu::SetApps(std::vector<AppEntry> apps) {
        m_apps = std::move(apps);
        m_play_dirty = true;   // new/removed titles -> re-query their play stats
        m_art_warm_queued = false;   // and warm the art of any new ones
        RebuildKeep();
        // Drop the cursor onto the suspended game so it's one button away. Only
        // mark it done once the jump actually lands - the game may not be in the
        // first (cached) list yet (e.g. a gamecard just inserted), and we want to
        // retry on the next SetApps once it shows up.
        if (m_suspended != 0 && !m_jumped_to_suspended && SelectApp(m_suspended))
            m_jumped_to_suspended = true;
    }
    // X > Uninstall, after the dialog said yes. The same call Goldleaf uses to
    // remove a game with its update and DLC. ns deletes save data only through
    // its own separate commands, which this does not call.
    void Menu::UninstallGame() {
        const u64 id = m_uninstall_app;
        m_uninstall_app = 0;
        const Result rc = nsDeleteApplicationCompletely(id);
        if (R_FAILED(rc)) {
            char msg[64];
            snprintf(msg, sizeof(msg), "%s (0x%X)", T("Could not uninstall"), (unsigned)rc);
            SetStatus(msg);
            return;
        }
        // Drop it now; the periodic record check would only catch up later.
        std::erase_if(m_apps, [id](const AppEntry &a) { return a.app_id == id; });
        m_play_dirty = true;
        const int keep = m_cursor;
        RebuildItems();
        if (!m_items.empty()) m_cursor = std::min(keep, (int)m_items.size() - 1);
        SetStatus(T("Uninstalled"));
    }
    void Menu::SetSuspendedApp(u64 app_id) { m_suspended = app_id; }
    void Menu::ClearSuspendedApp()          { m_suspended = 0; }
    // Settings (text alignment) + custom names
    void Menu::LoadSettings() {
        FILE *fp = fopen(GetUserConfigPath("settings.txt").c_str(), "r");
        if (!fp) return;
        std::string text;
        while (cfg::ReadLine(fp, text)) {
            const char *line = text.c_str();
            int v = 0;
            if (sscanf(line, "align=%d", &v) == 1 && v >= 0 && v <= 2)
                m_align = (TextAlign)v;
            else if (sscanf(line, "ui_mode=%d", &v) == 1 &&
                     v >= 0 && v < (int)UiMode::Count)
                m_ui_mode = (UiMode)v == UiMode::Cover ? UiMode::Line : (UiMode)v;
            else if (sscanf(line, "antialias=%d", &v) == 1)
                m_antialias = (v != 0);
            else if (sscanf(line, "tile_cols=%d", &v) == 1)
                m_tile_cols = std::min(std::max(kTileColsMin, v), kTileColsMax);
            else if (sscanf(line, "tile_rows=%d", &v) == 1)
                m_tile_rows = std::min(std::max(kTileRowsMin, v), kTileRowsMax);
            else if (sscanf(line, "list_icons=%d", &v) == 1)
                m_list_icons = (v != 0);
            else if (sscanf(line, "shelf_vertical=%d", &v) == 1)
                m_shelf_vertical = (v != 0);
            else if (sscanf(line, "shelf_ps=%d", &v) == 1)
                m_shelf_ps = (v != 0);
            else if (sscanf(line, "xmb_ps3=%d", &v) == 1)
                m_xmb_ps3 = (v != 0);
            else if (sscanf(line, "tile_names=%d", &v) == 1)
                m_tile_names = (v != 0);
            else if (sscanf(line, "metro_theme=%d", &v) == 1)
                m_metro_themed = (v != 0);
            else if (sscanf(line, "nxe_theme=%d", &v) == 1)
                m_nxe_themed = (v != 0);
            else if (unsigned c; sscanf(line, "nxe_tint=%x", &c) == 1)
                m_nxe_tint = SDL_Color{ (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255 };
            else if (sscanf(line, "mii_pick=%d", &v) == 1) m_mii_pick = v < 0 ? 0 : v;
            else if (unsigned c; sscanf(line, "nxe_icon=%x", &c) == 1)
                m_nxe_icon = SDL_Color{ (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255 };
            else if (int c, z, b, r, n; sscanf(line, "line_style=%d,%d,%d,%d,%d", &c, &z, &r, &b, &n) == 5) {
                m_ln_colors  = std::clamp(c, 0, (int)LC_Count - 1);
                m_ln_size    = std::clamp(z, 0, 2);
                m_ln_round   = r != 0;
                m_ln_buttons = std::clamp(b, 0, 2);
                m_ln_names   = n != 0;
            }
            else if (sscanf(line, "entropy_filter=%d", &v) == 1) m_ent_filter = (v != 0);
            else if (sscanf(line, "entropy_dither=%d", &v) == 1) m_ent_dither = (v != 0);
            else if (strncmp(line, "entropy_theme=", 14) == 0 || strncmp(line, "entropy_sky=", 12) == 0) {
                std::string &dst = line[8] == 't' ? m_ent_theme : m_ent_sky;
                dst = strchr(line, '=') + 1;
                while (!dst.empty() && (dst.back() == '\n' || dst.back() == '\r')) dst.pop_back();
            }
            else if (sscanf(line, "backdrop=%d", &v) == 1 && v >= 0 && v <= 2)
                m_backdrop = (Backdrop)v;
            else if (sscanf(line, "launch_anim=%d", &v) == 1) m_launch_anim = (v != 0);
            else if (sscanf(line, "wrap_nav=%d", &v) == 1)
                m_wrap_nav = (v != 0);
            else if (sscanf(line, "show_hints=%d", &v) == 1)
                m_show_hints = (v != 0);
            else if (sscanf(line, "show_counter=%d", &v) == 1)
                m_show_counter = (v != 0);
            else if (sscanf(line, "collections=%d", &v) == 1)
                m_collections = (v != 0);
            else if (sscanf(line, "retroarch=%d", &v) == 1)
                m_retroarch = (v != 0);
            else if (sscanf(line, "sgdb=%d", &v) == 1)
                m_sgdb_enabled = (v != 0);
            else if (sscanf(line, "tdb_region=%d", &v) == 1)
                m_tdb_region = std::clamp(v, 0, kTdbRegionCount - 1);
            else if (sscanf(line, "check_updates=%d", &v) == 1)
                m_check_updates = (v != 0);
            else if (sscanf(line, "online_count=%d", &v) == 1)
                m_online_count = (v != 0);
            else if (sscanf(line, "discord_alerts=%d", &v) == 1)
                m_discord_alerts = (v != 0);
            else if (sscanf(line, "discord_game_alerts=%d", &v) == 1)
                m_discord_game_alerts = (v != 0);
            else if (strncmp(line, "skin_blades=", 12) == 0 || strncmp(line, "skin_nxe=", 9) == 0) {
                std::string &dst = line[5] == 'b' ? m_skin_blades : m_skin_nxe;
                dst = strchr(line, '=') + 1;
                while (!dst.empty() && (dst.back() == '\n' || dst.back() == '\r')) dst.pop_back();
                if (dst.find('/') != std::string::npos || dst == "..") dst.clear();   // a folder name, nothing more
            }
            else if (strncmp(line, "discord_sound=", 14) == 0) {
                m_discord_sound = line + 14;
                while (!m_discord_sound.empty() && (m_discord_sound.back() == '\n' || m_discord_sound.back() == '\r'))
                    m_discord_sound.pop_back();
            }
            else if (sscanf(line, "discord_rpc=%d", &v) == 1)
                m_discord_rpc = (v != 0);
            else if (sscanf(line, "usb_mtp=%d", &v) == 1)
                m_usb_mtp = (v != 0);
            else if (sscanf(line, "welcome=%d", &v) == 1)
                m_welcome_enabled = (v != 0);
            else if (strncmp(line, "lang=", 5) == 0) {
                char code[8] = {};
                if (sscanf(line + 5, "%7s", code) == 1) {
                    // Only accept a code we actually offer; anything else (a
                    // hand-edited file, a language dropped from a later build)
                    // falls back to following the console.
                    for (int i = 0; i < kLangN; i++) {
                        if (strcmp(code, kLangs[i].code) != 0) continue;
                        m_lang_idx = i;
                        strncpy(m_lang, code, sizeof(m_lang) - 1);
                        m_lang[sizeof(m_lang) - 1] = '\0';
                        break;
                    }
                }
            }
        }
        fclose(fp);

        // Apply whatever we ended up with. Harmless when it is "auto": that is
        // exactly what main() already asked for at startup.
        LocaleInit(m_lang);
    }
    void Menu::SaveSettings() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("settings.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        fprintf(fp, "align=%d\n", (int)m_align);
        fprintf(fp, "ui_mode=%d\n", (int)m_ui_mode);
        fprintf(fp, "antialias=%d\n", m_antialias ? 1 : 0);
        fprintf(fp, "tile_cols=%d\n", m_tile_cols);
        fprintf(fp, "tile_rows=%d\n", m_tile_rows);
        fprintf(fp, "list_icons=%d\n", m_list_icons ? 1 : 0);
        fprintf(fp, "shelf_vertical=%d\n", m_shelf_vertical ? 1 : 0);
        fprintf(fp, "shelf_ps=%d\n", m_shelf_ps ? 1 : 0);
        fprintf(fp, "xmb_ps3=%d\n", m_xmb_ps3 ? 1 : 0);
        fprintf(fp, "tile_names=%d\n", m_tile_names ? 1 : 0);
        fprintf(fp, "metro_theme=%d\n", m_metro_themed ? 1 : 0);
        fprintf(fp, "mii_pick=%d\n", m_mii_pick);
        fprintf(fp, "nxe_theme=%d\nnxe_tint=%02x%02x%02x\nnxe_icon=%02x%02x%02x\n", m_nxe_themed ? 1 : 0,
                m_nxe_tint.r, m_nxe_tint.g, m_nxe_tint.b, m_nxe_icon.r, m_nxe_icon.g, m_nxe_icon.b);
        // Tells the daemon to capture the game on HOME (see HomeFrameFlag):
        // only Metro shows it, and the capture costs the HOME press time.
        if (m_ui_mode == UiMode::Metro) { if (FILE *ff = fopen(sl::smi::HomeFrameFlag, "w")) fclose(ff); }
        else remove(sl::smi::HomeFrameFlag);
        fprintf(fp, "backdrop=%d\n", (int)m_backdrop);
        fprintf(fp, "line_style=%d,%d,%d,%d,%d\n", m_ln_colors, m_ln_size, m_ln_round ? 1 : 0, m_ln_buttons, m_ln_names ? 1 : 0);
        fprintf(fp, "launch_anim=%d\nwrap_nav=%d\n", m_launch_anim ? 1 : 0, m_wrap_nav ? 1 : 0);
        fprintf(fp, "entropy_theme=%s\nentropy_sky=%s\nentropy_filter=%d\nentropy_dither=%d\n", m_ent_theme.c_str(), m_ent_sky.c_str(),
                m_ent_filter ? 1 : 0, m_ent_dither ? 1 : 0);
        fprintf(fp, "show_hints=%d\n", m_show_hints ? 1 : 0);
        fprintf(fp, "show_counter=%d\n", m_show_counter ? 1 : 0);
        fprintf(fp, "collections=%d\n", m_collections ? 1 : 0);
        fprintf(fp, "retroarch=%d\n", m_retroarch ? 1 : 0);
        fprintf(fp, "check_updates=%d\n", m_check_updates ? 1 : 0);
        fprintf(fp, "online_count=%d\n", m_online_count ? 1 : 0);
        fprintf(fp, "discord_alerts=%d\n", m_discord_alerts ? 1 : 0);
        fprintf(fp, "discord_game_alerts=%d\n", m_discord_game_alerts ? 1 : 0);
        fprintf(fp, "discord_rpc=%d\n", m_discord_rpc ? 1 : 0);
        fprintf(fp, "discord_sound=%s\n", m_discord_sound.c_str());
        fprintf(fp, "skin_blades=%s\n", m_skin_blades.c_str());
        fprintf(fp, "skin_nxe=%s\n", m_skin_nxe.c_str());
        fprintf(fp, "usb_mtp=%d\n", m_usb_mtp ? 1 : 0);
        fprintf(fp, "tdb_region=%d\n", m_tdb_region);
        fprintf(fp, "sgdb=%d\n", m_sgdb_enabled ? 1 : 0);
        fprintf(fp, "welcome=%d\n", m_welcome_enabled ? 1 : 0);
        fprintf(fp, "lang=%s\n", m_lang);
    }
    void Menu::LoadNames() {
        m_names.clear();
        FILE *fp = fopen(GetUserConfigPath("names.txt").c_str(), "r");
        std::string text;
        while (fp && cfg::ReadLine(fp, text)) {
            char *line = text.data();
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            u64 id = strtoull(line, nullptr, 16);
            if (id && eq[1]) m_names.emplace_back(id, std::string(eq + 1));
        }
        if (fp) fclose(fp);
        // Homebrew has no title id, so its renames go by ItemKey: "key<TAB>name".
        m_hb_names.clear();
        if (FILE *hp = fopen(GetUserConfigPath("hb_names.txt").c_str(), "r")) {
            std::string text;
            while (cfg::ReadLine(hp, text)) {
                char *hl = text.data();
                char *tab = strchr(hl, '\t');
                if (tab && tab[1]) { *tab = '\0'; m_hb_names[hl] = tab + 1; }
            }
            fclose(hp);
        }
    }
    // boxes.txt: "key<TAB>box", the box one of kBoxNames.
    void Menu::LoadBoxes() {
        m_boxes.clear();
        FILE *fp = fopen(GetUserConfigPath("boxes.txt").c_str(), "r");
        if (!fp) return;
        std::string line;
        while (cfg::ReadLine(fp, line))
            if (const size_t tab = line.find('\t'); tab != std::string::npos && tab + 1 < line.size())
                m_boxes[line.substr(0, tab)] = line.substr(tab + 1);
        fclose(fp);
    }
    void Menu::SaveBoxes() {
        EnsureUserConfigDir();
        if (cfg::Writer fp(GetUserConfigPath("boxes.txt")); fp)
            for (const auto &b : m_boxes) fprintf(fp, "%s\t%s\n", b.first.c_str(), b.second.c_str());
    }
    void Menu::SaveNames() {
        EnsureUserConfigDir();
        const std::string path = GetUserConfigPath("names.txt");
        cfg::Writer fp(path);
        if (!fp) return;
        for (auto &n : m_names)
            fprintf(fp, "%016llX=%s\n", (unsigned long long)n.first, n.second.c_str());
        if (cfg::Writer hp(GetUserConfigPath("hb_names.txt")); hp) {
            for (auto &n : m_hb_names) fprintf(hp, "%s\t%s\n", n.first.c_str(), n.second.c_str());
        }
    }
    const std::string *Menu::CustomName(u64 app_id) const {
        for (auto &n : m_names)
            if (n.first == app_id) return &n.second;
        return nullptr;
    }
    void Menu::SetCustomName(u64 app_id, const char *name) {
#ifdef SL_QEXT
        qext::RenameTitle(app_id, name);
#endif
        for (auto it = m_names.begin(); it != m_names.end(); ++it) {
            if (it->first == app_id) {
                if (name && name[0]) it->second = name;
                else                 m_names.erase(it); // empty clears the rename
                SaveNames();
                return;
            }
        }
        if (name && name[0]) m_names.emplace_back(app_id, std::string(name));
        SaveNames();
    }
    void Menu::RenameSelected() {
        if (m_items.empty()) return;
        const MenuItem &it = m_items[m_cursor];
        if (it.kind != ItemKind::Game && it.kind != ItemKind::Homebrew) return;
        m_kb_purpose = sl::smi::Kb_RenameGame;
        m_kb_app = it.kind == ItemKind::Game ? it.app_id : 0;   // 0: homebrew, by m_kb_key
        m_kb_key = ItemKey(it);
        m_kb_text = it.name;
        m_kb_row = 0;
        m_kb_col = 0;
        m_kb_upper = false;
        m_screen = Screen::Keyboard;
    }
    // Switch the menu to another account: the settings go with the person, so
    // this re-points the config layer and reads their files back in rather than
    // leaving the previous account's values loaded (which the next save would
    // then write into the new account's folder).
    void Menu::SetUser(AccountUid uid, const char *nickname) {
        m_user = uid;
        strncpy(m_nickname, nickname, 32);
        m_nickname[32] = '\0';

        cfg::SetUser(m_user);
        cfg::NoteNickname(m_nickname);
        // The last account's picture goes with it (MetroAvatar loads the new one).
        if (m_metro_avatar) m_gfx->FreeImage(m_metro_avatar);
        m_metro_avatar = nullptr;
        m_metro_avatar_tried = false;
        // The daemon launches games as this user; without this a switched
        // account still played on the previous one's saves.
        sl::smi::SendMenuCommand(sl::smi::SystemMessage::SetSelectedUser,
                                 sl::smi::PayloadSetUser{ m_user });

        m_theme.Load();
        m_theme_cursor = m_theme.CurrentIndex();
        LoadFontConfig();
        LoadFavourites();
        LoadCollections();
        LoadHidden();
        LoadSort();
        LoadOrder();
        LoadTileCfg();
        LoadHbPins();
        LoadHbFavourites();
        LoadSettings();
        LoadSysEntries();
        LoadNames();
        LoadBoxes();
        LoadIconPackSetting();
        LoadFlowConfig();
        RebuildItems();
    }
    void Menu::SetStatus(const char *msg) {
        // Localized; unknown messages pass through.
        snprintf(m_status, sizeof(m_status), "%s", CutUtf8(T(msg), sizeof(m_status) - 1).c_str());
        m_status_tick = armGetSystemTick();
        m_status_secs = 3;
    }

    // Per-user config paths
    // Thin wrappers over sl::menu::cfg so the ten or so call sites in the menu
    // read the same as they always did. The account is chosen once, in main,
    // before the first config file is read; see UserCfg.hpp for what is per
    // account and what stays with the console.
    std::string Menu::GetUserConfigPath(const char *filename) const {
        return cfg::Path(filename);
    }

    void Menu::EnsureUserConfigDir() const {
        cfg::EnsureDir();
    }

    // Ask the daemon to show the keyboard: write a request file, then flag the
    // applet to exit so qlaunch can display swkbd and hand the text back.
    // =========================================================================
    // Input
    // What a press sounds like is decided here, once, rather than scattered
    // through twenty handlers. The handler runs first and the cue is chosen from
    // what it did: an Action that leaves the menu is a confirmation, a handler
    // can ask for one explicitly via m_sfx_confirm (theme saves and the like),
    // anything else that took an A is an ordinary click, and B is always Back.
    //
    // Deciding after the fact is what keeps a launch from playing both a click
    // and a confirmation, which is what happens if each site plays its own.
    void Menu::PlayButtonSfx(Btn b, Action a) {
        switch (a) {
            case Action::LaunchApp:
            case Action::ResumeApp:
            case Action::LaunchHomebrew:
            case Action::LaunchHomebrewApp:
            case Action::PowerSleep:
            case Action::PowerReboot:
            case Action::PowerShutdown:
            case Action::PowerPayload:
            case Action::TerminateApp:
            case Action::FinishSetup:
                m_sfx.Play(audio::Sfx::Confirm);
                return;
            default:
                break;
        }
        if (m_sfx_confirm)   { m_sfx.Play(audio::Sfx::Confirm); return; }
        if (b == Btn::A)     { m_sfx.Play(audio::Sfx::Click);   return; }
        if (b == Btn::B)     { m_sfx.Play(audio::Sfx::Back);    return; }
    }
    // The actual per-screen routing, shared by OnButton (real button presses)
    // and OnTouch (a tap standing in for one). Split out so a tap gets the
    // same PlayButtonSfx() cue a button press does - OnTouch used to call
    // OnButtonMain/OnButtonDeckLibrary/etc directly, which reached the right
    // screen handler but skipped the sound entirely, because PlayButtonSfx()
    // used to be called only here, from what was then OnButton's own body.
    Menu::Action Menu::RouteButton(Btn b, u64 &out_app_id) {
        Action a = Action::None;
        if (m_launch_tick != 0 || m_return_hold) return a;   // on its way out, or not back yet
        m_return = Return::Off;             // a button does not wait for the way back
        if (m_ota != OtaStep::Off)        a = OnButtonUpdate(b);   // over everything, like it is drawn
        else if (m_options_open)          a = OnButtonOptions(b, out_app_id);
        else if (m_dialog != Dialog::None) a = OnButtonDialog(b, out_app_id);
        else switch (m_screen) {
            case Screen::Oobe:          a = OnButtonOobe(b);          break;
            case Screen::Main:          a = OnButtonMain(b, out_app_id); break;
            case Screen::Theming:       a = OnButtonTheming(b);       break;
            case Screen::Themes:        a = OnButtonThemes(b);        break;
            case Screen::ThemeEditor:   a = OnButtonEditor(b);        break;
            case Screen::ColorPicker:   a = OnButtonColorPicker(b);   break;
            case Screen::MiiPicker:     a = OnButtonMiiPicker(b);     break;
            case Screen::Fonts:         a = OnButtonFonts(b);         break;
            case Screen::Widgets:       a = OnButtonWidgets(b);       break;
            case Screen::WidgetOptions: a = OnButtonWidgetOptions(b); break;
            case Screen::Keyboard:      a = OnButtonKeyboard(b);      break;
            case Screen::Music:         a = OnButtonMusic(b);         break;
            case Screen::Homebrew:      a = OnButtonHomebrew(b, out_app_id); break;
            case Screen::Album:         a = OnButtonAlbum(b);         break;
            case Screen::Files:         a = OnButtonFiles(b, out_app_id); break;
#ifdef SL_QEXT
            case Screen::Discord:       a = OnButtonDiscord(b);       break;
#endif
            case Screen::FlowMenu:      a = OnButtonFlowMenu(b, out_app_id); break;
            case Screen::DeckMenu:      a = OnButtonDeckMenu(b, out_app_id); break;
            case Screen::DeckLibrary:   a = OnButtonDeckLibrary(b, out_app_id); break;
            case Screen::DeckNews:      a = OnButtonDeckNews(b);      break;
            case Screen::MetroGames:    a = OnButtonMetroGames(b, out_app_id); break;
            case Screen::FlowSettings:  a = OnButtonFlowSettings(b);  break;
            case Screen::About:         a = OnButtonAbout(b);         break;
            case Screen::Welcome:       a = OnButtonWelcome(b);       break;
            case Screen::SysEntries:    a = OnButtonSysEntries(b);    break;
            case Screen::Network:       a = OnButtonNetwork(b);       break;
            case Screen::Bluetooth:     a = OnButtonBluetooth(b);     break;
            case Screen::CoverPicker:   a = OnButtonCoverPicker(b);   break;
            case Screen::Power:         a = OnButtonPower(b);         break;
            case Screen::Payloads:      a = OnButtonPayloads(b);      break;
        }
        return a;
    }
    Menu::Action Menu::DispatchButton(Btn b, u64 &out_app_id) {
        out_app_id = 0;
        m_used = true;

        // Cleared before each dispatch; a handler raises it when its press earns
        // the confirmation cue rather than the ordinary click.
        m_sfx_confirm = false;

        // Every screen keeps its own cursor, so "the cursor moved" is any of
        // them changing on a direction press while the screen stays the same.
        auto where = [&]() {
            const int c[] = { m_cursor, m_theming_cursor, m_options_cursor, m_dialog_cursor,
                m_net_cursor, m_power_cursor, m_payload_cursor, m_sys_cursor, m_album_cursor,
                m_flow_menu_cursor, m_pick_cursor, m_deck_menu_cursor, m_deck_lib_cursor,
                m_flowset_cursor, m_hb_cursor, m_theme_cursor, m_edit_cursor, m_fm_cursor,
                m_fm_menu_cursor, m_music_cursor, m_widget_cursor, m_widgetopt_cursor,
                m_font_cursor, m_xmb_col, m_xmb_item, m_kb_row, m_kb_col, m_deck_row,
                m_deck_tab, m_deck_card, m_about_scroll, (int)m_screen, (int)m_options_open,
                (int)m_dialog };
            uint64_t h = 1469598103934665603ULL;
            for (int v : c) h = (h ^ (uint32_t)v) * 1099511628211ULL;
            return h;
        };
        const uint64_t before = where();
        const Screen screen_before = m_screen;
        const bool options_before = m_options_open;
        const Dialog dialog_before = m_dialog;

        const Action a = RouteButton(b, out_app_id);

        PlayButtonSfx(b, a);
        const bool dir = b == Btn::Up || b == Btn::Down || b == Btn::Left || b == Btn::Right;
        if (dir && a == Action::None && m_screen == screen_before &&
            m_options_open == options_before && m_dialog == dialog_before && where() != before)
            m_sfx.Play(audio::Sfx::Move);
        return a;
    }

    Menu::Action Menu::OnButton(Btn b, u64 &out_app_id) {
        out_app_id = 0;
        if (m_sd_removed) return Action::None;   // frozen: awaiting reboot
        if (m_boom_state != 0) { BoomReassemble(); return Action::None; }
        if (Locked()) return OnButtonLock(b);
        return DispatchButton(b, out_app_id);
    }

    Menu::Action Menu::OnHomeButton(u64 &out_app_id) {
        out_app_id = 0;
        if (m_sd_removed)                 return Action::None;
        if (Locked())                     return Action::None;
        if (m_launch_tick != 0 || m_return_hold) return Action::None;  // already launching, or not back yet
        m_return = Return::Off;
        if (m_options_open)               return Action::None;
        if (m_dialog != Dialog::None)     return Action::None;

        // Metro: HOME is the Guide button. It brings the Guide up over the
        // dashboard, and a second press goes back to the game, if there is one.
        if (m_ui_mode == UiMode::Metro && m_screen == Screen::Main) {
            if (!m_metro_guide) { MetroOpenGuide(false); return Action::None; }
            if (m_suspended != 0) return Action::ResumeApp;
            m_metro_guide = false;
            return Action::None;
        }
        if (m_ui_mode == UiMode::Deck && m_screen == Screen::Main) {
            m_screen = Screen::DeckMenu;   // same as pressing Minus on this screen
            m_deck_menu_cursor = 0;
            m_sub_scroll = 0;
            return Action::None;
        }
        if (m_suspended != 0) return Action::ResumeApp;
        return Action::None;
    }
    // What an A press on m_items[m_cursor] does, independent of how it was
    // reached - the home screen's own A, or DeckMenu/FlowMenu handing off
    // their own selection to it. See the call site in OnButtonMain for why
    // this is not just inlined there.
    Menu::Action Menu::ActivateSelected(u64 &out_app_id) {
        return ActivateItem(m_items[m_cursor], out_app_id);
    }
    Menu::Action Menu::LaunchTitle(u64 id, const std::string &vita, bool bounce, u64 &out_app_id) {
        m_vita_game = vita;
        bounce = bounce && m_launch_anim;
        // Every Vita game under Vista's icon has that icon's id, so the id alone
        // does not say whether this one is what is running.
        if (m_suspended != 0 && id == m_suspended &&
            (vita.empty() || vita == hb::vista::Started(id))) {
            if (!bounce) return Action::ResumeApp;
            StartLaunchAnim(Action::ResumeApp, id);
            return Action::None;
        }
        if (m_suspended != 0) {
            m_pending_launch = id;
            m_dialog_cursor  = 1;
            m_dialog_title.clear();   // default "Close running application?"
            m_dialog_note.clear();
            m_dialog = Dialog::ConfirmCloseForLaunch;
            return Action::None;
        }
        if (bounce) {
            StartLaunchAnim(Action::LaunchApp, id);
            return Action::None;
        }
        out_app_id = id;
        return Action::LaunchApp;
    }
    Menu::Action Menu::LaunchNro(const std::string &path, const std::string &argv, bool applet,
                                 bool bounce, u64 &out_app_id) {
        if (hb::vista::IsVista(path)) {
            const auto installed = [this](u64 id) {
                return std::any_of(m_apps.begin(), m_apps.end(),
                                   [id](const AppEntry &a) { return a.app_id == id; });
            };
            u64 named = 0;
            for (const auto &a : m_apps)
                if (a.app_id >> 56 == 0x05 && strcasecmp(a.name.c_str(), "Vista") == 0) named = a.app_id;
            const std::string game = hb::vista::GameOf(argv);
            bool own = false;
            const u64 id = hb::vista::TitleFor(game, installed, named, own);
            if (id) return LaunchTitle(id, own ? std::string() : game, bounce, out_app_id);
            if (!game.empty()) {
                m_dialog_title  = T("Vista needs its icon");
                m_dialog_note   = T("Vita games start through Vista's icon on the HOME Menu, and it is not installed. Open vista.nro in Homebrew: Vista offers to install it.");
                m_dialog_cursor = 0;
                m_dialog        = Dialog::CrashReport;   // a one-button notice
                return Action::None;
            }
            applet = true;   // where Vista offers to install its icon
        }
        m_hb_launch_path = path;
        m_hb_launch_argv = argv;
        const Action a = m_hb_donor && !applet ? Action::LaunchHomebrewApp : Action::LaunchHomebrew;
        if (!bounce || !m_launch_anim) return a;
        StartLaunchAnim(a, 0);
        return Action::None;
    }
    // By value: opening some of these rebuilds m_items under it.
    Menu::Action Menu::ActivateItem(MenuItem it, u64 &out_app_id) {

        switch (it.kind) {
            // A live tile is something to look at, not somewhere to go.
            case ItemKind::WidgetTile:
                return Action::None;
            case ItemKind::Game:
                return LaunchTitle(it.app_id, std::string(), true, out_app_id);
            case ItemKind::RandomGame: {
                if (!m_search.empty()) { m_search.clear(); RebuildItems(); }
                const u64 pick = RollRandomGame();   // animates, then lands
                if (pick == 0) { SetStatus("No games to pick from"); return Action::None; }
                return LaunchTitle(pick, std::string(), false, out_app_id);
            }
            case ItemKind::Theming:
                m_screen = Screen::Theming;
                m_theming_cursor = 0;
                m_sub_scroll = 0;
                return Action::None;
            case ItemKind::Themes:
                m_screen = Screen::Themes;
                m_theme_cursor = m_theme.CurrentIndex();
                return Action::None;
            case ItemKind::Fonts:
                m_screen = Screen::Fonts;
                m_font_cursor = m_font_applied;
                return Action::None;
            case ItemKind::Album:
                // Only the SD card's captures are listed here; with captures
                // saved to system memory there are none, so go straight to the
                // system album rather than an empty screen.
                OpenAlbumViewer();
                if (m_album.empty()) { m_screen = Screen::Main; return Action::OpenAlbum; }
                return Action::None;
            case ItemKind::MusicPlayer:  OpenMusicPlayer(false); return Action::None;
            case ItemKind::UserPage:
                if (m_ui_mode == UiMode::NXE) {   // the profile tile opens into its choices
                    m_options_sub = Sub_Profile;
                    BuildOptions();
                    m_options_cursor = 0;
                    m_options_open = true;
                    return Action::None;
                }
                return Action::OpenUserPage;
            case ItemKind::WebBrowser:   return Action::OpenWebBrowser;
#ifdef SL_QEXT
            case ItemKind::Discord:      OpenDiscord(); return Action::None;
#endif
            case ItemKind::MiiEdit:      return Action::OpenMiiEdit;
            case ItemKind::Controllers:  return Action::OpenControllers;
            case ItemKind::HomebrewMenu: OpenHomebrewBrowser(); return Action::None;
            case ItemKind::FileManager:  OpenFileManager(); return Action::None;
            case ItemKind::Homebrew:
                return LaunchNro(it.hb_path, it.hb_argv, false, true, out_app_id);
            // Retired as an entry: Network does this in the menu instead
            // of throwing you into the system applet. The kind itself has
            // to stay - it numbers the saved hide list and it is the icon
            // the XMB Settings column and the OOBE step row borrow - so
            // this stays with it, unreachable.
            case ItemKind::Settings:     return Action::OpenNetConnect;
            case ItemKind::Wifi:
                m_screen = Screen::Network; m_net_cursor = 0; m_sub_scroll = 0;
                RefreshNetwork(true);
                return Action::None;
            case ItemKind::Bluetooth:
                m_screen = Screen::Bluetooth; m_bt_cursor = 0; m_sub_scroll = 0;
                RefreshBluetooth(true);
                return Action::None;
            case ItemKind::Power:        EnterPower(); return Action::None;
            case ItemKind::Collection:   OpenCollection(it.name); return Action::None;
            case ItemKind::GameLibrary:  MetroOpenLib(0); return Action::None;
            case ItemKind::VideoLibrary:
                OpenAlbumViewer(true);
                if (m_album.empty()) { m_screen = Screen::Main; SetStatus(T("No videos")); }
                return Action::None;
        }
        return Action::None;
    }
    Menu::Action Menu::OnButtonMain(Btn b, u64 &out_app_id) {
        // The bounce is playing and the launch is already committed; scrolling
        // away underneath it would animate the wrong case.
        if (m_launch_tick != 0 || m_return_hold) return Action::None;
        // Metro draws its panels whether or not there is anything in the list,
        // so it takes the buttons first; what it does not claim (X, Y, +, B on
        // a search) falls through to the handling every layout shares.
        if (m_ui_mode == UiMode::Metro) {
            Action ma = Action::None;
            if (MetroNav(b, ma, out_app_id)) return ma;
        }
        if (m_items.empty()) {
            if (b == Btn::Plus) EnterPower();
            // A search that matched nothing empties the list, and every other
            // way out of the main screen is an entry in it - so without these
            // two the only thing left on the console is the power menu.
            if (b == Btn::Y) OpenSearch();
            if (b == Btn::B && !m_search.empty()) {
                m_search.clear();
                RebuildItems();
                m_xmb_placed = m_home_placed = false;
                SetStatus(T("Search cleared"));
            } else if (b == Btn::B && !m_coll_open.empty()) {
                OpenCollection("");
            }
            return Action::None;
        }
        // Move mode: the D-pad reorders the held entry instead of navigating.
        if (m_move_mode) {
            // On the tile wall a row is a real row, so up and down have to cross
            // one. Stepping the entry a single slot along the flat list - which
            // is all a 1-D layout needs - just nudged the tile sideways, so an
            // entry could never be moved vertically at all.
            //
            // The distance is whatever the packed layout says (it varies: rows
            // hold different numbers of entries once wide tiles are mixed in),
            // and it is walked one adjacent swap at a time, so everything in
            // between shifts by one exactly as a single press does.
            if (m_ui_mode == UiMode::Grid && (b == Btn::Up || b == Btn::Down)) {
                int cur = -1;
                for (int i = 0; i < (int)m_items.size(); i++)
                    if (ItemKey(m_items[i]) == m_move_key) { cur = i; break; }
                if (cur >= 0) {
                    const int tgt  = TileNeighbour(b == Btn::Up ? 2 : 3);
                    const int step = (tgt > cur) ? +1 : -1;
                    for (int i = cur; i != tgt; i += step) MoveSelected(step);
                }
                return Action::None;
            }
            if ((m_ui_mode == UiMode::Entropy || m_ui_mode == UiMode::Line) && HomeMove(b)) return Action::None;
            if (b == Btn::Left  || b == Btn::Up)   { MoveSelected(-1); return Action::None; }
            if (b == Btn::Right || b == Btn::Down) { MoveSelected(+1); return Action::None; }
            if (b == Btn::A) { m_move_mode = false; SaveOrder(); SetStatus("Order saved"); }
            if (b == Btn::B) { m_move_mode = false; LoadOrder(); RebuildItems(); SelectByKey(m_move_key); }
            return Action::None;
        }
        if (b == Btn::L) m_sfx.Play(audio::Sfx::PageLeft);
        if (b == Btn::R) m_sfx.Play(audio::Sfx::PageRight);
        // Carousel navigation: the selected item is always centred, so we only
        // move the cursor. Scrolling stops at the ends; a *fresh* press (not an
        // auto-repeat) at an end wraps around, so holding the stick can't spin
        // the list endlessly.
        const int last = (int)m_items.size() - 1;
        auto step     = [&](int d) { m_cursor = std::min(std::max(0, m_cursor + d), last); };
        // Wrapping only ever happens on a fresh press, so holding a direction
        // stops at the end instead of looping forever - and it can be turned off
        // entirely under Theming.
        auto wrapNext = [&]() {
            if (m_cursor < last)    m_cursor++;
            else if (m_nav_fresh && m_wrap_nav) { m_cursor = 0;    m_scroll_pos = 0.0f; }
        };
        auto wrapPrev = [&]() {
            if (m_cursor > 0)       m_cursor--;
            else if (m_nav_fresh && m_wrap_nav) { m_cursor = last; m_scroll_pos = (float)last; }
        };

        // Navigation depends on the layout: the text List and the Line cover
        // carousel are 1-D; the Grid moves in two dimensions by whole rows.
        if (m_ui_mode == UiMode::Entropy || m_ui_mode == UiMode::Line) {
            if (HomeNav(b)) return Action::None;
        } else if (m_ui_mode == UiMode::Grid) {
            // Every direction is resolved against the packed tile layout rather
            // than against index arithmetic: with mixed tile widths a row is no
            // longer a fixed number of entries, so "the one above" is a question
            // only the geometry can answer.
            if (b == Btn::Right) { m_cursor = TileNeighbour(1); return Action::None; }
            if (b == Btn::Left)  { m_cursor = TileNeighbour(0); return Action::None; }
            if (b == Btn::Up)    { m_cursor = TileNeighbour(2); return Action::None; }
            if (b == Btn::Down)  { m_cursor = TileNeighbour(3); return Action::None; }
            // Shoulders page by a screenful of rows.
            if (b == Btn::R || b == Btn::L) {
                const int row = TileRowOf(m_cursor)
                              + (b == Btn::R ? TileRowsVis() : -TileRowsVis());
                m_cursor = TileFirstInRow(std::min(std::max(0, row),
                                                   std::max(0, TileRowCount() - 1)));
                return Action::None;
            }
            // Y works the music tile without leaving the wall - the point of a
            // live tile is that you do not have to open it.
            if (b == Btn::Y && m_items[m_cursor].kind == ItemKind::MusicPlayer
                    && m_deferred_joined) {
                m_music.SetEnabled(!m_music.Enabled());
                return Action::None;
            }
        } else if (XmbModel()) {
            // NXE is the same bar on its side: channels run down, cards across.
            if (m_ui_mode == UiMode::NXE)
                b = b == Btn::Up ? Btn::Left : b == Btn::Down ? Btn::Right
                  : b == Btn::Left ? Btn::Up : b == Btn::Right ? Btn::Down : b;
            // Y searches, B clears an active search. A thousand-entry column is
            // not something you scroll to the end of, and the letter jump only
            // helps if you know the first letter.
            if (b == Btn::Y) { OpenSearch(); return Action::None; }
            if (b == Btn::B && !m_search.empty()) {
                m_search.clear();
                RebuildItems();
                m_xmb_placed = false;      // reopen on Games, as a fresh bar does
                SetStatus(T("Search cleared"));
                return Action::None;
            }
            // Cross-media bar: left/right rides the category bar, up/down walks
            // the selected category's column. Both keep m_cursor pointing at the
            // same entry, so A/X and the options overlay need no special case.
            if (m_xmb_cols.empty()) return Action::None;
            if (m_xmb_col < 0) XmbSyncFromCursor();
            if (m_xmb_col < 0) { m_xmb_col = 0; m_xmb_item = 0; }

            const int ncols = (int)m_xmb_cols.size();
            const int ncur  = (int)m_xmb_cols[m_xmb_col].items.size();

            // Columns clamp at the ends like the handheld's: there are only a
            // few and they are all on screen, so wrapping would just disorient.
            if (b == Btn::Right || b == Btn::Left) {
                const int dir = (b == Btn::Right) ? +1 : -1;
                const int next = m_xmb_col + dir;
                if (next >= 0 && next < ncols) {
                    m_xmb_col  = next;
                    // Land on the entry you were last on in that column would be
                    // nice, but the handheld always opens a column at the top.
                    m_xmb_item = 0;
                    m_xmb_item_scroll = 0.0f;
                    XmbApplyCursor();
                }
                return Action::None;
            }
            // The column does wrap on a fresh press: a library can be hundreds
            // of entries long and reaching the end from the top is otherwise a
            // very long hold. Auto-repeat still stops at the ends.
            if (b == Btn::Down) {
                if (m_xmb_item < ncur - 1)   m_xmb_item++;
                else if (m_nav_fresh)      { m_xmb_item = 0; m_xmb_item_scroll = 0.0f; }
                XmbApplyCursor();
                return Action::None;
            }
            if (b == Btn::Up) {
                if (m_xmb_item > 0)          m_xmb_item--;
                else if (m_nav_fresh)      { m_xmb_item = ncur - 1; m_xmb_item_scroll = (float)m_xmb_item; }
                XmbApplyCursor();
                return Action::None;
            }
            // Shoulders page by five everywhere except a shortcut category,
            // where they jump by initial instead. Paging five is useless in a
            // scanned ROM library - reaching the S's from the A's is four
            // hundred presses - but it is the right thing everywhere else: a
            // letter jump only means something in a list that is ordered by
            // name, and Games follows whatever sort mode is set while the
            // system column is a handful of entries in no alphabetical order
            // at all. A non-empty label is exactly "this column is a shortcut
            // category", which is the only list built name-sorted.
            if (b == Btn::R || b == Btn::L) {
                const int dir = (b == Btn::R) ? +1 : -1;
                m_xmb_item = m_xmb_cols[m_xmb_col].label.empty()
                           ? std::min(std::max(0, m_xmb_item + dir * 5), ncur - 1)
                           : XmbLetterJump(dir);
                XmbApplyCursor();
                return Action::None;
            }
        } else if (m_ui_mode == UiMode::Flow) {
            // The shelf holds games only, so navigation walks m_flow_items and
            // maps back to the shared cursor.
            const int fn = (int)m_flow_items.size();
            if (fn > 0) {
                int at = 0;
                for (int i = 0; i < fn; i++)
                    if (m_flow_items[i] == m_cursor) { at = i; break; }
                int delta = 0;
                if (b == Btn::Right || b == Btn::Down) delta = +1;
                if (b == Btn::Left  || b == Btn::Up)   delta = -1;
                if (b == Btn::R) delta = +5;
                if (b == Btn::L) delta = -5;
                if (delta) {
                    // Taking hold of the row with a button stops it coasting,
                    // the same as putting a finger on it. Without this the fling
                    // kept overwriting the cursor and the press did nothing.
                    m_fling_vel = 0.0f;

                    if (m_wrap_nav) {
                        at = (at + delta % fn + fn) % fn;
                    } else {
                        at += delta;
                        if (at < 0) at = 0;
                        if (at > fn - 1) at = fn - 1;
                    }
                    m_cursor = m_flow_items[at];
                    return Action::None;
                }
            }
            // The Minus menu moves m_cursor onto its own entry, and nothing moves it
            // back. The row then draws box 0, while A activated that menu entry again and X
            // offered its options.
            if ((b == Btn::A || b == Btn::X) && !m_flow_items.empty() &&
                std::find(m_flow_items.begin(), m_flow_items.end(), m_cursor) == m_flow_items.end())
                m_cursor = m_flow_items[0];
            if (b == Btn::Minus) {
                m_screen = Screen::FlowMenu;
                m_flow_menu_cursor = 0;
                m_sub_scroll = 0;
                return Action::None;
            }
        } else if (m_ui_mode == UiMode::Deck) {
            // Deck moves between rows - covers, tabs, cards - so its navigation
            // lives in one place rather than being spread across the direction
            // tests here. Anything it does not claim (A on the cover row) falls
            // through to the shared handling below, which is what launches.
            Action da = Action::None;
            if (DeckNav(b, da, out_app_id)) return da;
        } else if (m_ui_mode == UiMode::Shelf) {
            if (b == Btn::Right || b == Btn::Down) { wrapNext(); return Action::None; }
            if (b == Btn::Left  || b == Btn::Up)   { wrapPrev(); return Action::None; }
            if (b == Btn::R) { step(5);  return Action::None; }
            if (b == Btn::L) { step(-5); return Action::None; }
        } else { // List (text carousel)
            if (b == Btn::Down) { wrapNext(); return Action::None; }
            if (b == Btn::Up)   { wrapPrev(); return Action::None; }
            if (b == Btn::R) { step(5);  return Action::None; }
            if (b == Btn::L) { step(-5); return Action::None; }
        }

        // Whatever m_cursor points to, activated - factored out of the A-press
        // handling below so DeckMenu/FlowMenu (their own A opens whatever their
        // own cursor points to) can call exactly this and nothing else. They
        // used to call OnButtonMain(Btn::A, ...) itself, which re-enters the
        // Deck/Flow mode-routing above this point too - and that routing reads
        // m_deck_row/m_flow_menu_cursor-style state left over from whatever the
        // row/tab layout was doing before the side menu opened, so the same
        // press could silently be swallowed by that instead of ever reaching
        // here, or worse, mutate that unrelated state as a side effect.
        if (b == Btn::A) return ActivateSelected(out_app_id);

        // Y searches in every layout that does not claim it above (XMB has its
        // own, Deck opens the library, the Grid's music tile plays/pauses).
        if (b == Btn::Y) { OpenSearch(); return Action::None; }
        if (b == Btn::B && !m_search.empty()) {
            m_search.clear();
            RebuildItems();
            m_home_placed = false;
            SetStatus(T("Search cleared"));
            return Action::None;
        }
        if (b == Btn::B && !m_coll_open.empty()) { OpenCollection(""); return Action::None; }

        if (b == Btn::X) {
            m_options_sub = Sub_None;
            BuildOptions();
            m_options_cursor = 0;
            if (!m_options.empty()) m_options_open = true;
            return Action::None;
        }
        if (b == Btn::Plus) { EnterPower(); return Action::None; }
        return Action::None;
    }
    // Widgets that are not already on the wall.
    int Menu::UnplacedWidgets() {
        if (!m_deferred_joined) return 0;
        int n = 0;
        for (int i = 0; i < m_widgets.Count(); i++) {
            widgets::IWidget *w = m_widgets.At(i);
            if (w && !m_tilecfg.count("w" + w->Name())) n++;
        }
        return n;
    }
    void Menu::BuildOptions() {
        m_options.clear();
        if (m_items.empty()) return;

        // A submenu replaces the list rather than nesting a second overlay:
        // same box, same input handling, one flag.
        if (m_options_sub == Sub_Profile) {
            m_options.push_back({ T("Choose your Mii"), OptMiiPick });
#if defined(SL_QEXT) || defined(SL_SIMULATOR)
            m_options.push_back({ T("Switch account"), OptSwitchUser });
#endif
            m_options.push_back({ T("Mii Edit"), OptMiiEdit });
            m_options.push_back({ T("User Page"), OptUserPage });
            return;
        }
        if (m_options_sub == Sub_Widgets) {
            for (int i = 0; i < m_widgets.Count(); i++) {
                widgets::IWidget *w = m_widgets.At(i);
                if (!w || m_tilecfg.count("w" + w->Name())) continue;
                m_options.push_back({ w->Name(), OptAddWidget, i });
            }
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }
        if (m_options_sub == Sub_Collections) {
            const std::string key = ItemKey(m_items[m_cursor]);
            for (int i = 0; i < (int)m_colls.size(); i++) {
                if (m_colls[i].playlist) continue;   // follows the playlist file
                const auto &k = m_colls[i].keys;
                const bool in = std::find(k.begin(), k.end(), key) != k.end();
                m_options.push_back({ std::string(in ? "[x] " : "[ ] ") + m_colls[i].name,
                                      OptCollToggle, i });
            }
            m_options.push_back({ T("New collection"), OptCollNew });
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }

        const MenuItem &it = m_items[m_cursor];
        const bool game = it.kind == ItemKind::Game;
        if (m_options_sub == Sub_Box) {
            const auto own = m_boxes.find(ItemKey(it));
            auto row = [&](const char *name, bool on, int arg) {
                m_options.push_back({ std::string(on ? "[x] " : "[ ] ") + name, OptBox, arg });
            };
            row(T("Automatic"), own == m_boxes.end(), -1);
            for (int i = 0; i < (int)std::size(kBoxNames); i++)
                row(kBoxNames[i], own != m_boxes.end() && own->second == kBoxNames[i], i);
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }
        if (m_options_sub == Sub_Customize) {
            m_options.push_back({ T("Rename"), OptRename });
            m_options.push_back({ T("Choose cover"), OptPickCover });
            m_options.push_back({ T("Choose background"), OptPickHero });
            m_options.push_back({ T("Choose icon"), OptPickIcon });
            if (m_custom_icons.count(it.app_id))
                m_options.push_back({ T("Restore icon"), OptResetIcon });
            for (int i = 0; i < kArtKindN; i++)
                m_options.push_back({ T(kArtKinds[i].label), OptArtFile, i });
            if (HasCustomArt(it.app_id))
                m_options.push_back({ T("Remove custom art"), OptArtReset });
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }
        // Tile options only mean anything on the wall (Grid).
        if (m_options_sub == Sub_Tile) {
            const std::string key = ItemKey(it);
            m_options.push_back({ std::string(T("Tile size: ")) + T(TileSizeLabel(key)), OptTileSize });
            m_options.push_back({ T("Tile colour"), OptTileColor });
            const auto tc = m_tilecfg.find(key);
            if (tc != m_tilecfg.end() && tc->second.has_color)
                m_options.push_back({ T("Default colour"), OptTileReset });
            if (it.kind != ItemKind::WidgetTile)
                m_options.push_back({ std::string(T("Name: ")) +
                                      (TileNameShown(key) ? T("Shown") : T("Hidden")), OptTileName });
            m_options.push_back({ std::string(T("All tile names: ")) +
                                  (m_tile_names ? T("Shown") : T("Hidden")), OptTileNamesAll });
            if (it.kind == ItemKind::WidgetTile)
                m_options.push_back({ T("Remove tile"), OptRemoveWidget });
            // Behind its own list: one line per widget would push everything
            // else off the overlay as soon as a couple of scripts are on the card.
            if (m_deferred_joined && UnplacedWidgets() > 0)
                m_options.push_back({ T("Add widget"), OptAddWidgetMenu });
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }
        if (m_options_sub == Sub_More) {
            if (game)
                m_options.push_back({ m_hb_donor == it.app_id ? T("Homebrew donor (set)")
                                                              : T("Use as homebrew donor"), OptSetDonor });
            m_options.push_back({ std::string(T("Sort: ")) + SortLabel(), OptSort });
            // Pinning lives in the homebrew list (X there); this is the way to it
            // from wherever the cursor is.
            m_options.push_back({ T("Add homebrew"), OptAddHomebrew });
            if (m_ui_mode == UiMode::Entropy) {   // here too, where the icons show what it does
                m_options.push_back({ std::string(T("Icon colour filter")) + ": " + T(m_ent_filter ? "On" : "Off"), OptEntFilter });
                m_options.push_back({ std::string(T("Icon dithering")) + ": " + T(m_ent_dither ? "On" : "Off"), OptEntDither });
            }
            m_options.push_back({ T("Back"), OptSubBack });
            return;
        }

        // The entry's own list: what is used most, the rest one level down.
        // The running game's Close comes first, so X then A closes it.
        if (game && m_suspended != 0 && it.app_id == m_suspended)
            m_options.push_back({ T("Close game"), OptCloseGame });
        if (it.kind == ItemKind::Collection && !m_colls[CollIndex(it.name)].playlist) {
            m_options.push_back({ T("Rename"), OptCollRename });
            m_options.push_back({ T("Delete collection"), OptCollDelete });
        }
        if (game)
            m_options.push_back({ IsFavourite(it.app_id) ? T("Remove from Favourites")
                                                         : T("Add to Favourites"), OptFav });
        if (it.kind == ItemKind::Homebrew) {
            // Both go by the .nro, which a shortcut shares with its whole system.
            if (it.hb_argv.empty()) {
                m_options.push_back({ IsHbFavourite(it.hb_path) ? T("Remove from Favourites")
                                                                : T("Add to Favourites"), OptFav });
                m_options.push_back({ T("Remove from menu"), OptUnpinHb });
            }
            m_options.push_back({ T("Rename"), OptRename });
            m_options.push_back({ T("Choose icon"), OptPickIcon });
            if (m_hb_custom_files.count(HbStem(it)))
                m_options.push_back({ T("Restore icon"), OptResetIcon });
        }
        if (game) m_options.push_back({ T("Customize"), OptCustomMenu });
        if (game || it.kind == ItemKind::Homebrew) {
            // Always offered: making the first folder turns Collections on.
            m_options.push_back({ T("Collections"), OptCollMenu });
            m_options.push_back({ m_hidden.count(ItemKey(it)) ? T("Unhide") : T("Hide"), OptHide });
        }
        if (m_ui_mode != UiMode::Metro)   // whose tiles keep an order of their own
            m_options.push_back({ T("Move"), OptMove });   // any entry can be reordered
        if (m_ui_mode == UiMode::Grid) m_options.push_back({ T("Tile"), OptTileMenu });
        if (m_ui_mode == UiMode::Flow && (game || it.kind == ItemKind::Homebrew))
            m_options.push_back({ T("Box"), OptBoxMenu });
        m_options.push_back({ T("More"), OptMoreMenu });
        // Next to last, not last: the cursor wraps, and Up from the top
        // should land on Cancel rather than here.
        if (game) m_options.push_back({ T("Uninstall"), OptUninstall });
        m_options.push_back({ T("Cancel"), OptDismiss });
    }
    const char *Menu::OptionsTitle() const {
        if (m_options_name) return m_options_name;
        switch (m_options_sub) {
            case Sub_Customize:   return T("Customize");
            case Sub_Tile:        return T("Tile");
            case Sub_Box:         return T("Box");
            case Sub_More:        return T("More");
            case Sub_Profile:     return m_nickname;
            case Sub_Collections: return T("Collections");
            case Sub_Widgets:     return T("Add widget");
            default: break;
        }
        return (m_cursor >= 0 && m_cursor < (int)m_items.size()) ? m_items[m_cursor].name.c_str() : T("Options");
    }
    const char *Menu::SortLabel() const {
        switch (m_sort) {
            case SortMode::TitleAsc:       return T("Title A - Z");
            case SortMode::TitleDesc:      return T("Title Z - A");
            case SortMode::GamecardFirst:  return T("Game card first");
            case SortMode::RecentlyPlayed: return T("Recently played");
            case SortMode::MostPlayed:     return T("Most played");
            default:                       return T("Default");
        }
    }
    Menu::Action Menu::OnButtonOptions(Btn b, u64 &out_app_id) {
        (void)out_app_id;
        int n = (int)m_options.size();
        if (n == 0) { m_options_open = false; return Action::None; }
        if (b == Btn::Down) { m_options_cursor = (m_options_cursor + 1) % n; return Action::None; }
        if (b == Btn::Up)   { m_options_cursor = (m_options_cursor + n - 1) % n; return Action::None; }
        if (b == Btn::B || b == Btn::X) {
            if (m_options_sub == Sub_Profile) { m_options_sub = Sub_None; m_options_open = false; return Action::None; }
            if (m_options_sub != Sub_None) {   // back to the entry's own options
                m_options_sub = Sub_None;
                BuildOptions();
                m_options_cursor = 0;
                return Action::None;
            }
            m_options_open = false;
            return Action::None;
        }
        if (b != Btn::A) return Action::None;

        // Capture the selection before RebuildItems can invalidate references.
        const MenuItem &sel = m_items[m_cursor];
        const bool sel_is_game = (sel.kind == ItemKind::Game);
        const u64  sel_id      = sel.app_id;
        const std::string sel_key  = ItemKey(sel);
        const std::string sel_hb   = sel.hb_path;

        switch (m_options[m_options_cursor].action) {
            case OptFav: {
                bool now_fav;
                if (sel_is_game) { now_fav = !IsFavourite(sel_id);   ToggleFavourite(sel_id); }
                else             { now_fav = !IsHbFavourite(sel_hb); ToggleHbFavourite(sel_hb); }
                RebuildItems();
                SelectByKey(sel_key);   // generic: works for games and homebrew
                SetStatus(now_fav ? "Added to Favourites" : "Removed from Favourites");
                m_options_open = false;
                return Action::None;
            }
            case OptRename:
                m_options_open = false;
                RenameSelected();   // shows the software keyboard, then rebuilds
                return Action::None;
            case OptMove:
                // Custom order only takes effect in Default sort.
                if (m_sort != SortMode::Default) { m_sort = SortMode::Default; SaveSort(); RebuildItems(); }
                if (!m_search.empty()) { m_search.clear(); RebuildItems(); }   // the results are in an order of their own
                m_move_mode = true;
                m_move_key  = sel_key;
                SelectByKey(sel_key);
                SetStatus("Move: D-pad to reorder, A to place");
                m_options_open = false;
                return Action::None;
            case OptUnpinHb:
                ToggleHbPin(sel_hb);   // remove from the main menu
                SetStatus("Removed from menu");
                m_options_open = false;
                return Action::None;
            case OptSetDonor:
                m_hb_donor = (m_hb_donor == sel_id) ? 0 : sel_id;   // toggle
                SaveHbDonor();
                SetStatus(m_hb_donor ? "Homebrew donor set (browser Y: run as app)"
                                     : "Homebrew donor cleared");
                m_options_open = false;
                return Action::None;
            case OptAddHomebrew:
                m_options_open = false;
                OpenHomebrewBrowser();
                return Action::None;
            case OptEntFilter:
            case OptEntDither: {
                bool &on = m_options[m_options_cursor].action == OptEntFilter ? m_ent_filter : m_ent_dither;
                on = !on;
                SaveSettings();
                BuildOptions();   // the new label; the menu stays open
                return Action::None;
            }
            case OptSort:
                m_sort = (SortMode)(((int)m_sort + 1) % (int)SortMode::Count);
                SaveSort();
                RebuildItems();
                SelectByKey(sel_key);
                BuildOptions(); // refresh the sort label, keep the menu open
                if (m_options_cursor >= (int)m_options.size())
                    m_options_cursor = (int)m_options.size() - 1;
                return Action::None;
            case OptPickCover:
            case OptPickIcon:
            case OptPickHero: {
                const int a = m_options[m_options_cursor].action;
                m_options_open = false;
                // Opened from Flow's own menu, B should return there, not to the
                // shelf - the same rule every screen reached that way follows.
                m_from_flow_menu = (m_screen != Screen::Main);
                EnterCoverPicker(a == OptPickIcon ? PickKind::Icon
                                 : a == OptPickHero ? PickKind::Hero : PickKind::Cover);
                return Action::None;
            }
            case OptResetIcon: {
                m_options_open = false;
                if (sel.kind == ItemKind::Homebrew) {
                    auto f = m_hb_custom_files.find(HbStem(sel));
                    if (f != m_hb_custom_files.end()) {
                        remove((std::string(kHbCustomDir) + f->second).c_str());
                        m_hb_custom_files.erase(f);
                    }
                    DropHbCustom(sel_key);
                    SetStatus(T("Icon restored"));
                    return Action::None;
                }
                const u64 id = m_items[m_cursor].app_id;
                char p[64];
                snprintf(p, sizeof(p), "sdmc:/slaunch/icons_custom/%016llX.jpg", (unsigned long long)id);
                remove(p);
                snprintf(p, sizeof(p), "sdmc:/slaunch/icons_custom/%016llX.url", (unsigned long long)id);
                remove(p);
                m_custom_icons.erase(id);
                m_icons.Drop(id);
                StaleFaces();   // folder faces too
                SetStatus(T("Icon restored"));
                return Action::None;
            }
            case OptCloseGame:
                m_options_open = false;
                return Action::TerminateApp;
            case OptTileSize:
                CycleTileSize(sel_key);
                SetStatus(TileSizeLabel(sel_key));
                m_options_open = false;
                return Action::None;
            case OptTileColor: {
                TileCfg &c = TileCfgFor(sel_key);
                // Start from whatever the tile shows now, so the picker opens on
                // the current colour instead of black.
                if (!c.has_color) { c.color = TileColor(m_cursor); c.has_color = true; }
                m_pick_tile = true;
                // No theme preview: this colour is not part of the theme, and
                // re-selecting the theme would only rebuild the wallpaper blur.
                OpenColorPicker(&c.color, Screen::Main, false);
                m_options_open = false;
                return Action::None;
            }
            case OptTileName: {
                // Flip what this tile shows; matching the global setting goes
                // back to following it, so "all names" still reaches this tile.
                TileCfg &c = TileCfgFor(sel_key);
                const bool show = !TileNameShown(sel_key);
                c.name = (show == m_tile_names) ? 0 : (show ? 1 : 2);
                if (c.w == 0 && !c.has_color && c.name == 0) m_tilecfg.erase(sel_key);
                SaveTileCfg();
                m_options_open = false;
                return Action::None;
            }
            case OptTileNamesAll:
                m_tile_names = !m_tile_names;
                // A fresh global choice applies to every tile, so drop the
                // per-tile overrides that would otherwise contradict it.
                for (auto c = m_tilecfg.begin(); c != m_tilecfg.end();) {
                    c->second.name = 0;
                    if (c->second.w == 0 && !c->second.has_color) c = m_tilecfg.erase(c);
                    else ++c;
                }
                SaveTileCfg();
                SaveSettings();
                m_options_open = false;
                return Action::None;
            case OptTileReset: {
                auto c = m_tilecfg.find(sel_key);
                if (c != m_tilecfg.end()) {
                    c->second.has_color = false;
                    // Drop only the entry that carries nothing else, so a widget
                    // tile is not deleted just by resetting its colour.
                    if (c->second.w == 0 && c->second.name == 0) m_tilecfg.erase(c);
                    SaveTileCfg();
                }
                m_options_open = false;
                return Action::None;
            }
            case OptAddWidgetMenu:
            case OptCustomMenu:
            case OptTileMenu:
            case OptMoreMenu: {
                const int a = m_options[m_options_cursor].action;
                m_options_sub = a == OptAddWidgetMenu ? Sub_Widgets : a == OptCustomMenu ? Sub_Customize
                              : a == OptTileMenu ? Sub_Tile : Sub_More;
                BuildOptions();
                m_options_cursor = 0;
                return Action::None;
            }
            case OptBoxMenu: {
                m_options_sub = Sub_Box;
                BuildOptions();
                m_options_cursor = 0;
                for (int i = 0; i < (int)m_options.size(); i++)
                    if (!m_options[i].label.compare(0, 3, "[x]")) m_options_cursor = i;
                return Action::None;
            }
            case OptBox: {
                const int i = m_options[m_options_cursor].arg;
                if (i < 0) m_boxes.erase(sel_key);
                else       m_boxes[sel_key] = kBoxNames[i];
                SaveBoxes();
                m_options_sub  = Sub_None;
                m_options_open = false;   // out of the way of the box
                return Action::None;
            }
            case OptArtFile:
                PickArtFile(m_options[m_options_cursor].arg);
                return Action::None;
            case OptArtReset: {
                char p[96];
                for (const char *k : { "cover", "hero", "shot1", "shot2", "icon", "wrap" })
                    for (const char *ext : kCustomArtExts) {
                        snprintf(p, sizeof(p), "%s/%016llX/%s.%s", kCustomArtDir, (unsigned long long)sel_id, k, ext);
                        remove(p);
                    }
                snprintf(p, sizeof(p), "%s/%016llX", kCustomArtDir, (unsigned long long)sel_id);
                rmdir(p);   // only goes when nothing else is in it
                DropArtFor(sel_id);
                SetStatus(T("Custom art removed"));
                m_options_open = false;
                m_options_sub = Sub_None;
                return Action::None;
            }
            case OptMiiPick:
            case OptSwitchUser:
            case OptMiiEdit:
            case OptUserPage: {
                const int a = m_options[m_options_cursor].action;
                m_options_open = false;
                m_options_sub = Sub_None;
                if (a == OptMiiPick) { OpenMiiPicker(); return Action::None; }
                return a == OptSwitchUser ? Action::SwitchUser : a == OptMiiEdit ? Action::OpenMiiEdit : Action::OpenUserPage;
            }
            case OptSubBack:
                m_options_sub = Sub_None;
                BuildOptions();
                m_options_cursor = 0;
                return Action::None;
            case OptAddWidget:
                AddWidgetTile(m_options[m_options_cursor].arg);
                SetStatus("Widget added");
                m_options_sub  = Sub_None;
                m_options_open = false;
                return Action::None;
            case OptRemoveWidget:
                RemoveWidgetTile(sel.name);
                m_options_open = false;
                return Action::None;
            case OptCollMenu:
                m_options_sub = Sub_Collections;
                BuildOptions();
                m_options_cursor = 0;
                return Action::None;
            case OptCollToggle: {
                const int ci = m_options[m_options_cursor].arg;
                if (ci < 0 || ci >= (int)m_colls.size()) return Action::None;
                auto &k = m_colls[ci].keys;
                auto f = std::find(k.begin(), k.end(), sel_key);
                if (f != k.end()) k.erase(f); else k.push_back(sel_key);
                SaveCollections();
                const int keep = m_options_cursor, at = m_cursor;
                // Filing a game moves it off the top level, and unfiling one
                // may take it out of the open folder: either way it can vanish.
                RebuildItems();
                if (!m_items.empty()) SelectByKey(sel_key);
                if (m_items.empty() || ItemKey(m_items[m_cursor]) != sel_key) {
                    if (!m_items.empty()) m_cursor = std::min(at, (int)m_items.size() - 1);
                    m_options_open = false; m_options_sub = Sub_None;
                    return Action::None;
                }
                BuildOptions();
                m_options_cursor = keep;
                return Action::None;
            }
            case OptHide: {
                const bool was = m_hidden.erase(sel_key) != 0;
                if (!was) m_hidden.insert(sel_key);
                SaveHidden();
                const int keep = m_cursor;
                RebuildItems();
                if (m_show_hidden) SelectByKey(sel_key);
                else if (!m_items.empty()) m_cursor = std::min(keep, (int)m_items.size() - 1);
                SetStatus(was ? T("Unhidden") : T("Hidden - Theming > Show hidden games"));
                m_options_open = false;
                return Action::None;
            }
            case OptCollNew:
                m_kb_purpose = sl::smi::Kb_CollNew;
                m_kb_key  = sel_key;
                m_kb_text.clear();
                m_kb_row = 0; m_kb_col = 0; m_kb_upper = true;
                m_options_sub  = Sub_None;
                m_options_open = false;
                m_screen = Screen::Keyboard;
                return Action::None;
            case OptCollRename:
                m_kb_purpose = sl::smi::Kb_CollRename;
                m_kb_app  = (u64)CollIndex(sel.name);
                m_kb_text = sel.name;
                m_kb_row = 0; m_kb_col = 0; m_kb_upper = false;
                m_options_open = false;
                m_screen = Screen::Keyboard;
                return Action::None;
            case OptCollDelete: {
                const int ci = CollIndex(sel.name);
                if (ci >= 0) { m_colls.erase(m_colls.begin() + ci); SaveCollections(); }
                RebuildItems();
                SetStatus(T("Collection deleted"));
                m_options_open = false;
                return Action::None;
            }
            case OptUninstall:
                m_options_open = false;
                // Never delete the game that is running.
                if (sel_id == m_suspended) { SetStatus(T("Close the game first")); return Action::None; }
                m_uninstall_app = sel_id;
                m_dialog_title  = T("Uninstall this game?");
                m_dialog_note   = sel.name;
                m_dialog_cursor = 1;   // "No" first: this cannot be undone
                m_dialog        = Dialog::ConfirmUninstall;
                return Action::None;
            case OptDismiss:
            default:
                m_options_open = false;
                return Action::None;
        }
    }

    // Theming submenu
    namespace {
        constexpr const char *kUpdateSeen = "sdmc:/slaunch/config/update_seen";
        // The release the home screen last told about.
        std::string UpdateSeen() {
            char last[32] = {};
            if (FILE *fp = fopen(kUpdateSeen, "r")) {
                if (!fgets(last, sizeof(last), fp)) last[0] = '\0';
                fclose(fp);
            }
            last[strcspn(last, "\r\n")] = '\0';
            return last;
        }
    }
    void Menu::UpdateCheckTrampoline(void *self) {
        Menu *m = static_cast<Menu *>(self);
        std::string body;
        if (net::Get("https://api.github.com/repos/etonedemid/slaunch/releases/latest",
                     body, 15)) {
            m->m_upd_checked = true;
            std::string tag = JsonStr(body, "tag_name");
            if (!tag.empty() && CmpVer(tag.c_str(), SL_VERSION) > 0) {
                const std::string zip = ota::ZipUrl(body);
                // The question gives the download size, so work out what changed
                // now - only when it will ask: a plan reads every installed file,
                // and the menu restarts after every game.
                if (CanOta() && !zip.empty() && (m->m_upd_manual || UpdateSeen() != tag)) {
                    ota::Progress pr;
                    std::string err;
                    std::vector<ota::Entry> plan;
                    if (ota::Plan(zip, "sdmc:", plan, pr, err)) {
                        u64 bytes = 0;
                        for (const ota::Entry &e : plan) bytes += e.csize;
                        m->m_upd_bytes = bytes;
                        m->m_upd_plan  = std::move(plan);
                    }
                }
                m->m_upd_latest    = tag;
                m->m_upd_zip       = zip;
                m->m_upd_available = true;
            }
        }
        m->m_upd_done.store(true, std::memory_order_release);
    }
    void Menu::StartUpdateCheck() {
        if ((!m_check_updates && !m_upd_manual) || m_upd_running || m_upd_available || m_upd_checked) return;
        m_upd_tick = armGetSystemTick();
        m_upd_done.store(false, std::memory_order_release);
        if (R_SUCCEEDED(threadCreate(&m_upd_thread, &Menu::UpdateCheckTrampoline, this,
                                     nullptr, 0x10000, 0x3B, -2))) {
            threadStart(&m_upd_thread);
            m_upd_running = true;
        }
    }
    void Menu::PingTrampoline(void *self) {
        Menu *m = static_cast<Menu *>(self);
        // A random id, made once per card: lets the server count consoles
        // instead of menu launches (the menu restarts after every game).
        char id[40] = {};
        if (FILE *fp = fopen(kInstallId, "r")) {
            if (!fgets(id, sizeof(id), fp)) id[0] = '\0';
            fclose(fp);
            id[strcspn(id, "\r\n")] = '\0';
        }
        if (strlen(id) != 32) {
            snprintf(id, sizeof(id), "%016llx%016llx",
                     (unsigned long long)randomGet64(), (unsigned long long)randomGet64());
            if (FILE *fp = fopen(kInstallId, "w")) { fprintf(fp, "%s\n", id); fclose(fp); }
        }
        char body[96];
        snprintf(body, sizeof(body), "id=%s&v=%s", id, SL_VERSION);
        std::string out;
        net::Post(kPingUrl, body, "application/x-www-form-urlencoded", nullptr, out, 8);
        m->m_ping_done.store(true, std::memory_order_release);
    }
    void Menu::PollPing() {
        if (m_ping_running) {
            if (!m_ping_done.load(std::memory_order_acquire)) return;
            threadWaitForExit(&m_ping_thread);
            threadClose(&m_ping_thread);
            m_ping_running = false;
        }
        if (!m_online_count) return;
        const u64 now = armGetSystemTick();
        if (m_ping_tick && now - m_ping_tick < kPingEveryS * armGetSystemTickFreq()) return;
        m_ping_tick = now;
        m_ping_done.store(false, std::memory_order_release);
        if (R_SUCCEEDED(threadCreate(&m_ping_thread, &Menu::PingTrampoline, this,
                                     nullptr, 0x8000, 0x3B, -2))) {
            threadStart(&m_ping_thread);
            m_ping_running = true;
        }
    }
    void Menu::TextAligned(gfx::FontSize fs, int x, int y, SDL_Color c, const std::string &s, int align) {
        if (s.empty()) return;
        const int w = m_gfx->TextWidth(fs, s.c_str());
        if (align == 0)     x -= w / 2;
        else if (align > 0) x -= w;
        m_gfx->Text(fs, x, y, c, s.c_str());
    }
    void Menu::PollUpdateCheck() {
        if (m_upd_running && m_upd_done.load(std::memory_order_acquire)) {
            threadWaitForExit(&m_upd_thread);
            threadClose(&m_upd_thread);
            m_upd_running = false;
        }
        // The menu starts before the console is online after a reboot, so the
        // first check usually finds no network: try again until one gets through.
        if (!m_upd_running && !m_upd_checked &&
            armGetSystemTick() - m_upd_tick > 30 * armGetSystemTickFreq())
            StartUpdateCheck();
        if (m_upd_running) return;   // the fields below are the worker's until it ends
        if (m_upd_manual) {
            if (m_options_open || m_dialog != Dialog::None) return;   // it would open under them
            m_upd_manual = false;
            if (m_upd_available && CanOta() && !m_upd_zip.empty()) { m_upd_told = true; AskUpdate(); }
            else if (m_upd_available) {
                snprintf(m_status, sizeof(m_status), "%s %s", T("Update available:"), m_upd_latest.c_str());
                m_status_tick = armGetSystemTick();
                m_status_secs = 6;
            } else SetStatus(m_upd_checked ? "sLaunch is up to date" : "Could not reach GitHub");
            return;
        }
        // The result used to live only in Theming > About, where nobody saw
        // it. Say it once on the home screen, once per new release: the menu
        // restarts after every game and would nag otherwise.
        if (!m_upd_available || m_upd_told || m_screen != Screen::Main) return;
        if (m_upd_latest == UpdateSeen()) { m_upd_told = true; return; }
        // A build that can update itself asks, once nothing else is open. The
        // release counts as seen when the question is answered, not when it
        // opens: a menu restart (a game started) must not swallow it.
        if (CanOta() && !m_upd_zip.empty()) {
            if (m_dialog == Dialog::None && !m_options_open && m_ota == OtaStep::Off) {
                m_upd_told = true;
                AskUpdate();
            }
            return;
        }
        m_upd_told = true;
        MarkUpdateSeen();
        snprintf(m_status, sizeof(m_status), "%s %s - %s", T("Update available:"),
                 m_upd_latest.c_str(), T("see Theming > About"));
        m_status_tick = armGetSystemTick();
        m_status_secs = 10;
    }
    void Menu::AskUpdate() {
        m_dialog_title = std::string(T("Hey! A new update came out, update?")) + " (" + m_upd_latest;
        if (m_upd_bytes) {
            char mb[24];
            snprintf(mb, sizeof(mb), ", %.1f MB", m_upd_bytes / 1048576.0);
            m_dialog_title += mb;
        }
        m_dialog_title += ")";
        m_dialog_note   = m_suspended ? T("The suspended game will be closed.") : "";
        m_dialog_cursor = 0;
        m_dialog        = Dialog::ConfirmUpdate;
    }
    void Menu::MarkUpdateSeen() {
        if (FILE *fp = fopen(kUpdateSeen, "w")) { fprintf(fp, "%s\n", m_upd_latest.c_str()); fclose(fp); }
    }
    void Menu::CheckUpdatesNow() {
        m_upd_manual = true;
        if (!m_upd_running) { m_upd_checked = false; StartUpdateCheck(); }
        SetStatus("Checking for updates...");
    }
    void Menu::EnterWelcome() {
        m_screen        = Screen::Welcome;
        m_welcome_start = armGetSystemTick();
        m_welcome_msg   = (int)(randomGet64() % kWelcomeMsgN);
    }

    // system entry visibility
    // kSysEntries / kSysEntryN live near the top of the file (the touch code
    // needs the row count).
    Menu::Action Menu::TakePendingAction(u64 &out_app_id) {
        const Action a = m_pending_action;
        if (a == Action::None) return a;
        out_app_id      = m_pending_id;
        m_pending_action = Action::None;
        m_pending_id     = 0;

        // Cleared here rather than when the animation ended. The black frame has
        // already been drawn and presented by the time the host asks for the
        // action, so on the console - where this is immediately followed by the
        // applet exiting - black is the last thing left on screen. Anywhere the
        // host does not exit (the simulator), the menu simply carries on rather
        // than sitting black forever.
        m_launch_tick   = 0;
        m_launch_fired  = false;
        m_launch_action = Action::None;
        return a;
    }
    // A chainload the daemon could not carry out leaves its reason on the SD;
    // show it once on the next menu start, then drop it.
    void Menu::ShowPowerError() {
        FILE *fp = fopen(sl::smi::PowerErrorPath, "r");
        if (!fp) return;
        char line[400] = {};
        if (fgets(line, sizeof(line), fp)) {
            line[strcspn(line, "\r\n")] = '\0';
            // A one-OK notice: a status line fades before a long reason
            // (no space for a game's save data) can be read.
            if (line[0]) {
                m_dialog_title  = T("Could not do that");
                m_dialog_note   = T(line);
                m_dialog_cursor = 0;
                m_dialog        = Dialog::CrashReport;
            }
        }
        fclose(fp);
        remove(sl::smi::PowerErrorPath);
    }
    void Menu::LoadPlayCache() {
        FILE *fp = fopen(kPlayCachePath, "r");
        if (!fp) return;
        char line[96];
        while (fgets(line, sizeof(line), fp)) {
            unsigned long long id = 0, secs = 0, last = 0;
            unsigned launches = 0;
            if (sscanf(line, "%llX=%llu,%llu,%u", &id, &secs, &last, &launches) != 4) continue;
            if (id == 0) continue;
            play::PlayInfo pi;
            pi.seconds     = secs;
            pi.last_played = last;
            pi.launches    = launches;
            m_play[id] = pi;
        }
        fclose(fp);
    }
    void Menu::SavePlayCache() const {
        mkdir("sdmc:/slaunch", 0777);
        mkdir("sdmc:/slaunch/cache", 0777);
        FILE *fp = fopen(kPlayCachePath, "w");
        if (!fp) return;
        for (auto &kv : m_play)
            fprintf(fp, "%016llX=%llu,%llu,%u\n", (unsigned long long)kv.first,
                    (unsigned long long)kv.second.seconds,
                    (unsigned long long)kv.second.last_played, kv.second.launches);
        fclose(fp);
    }
    const play::PlayInfo *Menu::Play(u64 app_id) const {
        if (app_id == 0) return nullptr;          // homebrew / system entries
        auto it = m_play.find(app_id);
        return (it == m_play.end()) ? nullptr : &it->second;
    }
    void Menu::PlayStatsTrampoline(void *self) {
        Menu *m = static_cast<Menu *>(self);
        play::Query(m->m_play_ids, m->m_play_result);
        m->m_play_done.store(true, std::memory_order_release);
    }
    void Menu::StartPlayStats() {
        if (m_play_running || m_apps.empty()) return;
        m_play_ids.clear();
        m_play_ids.reserve(m_apps.size());
        for (auto &a : m_apps) m_play_ids.push_back(a.app_id);
        m_play_result.clear();
        m_play_dirty = false;
        m_play_done.store(false, std::memory_order_release);
        if (R_SUCCEEDED(threadCreate(&m_play_thread, &Menu::PlayStatsTrampoline, this,
                                     nullptr, 0x8000, 0x3B, -2))) {
            threadStart(&m_play_thread);
            m_play_running = true;
        }
    }
    void Menu::PollPlayStats() {
        if (!m_play_running) {
            // Only after the first frame: play stats are background information and
            // must never hold up the menu appearing.
            if (m_deferred_done && m_play_dirty) StartPlayStats();
            return;
        }
        if (!m_play_done.load(std::memory_order_acquire)) return;
        threadWaitForExit(&m_play_thread);
        threadClose(&m_play_thread);
        m_play_running = false;

        for (size_t i = 0; i < m_play_ids.size() && i < m_play_result.size(); i++)
            m_play[m_play_ids[i]] = m_play_result[i];
        m_play_result.clear();
        SavePlayCache();   // next menu start has these on its first frame

        // The numbers just changed (a game was played since we last looked), so
        // redo the play-based sorts, keeping the cursor on the same entry.
        if (m_sort == SortMode::RecentlyPlayed || m_sort == SortMode::MostPlayed) {
            const std::string key = m_items.empty() ? std::string()
                                                    : ItemKey(m_items[m_cursor]);
            RebuildItems();
            if (!key.empty()) SelectByKey(key);
        }
    }
    // The wallpaper, blurred on the GPU (Gfx::Blurred). The sharp copy is
    // only a stepping stone and is freed again; if render targets are not
    // available the sharp image is returned instead, which beats no wallpaper.
    SDL_Texture *Menu::BlurImage(const char *path) {
        SDL_Texture *sharp = path ? m_gfx->LoadWallpaper(path) : nullptr;
        if (!sharp) return nullptr;
        const int radius = std::clamp(m_theme.Current().wallpaper_blur_radius, 2, 32);
        SDL_Texture *soft = m_gfx->Blurred(sharp, radius);
        if (!soft) return sharp;
        m_gfx->FreeImage(sharp);
        return soft;
    }
    dbg::Counters Menu::DebugCounters() const {
        dbg::Counters dc;
        dc.app_icons = m_icons.Live();
        dc.hb_icons  = m_hb_icons.Live();
        dc.sys_icons = (int)m_sys_icons.size();
        dc.items     = (int)m_items.size();
        dc.widgets   = const_cast<widgets::Widgets &>(m_widgets).Count();
        dc.ui_mode   = (int)m_ui_mode;
        const auto ts = m_gfx->Textures();
        dc.tex_created  = ts.creates;
        dc.tex_failures = ts.failures;
        dc.tex_slots    = ts.slots;
        dc.tex_cached   = ts.cached;
        dc.tex_bytes    = ts.cached_bytes;
        return dc;
    }
    // Turning the overlay off snapshots the numbers to sdmc:/slaunch/debug.log,
    // so a reading can be pulled off the card instead of copied by eye.
    void Menu::ToggleDebugOverlay() {
        const bool was_on = m_debug.Visible();
        m_debug.Toggle();
        if (was_on) {
            m_debug.Dump(DebugCounters());
            SetStatus("Debug snapshot saved");
        }
    }
    // =========================================================================
    // Rendering
    void Menu::EnsureWallpaper() {
        int idx = m_theme.CurrentIndex();
        const Theme &t = m_theme.Current();

        auto reloadBlur = [&]() {
            if (m_wallpaper_blur) { m_gfx->FreeImage(m_wallpaper_blur); m_wallpaper_blur = nullptr; }
            if (t.wallpaper_blur && !m_wallpaper_path.empty())
                m_wallpaper_blur = BlurImage(m_wallpaper_path.c_str());
        };

        // Check if wallpaper path changed -> reload
        if (idx != m_wallpaper_theme) {
            if (m_wallpaper) { m_gfx->FreeImage(m_wallpaper); m_wallpaper = nullptr; }
            if (m_wallpaper_blur) { m_gfx->FreeImage(m_wallpaper_blur); m_wallpaper_blur = nullptr; }
            m_wallpaper_path.clear();
            m_wallpaper_theme = idx;
            m_video_player.Close();

            if (g_sd_ok && t.wallpaper[0]) {
                if (IsVideoPath(t.wallpaper)) {
                    // Blur is not supported for video wallpapers (see
                    // Menu_Screens.cpp's editor, which disables that toggle
                    // when IsVideoPath is true) - re-blurring every decoded
                    // frame live would be a real performance cost for a
                    // cosmetic effect, so it is simply skipped here.
                    m_video_player.Open(m_gfx, t.wallpaper);
                    m_wallpaper_path = t.wallpaper;
                } else {
                    // With blur on, the sharp wallpaper is never drawn - DrawBackground
                    // uses the blurred texture instead - so decoding it is a whole
                    // 1280x720 JPEG of pure waste on every single launch. The blur
                    // comes from the file on its own path, so nothing needs it.
                    const bool need_sharp = !t.wallpaper_blur;
                    m_wallpaper_path = t.wallpaper;
                    if (need_sharp) m_wallpaper = m_gfx->LoadWallpaper(t.wallpaper);
                    reloadBlur();
                }
            }
        } else {
            // Same theme: advance the video decode (a no-op when the active
            // wallpaper is a still image - GetTexture() stays null and
            // Tick() returns immediately).
            m_video_player.Tick();
        }
    }
    void Menu::DrawBackdrop() {
        if (BladesUi()) DrawBladesFrame();   // on the home screen it draws its own, later
        else            DrawBackground();
    }
    void Menu::DrawBackground() {
        if (!SplitView()) { DrawLayoutBackdrop(); return; }
        // The theme over the whole screen, and the layout over its left part.
        const Theme *mine = m_theme.Overridden();
        m_theme.Override(nullptr);
        DrawThemeBackdrop();
        DrawThemeSample();
        m_theme.Override(mine);
        if (EntropyUi()) { DrawLayoutBackdrop(); return; }   // a window of its own
        const SDL_Rect left{ 0, 0, kSplitX, gfx::Gfx::Height };
        m_gfx->Clip(&left);
        if (OwnColours()) DrawLayoutBackdrop();
        else m_gfx->GradientV(m_theme.Current().bg_top, m_theme.Current().bg_bottom);
        m_gfx->Clip(nullptr);
        m_gfx->FillRect(kSplitX, 0, 1, gfx::Gfx::Height, SDL_Color{ 255, 255, 255, 90 });
        GradH(kSplitX + 1, 0, 18, gfx::Gfx::Height, SDL_Color{ 0, 0, 0, 110 }, SDL_Color{ 0, 0, 0, 0 });
    }
    void Menu::DrawLayoutBackdrop() {
        // A theme shown for a moment by its own screens is let go of again. Entropy may
        // have it as its wallpaper, and lets go of it itself (DrawEntropyBackdrop).
        if (OwnColours() && !EntropyUi() && !SplitView() && m_wallpaper_theme != -1) FreeThemeBackdrop();
        // Metro in its own colours has its own backdrop on every screen.
        if (m_ui_mode == UiMode::Metro) {
            MetroPalette();
            // Setup and the welcome keep the theme's colours (MetroUi), so they
            // keep its background too: theme text on Metro's grey did not read.
            if (MetroUi()) {
                MetroDrawBackdrop();
                // Off the dashboard itself the lit floor dims to charcoal, as its
                // settings pages were, so whatever a screen sets on it reads.
                if (m_screen != Screen::Main && m_screen != Screen::MetroGames)
                    m_gfx->FillRect(0, 0, gfx::Gfx::Width, gfx::Gfx::Height, SDL_Color{ 18, 19, 22, 150 });
                return;
            }
        }
        // Blades stands every screen in its frame. The main screen draws its
        // own once the bar has moved for the frame - unless there is nothing
        // to show, when the empty-library notice still needs something behind it.
        if (BladesUi()) {
            if (m_screen != Screen::Main || m_items.empty() || m_xmb_cols.empty()) DrawBladesFrame();
            return;
        }
        if (NxeUi() && !m_nxe_themed) { DrawNxeFrame(); return; }
        if (EntropyUi()) { DrawEntropyBackdrop(); return; }
        DrawThemeBackdrop();
    }
    // The theme's own background: its gradient, picture or video, and what moves on it.
    void Menu::DrawThemeBackdrop() {
        const Theme &t = m_theme.Current();
        m_gfx->GradientV(t.bg_top, t.bg_bottom);

        // Wallpaper first (when set), so ribbons draw on top.
        EnsureWallpaper();
        Phase("wallpaper");
        SDL_Texture *video_tex = m_video_player.GetTexture();
        if (m_wallpaper || m_wallpaper_blur || video_tex) {
            const int W = gfx::Gfx::Width;
            const int H = gfx::Gfx::Height;

            // Draw the wallpaper. A video wallpaper never blurs (see
            // EnsureWallpaper); a static image is blurred when that toggle
            // is on and its pre-baked blur texture is ready.
            if (video_tex) {
                m_gfx->DrawCover(video_tex, 255);
            } else if (t.wallpaper_blur && m_wallpaper_blur) {
                m_gfx->DrawCover(m_wallpaper_blur, 255);
            } else {
                m_gfx->DrawCover(m_wallpaper, 255);
            }

            // Dim overlay (independent toggle).
            if (t.wallpaper_dim) {
                m_gfx->FillRect(0, 0, W, H, SDL_Color{0,0,0,90});
            }

            // Snow overlay (independent toggle): on the GPU when it can be.
            if (t.wallpaper_snow && m_gfx->FxBegin(m_gfx->FxProgram(kSnowVs, kSnowFs))) {
                m_gfx->FxQuads(120);
                m_gfx->FxEnd();
            } else if (t.wallpaper_snow) {
                const float elapsed = (float)armGetSystemTick() / (float)armGetSystemTickFreq();
                const int count = 120;
                for (int i = 0; i < count; i++) {
                    const float seed = (float)i * 7.77f;
                    const int baseX = (int)((sinf(seed * 3.1f) * 0.5f + 0.5f) * (float)W);
                    const float speed = 15.0f + sinf(seed * 2.3f) * 10.0f;
                    const float drift = sinf(seed * 5.1f) * 30.0f;
                    const int sz = 1 + (int)((sinf(seed * 1.7f) * 0.5f + 0.5f) * 3.0f);
                    const Uint8 baseA = (Uint8)(60 + (int)((sinf(seed * 4.3f) * 0.5f + 0.5f) * 140));
                    const float yf = fmodf(elapsed * speed + seed * 100.0f, (float)(H + 40)) - 20.0f;
                    const int y = (int)yf;
                    const int x = baseX + (int)(sinf(elapsed * 0.5f + seed) * drift);
                    if (y < 0 || y >= H) continue;
                    m_gfx->FillRect(x, y, sz, sz, SDL_Color{255, 255, 255, baseA});
                }
            }
        }

        switch (t.background_style) {
            case BackgroundStyle_Ribbon: DrawRibbonBackground(m_gfx, t); break;
            case BackgroundStyle_Stars:  DrawStarsBackground(m_gfx, t);  break;
            case BackgroundStyle_Aurora: DrawAuroraBackground(m_gfx, t); break;
            case BackgroundStyle_Grid:   DrawGridBackground(m_gfx, t);   break;
            case BackgroundStyle_RibbonHD: DrawRibbonBackground(m_gfx, t, true); break;
            case BackgroundStyle_Ocean:  DrawOceanBackground(m_gfx, t);  break;
            case BackgroundStyle_Wave:   DrawWaveBackground(m_gfx, t);   break;
            case BackgroundStyle_Shader: DrawShaderBackground(m_gfx, t); break;
            default: break;   // Gradient: the gradient above is the whole of it
        }
    }
    // XMB header: title hard left on the title margin, clock and battery hard
    // right on the same line. XMB has no centred top bar and no rule beneath it.
    void Menu::DrawXmbHeader(const char *title) {
        const Theme &t = m_theme.Current();
        const int    W = gfx::Gfx::Width;

        if (title && *title)
            m_gfx->Text(FontSize::Title, kXmbTitleLeft, kXmbTitleTop, t.title, title);

        time_t now = time(nullptr);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        char clock[32];
        strftime(clock, sizeof(clock), "%H:%M", &tm_now);

        const int    right = ScreenRight();
        const u32 charge = sys::BatteryPercent();
        const bool charging = sys::Charging();
        // Charging marked with a leading '+' rather than a bolt glyph, for the
        // same reason as DrawTopBar: user-supplied fonts draw tofu.
        char batt[24];
        snprintf(batt, sizeof(batt), charging ? "+%lu%%" : "%lu%%",
                 (unsigned long)charge);

        const int bw = m_gfx->TextWidth(FontSize::Small, batt);
        const int cw = m_gfx->TextWidth(FontSize::Small, clock);
        const int hy = kXmbTitleTop + 10;
        if (m_xmb_ps3) {
            // The PS3's clock: date, time and battery in a faint capsule whose
            // right end runs off the edge of the screen.
            char date[16];
            strftime(date, sizeof(date), "%d/%m", &tm_now);
            const std::string s = std::string(date) + "  " + clock + "     " + batt;
            const int sw = m_gfx->TextWidth(FontSize::Small, s.c_str());
            const int ph = m_gfx->LineHeight(FontSize::Small) + 12;
            const int px = right - kXmbTitleLeft - sw - 24, py = hy - 6;
            gfx::Gfx::CardStyle cs;
            cs.radius = ph / 2.0f;
            cs.shadow = 0.0f;
            cs.fill   = WithAlpha(t.fg, 40);
            if (right < W || !m_gfx->Card(nullptr, px, py, W - px + ph, ph, cs))
                m_gfx->FillRect(px, py, right - px, ph, cs.fill);
            m_gfx->Text(FontSize::Small, px + 20, hy, t.fg, s.c_str());
            DrawUsbTag(px - 16, hy);
            return;
        }
        m_gfx->Text(FontSize::Small, right - kXmbTitleLeft - bw, hy, t.fg, batt);
        m_gfx->Text(FontSize::Small, right - kXmbTitleLeft - bw - 24 - cw, hy, t.dim, clock);
        DrawUsbTag(right - kXmbTitleLeft - bw - 24 - cw - 24, hy);
    }
    void Menu::DrawTopBar(const char *center_title) {
        const Theme &t = m_theme.Current();

        // In XMB the sub-screens wear the same header as the main screen, so the
        // menu reads as one thing rather than an XMB list under a centred bar.
        if (m_ui_mode == UiMode::XMB) {
            DrawXmbHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }
        if (m_ui_mode == UiMode::Metro) {
            DrawMetroHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }
        if (BladesUi()) {
            DrawBladesHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }
        if (NxeUi()) {
            DrawNxeHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }
        if (LineUi()) {
            DrawLineHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }
        if (EntropyUi()) {
            DrawEntropyHeader((center_title && *center_title) ? T(center_title) : "");
            return;
        }

        time_t now = time(nullptr);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        char clock[32];
        strftime(clock, sizeof(clock), "%H:%M   %a %b %d", &tm_now);
        m_gfx->Text(FontSize::Small, 40, 16, t.dim, clock);

        // Right side: nickname then battery (with charging indicator), laid out
        // by measured width so the gap is even and nothing crowds the screen edge.
        const u32 charge = sys::BatteryPercent();
        const bool is_charging = sys::Charging();
        // Charging is marked with a leading '+' rather than a bolt glyph: the
        // menu can be rendered in any user-supplied font, and a font without
        // that glyph draws tofu here.
        char batt[24];
        snprintf(batt, sizeof(batt), is_charging ? "+%lu%%" : "%lu%%",
                 (unsigned long)charge);
        char name[24];
        snprintf(name, sizeof(name), "%.20s", m_nickname);

        int bw = m_gfx->TextWidth(FontSize::Small, batt);
        int nw = m_gfx->TextWidth(FontSize::Small, name);
        const int edge = 40, gap = 24, right = ScreenRight();
        m_gfx->Text(FontSize::Small, right - edge - bw, 16, t.fg, batt);
        m_gfx->Text(FontSize::Small, right - edge - bw - gap - nw, 16, t.dim, name);
        DrawUsbTag(right - edge - bw - gap - nw - gap, 16);

        // Localized when it's a known UI title; user data (theme/widget names)
        // passes through T() unchanged.
        if (center_title && center_title[0]) LkTitle(T(center_title));

        (void)kTopBarH;
    }
    void Menu::DrawHint(const char *hint) {
        if (!m_show_hints) return;
        const Theme &t = m_theme.Current();
        m_gfx->TextCentered(FontSize::Small, ScreenRight() / 2, kHintY, t.dim, T(hint));
    }

    // Button-prompt hint bar: real icons (Xelu pack, see
    // assets/icons/buttons/ATTRIBUTION.md) instead of a typed "A: Launch".
    // Two passes, same reason DrawTopBar measures before right-aligning the
    // battery/nickname block: the row has to be centred, and there is no way
    // to know its total width without laying it out once first.
    void Menu::DrawHint(std::initializer_list<HintSeg> segs) {
        if (!m_show_hints) return;
        // Setup and the welcome wear the theme in every layout, so they get its
        // centred legend too, not one placed for a dashboard that is not up.
        const bool own = m_screen == Screen::Oobe || m_screen == Screen::Welcome;
        if (!own && (m_ui_mode == UiMode::Metro || XboxOld())) { MetroHintSegs(segs); return; }
        if (EntropyUi()) { EntropyHintSegs(segs); return; }
        // A question has a legend of its own in this very place.
        if (m_dialog != Dialog::None && !DialogIsNotice() && !m_dialog_legend) return;
        const Theme &t = m_theme.Current();
        const bool line = !own && m_ui_mode == UiMode::Line;
        constexpr int kIconGap = 2, kLabelGap = 7, kSegGap = 26;
        const int kIcon = line ? kLnCap : 22;
        const FontSize fs = FontSize::Small;
        const int lh = m_gfx->LineHeight(fs);

        auto segWidth = [&](const HintSeg &seg) {
            const int n = (int)seg.icons.size();
            return n * kIcon + (n - 1) * kIconGap + kLabelGap
                 + m_gfx->TextWidth(fs, T(seg.label));
        };
        int total = 0;
        bool first = true;
        for (const HintSeg &seg : segs) {
            if (!first) total += kSegGap;
            first = false;
            total += segWidth(seg);
        }

        int x = ScreenRight() / 2 - total / 2;
        int y = kHintY;
        if (line) {   // under a rule, from the right, as on the HOME Menu
            m_gfx->FillRect(30, kLnRuleY, ScreenRight() - 60, 1, WithAlpha(t.fg, 110));
            x = ScreenRight() - 48 - total;
            y = kLnRuleY + (gfx::Gfx::Height - kLnRuleY - lh) / 2;
        }
        const SDL_Color ink = line ? t.fg : t.dim;
        const int iy = y + (lh - kIcon) / 2;
        first = true;
        for (const HintSeg &seg : segs) {
            if (!first) x += kSegGap;
            first = false;
            for (const char *icon : seg.icons) {
                if (line) LnCap(icon, x, y + lh / 2, ink);
                else if (SDL_Texture *tex = HintIcon(icon))
                    m_gfx->DrawImageTinted(tex, x, iy, kIcon, kIcon, ink);
                HintButton(icon, x, kIcon, y);
                x += kIcon + kIconGap;
            }
            x += kLabelGap - kIconGap;   // undo the last icon's trailing gap
            const char *label = T(seg.label);
            m_gfx->Text(fs, x, y, ink, label);
            const int lw = m_gfx->TextWidth(fs, label);
            if (seg.icons.size()) HintButton(*(seg.icons.end() - 1), x - kLabelGap, lw + kLabelGap, y);
            x += lw;
        }
    }

    // The one tappable "go back" every non-Main screen gets, regardless of
    // layout - drawn from Render() so it never has to be added to a Draw*
    // function by hand, and OnTouch's hit-test reads the exact same
    // kBackTap* box, so the two can never drift apart. See the constants'
    // own comment for why this ignores m_show_hints.
    void Menu::LayoutThemeSync() {
        m_theme.Override(nullptr);
        if (m_ui_mode == UiMode::Entropy) EntHudSync();
        EntArtSync();
        const bool blades = BladesUi(), metro = MetroUi(), nxe = NxeUi(), entropy = EntropyUi();
        const bool line = LineUi() && m_ln_colors != LC_Theme;
        // The Xbox dashboards are set in letters of their own on every screen,
        // unless a font was picked under Theming.
        static constexpr int kXboxPt[] = { 18, 22, 30, 40 }, kMetroPt[] = { 19, 24, 32, 42 };
        const bool setup = m_screen == Screen::Oobe || m_screen == Screen::Welcome;
        if (entropy) m_gfx->SetLayoutFont("sdmc:/slaunch/entropy/EntropyMono.ttf");
        else if (!setup && m_font_applied <= 0 && (XboxOld() || m_ui_mode == UiMode::Metro))
            m_gfx->SetLayoutFont(LayoutFace(), XboxOld() ? kXboxPt : kMetroPt);
        else m_gfx->SetLayoutFont(nullptr);
        m_gfx->SetSquare(entropy);
        const bool plain = SplitView() && !OwnColours();   // the picker, over a theme that may be any colour
        if (!blades && !metro && !nxe && !entropy && !line && !plain) return;
        m_layout_theme = m_theme.Current();   // its wallpaper, icon plates and the rest stay
        if (plain) {
            m_layout_theme.bg_top = SDL_Color{ 30, 30, 36, 255 };
            m_layout_theme.bg_bottom = SDL_Color{ 16, 16, 20, 255 };
            m_layout_theme.fg = m_layout_theme.title = m_layout_theme.icon_fg = SDL_Color{ 240, 240, 240, 255 };
            m_layout_theme.dim = SDL_Color{ 165, 165, 172, 255 };
            m_layout_theme.accent = SDL_Color{ 90, 200, 255, 255 };
            m_theme.Override(&m_layout_theme);
            return;
        }
        if (blades)   BladesTheme(m_layout_theme);
        else if (nxe) NxeTheme(m_layout_theme);
        else if (entropy) EntropyTheme(m_layout_theme);
        else if (line) LineTheme(m_layout_theme);
        else          MetroTheme(m_layout_theme);
        m_theme.Override(&m_layout_theme);
    }
    void Menu::BackTapBox(int &x, int &y) const {
        x = kBackTapX; y = kBackTapY;
        // Metro: the far end of its hint row (y 652), clear of the hints themselves.
        if (m_ui_mode == UiMode::Metro && m_screen != Screen::Oobe && m_screen != Screen::Welcome) { x = ScreenRight() - 224 + (SplitView() ? 70 : 0); y = 652 + 13 - kBackTapH / 2; }
        // Blades keeps it at the far end of its legend band: the bottom-left
        // corner there belongs to the stack of blades.
        if (BladesUi()) {
            int left, right;
            BladesSpan(left, right);
            x = right - 104; y = BladesHintY() + 13 - kBackTapH / 2;
        }
        if (LineUi()) { x = 40; y = kLnRuleY + (gfx::Gfx::Height - kLnRuleY - kBackTapH) / 2; }
        if (NxeUi()) { x = ScreenRight() - 214 + (SplitView() ? 60 : 0); y = 650 + 13 - kBackTapH / 2; }
    }
    void Menu::DrawBackTap() {
        if (EntropyUi()) { DrawEntropyBack(); return; }
        const Theme &t = m_theme.Current();
        const int icon = 22;
        int bx, by;
        BackTapBox(bx, by);
        const int cy = by + kBackTapH / 2;
        const int ix = bx + 4;
        if (LineUi()) LnCap("b", ix, cy, t.dim);
        else if (SDL_Texture *tex = HintIcon("b"))
            m_gfx->DrawImageTinted(tex, ix, cy - icon / 2, icon, icon, t.dim, 200);
        m_gfx->Text(FontSize::Small, ix + (LineUi() ? kLnCap : icon) + 6, cy - m_gfx->LineHeight(FontSize::Small) / 2,
                    WithAlpha(t.dim, 200), T("Back"));
    }
    // XMB-styled sub-screen list.
    //
    // Same placement curve, zoom and fade as the main XMB column, rendered in
    // RetroArch's "entry icons off" compact form: sMenu has no per-setting
    // artwork, and that is precisely the mode RetroArch itself falls back to
    // when icons are disabled - the whole column shifts left by one icon and
    // the cursor is marked by an arrow on the left margin instead.
    void Menu::DrawCarouselXmb(const std::vector<std::string> &labels,
                               const std::vector<std::string> &values,
                               int cursor, float &scroll_pos, Uint8 alpha) {
        const Theme &t = m_theme.Current();
        const int     W = gfx::Gfx::Width;
        if (labels.empty()) return;

        scroll_pos += (cursor - scroll_pos) * 0.30f;
        if (std::abs(cursor - scroll_pos) < 0.01f) scroll_pos = (float)cursor;

        const int textX  = kXmbAnchorX + kXmbIcon / 2 + kXmbLabelLeft - kXmbIcon;
        const int valueX = kXmbMarginLeft + kXmbSpacingH + kXmbLabelLeft
                         + kXmbSettingLeft - kXmbIcon;

        // The bottom of the screen is the legend's, and on Fonts the sample's.
        const int bot = m_screen == Screen::Fonts ? 600 : kHintY - 8;
        const int first = std::max(0, (int)scroll_pos - kXmbAbove - 1);
        const int last  = std::min((int)labels.size() - 1,
                                   (int)scroll_pos + kXmbBelow + 1);

        for (int i = first; i <= last; i++) {
            const float d  = (float)i - scroll_pos;
            const int   cy = kXmbMarginTop + kXmbIcon / 2 + (int)XmbRowOffset(d);
            if (cy >= bot) break;
            if (cy < kXmbFadeEnd)     continue;

            float fade = 1.0f;
            if (cy < kXmbFadeStart)
                fade = (float)(cy - kXmbFadeEnd) / (float)(kXmbFadeStart - kXmbFadeEnd);
            else if (cy > bot - 70)
                fade = (float)(bot - cy) / 70.0f;

            const bool  sel  = (i == cursor);
            const float prox = std::max(0.0f, 1.0f - std::abs(d));
            const float al   = kXmbAlphaPassive + (kXmbAlphaActive - kXmbAlphaPassive) * prox;
            const RowMark mk = MarkAt(i);
            const Uint8 a    = (Uint8)((float)alpha * fade * al * (mk.off ? 0.5f : 1.0f));

            const FontSize fs = sel ? FontSize::Normal : FontSize::Small;
            const int      lh = m_gfx->LineHeight(fs);
            m_gfx->Text(fs, textX, cy - lh / 2,
                        WithAlpha(mk.danger ? SDL_Color{ 235, 90, 90, 255 } : sel ? t.title : t.fg, a),
                        Ellipsize(labels[i], valueX - 24 - textX, fs).c_str());

            if (mk.swatch) LkSwatch(valueX, cy, mk.col, t.fg, a);
            if (i < (int)values.size() && !values[i].empty()) {
                const int vh = m_gfx->LineHeight(FontSize::Small), vx = valueX + (mk.swatch ? 72 : 0);
                m_gfx->Text(FontSize::Small, vx, cy - vh / 2,
                            WithAlpha(t.accent, a),
                            Ellipsize(values[i], W - 60 - vx, FontSize::Small).c_str());
            }

            if (sel) {
                const int ax = kXmbMarginLeft + kXmbIcon / 3;
                const int s  = kXmbIcon / 6;
                m_gfx->FillTriangle(ax, cy - s, ax + s, cy, ax, cy + s,
                                    WithAlpha(t.accent, a));
            }
        }
    }
    void Menu::DrawCarousel(const std::vector<std::string> &labels,
                            const std::vector<std::string> &values,
                            int cursor, float &scroll_pos) {
        // Every sub-screen routes through here, which is what carries a layout's
        // look across the whole menu.
        if (!labels.empty()) switch (MenuLook()) {
            case Look::XMB:     DrawCarouselXmb(labels, values, cursor, scroll_pos); break;
            case Look::Metro:   DrawCarouselMetro(labels, values, cursor, scroll_pos); break;
            case Look::Blades:  DrawCarouselBlades(labels, values, cursor, scroll_pos); break;
            case Look::NXE:     DrawCarouselNxe(labels, values, cursor, scroll_pos); break;
            case Look::Entropy: DrawCarouselEntropy(labels, values, cursor, scroll_pos); break;
            default:            LkList(labels, values, cursor, scroll_pos); break;
        }
        m_row_marks.clear();
    }

    // Momentum, shared by every layout
    // Whichever scroll value the current layout actually moves, and how far it
    // may travel. Each layout keeps its own, which is why this exists: without
    // it the fling would have to be written out once per mode.
    Menu::ScrollAxis Menu::ActiveAxis() {
        ScrollAxis a;
        const int last = (int)m_items.size() - 1;
        switch (m_ui_mode) {
            case UiMode::Flow:
                a.pos  = &m_flow_scroll;
                a.max  = (int)m_flow_items.size() - 1;
                a.wrap = m_wrap_nav;
                break;
            case UiMode::Grid:
                a.pos = &m_grid_scroll;
                a.max = TileMaxScroll();
                break;
            case UiMode::Line:
            case UiMode::Entropy:
                a.pos = &m_home_scroll;
                a.max = HomeMaxScroll();
                break;
            case UiMode::XMB:
            case UiMode::Blades:
            case UiMode::NXE:
                if (m_xmb_col >= 0 && m_xmb_col < (int)m_xmb_cols.size()) {
                    a.pos = &m_xmb_item_scroll;
                    a.max = (int)m_xmb_cols[m_xmb_col].items.size() - 1;
                }
                break;
            default:
                a.pos = &m_scroll_pos;
                a.max = last;
                break;
        }
        if (a.max < 0) a.max = 0;
        return a;
    }
    // Put the cursor where the scroll now points. The layouts differ in what
    // "where" means - a row for the grid, an entry in the open column for XMB,
    // an index into the filtered row for Flow - so it cannot be shared.
    void Menu::SyncCursorFromScroll() {
        switch (m_ui_mode) {
            case UiMode::Line:
            case UiMode::Entropy: HomeSyncCursor(); break;
            case UiMode::Flow: {
                const int fn = (int)m_flow_items.size();
                if (fn <= 0) break;
                int at = (int)lroundf(m_flow_scroll);
                if (m_wrap_nav) {
                    at %= fn;
                    if (at < 0) at += fn;
                } else {
                    if (at < 0) at = 0;
                    if (at > fn - 1) at = fn - 1;
                }
                m_cursor = m_flow_items[at];
                break;
            }
            case UiMode::Grid: {
                // The grid scrolls by rows and its cursor follows the row, so
                // that letting go does not spring the view back to wherever the
                // selection happened to be.
                const int row = std::min(std::max(0, (int)lroundf(m_grid_scroll)),
                                         std::max(0, TileRowCount() - 1));
                m_cursor = TileFirstInRow(row);
                break;
            }
            case UiMode::XMB:
            case UiMode::Blades:
            case UiMode::NXE:
                m_xmb_item = std::max(0, (int)lroundf(m_xmb_item_scroll));
                XmbApplyCursor();
                break;
            default: {
                int idx = (int)lroundf(m_scroll_pos);
                // An empty list (a search that finds nothing) can be flicked too.
                m_cursor = std::clamp(idx, 0, std::max(0, (int)m_items.size() - 1));
                break;
            }
        }
    }
    // True while something other than the settle animation owns the scroll: a
    // finger on the screen, or a throw still coasting. Every layout checks this
    // before easing toward its selection, because that ease is what would
    // otherwise drag the list back the moment you let go.
    bool Menu::ScrollBusy() const {
        return m_touch_scroll_active || std::abs(m_fling_vel) > kFlowFlingStop;
    }
    void Menu::StepFling() {
        const u64 now = armGetSystemTick();
        float dt = m_fling_tick ? (float)(now - m_fling_tick) / (float)armGetSystemTickFreq()
                                : 0.0f;
        m_fling_tick = now;
        // A frame that took a whole second - a load, a suspend - would otherwise
        // teleport the list across the library.
        if (dt > 0.10f) dt = 0.10f;

        if (m_touch_scroll_active) return;              // the finger owns it
        if (std::abs(m_fling_vel) <= kFlowFlingStop) { m_fling_vel = 0.0f; return; }

        ScrollAxis a = ActiveAxis();
        if (!a.pos) { m_fling_vel = 0.0f; return; }

        *a.pos += m_fling_vel * dt;
        // Exponential decay, so a hard throw travels far and a gentle one barely
        // coasts, and neither depends on the frame rate.
        m_fling_vel *= expf(-kFlowFlingDrag * dt);

        if (a.wrap) {
            // Endless: fold the position back into the list instead of stopping,
            // and keep it near zero so a long coast cannot drift into the range
            // where a float stops resolving single items.
            const float span = (float)(a.max + 1);
            if (span > 0.0f) {
                while (*a.pos >= span) *a.pos -= span;
                while (*a.pos <  0.0f) *a.pos += span;
            }
        } else {
            // Finite: running into either end stops it dead rather than
            // straining against the clamp.
            if (*a.pos < 0.0f)          { *a.pos = 0.0f;          m_fling_vel = 0.0f; }
            if (*a.pos > (float)a.max)  { *a.pos = (float)a.max;  m_fling_vel = 0.0f; }
        }

        SyncCursorFromScroll();
    }
    // Flow and Shelf bound the art caches themselves; Deck, Cover and the rest
    // kept a cover and hero image for every title ever scrolled past, which on
    // a big library ran the applet out of memory (and NVK with it, issue #12).
    // Twice a second: past kArtKeep entries, drop whatever is not within a
    // screen or so of the cursor; under kLowHeap free, drop all but the
    // selection. Everything dropped reloads on demand.
    void Menu::TrimArt() {
        static u32 tick = 0;
        const bool forced = m_mem_low;
        m_mem_low = false;
        if (!forced && ++tick % 30) return;
        constexpr size_t kArtKeep = 48;
        bool low = forced;
#ifndef SL_SIMULATOR
#ifdef SL_QEXT
        constexpr size_t kLowHeap = 24u << 20;   // the arena is big blocks only, little waste
#else
        constexpr size_t kLowHeap = 40u << 20;
#endif
#ifdef SL_QEXT
        // Art is all big allocations, so what counts is the loader's arena.
        const size_t heap = qext_arena_size();
        const size_t used = heap - qext_arena_free_bytes();
#else
        const size_t heap = (size_t)(fake_heap_end - fake_heap_start);
        const size_t used = (size_t)(unsigned)mallinfo().uordblks;
#endif
        low = forced || (heap > used && heap - used < kLowHeap);
#ifdef SL_QEXT
        // The arena only grows when it runs out (and takes that from the applet
        // pool): this is what says whether the size set at boot is big enough.
        static bool was_low = false;
        if (low != was_low) {
            was_low = low;
            if (FILE *fp = fopen("sdmc:/slaunch/boot.log", "a")) {
                fprintf(fp, "qext: arena %s, %zu of %zu MB used, malloc heap %u MB\n", low ? "low" : "ok",
                        used >> 20, heap >> 20, (unsigned)mallinfo().uordblks >> 20);
                fclose(fp);
            }
        }
#endif
#endif
        const size_t n = m_covers.size() + m_hero_art.size() + m_game_wraps.size() + m_shots.size();
        if (!low && n <= kArtKeep) return;
        // Flow and Shelf keep their own (wrapping) window; only a low heap
        // overrides them.
        if (!low && (m_ui_mode == UiMode::Flow || m_ui_mode == UiMode::Shelf)) return;

#ifdef SL_QEXT
        // Dropping what is on screen only for it to load straight back made Flow's
        // boxes flip between their cover and the square icon, twice a second, for
        // as long as the arena stayed low. Only the last resort touches those.
        const bool critical = forced || (low && heap - used < (size_t)(8u << 20));
        const int radius = critical ? 0 : low ? 8 : 12;
#else
        const int radius = low ? 0 : 12;
#endif
        std::unordered_set<u64> keep;
        const int total = (int)m_items.size();
        for (int i = m_cursor - radius; total > 0 && i <= m_cursor + radius; i++)
            keep.insert(m_items[((i % total) + total) % total].app_id);   // lists wrap
        auto trim = [&](auto &map, auto free_one) {
            for (auto it = map.begin(); it != map.end(); ) {
                if (keep.count(it->first)) { ++it; continue; }
                free_one(it->second);
                it = map.erase(it);
            }
        };
        auto free_tex = [&](SDL_Texture *t) { if (t) m_gfx->FreeImage(t); };
        trim(m_covers, free_tex);
        trim(m_hero_art, free_tex);
        trim(m_game_wraps, free_tex);
        trim(m_shots, [&](FlowShots &s) { free_tex(s.a); free_tex(s.b); });
        if (low && m_ui_mode == UiMode::Flow) m_hb_icons.Trim(2 * kFlowVisible + 2);   // the row of box art on screen
#ifdef SL_QEXT
        if (critical) {
#else
        if (low) {
#endif
            DeckFreeArt();
            for (auto &kv : m_folder_art) {
                free_tex(kv.second.tex);
                kv.second.tex = nullptr;
            }
            StaleFaces();
        }
    }

    void Menu::Render() {
#ifdef SL_QEXT
        // The loader's system keyboard instead of the drawn one. It blocks, and
        // both outcomes finish through the drawn keyboard's own handler, so every
        // purpose still applies its result the one way.
        if (m_screen == Screen::Keyboard) {
            SwkbdOptions opt{};
            opt.initialText = m_kb_text.c_str();
            // A Discord message gets room to say something; everything else is a name.
            opt.maxLength = m_kb_purpose == sl::smi::Kb_DiscordMessage ? 500 : 120;
            char out[2048];
            const int n = qext_swkbd_show_ex(&opt, out, sizeof(out));
            if (n >= 0) { m_kb_text = out; OnButtonKeyboard(Btn::Plus); }
            else        { OnButtonKeyboard(Btn::B); }
        }
#endif
        m_hint_hits.clear();
        m_popup_rows.clear();
        TrimArt();
        PollHbScan();       // swap in the homebrew browser list when its worker finishes
        PollResolvePins();  // fold in pinned-homebrew names/icons when its worker finishes
        PollUpdateCheck();  // join the update-check worker when it finishes
        PollOta();          // ...and the updater's
        PollPing();         // anonymous online count heartbeat
#ifdef SL_QEXT
        PollDiscord();
#endif
        PollPlayStats();    // start/collect the pdm play-time query

        // SD card pulled while powered on: nothing else matters, show the warning
        // (in the always-loaded system font) until the daemon reboots the console.
        if (m_sd_removed) {
            m_gfx->UseDefaultFont(true);
            DrawSdRemoved();
            m_gfx->Present();
            return;
        }

        // Cap how much image decoding a single frame may do. The menu appearing
        // promptly matters more than every icon being present on the very first
        // frame - they fill in over the next few, which reads as instant.
        StepFling();   // momentum, before any layout reads its scroll

        // Frame one gets no image budget at all. Decoding three covers - each a
        // 600x900 JPEG rescaled to 480x720 - before the first present is most of
        // the wait after a HOME press, and none of it is needed to put the menu
        // on screen. From frame two the normal budget applies and the art fills
        // in over the next handful of frames, exactly as it already does while
        // scrolling.
        const bool first_frame = !g_phase_done;
        // These two show a row that scrolls all the time, and ask ahead of it.
        const bool behind = m_ui_mode == UiMode::Entropy || m_ui_mode == UiMode::Line;
        m_icons.BeginFrame(first_frame ? 0 : 3, behind);
        m_hb_icons.BeginFrame(first_frame ? 0 : 2, behind);
        m_face_slot.clear();
        // Reading and decoding art happens on the art worker; this caps how
        // many finished pictures are uploaded per frame (PollArt takes half).
        m_cover_budget  = first_frame ? 0 : 6;

        // Fold in the deferred worker the moment it lands, before anything below
        // reads what it built.
        PollDeferred();
        // Cover statistics, once the shelf has had time to fill.
        if (g_phase_done && !g_cover_logged && g_frame1_tick != 0 &&
            (armGetSystemTick() - g_frame1_tick) > armGetSystemTickFreq() * 3)
            CoverStatsFlush();
        // Report anything that crashed since the menu last looked - once the
        // menu is up and on its main screen, not over setup or another dialog.
        if (g_phase_done && !m_crash_checked && m_screen == Screen::Main &&
            m_dialog == Dialog::None && !m_options_open)
            CheckCrashReports();
        // Then, once, the system-module notice - after any crash dialog closed.
        else if (g_phase_done && m_crash_checked && !m_sysmod_checked && m_screen == Screen::Main &&
                 m_dialog == Dialog::None && !m_options_open)
            CheckSysmoduleNotice();
        // Then, once, the offer to bring a setup over from the HOME menu before.
        else if (g_phase_done && m_sysmod_checked && !m_import_checked && m_screen == Screen::Main &&
                 m_dialog == Dialog::None && !m_options_open)
            CheckImport();
        // An import the user said yes to: one frame shows that it is under way
        // (it copies pictures, which takes a moment), then it runs.
        if (m_import_step == 1)      m_import_step = 2;
        else if (m_import_step == 2) RunImport();
        // Warm the art cache once the menu has had a few seconds to itself.
        // Entropy shows no box art: it waits for a layout that does.
        if (g_phase_done && !m_art_warm_queued && g_frame1_tick != 0 && m_ui_mode != UiMode::Entropy &&
            (armGetSystemTick() - g_frame1_tick) > armGetSystemTickFreq() * 3)
            WarmArt();

        PollArt();          // covers, box scans, hero art decoded on the worker
        PollShotDecode();   // background hero panels, uploaded when they land
        PollCoverFetch();   // a fetched cover becomes visible on the next frame
        PumpCoverFetch();   // then the next one starts
        PollCoverPicker();  // ...and so does one chosen by hand

        // Bounce finished: hand the launch to the host, which dispatches it just
        // as it would an OnButton result.
        //
        // The animation state is NOT cleared here. Clearing it made LaunchAnimT
        // report "not running" for the very frame that was about to be drawn, so
        // the fade was skipped and the last thing presented was an unfaded menu
        // - which then sat on screen for as long as the daemon took to start the
        // game. Leaving it set holds the overlay at full black, which is what
        // stays up until the applet goes away.
        if (m_launch_tick != 0 && !m_launch_fired && LaunchAnimT() >= 1.0f) {
            m_launch_fired   = true;
            m_pending_action = m_launch_action;
            m_pending_id     = m_launch_id;
        }

        // Both of these are built by that worker, so they stay untouched until it
        // has been joined - reading a half-constructed mixer or widget list is
        // exactly the kind of race that only shows up on someone else's console.
        if (m_deferred_joined) {
            // Title themes: tell the music which game the cursor rests on. Only
            // on the HOME screen itself, with nothing open over it; anywhere else
            // the playlist has the floor. A game that is starting keeps its theme
            // until the sound goes, or the playlist would come up for that moment.
            if (m_launch_tick == 0) {
                const MenuItem *focus = nullptr;
                if (m_screen == Screen::Main && !PopupOpen() && !Locked() && m_ota == OtaStep::Off &&
                    (m_ui_mode != UiMode::Metro || (m_metro_on_item && !m_metro_guide)) &&
                    m_cursor >= 0 && m_cursor < (int)m_items.size()) {
                    const MenuItem &it = m_items[m_cursor];
                    if (it.kind == ItemKind::Game || it.kind == ItemKind::Homebrew) focus = &it;
                }
                static const std::string kNone;
                m_music.SetFocus(focus ? focus->app_id : 0, focus ? focus->name : kNone);
            }
            m_music.Update();   // advance playback position / roll to the next track
        }

        // Welcome screen bows out on its own once the jingle has played.
        if (m_screen == Screen::Welcome) {
            const u64 ms = (armGetSystemTick() - m_welcome_start) * 1000 / armGetSystemTickFreq();
            if (ms >= kWelcomeMs) m_screen = Screen::Main;
        }

        // Screen-transition fade: whatever changed m_screen since last frame -
        // there are around seventy call sites for that across every mode and
        // submenu, from a button press, a tap, the welcome screen's own
        // timeout above, anything - this is the one place that notices, so
        // it is the one place that has to.
        if (m_screen != m_screen_seen) {
            // DeckMenu gets its own slide (DrawDeckMenu / DrawDeckMenuClosing)
            // on both ends of the transition, not this generic darken too.
            m_suppress_screen_fade = (m_screen == Screen::DeckMenu ||
                                      m_screen_seen == Screen::DeckMenu) || m_ui_mode == UiMode::Entropy;
            // Themes put on the card since: Theming lists them.
            if (m_screen == Screen::Theming) { m_ent_themes.clear(); m_ent_skies.clear(); m_th_asked.stale = true; }
            m_screen_seen = m_screen;
            m_screen_trans_tick = armGetSystemTick();
        }

        // The Fonts and Color-picker screens always render their chrome in the
        // default system font so they can never make themselves unreadable.
        m_gfx->UseDefaultFont(m_screen == Screen::Fonts || (m_screen == Screen::ColorPicker && m_font_applied > 0) ||
                              (m_screen == Screen::Keyboard && !EntropyUi() && m_font_applied > 0));

        PollReturn();
        if (!Launching()) m_launch_from = {};
        m_launch_art = nullptr;

        PollBoom();
        if (DrawBoom()) { m_gfx->Present(); return; }

        if (m_mp_open && m_screen != Screen::MiiPicker) MiiPickFree();   // left some other way (HOME)
        Phase("pre-frame");
        LayoutThemeSync();   // Blades' or Metro's own colours, or back to the theme's
        DrawBackground();
        Phase("background");
        switch (m_screen) {
            case Screen::Oobe:        DrawOobe();   break;
            case Screen::Main:        DrawMain(); break;
            case Screen::Theming:     DrawTheming(); break;
            case Screen::Themes:      DrawThemes(); break;
            case Screen::ThemeEditor: DrawEditor(); break;
            case Screen::ColorPicker: DrawColorPicker(); break;
            case Screen::MiiPicker:   DrawMiiPicker(); break;
            case Screen::Fonts:       DrawFonts();  break;
            case Screen::Widgets:       DrawWidgets(); break;
            case Screen::WidgetOptions: DrawWidgetOptions(); break;
            case Screen::Keyboard:    DrawKeyboard(); break;
            case Screen::Music:       DrawMusic(); break;
            case Screen::Homebrew:    DrawHomebrew(); break;
            case Screen::Album:       DrawAlbum();    break;
            case Screen::Files:       DrawFiles();    break;
#ifdef SL_QEXT
            case Screen::Discord:     DrawDiscord();  break;
#endif
            case Screen::FlowMenu:    DrawFlowMenu(); break;
            case Screen::DeckMenu:    DrawDeckMenu(); break;
            case Screen::DeckLibrary: DrawDeckLibrary(); break;
            case Screen::DeckNews:    DrawDeckNews(); break;
            case Screen::MetroGames:  DrawMetroGames(); break;
            case Screen::FlowSettings: DrawFlowSettings(); break;
            case Screen::About:       DrawAbout(); break;
            case Screen::Welcome:     DrawWelcome(); break;
            case Screen::SysEntries:  DrawSysEntries(); break;
            case Screen::Network:     DrawNetwork();    break;
            case Screen::Bluetooth:   DrawBluetooth();  break;
            case Screen::CoverPicker: DrawCoverPicker(); break;
            case Screen::Power:       DrawPower(); break;
            case Screen::Payloads:    DrawPayloads(); break;
        }
        // Touch-only "go back", on every screen a button-B would leave from.
        // Under the options overlay and any dialog on purpose - both already
        // have their own way out, and neither is what B does while they're up.
        if (m_screen != Screen::Main && m_screen != Screen::Oobe &&
            !PopupOpen())
            DrawBackTap();
        DrawUsbStatus();   // over the screen, under the options overlay and dialogs
#ifdef SL_QEXT
        DrawDiscordBanner();
#endif
        if (m_options_open) DrawOptions();
        Phase("draw screen");
        if (m_dialog != Dialog::None) DrawDialog();
        if (m_ota != OtaStep::Off) DrawUpdate();

        // Last, so it sits over every screen including dialogs, and always in
        // the system font: a user-selected font may have no digits worth
        // reading, and the whole point of this panel is the numbers.
        // Memory trace. Enabled only when sdmc:/slaunch/config/memtrace.txt
        // exists, so it costs nothing normally. The crash we are chasing kills
        // the process mid-frame, which means the only evidence that survives is
        // what has already been written to the card - hence a periodic snapshot
        // rather than a dump on exit.
        if (m_memtrace_on) {
            const u64 now = armGetSystemTick(), freq = armGetSystemTickFreq();
            if (m_memtrace_tick == 0 || (now - m_memtrace_tick) > 2 * freq) {
                m_memtrace_tick = now;
                m_debug.Frame();                 // refresh the kernel counters
                m_debug.Dump(DebugCounters());
            }
        }
        if (m_debug.Visible()) {
            m_debug.Frame();
            m_gfx->UseDefaultFont(true);
            m_debug.Draw(m_gfx, DebugCounters());
        }

        // Building the cover cache is the one wait worth explaining. It happens
        // only the first time each cover is seen, but the frames carrying those
        // decodes are slow, and an unexplained pause reads as a lock-up. The
        // notice clears itself once no decode has happened for a moment.
        if (m_cache_msg_tick != 0) {
            const u64 since = (armGetSystemTick() - m_cache_msg_tick) * 1000
                            / armGetSystemTickFreq();
            if (since < 700) {
                const Theme &tt = m_theme.Current();
                const int W  = gfx::Gfx::Width;
                // Up top, clear of both the centred title at the bottom and
                // the tops of the cases, which start around y=120.
                const int pw = 360, ph = 54;
                const int px = (W - pw) / 2;
                const int py = 56;

                m_gfx->FillRect(px, py, pw, ph, WithAlpha(tt.bg_bottom, 235));
                m_gfx->FillRect(px, py, pw, 3, tt.accent);

                char line[80];
                snprintf(line, sizeof(line), "%s  %d",
                         T("Preparing box art"), m_cache_built);
                m_gfx->TextCentered(FontSize::Small, W / 2, py + 8,  tt.fg, line);
                m_gfx->TextCentered(FontSize::Small, W / 2, py + 29, tt.dim,
                                    T("First time only"));
            } else {
                m_cache_msg_tick = 0;
            }
        }

        // Appear fade: black lifting off, the reverse of the launch fade below.
        // Started on the first frame rather than at Init, so the timing is not
        // skewed by however long start-up took.
        {
            constexpr u64 kAppearMs = 420;
            const u64 now_t = armGetSystemTick();
            if (m_appear_prev == 0) m_appear_prev = now_t;
            const u64 dms = (now_t - m_appear_prev) * 1000 / armGetSystemTickFreq();
            m_appear_prev = now_t;

            if (m_appear_p < 1.0f) {
                // Follows wall time normally, but never advances more than an
                // eighth in one frame - so however slow the early frames are,
                // the fade is always at least eight steps rather than a jump.
                float step = (float)dms / (float)kAppearMs;
                if (step > 0.125f) step = 0.125f;
                m_appear_p += step;
                if (m_appear_p > 1.0f) m_appear_p = 1.0f;

                const float t = m_appear_p;
                // Ease out, so it clears quickly and lingers least where the
                // picture is already complete.
                const float a = (1.0f - t) * (1.0f - t);
                m_gfx->FillRect(0, 0, gfx::Gfx::Width, gfx::Gfx::Height,
                                SDL_Color{0, 0, 0, (Uint8)(255.0f * a)});
            }
        }

        // Screen-transition fade: the new screen above is already the right
        // one - Draw* never needed to change for this - so all that is left
        // is to cover the cut with the same lifting-black overlay the appear
        // fade above uses. Every mode and every submenu gets this from one
        // mechanism, because every one of them already funnels through this
        // Render() to get drawn at all.
        if (m_screen_trans_tick != 0) {
            constexpr u64 kScreenTransMs = 160;
            const u64 ms = (armGetSystemTick() - m_screen_trans_tick) * 1000
                         / armGetSystemTickFreq();
            if (ms < kScreenTransMs) {
                if (!m_suppress_screen_fade) {
                    const float t = (float)ms / (float)kScreenTransMs;
                    const float a = (1.0f - t) * (1.0f - t);   // same ease-out as the appear fade
                    m_gfx->FillRect(0, 0, gfx::Gfx::Width, gfx::Gfx::Height,
                                    SDL_Color{0, 0, 0, (Uint8)(255.0f * a)});
                }
            } else {
                m_screen_trans_tick = 0;   // done; skip the check from here on
            }
        }

        // DeckMenu closing: it isn't a screen change away from Deck's home
        // screen so much as the same screen with the panel pulled back off
        // it, so this runs after that screen has already drawn itself above,
        // laying the panel back over it sliding out instead of just cutting.
        if (m_deck_menu_close_tick != 0) {
            constexpr u64 kDeckMenuSlideMs = 150;
            const u64 ms = (armGetSystemTick() - m_deck_menu_close_tick) * 1000
                         / armGetSystemTickFreq();
            if (ms < kDeckMenuSlideMs && m_ui_mode == UiMode::Deck &&
                m_screen == Screen::Main) {
                const float t = (float)ms / (float)kDeckMenuSlideMs;
                DrawDeckMenuClosing(1.0f - (1.0f - t) * (1.0f - t));   // ease-out
            } else {
                m_deck_menu_close_tick = 0;
            }
        }

        DrawLaunch();
        DrawLock();   // over everything
        m_gfx->Present();
        // First frame is up: write the phase breakdown out once. Everything
        // after this is a no-op.
        Phase("present");
        PhaseFlush();
    }
    void Menu::DrawSdRemoved() {
        const int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        const int cx = W / 2;

        // Classic full-screen blue warning.
        const SDL_Color blue  = {  15,  70, 180, 255 };
        const SDL_Color white = { 255, 255, 255, 255 };
        const SDL_Color soft  = { 205, 222, 255, 255 };
        m_gfx->FillRect(0, 0, W, H, blue);

        // Localised like everything else: the strings are already in memory, so
        // losing the card does not cost us the translation.
        m_gfx->TextCentered(FontSize::Title,  cx, 210, white, T("SD card removed"));
        m_gfx->FillRect(cx - 150, 292, 300, 3, white);
        m_gfx->TextCentered(FontSize::Normal, cx, 336, white,
                            T("Please only remove the SD card while the console is off."));
        m_gfx->TextCentered(FontSize::Small,  cx, 388, soft,
                            T("Taking it out while powered on can corrupt your data."));
        m_gfx->TextCentered(FontSize::Normal, cx, 470, soft, T("Restarting..."));
    }
    void Menu::DrawMainEmpty() {
        const Theme &t = m_theme.Current();
        m_gfx->TextCentered(FontSize::Normal, gfx::Gfx::Width / 2, 340, t.dim,
                            m_loading   ? T("Loading games...")
                          : !m_search.empty() ? T("No matches")
                                          : T("No apps found"));
        // Without this an empty result looks like a menu that lost everything.
        if (!m_loading && !m_search.empty()) {
            m_gfx->TextCentered(FontSize::Small, gfx::Gfx::Width / 2, 380, t.dim,
                                ("\"" + m_search + "\"").c_str());
            const std::string both = T("B: Clear search    Y: Search again");
            const int w = m_gfx->TextWidth(FontSize::Small, both.c_str()), x = gfx::Gfx::Width / 2 - w / 2;
            m_gfx->Text(FontSize::Small, x, 420, t.accent, both.c_str());
            const size_t cut = both.find("    ");   // each half is the button it names
            if (cut != std::string::npos) {
                const int bw = m_gfx->TextWidth(FontSize::Small, both.substr(0, cut).c_str());
                const int yw = m_gfx->TextWidth(FontSize::Small, both.substr(cut + 4).c_str());
                HintButton("b", x - 10, bw + 20, 420);
                HintButton("y", x + w - yw - 10, yw + 20, 420);
            }
        }

        // Three dots, pulsing out of phase with each other - shared by every
        // UI mode, since they all fall back to this one placeholder while the
        // library is still loading. Doesn't touch how long that actually
        // takes (see Phase 3's note in the plan for why not); just says the
        // menu is working rather than stuck, which the static text above
        // never could on its own.
        if (m_loading) {
            const float sec = (float)armGetSystemTick() / (float)armGetSystemTickFreq();
            const int cx = gfx::Gfx::Width / 2, cy = 386, gap = 22, dot = 8;
            for (int i = 0; i < 3; i++) {
                const float phase = sec * 3.4f - (float)i * 0.75f;
                const float p = 0.5f + 0.5f * sinf(phase);      // 0..1 breathing
                const int   s = dot - 2 + (int)(4.0f * p);       // 6..10px
                const Uint8 a = (Uint8)(90.0f + 130.0f * p);     // 90..220
                const int   x = cx + (i - 1) * gap - s / 2;
                m_gfx->FillRect(x, cy - s / 2, s, s, WithAlpha(t.accent, a));
            }
        }

        DrawHint({ {{"plus"}, "Power"} });
    }
    void Menu::DrawMain() {
        if (m_ui_mode != UiMode::Flow && m_ui_mode != UiMode::Entropy) m_hb_icons.SetScale(gfx::IconCache::GridScale);   // Flow has them larger
        switch (m_ui_mode) {
            case UiMode::Line:    DrawMainLine();    break;
            case UiMode::Grid:    DrawMainGrid();    break;
            case UiMode::Shelf:   if (m_shelf_ps) DrawMainShelfPs(); else DrawMainShelf(); break;
            case UiMode::XMB:     DrawMainXmb();     break;
            case UiMode::Flow:    DrawMainFlow();    break;
            case UiMode::Deck:    DrawMainDeck();    break;
            case UiMode::Metro:   DrawMainMetro();   break;
            case UiMode::Blades:  DrawMainBlades();  break;
            case UiMode::NXE:     DrawMainNxe();     break;
            case UiMode::Entropy: DrawMainEntropy(); break;
            default:              DrawMainList();    break;
        }

        // Widgets overlay every layout, drawn at their own (draggable) positions.
        // Nothing to draw until the deferred worker has finished building them.
        // Deck is the exception: it gives the widgets a row of cards of their
        // own, and the floating copies would land on top of it.
        if (WidgetsFloat()) {
            const Theme &t = m_theme.Current();
            m_widgets.Render(m_gfx, t, m_ui_mode == UiMode::Grid);

            // Accent outline around the widget being dragged, so it reads as "held".
            int bx, by, bw, bh;
            if (m_drag_active && m_widgets.GetBox(m_drag_widget, bx, by, bw, bh) && bh > 0) {
                const SDL_Color a = t.accent;
                m_gfx->FillRect(bx - 3, by - 3,  bw + 6, 3,      a);
                m_gfx->FillRect(bx - 3, by + bh, bw + 6, 3,      a);
                m_gfx->FillRect(bx - 3, by - 3,  3,      bh + 6, a);
                m_gfx->FillRect(bx + bw, by - 3, 3,      bh + 6, a);
            }
        }
    }
    std::string Menu::Ellipsize(const std::string &s, int maxw, gfx::FontSize fs) const {
        if (maxw <= 0) return std::string();
        if (m_gfx->TextWidth(fs, s.c_str()) <= maxw) return s;

        int lo = 0, hi = (int)s.size();
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            while (mid > lo && ((unsigned char)s[mid] & 0xC0) == 0x80) mid--;  // UTF-8 boundary
            if (mid == lo) break;
            if (m_gfx->TextWidth(fs, (s.substr(0, mid) + "...").c_str()) <= maxw) lo = mid;
            else                                                                  hi = mid - 1;
        }
        while (lo > 0 && ((unsigned char)s[lo] & 0xC0) == 0x80) lo--;
        return s.substr(0, lo) + "...";
    }
    void Menu::DrawStatusHint(std::initializer_list<HintSeg> segs) {
        const Theme &t = m_theme.Current();
        DrawStatusToast();
        // An active filter hides most of the library; say so on every layout
        // (XMB already puts it in its header). Top centre, between the clock
        // and the name: every layout's main screen leaves that free, while
        // above the hints it ran into XMB's list, Deck's news and Blades' band.
        // A tap on it is the B it names.
        std::string what, back;
        if (m_screen == Screen::Main && !m_search.empty() && m_ui_mode != UiMode::XMB) {
            what = std::string(T("Search")) + ": \"" + m_search + "\"";
            back = T("B: Clear search");
        } else if (m_screen == Screen::Main && !m_coll_open.empty()) {
            what = m_coll_open;
            back = T("B: Back");
        }
        if (!back.empty() && EntropyUi()) DrawEntropyFilter(what, back);
        else if (!back.empty()) {
            const int bw = m_gfx->TextWidth(FontSize::Small, back.c_str());
            int x, y = 16;
            if (BladesUi()) {   // its header names the search or the folder; this goes at the far end of it
                int left, right;
                BladesSpan(left, right);
                x = right - bw - 12; y = 58;
            } else {
                what = Ellipsize(what, 540 - bw, FontSize::Small) + "    ";
                const int ww = m_gfx->TextWidth(FontSize::Small, what.c_str());
                x = gfx::Gfx::Width / 2 - (ww + bw) / 2;
                m_gfx->Text(FontSize::Small, x, y, t.accent, what.c_str());
                x += ww;
            }
            m_gfx->Text(FontSize::Small, x, y, t.accent, back.c_str());
            HintButton("b", x - 10, bw + 20, y);
        }
        DrawHint(segs);
    }
    // One square app/entry tile: the cached icon when present, otherwise a
    // themed placeholder card carrying the item's initial + name so system
    // entries (Theming, Album, ...) and icon-less titles still read clearly.
    // Clear all cached system icon textures so a pack switch takes effect.
    void Menu::InvalidateSysIcons() {
        for (auto &kv : m_sys_icons) { if (kv.second) m_gfx->FreeImage(kv.second); }
        m_sys_icons.clear();
    }
    // Load (and cache) the black/white icon drawn for a non-game menu entry.
    // When a custom icon pack is active (m_icon_pack_idx > 0), the icon is loaded
    // from sdmc:/slaunch/icon_packs/<pack_name>/<name>.png and rescaled to 64x64
    // so it matches the built-in size. If the custom icon is missing the lookup
    // falls back to the built-in at sdmc:/slaunch/icons/<name>.png.
    // Missing files -> nullptr and the tile falls back to its lettered placeholder.
    SDL_Texture *Menu::SystemIcon(ItemKind kind) {
        auto it = m_sys_icons.find((int)kind);
        if (it != m_sys_icons.end()) return it->second;

        const u64 t_icon0 = armGetSystemTick();   // cold load; see PhaseFlush
        const char *file = nullptr;
        switch (kind) {
            case ItemKind::Theming:      file = "theming";      break;
            // The theme list (Metro's Themes tile) wears the same palette, as
            // the NXE and Blades skins draw it.
            case ItemKind::Themes:       file = "theming";      break;
            case ItemKind::RandomGame:   file = "random";       break;
            // Games themselves always draw their own title icon, so this is only
            // ever reached for the XMB Game category header. It used to borrow
            // "random", which is a shuffle glyph and reads as "random game", not
            // as "games".
            case ItemKind::Game:         file = "games";        break;
            case ItemKind::Controllers:  file = "controllers";  break;
            case ItemKind::Album:        file = "album";        break;
            case ItemKind::MusicPlayer:  file = "music";        break;
            case ItemKind::MediaCat:     file = "media";        break;
            case ItemKind::UserPage:     file = "user";         break;
            case ItemKind::WebBrowser:   file = "browser";      break;
            case ItemKind::Discord:      file = "discord";      break;
            case ItemKind::MiiEdit:      file = "mii";          break;
            case ItemKind::Settings:     file = "settings";     break;
            case ItemKind::Wifi:         file = "wifi";         break;
            case ItemKind::Bluetooth:    file = "bluetooth";    break;
            case ItemKind::Power:        file = "power";        break;
            case ItemKind::HomebrewMenu: file = "homebrewmenu"; break;
            case ItemKind::FileManager:  file = "filemanager";  break;
            case ItemKind::Collection:   file = "fm_folder";    break;
            case ItemKind::GameLibrary:  file = "games";        break;
            case ItemKind::VideoLibrary: file = "album";        break;
            default: break;
        }
        SDL_Texture *tex = nullptr;
        if (file) {
            // Try custom icon pack first (if selected). LoadImageScaled handles
            // both existence check and rescale in one pass, returning nullptr on miss.
            // LoadGlyph separates the artwork from its background field so the
            // theme can colour the field (see Theme::icon_bg); the shipped PNGs
            // are white-on-black with no alpha channel.
            //
            // Loaded at native resolution. Forcing 64x64 here threw away most of
            // a 256x256 pack and left the XMB bar upscaling a 64px texture to
            // 88px, which is exactly as soft as it sounds. There are only ten of
            // these and they are cached, so full size costs little.
            if (m_icon_pack_idx > 0 && m_icon_pack_idx <= (int)m_icon_packs.size()) {
                const std::string &pack = m_icon_packs[m_icon_pack_idx - 1];
                char path[256];
                snprintf(path, sizeof(path), "sdmc:/slaunch/icon_packs/%s/%s.png", pack.c_str(), file);
                tex = m_gfx->LoadGlyph(path, 0, 0);
            }
            // Fall back to built-in icons if custom pack missing or icon not found
            if (!tex) {
                char path[64];
                snprintf(path, sizeof(path), "sdmc:/slaunch/icons/%s.png", file);
                tex = m_gfx->LoadGlyph(path, 0, 0);
            }
            // The built-in set has no music, media, wifi or bluetooth glyph, so
            // those entries drew empty (Metro's Bluetooth and Music tiles among
            // them). The bundled Minimal pack ships all four.
            if (!tex) {
                char path[96];
                snprintf(path, sizeof(path), "sdmc:/slaunch/icon_packs/Minimal/%s.png", file);
                tex = m_gfx->LoadGlyph(path, 0, 0);
            }
        }
        m_sys_icons[(int)kind] = tex; // cache even nullptr so we don't re-stat
        if (!g_phase_done) {
            g_sysicon_n++;
            g_sysicon_ms += (unsigned)((armGetSystemTick() - t_icon0) * 1000
                                       / armGetSystemTickFreq());
        }
        return tex;
    }

    // Not themed by an icon pack - these aren't menu entries, they're button
    // glyphs, so there is exactly one of each rather than one per pack. Same
    // cache-nullptr-on-miss shape as SystemIcon: a hint bar missing one icon
    // still lays out, just without that glyph.
    SDL_Texture *Menu::HintIcon(const char *name) {
        auto it = m_hint_icons.find(name);
        if (it != m_hint_icons.end()) return it->second;
        char path[64];
        snprintf(path, sizeof(path), "sdmc:/slaunch/icons/buttons/%s.png", name);
        SDL_Texture *tex = m_gfx->LoadGlyph(path, 0, 0);
        m_hint_icons[name] = tex;
        return tex;
    }

    void Menu::PanelCard(float x, float y, float w, float h, float r, float sh, SDL_Color fill, Uint8 a) {
        gfx::Gfx::CardStyle cs;
        cs.radius = r; cs.shadow = sh; cs.fill = fill;
        if (!m_gfx->Card(nullptr, x, y, w, h, cs, a))
            m_gfx->FillRect((int)x, (int)y, (int)w, (int)h, WithAlpha(fill, (Uint8)(fill.a * a / 255)));
    }
    // The options overlay, the dialogs and the status toast take the look of
    // the layout they open over, as the Discord banner does: Metro, Blades, NXE
    // and Entropy their own, XMB the PS3's smoked column, Deck its frosted side
    // panel, and the rest the ones in Menu_Look.cpp.
    void Menu::DrawOptions() {
        const Theme &t = m_theme.Current();
        const int n = (int)m_options.size();
        if (n == 0) return;
        PopupBegin();
        if (m_ui_mode == UiMode::Metro) { DrawMetroOptions(); return; }
        if (BladesUi()) { DrawBladesOptions(); return; }
        if (NxeUi())    { DrawNxeOptions(); return; }
        if (EntropyUi()) { DrawEntropyOptions(); return; }
        const int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        const int cur = m_options_cursor;
        const SDL_Color white{ 255, 255, 255, 255 };

        if (m_ui_mode == UiMode::XMB) {
            const int pw = 440, px = W - pw, rh = 50, top = 130;
            const int vis = RowsThatFit(n, top + 26, rh), first = FirstRow(cur, vis, n);
            m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 90 });
            m_gfx->FillRect(px, 0, pw, H, SDL_Color{ 12, 12, 16, 220 });
            m_gfx->FillRect(px, 0, 1, H, SDL_Color{ 255, 255, 255, 50 });
            m_gfx->Text(FontSize::Small, px + 40, 72, SDL_Color{ 170, 170, 170, 255 },
                        Ellipsize(OptionsTitle(), pw - 70, FontSize::Small).c_str());
            for (int k = 0; k < vis; k++) {
                const int i = first + k, y = top + k * rh;
                const bool sel = i == cur;
                PopupRow(i, px, y - 6, pw, rh);
                if (sel) {
                    m_gfx->FillRect(px + 20, y - 6, pw - 40, rh - 6, SDL_Color{ 255, 255, 255, 26 });
                    m_gfx->FillRect(px + 20, y - 6, pw - 40, 1, SDL_Color{ 255, 255, 255, 80 });
                    m_gfx->FillRect(px + 20, y + rh - 13, pw - 40, 1, SDL_Color{ 255, 255, 255, 80 });
                }
                m_gfx->Text(FontSize::Normal, px + 40, y, sel ? white : SDL_Color{ 150, 150, 150, 255 },
                            Ellipsize(m_options[i].label, pw - 80, FontSize::Normal).c_str());
            }
            // The bar's legend would run under the column and be cut in half:
            // shade it out, and give the column its own.
            const int hy = kHintY - 14;
            m_gfx->FillRectGradientV(0, hy - 30, W, 30, SDL_Color{ 0, 0, 0, 0 }, SDL_Color{ 6, 6, 9, 250 });
            m_gfx->FillRect(0, hy, W, H - hy, SDL_Color{ 6, 6, 9, 250 });
            if (m_show_hints) {
                const std::string sel = std::string("A  ") + T("Select") + "      ", back = std::string("B  ") + T("Back");
                const int sw = m_gfx->TextWidth(FontSize::Small, sel.c_str());
                const SDL_Color grey{ 150, 150, 150, 255 };
                m_gfx->Text(FontSize::Small, px + 40, kHintY, grey, sel.c_str());
                m_gfx->Text(FontSize::Small, px + 40 + sw, kHintY, grey, back.c_str());
                HintButton("a", px + 40, sw - 12, kHintY);
                HintButton("b", px + 40 + sw, m_gfx->TextWidth(FontSize::Small, back.c_str()), kHintY);
            }
            return;
        }
        if (m_ui_mode == UiMode::Deck) {
            const int pw = 440, px = W - pw, rh = 54, top = 106;
            const int vis = RowsThatFit(n, top + 26, rh), first = FirstRow(cur, vis, n);
            m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 150 });
            m_gfx->DrawSceneBlurred(px, 0, pw, H, 10);
            m_gfx->FillRect(px, 0, pw, H, WithAlpha(t.bg_top, 205));
            m_gfx->FillRect(px - 2, 0, 2, H, WithAlpha(t.accent, 120));
            m_gfx->Text(FontSize::Large, px + 34, 34, t.title,
                        Ellipsize(OptionsTitle(), pw - 60, FontSize::Large).c_str());
            for (int k = 0; k < vis; k++) {
                const int i = first + k, y = top + k * rh;
                const bool sel = i == cur;
                PopupRow(i, px, y - 6, pw, rh);
                if (sel) {
                    m_gfx->FillRect(px, y - 6, pw, rh - 4, WithAlpha(t.accent, 60));
                    m_gfx->FillRect(px, y - 6, 4, rh - 4, t.accent);
                }
                m_gfx->Text(FontSize::Normal, px + 34, y, sel ? t.title : t.fg,
                            Ellipsize(m_options[i].label, pw - 60, FontSize::Normal).c_str());
            }
            return;
        }
        LkOptions();
    }
    void Menu::DrawStatusToast() {
        if (m_status[0] == '\0') return;
        const u64 now = armGetSystemTick(), freq = armGetSystemTickFreq();
        const float e = (float)(now - m_status_tick) / (float)freq, left = (float)m_status_secs - e;
        if (left <= 0.0f) { m_status[0] = '\0'; return; }
        if (EntropyUi()) { DrawEntropyToast(); return; }
        auto ease = [](float v) { v = std::clamp(v, 0.0f, 1.0f); return 1.0f - (1.0f - v) * (1.0f - v) * (1.0f - v); };
        const Uint8 a = (Uint8)(255 * std::min(1.0f, left / 0.4f));
        const int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        const Theme &t = m_theme.Current();
        const int tw = m_gfx->TextWidth(FontSize::Small, m_status);

        if (m_ui_mode == UiMode::Metro || XboxOld()) {
            // The achievement pill: an accent disc and the words beside it.
            const float h = 64.0f, pw = std::min((float)W - 80.0f, h + 30.0f + (float)tw);
            const float px = (W - pw) / 2.0f, py = H - 150.0f + (1.0f - ease(e / 0.25f)) * 40.0f;
            PanelCard(px, py, pw, h, h / 2, 16.0f, SDL_Color{ 38, 38, 40, 240 }, a);
            PanelCard(px + 8, py + 8, h - 16, h - 16, (h - 16) / 2, 0.0f,
                      XboxOld() ? SDL_Color{ 104, 176, 38, 255 } : m_mt_accent, a);
            m_gfx->Text(FontSize::Small, (int)(px + h + 6), (int)py + 18, SDL_Color{ 255, 255, 255, a },
                        Ellipsize(m_status, (int)(pw - h - 24), FontSize::Small).c_str());
            return;
        }
        if (m_ui_mode == UiMode::XMB) {   // the PS3's smoked box, in from the right
            const int bw = std::min(W - 80, std::max(320, tw + 40)), bh = 54;
            const float x = W - bw - 30 + (1.0f - ease(e / 0.3f)) * (bw + 40), y = 40;
            PanelCard(x, y, (float)bw, (float)bh, 6.0f, 10.0f, SDL_Color{ 20, 20, 24, 215 }, a);
            m_gfx->FillRect((int)x + 6, (int)y, bw - 12, 1, SDL_Color{ 255, 255, 255, (Uint8)(60 * a / 255) });
            m_gfx->Text(FontSize::Small, (int)x + 20, (int)y + 12, SDL_Color{ 255, 255, 255, a },
                        Ellipsize(m_status, bw - 40, FontSize::Small).c_str());
            return;
        }
        if (m_ui_mode == UiMode::Deck) {  // frosted, up from the bottom right
            const int bw = std::min(W - 80, std::max(320, tw + 50)), bh = 58;
            const int x = W - bw - 24, y = (int)(H - bh - 80 + (1.0f - ease(e / 0.3f)) * (bh + 90));
            m_gfx->DrawSceneBlurred(x, y, bw, bh, 10, a);
            m_gfx->FillRect(x, y, bw, bh, WithAlpha(t.bg_top, (Uint8)(215 * a / 255)));
            m_gfx->FillRect(x, y, 4, bh, WithAlpha(t.accent, a));
            m_gfx->Text(FontSize::Small, x + 22, y + 14, WithAlpha(t.title, a),
                        Ellipsize(m_status, bw - 40, FontSize::Small).c_str());
            return;
        }
        LkToast(e, a);
    }
} // namespace sl::menu::ui
