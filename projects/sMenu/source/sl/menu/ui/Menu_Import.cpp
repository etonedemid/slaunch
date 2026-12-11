// Brings a setup over from the HOME menu the user had before slaunch: uLaunch,
// CardsNX, or HomeNX before it. The menu asks once per account, the first time
// the main screen comes up (after setup, a crash report or the system-module
// notice), and Theming > "Bring over a setup" asks again any time after.
//
// cfg/Import.cpp does the reading and writing. sl/migrate/Launchers.hpp clears
// what of the old menu could come back over slaunch (uManager, NXToggle,
// HomeNX's hbmenu loader, the modules CardsNX stopped); the installer runs it
// too, and here it covers a card that got slaunch some other way, or kept
// what the installer could not change.
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <SDL3_image/SDL_image.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstring>
#include "Menu_Internal.hpp"

namespace sl::menu::ui {

    namespace {
        // In the account's folder: the menu asks once, whatever the answer.
        constexpr const char *kAsked = "import_asked";
        constexpr const char *kDiscordFile = "sdmc:/slaunch/config/discord.json";

        bool Exists(const std::string &p) { struct stat st {}; return stat(p.c_str(), &st) == 0; }

        // Cut to fit a char[n] on a UTF-8 boundary.
        void CopyName(char *dst, size_t n, const std::string &src) {
            size_t len = std::min(src.size(), n - 1);
            while (len > 0 && len < src.size() && ((unsigned char)src[len] & 0xC0) == 0x80) len--;
            memcpy(dst, src.data(), len);
            dst[len] = '\0';
        }
    }

    bool Menu::FindImport() {
        const AccountUid u = cfg::User();
        m_import_src   = cfg::import::Find("sdmc:", u.uid[0], u.uid[1]);
        m_import_fixes = sl::migrate::PlanCleanup("sdmc:").fixes;
        m_import_avail = !m_import_src.empty();
        return !m_import_src.empty() || !m_import_fixes.empty();
    }

    void Menu::MarkImportAsked() {
        EnsureUserConfigDir();
        if (FILE *f = fopen(GetUserConfigPath(kAsked).c_str(), "w")) fclose(f);
    }

    void Menu::CheckImport() {
        m_import_checked = true;
        if (!g_sd_ok) return;
        const bool any = FindImport();   // also decides Theming's row
        if (!any || Exists(GetUserConfigPath(kAsked))) return;
        AskImport();
    }

    void Menu::AskImport() {
        m_import_discord = false;
        if (!m_import_src.empty()) {
            m_dialog_title = std::string(T("Bring your setup over from")) + " " +
                             cfg::import::Names(m_import_src) + "?";
            m_dialog_note  = T("This brings over folders, the order, names, hidden games, homebrew and "
                               "RetroArch entries, your own icons and covers, and wallpapers. It changes nothing of theirs.");
        } else {
            m_dialog_title = T("Clear up after the old HOME menu?");
            m_dialog_note.clear();
        }
        if (!m_import_fixes.empty()) {
            std::string l;
            for (const auto &f : m_import_fixes) l += (l.empty() ? "" : ". ") + std::string(T(f.what.c_str()));
            m_dialog_note += (m_dialog_note.empty() ? "" : " ") + std::string(T("Also:")) + " " + l + ".";
        }
        m_dialog_cursor = 0;
        m_dialog        = Dialog::ConfirmImport;
    }

    Menu::Action Menu::OnImportAnswer(bool yes) {
        const Dialog which = m_dialog;
        m_dialog = Dialog::None;
        m_dialog_title.clear();
        m_dialog_note.clear();
        if (which == Dialog::ConfirmImport) {
            MarkImportAsked();
            if (!yes) {
                SetStatus("Bring it over any time from Theming");
                return Action::None;
            }
            // A sign-in is not a setting: it gets its own question, and only
            // when slaunch has no sign-in yet.
            if (!Exists(kDiscordFile)) {
                for (const auto &s : m_import_src) {
                    if (s.discord.empty()) continue;
                    m_dialog_title = std::string(T("Sign in to Discord as")) + " " + s.discord[0] + "?";
                    m_dialog_note  = std::string(T("slaunch uses the same sign-in as")) + " " + s.name + ". " +
                                     T("Discord may limit or close accounts that use unofficial clients like slaunch. "
                                     "You take that risk.");
                    m_dialog_cursor = 0;
                    m_dialog        = Dialog::ConfirmImportDiscord;
                    return Action::None;
                }
            }
        } else {
            m_import_discord = yes;   // no (or B) still brings the rest over
        }
        m_import_step = 1;
        SetStatus("Bringing your setup over...");
        return Action::None;
    }

    void Menu::RunImport() {
        m_import_step = 0;
        if (!g_sd_ok) return;
        EnsureUserConfigDir();
        const std::string ud = cfg::Dir();

        cfg::import::Result all;
        std::string wallpaper, theme_name;
        for (const auto &s : m_import_src) {
            const cfg::import::Result r = cfg::import::Run(s, "sdmc:", ud, m_import_discord);
            all.folders += r.folders;     all.ordered += r.ordered;     all.names += r.names;
            all.hidden += r.hidden;       all.pins += r.pins;           all.shortcuts += r.shortcuts;
            all.pictures += r.pictures;   all.wallpapers += r.wallpapers; all.songs += r.songs;
            all.sgdb_key |= r.sgdb_key;   all.discord |= r.discord;
            if (wallpaper.empty() && !r.wallpaper.empty()) { wallpaper = r.wallpaper; theme_name = r.theme; }
        }
        const size_t fixes = m_import_fixes.size();
        if (fixes) sl::migrate::ApplyCleanup(m_import_fixes);
        m_import_fixes = sl::migrate::PlanCleanup("sdmc:").fixes;   // what did not take

        // The wallpaper that was on becomes a theme of its own (the colours of
        // the one in use) and goes on. A second import finds that theme again.
        if (!wallpaper.empty() && wallpaper.size() < sizeof(Theme::wallpaper)) {
            int idx = -1;
            for (int i = BuiltinThemeCount; i < m_theme.Count(); i++)
                if (wallpaper == m_theme.CustomAt(i).wallpaper) { idx = i; break; }
            if (idx < 0) {
                idx = m_theme.AddCustom();
                Theme &t = m_theme.CustomAt(idx);
                CopyName(t.name, sizeof(t.name), theme_name.empty() ? std::string("Imported") : theme_name);
                CopyName(t.wallpaper, sizeof(t.wallpaper), wallpaper);
            }
            m_theme.Select(idx);
            m_theme.Save();
        }
        g_custom_art_any = -1;   // custom/ may exist now

        // "slaunch brought over 2 folders, the order. It also cleared up 1 old
        // file. slaunch restarts now to load it all."
        const std::string got = all.Summary(T);
        const size_t cleared = fixes > m_import_fixes.size() ? fixes - m_import_fixes.size() : 0;
        std::string note;
        if (!got.empty()) note = std::string(T("slaunch brought over")) + " " + got + ".";
        if (cleared) {
            char b[128];
            snprintf(b, sizeof(b), "%s %zu %s.", got.empty() ? T("slaunch cleared up") : T("It also cleared up"),
                     cleared, cleared == 1 ? T("old file") : T("old files"));
            note += (note.empty() ? "" : " ") + std::string(b);
        }
        m_dialog_title  = note.empty() ? T("Nothing new to bring over") : T("Done");
        m_dialog_note   = note + (note.empty() ? "" : " ") + T("slaunch restarts now to load it all.");
        m_dialog_cursor = 0;
        m_dialog        = Dialog::ImportDone;
    }

}
