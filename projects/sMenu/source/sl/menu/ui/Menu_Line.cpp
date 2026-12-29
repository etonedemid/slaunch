// Line: the console's own HOME Menu, with slaunch's things in it. The account
// top left, the clock and the battery top right, a row of large icons, and
// under it the system's entries as round buttons. It wears slaunch's theme, or
// the HOME Menu's white or black, and Theming sets the size and the shape of
// what stands on it.
//
// The rows themselves - what is in them, the cursor, moving an entry, how the
// games scroll - are shared with Entropy, which has the same arrangement.
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cmath>
#include "Menu_Internal.hpp"

namespace sl::menu::ui {

    namespace {
        constexpr int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        constexpr int kTiles[3] = { 200, 256, 312 };
        constexpr int kLeft = 100, kGap = 16, kMidY = 308;       // the icons: where the first stands, and their middle
        constexpr int kBtn = 78, kBtnY = 514, kGlyph = 42;       // the system's buttons
        constexpr int kFaceX = 60, kFaceY = 26, kFace = 56;      // the account
        constexpr int kLip = 4, kRing = 5;                       // the frame: a gap, then a line of light

        SDL_Color Mix(SDL_Color a, SDL_Color b, float t) {
            auto ch = [t](Uint8 x, Uint8 y) { return (Uint8)std::lround(x + (y - x) * t); };
            return { ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), 255 };
        }
        bool Dark(SDL_Color c) { return c.r * 299 + c.g * 587 + c.b * 114 < 128000; }
        // What the HOME Menu gives its own buttons, and the like for ours.
        SDL_Color ButtonInk(ItemKind k, bool black) {
            switch (k) {
                case ItemKind::Album:        return { 40, 130, 240, 255 };
                case ItemKind::WebBrowser:   return { 250, 130, 30, 255 };
                case ItemKind::HomebrewMenu: return { 235, 60, 60, 255 };
                case ItemKind::MusicPlayer:  return { 225, 60, 140, 255 };
                case ItemKind::MiiEdit:      return { 90, 180, 60, 255 };
                case ItemKind::RandomGame:   return { 150, 90, 225, 255 };
                case ItemKind::FileManager:  return { 240, 170, 30, 255 };
                case ItemKind::Discord:      return { 100, 115, 245, 255 };
                case ItemKind::Wifi: case ItemKind::Bluetooth: return { 20, 165, 200, 255 };
                default:                     return black ? SDL_Color{ 225, 225, 228, 255 } : SDL_Color{ 96, 96, 102, 255 };
            }
        }
    }

    // ---------------------------------------------------------------------------
    // The rows of a home screen like the HOME Menu's (Entropy's too)
    // ---------------------------------------------------------------------------
    // The cursor stays one place in m_items, so launching, options and moving
    // work as they do everywhere.
    void Menu::HomeRows() {
        for (auto &r : m_home_row) r.clear();
        for (int i = 0; i < (int)m_items.size(); i++) {
            const ItemKind k = m_items[i].kind;
            if (k == ItemKind::WidgetTile) continue;
            m_home_row[UpperRow(k) ? 0 : m_ui_mode == UiMode::Line && k == ItemKind::UserPage ? 2 : 1].push_back(i);
        }
    }
    // Which row the cursor is in, and where in it.
    bool Menu::HomeAt(int &row, int &at) const {
        for (row = 0; row < 3; row++) {
            const auto it = std::lower_bound(m_home_row[row].begin(), m_home_row[row].end(), m_cursor);
            if (it != m_home_row[row].end() && *it == m_cursor) { at = (int)(it - m_home_row[row].begin()); return true; }
        }
        for (row = 0; row < 2 && m_home_row[row].empty();) row++;
        at = 0;
        return false;
    }
    int Menu::HomePitch() const { return m_ui_mode == UiMode::Line ? LnTileSize() + kGap : kEntPitch; }
    int Menu::HomeShown() const { return m_ui_mode == UiMode::Line ? (W - kLeft - 40 + kGap) / HomePitch() : 4; }
    int Menu::HomeMaxScroll() const { return std::max(0, (int)m_home_row[0].size() - HomeShown()); }
    void Menu::HomeSyncCursor() {   // a finger or a throw moved the row: the cursor stays on what is in sight
        HomeRows();
        m_home_want = (int)std::lround(m_home_scroll);
        if (m_home_row[0].empty()) return;
        int row, at;
        if (!HomeAt(row, at) || row != 0) at = m_home_last[0];
        const int lo = (int)std::ceil(m_home_scroll - 0.05f), hi = lo + HomeShown() - 1;
        at = std::clamp(std::clamp(at, lo, hi), 0, (int)m_home_row[0].size() - 1);
        m_cursor = m_home_row[0][at];
    }
    // Before a frame is drawn: the cursor on something, and the row scrolled only
    // as far as it must be to keep that in sight.
    void Menu::HomeFollow(int &row, int &at) {
        // It opens on the first game, as the HOME Menu does, whatever the list starts with.
        if (!m_home_placed && !m_home_row[0].empty()) {
            m_cursor = m_home_row[0][0];
            m_home_placed = !m_loading;
        }
        if (!HomeAt(row, at)) m_cursor = m_home_row[row][0];
        m_home_last[row] = at;
        const int shown = HomeShown(), most = HomeMaxScroll();
        m_home_scroll = std::clamp(m_home_scroll, 0.0f, (float)most);
        if (ScrollBusy()) { m_home_want = (int)std::lround(m_home_scroll); return; }
        if (row == 0) {
            if (at < m_home_want) m_home_want = at;
            if (at > m_home_want + shown - 1) m_home_want = at - shown + 1;
        }
        m_home_want = std::clamp(m_home_want, 0, most);
        m_home_scroll += ((float)m_home_want - m_home_scroll) * 0.30f;
        if (std::abs((float)m_home_want - m_home_scroll) < 0.01f) m_home_scroll = (float)m_home_want;
    }
    bool Menu::HomeNav(Btn b) {
        HomeRows();
        int row, at;
        if (!HomeAt(row, at) && m_home_row[row].empty()) return false;
        const int n = (int)m_home_row[row].size();
        m_home_placed = true;
        auto go = [&](int r, int i) {
            m_cursor = m_home_row[r][std::clamp(i, 0, (int)m_home_row[r].size() - 1)];
        };
        m_home_last[row] = at;
        if (b == Btn::Left || b == Btn::Right) {
            const int to = at + (b == Btn::Right ? 1 : -1);
            if (to >= 0 && to < n) go(row, to);
            else if (m_nav_fresh && m_wrap_nav) go(row, to < 0 ? n - 1 : 0);
            return true;
        }
        if (b == Btn::L || b == Btn::R) { go(row, at + (b == Btn::R ? HomeShown() : -HomeShown())); return true; }
        if (b != Btn::Down && b != Btn::Up) return false;
        // Top to bottom: the account, the games, the system's.
        static constexpr int kUnder[3] = { 1, -1, 0 }, kOver[3] = { 2, 0, -1 };
        const int *next = b == Btn::Down ? kUnder : kOver;
        int to = next[row];
        while (to >= 0 && m_home_row[to].empty()) to = next[to];
        if (to < 0) return true;
        if (m_ui_mode == UiMode::Line && row == 0 && to == 1) {   // the button nearest under the icon
            int x0, pitch;
            LnBtnPlace(x0, pitch);
            const float cx = kLeft + ((float)at - m_home_scroll) * HomePitch() + LnTileSize() / 2.0f;
            m_home_last[1] = (int)std::lround((cx - x0 - kBtn / 2.0f) / pitch);
        }
        go(to, m_home_last[to]);
        return true;
    }
    // Moving an entry: past its neighbour in the row it is in, whatever stands
    // between the two in the whole list.
    bool Menu::HomeMove(Btn b) {
        if (b == Btn::Up || b == Btn::Down) return true;
        if (b != Btn::Left && b != Btn::Right) return false;
        HomeRows();
        int row, at;
        const int dir = b == Btn::Right ? 1 : -1;
        if (!HomeAt(row, at) || at + dir < 0 || at + dir >= (int)m_home_row[row].size()) return true;
        for (int n = std::abs(m_home_row[row][at + dir] - m_home_row[row][at]); n > 0; n--) MoveSelected(dir);
        return true;
    }
    void Menu::NetPoll() {
        const u64 now = armGetSystemTick();
        if (m_ent_net_tick != 0 && (now - m_ent_net_tick) / armGetSystemTickFreq() < 5) return;
        NifmInternetConnectionType type{}; u32 strength = 0; NifmInternetConnectionStatus st{};
        m_ent_online = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &st)) &&
                       st == NifmInternetConnectionStatus_Connected;
        m_ent_net_tick = now;
    }

    // ---------------------------------------------------------------------------
    // Line's style
    // ---------------------------------------------------------------------------
    bool Menu::LineUi() const {
        return m_ui_mode == UiMode::Line && m_screen != Screen::Oobe && m_screen != Screen::Welcome;
    }
    void Menu::LineTheme(Theme &t) {
        const bool black = m_ln_colors == LC_Black;
        t.bg_top = t.bg_bottom = black ? SDL_Color{ 45, 45, 45, 255 } : SDL_Color{ 235, 235, 235, 255 };
        t.fg = t.title = black ? SDL_Color{ 255, 255, 255, 255 } : SDL_Color{ 45, 45, 45, 255 };
        t.dim = black ? SDL_Color{ 165, 165, 168, 255 } : SDL_Color{ 112, 112, 116, 255 };
        t.accent = black ? SDL_Color{ 0, 225, 190, 255 } : SDL_Color{ 40, 80, 235, 255 };
        t.icon_bg = black ? SDL_Color{ 80, 80, 82, 255 } : SDL_Color{ 255, 255, 255, 255 };
        t.icon_fg = black ? SDL_Color{ 235, 235, 238, 255 } : SDL_Color{ 96, 96, 102, 255 };
        t.icon_bg_alpha = 255;
        t.wallpaper[0] = '\0';
        t.background_style = BackgroundStyle_Gradient;
    }
    void Menu::LineStep(int row, int dir) {
        auto step = [dir](int &v, int n) { v = (v + dir + n) % n; };
        if (row == TH_LnColors) {
            step(m_ln_colors, LC_Count);
            m_wallpaper_theme = -1;   // the theme's backdrop comes (or goes) on the next frame
            if (m_ln_colors != LC_Theme) m_video_player.Close();
            m_bd_key.clear();
        }
        if (row == TH_LnSize)    step(m_ln_size, 3);
        if (row == TH_LnButtons) step(m_ln_buttons, 3);
        if (row == TH_LnCorners) m_ln_round = !m_ln_round;
        if (row == TH_LnNames)   m_ln_names = !m_ln_names;
    }
    int Menu::LnTileSize() const { return kTiles[m_ln_size]; }
    // With the names under the icons there is nothing over them, so they stand higher.
    int Menu::LnTileY() const { return kMidY - LnTileSize() / 2 - (m_ln_names ? 34 : 0); }
    // The frame's colour, in a slow pulse.
    SDL_Color Menu::LnFocus() const {
        const Theme &t = m_theme.Current();
        const SDL_Color c = m_ln_colors == LC_White ? SDL_Color{ 0, 184, 216, 255 } : t.accent;
        const float glow = (SelectionGlow() - 0.60f) / 0.40f;   // 0..1
        return Mix(c, Dark(t.bg_bottom) ? SDL_Color{ 255, 255, 255, 255 } : SDL_Color{ 120, 235, 245, 255 }, 0.45f * glow);
    }
    // What a system entry's icon stands on: the theme's plate, or a shade of its
    // background where the theme has none.
    SDL_Color Menu::LnPlate() const {
        const Theme &t = m_theme.Current();
        if (t.icon_bg_alpha > 40) return IconPlate(t, 255);
        return WithAlpha(Mix(Mix(t.bg_top, t.bg_bottom, 0.7f), t.fg, 0.20f), 235);
    }
    // A panel or a picked row: a step off the background.
    SDL_Color Menu::LnFace() const {
        const Theme &t = m_theme.Current();
        return Mix(Mix(t.bg_top, t.bg_bottom, 0.5f), Dark(t.bg_bottom) ? t.fg : SDL_Color{ 255, 255, 255, 255 },
                   Dark(t.bg_bottom) ? 0.08f : 0.55f);
    }
    // The selection: a line of light round something, a little off it.
    void Menu::LnRing(const SDL_FRect &r, float radius, Uint8 a) {
        const Theme &t = m_theme.Current();
        const float o = kLip + kRing;
        const SDL_Rect sq{ (int)(r.x - o), (int)(r.y - o), (int)(r.w + 2 * o), (int)(r.h + 2 * o) };
        if (radius < 1.0f) { LkOutline(sq, kRing, WithAlpha(LnFocus(), a)); return; }
        gfx::Gfx::CardStyle cs;
        cs.radius = radius + o; cs.shadow = 10.0f; cs.fill = LnFocus();
        if (!m_gfx->Card(nullptr, r.x - o, r.y - o, r.w + 2 * o, r.h + 2 * o, cs, a)) { LkOutline(sq, kRing, WithAlpha(LnFocus(), a)); return; }
        cs.radius = radius + kLip; cs.shadow = 0.0f;
        cs.fill = Mix(t.bg_top, t.bg_bottom, std::clamp((r.y + r.h / 2) / H, 0.0f, 1.0f));
        m_gfx->Card(nullptr, r.x - kLip, r.y - kLip, r.w + 2 * kLip, r.h + 2 * kLip, cs, a);
    }

    // ---------------------------------------------------------------------------
    // What stands on it
    // ---------------------------------------------------------------------------
    void Menu::LnTile(const MenuItem &it, int x, int y, int size, bool shade) {
        const Theme &t = m_theme.Current();
        if (!UpperRow(it.kind)) { LnButton(it, x, y, size); return; }
        gfx::Gfx::CardStyle cs;
        cs.radius = m_ln_round ? size / 16.0f : 0.0f;
        cs.shadow = shade ? 7.0f : 0.0f;
        SDL_Texture *art = ItemArt(it), *glyph = art ? nullptr : SystemIcon(it.kind);
        // A picture that is not square (a box, RetroArch's) keeps its shape, on a plate.
        const float shape = art && it.kind == ItemKind::Homebrew && !HbCustomIcon(it) ? m_hb_icons.Stretch(it.hb_icon) : 1.0f;
        const bool square = shape > 0.99f && shape < 1.01f;
        cs.fill = art && square ? t.bg_bottom : LnPlate();
        const bool carded = m_gfx->Card(art && square ? art : nullptr, (float)x, (float)y, (float)size, (float)size, cs);
        if (!carded) m_gfx->FillRect(x, y, size, size, cs.fill);
        if (art && (!square || !carded)) {
            const int w = shape < 1 ? (int)(size * shape) : size, h = shape > 1 ? (int)(size / shape) : size;
            m_gfx->DrawImage(art, x + (size - w) / 2, y + (size - h) / 2, w, h);
        }
        if (!art && !ArtComing(it)) {   // nothing to show for it: its kind, and its name
            const int g = size * 3 / 8;
            if (glyph) m_gfx->DrawImageTinted(glyph, x + (size - g) / 2, y + size / 2 - g * 3 / 4, g, g, IconTint(t, 255));
            m_gfx->TextCentered(FontSize::Small, x + size / 2, y + size * 3 / 4, t.fg, Ellipsize(it.name, size - 24, FontSize::Small).c_str());
        }
        if (it.is_favourite) {   // a star in the corner
            const float cx = x + size - 24.0f, cy = y + 24.0f;
            m_gfx->FillRect(x + size - 42, y + 6, 36, 36, SDL_Color{ 0, 0, 0, 130 });
            for (int i = 0; i < 10; i++) {
                auto pt = [&](int k, float &px, float &py) {
                    const float r = k % 2 ? 5.0f : 12.5f, an = -1.5708f + k * 0.62832f;
                    px = cx + r * cosf(an); py = cy + r * sinf(an);
                };
                float ax, ay, bx, by;
                pt(i, ax, ay); pt(i + 1, bx, by);
                m_gfx->FillTriangle((int)cx, (int)cy, (int)std::lround(ax), (int)std::lround(ay), (int)std::lround(bx), (int)std::lround(by),
                                    SDL_Color{ 255, 205, 60, 255 });
            }
        }
        if (it.app_id != 0 && it.app_id == m_suspended) {   // on its lower edge: it is running
            const char *s = T("Running");
            const int lh = m_gfx->LineHeight(FontSize::Small), w = std::min(size - 20, m_gfx->TextWidth(FontSize::Small, s) + 26);
            const SDL_Color c = LnFocus();
            gfx::Gfx::CardStyle p;
            p.radius = m_ln_round ? (lh + 8) / 2.0f : 0.0f; p.shadow = 0.0f; p.fill = c;
            const int px = x + 10, py = y + size - lh - 18;
            if (!m_gfx->Card(nullptr, (float)px, (float)py, (float)w, (float)(lh + 8), p)) m_gfx->FillRect(px, py, w, lh + 8, c);
            m_gfx->TextCentered(FontSize::Small, px + w / 2, py + 4, Dark(c) ? SDL_Color{ 255, 255, 255, 255 } : SDL_Color{ 20, 20, 24, 255 },
                                Ellipsize(s, w - 12, FontSize::Small).c_str());
        }
    }
    void Menu::LnButton(const MenuItem &it, int x, int y, int size) {
        const Theme &t = m_theme.Current();
        if (m_ln_buttons != 2) {
            gfx::Gfx::CardStyle cs;
            cs.radius = m_ln_buttons == 0 ? size / 2.0f : m_ln_round ? size / 7.0f : 0.0f;
            cs.shadow = 6.0f;
            cs.fill = LnPlate();
            if (!m_gfx->Card(nullptr, (float)x, (float)y, (float)size, (float)size, cs)) m_gfx->FillRect(x, y, size, size, cs.fill);
        }
        const int g = size * kGlyph / kBtn;
        const SDL_Color ink = m_ln_colors == LC_Theme ? IconTint(t, 255) : ButtonInk(it.kind, m_ln_colors == LC_Black);
        if (SDL_Texture *icon = SystemIcon(it.kind)) m_gfx->DrawImageTinted(icon, x + (size - g) / 2, y + (size - g) / 2, g, g, ink);
        else m_gfx->TextCentered(FontSize::Large, x + size / 2, y + (size - m_gfx->LineHeight(FontSize::Large)) / 2, ink,
                                 Ellipsize(it.name, size, FontSize::Large).c_str());
    }
    // The system's row: in the middle, closer together when there is much of it.
    void Menu::LnBtnPlace(int &x0, int &pitch) const {
        const int n = std::max(1, (int)m_home_row[1].size());
        pitch = std::min(kBtn + 26, (W - 2 * kFaceX - kBtn) / std::max(1, n - 1));
        x0 = (W - ((n - 1) * pitch + kBtn)) / 2;
    }

    // A button as the HOME Menu's legend shows it: filled, with its letter cut out.
    void Menu::LnCap(const char *icon, int x, int cy, SDL_Color ink) {
        const Theme &t = m_theme.Current();
        const SDL_Color hole = Mix(t.bg_top, t.bg_bottom, 0.95f);
        const std::string s = icon;
        const bool wide = s == "l" || s == "r";
        gfx::Gfx::CardStyle cs;
        cs.radius = wide ? 5.0f : kLnCap / 2.0f; cs.shadow = 0.0f; cs.fill = ink;
        const int h = wide ? kLnCap - 6 : kLnCap, cx = x + kLnCap / 2;
        if (!m_gfx->Card(nullptr, (float)x, cy - h / 2.0f, (float)kLnCap, (float)h, cs)) m_gfx->FillRect(x, cy - h / 2, kLnCap, h, ink);
        if (s == "plus" || s == "minus" || s == "dpad") {
            const int arm = 7, th = s == "dpad" ? 5 : 3;
            m_gfx->FillRect(cx - arm, cy - th / 2, 2 * arm, th, hole);
            if (s != "minus") m_gfx->FillRect(cx - th / 2 - 1, cy - arm, th, 2 * arm, hole);
        } else if (s == "up" || s == "down") {
            const int d = s == "up" ? -5 : 5;
            m_gfx->FillTriangle(cx - 6, cy - d / 2, cx + 6, cy - d / 2, cx, cy + d, hole);
        } else if (s == "left" || s == "right") {
            const int d = s == "left" ? -5 : 5;
            m_gfx->FillTriangle(cx - d / 2, cy - 6, cx - d / 2, cy + 6, cx + d, cy, hole);
        } else {
            const char c[2] = { (char)toupper((unsigned char)s[0]), '\0' };
            m_gfx->TextCentered(FontSize::Small, cx, cy - m_gfx->LineHeight(FontSize::Small) / 2, hole, c);
        }
    }

    // Top right on every screen; top left the account at home, and the title elsewhere.
    void Menu::DrawLineHeader(const char *title) {
        const Theme &t = m_theme.Current();
        NetPoll();
        const time_t now = time(nullptr);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        char clock[16], date[32], batt[16];
        strftime(clock, sizeof(clock), "%H:%M", &tm_now);
        strftime(date, sizeof(date), "%a %b %d", &tm_now);
        const u32 charge = sys::BatteryPercent();
        const bool plugged = sys::Charging();
        snprintf(batt, sizeof(batt), "%lu%%", (unsigned long)charge);
        const int cy = kFaceY + kFace / 2, sy = cy - m_gfx->LineHeight(FontSize::Small) / 2, ny = cy - m_gfx->LineHeight(FontSize::Normal) / 2;
        const SDL_Color ink = charge <= 15 && !plugged ? SDL_Color{ 235, 70, 70, 255 } : t.fg;
        int x = ScreenRight() - 48 - 35;
        LkOutline({ x, cy - 9, 32, 18 }, 2, ink);
        m_gfx->FillRect(x + 32, cy - 4, 3, 8, ink);
        m_gfx->FillRect(x + 4, cy - 5, std::max(2, (int)(24 * std::min(charge, 100u) / 100)), 10, plugged ? t.accent : ink);
        x -= 10 + m_gfx->TextWidth(FontSize::Small, batt);
        m_gfx->Text(FontSize::Small, x, sy, ink, batt);
        x -= 20 + 26;
        if (SDL_Texture *w = SystemIcon(ItemKind::Wifi)) m_gfx->DrawImageTinted(w, x, cy - 13, 26, 26, t.fg, m_ent_online ? 255 : 80);
        x -= 20 + m_gfx->TextWidth(FontSize::Normal, clock);
        m_gfx->Text(FontSize::Normal, x, ny, t.fg, clock);
        x -= 14 + m_gfx->TextWidth(FontSize::Small, date);
        m_gfx->Text(FontSize::Small, x, sy, t.dim, date);
        if (m_usb.connected) { DrawUsbTag(x - 18, sy); x -= 18 + m_gfx->TextWidth(FontSize::Small, "USB"); }
        m_ln_status_x = x;
        if (m_screen != Screen::Main) {
            m_gfx->FillRect(30, kLnTopY, ScreenRight() - 60, 1, WithAlpha(t.fg, 110));
            if (title && *title) LkTitle(title);
            return;
        }

        // The account: a way into the user's page, one row over the games.
        int row, at;
        const bool sel = HomeAt(row, at) && row == 2;
        const float round = m_ln_buttons == 1 ? (m_ln_round ? kFace / 7.0f : 0.0f) : kFace / 2.0f;
        if (sel) {
            LnRing({ kFaceX, kFaceY, kFace, kFace }, round);
            LaunchMark({ kFaceX, kFaceY, kFace, kFace });
            const MenuItem &it = m_items[m_cursor];
            const std::string s = m_nickname[0] ? it.name + "  \u00b7  " + m_nickname : it.name;
            m_gfx->Text(FontSize::Normal, kFaceX + kFace + 24, ny, t.accent,
                        Ellipsize(s, m_ln_status_x - kFaceX - kFace - 48, FontSize::Normal).c_str());
        }
        gfx::Gfx::CardStyle cs;
        cs.radius = round; cs.shadow = 5.0f; cs.fill = LnPlate();
        SDL_Texture *av = MetroAvatar();
        if (!m_gfx->Card(av, kFaceX, kFaceY, kFace, kFace, cs) && av) m_gfx->DrawImage(av, kFaceX, kFaceY, kFace, kFace);
        if (!av) if (SDL_Texture *g = SystemIcon(ItemKind::UserPage))
            m_gfx->DrawImageTinted(g, kFaceX + 13, kFaceY + 13, kFace - 26, kFace - 26, m_ln_colors == LC_Theme ? IconTint(t, 255) : t.icon_fg);
    }

    // ---------------------------------------------------------------------------
    // The main screen
    // ---------------------------------------------------------------------------
    int Menu::LineItemAt(int x, int y) const {
        const int size = LnTileSize(), top = LnTileY();
        if (!m_home_row[2].empty() && x < kFaceX + kFace + 16 && y < kFaceY + kFace + 14) return m_home_row[2][0];
        if (y >= top - 40 && y < top + size + 34) {
            const float f = (x - kLeft) / (float)HomePitch() + m_home_scroll;
            const int i = (int)std::floor(f);
            return i >= 0 && i < (int)m_home_row[0].size() && f - i < (size + kLip) / (float)HomePitch() ? m_home_row[0][i] : -1;
        }
        if (y >= kBtnY - 10 && y < kBtnY + kBtn + 36) {
            int x0, pitch;
            LnBtnPlace(x0, pitch);
            const int i = (int)std::floor((x - x0 + (pitch - kBtn) / 2) / (float)pitch);
            return i >= 0 && i < (int)m_home_row[1].size() ? m_home_row[1][i] : -1;
        }
        return -1;
    }
    void Menu::DrawMainLine() {
        const Theme &t = m_theme.Current();
        m_icons.SetScale(0);   // a few large icons: as they are
        HomeRows();
        if (m_ln_colors == LC_Theme) DrawSelectionBackdrop();
        if (m_items.empty() || (m_home_row[0].empty() && m_home_row[1].empty() && m_home_row[2].empty())) {
            DrawTopBar(nullptr);
            DrawMainEmpty();
            return;
        }
        int row, at;
        HomeFollow(row, at);
        DrawTopBar(nullptr);

        // The frame closes in on what it comes to.
        if (m_ln_focus != m_cursor) { m_ln_focus = m_cursor; m_ln_focus_tick = armGetSystemTick(); }
        const float since = (float)((armGetSystemTick() - m_ln_focus_tick) * 1000 / armGetSystemTickFreq());
        const float wide = 12.0f * std::pow(1.0f - std::min(1.0f, since / 150.0f), 2.0f);
        auto ring = [&](int x, int y, int s, float r) { LnRing({ x - wide, y - wide, s + 2 * wide, s + 2 * wide }, r > 0 ? r + wide : 0.0f); };

        const int n = (int)m_home_row[0].size(), size = LnTileSize(), y = LnTileY(), shown = HomeShown();
        auto left = [&](int i) { return kLeft + (int)std::lround(((float)i - m_home_scroll) * HomePitch()); };
        auto beside = [&](int cx, int ty, FontSize fs, SDL_Color c, const std::string &s) {   // centred on something, but whole
            const std::string f = Ellipsize(s, W - 96, fs);
            const int w = m_gfx->TextWidth(fs, f.c_str());
            m_gfx->Text(fs, std::clamp(cx - w / 2, 48, W - 48 - w), ty, c, f.c_str());
        };
        const int first = std::max(0, (int)m_home_scroll - 1), last = (int)m_home_scroll + shown + 1;
        for (int i = first; i <= last; i++) {
            const int x = left(i);
            if (x >= W || x + size <= 0 || (row == 0 && i == at)) continue;
            if (i >= n) {   // the HOME Menu shows the places that are still free
                gfx::Gfx::CardStyle cs;
                cs.radius = m_ln_round ? size / 16.0f : 0.0f; cs.shadow = 0.0f; cs.fill = WithAlpha(t.fg, 16);
                if (!m_gfx->Card(nullptr, (float)x, (float)y, (float)size, (float)size, cs)) m_gfx->FillRect(x, y, size, size, cs.fill);
                continue;
            }
            LnTile(m_items[m_home_row[0][i]], x, y, size);
            if (m_ln_names)
                m_gfx->TextCentered(FontSize::Small, x + size / 2, y + size + 16, t.fg,
                                    Ellipsize(m_items[m_home_row[0][i]].name, size, FontSize::Small).c_str());
        }
        if (row == 0) {
            const MenuItem &it = m_items[m_cursor];
            const int x = left(at), ty = y - (m_move_mode ? 14 : 0), cx = x + size / 2;   // picked up, it stands higher
            if (!Launching()) {   // else it is on its way up (DrawLaunch)
                ring(x, ty, size, m_ln_round ? size / 16.0f : 0.0f);
                LnTile(it, x, ty, size, false);
            }
            LaunchMark({ x, ty, size, size });
            if (m_ln_names) beside(cx, y + size + 16, FontSize::Small, t.accent, it.name);
            else            beside(cx, y - 14 - m_gfx->LineHeight(FontSize::Normal), FontSize::Normal, t.accent, it.name);
            // And what is known of it.
            std::string facts;
            auto add = [&](const std::string &s) { if (!facts.empty()) facts += "  \u00b7  "; facts += s; };
            if (it.kind == ItemKind::Game) {
                if (const play::PlayInfo *pi = Play(it.app_id); pi && pi->seconds > 0) {
                    add(play::FormatPlaytime(pi->seconds));
                    add(play::FormatLastPlayed(pi->last_played));
                }
                if (it.is_gamecard)  add(T("Game card"));
                if (it.needs_update) add(T("Update available"));
            }
            if (!facts.empty()) beside(cx, y + size + (m_ln_names ? 40 : 18), FontSize::Small, Mix(t.dim, t.fg, 0.4f), facts);
        }

        HomeAhead(first, std::min(last, n - 1));
        if (n == 0) DrawMainEmpty();   // over the empty places: loading, or nothing found

        int x0, pitch;
        LnBtnPlace(x0, pitch);
        const float round = m_ln_buttons == 1 ? (m_ln_round ? kBtn / 7.0f : 0.0f) : kBtn / 2.0f;
        for (int i = 0; i < (int)m_home_row[1].size(); i++) {
            const bool sel = row == 1 && i == at;
            const int x = x0 + i * pitch, by = kBtnY - (sel && m_move_mode ? 10 : 0);
            const MenuItem &it = m_items[m_home_row[1][i]];
            if (sel) { ring(x, by, kBtn, round); LaunchMark({ x, by, kBtn, kBtn }); }
            LnButton(it, x, by, kBtn);
            if (sel) beside(x + kBtn / 2, kBtnY + kBtn + 14, FontSize::Normal, t.accent, it.name);
        }

        if (m_show_counter && row == 0) {   // where in the row, bottom left
            char c[32];
            snprintf(c, sizeof(c), "%d / %d", at + 1, n);
            m_gfx->Text(FontSize::Small, 48, kLnRuleY + (H - kLnRuleY - m_gfx->LineHeight(FontSize::Small)) / 2, t.dim, c);
        }
        const MenuItem &it = m_items[m_cursor];
        const char *go = it.kind != ItemKind::Game ? "Open" : it.app_id == m_suspended && m_suspended != 0 ? "Resume" : "Start";
        if (m_move_mode) DrawStatusHint({ {{"left","right"}, "Move"}, {{"a"}, "Done"}, {{"b"}, "Cancel"} });
        else             DrawStatusHint({ {{"y"}, "Search"}, {{"plus"}, "Power"}, {{"x"}, "Options"}, {{"a"}, go} });
        DrawFetchStatus();
    }
} // namespace sl::menu::ui
