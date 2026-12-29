// {name} in --nav: opens a screen straight away, so every one of them can be
// pictured in every layout without knowing the presses that lead there.
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <SDL3_image/SDL_image.h>
#include "../../source/sl/menu/ui/Menu_Internal.hpp"

#include <cstdio>
#include <string>

namespace sl::menu::ui {

    bool Menu::SimOpen(const std::string &name) {
        // Whatever was open is shut, as if it had been left.
        if (m_screen == Screen::CoverPicker) LeaveCoverPicker();
        m_options_open = false; m_options_sub = 0;
        m_dialog = Dialog::None; m_dialog_title.clear(); m_dialog_note.clear();
        m_ota = OtaStep::Off;
        m_fm_menu_open = false;
        static bool copying = false;
        if (copying) m_fm_running = copying = false;
        m_locked = false; m_lock_mode = 0;
        m_screen = Screen::Main;
        m_sub_scroll = 0;

        u64 id = 0;
        auto open = [&](ItemKind k) { MenuItem it; it.kind = k; ActivateItem(it, id); return true; };
        auto show = [&](Screen s) { m_screen = s; return true; };
        auto options = [&](int sub) { m_options_sub = sub; BuildOptions(); m_options_cursor = 1; m_options_open = true; return true; };
        auto ask = [&](Dialog d, const char *title, const char *note) {
            m_dialog = d; m_dialog_title = title; m_dialog_note = note; m_dialog_cursor = 0; return true;
        };
        auto custom = [&] {
            int at = -1;
            for (int i = 0; i < m_theme.Count(); i++) if (m_theme.IsCustom(i)) at = i;
            return at >= 0 ? at : m_theme.AddCustom();
        };

        if (name == "main")       return true;
        if (name == "options")    return options(0);
        if (name == "more")       return options(Sub_More);
        if (name == "ask")        return ask(Dialog::ConfirmPower, "Restart the console?", "A game is still running. What it has not saved is lost.");
        if (name == "notice")     return ask(Dialog::CrashReport, "slaunch closed unexpectedly", "It left a report on the SD card, in slaunch/crash.");
        if (name == "toast")      { SetStatus("Saved to the album"); return true; }
        if (name == "theming")    return open(ItemKind::Theming);
        if (name == "themes")     return open(ItemKind::Themes);
        if (name == "fonts")      return open(ItemKind::Fonts);
        if (name == "editor")     { m_editing_theme = custom(); m_edit_cursor = 1; return show(Screen::ThemeEditor); }
        if (name == "color")      { OpenColorPicker(&m_nxe_tint, Screen::Theming, false); return true; }
        if (name == "themecolor") {  // a colour of a theme, beside the theme
            m_editing_theme = custom(); m_theme.Select(m_editing_theme); m_edit_cursor = EF_Accent;
            OpenColorPicker(EditorColor(m_theme.CustomAt(m_editing_theme), m_edit_cursor)); return true;
        }
        if (name == "widgets")    { m_widget_cursor = 0; return show(Screen::Widgets); }
        if (name == "widgetopts") { m_widget_sel = m_widget_cursor = 0; m_widgetopt_cursor = 0; return show(Screen::WidgetOptions); }
        if (name == "entries")    { m_sys_cursor = 0; return show(Screen::SysEntries); }
        if (name == "keyboard")   { OpenSearch(); return true; }
        if (name == "music")      return open(ItemKind::MusicPlayer);
        if (name == "homebrew")   return open(ItemKind::HomebrewMenu);
        if (name == "about")      { m_about_scroll = 0; return show(Screen::About); }
        if (name == "power")      return open(ItemKind::Power);
        if (name == "payloads")   { EnterPower(); return show(Screen::Payloads); }
        if (name == "album")      return open(ItemKind::Album);
        if (name == "flowmenu")   return show(Screen::FlowMenu);
        if (name == "flowset")    { m_flowset_cursor = 0; return show(Screen::FlowSettings); }
        if (name == "files")      return open(ItemKind::FileManager);
        if (name == "actions")    { open(ItemKind::FileManager); m_fm_menu_cursor = 1; m_fm_menu_open = true; return true; }
        if (name == "copying")    { open(ItemKind::FileManager); m_fm_op = FmOp::Copy; m_fm_src = "sdmc:/switch/PaintPad.nro"; m_fm_done.store(false); m_fm_running = copying = true; return true; }
        if (name == "network")    return open(ItemKind::Wifi);
        if (name == "bluetooth")  return open(ItemKind::Bluetooth);
        if (name == "covers") {      // for the game the cursor is on
            for (int i = 0; i < (int)m_items.size(); i++) if (m_items[i].kind == ItemKind::Game) { m_cursor = i; break; }
            EnterCoverPicker(PickKind::Cover);
            return true;
        }
        if (name == "grid") {        // ...with the pictures in its folder on the card, as if just fetched
            SimOpen("covers");
            m_pick_state.store((int)PickState::Ready); m_pick_total.store(20); m_pick_have.store(14); m_pick_cursor = 1;
            return true;
        }
        if (name == "deckmenu")   { m_deck_menu_cursor = 0; return show(Screen::DeckMenu); }
        if (name == "decklib")    return show(Screen::DeckLibrary);
        if (name == "mygames")    { MetroOpenLib(0); return true; }
        if (name == "mii")        { OpenMiiPicker(); return true; }
        if (name == "oobe")       { m_oobe_step = 1; return show(Screen::Oobe); }
        if (name == "lock")       { m_locked = true; return true; }
        if (name == "update")     { m_upd_latest = "2.7.0"; m_ota = OtaStep::Busy; m_ota_tick = armGetSystemTick(); return true; }
        if (name == "updated")    { m_upd_latest = "2.7.0"; m_ota = OtaStep::Failed; m_ota_err = "No connection"; m_ota_tick = armGetSystemTick(); return true; }
        printf("[sim] no screen called %s\n", name.c_str());
        return false;
    }

} // namespace sl::menu::ui
