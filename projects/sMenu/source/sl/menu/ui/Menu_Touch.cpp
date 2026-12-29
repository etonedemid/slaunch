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
#include <dirent.h>
#include <sys/stat.h>
#include "Menu_Internal.hpp"

namespace sl::menu::ui {

    // Mirror of DrawKeyboard's layout for touch hit-testing.
    bool Menu::KbKeyAt(int x, int y, int &row, int &col) const {
        const int cx = gfx::Gfx::Width / 2;
        const int top = 250, rowH = 66, keyW = 66;

        // Character rows.
        for (int r = 0; r < 4; r++) {
            const int n    = (int)strlen(kKbRows[r]);
            const int rowW = n * keyW;
            const int x0   = cx - rowW / 2;
            const int ry   = top + r * rowH;
            if (y >= ry - 8 && y < ry + rowH - 8 && x >= x0 && x < x0 + rowW) {
                row = r; col = (x - x0) / keyW;
                if (col >= n) col = n - 1;
                return true;
            }
        }

        // Special row (Shift / Space / Back / Clear / Done).
        const int sy = top + 4 * rowH;
        const int sw = 176, gap = 12;
        const int totW = kKbSpecialCols * sw + (kKbSpecialCols - 1) * gap, sx0 = cx - totW / 2;
        if (y >= sy - 8 && y < sy + rowH - 8) {
            for (int c = 0; c < kKbSpecialCols; c++) {
                const int kx = sx0 + c * (sw + gap);
                if (x >= kx && x < kx + sw) { row = kKbSpecialRow; col = c; return true; }
            }
        }
        return false;
    }
    // Touch input.
    // - Keyboard: tap a key.
    // - Colour picker: tap/drag an R/G/B slider.
    // - Home screen (Main):
    //     * touch on widget -> grab & drag to move, release to drop
    //     * touch elsewhere + short tap -> select item under finger (or launch if already selected)
    //     * touch elsewhere + vertical/horizontal drag beyond threshold -> scroll the list/grid/line/shelf
    // - Submenus (Theming, Themes, etc.): tap on a row selects it.
    // ---- what a tap can press ----------------------------------------------------
    // The hints and pop-up rows are recorded while they are drawn (HintButton,
    // PopupRow), so each of them is pressed exactly where it is seen, in every
    // layout and at every UI size.

    void Menu::HintButton(const char *icon, int x, int w, int y) {
        static constexpr struct { const char *name; Btn b; } kButtons[] = {
            { "a", Btn::A }, { "b", Btn::B }, { "x", Btn::X }, { "y", Btn::Y }, { "l", Btn::L }, { "r", Btn::R },
            { "plus", Btn::Plus }, { "minus", Btn::Minus }, { "up", Btn::Up }, { "down", Btn::Down },
            { "left", Btn::Left }, { "right", Btn::Right } };
        for (const auto &k : kButtons)   // a stick or the whole D-pad is no one button
            if (!strcmp(k.name, icon)) { m_hint_hits.push_back({ x, y - 14, x + w, y + 44, (int)k.b }); return; }
    }
    // The hint under a point, or the nearest within a few pixels of it.
    Btn Menu::HintAt(int x, int y) const {
        int best = 1 << 20;
        Btn b = Btn::None;
        for (const TapBox &h : m_hint_hits) {
            const int dx = std::max({ 0, h.x0 - x, x - h.x1 });
            if (y < h.y0 || y >= h.y1 || dx >= 9) continue;
            // Two rows of them can overlap (Blades): the nearer row's.
            const int d = dx + 16 * std::abs(y - (h.y0 + h.y1) / 2);
            if (d < best) { best = d; b = (Btn)h.id; }
        }
        return b;
    }

    void Menu::PopupBegin() { m_hint_hits.clear(); m_popup_rows.clear(); }
    void Menu::PopupRow(int i, int x, int y, int w, int h) { m_popup_rows.push_back({ x, y, x + w, y + h, i }); }
    int  Menu::RowsThatFit(int n, int chrome, int row_h) {
        return std::clamp((gfx::Gfx::Height - 24 - chrome) / row_h, 1, std::max(1, n));
    }
    int  Menu::FirstRow(int cursor, int vis, int n) {
        return n > vis ? std::clamp(cursor - vis / 2, 0, n - vis) : 0;
    }
    int  Menu::PopupRowAt(int x, int y) const {
        for (const TapBox &r : m_popup_rows)
            if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return r.id;
        return -1;
    }
    bool Menu::PopupOpen() const {
        return m_options_open || m_dialog != Dialog::None || (m_screen == Screen::Files && m_fm_menu_open);
    }
    // A tap on a row chooses it, a tap beside the box steps back out, and a
    // drag scrolls a list longer than its box. A dialog asks something, so a
    // tap beside it is not an answer.
    Menu::Action Menu::PopupTouch(int phase, int x, int y, u64 &out_app_id) {
        const int row = PopupRowAt(x, y);
        if (phase == 0) { m_touch_row = row; m_touch_from = m_options_cursor; return Action::None; }
        if (phase == 1) {
            if (std::abs(y - m_touch_start_y) > 12 || std::abs(x - m_touch_start_x) > 24) m_touch_moved = true;
            const int n = (int)m_options.size();
            if (m_touch_moved && m_options_open && !m_popup_rows.empty() && (int)m_popup_rows.size() < n) {
                const int pitch = std::max(1, m_popup_rows[0].y1 - m_popup_rows[0].y0);
                m_options_cursor = std::clamp(m_touch_from - (y - m_touch_start_y) / pitch, 0, n - 1);
            }
            return Action::None;
        }
        if (m_touch_moved || row != m_touch_row) return Action::None;
        if (row >= 0) {
            (m_options_open ? m_options_cursor : m_dialog != Dialog::None ? m_dialog_cursor : m_fm_menu_cursor) = row;
            return DispatchButton(Btn::A, out_app_id);
        }
        if (m_dialog != Dialog::None || m_popup_rows.empty()) return Action::None;
        // The box is its rows, the title over them and the edge round it.
        const TapBox &first = m_popup_rows.front(), &last = m_popup_rows.back();
        if (x >= first.x0 - 20 && x < first.x1 + 20 && y >= first.y0 - 100 && y < last.y1 + 30) return Action::None;
        return DispatchButton(Btn::B, out_app_id);
    }

