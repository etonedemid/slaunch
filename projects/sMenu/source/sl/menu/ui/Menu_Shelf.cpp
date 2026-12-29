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

    // Shelf mode: the Xbox 360 dashboard's game library (the 2008 "New Xbox
    // Experience"). The selected game stands large at the front left; the rest
    // of the row runs away into the distance to the right, each one further
    // back, smaller and dimmer, and the ones already passed slide out to the
    // left. Every tile stands on a glossy floor that reflects it.
    //
    // Drawn as 3D quads (Gfx::DrawQuad3D - on the GPU, perspective-correct)
    // with the camera Flow uses. Box art in vertical mode, the square icon
    // otherwise; system entries are their glyph on the theme's plate.
    void Menu::DrawMainShelf() {
        const Theme &t = m_theme.Current();
        m_icons.SetScale(0);
        DrawSelectionBackdrop();
        DrawTopBar(nullptr);

        if (m_items.empty()) { DrawMainEmpty(); return; }

        if (!ScrollBusy())   // a finger or a throw owns the scroll instead
            m_scroll_pos += (m_cursor - m_scroll_pos) * 0.22f;
        if (std::abs(m_cursor - m_scroll_pos) < 0.005f) m_scroll_pos = (float)m_cursor;

        const int total = (int)m_items.size();
        const bool tall = m_shelf_vertical;
        // Half extents in world units: a 2:3 case, or a square.
        const float hh = tall ? 0.66f : 0.52f;
        const float hw = tall ? hh * 2.0f / 3.0f : hh;

        // Where row position d (0 = selected, negative = already passed) sits.
        auto place = [&](float d, float &x, float &y, float &z, float &a) {
            if (d >= 0.0f) {
                x = -1.45f + d * 0.78f;
                y =  0.30f + d * 0.12f;
                z =  3.60f + d * 1.00f;
                a = std::max(0.0f, 1.0f - d * 0.16f);
            } else {                                   // sliding out to the left
                x = -1.45f + d * 1.90f;
                y =  0.30f;
                z =  3.60f + d * 0.30f;
                a = std::max(0.0f, 1.0f + d * 1.2f);
            }
        };

        const float go = LaunchPart(0.0f, 0.75f);
        const int centre = (int)lroundf(m_scroll_pos);
        int first = std::max(0, centre - 2), last = std::min(total - 1, centre + 7);
        // Far to near: the row recedes to the right, so the last is farthest.
        for (int idx = last; idx >= first; idx--) {
            const MenuItem &it = m_items[idx];
            const float d = (float)idx - m_scroll_pos;
            float x, y, z, a;
            place(d, x, y, z, a);
            const bool sel = (idx == m_cursor);
            if (go > 0.0f) {   // launching: it comes forward, the row stays behind and goes out
                if (sel) { x += (0.0f - x) * go; y += (0.0f - y) * go; z += (2.2f - z) * go; }
                else       a *= 1.0f - go;
            }
            if (sel) LaunchMark({ 0, 0, gfx::Gfx::Width, gfx::Gfx::Height });
            if (a <= 0.01f) continue;

            const bool game = it.kind == ItemKind::Game;
            SDL_Texture *cov  = (tall && game) ? FlowCover(it) : nullptr;
            SDL_Texture *icon = ItemArt(it);
            const bool glyph  = !cov && !icon;
            if (!icon) icon = SystemIcon(it.kind);
            SDL_Texture *art  = cov ? cov : icon;

            const float quad[4][3] = { { x - hw, y + hh, z }, { x + hw, y + hh, z },
                                       { x + hw, y - hh, z }, { x - hw, y - hh, z } };
            // The floor under each tile, and the tile mirrored in it.
            const float floor_y = y - hh - 0.04f;
            const float refl[4][3] = { { x - hw, floor_y, z }, { x + hw, floor_y, z },
                                       { x + hw, floor_y - 2 * hh, z }, { x - hw, floor_y - 2 * hh, z } };

            const Uint8 lit = (Uint8)(150 + 105 * std::max(0.0f, 1.0f - std::abs(d)));
            const SDL_Color tint{ lit, lit, lit, 255 };
            const Uint8 A = (Uint8)(255 * a);

            auto face = [&](const float q[4][3], bool mirror, Uint8 top, Uint8 bottom) {
                if (!art || glyph) {                   // the plate behind a glyph
                    const SDL_Color plate = glyph ? IconPlate(t, 255) : WithAlpha(t.bg_bottom, 255);
                    SDL_Color pc = plate;
                    pc.a = 255;
                    m_gfx->DrawQuad3D(nullptr, q, pc, glyph ? (Uint8)(top * t.icon_bg_alpha / 255) : top,
                                      glyph ? (Uint8)(bottom * t.icon_bg_alpha / 255) : bottom, mirror, 4);
                }
                if (art) {
                    const SDL_Color c = glyph ? IconTint(t, 255) : tint;
                    m_gfx->DrawQuad3D(art, q, c, top, bottom, mirror, 12);
                }
            };
            face(refl, true, (Uint8)(A * 0.22f), 0);
            face(quad, false, A, A);

            if (!art) {                                // no picture at all: its initial
                float sx, sy;
                const float c[3] = { x, y, z };
                m_gfx->Project3D(c, sx, sy);
                char initial[2] = { it.name.empty() ? '?' : (char)toupper((unsigned char)it.name[0]), 0 };
                m_gfx->TextCentered(FontSize::Title, (int)sx, (int)sy - 26, WithAlpha(t.dim, A), initial);
            }
            if (sel) {                                 // the 360's bright frame
                float x0, y0, x1, y1;
                m_gfx->Project3D(quad[0], x0, y0);
                m_gfx->Project3D(quad[2], x1, y1);
                const SDL_Color f = WithAlpha(t.accent, (Uint8)(A * SelectionGlow()));
                const int ix0 = (int)x0 - 4, iy0 = (int)y0 - 4, iw = (int)(x1 - x0) + 8, ih = (int)(y1 - y0) + 8;
                m_gfx->FillRect(ix0, iy0, iw, 3, f);
                m_gfx->FillRect(ix0, iy0 + ih - 3, iw, 3, f);
                m_gfx->FillRect(ix0, iy0, 3, ih, f);
                m_gfx->FillRect(ix0 + iw - 3, iy0, 3, ih, f);
            }
        }

        // Release covers well outside the visible run. The shelf shares Flow's
        // cover cache, and leaving it unbounded is what previously starved the
        // rest of the menu of memory.
        if (tall) {
            const int keep_lo = std::max(0, first - 4);
            const int keep_hi = std::min(total - 1, last + 4);
            std::unordered_set<u64> keep_ids;
            for (int i = keep_lo; i <= keep_hi; i++) keep_ids.insert(m_items[i].app_id);
            KeepFaceCovers(keep_ids);
            for (auto it2 = m_covers.begin(); it2 != m_covers.end(); ) {
                if (keep_ids.count(it2->first)) { ++it2; continue; }
                if (it2->second) m_gfx->FreeImage(it2->second);
                it2 = m_covers.erase(it2);
            }
        }

        // Title and details under the selected game, where the 360 put them.
        const Uint8 under = (Uint8)(255 * (1.0f - LaunchPart(0.0f, 0.25f)));   // the case comes up over these
        const MenuItem &sel = m_items[m_cursor];
        float sx, sy;
        {
            const float foot[3] = { -1.45f - hw, 0.30f - hh, 3.60f };
            m_gfx->Project3D(foot, sx, sy);
        }
        const int tx = std::max(40, (int)sx);
        const int ty = (int)sy + (int)(hh * 2 * 900.0f / 3.6f * 0.30f) + 14;
        m_gfx->Text(FontSize::Large, tx, ty, WithAlpha(t.title, under),
                    Ellipsize(sel.name, gfx::Gfx::Width - tx - 60, FontSize::Large).c_str());
        const int lh = m_gfx->LineHeight(FontSize::Large);
        std::string sub = sel.is_gamecard ? T("Game card")
                        : (sel.kind == ItemKind::Game ? T("Nintendo Switch") : "");
        if (sel.app_id == m_suspended && m_suspended != 0) {
            sub = T("Running");
        } else if (const play::PlayInfo *pi = Play(sel.app_id)) {
            if (pi->seconds > 0)
                sub += (sub.empty() ? "" : "   ") + play::FormatPlaytime(pi->seconds) + "   " +
                       play::FormatLastPlayed(pi->last_played);
        }
        TextAligned(FontSize::Small, tx, ty + lh + 2, WithAlpha(t.dim, under), sub);

        // Position, top right, as the 360 counted its library.
        if (m_show_counter) {
            char cnt[32];
            snprintf(cnt, sizeof(cnt), "%d / %d", m_cursor + 1, total);
            const int cw = m_gfx->TextWidth(FontSize::Normal, cnt);
            m_gfx->Text(FontSize::Normal, gfx::Gfx::Width - 44 - cw, 70, t.dim, cnt);
        }
        m_gfx->Text(FontSize::Small,  44, 64, t.dim, T("sort"));
        m_gfx->Text(FontSize::Normal, 44, 82, t.fg,  SortLabel());

        if (tall && m_scroll_pos == (float)m_cursor) FetchArtFor(m_items[m_cursor]);
        DrawFetchStatus();
        DrawStatusHint({ {{"a"}, "Launch"}, {{"y"}, "Search"}, {{"x"}, "Options"} });
    }

    // Shelf, PS4 style (the default): the PS4 home screen's content row. The
    // selected tile stands big at the left with a "Start" band under it and
    // its name beside it; everything after it runs to the right as small
    // square tiles, and what was passed stays small to its left.
    void Menu::DrawMainShelfPs() {
        const Theme &t = m_theme.Current();
        m_icons.SetScale(0);
        DrawSelectionBackdrop();
        DrawTopBar(nullptr);

        if (m_items.empty()) { DrawMainEmpty(); return; }

        if (!ScrollBusy())   // a finger or a throw owns the scroll instead
            m_scroll_pos += (m_cursor - m_scroll_pos) * 0.25f;
        if (std::abs(m_cursor - m_scroll_pos) < 0.005f) m_scroll_pos = (float)m_cursor;

        const int total = (int)m_items.size();
        const int W = gfx::Gfx::Width;
        // Passed tiles sit small to the left of the selected one; two fit
        // before the screen edge.
        const int first = std::max(0, (int)std::floor(m_scroll_pos) - 3);

        for (int idx = first; idx < total; idx++) {
            float fx, fs;
            PsPlace((float)idx - m_scroll_pos, fx, fs);
            const int x = (int)lroundf(fx), sz = (int)lroundf(fs), y = kPsTop;
            if (x > W) break;
            const float d = (float)idx - m_scroll_pos;
            const Uint8 A = 255;   // passed ones stay, small, to the left
            if (A == 0 || x + sz < 0) continue;
            const MenuItem &it = m_items[idx];

            SDL_Texture *art = ItemArt(it);
            if (idx == m_cursor) {
                LaunchMark({ x, y, sz, sz }, art);
                if (Launching()) continue;   // on its way up (DrawLaunch)
            }
            if (art) {
                m_gfx->DrawImage(art, x, y, sz, sz, A);
            } else {
                m_gfx->FillRect(x, y, sz, sz, IconPlate(t, A));
                if (SDL_Texture *g = SystemIcon(it.kind)) {
                    const int gs = sz / 2;
                    m_gfx->DrawImageTinted(g, x + (sz - gs) / 2, y + (sz - gs) / 2, gs, gs, IconTint(t, A));
                } else {
                    char initial[2] = { it.name.empty() ? '?' : (char)toupper((unsigned char)it.name[0]), 0 };
                    m_gfx->TextCentered(FontSize::Title, x + sz / 2, y + sz / 2 - 26, WithAlpha(t.dim, A), initial);
                }
            }

            // The selected tile's "Start" band and white frame grow in as it
            // becomes the big one.
            const float big = std::clamp(1.0f - std::abs(d), 0.0f, 1.0f);
            if (big > 0.01f) {
                const Uint8 bA = (Uint8)(A * big);
                const int band = (int)(kPsBand * big);
                m_gfx->FillRect(x, y + sz, sz, band, WithAlpha(t.bg_bottom, (Uint8)(bA * 0.85f)));
                if (big > 0.6f) {
                    const char *start = (it.app_id && it.app_id == m_suspended) ? T("Resume") : T("Start");
                    m_gfx->TextCentered(FontSize::Normal, x + sz / 2,
                                        y + sz + (band - m_gfx->LineHeight(FontSize::Normal)) / 2,
                                        WithAlpha(t.fg, bA), start);
                }
                const SDL_Color f = WithAlpha(t.title, (Uint8)(bA * SelectionGlow()));
                const int fx0 = x - 4, fy0 = y - 4, fw = sz + 8, fh = sz + band + 8;
                m_gfx->FillRect(fx0, fy0, fw, 3, f);
                m_gfx->FillRect(fx0, fy0 + fh - 3, fw, 3, f);
                m_gfx->FillRect(fx0, fy0, 3, fh, f);
                m_gfx->FillRect(fx0 + fw - 3, fy0, 3, fh, f);
            }
        }

        // The name beside the selected tile, level with its lower half.
        const MenuItem &sel = m_items[m_cursor];
        const int tx = kPsAnchorX + kPsBig + 24;
        const int ty = kPsTop + kPsSmall + 70;
        m_gfx->Text(FontSize::Large, tx, ty, t.title,
                    Ellipsize(sel.name, W - tx - 60, FontSize::Large).c_str());
        std::string sub = sel.is_gamecard ? T("Game card") : "";
        if (sel.app_id == m_suspended && m_suspended != 0) {
            sub = T("Running");
        } else if (const play::PlayInfo *pi = Play(sel.app_id)) {
            if (pi->seconds > 0)
                sub += (sub.empty() ? "" : "   ") + play::FormatPlaytime(pi->seconds) + "   " +
                       play::FormatLastPlayed(pi->last_played);
        }
        TextAligned(FontSize::Small, tx, ty + m_gfx->LineHeight(FontSize::Large) + 2, t.dim, sub);

        if (m_show_counter) {
            char cnt[32];
            snprintf(cnt, sizeof(cnt), "%d / %d", m_cursor + 1, total);
            const int cw = m_gfx->TextWidth(FontSize::Small, cnt);
            m_gfx->Text(FontSize::Small, W - 44 - cw, kPsTop + kPsBig + kPsBand + 20, t.dim, cnt);
        }

        DrawFetchStatus();
        DrawStatusHint({ {{"a"}, "Launch"}, {{"y"}, "Search"}, {{"x"}, "Options"} });
    }
} // namespace sl::menu::ui
