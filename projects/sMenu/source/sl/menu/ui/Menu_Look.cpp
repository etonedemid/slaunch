// How each layout draws its menus. A screen says what it shows - a list, a
// question, a keyboard key, how far along something is - and the pieces here
// draw it the way the layout's own main screen would. Metro, Blades, NXE and
// Entropy bring their lists and pop-ups in files of their own; the pieces the
// other screens are made of are here for them too.
#include <sl/menu/ui/Menu.hpp>
#include <sl/menu/ui/Locale.hpp>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cmath>
#include "Menu_Internal.hpp"

namespace sl::menu::ui {

    namespace {
        constexpr int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        constexpr SDL_Color kWhite{ 255, 255, 255, 255 };

        SDL_Color Between(SDL_Color a, SDL_Color b, float t) {
            auto ch = [t](Uint8 x, Uint8 y) { return (Uint8)std::lround(x + (y - x) * t); };
            return { ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), 255 };
        }
        // The same colour, that much fainter than it already is.
        SDL_Color Faint(SDL_Color c, int a) { return WithAlpha(c, (Uint8)(c.a * std::clamp(a, 0, 255) / 255)); }
        float EaseOut(float v) { v = 1.0f - std::clamp(v, 0.0f, 1.0f); return 1.0f - v * v * v; }