    // ---- lists -----------------------------------------------------------------
    // Where a screen's list stands: the position selected (of the rows shown,
    // not a row's own number), how many there are, and the scroll it is drawn with.
    bool Menu::ListState(int &at, int &n, float &scroll) const {
        auto of = [&](const std::vector<int> &rows, int cursor) {
            n  = (int)rows.size();
            at = (int)(std::find(rows.begin(), rows.end(), cursor) - rows.begin());
            if (at >= n) at = 0;
        };
        scroll = m_sub_scroll;
        switch (m_screen) {
            case Screen::Theming:       of(ThemingRows(), m_theming_cursor); break;
            case Screen::ThemeEditor:   of(EditorRows(), m_edit_cursor); scroll = m_edit_scroll; break;
            case Screen::Themes:        at = m_theme_cursor;     n = m_theme.Count() + 1; break;
            case Screen::Fonts:         at = m_font_cursor;      n = (int)m_font_names.size(); break;
            case Screen::Widgets:       at = m_widget_cursor;    n = m_widgets.Count(); break;
            case Screen::WidgetOptions: {
                widgets::IWidget *w = m_widgets.At(m_widget_sel);
                at = m_widgetopt_cursor; n = w ? w->OptionCount() : 0; break;
            }
            case Screen::Homebrew:      at = m_hb_cursor;        n = (int)m_hb.size(); break;
            case Screen::SysEntries:    at = m_sys_cursor;       n = kSysEntryN; break;
            case Screen::Network:       at = m_net_cursor;       n = NET_Count; break;
            case Screen::Bluetooth:     at = m_bt_cursor;        n = BtRowCount(); break;
            case Screen::Power:         at = m_power_cursor;     n = (int)m_power_rows.size(); break;
            case Screen::Payloads:      at = m_payload_cursor;   n = (int)m_payloads.size(); break;
            case Screen::FlowMenu:
                at = m_flow_menu_cursor;
                n  = (int)std::count_if(m_items.begin(), m_items.end(), [](const MenuItem &i) { return FlowMenuItem(i); });
                break;
            case Screen::FlowSettings:  at = m_flowset_cursor;   n = FlowSetRows(); break;
            case Screen::Files:         at = m_fm_cursor;        n = (int)m_fm_list.size();  scroll = m_fm_scroll; break;
            case Screen::Music:         at = m_music_cursor;     n = m_music.TrackCount();   scroll = m_music_scroll; break;
            case Screen::Album:         at = m_album_cursor;     n = (int)m_album.size();    scroll = m_album_scroll; break;
            case Screen::MetroGames: {   // NXE shows Metro's library as a list
                if (m_ui_mode != UiMode::NXE) return false;
                std::vector<int> list;
                MetroLibList(list);
                at = m_metro_lib_cur; n = (int)list.size(); scroll = m_metro_lib_scroll; break;
            }
            case Screen::About:         at = m_about_scroll;     n = std::max(0, (int)m_about_lines.size() - kAboutVisible) + 1; break;
            default: return false;
        }
        at = std::clamp(at, 0, std::max(0, n - 1));
        return n > 0;
    }
    int Menu::ListPitch() const {
        switch (m_screen) {
            case Screen::Homebrew:
            case Screen::FlowSettings: return m_popup_rows.empty() ? kListSpacing : std::max(1, m_popup_rows[0].y1 - m_popup_rows[0].y0);
            case Screen::Files:        return kFmRowH;
            case Screen::Music:        return kMuRowH;
            case Screen::Album:        return 44;
            case Screen::About:        return kAboutRowH;
            case Screen::MetroGames:   return NxeLibPitch();
            default: break;
        }
        // Blades, NXE and Metro show a page of rows at a pitch of their own.
        if (m_ui_mode == UiMode::XMB) return kXmbItemPitch;
        const int page = LkPage().pitch;
        return page ? page : kListSpacing;
    }
    int Menu::ListRowAt(int x, int y) const {
        int at, n; float scroll;
        if (!ListState(at, n, scroll)) return -1;
        int row = -1;
        switch (m_screen) {
            case Screen::About:        return -1;                    // text: it scrolls, nothing to choose
            case Screen::FlowSettings:                               // recorded as drawn
            case Screen::Homebrew:     return PopupRowAt(x, y);
            case Screen::Files:        row = FmRowAt(y); break;
            case Screen::MetroGames:   row = NxeLibRowAt(x, y, scroll, n); break;
            case Screen::Music:
                if (x >= kMuListX - 12 && y >= kMuListY && y < kMuListY + kMuRows * kMuRowH)
                    row = (int)lroundf(m_music_scroll) + (y - kMuListY) / kMuRowH;
                break;
            case Screen::Album: {      // DrawAlbum's rows; the picture beside them is not one
                const int top = gfx::Gfx::Height / 2 - kAlbumRows * kAlbumPitch / 2;
                if (x < (int)(gfx::Gfx::Width * 0.54f) && y >= top && y < top + kAlbumRows * kAlbumPitch)
                    row = (int)std::floor(AlbumTop() + (float)(y - top) / kAlbumPitch);
                break;
            }
            default:
                if (BladesUi())                 row = BladesListRowAt(y, scroll, n);
                else if (EntropyUi())           row = EntListRowAt(y, scroll, n);
                else if (NxeUi())               row = NxeListRowAt(y, scroll, n);
                else if (m_ui_mode == UiMode::Metro) row = MetroListRowAt(y, scroll, n);
                else if (m_ui_mode == UiMode::XMB) {
                    // Unevenly spaced round the cursor (DrawCarouselXmb): the nearest one.
                    if (y < kXmbFadeEnd || y >= kHintY - 8) return -1;
                    int best = kXmbIcon + 1;
                    for (int i = std::max(0, (int)scroll - kXmbAbove - 1); i < n && i <= (int)scroll + kXmbBelow + 1; i++) {
                        const int d = std::abs(y - (kXmbMarginTop + kXmbIcon / 2 + (int)XmbRowOffset((float)i - scroll)));
                        if (d < best) { best = d; row = i; }
                    }
                } else row = LkListRowAt(x, y, scroll, n);
        }
        return row >= 0 && row < n ? row : -1;
    }
    // To a row the way the buttons go there, since a step does more than count
    // on some screens (Themes shows each theme it passes). One sound for the lot.
    void Menu::ListMove(int target) {
        int at, n; float scroll;
        if (!ListState(at, n, scroll)) return;
        target = std::clamp(target, 0, n - 1);
        if (target == at) return;
        const int d = target > at ? 1 : -1;
        u64 id = 0;
        while (at != target) {
            const int want = at + d;
            RouteButton(d > 0 ? Btn::Down : Btn::Up, id);
            if (!ListState(at, n, scroll) || at != want) break;
        }
        m_sfx.Play(audio::Sfx::Move);
    }
    bool Menu::RowNeedsRight() const {
        switch (m_screen) {
            case Screen::Theming:
                return m_theming_cursor == TH_UiMode || m_theming_cursor == TH_TextPos ||
                       m_theming_cursor == TH_ListIcons;
            case Screen::ThemeEditor:
                return m_edit_cursor == EF_Background || m_edit_cursor == EF_Wallpaper || IsBlurRadiusRow(m_edit_cursor) ||
                       m_edit_cursor == EF_IconBgAlpha || IsRibbonRow(m_edit_cursor);
            case Screen::FlowSettings:   // the numbers and the switch, between the layout and Reset
                return m_flowset_cursor > 0 && m_flowset_cursor < FlowSetRows() - 2;
            default: return false;
        }
    }
    // A tap moves to a row, a tap on the one selected presses it, a drag up or
    // down scrolls, and a swipe sideways is Left or Right: it changes a value.
    Menu::Action Menu::ListTouch(int phase, int x, int y, u64 &out_app_id) {
        int at, n; float scroll;
        if (!ListState(at, n, scroll)) return Action::None;
        const int dx = x - m_touch_start_x, dy = y - m_touch_start_y;
        if (phase == 0) { m_touch_from = at; m_touch_row = ListRowAt(x, y); return Action::None; }
        if (phase == 1) {
            if (!m_touch_moved && (std::abs(dy) > 12 || std::abs(dx) > 24)) {
                m_touch_moved = true;
                m_touch_side  = std::abs(dx) > std::abs(dy);
            }
            if (m_touch_moved && !m_touch_side) {
                const int want = std::clamp(m_touch_from - (int)lroundf((float)dy / ListPitch()), 0, n - 1);
                if (want != at) ListMove(want);
            }
            return Action::None;
        }
        if (m_touch_side && std::abs(dx) > 80) {
            // Pages and pictures turn wherever the swipe is; a value changes
            // only on the row under the finger.
            const bool pages = m_screen == Screen::Files || m_screen == Screen::Album || m_screen == Screen::Music ||
                               m_screen == Screen::MetroGames || m_screen == Screen::Homebrew;
            if (!pages) {
                if (m_touch_row < 0) return Action::None;
                ListMove(m_touch_row);
                if (!ListState(at, n, scroll) || at != m_touch_row) return Action::None;
            }
            return DispatchButton(dx > 0 ? Btn::Right : Btn::Left, out_app_id);
        }
        if (m_touch_moved) return Action::None;
        const int row = ListRowAt(x, y);
        if (m_screen == Screen::Album && row < 0 && x >= (int)(gfx::Gfx::Width * 0.54f))
            return DispatchButton(Btn::A, out_app_id);   // the preview opens the selection
        if (row < 0 || row != m_touch_row) return Action::None;
        if (row != at) {
            ListMove(row);
            if (m_screen != Screen::Music) return Action::None;   // a track plays at the first tap
            if (!ListState(at, n, scroll) || at != row) return Action::None;
        }
        return DispatchButton(RowNeedsRight() ? Btn::Right : Btn::A, out_app_id);
    }

