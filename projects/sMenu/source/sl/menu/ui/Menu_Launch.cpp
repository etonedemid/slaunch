// What plays between pressing A on a game and the game: each layout has its own,
// after the system it is built on. All of them end on a black screen, which is
// what stays up until the game draws its first picture. Coming back plays them
// backwards, out of the game's last one.
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cmath>
#include "Menu_Internal.hpp"

namespace sl::menu::ui {

    namespace {
        constexpr int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        constexpr float kPi = 3.14159265f;
        SDL_Rect Between(const SDL_Rect &a, const SDL_Rect &b, float u) {
            auto mix = [u](int p, int q) { return (int)std::lround(p + (q - p) * u); };
            return { mix(a.x, b.x), mix(a.y, b.y), mix(a.w, b.w), mix(a.h, b.h) };
        }
        SDL_Rect Centred(int cx, int cy, int w, int h) { return { cx - w / 2, cy - h / 2, w, h }; }
    }

    // Long enough to be seen, short enough not to be waited for.
    int Menu::LaunchMs() const {
        switch (m_ui_mode) {
            case UiMode::Deck:    return 760;
            case UiMode::Flow:
            case UiMode::Blades:
            case UiMode::Entropy: return 680;
            case UiMode::Grid:    return 600;
            default:              return 520;
        }
    }
    void Menu::StartLaunchAnim(Action a, u64 app_id) {
        m_launch_tick   = armGetSystemTick();
        m_launch_fired  = false;
        m_launch_action = a;
        m_launch_id     = app_id;
        m_sfx_confirm   = true;
        m_return        = Return::Off;
        m_left_key      = m_screen == Screen::Main && m_cursor < (int)m_items.size() ? ItemKey(m_items[m_cursor]) : "";
    }
    float Menu::LaunchAnimT() const {
        if (m_return == Return::Play) return 1.0f - m_return_p;
        if (m_launch_tick == 0) return -1.0f;
        const u64 ms = (armGetSystemTick() - m_launch_tick) * 1000 / armGetSystemTickFreq();
        return std::min(1.0f, (float)ms / (float)LaunchMs());
    }
    float Menu::LaunchPart(float from, float to) const {
        const float u = std::clamp((LaunchAnimT() - from) / (to - from), 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    }
    // Held from the last frame before the launch, so what a layout does with its
    // own copy of the entry afterwards does not move where the animation began.
    void Menu::LaunchMark(const SDL_Rect &r, SDL_Texture *art) {
        if (!Launching() || m_launch_from.w == 0) m_launch_from = r;
        m_launch_art = art;
    }

    // ---------------------------------------------------------------------------
    // And back
    // ---------------------------------------------------------------------------
    // Not worth holding up HOME for where the picture would not be shown.
    bool Menu::WantsHomeFrame() const {
        return m_launch_anim && m_ui_mode != UiMode::Metro && !Locked() && m_dialog == Dialog::None &&
               !m_options_open && m_ota == OtaStep::Off;
    }
    void Menu::StartReturn(SDL_Surface *frame) {
        SDL_DestroySurface(m_return_shot);
        m_return_shot = nullptr;
        m_return = Return::Off;
        if (!m_launch_anim || Locked() || m_dialog != Dialog::None || m_options_open || m_ota != OtaStep::Off ||
            m_boom_state != 0 || m_launch_tick != 0) {
            SDL_DestroySurface(frame);
            return;
        }
        // Not on the graphics card yet: the game still has the screen, and HOME
        // must not wait for anything the card has left to do.
        m_return_shot = frame;
        m_return_new  = true;
        // The cursor goes to what was running, wherever it has been since.
        int at = -1;
        if (m_screen == Screen::Main && !m_move_mode) {
            auto left = [&](const MenuItem &it) {
                return m_left_key.empty() ? m_suspended != 0 && it.app_id == m_suspended : ItemKey(it) == m_left_key;
            };
            if (m_cursor < (int)m_items.size() && left(m_items[m_cursor])) at = m_cursor;
            for (int i = 0; at < 0 && i < (int)m_items.size(); i++) if (left(m_items[i])) at = i;
            // NXE's channels do not show every game there is.
            auto shown = [&](const XmbColumn &c) { return std::find(c.items.begin(), c.items.end(), at) != c.items.end(); };
            if (XmbModel() && std::none_of(m_xmb_cols.begin(), m_xmb_cols.end(), shown)) at = -1;
        }
        if (at >= 0) {
            m_launch_id = m_items[at].app_id;
            if (at != m_cursor) {   // straight there: the picture is in front of it
                m_cursor = at;
                m_scroll_pos = m_flow_scroll = (float)at;
                m_home_placed = true;
                if (XmbModel()) { XmbSyncFromCursor(); m_xmb_placed = true; }
            }
        }
        m_return        = at >= 0 ? Return::Settle : Return::Fade;
        m_return_p      = 0.0f;
        m_return_prev   = 0;
        m_return_frames = 0;
        m_return_seen   = {};
    }
    void Menu::OnHomeOpen() {
        if (!m_return_hold) return;
        m_return_hold = false;
        // An error came up meanwhile, or the game went: nothing goes over that.
        if (!m_suspended || m_dialog != Dialog::None || Locked()) {
            m_return = Return::Off;
            m_metro_guide = m_metro_guide_game = false;
        } else if (m_metro_guide_game) {
            m_metro_guide_tick = armGetSystemTick();
            m_sfx.Play(audio::Sfx::PageRight);
        }
    }
    // Before a frame is drawn.
    void Menu::PollReturn() {
        if (m_return_new) {
            m_return_new = false;
            if (m_return_pic) m_gfx->FreeImage(m_return_pic);
            m_return_pic  = m_gfx->SurfaceImage(m_return_shot);
            m_return_shot = nullptr;
        }
        if (m_return_hold) {
            m_return_prev = m_metro_guide_tick = armGetSystemTick();
            m_return_seen = m_launch_from;
            m_return_frames++;
            return;
        }
        if (m_return == Return::Off) {
            if (m_return_pic) { m_gfx->FreeImage(m_return_pic); m_return_pic = nullptr; }
            return;
        }
        const u64 now = armGetSystemTick();
        if (m_return == Return::Settle) {   // m_launch_from is where the last frame had it
            const SDL_Rect r = m_launch_from, &p = m_return_seen;
            const bool still = r.w > 0 && r.x == p.x && r.y == p.y && r.w == p.w && r.h == p.h;
            m_return_seen = r;
            if ((++m_return_frames < 3 || !still) && m_return_frames < 20) return;
            m_return = r.w > 0 ? Return::Play : Return::Fade;
            m_return_prev = now;
            return;
        }
        // By the clock, but no slow frame may take the most of it.
        const float ms = m_return_prev ? (float)((now - m_return_prev) * 1000 / armGetSystemTickFreq()) : 0.0f;
        m_return_prev = now;
        m_return_p += std::min(0.10f, ms / (m_return == Return::Play ? (float)LaunchMs() : 300.0f));
        if (m_return_p >= 1.0f) m_return = Return::Off;
    }
    void Menu::DrawLeft(float a) {
        const Uint8 A = (Uint8)(255.0f * std::clamp(a, 0.0f, 1.0f));
        if (m_return_pic) m_gfx->DrawCover(m_return_pic, A);
        else              m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, A });
    }

    void Menu::DrawLaunch() {
        if (m_return == Return::Settle) { DrawLeft(1.0f); return; }
        if (m_return == Return::Fade)   { DrawLeft((1.0f - m_return_p) * (1.0f - m_return_p)); return; }
        const float t = LaunchAnimT();
        if (t < 0.0f) return;
        const Theme &th = m_theme.Current();
        float black = 0.45f;   // where the screen begins to go dark
        if (m_screen == Screen::Main && m_launch_from.w > 0 && m_cursor < (int)m_items.size()) {
            const MenuItem &it = m_items[m_cursor];
            const SDL_Rect &from = m_launch_from;
            switch (m_ui_mode) {
                case UiMode::List: {
                    // The row opens: a gap along it that grows to the whole screen.
                    black = 1.0f;
                    const float u = LaunchPart(0.40f, 1.0f);
                    if (u <= 0.0f) break;
                    const int mid = from.y + from.h / 2, y0 = (int)(mid * (1.0f - u)), y1 = mid + (int)((H - mid) * u);
                    const SDL_Rect gap{ 0, y0, W, y1 - y0 };
                    if (m_return_pic) m_gfx->DrawPieces(m_return_pic, &gap, 1);   // and closes on the game
                    else              m_gfx->FillRect(0, y0, W, y1 - y0, SDL_Color{ 0, 0, 0, 255 });
                    const SDL_Color edge = WithAlpha(th.accent, (Uint8)(255 * (1.0f - u)));
                    m_gfx->FillRect(0, y0 - 2, W, 2, edge);
                    m_gfx->FillRect(0, y1, W, 2, edge);
                    break;
                }
                case UiMode::Line: {
                    if (m_return_pic) {
                        // The game's picture goes back into its icon.
                        black = 1.0f;
                        const float u = LaunchPart(0.0f, 1.0f), wide = std::clamp((u - 0.2f) / 0.8f, 0.0f, 1.0f);
                        const float cx = from.x + from.w / 2.0f + (W - 2 * from.x - from.w) / 2.0f * u;
                        const float cy = from.y + from.h / 2.0f + (H - 2 * from.y - from.h) / 2.0f * u;
                        const float h = from.h + (H - from.h) * u, w = h * (1.0f + wide * (W / (float)H - 1.0f));
                        m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, (Uint8)(150 * u) });
                        if (u < 0.2f) LnTile(it, (int)std::lround(cx - h / 2), (int)std::lround(cy - h / 2), (int)std::lround(h));
                        const float tw = (float)m_return_pic->w, sw = tw * (w / h) / (W / (float)H);
                        m_gfx->DrawRegion(m_return_pic, { (tw - sw) / 2, 0, sw, (float)m_return_pic->h },
                                          { cx - w / 2, cy - h / 2, w, h }, { 255, 255, 255, 255 },
                                          (Uint8)(255 * std::min(1.0f, u / 0.2f)));
                        break;
                    }
                    // The rest goes, and its icon comes to the middle.
                    black = 0.76f;
                    m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, (Uint8)(255 * LaunchPart(0.0f, 0.40f)) });
                    const SDL_Rect r = Between(from, Centred(W / 2, H / 2, 340, 340), LaunchPart(0.0f, 0.66f));
                    LnTile(it, r.x, r.y, r.w);
                    break;
                }
                case UiMode::Grid: LaunchTile(it); black = 0.80f; break;
                case UiMode::Shelf: {
                    black = 0.70f;
                    if (!m_shelf_ps) { black = 0.55f; break; }   // DrawMainShelf brings the case forward
                    // PS4: the game's own picture takes the screen, its tile over it.
                    const float u = LaunchPart(0.0f, 0.60f);
                    m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, (Uint8)(255 * u) });
                    if (m_bd_cur) m_gfx->DrawCover(m_bd_cur, (Uint8)(255 * u));
                    const SDL_Rect r = Between(from, Centred(W / 2, H / 2, 320, 320), u);
                    if (m_launch_art) m_gfx->DrawImage(m_launch_art, r.x, r.y, r.w, r.h);
                    else              DrawAppTile(it, r.x, r.y, r.w, false, 255);
                    break;
                }
                case UiMode::XMB: {
                    // The cross has gone (DrawMainXmb): its icon is left, and gives off one wave.
                    black = 0.66f;
                    const float u = LaunchPart(0.0f, 0.50f), g = LaunchPart(0.35f, 0.95f);
                    const SDL_Rect r = Between(from, Centred(W / 2, H / 2, from.w * 3 / 2, from.h * 3 / 2), u);
                    const int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
                    if (g > 0.0f) DrawXmbIcon(it, cx, cy, (int)(r.w * (1.0f + 1.6f * g)), (Uint8)(150 * (1.0f - g)));
                    DrawXmbIcon(it, cx, cy, r.w, 255);
                    break;
                }
                case UiMode::Deck: LaunchCapsule(it); black = 0.84f; break;
                case UiMode::Flow: black = 0.62f; break;    // DrawMainFlow turns the case
                case UiMode::Metro: black = 0.50f; break;   // DrawMainMetro clears the tiles
                case UiMode::Blades: DrawBladesLaunch(); black = 0.78f; break;
                case UiMode::NXE: black = 0.60f; break;     // DrawMainNxe brings the panel forward
                case UiMode::Entropy: DrawEntropyLaunch(t); black = 1.0f; break;
                default: break;
            }
        }
        const float dark = t >= 1.0f ? 1.0f : black < 1.0f ? std::max(0.0f, (t - black) / (1.0f - black)) : 0.0f;
        if (dark > 0.0f) DrawLeft(dark);
    }

    // Windows 8's way into an app: the tile turns over as it comes up, and its
    // back, the app's own colour with its picture in the middle, is the screen.
    void Menu::LaunchTile(const MenuItem &it) {
        const Theme &th = m_theme.Current();
        const float u = LaunchPart(0.0f, 0.74f), turn = u * kPi;
        const bool back = turn > kPi / 2;
        const float a = back ? turn - kPi : turn;
        const SDL_Rect r = Between(m_launch_from, SDL_Rect{ 0, 0, W, H }, u);
        constexpr float kFar = 9.0f, kUnit = gfx::Gfx::Focal / kFar;   // so many pixels to a unit, that far away
        auto quad = [&](SDL_Texture *tex, float w, float h, SDL_Color c) {
            const float cx = (r.x + r.w / 2.0f - W / 2.0f) / kUnit, cy = (H / 2.0f - r.y - r.h / 2.0f) / kUnit;
            const float dx = w / 2.0f / kUnit * cosf(a), dz = w / 2.0f / kUnit * sinf(a) * 0.35f, hh = h / 2.0f / kUnit;
            const float q[4][3] = { { cx - dx, cy + hh, kFar + dz }, { cx + dx, cy + hh, kFar - dz },
                                    { cx + dx, cy - hh, kFar - dz }, { cx - dx, cy - hh, kFar + dz } };
            m_gfx->DrawQuad3D(tex, q, c, 255, 255, false, 12);
        };
        SDL_Color face = TileShownColor(ItemKey(it), TileColor(m_cursor));
        face.a = 255;
        // The front keeps the tile's shape; seen edge on, the back has the screen's.
        const float fw = back ? (float)r.w : (float)r.h * m_launch_from.w / m_launch_from.h;
        quad(nullptr, fw, (float)r.h, face);
        SDL_Texture *art = ItemArt(it), *glyph = art ? nullptr : SystemIcon(it.kind);
        const float size = back ? H * 0.36f * u : std::min(fw, (float)r.h) * (art ? 1.0f : 0.5f);
        if (art)        quad(art, size, size, SDL_Color{ 255, 255, 255, 255 });
        else if (glyph) quad(glyph, size, size, IconTint(th, 255));
    }

    // Steam's launch screen: the game's art over the whole screen, its capsule in
    // the middle, its name, and a line that fills.
    void Menu::LaunchCapsule(const MenuItem &it) {
        const Theme &th = m_theme.Current();
        const float u = LaunchPart(0.0f, 0.50f);
        const Uint8 A = (Uint8)(255 * u);
        m_gfx->FillRect(0, 0, W, H, WithAlpha(th.bg_bottom, A));
        if (m_bd_cur) m_gfx->DrawCover(m_bd_cur, (Uint8)(150 * u));
        const SDL_Rect &from = m_launch_from;
        const float grow = std::min(340.0f / from.h, 620.0f / from.w);
        const SDL_Rect r = Between(from, Centred(W / 2, 286, (int)(from.w * grow), (int)(from.h * grow)), u);
        if (m_launch_art) {
            m_gfx->DrawImage(m_launch_art, r.x, r.y, r.w, r.h);
        } else {
            const int side = std::min(r.w, r.h);
            DrawAppTile(it, r.x + (r.w - side) / 2, r.y + (r.h - side) / 2, side, false, 255);
        }
        m_gfx->TextCentered(FontSize::Large, W / 2, 490, WithAlpha(th.title, A),
                            Ellipsize(it.name, W - 200, FontSize::Large).c_str());
        constexpr int bw = 260, by = 560;
        m_gfx->FillRect((W - bw) / 2, by, bw, 4, WithAlpha(th.fg, (Uint8)(A / 5)));
        m_gfx->FillRect((W - bw) / 2, by, (int)(bw * LaunchPart(0.15f, 0.84f)), 4, WithAlpha(th.accent, A));
    }

} // namespace sl::menu::ui