        constexpr float kWheelTurn = 0.205f, kWheelR = 236.0f;   // Flow's list, on a drum
        constexpr int   kFlowW = 800;
        constexpr int   kFlyW = 470;                             // Grid's flyout
        constexpr int   kPsPanelW = 430, kShelfColW = 620;
    }

    // ---------------------------------------------------------------------------
    // Which look
    // ---------------------------------------------------------------------------
    Menu::Look Menu::MenuLook() const {
        // Setup comes before any layout is picked, so it wears the plain one.
        if (m_screen == Screen::Oobe || m_screen == Screen::Welcome) return Look::List;
        switch (m_ui_mode) {
            case UiMode::Line:    return Look::Line;
            case UiMode::Grid:    return Look::Grid;
            case UiMode::Shelf:   return m_shelf_ps ? Look::ShelfPs : Look::Shelf;
            case UiMode::XMB:     return Look::XMB;
            case UiMode::Flow:    return Look::Flow;
            case UiMode::Deck:    return Look::Deck;
            case UiMode::Metro:   return Look::Metro;
            case UiMode::Blades:  return Look::Blades;
            case UiMode::NXE:     return Look::NXE;
            case UiMode::Entropy: return Look::Entropy;
            default:              return Look::List;
        }
    }
    // A theme is being picked or edited here: it has to be seen as it is.
    bool Menu::ThemeSubject() const {
        return m_screen == Screen::Themes || m_screen == Screen::ThemeEditor ||
               (m_screen == Screen::ColorPicker && m_pick_preview);
    }
    // The layout draws in colours of its own, not the theme's.
    bool Menu::OwnColours() const {
        return MetroUi() || BladesUi() || EntropyUi() || (NxeUi() && !m_nxe_themed) || (LineUi() && m_ln_colors != LC_Theme);
    }
    // The layout's look on the left, the theme itself on the right. The colour
    // picker does it everywhere: the colour being edited may be the text's own.
    bool Menu::SplitView() const {
        return ThemeSubject() && (OwnColours() || m_screen == Screen::ColorPicker);
    }

    // ---------------------------------------------------------------------------
    // Pieces
    // ---------------------------------------------------------------------------
    void Menu::GradH(int x, int y, int w, int h, SDL_Color a, SDL_Color b) {
        auto fc = [](SDL_Color c) { return SDL_FColor{ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f }; };
        const SDL_FPoint p[4] = { { (float)x, (float)y }, { (float)(x + w), (float)y },
                                  { (float)(x + w), (float)(y + h) }, { (float)x, (float)(y + h) } };
        SDL_Vertex v[6];
        static constexpr int at[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) v[i] = { p[at[i]], fc(at[i] == 0 || at[i] == 3 ? a : b), { 0, 0 } };
        m_gfx->DrawGeometry(nullptr, v, 6);
    }
    void Menu::LkOutline(const SDL_Rect &r, int px, SDL_Color c) {
        const SDL_Rect e[4] = { { r.x, r.y, r.w, px }, { r.x, r.y + r.h - px, r.w, px },
                                { r.x, r.y + px, px, r.h - 2 * px }, { r.x + r.w - px, r.y + px, px, r.h - 2 * px } };
        m_gfx->FillRects(e, 4, c);
    }
    // A strip of light, brightest in the middle: Flow's selection.
    void Menu::LkBeam(int cx, int y, int w, int h, SDL_Color c, Uint8 a) {
        const SDL_Color in = WithAlpha(c, (Uint8)(80 * a / 255)), rule = WithAlpha(c, a), out = WithAlpha(c, 0);
        GradH(cx - w / 2, y, w / 2, h, out, in);          GradH(cx, y, w / 2, h, in, out);
        GradH(cx - w / 2, y, w / 2, 2, out, rule);        GradH(cx, y, w / 2, 2, rule, out);
        GradH(cx - w / 2, y + h - 2, w / 2, 2, out, rule); GradH(cx, y + h - 2, w / 2, 2, rule, out);
    }
    // How far in from the sides a screen's contents stand.
    void Menu::LkSpan(int &l, int &r) const {
        int in = 60;
        switch (MenuLook()) {
            case Look::Line: in = SplitView() ? 50 : 120; break;
            case Look::Flow: in = 140; break;
            case Look::Grid: in = kWallMargin; break;
            case Look::Shelf: in = 44; break;
            case Look::ShelfPs: in = 90; break;
            case Look::Deck: in = 34; break;
            case Look::Metro: in = 78; break;
            case Look::NXE: in = 80; break;
            case Look::Blades: BladesSpan(l, r); return;
            default: break;
        }
        l = in; r = ScreenRight() - in;
    }

    // What a row not picked stands on, for the looks that give it something.
    void Menu::LkPlate(const SDL_Rect &r, Uint8 a) {
        const Theme &t = m_theme.Current();
        switch (MenuLook()) {
            case Look::Grid:    m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(TileColor(-1), (Uint8)(76 * a / 255))); break;
            case Look::Deck:    m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.fg, (Uint8)(16 * a / 255))); break;
            case Look::Line: case Look::ShelfPs: m_gfx->FillRect(r.x, r.y + r.h - 1, r.w, 1, WithAlpha(t.fg, (Uint8)(38 * a / 255))); break;
            case Look::Blades: case Look::NXE:
                m_gfx->FillRect(r.x + 8, r.y + r.h - 1, r.w - 16, 1, SDL_Color{ 255, 255, 255, (Uint8)(44 * a / 255) }); break;
            default: break;
        }
    }
    // The selection, a row or a key or anything else of that shape.
    void Menu::LkPick(const SDL_Rect &r, Uint8 a) {
        const Theme &t = m_theme.Current();
        switch (MenuLook()) {
            case Look::List: {   // a mark before the words, nothing round them
                const int lh = m_gfx->LineHeight(FontSize::Normal);
                m_gfx->Text(FontSize::Normal, r.x - 24, r.y + (r.h - lh) / 2, WithAlpha(t.accent, a), ">");
                break;
            }
            case Look::Line: {   // the frame that stands round an icon at home, close about a face
                const float rad = m_ln_round ? 5.0f : 0.0f;
                gfx::Gfx::CardStyle cs;
                cs.radius = rad > 0 ? rad + 4 : 0.0f; cs.shadow = 7.0f; cs.fill = LnFocus();
                const bool carded = m_gfx->Card(nullptr, r.x - 4.0f, r.y - 4.0f, r.w + 8.0f, r.h + 8.0f, cs, a);
                if (!carded) m_gfx->FillRect(r.x - 4, r.y - 4, r.w + 8, r.h + 8, WithAlpha(cs.fill, a));
                cs.radius = rad; cs.shadow = 0.0f; cs.fill = LnFace();
                if (!carded || !m_gfx->Card(nullptr, (float)r.x, (float)r.y, (float)r.w, (float)r.h, cs, a))
                    m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(cs.fill, a));
                break;
            }
            case Look::Flow: LkBeam(r.x + r.w / 2, r.y, r.w, r.h, t.accent, a); break;
            case Look::Grid: // a tile, in the white frame a picked one has
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(TileColor(-1), a));
                LkOutline({ r.x - 3, r.y - 3, r.w + 6, r.h + 6 }, 3, WithAlpha(t.title, a));
                break;
            case Look::Shelf:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.accent, (Uint8)(26 * a / 255)));
                LkOutline(r, 3, WithAlpha(t.accent, (Uint8)(a * SelectionGlow())));
                break;
            case Look::ShelfPs:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.title, (Uint8)(34 * a / 255)));
                LkOutline(r, 2, WithAlpha(t.title, (Uint8)(a * SelectionGlow())));
                break;
            case Look::Deck:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.accent, (Uint8)(60 * a / 255)));
                m_gfx->FillRect(r.x, r.y, 4, r.h, WithAlpha(t.accent, a));
                break;
            case Look::XMB: {
                const int cy = r.y + r.h / 2, s = 9;
                m_gfx->FillTriangle(r.x - 20, cy - s, r.x - 20 + s, cy, r.x - 20, cy + s, WithAlpha(t.accent, a));
                break;
            }
            case Look::Metro: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(m_mt_accent, a)); break;
            case Look::Blades: case Look::NXE: XbPick(r, a); break;
            case Look::Entropy: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(m_hud.focus, a)); break;
        }
    }
    // The words on a row, and what stands beside them.
    SDL_Color Menu::LkInk(bool sel) {
        const Theme &t = m_theme.Current();
        switch (MenuLook()) {
            case Look::List:    return sel ? t.accent : t.fg;
            case Look::Grid:    return sel ? kWhite : t.fg;
            case Look::Metro:   return sel ? m_mt_on : m_mt_fg;
            case Look::Blades: case Look::NXE: return XbInk(sel);
            case Look::Entropy: return sel ? m_hud.focusText : m_hud.text;
            default:            return sel ? t.title : t.fg;
        }
    }
    SDL_Color Menu::LkSoft(bool sel) {
        const Theme &t = m_theme.Current();
        switch (MenuLook()) {
            case Look::Grid: case Look::Metro: case Look::Blades: case Look::NXE: return Faint(LkInk(sel), sel ? 225 : 175);
            case Look::Entropy: return sel ? m_hud.focusText : m_hud.dim;
            case Look::List: case Look::XMB: case Look::Line: return t.accent;
            default: return sel ? t.title : t.dim;
        }
    }
    // What a block of a screen stands on where the backdrop alone would not
    // carry it: the Xbox dashboards' sheet of glass.
    void Menu::LkSheet(const SDL_Rect &r) {
        const Look l = MenuLook();
        if (l == Look::Blades || l == Look::NXE) XbSheet(r);
    }
    // How far along, or how much.
    void Menu::LkBar(const SDL_Rect &r, float f, bool boxed, Uint8 a) {
        const Theme &t = m_theme.Current();
        const int w = (int)std::lround(r.w * std::clamp(f, 0.0f, 1.0f));
        SDL_Color on = t.accent, off = WithAlpha(t.dim, 70);
        switch (MenuLook()) {
            case Look::Grid:   on = boxed ? kWhite : TileColor(-1); off = boxed ? SDL_Color{ 255, 255, 255, 70 } : WithAlpha(t.fg, 46); break;
            case Look::Metro:  on = m_mt_accent; off = Faint(m_mt_fg, 60); break;
            case Look::Blades: case Look::NXE: off = SDL_Color{ 0, 0, 0, 90 }; break;
            case Look::Flow: case Look::ShelfPs: on = t.title; break;
            default: break;
        }
        m_gfx->FillRect(r.x, r.y, r.w, r.h, Faint(off, a));
        if (w > 0) m_gfx->FillRect(r.x, r.y, w, r.h, Faint(on, a));
        if (boxed) return;
        if (MenuLook() == Look::Shelf || MenuLook() == Look::Deck || MenuLook() == Look::ShelfPs)   // where it is, to take hold of
            m_gfx->FillRect(r.x + std::clamp(w - 3, 0, std::max(0, r.w - 6)), r.y - 5, 6, r.h + 10, t.title);
    }
    void Menu::LkBox(const SDL_Rect &r, Uint8 a) {
        const Theme &t = m_theme.Current();
        const SDL_Color bg = Between(t.bg_top, t.bg_bottom, 0.5f);
        const Uint8 body = (Uint8)(242 * a / 255);
        switch (MenuLook()) {
            case Look::Line: {   // a sheet of its own, off the page
                gfx::Gfx::CardStyle cs;
                cs.radius = m_ln_round ? 8.0f : 0.0f; cs.shadow = 22.0f; cs.fill = LnFace();
                if (!m_gfx->Card(nullptr, (float)r.x, (float)r.y, (float)r.w, (float)r.h, cs, a)) m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(cs.fill, a));
                return;
            }
            case Look::Grid: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(TileColor(-1), a)); return;
            case Look::Flow: case Look::XMB: {
                m_gfx->FillRect(r.x, r.y, r.w, r.h, MenuLook() == Look::XMB ? SDL_Color{ 14, 14, 18, (Uint8)(225 * a / 255) } : WithAlpha(bg, body));
                const SDL_Color c = WithAlpha(MenuLook() == Look::XMB ? kWhite : t.accent, (Uint8)(110 * a / 255)), z = WithAlpha(c, 0);
                for (int y : { r.y, r.y + r.h - 1 }) { GradH(r.x, y, r.w / 2, 1, z, c); GradH(r.x + r.w / 2, y, r.w - r.w / 2, 1, c, z); }
                return;
            }
            case Look::Shelf: case Look::ShelfPs:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(bg, body));
                if (MenuLook() == Look::Shelf) LkOutline(r, 3, WithAlpha(t.accent, a));
                else                           LkOutline(r, 1, WithAlpha(t.fg, (Uint8)(120 * a / 255)));
                return;
            case Look::Deck:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.bg_top, (Uint8)(240 * a / 255)));
                m_gfx->FillRect(r.x, r.y, 4, r.h, WithAlpha(t.accent, a));
                return;
            case Look::Metro:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, OwnColours() ? SDL_Color{ 34, 35, 38, body } : WithAlpha(bg, body));
                m_gfx->FillRect(r.x, r.y, 6, r.h, WithAlpha(m_mt_accent, a));
                return;
            case Look::Blades: case Look::NXE:
                PanelCard((float)r.x, (float)r.y, (float)r.w, (float)r.h, 10.0f, 16.0f,
                          MenuLook() == Look::Blades ? WithAlpha(t.bg_bottom, 246) : SDL_Color{ 22, 26, 32, 242 }, a);
                return;
            case Look::Entropy:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(m_hud.box, a));
                LkOutline(r, 2, WithAlpha(m_hud.dim, a));
                return;
            default:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(bg, body));
                m_gfx->FillRect(r.x, r.y, r.w, 3, WithAlpha(t.accent, a));
                return;
        }
    }
    SDL_Color Menu::LkBoxInk(bool soft) {
        const Look l = MenuLook();
        if (l == Look::Grid || l == Look::XMB || l == Look::NXE || (l == Look::Metro && OwnColours()))
            return SDL_Color{ 255, 255, 255, (Uint8)(soft ? 180 : 255) };
        return soft ? m_theme.Current().dim : m_theme.Current().title;
    }
    // Round a picture that is picked.
    void Menu::LkFrame(const SDL_Rect &r) {
        const Theme &t = m_theme.Current();
        const SDL_Rect o{ r.x - 4, r.y - 4, r.w + 8, r.h + 8 };
        switch (MenuLook()) {
            case Look::Line:    LkOutline({ r.x - 7, r.y - 7, r.w + 14, r.h + 14 }, 5, LnFocus()); break;
            case Look::Flow:
                m_gfx->GlowRect(r.x - 2, r.y - 2, r.w + 4, r.h + 4, t.accent, 14);
                LkOutline({ r.x - 3, r.y - 3, r.w + 6, r.h + 6 }, 3, t.accent);
                break;
            case Look::Metro:   LkOutline(o, 4, m_mt_accent); break;
            case Look::Blades: case Look::NXE: LkOutline(o, 4, kWhite); break;
            case Look::Grid: case Look::ShelfPs: LkOutline(o, 3, t.title); break;
            case Look::Entropy: LkOutline(o, 4, m_hud.hot); break;
            default:            LkOutline(o, 4, t.accent); break;
        }
    }
    // Where text is typed.
    void Menu::LkField(const SDL_Rect &r) {
        const Theme &t = m_theme.Current();
        switch (MenuLook()) {
            case Look::Line:  LkPick(r); break;
            case Look::Flow:  LkBeam(r.x + r.w / 2, r.y, r.w, r.h, t.accent, 255); break;
            case Look::Grid:  m_gfx->FillRect(r.x, r.y, r.w, r.h, kWhite); LkOutline(r, 3, TileColor(-1)); break;
            case Look::Metro: m_gfx->FillRect(r.x, r.y, r.w, r.h, kWhite); break;
            case Look::Shelf: LkOutline(r, 3, t.accent); break;
            case Look::ShelfPs: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.title, 24)); LkOutline(r, 1, WithAlpha(t.title, 150)); break;
            case Look::Blades: case Look::NXE:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, SDL_Color{ 0, 0, 0, 90 });
                LkOutline(r, 1, SDL_Color{ 255, 255, 255, 110 });
                break;
            case Look::XMB: m_gfx->FillRect(r.x, r.y + r.h - 1, r.w, 1, WithAlpha(t.fg, 150)); break;
            default:
                m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.fg, 24));
                m_gfx->FillRect(r.x, r.y + r.h - 3, r.w, 3, t.accent);
                break;
        }
    }
    SDL_Color Menu::LkFieldInk(bool hint) {
        const Look l = MenuLook();
        if (l == Look::Grid || l == Look::Metro) return hint ? SDL_Color{ 120, 120, 124, 255 } : SDL_Color{ 28, 28, 32, 255 };
        const Theme &t = m_theme.Current();
        return hint ? t.dim : t.title;
    }
    // One key of the keyboard. `on`: held down, as Shift is; `wide`: a word on it.
    void Menu::LkKey(const SDL_Rect &r, const char *label, bool sel, bool on, bool wide) {
        const Theme &t = m_theme.Current();
        const Look l = MenuLook();
        if (sel && l != Look::List && l != Look::XMB) LkPick(r);
        else if (sel) {
            m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.accent, l == Look::XMB ? 30 : 70));
            if (l == Look::XMB) { m_gfx->FillRect(r.x, r.y, r.w, 1, WithAlpha(t.fg, 110)); m_gfx->FillRect(r.x, r.y + r.h - 1, r.w, 1, WithAlpha(t.fg, 110)); }
        } else switch (l) {
            case Look::Grid: LkPlate(r); break;
            case Look::Deck: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.fg, 20)); break;
            case Look::Metro: m_gfx->FillRect(r.x, r.y, r.w, r.h, Faint(m_mt_fg, 26)); break;
            case Look::Blades: case Look::NXE: m_gfx->FillRect(r.x, r.y, r.w, r.h, SDL_Color{ 255, 255, 255, 24 }); break;
            case Look::ShelfPs: LkOutline(r, 1, WithAlpha(t.title, 60)); break;
            case Look::Shelf: case Look::Line: m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.fg, l == Look::Line ? 22 : 14)); break;
            default: if (wide) m_gfx->FillRect(r.x, r.y, r.w, r.h, WithAlpha(t.fg, 26)); break;
        }
        const FontSize fs = wide ? FontSize::Normal : FontSize::Large;
        const std::string s = wide ? Ellipsize(label, r.w - 12, fs) : std::string(label);
        m_gfx->TextCentered(fs, r.x + r.w / 2, r.y + (r.h - m_gfx->LineHeight(fs)) / 2, on && !sel ? t.accent : LkInk(sel), s.c_str());
        if (on) m_gfx->FillRect(r.x + 10, r.y + r.h - 5, r.w - 20, 2, sel ? LkInk(true) : t.accent);
    }
    // Where in a list longer than the page this is.
    void Menu::LkScroll(int x, int y, int h, float top, int rows, int n) {
        if (n <= rows) return;
        const Theme &t = m_theme.Current();
        const int th = std::max(24, h * rows / n);
        m_gfx->FillRect(x, y, 3, h, WithAlpha(t.fg, 36));
        m_gfx->FillRect(x, y + (int)((h - th) * std::clamp(top / (float)(n - rows), 0.0f, 1.0f)), 3, th,
                        MenuLook() == Look::Metro ? m_mt_accent : WithAlpha(t.fg, 190));
    }

    // A row's words: its name, and at the far end its value and a colour if it
    // has one. A long value gives way to the name, never the other way round.
    void Menu::LkWords(const SDL_Rect &r, const std::string &label, const std::string &value, bool sel, Uint8 a,
                       const RowMark &mk, FontSize fs) {
        int right = r.x + r.w;
        const std::string v = value.empty() ? value : Ellipsize(value, r.w / 2 - (mk.swatch ? 80 : 20), FontSize::Small);
        if (!v.empty()) {
            right -= m_gfx->TextWidth(FontSize::Small, v.c_str());
            m_gfx->Text(FontSize::Small, right, r.y + (r.h - m_gfx->LineHeight(FontSize::Small)) / 2, Faint(LkSoft(sel), mk.off ? a / 2 : a), v.c_str());
            right -= 16;
        }
        if (mk.swatch) { right -= 54; LkSwatch(right, r.y + r.h / 2, mk.col, LkInk(sel), a); right -= 16; }
        const SDL_Color c = mk.danger ? SDL_Color{ 235, 90, 90, 255 } : mk.hot && !sel ? m_theme.Current().accent : LkInk(sel);
        m_gfx->Text(fs, r.x, r.y + (r.h - m_gfx->LineHeight(fs)) / 2, Faint(c, mk.off ? a / 2 : a),
                    Ellipsize(label, right - r.x - 14, fs).c_str());
    }
    // A colour, 54 wide, outlined so that one like the backdrop still shows.
    void Menu::LkSwatch(int x, int cy, SDL_Color c, SDL_Color edge, Uint8 a) {
        m_gfx->FillRect(x, cy - 14, 54, 28, Faint(c, a));
        LkOutline({ x - 1, cy - 15, 56, 30 }, 1, Faint(edge, a * 140 / 255));
    }
    Menu::RowMark Menu::MarkAt(int i) const {
        return i >= 0 && i < (int)m_row_marks.size() ? m_row_marks[i] : RowMark{};
    }

    // ---------------------------------------------------------------------------
    // The title, and the line that goes with it
    // ---------------------------------------------------------------------------
    // Under the clock, where the layout's main screen names what is picked.
    void Menu::LkTitle(const char *s) {
        const Theme &t = m_theme.Current();
        int l, r;
        LkSpan(l, r);
        m_lk_title_end = l;
        switch (MenuLook()) {
            case Look::Line: {   // over the rule, as the HOME Menu's settings have it
                const std::string f = Ellipsize(s, m_ln_status_x - 60 - 40, FontSize::Large);
                m_gfx->Text(FontSize::Large, 60, 54 - m_gfx->LineHeight(FontSize::Large) / 2, t.title, f.c_str());
                m_lk_title_end = 60 + m_gfx->TextWidth(FontSize::Large, f.c_str());
                return;
            }
            case Look::Flow:
                m_gfx->TextCentered(FontSize::Title, W / 2, 26, t.title, Ellipsize(s, W - 640, FontSize::Title).c_str());
                return;
            case Look::List:
                if (m_align == TextAlign::Center || m_screen == Screen::Oobe || m_screen == Screen::Welcome) {
                    m_gfx->TextCentered(FontSize::Title, W / 2, 26, t.title, Ellipsize(s, W - 640, FontSize::Title).c_str());
                    return;
                }
                TextAligned(FontSize::Large, m_align == TextAlign::Right ? W - kListX : kListX, 54, t.title,
                            Ellipsize(s, W - 2 * kListX, FontSize::Large), m_align == TextAlign::Right ? 1 : -1);
                m_lk_title_end = kListX + m_gfx->TextWidth(FontSize::Large, s);
                return;
            default: break;
        }
        const std::string f = Ellipsize(s, r - l - 60, FontSize::Large);
        if (MenuLook() == Look::Grid) l = TileLeft();
        m_gfx->Text(FontSize::Large, l, 52, t.title, f.c_str());
        m_lk_title_end = l + m_gfx->TextWidth(FontSize::Large, f.c_str());
        if (MenuLook() == Look::ShelfPs) m_gfx->FillRect(l, 104, r - l, 1, WithAlpha(t.fg, 90));
    }
    // A path, a count, a name: what the title is about. A path loses its front.
    void Menu::LkSub(const std::string &s, bool path) {
        if (s.empty()) return;
        const Theme &t = m_theme.Current();
        int l, r, y = 66, align = 1;
        LkSpan(l, r);
        int room = r - m_lk_title_end - 40;
        switch (MenuLook()) {
            case Look::Line:   align = -1; l = m_lk_title_end + 22; y = 58 - m_gfx->LineHeight(FontSize::Small) / 2 + 4; room = m_ln_status_x - l - 24; break;
            case Look::Flow:   align = 0; y = 82; room = r - l; break;
            case Look::List:
                if (m_align == TextAlign::Center) { align = 0; y = 82; room = r - l; }
                else if (m_align == TextAlign::Right) { align = -1; room = W - m_lk_title_end - 60; }
                break;
            case Look::XMB:    y = 82; room = r - l; break;
            case Look::Metro:  align = -1; y = 82; room = r - l; break;
            case Look::Blades: align = -1; y = 84; room = r - l; break;
            case Look::NXE:    y = 84; room = (r - l) / 2; break;
            default: break;
        }
        std::string f = s;
        if (path && m_gfx->TextWidth(FontSize::Small, f.c_str()) > room) {
            size_t at = 0;
            while (at < s.size() && m_gfx->TextWidth(FontSize::Small, ("..." + s.substr(at)).c_str()) > room) {
                at++;
                while (at < s.size() && ((unsigned char)s[at] & 0xC0) == 0x80) at++;
            }
            f = "..." + s.substr(at);
        } else f = Ellipsize(s, room, FontSize::Small);
        TextAligned(FontSize::Small, align < 0 ? l : align > 0 ? r : W / 2, y, t.dim, f, align);
    }
    // A screen with nothing on it says so, where its first row would have been.
    bool Menu::LkMiddle() const {
        const Look k = MenuLook();
        return k == Look::Flow || (k == Look::List && m_align == TextAlign::Center);
    }
    void Menu::LkNotice(const std::string &msg, const std::string &sub) {
        const Theme &t = m_theme.Current();
        int l, r;
        LkSpan(l, r);
        const Look k = MenuLook();
        if (LkMiddle() || k == Look::XMB || k == Look::Entropy) {
            m_gfx->TextCentered(FontSize::Normal, W / 2, 310, t.fg, Ellipsize(msg, W - 160, FontSize::Normal).c_str());
            if (!sub.empty()) m_gfx->TextCentered(FontSize::Small, W / 2, 354, t.dim, Ellipsize(sub, W - 160, FontSize::Small).c_str());
            return;
        }
        if (k == Look::List) { l = kListX; r = W - kListX; }
        const bool sheet = k == Look::Blades || k == Look::NXE;
        const int right = k == Look::List && m_align == TextAlign::Right ? 1 : -1, x = right > 0 ? r : l + (sheet ? 22 : 0);
        const int y = k == Look::List ? 330 : sheet ? 146 : 140, w = r - l - (sheet ? 44 : 0);
        if (sheet) LkSheet({ l, 126, std::min(r - l, 860), sub.empty() ? 72 : 108 });
        TextAligned(FontSize::Normal, x, y, sheet ? XbInk(false) : t.fg, Ellipsize(msg, sheet ? std::min(w, 816) : w, FontSize::Normal), right);
        TextAligned(FontSize::Small, x, y + 40, sheet ? Faint(XbInk(false), 190) : t.dim, Ellipsize(sub, sheet ? std::min(w, 816) : w, FontSize::Small), right);
    }

    // ---------------------------------------------------------------------------
    // Lists
    // ---------------------------------------------------------------------------
    // Fonts shows a line in the font under its list, so the page is shorter there.
    int Menu::PageRows(int full) const { return m_screen == Screen::Fonts ? full - 2 : full; }
    float Menu::PageTop(float scroll, int n, int rows) {
        return std::clamp(scroll - (rows - 1) / 2.0f, 0.0f, (float)std::max(0, n - rows));
    }
    // A page of rows, for the looks that show one. rows 0: a list round the middle.
    Menu::PageGeo Menu::LkPage() const {
        switch (MenuLook()) {
            case Look::Grid:    return { TileLeft(), 120, 880, 52, 48, PageRows(10) };
            case Look::Shelf:   return { 44, 126, 880, 51, 47, PageRows(10) };
            case Look::ShelfPs: return { 90, 112, 1100, 53, 53, PageRows(10) };
            case Look::Deck:    return { 34, 112, 960, 53, 49, PageRows(10) };
            case Look::Line: {
                int l, r;
                LkSpan(l, r);
                return { l, 118, r - l, 57, 50, PageRows(9) };
            }
            default:            return {};
        }
    }
    // Round the middle: how far row d (0 = the one picked) stands from it.
    float Menu::LkWheel(float d) const {
        switch (MenuLook()) {
            case Look::Flow: return std::sin(std::clamp(d * kWheelTurn, -1.57f, 1.57f)) * kWheelR;
            default:         return d * kListSpacing;
        }
    }
    float Menu::AlbumTop() const {
        const Look l = MenuLook();
        if (LkMiddle() || l == Look::List || l == Look::XMB) return m_album_scroll - kAlbumRows / 2;
        return PageTop(m_album_scroll, (int)m_album.size(), kAlbumRows);
    }
    int Menu::LkListRowAt(int x, int y, float scroll, int n) const {
        const PageGeo g = LkPage();
        if (g.rows) {
            if (x < g.x - 20 || x > g.x + g.w + 40 || y < g.y || y >= g.y + std::min(n, g.rows) * g.pitch) return -1;
            return (int)std::floor(PageTop(scroll, n, g.rows) + (float)(y - g.y) / (float)g.pitch);
        }
        if (y < 100 || y > kHintY - 24) return -1;
        int best = 28, row = -1;
        for (int i = std::max(0, (int)scroll - 8); i < std::min(n, (int)scroll + 10); i++) {
            const int d = std::abs(y - (kListCenterY + (int)std::lround(LkWheel((float)i - scroll))));
            if (d < best) { best = d; row = i; }
        }
        return row;
    }

    void Menu::LkList(const std::vector<std::string> &labels, const std::vector<std::string> &values, int cursor, float &scroll) {
        const Theme &t = m_theme.Current();
        const int n = (int)labels.size();
        scroll += (cursor - scroll) * 0.30f;
        if (std::abs(cursor - scroll) < 0.01f) scroll = (float)cursor;
        auto value = [&](int i) { return i < (int)values.size() ? values[i] : std::string(); };

        const PageGeo g = LkPage();
        if (g.rows) {
            const float top = PageTop(scroll, n, g.rows);
            const int shown = std::min(n, g.rows), rw = g.w - (n > g.rows ? 18 : 0), y1 = g.y + shown * g.pitch;
            auto each = [&](auto &&fn) {
                for (int i = std::max(0, (int)top); i < n && i <= (int)top + g.rows; i++) {
                    const float ry = g.y + ((float)i - top) * g.pitch;
                    float vis = 1.0f;
                    if (ry < g.y) vis = 1.0f - (g.y - ry) / g.pitch;
                    if (ry + g.pitch > y1) vis = std::min(vis, 1.0f - (ry + g.pitch - y1) / g.pitch);
                    if (vis > 0.03f) fn(i, SDL_Rect{ g.x, (int)std::lround(ry), rw, g.h }, (Uint8)(255.0f * vis));
                }
            };
            each([&](int, const SDL_Rect &r, Uint8 a) { LkPlate(r, a); });
            const float by = std::clamp(g.y + (scroll - top) * g.pitch, (float)g.y, (float)(y1 - g.pitch));
            LkPick({ g.x, (int)std::lround(by), rw, g.h });
            each([&](int i, const SDL_Rect &r, Uint8 a) {
                LkWords({ r.x + 20, r.y, r.w - 40, r.h }, labels[i], value(i), i == cursor, a, MarkAt(i));
            });
            LkScroll(g.x + g.w - 6, g.y, shown * g.pitch - (g.pitch - g.h), top, g.rows, n);
            return;
        }

        const Look look = MenuLook();
        const int foot = m_screen == Screen::Fonts ? 590 : kHintY - 26;
        if (look == Look::Flow) LkPick({ 0, kListCenterY - 28, W, 56 });
        for (int off = -8; off <= 8; off++) {
            const int i = (int)std::lround(scroll) + off;
            if (i < 0 || i >= n) continue;
            const float d = (float)i - scroll, ad = std::abs(d);
            const int cy = kListCenterY + (int)std::lround(LkWheel(d));
            const bool big = ad < 0.5f, sel = i == cursor;
            const std::string v = value(i);
            const RowMark mk = MarkAt(i);
            if (look == Look::Flow) {
                if (cy < 118 || cy > foot - 14) continue;
                const float turn = std::cos(std::min(1.57f, ad * kWheelTurn));
                const Uint8 a = (Uint8)(255.0f * turn * turn);
                if (a < 12) continue;
                // On the drum a row further round is further away: smaller, and nearer the middle.
                const int w = (int)(kFlowW * (0.62f + 0.38f * turn));
                LkWords({ (W - w) / 2, cy - 24, w, 48 }, labels[i], v, sel, a, mk, ad > 2.5f ? FontSize::Small : FontSize::Normal);
                continue;
            }
            const FontSize fs = big ? FontSize::Large : FontSize::Normal;
            const Uint8 a = (Uint8)std::max(24.0f, 255.0f - ad * 52.0f);
            const int lh = m_gfx->LineHeight(fs), y = cy - lh / 2;
            if (y < 104 || y + lh > foot + 4) continue;
            // Name and value side by side; between them they get the row's width.
            const std::string vs = v.empty() ? v : Ellipsize(v, 460, FontSize::Small);
            const int vw = (vs.empty() ? 0 : m_gfx->TextWidth(FontSize::Small, vs.c_str()) + 18) + (mk.swatch ? 72 : 0);
            const std::string label = Ellipsize(labels[i], W - 2 * kListX - vw, fs);
            const int lw = m_gfx->TextWidth(fs, label.c_str());
            const int tx = m_align == TextAlign::Center ? (W - lw) / 2 : m_align == TextAlign::Right ? W - kListX - lw : kListX;
            const SDL_Color c = mk.danger ? SDL_Color{ 235, 90, 90, 255 } : big ? t.accent : t.fg;
            const Uint8 la = mk.off ? (Uint8)(a / 2) : a;
            if (sel) m_gfx->Text(FontSize::Large, tx - 34, cy - m_gfx->LineHeight(FontSize::Large) / 2, WithAlpha(t.accent, a), ">");
            m_gfx->Text(fs, tx, y, WithAlpha(c, la), label.c_str());
            const bool before = m_align == TextAlign::Right;
            int x = before ? tx - 18 - (sel ? 34 : 0) : tx + lw + 18;
            if (mk.swatch) { LkSwatch(before ? x - 54 : x, cy, mk.col, t.fg, a); x += before ? -72 : 72; }
            if (!vs.empty()) {
                const int slh = m_gfx->LineHeight(FontSize::Small);
                TextAligned(FontSize::Small, x, y + lh - slh - 2, WithAlpha(t.accent, la), vs, before ? 1 : -1);
            }
        }
    }

    // ---------------------------------------------------------------------------
    // Pop-ups: the options, a question, a message
    // ---------------------------------------------------------------------------
    // The options, drawn for the looks that have none in a file of their own.
    void Menu::LkOptions() {
        const Theme &t = m_theme.Current();
        const int n = (int)m_options.size(), cur = m_options_cursor;
        const SDL_Color bg = Between(t.bg_top, t.bg_bottom, 0.5f);
        const std::string title = OptionsTitle();
        auto rows = [&](int x, int y, int w, int pitch, int h, int vis, auto &&row) {
            const int first = FirstRow(cur, vis, n);
            for (int k = 0; k < vis; k++) {
                const SDL_Rect r{ x, y + k * pitch, w, h };
                PopupRow(first + k, x, r.y - (pitch - h) / 2, w, pitch);
                row(m_options[first + k].label, r, first + k == cur);
            }
            LkScroll(x + w + 8, y, vis * pitch - (pitch - h), (float)first, vis, n);
        };
        switch (MenuLook()) {
            case Look::Line: {   // a sheet in the middle: its name, then the rows, ruled apart
                const int pitch = 58, vis = RowsThatFit(n, 200, pitch), w = 600, head = 72;
                const int x = (W - w) / 2, y = (H - head - vis * pitch - 20) / 2;
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 150 });
                LkBox({ x, y, w, head + vis * pitch + 20 });
                m_gfx->TextCentered(FontSize::Normal, W / 2, y + (head - m_gfx->LineHeight(FontSize::Normal)) / 2, t.title,
                                    Ellipsize(title, w - 60, FontSize::Normal).c_str());
                m_gfx->FillRect(x + 20, y + head - 1, w - 40, 1, WithAlpha(t.fg, 110));
                rows(x + 24, y + head + 8, w - 48, pitch, 50, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    if (sel) LkPick(r); else LkPlate({ r.x, r.y, r.w, r.h + 4 });
                    m_gfx->TextCentered(FontSize::Normal, W / 2, r.y + (r.h - m_gfx->LineHeight(FontSize::Normal)) / 2,
                                        sel ? t.accent : t.fg, Ellipsize(s, w - 90, FontSize::Normal).c_str());
                });
                return;
            }
            case Look::Flow: {   // in the middle, over what they are about
                const int pitch = 56, vis = RowsThatFit(n, 190, pitch), w = 760;
                const int y = (H - vis * pitch) / 2 + 24, x = (W - w) / 2;
                m_gfx->FillRect(0, 0, W, H, WithAlpha(bg, 234));
                m_gfx->TextCentered(FontSize::Large, W / 2, y - 66, t.title, Ellipsize(title, W - 200, FontSize::Large).c_str());
                rows(x, y, w, pitch, 48, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    if (sel) LkPick(r);
                    m_gfx->TextCentered(FontSize::Normal, W / 2, r.y + (r.h - m_gfx->LineHeight(FontSize::Normal)) / 2,
                                        sel ? t.title : WithAlpha(t.fg, 190), Ellipsize(s, w - 60, FontSize::Normal).c_str());
                });
                return;
            }
            case Look::Grid: {   // Windows 8's flyout: a panel down the right side, its head in the tile colour
                const int x = W - kFlyW, pitch = 54, top = 126, vis = RowsThatFit(n, top + 20, pitch);
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 120 });
                m_gfx->FillRect(x, 0, kFlyW, H, Between(bg, kWhite, 0.06f));
                m_gfx->FillRect(x, 0, kFlyW, 104, TileColor(-1));
                m_gfx->Text(FontSize::Normal, x + 30, 40, kWhite, Ellipsize(title, kFlyW - 60, FontSize::Normal).c_str());
                rows(x + 24, top, kFlyW - 48, pitch, 48, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    if (sel) LkPick(r); else LkPlate(r);
                    LkWords({ r.x + 18, r.y, r.w - 30, r.h }, s, "", sel, 255);
                });
                return;
            }
            case Look::Shelf: {   // from the left, where the picked case stands
                const int x = 60, w = kShelfColW - 160, pitch = 54, vis = RowsThatFit(n, 200, pitch);
                const int y = (H - vis * pitch) / 2 + 40;
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 110 });
                GradH(0, 0, kShelfColW - 140, H, WithAlpha(bg, 250), WithAlpha(bg, 236));
                GradH(kShelfColW - 140, 0, 360, H, WithAlpha(bg, 236), WithAlpha(bg, 0));
                m_gfx->Text(FontSize::Large, x, y - 66, t.title, Ellipsize(title, W / 2, FontSize::Large).c_str());
                rows(x, y, w, pitch, 48, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    if (sel) LkPick(r);
                    LkWords({ r.x + 18, r.y, r.w - 30, r.h }, s, "", sel, 255);
                });
                return;
            }
            case Look::ShelfPs: {   // the PS4's: a sheet in from the right, ruled between the rows
                const int x = W - kPsPanelW, pitch = 55, top = 112, vis = RowsThatFit(n, top + 20, pitch);
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 110 });
                m_gfx->FillRect(x, 0, kPsPanelW, H, WithAlpha(bg, 246));
                m_gfx->FillRect(x, 0, 1, H, WithAlpha(t.fg, 90));
                m_gfx->Text(FontSize::Normal, x + 34, 50, t.dim, Ellipsize(title, kPsPanelW - 60, FontSize::Normal).c_str());
                m_gfx->FillRect(x + 20, top - 8, kPsPanelW - 40, 1, WithAlpha(t.fg, 90));
                rows(x + 20, top, kPsPanelW - 40, pitch, pitch, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    if (sel) LkPick(r); else LkPlate(r);
                    LkWords({ r.x + 14, r.y, r.w - 24, r.h }, s, "", sel, 255);
                });
                return;
            }
            default: {   // List: words down the margin, as everywhere else in it
                const int pitch = 50, vis = RowsThatFit(n, 190, pitch), y = (H - vis * pitch) / 2 + 24;
                const int align = m_align == TextAlign::Center ? 0 : m_align == TextAlign::Right ? 1 : -1;
                const int ax = align == 0 ? W / 2 : align > 0 ? W - kListX : kListX;
                m_gfx->FillRect(0, 0, W, H, WithAlpha(bg, 248));   // words over words
                TextAligned(FontSize::Large, ax, y - 70, t.title, Ellipsize(title, W - 2 * kListX, FontSize::Large), align);
                rows(kListX - 40, y, W - 2 * kListX + 80, pitch, pitch, vis, [&](const std::string &s, const SDL_Rect &r, bool sel) {
                    const FontSize fs = sel ? FontSize::Large : FontSize::Normal;
                    const std::string f = Ellipsize(s, W - 2 * kListX, fs);
                    const int fw = m_gfx->TextWidth(fs, f.c_str()), x = align == 0 ? ax - fw / 2 : align > 0 ? ax - fw : ax;
                    const int ty = r.y + (r.h - m_gfx->LineHeight(fs)) / 2;
                    if (sel) m_gfx->Text(fs, x - 34, ty, t.accent, ">");
                    m_gfx->Text(fs, x, ty, sel ? t.accent : t.fg, f.c_str());
                });
                return;
            }
        }
    }

    // A question, or a notice with only OK, for the same looks.
    void Menu::LkDialog() {
        const Theme &t = m_theme.Current();
        const SDL_Color bg = Between(t.bg_top, t.bg_bottom, 0.5f);
        const std::string title = m_dialog_title.empty() ? std::string(T("Close running application?")) : m_dialog_title;
        const int nopts = DialogIsNotice() ? 1 : 2, nlh = m_gfx->LineHeight(FontSize::Small) + 4;
        const char *opts[2] = { nopts == 1 ? T("OK") : T("Yes"), T("No") };
        const Look look = MenuLook();
        // How wide its words may run, where they start, and its buttons.
        int x = 0, w = 860, bw = 300, pitch = 56, align = 0;
        if (look == Look::Grid)  { x = 230; w = 820; align = -1; }
        if (look == Look::Shelf) { x = 60; w = 500; align = -1; bw = 460; }
        if (look == Look::ShelfPs) bw = 480;
        if (look == Look::List) {
            align = m_align == TextAlign::Center ? 0 : m_align == TextAlign::Right ? 1 : -1;
            x = align > 0 ? W - kListX : kListX; w = 900; pitch = 50;
        }
        if (look == Look::Line) { w = 700; pitch = 60; }
        if (align == 0) x = W / 2;
        const auto head = WrapText(FontSize::Large, title, w, 3);
        const auto note = m_dialog_note.empty() ? std::vector<std::string>() : WrapText(FontSize::Small, m_dialog_note, w);
        const int hlh = m_gfx->LineHeight(FontSize::Large);
        const int text = (int)head.size() * hlh + 14 + (int)note.size() * nlh + (note.empty() ? 0 : 14);
        const bool pair = look == Look::Line;   // its answers stand side by side along the sheet's foot
        const int h = text + 14 + (pair ? pitch + 34 : nopts * pitch), y0 = (H - h) / 2;

        switch (look) {
            case Look::Line:
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 150 });
                LkBox({ (W - 780) / 2, y0 - 40, 780, h + 60 });
                break;
            case Look::Flow:
                m_gfx->FillRect(0, 0, W, H, WithAlpha(bg, 236));
                break;
            case Look::Grid:   // Windows 8 asked across the whole screen
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 150 });
                m_gfx->FillRect(0, y0 - 40, W, h + 72, TileColor(-1));
                break;
            case Look::Shelf:
                m_gfx->FillRect(0, 0, W, H, SDL_Color{ 0, 0, 0, 120 });
                GradH(0, 0, 600, H, WithAlpha(bg, 250), WithAlpha(bg, 240));
                GradH(600, 0, 320, H, WithAlpha(bg, 240), WithAlpha(bg, 0));
                break;
            case Look::ShelfPs:
                m_gfx->FillRect(0, 0, W, H, WithAlpha(bg, 236));
                break;
            default: m_gfx->FillRect(0, 0, W, H, WithAlpha(bg, 248)); break;   // words over words
        }
        const SDL_Color ink = look == Look::Grid ? kWhite : t.title, soft = look == Look::Grid ? SDL_Color{ 255, 255, 255, 205 } : t.dim;
        int y = y0;
        for (const std::string &l : head) { TextAligned(FontSize::Large, x, y, ink, l, align); y += hlh; }
        y += 14;
        for (const std::string &l : note) { TextAligned(FontSize::Small, x, y, soft, l, align); y += nlh; }
        if (!note.empty()) y += 14;
        y += 14;
        if (pair) {
            const int sx = (W - 780) / 2, bw2 = (780 - 48 - (nopts - 1) * 16) / nopts;
            y += 14;
            m_gfx->FillRect(sx + 20, y, 740, 1, WithAlpha(t.fg, 110));
            for (int i = 0; i < nopts; i++) {
                const bool sel = i == m_dialog_cursor;
                const SDL_Rect r{ sx + 24 + i * (bw2 + 16), y + 14, bw2, 52 };
                PopupRow(i, r.x, r.y - 6, r.w, r.h + 12);
                if (sel) LkPick(r);
                m_gfx->TextCentered(FontSize::Normal, r.x + r.w / 2, r.y + (r.h - m_gfx->LineHeight(FontSize::Normal)) / 2, sel ? t.accent : t.fg, opts[i]);
            }
            return;
        }
        for (int i = 0; i < nopts; i++) {
            const bool sel = i == m_dialog_cursor;
            const SDL_Rect r{ align == 0 ? W / 2 - bw / 2 : align > 0 ? x - bw : x, y + i * pitch, bw, pitch - 10 };
            PopupRow(i, r.x, r.y - 5, r.w, pitch);
            if (look == Look::List) {
                const FontSize fs = sel ? FontSize::Large : FontSize::Normal;
                const int fw = m_gfx->TextWidth(fs, opts[i]), tx = align == 0 ? x - fw / 2 : align > 0 ? x - fw : x;
                const int ty = r.y + (r.h - m_gfx->LineHeight(fs)) / 2;
                if (sel) m_gfx->Text(fs, tx - 34, ty, t.accent, ">");
                m_gfx->Text(fs, tx, ty, sel ? t.accent : t.fg, opts[i]);
                continue;
            }
            if (look == Look::Grid) {   // on the tile colour itself: the frame, and a lighter face
                m_gfx->FillRect(r.x, r.y, r.w, r.h, SDL_Color{ 255, 255, 255, (Uint8)(sel ? 70 : 30) });
                if (sel) LkOutline(r, 3, kWhite);
            } else if (sel) LkPick(look == Look::Flow ? SDL_Rect{ W / 2 - 330, r.y, 660, r.h } : r);
            else if (look == Look::ShelfPs) LkOutline(r, 1, WithAlpha(t.fg, 90));
            m_gfx->TextCentered(FontSize::Normal, r.x + r.w / 2, r.y + (r.h - m_gfx->LineHeight(FontSize::Normal)) / 2,
                                look == Look::Grid ? kWhite : sel ? t.title : t.fg, opts[i]);
        }
    }

    // SetStatus's message, for the same looks. e: seconds since it came.
    void Menu::LkToast(float e, Uint8 a) {
        const Theme &t = m_theme.Current();
        const SDL_Color bg = Between(t.bg_top, t.bg_bottom, 0.5f);
        const int tw = std::min(W - 160, m_gfx->TextWidth(FontSize::Small, m_status)), lh = m_gfx->LineHeight(FontSize::Small);
        const std::string s = Ellipsize(m_status, W - 160, FontSize::Small);
        const float in = EaseOut(e / 0.3f), out = 1.0f - in;
        switch (MenuLook()) {
            case Look::Line: {   // the HOME Menu's notice: top left, in from the side
                const int bw = std::max(300, tw + 78), x = 30 - (int)((bw + 60) * out);
                gfx::Gfx::CardStyle cs;
                cs.radius = m_ln_round ? 8.0f : 0.0f; cs.shadow = 14.0f; cs.fill = SDL_Color{ 40, 40, 43, 245 };
                if (!m_gfx->Card(nullptr, (float)x, 24.0f, (float)bw, 62.0f, cs, a)) m_gfx->FillRect(x, 24, bw, 62, WithAlpha(cs.fill, a));
                m_gfx->FillRect(x + 20, 43, 6, 24, WithAlpha(LnFocus(), a));
                m_gfx->Text(FontSize::Small, x + 42, 24 + (62 - lh) / 2, SDL_Color{ 255, 255, 255, a }, s.c_str());
                break;
            }
            case Look::Flow: {   // a beam across the top, opening from the middle
                const int bw = (int)(std::max(520, tw + 360) * in);
                GradH(W / 2 - bw / 2, 20, bw / 2, 52, WithAlpha(bg, 0), WithAlpha(bg, a));
                GradH(W / 2, 20, bw / 2, 52, WithAlpha(bg, a), WithAlpha(bg, 0));
                LkBeam(W / 2, 20, bw, 52, t.accent, a);
                m_gfx->TextCentered(FontSize::Small, W / 2, 20 + (52 - lh) / 2, WithAlpha(t.title, (Uint8)(a * in)), s.c_str());
                break;
            }
            case Look::Grid: {   // a flat tile in from the right
                const int bw = std::max(340, tw + 76), x = W - bw + (int)(bw * out);
                m_gfx->FillRect(x, 28, bw, 66, WithAlpha(TileColor(-1), a));
                m_gfx->FillRect(x, 28, 8, 66, SDL_Color{ 255, 255, 255, a });
                m_gfx->Text(FontSize::Small, x + 30, 28 + (66 - lh) / 2, SDL_Color{ 255, 255, 255, a }, s.c_str());
                break;
            }
            case Look::Shelf: {   // in from the left, framed as the case is
                const int bw = std::max(300, tw + 48), x = 44 - (int)((bw + 60) * out);
                m_gfx->FillRect(x, 24, bw, 54, WithAlpha(bg, (Uint8)(245 * a / 255)));
                LkOutline({ x, 24, bw, 54 }, 3, WithAlpha(t.accent, a));
                m_gfx->Text(FontSize::Small, x + 24, 24 + (54 - lh) / 2, WithAlpha(t.title, a), s.c_str());
                break;
            }
            case Look::ShelfPs: {   // the PS4's notice, top left
                const int bw = std::max(360, tw + 60), x = 40 - (int)((bw + 60) * out);
                m_gfx->FillRect(x, 24, bw, 62, WithAlpha(bg, (Uint8)(235 * a / 255)));
                LkOutline({ x, 24, bw, 62 }, 1, WithAlpha(t.fg, (Uint8)(110 * a / 255)));
                m_gfx->FillRect(x + 16, 44, 6, 22, WithAlpha(t.accent, a));
                m_gfx->Text(FontSize::Small, x + 36, 24 + (62 - lh) / 2, WithAlpha(t.title, a), s.c_str());
                break;
            }
            default: {   // List: a line of text, marked like a picked row
                const int bw = tw + 84, x = W - bw, y = 56 - (int)(70 * out);
                m_gfx->FillRect(x, y - 6, bw, lh + 12, WithAlpha(bg, (Uint8)(235 * a / 255)));
                m_gfx->Text(FontSize::Small, x + 18, y, WithAlpha(t.accent, a), ">");
                m_gfx->Text(FontSize::Small, x + 40, y, WithAlpha(t.title, a), s.c_str());
                break;
            }
        }
    }

    // ---------------------------------------------------------------------------
    // A theme, seen as it is
    // ---------------------------------------------------------------------------
    // Beside a layout with colours of its own: the theme's words and an icon, on
    // the theme's background. The caller has taken the layout's palette off.
    void Menu::DrawThemeSample() {
        const Theme &t = m_theme.Current();
        const int x = kSplitX + 40, w = W - x - 30;
        const FontSize fs = m_gfx->TextWidth(FontSize::Title, T(t.name)) > w ? FontSize::Large : FontSize::Title;
        m_gfx->Text(fs, x, 150, t.title, Ellipsize(T(t.name), w, fs).c_str());
        m_gfx->Text(FontSize::Normal, x, 226, t.fg, Ellipsize(T("Text"), w, FontSize::Normal).c_str());
        m_gfx->Text(FontSize::Normal, x, 266, t.accent, Ellipsize(T("Accent"), w, FontSize::Normal).c_str());
        m_gfx->Text(FontSize::Normal, x, 306, t.dim, Ellipsize(T("Secondary"), w, FontSize::Normal).c_str());
        static constexpr ItemKind kIcons[] = { ItemKind::Theming, ItemKind::Album };
        for (int i = 0; i < 2; i++) {
            const int s = 104, ix = x + i * (s + 14), iy = 376;
            m_gfx->FillRect(ix, iy, s, s, IconPlate(t, 255));
            if (SDL_Texture *g = SystemIcon(kIcons[i])) m_gfx->DrawImageTinted(g, ix + 18, iy + 18, s - 36, s - 36, IconTint(t, 255));
        }
    }
} // namespace sl::menu::ui