    // The content follows the finger, so dragging to the right goes to what is on the left.
    bool Menu::DragKeys(int phase, int x, int y, int px, int py, u64 &out_app_id) {
        if (phase == 0) { m_touch_lx = x; m_touch_ly = y; return false; }
        if (phase == 1) {
            const int dx = std::abs(x - m_touch_start_x), dy = std::abs(y - m_touch_start_y);
            if (!m_touch_moved && dx * dx + dy * dy < 144) return false;
            if (!m_touch_moved) { m_touch_moved = true; m_touch_side = px > 0 && (py <= 0 || dx > dy); }
            const bool fresh = m_nav_fresh;
            m_nav_fresh = false;   // held, as it were: it stops at the ends
            int &last = m_touch_side ? m_touch_lx : m_touch_ly;
            const int now = m_touch_side ? x : y, pitch = m_touch_side ? px : py;
            while (pitch > 0 && std::abs(now - last) >= pitch) {
                const bool fwd = now < last;
                last += fwd ? -pitch : pitch;
                DispatchButton(m_touch_side ? (fwd ? Btn::Right : Btn::Left) : (fwd ? Btn::Down : Btn::Up), out_app_id);
            }
            m_nav_fresh = fresh;
        }
        return m_touch_moved;
    }

    int Menu::TouchContext() const {
        return (int)m_screen | (int)m_dialog << 8 | m_options_sub << 14 | (int)m_options_open << 20 |
               (int)m_fm_menu_open << 21 | (int)m_album_full << 22 | (int)(m_fm_view != nullptr) << 23 | m_oobe_step << 24;
    }

    Menu::Action Menu::OnTouch(int phase, int x, int y, u64 &out_app_id) {
        out_app_id = 0;
        m_used = true;
        if (m_sd_removed) return Action::None;   // frozen: awaiting reboot
        if (m_ota != OtaStep::Off) return Action::None;   // the updater is buttons only
        if (m_launch_tick != 0 || m_return_hold) return Action::None;      // on its way out, or not back yet
        m_return = Return::Off;                           // and nothing waits for the way back
        // The touch that puts the menu back, or opens the lock, does nothing more.
        if (m_boom_state != 0 || Locked()) {
            if (phase != 0) return Action::None;
            m_touch_swallow = true;
            if (m_boom_state != 0) BoomReassemble();
            else if (m_locked && !m_lock_hash) return OnButtonLock(Btn::A);
            return Action::None;
        }
#ifdef SL_QEXT
        // The notification banner sits over every screen: a tap opens its chat.
        if (phase == 0 && m_dialog == Dialog::None && m_screen != Screen::Keyboard && DiscordBannerTouch(x, y))
            m_ban_swallow = true;
        if (m_ban_swallow) {
            if (phase == 2) m_ban_swallow = false;
            return Action::None;
        }
#endif

        // A touch belongs to what it went down on. When it has done its work
        // already, or another screen has come up under it (the Back corner, a
        // game that ended), the rest of it must not press what is there now.
        if (phase == 0) {
            m_touch_ctx     = TouchContext();
            m_touch_swallow = m_touch_moved = m_touch_side = false;
            m_touch_row     = -1;
            m_touch_start_x = x; m_touch_start_y = y;
        } else if (m_touch_swallow || m_touch_ctx != TouchContext()) {
            if (m_drag_active) { m_drag_active = false; m_widgets.SavePositions(); }
            m_touching = m_touch_scroll_active = false;
            m_touch_widget  = -1;
            m_touch_swallow = true;
            return Action::None;
        }

        // ---- the hints along the bottom are buttons, on every screen ----
        // Pressed where the finger lifts, and only if it stayed: one that moves
        // off was starting a drag there. A widget parked over a hint comes first.
        if (phase == 0) {
            const bool widget = m_screen == Screen::Main && !PopupOpen() && WidgetsFloat() && m_widgets.HitTest(x, y) >= 0;
            m_touch_hint = widget ? Btn::None : HintAt(x, y);
            if (m_touch_hint != Btn::None) return Action::None;
        } else if (m_touch_hint != Btn::None) {
            const Btn hint = m_touch_hint;
            const int dx = x - m_touch_start_x, dy = y - m_touch_start_y;
            if (phase == 2) {
                m_touch_hint = Btn::None;
                return HintAt(x, y) == hint ? DispatchButton(hint, out_app_id) : Action::None;
            }
            int at, n; float scroll;
            bool drags = PopupOpen() || m_screen == Screen::Main || m_screen == Screen::CoverPicker ||
                               m_screen == Screen::DeckLibrary || m_screen == Screen::DeckMenu || ListState(at, n, scroll);
#ifdef SL_QEXT
            if (m_screen == Screen::Discord) drags = DiscordDrags();
#endif
            if (!drags || dx * dx + dy * dy < 20 * 20) return Action::None;
            m_touch_hint = Btn::None;
            TouchScreen(0, m_touch_start_x, m_touch_start_y, out_app_id);
        }

        // ---- universal "go back" corner, ahead of every screen-specific
        // branch below so it works the same on all of them. Mirrors
        // DrawBackTap's box exactly. ----
        if (m_screen != Screen::Main && m_screen != Screen::Oobe && phase == 0 && !PopupOpen()) {
            int bx, by;
            BackTapBox(bx, by);
            if (x >= bx && x < bx + kBackTapW && y >= by && y < by + kBackTapH) {
                m_touch_swallow = true;
                return DispatchButton(Btn::B, out_app_id);
            }
        }
        return TouchScreen(phase, x, y, out_app_id);
    }

    Menu::Action Menu::TouchScreen(int phase, int x, int y, u64 &out_app_id) {
        // ---- options, dialogs and the file actions: the rows of the box ----
        if (PopupOpen()) return PopupTouch(phase, x, y, out_app_id);

#ifdef SL_QEXT
        if (m_screen == Screen::Discord && m_dc) {
            OnTouchDiscord(phase, x, y);
            return Action::None;
        }
#endif
        if (m_screen == Screen::MetroGames && m_ui_mode == UiMode::Metro) {
            if (phase != 2) return Action::None;
            return MetroGamesTap(m_touch_start_x, m_touch_start_y, x, y, out_app_id);
        }
        if (m_screen == Screen::MetroGames) {   // NXE's: Show and Sort over a list
            const int k = NxeLibHdrAt(m_touch_start_x, m_touch_start_y);
            if (k >= 0) {
                if (phase != 2 || NxeLibHdrAt(x, y) != k) return Action::None;
                m_metro_lib_hdr = k;
                DispatchButton(Btn::A, out_app_id);
            }
            m_metro_lib_hdr = -1;
            return k >= 0 ? Action::None : ListTouch(phase, x, y, out_app_id);
        }
        // ---- on-screen keyboard: tap a key ----
        if (m_screen == Screen::Keyboard) {
            if (phase != 0) return Action::None;  // act on touch-down only
            int r, c;
            if (KbKeyAt(x, y, r, c)) {
                m_kb_row = r; m_kb_col = c;
                DispatchButton(Btn::A, out_app_id);   // press the key under the finger
            }
            return Action::None;
        }

        // ---- Mii picker: a side steps that way, the middle chooses ----
        if (m_screen == Screen::MiiPicker) {
            if (phase != 0) return Action::None;
            const int at = MiiPickAt(x), first = m_mp_cursor / kMiiPickPage * kMiiPickPage;
            if (at < 0) return OnButtonMiiPicker(Btn::L);
            if (at >= kMiiPickPage) return OnButtonMiiPicker(Btn::R);
            if (first + at == m_mp_cursor) return OnButtonMiiPicker(Btn::A);   // the selected one: choose it
            if (first + at <= (int)m_mii_list.size()) m_mp_cursor = first + at;
            return Action::None;
        }

        // ---- colour picker: tap / drag an R/G/B slider ----
        if (m_screen == Screen::ColorPicker) {
            if (phase == 2 || !m_pick_target) return Action::None;  // act on down + drag
            const int tx = PickerX(), tw = 520, sy = kPickSlidersY, rh = kPickSliderH;
            // The slider it went down on is held until it is let go, however far
            // off the line the finger strays.
            if (phase == 0 && x >= tx - 20 && x <= tx + tw + 20 && y >= sy - 20 && y < sy + 2 * rh + 34)
                m_touch_row = std::clamp((int)lroundf((float)(y - sy - 7) / rh), 0, 2);
            if (m_touch_row < 0) return Action::None;
            Uint8 *ch[3] = { &m_pick_target->r, &m_pick_target->g, &m_pick_target->b };
            m_pick_channel = m_touch_row;
            *ch[m_touch_row] = (Uint8)std::clamp((x - tx) * 255 / tw, 0, 255);
            // Only when the colour being edited IS a theme colour. The picker
            // also edits tile colours, and re-selecting the theme there would
            // switch the active theme to whichever one the editor last had open.
            if (m_pick_preview) m_theme.Select(m_editing_theme);
            return Action::None;
        }

        // ---- Deck: its screens are a grid, a panel and a reader, none of them
        // the row carousel the submenu path below hit-tests ----
        if (m_screen == Screen::DeckLibrary || m_screen == Screen::DeckMenu ||
            m_screen == Screen::DeckNews) {
            // A drag goes through the covers, the rows or the stories.
            if (DragKeys(phase, x, y, m_screen == Screen::DeckNews ? 240 : 0,
                         m_screen == Screen::DeckMenu ? 54 : m_screen == Screen::DeckLibrary ? kDeckLibH + kDeckLibGapY : 0,
                         out_app_id) || phase != 2) return Action::None;

            if (m_screen == Screen::DeckLibrary) {
                const int cell = DeckLibraryAt(x, y);
                if (cell < 0) return Action::None;
                if (cell == m_deck_lib_cursor)
                    return DispatchButton(Btn::A, out_app_id);
                m_deck_lib_cursor = cell;
                return Action::None;
            }
            if (m_screen == Screen::DeckMenu) {
                if (x > kDeckMenuW) return DispatchButton(Btn::B, out_app_id);
                std::vector<int> rows;
                rows.push_back(-1);
                for (int i = 0; i < (int)m_items.size(); i++)
                    if (FlowMenuItem(m_items[i])) rows.push_back(i);
                const int n = (int)rows.size();
                const int top = 106, rh = 54;
                const int visible = (gfx::Gfx::Height - top - 60) / rh;
                int first = 0;
                if (m_deck_menu_cursor >= visible) first = m_deck_menu_cursor - visible + 1;
                const int slot = (y - top + 6) / rh;
                const int idx  = first + slot;
                if (slot < 0 || slot >= visible || idx < 0 || idx >= n)
                    return Action::None;
                if (idx == m_deck_menu_cursor)
                    return DispatchButton(Btn::A, out_app_id);
                m_deck_menu_cursor = idx;
                return Action::None;
            }
            // Reader: the outer thirds page through the stories, as the Cover
            // layout's do.
            if (x < gfx::Gfx::Width / 3)      DispatchButton(Btn::Left, out_app_id);
            else if (x > gfx::Gfx::Width * 2 / 3) DispatchButton(Btn::Right, out_app_id);
            return Action::None;
        }

        const int W = gfx::Gfx::Width;
        // ---- setup: the gallery's sides step through it, a row is chosen or
        // switched, the rest goes on ----
        if (m_screen == Screen::Oobe || m_screen == Screen::Welcome) {
            if (phase != 2) return Action::None;
            const bool choice = m_screen == Screen::Oobe && (m_oobe_step == 1 || m_oobe_step == 2 || m_oobe_step == kOobeSteps - 1);
            const int  dx = x - m_touch_start_x;
            if (choice && std::abs(dx) > 80) return DispatchButton(dx > 0 ? Btn::Left : Btn::Right, out_app_id);
            if (std::abs(dx) > 24 || std::abs(y - m_touch_start_y) > 24) return Action::None;
            const int row = choice ? PopupRowAt(x, y) : -1;
            if (row >= 0 && m_oobe_step != 2) return DispatchButton(Btn::Right, out_app_id);   // the switch
            if (row >= 0 && row != m_theme_cursor) {
                m_theme_cursor = row;
                m_theme.Select(row);
                m_sfx.Play(audio::Sfx::Move);
                return Action::None;
            }
            const bool gallery = choice && m_oobe_step == 1;
            if (gallery && x < W / 3)     return DispatchButton(Btn::Left, out_app_id);
            if (gallery && x > W * 2 / 3) return DispatchButton(Btn::Right, out_app_id);
            return DispatchButton(Btn::A, out_app_id);
        }
        // ---- covers to choose from: a grid that scrolls under the finger ----
        if (m_screen == Screen::CoverPicker) {
            const int have = m_pick_have.load(std::memory_order_acquire);
            const PickGrid g = PickGridOf(m_pick_kind == PickKind::Hero, PickLow());
            if (phase == 0) { m_touch_scroll_start = m_pick_scroll; m_touch_row = CoverPickAt(x, y); return Action::None; }
            const int dy = y - m_touch_start_y;
            if (phase == 1) {
                if (std::abs(dy) > 12 || std::abs(x - m_touch_start_x) > 24) m_touch_moved = true;
                if (m_touch_moved)
                    m_pick_scroll = std::clamp(m_touch_scroll_start - (float)dy / (g.h + kPickGapY), 0.0f,
                                               (float)std::max(0, (have + g.cols - 1) / g.cols - kPickRows));
                return Action::None;
            }
            const int cell = CoverPickAt(x, y);
            if (m_touch_moved) { m_pick_scroll = roundf(m_pick_scroll); return Action::None; }
            if (cell < 0 || cell != m_touch_row) return Action::None;
            if (cell == m_pick_cursor) return DispatchButton(Btn::A, out_app_id);
            m_pick_cursor = cell;
            m_sfx.Play(audio::Sfx::Move);
            return Action::None;
        }
        // ---- every other screen is a list, give or take ----
        if (m_screen != Screen::Main) {
            if (m_screen == Screen::Music && OnTouchMusic(phase, x, y)) return Action::None;
            if (m_screen == Screen::Album && m_album_full) {
                if (phase == 0) OnTouchAlbumFull(x, y);
                return Action::None;
            }
            if (m_screen == Screen::Files && m_fm_view)   // a picture: a tap puts it away
                return phase == 2 ? DispatchButton(Btn::B, out_app_id) : Action::None;
            if (m_screen == Screen::Files && m_fm_running) return Action::None;
            return ListTouch(phase, x, y, out_app_id);
        }

        // ---- home screen ----
        if (phase != 0 && !m_touching) return Action::None;   // went down elsewhere

        // move: either drag a widget or scroll the list/grid/line/shelf
        if (phase == 1) {
            if (m_drag_active) {
                m_widgets.MoveBy(m_drag_widget, x - m_touch_lx, y - m_touch_ly);
                m_touch_lx = x; m_touch_ly = y;
                return Action::None;
            }

            // If not yet scrolling, check if the finger moved enough to start scrolling.
            const int dx_move = x - m_touch_start_x;
            const int dy_move = y - m_touch_start_y;
            const int move_dist_sq = dx_move * dx_move + dy_move * dy_move;
            constexpr int kScrollThresholdSq = 100; // ~10px threshold

            if (m_move_mode) {   // the cursor stays on the entry being moved, and a drag is no tap
                if (move_dist_sq >= kScrollThresholdSq) m_touch_scroll_active = true;
                return Action::None;
            }

            // Deck has no drag-scroll of its own - the cover row follows the
            // cursor and the tab/card strips are tapped, not thrown - so a
            // finger that merely jitters between down and up must never be
            // reclassified as a scroll here, or the phase==2 tap handling
            // below (which is what actually calls DeckTap) gets skipped.
            if (m_ui_mode != UiMode::Deck &&
                !m_touch_scroll_active && move_dist_sq >= kScrollThresholdSq) {
                m_touch_scroll_active = true;
            }

            // Touch scrolling: adjust scroll_pos based on drag distance.
            if (m_touch_scroll_active) {
                const int dx = x - m_touch_start_x;
                const int dy = y - m_touch_start_y;

                // A drag moves the content, not the cursor: the row (or column)
                // sticks to the finger and the selection rides along with it.
                //
                // Every layout places its entries at
                //     position = anchor + (index - scroll) * pitch
                // so the scroll value has to move *against* the drag for the
                // entries to follow it, and dividing by that same pitch is what
                // makes the movement track the finger one-to-one. Getting the
                // pitch wrong is as wrong as getting the sign wrong: the content
                // slides faster or slower than the finger holding it.
                const int last = (int)m_items.size() - 1;
                auto dragged = [&](int delta_px, int pitch) {
                    return m_touch_scroll_start - (float)delta_px / (float)pitch;
                };
                auto clamped = [](float p, int hi) {
                    if (p < 0) p = 0;
                    if (hi >= 0 && p > (float)hi) p = (float)hi;
                    return p;
                };

                // Speed is measured on whichever axis this layout scrolls, so
                // letting go can throw it. Blended rather than taken raw: the
                // last sample before a finger leaves the screen is often a
                // stutter or a tiny jitter, and handing that straight to the
                // fling either kills a genuine throw or launches the row off a
                // twitch.
                ScrollAxis ax = ActiveAxis();
                const float before = ax.pos ? *ax.pos : 0.0f;

                switch (m_ui_mode) {
                    case UiMode::Metro:     // hubs change on the swipe's release
                        break;
                    case UiMode::Line:
                    case UiMode::Entropy:   // the row of games, wherever the finger is
                        m_home_scroll = clamped(dragged(dx, HomePitch()), HomeMaxScroll());
                        HomeSyncCursor();
                        break;
                    case UiMode::Shelf:     // horizontal cover row
                        m_scroll_pos = clamped(dragged(dx, m_shelf_ps ? kPsSmall + kPsGap : ShelfPitch()), last);
                        m_cursor = (int)lroundf(m_scroll_pos);
                        break;
                    case UiMode::Flow: {    // 3D coverflow
                        // Pitch is the on-screen distance between the centre
                        // cover and its neighbour. The row is perspective
                        // projected so that spacing shrinks toward the edges,
                        // but the finger is almost always over the middle, and
                        // matching it there is what makes the drag track.
                        // No clamp when the row is endless - dragging past the
                        // last game simply carries on into the first.
                        m_flow_scroll = m_wrap_nav
                                ? dragged(dx, kFlowPitchPx)
                                : clamped(dragged(dx, kFlowPitchPx),
                                          (int)m_flow_items.size() - 1);
                        SyncCursorFromScroll();
                        break;
                    }
                    case UiMode::XMB:
                        // The open column only. Categories are changed by tapping
                        // the bar, so a diagonal drag can never fight the column.
                        if (m_xmb_col >= 0 && m_xmb_col < (int)m_xmb_cols.size()) {
                            const int lastc = (int)m_xmb_cols[m_xmb_col].items.size() - 1;
                            m_xmb_item_scroll = clamped(dragged(dy, kXmbItemPitch), lastc);
                            m_xmb_item = (int)lroundf(m_xmb_item_scroll);
                            XmbApplyCursor();
                        }
                        break;
                    case UiMode::Blades:    // the open blade's list
                    case UiMode::NXE:       // the open channel's row of cards
                        if (m_xmb_col >= 0 && m_xmb_col < (int)m_xmb_cols.size()) {
                            const int lastc = (int)m_xmb_cols[m_xmb_col].items.size() - 1;
                            m_xmb_item_scroll = clamped(dragged(m_ui_mode == UiMode::NXE ? dx : dy,
                                                                XboxItemPitch()), lastc);
                            m_xmb_item = (int)lroundf(m_xmb_item_scroll);
                            XmbApplyCursor();
                        }
                        break;
                    case UiMode::Grid:      // scrolls by whole rows
                        m_grid_scroll = clamped(dragged(dy, TilePitch()),
                                                TileMaxScroll());
                        break;
                    default:                // List and Cover
                        m_scroll_pos = clamped(dragged(dy, kListSpacing), last);
                        m_cursor = (int)lroundf(m_scroll_pos);
                        break;
                }

                if (ax.pos) {
                    const u64 t = armGetSystemTick();
                    if (m_drag_tick) {
                        const float sdt = (float)(t - m_drag_tick) /
                                          (float)armGetSystemTickFreq();
                        if (sdt > 0.001f) {
                            const float v = (*ax.pos - before) / sdt;
                            m_fling_vel = m_fling_vel * 0.65f + v * 0.35f;
                        }
                    }
                    m_drag_tick = t;
                }
            }

            m_touch_lx = x; m_touch_ly = y;
            return Action::None;
        }

        // up: drop widget or end touch scroll, possibly launching on tap
        if (phase == 2) {
            bool was_widget_drag = false;
            if (m_drag_active) {
                m_drag_active = false;
                m_widgets.SavePositions();
                was_widget_drag = true;
            }

            // If we were scrolling, commit the cursor position.
            bool was_scroll = m_touch_scroll_active;
            m_touch_scroll_active = false;
            m_drag_tick = 0;

            // Below this the finger was placing the row, not throwing it, and it
            // should settle where it was left instead of creeping on.
            if (std::abs(m_fling_vel) < kFlowFlingMin) m_fling_vel = 0.0f;

            // Metro: a sideways swipe is the bumpers.
            if (m_ui_mode == UiMode::Metro && was_scroll && !was_widget_drag) {
                const int dx = x - m_touch_start_x, dy = y - m_touch_start_y;
                m_touching = false; m_touch_widget = -1;
                if (std::abs(dx) > 80 && std::abs(dx) > std::abs(dy)) {
                    Action ma = Action::None;
                    MetroNav(dx < 0 ? Btn::R : Btn::L, ma, out_app_id);
                    return ma;
                }
                return Action::None;
            }
            // An entry being moved: a tap on it puts it down, one anywhere else
            // (a category, a tab) would take the list away from under it.
            if (m_move_mode) {
                m_touching = false; m_touch_widget = -1;
                return !was_widget_drag && !was_scroll && MainItemAt(x, y) == m_cursor
                     ? DispatchButton(Btn::A, out_app_id) : Action::None;
            }
            if (!was_widget_drag && !was_scroll) {
                if (m_ui_mode == UiMode::Metro) {
                    Action ma = Action::None;
                    MetroTap(x, y, out_app_id, ma);
                    m_touching = false; m_touch_widget = -1;
                    return ma;
                }
                // XMB: a tap on the bar opens that category outright.
                if (XmbModel()) {
                    const int c = m_ui_mode == UiMode::Blades ? BladesColAt(x, y)
                                : m_ui_mode == UiMode::NXE    ? NxeColAt(x, y) : XmbColAt(x, y);
                    if (c >= 0) {
                        if (c != m_xmb_col) {
                            m_xmb_col = c; m_xmb_item = 0; m_xmb_item_scroll = 0.0f;
                            XmbApplyCursor();
                        }
                        m_touching = false; m_touch_widget = -1;
                        return Action::None;
                    }
                }
                // Deck: the tab row and the cards are its own, and are not
                // items in the list the shared hit-test walks.
                if (m_ui_mode == UiMode::Deck) {
                    Action da = Action::None;
                    if (DeckTap(x, y, out_app_id, da)) {
                        m_touching = false; m_touch_widget = -1;
                        return da;
                    }
                }
                // Short tap: select or launch item under finger.
                m_touching = false; m_touch_widget = -1;
                const int idx = MainItemAt(x, y);
                if (idx >= 0 && idx < (int)m_items.size()) {
                    if (idx == m_cursor) return DispatchButton(Btn::A, out_app_id);
                    m_cursor = idx;
                    if (XmbModel()) XmbSyncFromCursor();
                    m_sfx.Play(audio::Sfx::Move);
                }
                return Action::None;
            }

            m_touching = false; m_touch_widget = -1;
            return Action::None;
        }

        // down: start widget drag or prepare for touch scroll / tap
        //
        // Catching a coasting row stops it where it is, the way a finger on a
        // spinning wheel does.
        m_fling_vel = 0.0f;
        m_drag_tick = 0;

        m_touching = true;
        m_touch_lx = x; m_touch_ly = y;
        m_touch_start_x = x; m_touch_start_y = y;
        // Each layout keeps its scroll position in its own member, and the drag
        // has to start from the one actually on screen. Flow was missing here
        // and fell through to m_scroll_pos, which belongs to the flat layouts -
        // so touching the shelf yanked it to wherever List or Shelf had last
        // been left, almost always the first cover.
        m_touch_scroll_start = (m_ui_mode == UiMode::Grid) ? m_grid_scroll
                             : XmbModel()                  ? m_xmb_item_scroll
                             : (m_ui_mode == UiMode::Flow) ? m_flow_scroll
                             : (m_ui_mode == UiMode::Entropy || m_ui_mode == UiMode::Line) ? m_home_scroll
                                                           : m_scroll_pos;

        // Check for widget hit first.
        m_touch_widget = WidgetsFloat() ? m_widgets.HitTest(x, y) : -1;   // only where they are drawn
        if (m_touch_widget >= 0) {
            m_drag_active = true; m_drag_widget = m_touch_widget;
            return Action::None;
        }

        // Not on a widget: start in "tap" mode. If the finger moves beyond a
        // threshold before lift, we switch to scrolling.
        m_touch_scroll_active = false;
        return Action::None;
    }
    int Menu::CoverPickAt(int x, int y) const {
        const int have = m_pick_have.load(std::memory_order_acquire);
        if (have <= 0) return -1;
        const PickGrid g = PickGridOf(m_pick_kind == PickKind::Hero, PickLow());
        const int top = PickTop(PickLow()) - (int)(m_pick_scroll * (g.h + kPickGapY));
        for (int i = 0; i < have; i++) {
            const int cx = PickCellX(g, i % g.cols);
            const int cy = top + (i / g.cols) * (g.h + kPickGapY);
            const int row = i / g.cols - (int)m_pick_scroll;
            if (row >= 0 && row < kPickRows && x >= cx && x < cx + g.w && y >= cy && y < cy + g.h)
                return i;
        }
        return -1;
    }
    // Item index under a touch point in Grid mode (mirrors DrawMainGrid), or -1.
    // Entry under a touch point on the tile wall, or -1. Answered from the same
    // packed layout the renderer draws, so a tap always lands on what you see -
    // including the wide tiles, which no row/column arithmetic would cover.
    int Menu::GridItemAt(int px, int py) const {
        std::vector<TileRect> tiles;
        BuildTiles(tiles);
        const int scrollPx = (int)lroundf(m_grid_scroll * TilePitch());
        for (const TileRect &r : tiles) {
            const int y = r.y - scrollPx;
            if (px >= r.x && px < r.x + r.w && py >= y && py < y + r.h)
                return r.item;
        }
        return -1;   // in a gap, or off the wall
    }
    // Item index under a touch point in List mode (inverts the carousel), or -1.
    int Menu::ListItemAt(int /*px*/, int py) const {
        const int center_y = kListCenterY, spacing = kListSpacing;
        const int idx = (int)lroundf(m_scroll_pos + (float)(py - center_y) / spacing);
        return (idx >= 0 && idx < (int)m_items.size()) ? idx : -1;
    }
    // XMB: which category icon is under a touch point, or -1. Only the bar row
    // answers, so a tap on the column below never jumps categories.
    int Menu::XmbColAt(int x, int y) const {
        if (y < XmbTabY() - kXmbIcon || y > XmbTabY() + kXmbIcon) return -1;
        for (int c = 0; c < (int)m_xmb_cols.size(); c++) {
            const int cx = kXmbAnchorX + (int)((float)(c - m_xmb_col_scroll) * kXmbSpacingH);
            if (std::abs(x - cx) <= kXmbSpacingH / 2) return c;
        }
        return -1;
    }
    // XMB: which entry of the open column is under a touch point, or -1. Mirrors
    // the row placement in DrawMainXmb, and the whole row width is tappable.
    int Menu::XmbItemAt(int x, int y) const {
        (void)x;
        if (m_xmb_col < 0 || m_xmb_col >= (int)m_xmb_cols.size()) return -1;
        if (XmbFade(y) <= 0.0f) return -1;
        const auto &items = m_xmb_cols[m_xmb_col].items;

        // Rows are not evenly spaced - the cursor row carries a wide band above
        // and below it - so the placement curve is walked rather than inverted,
        // taking the nearest centre. This is the same loop the renderer runs, so
        // a tap always lands on the row it visually hit.
        const int first = std::max(0, (int)m_xmb_item_scroll - kXmbAbove - 1);
        const int last  = std::min((int)items.size() - 1,
                                   (int)m_xmb_item_scroll + kXmbBelow + 1);
        int best = -1, best_d = 0;
        for (int i = first; i <= last; i++) {
            const int cy = (int)XmbRowY((float)i - m_xmb_item_scroll);
            // The band is a whole icon rather than a row pitch: the cursor row
            // is three pitches clear of the row under it, so a tighter band
            // would leave that gap dead to touch.
            const int d = std::abs(y - cy);
            if (d > kXmbIcon) continue;
            if (best < 0 || d < best_d) { best = i; best_d = d; }
        }
        if (best < 0) return -1;
        return items[best];
    }
    // Item index under a touch point, dispatched by the active layout.
    int Menu::MainItemAt(int x, int y) const {
        const int last = (int)m_items.size() - 1;
        if (m_ui_mode == UiMode::Grid) return GridItemAt(x, y);
        if (m_ui_mode == UiMode::XMB)  return XmbItemAt(x, y);
        if (m_ui_mode == UiMode::Blades) return BladesItemAt(x, y);
        if (m_ui_mode == UiMode::NXE)  return NxeItemAt(x, y);
        if (m_ui_mode == UiMode::Flow) return FlowItemAt(x, y);
        if (m_ui_mode == UiMode::Entropy) return EntItemAt(x, y);
        if (m_ui_mode == UiMode::Deck) return DeckItemAt(x, y);
        if (m_ui_mode == UiMode::Metro) return -1;   // MetroTap does its own hit test
        if (m_ui_mode == UiMode::Line) return LineItemAt(x, y);
        if (m_ui_mode == UiMode::Shelf && m_shelf_ps) {   // PS4 row (see DrawMainShelfPs)
            const int total = last + 1;
            for (int i = std::max(0, (int)m_scroll_pos - 3); i < total; i++) {
                float px, sz;
                PsPlace((float)i - m_scroll_pos, px, sz);
                if (px > gfx::Gfx::Width) break;
                if (x >= px && x < px + sz && y >= kPsTop && y < kPsTop + sz + (i == m_cursor ? kPsBand : 0))
                    return i;
            }
            return -1;
        }
        if (m_ui_mode == UiMode::Shelf) {   // left-anchored uniform row (see DrawMainShelf)
            const int idx = (int)lroundf(m_scroll_pos + (float)(x - kShelfAnchorX) / ShelfPitch());
            return (idx >= 0 && idx <= last) ? idx : -1;
        }
        return ListItemAt(x, y);
    }
} // namespace sl::menu::ui
