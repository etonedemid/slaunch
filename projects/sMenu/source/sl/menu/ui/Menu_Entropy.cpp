// Entropy: the owner's Linux desktop on the HOME Menu's arrangement. Games in a
// row of large plates, the system's entries in a row of small ones under it,
// the bar's scraps along the top, what the buttons do along the bottom.
//
// The look is Entropy's own (its Hud and docs/look.md): one letter size on one
// grid, black scraps of terminal with a broken line along the top edge, red
// text, a pale box with black letters behind whatever has the focus. Nothing is
// rounded, faded or drawn off the grid. Colours are the theme's: Entropy's
// theme files, or slaunch's own theme by the rules Entropy uses for a theme
// that says nothing about its Hud. The pictures come from
// scripts/gen-entropy-art.py.
#include <SDL3_image/SDL_image.h>
#include <sl/menu/ui/Locale.hpp>
#include "Menu_Internal.hpp"
#include <sys/stat.h>
#include <dirent.h>

namespace sl::menu::ui {

    namespace {
        constexpr const char *kDir  = "sdmc:/slaunch/entropy";
        constexpr const char *kFont = "sdmc:/slaunch/entropy/EntropyMono.ttf";
        constexpr const char *kFollow = "@slaunch";       // the colours of slaunch's own theme
        constexpr const char *kThemeSky = "@theme";       // and its background, as the wallpaper
        // Entropy's grid: a letter is kCw by kCh, a stroke kPx.
        constexpr int kCh = 20, kCw = 10, kPx = 2;
        constexpr int kBig = 24, kBigW = 12;              // letters of the lists, read from further away
        constexpr int kBarY = 18, kBarH = kCh + 12, kEdge = 40;
        constexpr int kTile = 256, kPitch = kEntPitch, kTileX = 92, kTileY = 158, kLip = 8;
        constexpr int kShown = 4;                         // whole plates on screen
        constexpr int kSysY = 520, kSys = 64, kSysIcon = 48;
        constexpr int kHintBarY = 662;
        constexpr int kWinX = kEdge, kWinY = 72, kWinW = gfx::Gfx::Width - 2 * kEdge, kWinH = 576;
        constexpr int kLineH = 36, kRowY = kWinY + 20, kRows = 15;
        constexpr int kPopRow = 40;

        SDL_Color Mix(SDL_Color a, SDL_Color b, float t) {
            return { (Uint8)std::lround(a.r + (b.r - a.r) * t), (Uint8)std::lround(a.g + (b.g - a.g) * t),
                     (Uint8)std::lround(a.b + (b.b - a.b) * t), 255 };
        }
        SDL_Color Darker(SDL_Color c, float f) {
            return { (Uint8)(c.r / f), (Uint8)(c.g / f), (Uint8)(c.b / f), 255 };
        }
        int Luma(SDL_Color c) { return (c.r * 299 + c.g * 587 + c.b * 114) / 1000; }
        bool Hex(const char *s, SDL_Color &c) {
            unsigned v;
            if (*s != '#' || sscanf(s + 1, "%6x", &v) != 1) return false;
            c = { (Uint8)(v >> 16), (Uint8)(v >> 8), (Uint8)v, 255 };
            return true;
        }
        // Hud.chance: the same broken pattern every time for the same seed.
        float Chance(u32 i, u32 seed) {
            u32 h = ((i + 1) ^ (seed * 7919u)) * 2654435761u;
            h ^= h >> 15;
            return (float)((h * 2246822519u) % 1000u) / 1000.0f;
        }
        // Hud.filled: something is never drawn as nothing, nor nearly all as all.
        int Filled(float v, int cells) {
            v = std::clamp(v, 0.0f, 1.0f);
            const int n = (int)std::lround(v * cells);
            return v > 0 && n == 0 ? 1 : v < 1 && n == cells ? cells - 1 : n;
        }
        // Our own words are lowercase, in every script the menu speaks that has a case.
        std::string Lower(const std::string &s) {
            std::string o = s;
            for (size_t i = 0; i < o.size(); i++) {
                unsigned char a = o[i];
                if (a < 0x80) { o[i] = (char)tolower(a); continue; }
                if (i + 1 >= o.size() || (a & 0xE0) != 0xC0) continue;
                unsigned char b = o[i + 1];
                if (a == 0xC3 && b >= 0x80 && b <= 0x9E && b != 0x97) b += 0x20;
                else if (a == 0xC4 && b == 0xB0) { o.replace(i, 2, "i"); continue; }        // Turkish
                else if ((a == 0xC4 && b < 0xB8) || (a == 0xC5 && b >= 0x8A && b < 0xB8)) b |= 1;
                else if (a == 0xD0 && b >= 0x90 && b <= 0x9F) b += 0x20;
                else if (a == 0xD0 && b >= 0xA0 && b <= 0xAF) { a = 0xD1; b -= 0x20; }
                else if (a == 0xD0 && b <= 0x8F)              { a = 0xD1; b += 0x10; }
                else if (a == 0xCE && b >= 0x91 && b <= 0x9F) b += 0x20;
                else if (a == 0xCE && b >= 0xA0 && b <= 0xA9) { a = 0xCF; b -= 0x20; }
                o[i] = (char)a; o[i + 1] = (char)b;
                i++;
            }
            return o;
        }
        std::string Pretty(std::string s) {   // "0-event-horizon" -> "Event horizon"
            const size_t d = s.find_first_not_of("0123456789");
            if (d != std::string::npos && d > 0 && s[d] == '-') s.erase(0, d + 1);
            std::replace(s.begin(), s.end(), '-', ' ');
            std::replace(s.begin(), s.end(), '_', ' ');
            if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
            return s;
        }
        bool Exists(const std::string &p) { struct stat st {}; return stat(p.c_str(), &st) == 0; }
        std::vector<std::string> Names(const std::string &dir) {
            std::vector<std::string> v;
            if (DIR *d = opendir(dir.c_str())) {
                while (dirent *e = readdir(d)) if (e->d_name[0] != '.') v.push_back(e->d_name);
                closedir(d);
            }
            std::sort(v.begin(), v.end());
            return v;
        }
        const char *IconName(ItemKind k) {
            switch (k) {
                case ItemKind::Game: case ItemKind::GameLibrary: return "gamepad";
                case ItemKind::Theming: case ItemKind::Settings: return "gear";
                case ItemKind::Themes:       return "palette";
                case ItemKind::Fonts:        return "fonts";
                case ItemKind::Controllers:  return "joystick";
                case ItemKind::Album:        return "image";
                case ItemKind::VideoLibrary: case ItemKind::MediaCat: return "film";
                case ItemKind::UserPage:     return "contacts";
                case ItemKind::WebBrowser:   return "globe";
                case ItemKind::MiiEdit:      return "emoji";
                case ItemKind::HomebrewMenu: return "code";
                case ItemKind::Homebrew:     return "cube";
                case ItemKind::Power:        return "power";
                case ItemKind::RandomGame:   return "pinwheel";
                case ItemKind::MusicPlayer:  return "music";
                case ItemKind::Wifi:         return "wifi";
                case ItemKind::Bluetooth:    return "bluetooth";
                case ItemKind::FileManager:  case ItemKind::Collection: return "folder";
                case ItemKind::Discord:      return "discord";
                case ItemKind::WidgetTile:   return "apps";
            }
            return "apps";
        }
        double Secs() { return (double)armGetSystemTick() / (double)armGetSystemTickFreq(); }
    }

    std::string Menu::EntLower(const std::string &s) { return Lower(s); }

    // ---------------------------------------------------------------------------
    // Colours and pictures
    // ---------------------------------------------------------------------------
    bool Menu::EntropyUi() const {
        if (m_ui_mode != UiMode::Entropy) return false;
        switch (m_screen) {
            case Screen::Oobe: case Screen::Welcome: return false;   // setup keeps the theme's look
            default: return true;
        }
    }
    // Entropy's themes, in its order: a file made by gen-entropy-art.py, or a
    // theme's own folder as Entropy keeps it: colors.toml, shell.toml and the
    // pictures in backgrounds/.
    const std::vector<Menu::EntTheme> &Menu::EntThemes() {
        if (!m_ent_themes.empty()) return m_ent_themes;
        const std::string dir = std::string(kDir) + "/themes/";
        for (const std::string &n : Names(dir)) {
            EntTheme t;
            const bool file = n.size() > 5 && n.compare(n.size() - 5, 5, ".toml") == 0;
            if (file) t.files = { dir + n };
            else if (Exists(dir + n + "/colors.toml")) {
                t.files = { dir + n + "/colors.toml", dir + n + "/shell.toml" };
                t.dir = dir + n + "/backgrounds/";
                for (const std::string &p : Names(t.dir)) {
                    const std::string e = Lower(p.substr(std::min(p.size(), p.find_last_of('.') + 1)));
                    if (e == "jpg" || e == "jpeg" || e == "png") t.pictures.push_back(p);
                }
            } else continue;
            t.key = file ? n.substr(0, n.size() - 5) : n;
            const size_t d = t.key.find_first_not_of("0123456789");
            if (d != std::string::npos && d > 0 && t.key[d] == '-') t.key.erase(0, d + 1);
            t.name = Pretty(t.key);
            for (size_t i = 1; i < t.name.size(); i++)     // a name, so every word of it
                if (t.name[i - 1] == ' ') t.name[i] = (char)toupper((unsigned char)t.name[i]);
            m_ent_themes.push_back(t);
        }
        EntTheme own;
        own.key = kFollow;
        m_ent_themes.push_back(own);                       // last: whatever slaunch's theme is
        return m_ent_themes;
    }
    int Menu::EntThemeAt() {
        const auto &v = EntThemes();
        for (int i = 0; i < (int)v.size(); i++) if (v[i].key == m_ent_theme) return i;
        return 0;
    }
    std::string Menu::EntThemeName() {
        const EntTheme &t = EntThemes()[EntThemeAt()];
        return t.key == kFollow ? std::string(T("slaunch theme")) : t.name;
    }
    void Menu::EntThemeStep(int dir) {
        const int n = (int)EntThemes().size();
        const EntTheme &t = EntThemes()[(EntThemeAt() + dir + n) % n];
        m_ent_theme = t.key;
        // A theme with wallpapers of its own comes in its first, and they go with it.
        // So does slaunch's, with its background.
        if (!t.pictures.empty() || t.key == kFollow || EntSkyAt(EntSkyList()) == 0) m_ent_sky.clear();
    }
    // The wallpapers to choose from: the theme's own first, if it has one.
    const std::vector<std::string> &Menu::EntSkyList() {
        std::vector<std::string> &v = m_ent_skies;
        if (!v.empty() && m_ent_skies_for == m_ent_theme) return v;   // read once: asked for every frame
        m_ent_skies_for = m_ent_theme;
        v.clear();
        const EntTheme &et = EntThemes()[EntThemeAt()];
        v = et.pictures;
        if (et.key == kFollow) v.insert(v.begin(), kThemeSky);
        for (const std::string &n : Names(std::string(kDir) + "/sky"))
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".png") == 0) v.push_back(n.substr(0, n.size() - 4));
        return v;
    }
    int Menu::EntSkyAt(const std::vector<std::string> &v) const {
        for (int i = 0; i < (int)v.size(); i++) if (v[i] == m_ent_sky) return i;
        return 0;
    }
    std::string Menu::EntSkyName() {
        const auto &v = EntSkyList();
        if (v.empty()) return "-";
        const std::string &s = v[EntSkyAt(v)];
        if (s == kThemeSky) return T("slaunch theme");
        return Pretty(s.substr(0, s.find_last_of('.')));   // npos: all of it
    }
    void Menu::EntSkyStep(int dir) {
        const auto &v = EntSkyList();
        if (!v.empty()) m_ent_sky = v[(EntSkyAt(v) + dir + (int)v.size()) % (int)v.size()];
    }

    // Hud.qml's rules: what the theme says about its Hud, and the rest worked
    // out from its background, foreground, accent and red.
    void Menu::EntHudSync() {
        const EntTheme &et = EntThemes()[EntThemeAt()];
        const Theme &own = m_theme.Current();              // slaunch's: the override is off by now
        char key[96];
        snprintf(key, sizeof(key), "%s", et.key.c_str());
        if (et.key == kFollow)
            snprintf(key, sizeof(key), "@%02x%02x%02x%02x%02x%02x%02x%02x%02x", own.bg_bottom.r, own.bg_bottom.g, own.bg_bottom.b,
                     own.fg.r, own.fg.g, own.fg.b, own.accent.r, own.accent.g, own.accent.b);
        if (m_hud_key == key) return;
        m_hud_key = key;

        std::map<std::string, SDL_Color> top, hud;
        std::vector<SDL_Color> sky;
        for (const std::string &file : et.files) {
            FILE *fp = fopen(file.c_str(), "r");
            if (!fp) continue;
            std::string line, section;
            while (cfg::ReadLine(fp, line)) {
                const size_t a = line.find_first_not_of(" \t");
                if (a == std::string::npos || line[a] == '#') continue;
                if (line[a] == '[') { section = line.substr(a + 1, line.find(']', a) - a - 1); continue; }
                const size_t eq = line.find('='), q = eq == std::string::npos ? eq : line.find('"', eq);
                if (q == std::string::npos) continue;
                std::string k = line.substr(a, eq - a);
                while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
                SDL_Color c;
                if (k == "sky" && section.empty()) {
                    for (size_t p = q + 1; (p = line.find('#', p)) != std::string::npos; p++)
                        if (Hex(line.c_str() + p, c)) sky.push_back(c);
                } else if (Hex(line.c_str() + q + 1, c)) {
                    if (section == "hud") hud[k] = c;
                    else if (section.empty()) top[k] = c;
                }
            }
            fclose(fp);
        }
        auto pick = [](const std::map<std::string, SDL_Color> &m, const char *k, SDL_Color d) {
            const auto it = m.find(k);
            return it == m.end() ? d : it->second;
        };
        const bool follow = et.key == kFollow;
        const SDL_Color bg  = follow ? Mix(own.bg_bottom, own.bg_bottom, 0) : pick(top, "background", { 13, 6, 7, 255 });
        const SDL_Color fg  = follow ? Mix(own.fg, own.fg, 0) : pick(top, "foreground", { 232, 216, 216, 255 });
        const SDL_Color acc = follow ? Mix(own.accent, own.accent, 0) : pick(top, "accent", { 224, 20, 20, 255 });
        Hud &h = m_hud;
        // Entropy's own rule turns a pale background grey; slaunch's pale themes stay pale.
        h.box       = pick(hud, "box", Darker(bg, follow && Luma(bg) > 128 ? 1.08f : 1.6f));
        h.text      = pick(hud, "text", fg);
        h.pale      = pick(hud, "pale", fg);
        h.dim       = pick(hud, "dim", Mix(h.text, h.box, 0.4f));
        h.faint     = pick(hud, "faint", Mix(h.text, h.box, 0.65f));
        h.well      = pick(hud, "well", Mix(h.box, h.text, 0.07f));
        h.focus     = pick(hud, "focus", h.pale);
        h.focusText = pick(hud, "focus-text", h.box);
        h.hot       = pick(hud, "hot", acc);
        h.hotText   = pick(hud, "hot-text", h.box);
        h.bad       = pick(hud, "bad", pick(top, "red", { 255, 72, 72, 255 }));
        // The eight colours of the wallpaper and the game pictures. Entropy
        // keeps them beside its own themes; for any other they run from the
        // background through the accent to the text.
        if (sky.size() == 8) std::copy(sky.begin(), sky.end(), h.sky);
        else {
            const SDL_Color deep = Luma(bg) > 128 ? bg : Darker(bg, 1.8f);
            const SDL_Color ramp[8] = { deep, bg, Mix(bg, acc, 0.14f), Mix(bg, acc, 0.34f), Mix(bg, acc, 0.66f), acc,
                                        Mix(acc, fg, 0.6f), Luma(bg) > 128 ? Darker(fg, 1.4f) : Mix(fg, { 255, 255, 255, 255 }, 0.5f) };
            std::copy(ramp, ramp + 8, h.sky);
        }
        EntFreeArt();
    }
    void Menu::EntropyTheme(Theme &t) const {
        t.bg_top = t.bg_bottom = m_hud.box;
        t.fg = t.icon_fg = m_hud.text;
        t.title = m_hud.pale;
        t.dim = m_hud.dim;
        t.accent = m_hud.hot;
        t.icon_bg = m_hud.box;
        t.background_style = BackgroundStyle_Gradient;
    }
    // Everything drawn in the theme's colours, made again when they change.
    void Menu::EntFreeArt() {
        auto drop = [&](SDL_Texture *&t) { if (t) m_gfx->FreeImage(t); t = nullptr; };
        drop(m_ent_bg);
        drop(m_ent_logo);
        for (auto &kv : m_ent_icons) drop(kv.second);
        m_ent_icons.clear();
        for (EntSheet &s : m_ent_sheets) drop(s.tex);
        m_ent_sheets.clear();
        m_ent_bg_key.clear();
    }
    // Game icons in the wallpaper's eight colours or their own, dithered or not. The icon
    // caches make them so as they load; every other layout gets them plain.
    void Menu::EntArtSync() {
        const bool on = m_ui_mode == UiMode::Entropy;
        const int cell = on && m_ent_dither ? std::max(1, (int)std::lround(kPx * m_gfx->TextScale())) : 0;
        const SDL_Color *ramp = on && m_ent_filter ? m_hud.sky : nullptr;
        bool changed = m_icons.SetLook(cell, ramp);
        changed |= m_hb_icons.SetLook(cell, ramp);
        if (!changed) return;
        StaleFaces();
        for (auto &kv : m_hb_custom) if (kv.second) m_gfx->FreeImage(kv.second);
        m_hb_custom.clear();
        if (m_music_art) m_gfx->FreeImage(m_music_art);
        m_music_art = nullptr;
        m_music_art_idx = -2;
    }
    int Menu::EntArtSize(int size) const {
        return !m_ent_dither ? size : size / kPx * std::max(1, (int)std::lround(kPx * m_gfx->TextScale()));
    }

    // The console's renderer only scales smoothly, which smears pixels this
    // large, so a picture is enlarged here, each of its pixels to a whole
    // number of the screen's. `sky`: the file holds levels, coloured from the theme.
    SDL_Texture *Menu::EntPixels(const char *path, int times, EntPic kind) {
        SDL_Surface *out = EntSurface(path, times, kind);
        SDL_Texture *tex = out ? SDL_CreateTextureFromSurface(m_gfx->Renderer(), out) : nullptr;
        if (tex) SDL_SetTextureBlendMode(tex, kind == EntPic::Sky ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
        if (out) SDL_DestroySurface(out);
        return tex;
    }
    SDL_Surface *Menu::EntSurface(const char *path, int times, EntPic kind) const {
        const bool sky = kind != EntPic::Icon;
        SDL_Surface *raw = IMG_Load(path);
        SDL_Surface *in = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : nullptr;
        if (raw) SDL_DestroySurface(raw);
        if (!in) return nullptr;
        SDL_Surface *out = SDL_CreateSurface(in->w * times, in->h * times, SDL_PIXELFORMAT_RGBA32);
        if (out) {
            for (int y = 0; y < in->h; y++) {
                const Uint8 *s = (const Uint8 *)in->pixels + y * in->pitch;
                Uint8 *first = (Uint8 *)out->pixels + y * times * out->pitch, *d = first;
                for (int x = 0; x < in->w; x++, s += 4) {
                    Uint8 px[4] = { 255, 255, 255, s[3] };
                    if (sky) {
                        const SDL_Color c = m_hud.sky[std::min(7, (s[0] + 18) / 36)];
                        px[0] = c.r; px[1] = c.g; px[2] = c.b; px[3] = kind == EntPic::Sprite && s[0] == 0 ? 0 : 255;
                    }
                    for (int k = 0; k < times; k++, d += 4) memcpy(d, px, 4);
                }
                for (int k = 1; k < times; k++) memcpy(first + k * out->pitch, first, (size_t)out->w * 4);
            }
        }
        SDL_DestroySurface(in);
        return out;
    }
    // A mono icon, 24 pixels square, each drawn `px` wide.
    void Menu::EntIcon(const char *name, int x, int y, int px, SDL_Color c) {
        const int times = std::max(1, (int)std::lround(px * m_gfx->TextScale()));
        if (px <= kPx) {
            constexpr int across = 8, down = 6;
            const int side = 24 * times, step = side + 2;      // apart, so that no icon's edge takes from the next
            auto sheet = std::find_if(m_ent_sheets.begin(), m_ent_sheets.end(), [&](const EntSheet &s) { return s.times == times; });
            if (sheet == m_ent_sheets.end()) {
                EntSheet s;
                s.times = times;
                if (SDL_Surface *clear = SDL_CreateSurface(across * step, down * step, SDL_PIXELFORMAT_RGBA32)) {
                    s.tex = SDL_CreateTextureFromSurface(m_gfx->Renderer(), clear);
                    if (s.tex) SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_BLEND);
                    SDL_DestroySurface(clear);
                }
                sheet = m_ent_sheets.insert(m_ent_sheets.end(), s);
            }
            size_t at = 0;
            while (at < sheet->names.size() && sheet->names[at].first != name) at++;
            const SDL_Rect to{ (int)(at % across) * step, (int)(at / across) * step, side, side };
            if (sheet->tex && at < across * down) {
                if (at == sheet->names.size()) {
                    SDL_Surface *s = EntSurface((std::string(kDir) + "/icons/" + name + ".png").c_str(), times, EntPic::Icon);
                    sheet->names.emplace_back(name, s && s->w == side && s->h == side && SDL_UpdateTexture(sheet->tex, &to, s->pixels, s->pitch));
                    if (s) SDL_DestroySurface(s);
                }
                if (sheet->names[at].second)
                    m_gfx->DrawRegion(sheet->tex, SDL_FRect{ (float)to.x, (float)to.y, (float)side, (float)side },
                                      SDL_FRect{ (float)x, (float)y, 24.0f * px, 24.0f * px }, c);
                return;
            }
        }
        const std::string key = std::string(name) + "@" + std::to_string(times);
        auto it = m_ent_icons.find(key);
        if (it == m_ent_icons.end())
            it = m_ent_icons.emplace(key, EntPixels((std::string(kDir) + "/icons/" + name + ".png").c_str(), times, EntPic::Icon)).first;
        if (it->second) m_gfx->DrawImageTinted(it->second, x, y, 24 * px, 24 * px, c);
    }

    // ---------------------------------------------------------------------------
    // The pieces everything is made of
    // ---------------------------------------------------------------------------
    int Menu::EntWidth(const std::string &s, int pt) {
        if (TTF_Font *f = m_gfx->Face(kFont, pt)) return m_gfx->TextWidth(f, s.c_str());
        return m_gfx->TextWidth(FontSize::Small, s.c_str());
    }
    void Menu::EntText(int x, int y, SDL_Color c, const std::string &s, int pt) {
        if (s.empty()) return;
        if (m_ent_hold) { m_ent_late.push_back({ x, y, c, s, pt }); return; }
        if (TTF_Font *f = m_gfx->Face(kFont, pt)) {
            // The console's own font stands in for Japanese and the like, and is taller.
            TTF_Font *g = m_gfx->Covering(f, s.c_str());
            m_gfx->Text(f, x, y - (g == f ? 0 : (m_gfx->LineHeight(g) - pt) / 2), c, s.c_str());
        } else m_gfx->Text(FontSize::Small, x, y, c, s.c_str());
    }
    void Menu::EntRelease() {
        m_ent_hold = false;
        std::stable_sort(m_ent_late.begin(), m_ent_late.end(), [](const EntLate &a, const EntLate &b) { return a.pt < b.pt; });
        for (const EntLate &l : m_ent_late) EntText(l.x, l.y, l.c, l.s, l.pt);
        m_ent_late.clear();
    }
    std::string Menu::EntFit(const std::string &s, int w, int pt) {
        if (w <= 0) return {};
        if (EntWidth(s, pt) <= w) return s;
        size_t lo = 0, hi = s.size();
        while (lo < hi) {
            size_t mid = (lo + hi + 1) / 2;
            while (mid > lo && ((unsigned char)s[mid] & 0xC0) == 0x80) mid--;
            if (mid == lo) break;
            if (EntWidth(s.substr(0, mid) + "..", pt) <= w) lo = mid; else hi = mid - 1;
        }
        while (lo > 0 && ((unsigned char)s[lo] & 0xC0) == 0x80) lo--;
        return s.substr(0, lo) + "..";
    }
    // A broken line: one dash per letter cell, some of them missing.
    void Menu::EntDashes(int x, int y, int w, int seed, float keep) {
        static std::vector<SDL_Rect> r;
        r.clear();
        for (int i = 0; i < w / kCw; i++)
            if (Chance((u32)i, (u32)seed) < keep) {
                if (!r.empty() && r.back().x + r.back().w == x + i * kCw) r.back().w += kCw;
                else r.push_back({ x + i * kCw, y, kCw, kPx });
            }
        if (!r.empty()) m_gfx->FillRects(r.data(), (int)r.size(), m_hud.faint);
    }
    // A scrap of terminal: black, its top edge a broken line.
    void Menu::EntScrap(int x, int y, int w, int h, int seed, bool floating) {
        m_gfx->FillRect(x, y, w, h, m_hud.box);
        EntDashes(x, y, w, seed);
        if (floating) EntDashes(x, y + h - kPx, w, seed + 40);
    }
    void Menu::EntFrame(int x, int y, int w, int h, int px, SDL_Color c) {
        const SDL_Rect r[4] = { { x, y, w, px }, { x, y + h - px, w, px }, { x, y + px, px, h - 2 * px }, { x + w - px, y + px, px, h - 2 * px } };
        m_gfx->FillRects(r, 4, c);
    }
    // Black letters in a red box, or in a pale one. Returns its width.
    int Menu::EntTitle(int x, int y, const std::string &s, bool plain, int max_w, int pt) {
        const std::string t = EntFit(s, max_w - pt / 2, pt);
        const int w = EntWidth(t, pt) + pt / 2;
        m_gfx->FillRect(x, y, w, pt + 2, plain ? m_hud.focus : m_hud.hot);
        EntText(x + pt / 4, y + 1, plain ? m_hud.focusText : m_hud.hotText, t, pt);
        return w;
    }
    // [#####-----], a cell a letter. Returns its width. v < 0: the stars that run while there is no amount.
    int Menu::EntMeter(int x, int y, float v, int cells) {
        const int n = v < 0 ? 0 : Filled(v, cells);
        EntText(x, y, m_hud.text, "[");
        if (v < 0) {
            const int span = std::max(1, cells - 3), at = (int)(Secs() / 0.125) % (2 * span);
            EntText(x + kCw * (1 + (at < span ? at : 2 * span - at)), y, m_hud.hot, "***");
        } else {
            if (n) EntText(x + kCw, y, m_hud.pale, std::string((size_t)n, '#'));
            if (n < cells) EntText(x + kCw * (1 + n), y, m_hud.faint, std::string((size_t)(cells - n), '-'));
        }
        EntText(x + kCw * (cells + 1), y, m_hud.text, "]");
        return kCw * (cells + 2);
    }
    // A row one can pick: "> name        value"; picked, a pale box with black letters.
    void Menu::EntChoice(int x, int y, int w, int h, const std::string &name, const std::string &value, bool lit, bool danger, int pt) {
        const int cw = pt / 2, ty = y + (h - pt) / 2;
        if (lit) m_gfx->FillRect(x, y, w, h, danger ? m_hud.hot : m_hud.focus);
        const SDL_Color ink = lit ? (danger ? m_hud.hotText : m_hud.focusText) : m_hud.text;
        if (lit) EntText(x + cw / 2, ty, ink, ">", pt);
        const std::string v = value.empty() ? value : EntFit(value, w / 2 - 2 * cw, pt);
        const int vw = v.empty() ? 0 : EntWidth(v, pt);
        EntText(x + 2 * cw, ty, ink, EntFit(name, w - 3 * cw - (vw ? vw + cw : 0), pt), pt);
        if (vw) EntText(x + w - cw - vw, ty, lit ? ink : m_hud.pale, v, pt);
    }
    // A row with a picture before its name: a file, a track, a program.
    void Menu::EntLine(const SDL_Rect &r, const std::string &name, const std::string &value, bool lit,
                       const char *icon, SDL_Texture *art, bool marked) {
        if (lit) m_gfx->FillRect(r.x, r.y, r.w, r.h, m_hud.focus);
        const SDL_Color ink = lit ? m_hud.focusText : marked ? m_hud.hot : m_hud.text;
        int x = r.x + kCw;
        if (art) { m_gfx->DrawImage(art, x, r.y + (r.h - 64) / 2, 64, 64); x += 64 + kCw; }
        else if (icon && r.h > 64) { EntIcon(icon, x + (64 - kSysIcon) / 2, r.y + (r.h - kSysIcon) / 2, kPx, ink); x += 64 + kCw; }
        else if (icon) { if (*icon) EntIcon(icon, x, r.y + (r.h - 24) / 2, 1, ink); x += 24 + kCw; }
        const int vw = value.empty() ? 0 : EntWidth(value), right = r.x + r.w - kCw;
        EntText(x, r.y + (r.h - kBig) / 2, ink, EntFit(name, right - x - (vw ? vw + 2 * kCw : 0), kBig), kBig);
        if (vw) EntText(right - vw, r.y + (r.h - kCh) / 2, lit ? ink : m_hud.dim, value);
    }
    // One key of the on-screen keyboard. `on`: held down, as Shift is.
    void Menu::EntKey(int x, int y, int w, int h, const std::string &label, bool lit, bool on) {
        if (lit || on) m_gfx->FillRect(x, y, w, h, lit ? m_hud.focus : m_hud.hot);
        else if (label.size() > 1) EntFrame(x, y, w, h, 1, m_hud.dim);
        const std::string l = label.size() > 1 ? EntFit(Lower(label), w - kCw, kBig) : label;
        const int pt = label.size() > 1 ? kBig : 28;
        EntText(x + (w - EntWidth(l, pt)) / 2, y + (h - pt) / 2, lit ? m_hud.focusText : on ? m_hud.hotText : m_hud.text, l, pt);
    }
    void Menu::EntCaret(int x, int y, int pt) {
        if (std::fmod(Secs(), 1.06) < 0.53) m_gfx->FillRect(x, y, pt / 2, pt, m_hud.pale);
    }
    void Menu::EntPanel(int x, int y, int w, int h, const std::string &title) {
        m_gfx->FillRect(x, y, w, h, m_hud.box);
        EntFrame(x, y, w, h, kPx, m_hud.dim);
        EntTitle(x + 2 * kCw, y - (kCh + 2) / 2 + 1, Lower(title), true, w - 4 * kCw);
    }
    // A scrap tears into place when it opens: for a few steps its lines stand
    // shifted against each other. `id` is the piece, `key` what it shows.
    void Menu::EntTorn(const char *id, u64 key, const SDL_Rect &r, const std::function<void(int)> &draw) {
        auto &t = m_ent_torn[id];
        const u64 now = armGetSystemTick();
        // Shown again after an absence counts as opening too.
        if (t.key != key || (now - t.seen) * 1000 / armGetSystemTickFreq() > 250) { t.key = key; t.since = now; }
        t.seen = now;
        const int step = (int)((now - t.since) * 1000 / armGetSystemTickFreq() / 36), left = 4 - step;
        if (left <= 0) { draw(0); return; }
        constexpr int bands = 6;
        for (int i = 0; i < bands; i++) {
            const int y0 = r.y + r.h * i / bands, y1 = r.y + r.h * (i + 1) / bands;
            const float c = Chance((u32)(i + step * bands), (u32)(key % 997) + 3) - 0.5f;
            const SDL_Rect clip{ std::max(0, r.x - 80), y0, std::min(gfx::Gfx::Width, r.w + 160), y1 - y0 };
            m_gfx->FxClose();
            SDL_SetRenderClipRect(m_gfx->Renderer(), &clip);
            draw((int)std::lround(c * 2 * left) * kCw / 2);
        }
        m_gfx->FxClose();
        SDL_SetRenderClipRect(m_gfx->Renderer(), nullptr);
    }

    // ---------------------------------------------------------------------------
    // The backdrop, the bar, the legend
    // ---------------------------------------------------------------------------
    void Menu::DrawEntropyBackdrop() {
        const EntTheme &et = EntThemes()[EntThemeAt()];
        const auto &skies = EntSkyList();
        const std::string sky = skies.empty() ? "" : skies[EntSkyAt(skies)];
        const bool split = SplitView(), themed = split || sky == kThemeSky;   // split: it is there already
        if (!themed && m_wallpaper_theme != -1) FreeThemeBackdrop();   // left from a screen that shows the theme's
        const std::string key = m_hud_key + "/" + sky;
        if (!split && m_ent_bg_key != key) {
            if (m_ent_bg) m_gfx->FreeImage(m_ent_bg);
            const int times = std::max(1, (int)std::lround(kPx * m_gfx->TextScale()));
            const bool own = std::find(et.pictures.begin(), et.pictures.end(), sky) != et.pictures.end();
            m_ent_bg = themed ? nullptr : own ? m_gfx->LoadWallpaper((et.dir + sky).c_str())
                     : sky.empty() ? nullptr : EntPixels((std::string(kDir) + "/sky/" + sky + ".png").c_str(), times, EntPic::Sky);
            m_ent_bg_key = key;
        }
        // Not under a wallpaper that hides all of it, nor under the theme's gradient.
        SDL_BlendMode bm = SDL_BLENDMODE_BLEND;
        if (m_ent_bg) SDL_GetTextureBlendMode(m_ent_bg, &bm);
        if (!themed && bm != SDL_BLENDMODE_NONE) m_gfx->FillRect(0, 0, gfx::Gfx::Width, gfx::Gfx::Height, m_hud.box);
        if (themed && !split) {   // the theme as it is, not in this layout's version of it
            const Theme *mine = m_theme.Overridden();
            m_theme.Override(nullptr);
            DrawThemeBackdrop();
            m_theme.Override(mine);
        }
        if (m_ent_bg && !split) m_gfx->DrawCover(m_ent_bg);
        // Off the main screen everything stands in one terminal window.
        if (m_screen != Screen::Main) {
            const SDL_Rect w = EntWindow();
            EntTorn("window", 1 + (u64)m_screen, w, [&](int dx) {
                m_gfx->FillRect(w.x + dx, w.y, w.w, w.h, m_hud.box);
                EntFrame(w.x + dx, w.y, w.w, w.h, kPx, m_hud.hot);
            });
        }
    }
    // Discord's screen fills more of the width than the others do.
    SDL_Rect Menu::EntWindow() const {
        if (m_screen == Screen::Discord) return { 8, kWinY, gfx::Gfx::Width - 16, kHintBarY - 1 - kWinY };
        return { kWinX, kWinY, SplitView() ? kSplitX - kWinX : kWinW, kWinH };
    }
    void Menu::DrawEntropyHeader(const char *title) {
        const int W = gfx::Gfx::Width, ty = kBarY + (kBarH - kCh) / 2;
        // Left: the galaxy, turning, and whose console it is.
        if (!m_ent_logo) m_ent_logo = EntPixels((std::string(kDir) + "/logo.png").c_str(), std::max(1, (int)std::lround(m_gfx->TextScale())), EntPic::Sprite);
        const std::string who = EntFit(m_nickname, 300);
        const int name_w = EntWidth(who) + 2 * kCw;
        EntScrap(kEdge, kBarY, kCw + 28 + kCw + name_w + kCw, kBarH, 3);
        if (m_ent_logo) {
            const float fw = m_ent_logo->w / 16.0f, at = (float)((int)(Secs() / 0.09) % 16);
            m_gfx->DrawRegion(m_ent_logo, SDL_FRect{ at * fw, 0, fw, (float)m_ent_logo->h },
                              SDL_FRect{ (float)(kEdge + kCw), (float)(kBarY + 2), 28, 28 });
        }
        const int nx = kEdge + kCw + 28 + kCw;
        m_gfx->FillRect(nx, kBarY + kPx, name_w, kBarH - 2 * kPx, m_hud.focus);
        EntText(nx + kCw, ty, m_hud.focusText, who);

        // Right: network, battery, the day and the time, as the desktop's bar writes them.
        NetPoll();
        const time_t t = time(nullptr);
        struct tm tm_now;
        localtime_r(&t, &tm_now);
        char clock[48], batt[16];
        strftime(clock, sizeof(clock), "%a %e %b  %H:%M", &tm_now);
        const u32 charge = sys::BatteryPercent();
        snprintf(batt, sizeof(batt), sys::Charging() ? "+%lu%%" : "%lu%%", (unsigned long)charge);
        const int cw = EntWidth(clock), bw = EntWidth(batt), mw = kCw * 12;
        const int usb = m_usb.connected ? EntWidth("usb") + 2 * kCw : 0;
        const int w = 2 * kCw + usb + 24 + 2 * kCw + mw + kCw + bw + 2 * kCw + cw + 2 * kCw;
        int x = W - kEdge - w;
        EntScrap(x, kBarY, w, kBarH, 11);
        x += 2 * kCw;
        if (usb) { EntText(x, ty, m_hud.hot, "usb"); x += usb; }
        EntIcon("wifi", x, kBarY + (kBarH - 24) / 2, 1, m_ent_online ? m_hud.text : m_hud.faint);
        x += 24 + 2 * kCw;
        x += EntMeter(x, ty, charge / 100.0f, 10) + kCw;
        EntText(x, ty, charge <= 15 && !sys::Charging() ? m_hud.bad : m_hud.text, batt);
        x += bw + 2 * kCw;
        EntText(x, ty, m_hud.text, clock);

        // A window carries its name on its top edge.
        if (m_screen != Screen::Main && title && *title)
            EntTitle(kWinX + 2 * kCw, kWinY - (kCh + 2) / 2 + 1, Lower(title), false, EntWindow().w - 4 * kCw);
    }
    // [a] open  [x] options: the button in a thin outline, then what it does.
    void Menu::EntropyHintSegs(std::initializer_list<HintSeg> segs) {
        if (m_dialog != Dialog::None && !DialogIsNotice() && !m_dialog_legend) return;
        auto cap = [](const char *n) -> std::string {
            const std::string s = n;
            return s == "plus" ? "+" : s == "minus" ? "-" : s == "up" ? "\u2191" : s == "down" ? "\u2193" : s == "left" ? "\u2190"
                 : s == "right" ? "\u2192" : s == "dpad" ? "\u2190\u2191\u2193\u2192" : s == "rstick" ? "rs" : s;
        };
        int w = 2 * kCw, between = 2 * kCw;
        auto width = [&](const HintSeg &seg) {
            int n = 0;
            for (const char *i : seg.icons) n += EntWidth(cap(i)) + kCw + kCw / 2;
            return n + EntWidth(Lower(T(seg.label)));
        };
        for (const HintSeg &s : segs) w += width(s);
        const int gaps = std::max(0, (int)segs.size() - 1), room = gfx::Gfx::Width - 2 * kEdge;
        if (gaps && w + gaps * between > room) between = std::max(kCw / 2, (room - w) / gaps);
        w += gaps * between;
        // The HOME Menu's corner: bottom right, under the window's edge.
        int x = gfx::Gfx::Width - kEdge - w;
        const int ty = kHintBarY + (kBarH - kCh) / 2;
        EntScrap(x, kHintBarY, w, kBarH, 21);
        x += kCw;
        const bool held = m_ent_hold;      // the outlines, and then all the letters
        m_ent_hold = true;
        for (const HintSeg &seg : segs) {
            const int x0 = x;
            const char *last = "";
            for (const char *i : seg.icons) {
                const std::string c = cap(i);
                const int bw = EntWidth(c) + kCw;
                EntFrame(x, ty, bw, kCh, 1, m_hud.dim);
                EntText(x + kCw / 2, ty, m_hud.pale, c);
                HintButton(i, x, bw, ty);
                x += bw + kCw / 2;
                last = i;
            }
            const std::string l = Lower(T(seg.label));
            EntText(x, ty, m_hud.text, l);
            const int lw = EntWidth(l);
            if (*last) HintButton(last, seg.icons.size() == 1 ? x0 : x, x + lw - (seg.icons.size() == 1 ? x0 : x), ty);
            x += lw + between;
        }
        if (!held) EntRelease();
    }
    void Menu::DrawEntropyBack() {
        for (const auto &h : m_hint_hits) if (h.id == (int)Btn::B) return;   // the legend has it already
        const std::string l = Lower(T("Back"));
        const int ty = kHintBarY + (kBarH - kCh) / 2;
        EntScrap(kEdge, kHintBarY, 2 * kCw + kCw * 2 + kCw / 2 + EntWidth(l), kBarH, 27);
        EntFrame(kEdge + kCw, ty, 2 * kCw, kCh, 1, m_hud.dim);
        EntText(kEdge + kCw + kCw / 2, ty, m_hud.pale, "b");
        EntText(kEdge + kCw + 2 * kCw + kCw / 2, ty, m_hud.text, l);
    }

    // ---------------------------------------------------------------------------
    // The main screen
    // ---------------------------------------------------------------------------
    // The system row: as wide as it needs, closer together when there is much of it.
    void Menu::EntSysPlace(int &x0, int &pitch) const {
        const int n = std::max(1, (int)m_home_row[1].size());
        pitch = std::min(kSys + 24, (gfx::Gfx::Width - 2 * kEdge) / n);
        x0 = (gfx::Gfx::Width - ((n - 1) * pitch + kSys)) / 2;
    }
    int Menu::EntItemAt(int x, int y) const {
        if (y >= kTileY - 30 && y < kTileY + kTile + 30) {
            const float f = (x - kTileX) / (float)kPitch + m_home_scroll;
            const int i = (int)std::floor(f);
            return i >= 0 && i < (int)m_home_row[0].size() && f - i < (kTile + kLip) / (float)kPitch ? m_home_row[0][i] : -1;
        }
        if (y >= kSysY - 12 && y < kSysY + kSys + 34) {
            int x0, pitch;
            EntSysPlace(x0, pitch);
            const int i = (int)std::floor((x - x0 + (pitch - kSys) / 2) / (float)pitch);
            return i >= 0 && i < (int)m_home_row[1].size() ? m_home_row[1][i] : -1;
        }
        return -1;
    }
    void Menu::DrawMainEntropy() {
        HomeRows();
        if (m_items.empty() || (m_home_row[0].empty() && m_home_row[1].empty())) {
            DrawTopBar(nullptr);
            EntScrap((gfx::Gfx::Width - 600) / 2, 320, 600, 150, 5, true);
            DrawMainEmpty();
            return;
        }
        int row, at;
        HomeFollow(row, at);
        const int n = (int)m_home_row[0].size();

        m_ent_hold = true;
        DrawTopBar(nullptr);
        // Large enough to be drawn as they are: every pixel of a picture is a whole number of the screen's.
        m_icons.SetScale(EntArtSize(kTile));
        m_hb_icons.SetScale(EntArtSize(kTile));

        // Games. The one picked last, over its neighbours.
        const int side = kTile + 2 * kLip, y = kTileY, py = y - kLip;
        auto left = [&](int i) { return kTileX + (int)std::lround(((float)i - m_home_scroll) * kPitch); };
        auto picture = [&](int i) {
            const MenuItem &it = m_items[m_home_row[0][i]];
            const int x = left(i);
            SDL_Texture *art = it.kind == ItemKind::Collection ? nullptr : ItemArt(it);
            if (art) {
                const float a = it.kind == ItemKind::Homebrew && !HbCustomIcon(it) ? m_hb_icons.Stretch(it.hb_icon) : 1.0f;
                const int w = a > 0 && a < 1 ? (int)(kTile * a) : kTile, h = a > 1 ? (int)(kTile / a) : kTile;
                m_gfx->DrawImage(art, x + (kTile - w) / 2, y + (kTile - h) / 2, w, h);
            } else {
                m_gfx->FillRect(x, y, kTile, kTile, m_hud.well);
                if (ArtComing(it)) return;
                EntIcon(IconName(it.kind), x + (kTile - 96) / 2, y + (kTile - 96) / 2 - 16, 4, m_hud.dim);
                const std::string name = EntFit(it.name, kTile - 2 * kCw);
                EntText(x + (kTile - EntWidth(name)) / 2, y + kTile - 60, m_hud.text, name);
            }
        };
        auto edge = [&](int i, bool sel) {
            const MenuItem &it = m_items[m_home_row[0][i]];
            const int x = left(i), px = x - kLip;
            if (sel) EntFrame(px, py, side, side, 2 * kPx, m_hud.focus);
            else     EntDashes(px, py, side, 31 + i);
            // On the picture's lower edge: what it is doing.
            const bool running = it.app_id != 0 && it.app_id == m_suspended;
            if (running) EntTitle(x + kCw, y + kTile - kCh - 2 - kCw, Lower(T("Running")), false, kTile - 2 * kCw);
        };
        // Everything of one sort together: the console draws that in one go.
        const int first = std::max(0, (int)m_home_scroll - 1), last = std::min(n - 1, (int)m_home_scroll + kShown + 1);
        for (int i = first; i <= last; i++) m_gfx->FillRect(left(i) - kLip, py, side, side, m_hud.box);
        for (int i = first; i <= last; i++) picture(i);
        for (int i = first; i <= last; i++) if (row != 0 || i != at) edge(i, false);
        HomeAhead(first, last);
        if (row == 0 && n > 0) {
            const MenuItem &it = m_items[m_cursor];
            const int x = left(at) - kLip, y = py;
            edge(at, true);
            LaunchMark({ x, y, side, side });
            EntPlateName(x, y, it.name);
            // And under it, what is known of it.
            std::vector<std::pair<std::string, std::string>> facts;
            if (it.kind == ItemKind::Game) {
                if (const play::PlayInfo *pi = Play(it.app_id); pi && pi->seconds > 0) {
                    facts.push_back({ Lower(T("Played")), play::FormatPlaytime(pi->seconds) });
                    facts.push_back({ Lower(T("Last")), Lower(play::FormatLastPlayed(pi->last_played)) });
                }
                if (it.is_gamecard)  facts.push_back({ "", Lower(T("Game card")) });
                if (it.needs_update) facts.push_back({ "", Lower(T("Update available")) });
            }
            if (!facts.empty() && !Launching()) {   // the launch counts there
                int w = 2 * kCw;
                for (const auto &f : facts) w += (f.first.empty() ? 0 : EntWidth(f.first) + kCw) + EntWidth(f.second) + 2 * kCw;
                w -= 2 * kCw;
                int fx = std::clamp(x, kEdge, gfx::Gfx::Width - kEdge - w);
                const int fy = y + side + kCw;
                EntScrap(fx, fy, w, kCh + 8, 17);
                fx += kCw;
                for (const auto &f : facts) {
                    if (!f.first.empty()) { EntText(fx, fy + 4, m_hud.dim, f.first); fx += EntWidth(f.first) + kCw; }
                    EntText(fx, fy + 4, m_hud.pale, f.second);
                    fx += EntWidth(f.second) + 2 * kCw;
                }
            }
        }

        // The system's own entries.
        int x0, pitch;
        EntSysPlace(x0, pitch);
        for (int i = 0; i < (int)m_home_row[1].size(); i++) {
            const MenuItem &it = m_items[m_home_row[1][i]];
            const bool sel = row == 1 && i == at;
            const int x = x0 + i * pitch;
            m_gfx->FillRect(x, kSysY, kSys, kSys, sel ? m_hud.focus : m_hud.box);
            if (!sel) { EntDashes(x, kSysY, kSys, 51 + i); continue; }
            const std::string name = Lower(it.name);
            const int w = EntWidth(name) + kCw;
            EntTitle(std::clamp(x + (kSys - w) / 2, kEdge, gfx::Gfx::Width - kEdge - w), kSysY + kSys + kCw, name, true, w);
        }
        for (int i = 0; i < (int)m_home_row[1].size(); i++)
            EntIcon(IconName(m_items[m_home_row[1][i]].kind), x0 + i * pitch + (kSys - kSysIcon) / 2, kSysY + (kSys - kSysIcon) / 2,
                    kPx, row == 1 && i == at ? m_hud.focusText : m_hud.text);

        if (m_show_counter && row == 0) {   // where in the row, bottom left
            char c[32];
            snprintf(c, sizeof(c), "%d/%d", at + 1, n);
            EntScrap(kEdge, kHintBarY, EntWidth(c) + 2 * kCw, kBarH, 25);
            EntText(kEdge + kCw, kHintBarY + (kBarH - kCh) / 2, m_hud.dim, c);
        }
        if (m_move_mode) DrawStatusHint({ {{"left","right"}, "Move"}, {{"a"}, "Done"}, {{"b"}, "Cancel"} });
        else             DrawStatusHint({ {{"y"}, "Search"}, {{"x"}, "Options"}, {{"plus"}, "Power"}, {{"a"}, "Open"} });
        DrawFetchStatus();
        EntRelease();
    }
    // A game's name over its plate's top edge, as a window carries its program's.
    void Menu::EntPlateName(int x, int y, const std::string &name) {
        const int nw = std::min(EntWidth(name, kBig) + kBigW, gfx::Gfx::Width - 2 * kEdge);
        EntTitle(std::min(x + 2 * kCw, gfx::Gfx::Width - kEdge - nw), y - kBig + 4, name, true, nw, kBig);
    }
    // Launching: the desktop goes out in the wallpaper's own weave, a letter's
    // width a cell, from its edges in to the plate. That stays with its name and
    // a meter, and then goes the same way.
    void Menu::DrawEntropyLaunch(float t) {
        static constexpr Uint8 kBayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
        constexpr int cols = gfx::Gfx::Width / kCw, rows = gfx::Gfx::Height / kCw;
        const SDL_Rect &p = m_launch_from;
        const float wipe = std::min(1.0f, t / 0.62f), gone = std::clamp((t - 0.86f) / 0.14f, 0.0f, 1.0f);
        std::vector<SDL_Rect> cells;
        cells.reserve(cols * rows / 2);
        for (int cy = 0; cy < rows; cy++) {
            const int y = cy * kCw, dy = std::max({ p.y - y - kCw + 1, 0, y - p.y - p.h + 1 });
            bool open = false;   // the run of cells before this one goes on
            for (int cx = 0; cx < cols; cx++) {
                const int x = cx * kCw, dx = std::max({ p.x - x - kCw + 1, 0, x - p.x - p.w + 1 });
                const float weave = (kBayer[cy & 3][cx & 3] + 0.5f) / 16.0f;
                const bool out = dx == 0 && dy == 0 ? gone > weave
                               : (1.0f - std::min(1.0f, std::hypot((float)dx, (float)dy) / 900.0f)) * 0.7f + weave * 0.3f < wipe;
                if (out && open) cells.back().w += kCw;
                else if (out)    cells.push_back({ x, y, kCw, kCw });
                open = out;
            }
        }
        if (m_return_pic) m_gfx->DrawPieces(m_return_pic, cells.data(), (int)cells.size());
        else if (!cells.empty()) m_gfx->FillRects(cells.data(), (int)cells.size(), SDL_Color{ 0, 0, 0, 255 });
        if (gone > 0.0f || m_return != Return::Off) return;   // nothing is loading on the way back
        EntPlateName(p.x, p.y, m_items[m_cursor].name);
        constexpr int marks = 25;   // with its brackets as wide as the plate
        EntScrap(p.x, p.y + p.h + kCw, (marks + 2) * kCw, kCh + 8, 17);
        EntMeter(p.x, p.y + p.h + kCw + 4, std::min(1.0f, t / 0.82f), marks);
    }
    // An open folder or a search, said between the bar's two scraps.
    void Menu::DrawEntropyFilter(const std::string &what, const std::string &back) {
        const std::string l = Lower(back), w = EntFit(what, 420);
        const int ww = EntWidth(w), lw = EntWidth(l), full = ww + lw + 4 * kCw;
        const int x = kTileX - kLip, y = kBarY + kBarH + kCw + 2;
        EntScrap(x, y, full, kCh + 8, 13);
        EntText(x + kCw, y + 4, m_hud.pale, w);
        EntText(x + 3 * kCw + ww, y + 4, m_hud.dim, l);
        HintButton("b", x, full, y + 4);
    }

    // The box art on its way in: bottom left, clear of the counter and the legend.
    void Menu::DrawEntropyFetch(const std::string &line, float frac) {
        const int x = kEdge + 13 * kCw, ty = kHintBarY + (kBarH - kCh) / 2;
        const std::string l = EntFit(line, 400);
        EntScrap(x, kHintBarY, 2 * kCw + (frac > 1 ? 0 : 13 * kCw) + EntWidth(l), kBarH, 29);
        EntText(x + kCw + (frac > 1 ? 0 : EntMeter(x + kCw, ty, frac, 10) + kCw), ty, m_hud.dim, l);
    }

    // ---------------------------------------------------------------------------
    // Lists and pop-ups
    // ---------------------------------------------------------------------------
    namespace {
        // The first row shown. A terminal scrolls by lines, never by half of one.
        int TopRow(float scroll, int n, int rows) {
            return std::clamp((int)std::lround(scroll - (rows - 1) / 2.0f), 0, std::max(0, n - rows));
        }
    }
    int Menu::EntListRowAt(int y, float scroll, int rows) const {
        if (y < kRowY || y >= kRowY + PageRows(kRows) * kLineH) return -1;
        return TopRow(scroll, rows, PageRows(kRows)) + (y - kRowY) / kLineH;
    }
    void Menu::DrawCarouselEntropy(const std::vector<std::string> &labels, const std::vector<std::string> &values,
                                   int cursor, float &scroll_pos) {
        const int n = (int)labels.size();
        scroll_pos += (cursor - scroll_pos) * 0.45f;
        if (std::abs(cursor - scroll_pos) < 0.05f) scroll_pos = (float)cursor;
        // Names stay as they are written; only our own words go lowercase.
        const bool names = m_screen == Screen::Network || m_screen == Screen::Bluetooth || m_screen == Screen::Payloads ||
                           m_screen == Screen::Fonts || m_screen == Screen::Files || m_screen == Screen::Homebrew ||
                           m_screen == Screen::MetroGames || m_screen == Screen::MiiPicker || m_screen == Screen::Widgets || m_screen == Screen::Themes;
        const std::string theme = m_screen == Screen::Theming ? EntThemeName() : std::string();
        const int page = PageRows(kRows), top = TopRow(scroll_pos, n, page), bar = n > page ? 2 * kCw : 0;
        const int ww = EntWindow().w, x = kWinX + kCw, w = ww - 2 * kCw - bar;
        for (int i = top; i < std::min(n, top + page); i++) {
            const std::string v = i < (int)values.size() ? values[i] : std::string();
            EntChoice(x, kRowY + (i - top) * kLineH, w, kLineH, names ? labels[i] : Lower(labels[i]),
                      names || (v == theme && labels[i] == T("Entropy theme")) ? v : Lower(v), i == cursor, MarkAt(i).danger, kBig);
            if (MarkAt(i).swatch)
                LkSwatch(x + w - kBigW - EntWidth(v, kBig) - kBigW - 54, kRowY + (i - top) * kLineH + kLineH / 2, MarkAt(i).col,
                         i == cursor ? m_hud.focusText : m_hud.text, 255);
        }
        if (bar) {   // where in the list, down the right side
            const int bx = kWinX + ww - 2 * kCw, h = page * kLineH, th = std::max(kLineH, h * page / n);
            m_gfx->FillRect(bx, kRowY, kPx, h, m_hud.faint);
            m_gfx->FillRect(bx - kPx, kRowY + (h - th) * top / std::max(1, n - page), 3 * kPx, th, m_hud.hot);
        }
    }
    void Menu::DrawEntropyOptions() {
        const int n = (int)m_options.size();
        constexpr int w = 560;
        const int vis = RowsThatFit(n, 80, kPopRow), first = FirstRow(m_options_cursor, vis, n);
        const int h = vis * kPopRow + 4 * kCw, x = (gfx::Gfx::Width - w) / 2, y = (gfx::Gfx::Height - h) / 2;
        const bool own = m_options_sub == Sub_Profile || (m_options_sub == Sub_None && m_cursor < (int)m_items.size() && UpperRow(m_items[m_cursor].kind));
        const std::string title = own ? OptionsTitle() : Lower(OptionsTitle());
        for (int k = 0; k < vis; k++) PopupRow(first + k, x, y + 2 * kCw + k * kPopRow, w, kPopRow);
        EntTorn("options", 1 + (u64)m_options_sub, { x, y - kCh, w, h + kCh }, [&](int dx) {
            m_gfx->FillRect(x + dx, y, w, h, m_hud.box);
            EntFrame(x + dx, y, w, h, kPx, m_hud.dim);
            EntTitle(x + dx + 2 * kCw, y - (kCh + 2) / 2 + 1, title, true, w - 4 * kCw);
            for (int k = 0; k < vis; k++) {
                const int i = first + k;
                const bool danger = m_options[i].action == OptUninstall || m_options[i].action == OptCollDelete;
                EntChoice(x + dx + kCw, y + 2 * kCw + k * kPopRow, w - 2 * kCw, kPopRow, Lower(m_options[i].label), "",
                          i == m_options_cursor, danger, kBig);
            }
        });
    }
    void Menu::DrawEntropyDialog() {
        constexpr int w = 760;
        const std::string title = m_dialog_title.empty() ? std::string(T("Close running application?")) : m_dialog_title;
        const std::vector<std::string> lines = m_dialog_note.empty() ? std::vector<std::string>()
            : wrap::Lines(m_dialog_note, [&](const std::string &l) { return EntWidth(l) <= w - 6 * kCw; }, 14);
        const std::vector<std::string> head =
            wrap::Lines(title, [&](const std::string &l) { return EntWidth(l, kBig) <= w - 6 * kCw; }, 3);
        const int nopts = DialogIsNotice() ? 1 : 2;
        const int textH = (int)head.size() * (kBig + 6) + (lines.empty() ? 0 : kCw + (int)lines.size() * (kCh + 6));
        const int h = 3 * kCw + textH + 2 * kCw + nopts * kPopRow + 2 * kCw;
        const int x = (gfx::Gfx::Width - w) / 2, y = (gfx::Gfx::Height - h) / 2;
        const int oy = y + 3 * kCw + textH + 2 * kCw;
        for (int i = 0; i < nopts; i++) PopupRow(i, x, oy + i * kPopRow, w, kPopRow);
        EntTorn("dialog", 1 + (u64)m_dialog, { x, y - kCh, w, h + kCh }, [&](int dx) {
            m_gfx->FillRect(x + dx, y, w, h, m_hud.box);
            EntFrame(x + dx, y, w, h, kPx, m_hud.hot);
            EntTitle(x + dx + 2 * kCw, y - (kCh + 2) / 2 + 1, "slaunch", false, w - 4 * kCw);
            int ty = y + 3 * kCw;
            for (const std::string &l : head) { EntText(x + dx + 3 * kCw, ty, m_hud.pale, l, kBig); ty += kBig + 6; }
            if (!lines.empty()) ty += kCw;
            for (const std::string &l : lines) { EntText(x + dx + 3 * kCw, ty, m_hud.text, l); ty += kCh + 6; }
            EntDashes(x + dx + 2 * kCw, oy - kCw, w - 4 * kCw, 34, 0.8f);
            const char *opts[2] = { nopts == 1 ? T("OK") : T("Yes"), T("No") };
            for (int i = 0; i < nopts; i++)
                EntChoice(x + dx + kCw, oy + i * kPopRow, w - 2 * kCw, kPopRow, Lower(opts[i]), "", i == m_dialog_cursor, false, kBig);
        });
        if (nopts == 2) {
            m_dialog_legend = true;
            DrawHint({ {{"up","down"}, "Choose"}, {{"a"}, "Confirm"}, {{"b"}, "Cancel"} });
            m_dialog_legend = false;
        }
    }
    // A notice, top right under the bar, with who says it over its edge.
    void Menu::DrawEntropyToast() {
        const std::string s = EntFit(m_status, 760);
        const int w = std::max(kCw * 30, EntWidth(s) + 4 * kCw), h = 3 * kCw + kCh;
        const int x = gfx::Gfx::Width - kEdge - w, y = kBarY + kBarH + 2 * kCw;
        EntTorn("toast", m_status_tick, { x, y - kCh, w, h + kCh }, [&](int dx) {
            m_gfx->FillRect(x + dx, y, w, h, m_hud.box);
            EntDashes(x + dx, y, w, 41, 0.36f);
            EntDashes(x + dx, y + h - kPx, w, 81);
            EntTitle(x + dx + 2 * kCw, y - (kCh + 2) / 2 + 1, "slaunch", true, w - 4 * kCw);
            EntText(x + dx + 2 * kCw, y + kCw * 3 / 2 + 1, m_hud.pale, s);
        });
    }
    // The updater: what it is doing, how far it is, what is left.
    void Menu::DrawEntropyProgress(const std::string &title, const std::string &line, const std::string &sub, float frac, bool busy, bool failed) {
        constexpr int cells = 48, w = (cells + 2) * kCw + 6 * kCw + 6 * kCw, h = 9 * kCh;
        const int x = (gfx::Gfx::Width - w) / 2, y = (gfx::Gfx::Height - h) / 2, tx = x + 3 * kCw;
        m_gfx->FillRect(x, y, w, h, m_hud.box);
        EntFrame(x, y, w, h, kPx, m_hud.hot);
        EntTitle(x + 2 * kCw, y - (kCh + 2) / 2 + 1, Lower(title), false, w - 4 * kCw);
        const char *state = busy ? "[ .... ]" : failed ? "[FAILED]" : "[  OK  ]";
        EntText(tx, y + 2 * kCh, failed ? m_hud.pale : m_hud.text, state);
        EntText(tx + 9 * kCw, y + 2 * kCh, m_hud.pale, EntFit(m_screen == Screen::Files ? line : Lower(line), w - 15 * kCw));
        const int mw = EntMeter(tx, y + 4 * kCh, busy || frac >= 0 ? frac : 0.0f, cells);
        if (frac >= 0) {
            char p[8];
            snprintf(p, sizeof(p), "%3d%%", (int)std::lround(std::clamp(frac, 0.0f, 1.0f) * 100));
            EntText(tx + mw + kCw, y + 4 * kCh, m_hud.pale, p);
        }
        EntText(tx, y + 6 * kCh, m_hud.dim, EntFit(Lower(sub), w - 6 * kCw));
    }

    // ---------------------------------------------------------------------------
    // The lock: bytes over a darkened sky, the time, a scrap of the log and its prompt
    // ---------------------------------------------------------------------------
    void Menu::DrawEntropyLock() {
        const int W = gfx::Gfx::Width, H = gfx::Gfx::Height;
        const Screen was = m_screen;
        m_screen = Screen::Main;            // the backdrop alone, without a window
        DrawEntropyBackdrop();
        m_screen = was;
        m_gfx->FillRect(0, 0, W, H, WithAlpha(m_hud.box, 194));
        // The dump, spreading from the middle as it locks.
        const SDL_Color ink = Mix(m_hud.box, m_hud.hot, 0.46f);
        const int rows = H / kCh, cols = W / (3 * kCw) + 1;
        const int reach = (int)(std::min(1.0f, (float)(armGetSystemTick() - m_lock_since) / armGetSystemTickFreq() / 0.7f) * (rows / 2 + 1));
        static const char *const digits = "0123456789ABCDEF";
        const int slip = (int)(Secs() / 0.045) % 160;       // now and then a few lines stand askew
        static std::vector<std::string> dump;               // the same bytes every time
        while ((int)dump.size() < rows) {
            std::string l;
            for (int c = 0; c < cols; c++) {
                const int b = (int)(Chance((u32)((int)dump.size() * 64 + c), 5) * 256) & 255;
                l += digits[b >> 4]; l += digits[b & 15]; l += ' ';
            }
            dump.push_back(l);
        }
        for (int r = 0; r < rows; r++) {
            if (std::abs(r - rows / 2) > reach) continue;
            const bool off = slip < 3 && std::abs(r - (int)(Chance((u32)(Secs() / 7.2), 9) * rows)) < 2;
            EntText(off ? (slip * 4 - 4) * kCw : 0, r * kCh, ink, dump[r]);
        }

        const time_t t = time(nullptr);
        struct tm tm_now;
        localtime_r(&t, &tm_now);
        char clock[16], day[32], date[32];
        strftime(clock, sizeof(clock), "%H:%M", &tm_now);
        strftime(day, sizeof(day), "%A", &tm_now);
        strftime(date, sizeof(date), "%e %B", &tm_now);
        // On the grid of the dump, so that the edges cut no byte in half.
        constexpr int w = kCw * 3 * 32, x = kCw * 3 * 5, y = kCh * 8, inset = 2 * kCw;
        const bool setting = m_lock_mode != 0, code = setting || m_lock_hash != 0;
        EntScrap(x, y, w, 6 * kCh, 3);
        const std::string word = Lower(setting ? T("Passcode") : T("Locked"));
        const int big = 4 * kCh, bw = std::min(w / 2, EntWidth(word, big) + 6 * kCw);
        m_gfx->FillRect(x, y, bw, 6 * kCh, m_hud.hot);
        const std::string fit = EntWidth(word, big) + 2 * kCw <= bw ? word : std::string();
        EntText(x + (bw - EntWidth(fit.empty() ? word : fit, fit.empty() ? 2 * kCh : big)) / 2, y + (6 * kCh - (fit.empty() ? 2 * kCh : big)) / 2,
                m_hud.hotText, fit.empty() ? word : fit, fit.empty() ? 2 * kCh : big);
        const int cx = x + bw + 3 * kCw;
        EntText(cx, y + kCh, m_hud.pale, clock, big);
        const int dx = cx + EntWidth(clock, big) + inset;
        EntText(dx, y + 2 * kCh, m_hud.text, Lower(day));
        EntText(dx, y + 3 * kCh, m_hud.text, Lower(date));

        const int ly = y + 7 * kCh, lh = 11 * kCh;
        EntScrap(x, ly, w, lh, 8);
        int ry = ly + kCh;
        auto entry = [&](const char *is, SDL_Color c, const std::string &s) {
            EntText(x + inset, ry, c, is);
            EntText(x + inset + 9 * kCw, ry, m_hud.text, s);
            ry += kCh + 8;
        };
        char b[64];
        const u64 ago = (armGetSystemTick() - m_lock_since) / armGetSystemTickFreq();
        const time_t since = t - (time_t)ago;
        localtime_r(&since, &tm_now);
        strftime(b, sizeof(b), "%H:%M", &tm_now);
        entry("[  OK  ]", m_hud.text, Lower(T("Locked")) + " " + b);
        snprintf(b, sizeof(b), "%lu%%", (unsigned long)sys::BatteryPercent());
        entry("[  OK  ]", m_hud.text, Lower(sys::Charging() ? T("Charging") : T("Battery")) + " " + b);
        EntDashes(x + inset, ry + 4, w - 2 * inset, 21, 0.7f);
        ry += kCh;
        const std::string lu = Lower(T("User")), lp = Lower(T("Passcode"));
        const int lab = std::max(EntWidth(lu), EntWidth(lp)) + kCw;
        EntText(x + inset, ry, m_hud.dim, lu);
        EntText(x + inset + lab, ry, m_hud.dim, ">");
        EntText(x + inset + lab + 2 * kCw, ry, m_hud.text, m_nickname);
        ry += kCh + 8;
        const bool wrong = m_lock_shake && (armGetSystemTick() - m_lock_shake) / (float)armGetSystemTickFreq() < 1.5f;
        if (code) {
            EntText(x + inset, ry, m_hud.dim, lp);
            EntText(x + inset + lab, ry, m_hud.hot, ">");
            const int px = x + inset + lab + 2 * kCw, in = (int)m_lock_in.size();
            EntText(px, ry, m_hud.pale, std::string((size_t)in, '*'));
            if (std::fmod(Secs(), 1.06) < 0.53) m_gfx->FillRect(px + in * kCw, ry, kCw, kCh, m_hud.pale);
            if (wrong) EntText(px + 6 * kCw, ry, m_hud.pale, "[FAILED]");
        }
        ry += kCh + 14;
        const std::string hint = m_lock_mode == 1 ? T("Choose a passcode") : m_lock_mode == 2 ? T("Enter it again")
                               : m_lock_hash ? T("Enter your passcode") : T("Press A to unlock");
        EntText(x + inset, ry, m_hud.dim, EntFit(Lower(setting ? hint + ". " + T("Four presses: the D-pad, X, Y, L or R") : hint), w - 2 * inset));
        if (setting) {
            ry += kCh + 6;
            EntText(x + inset, ry, m_hud.dim, Lower(m_lock_hash ? T("B  Cancel      -  Remove passcode") : T("B  Cancel")));
        }
    }
} // namespace sl::menu::ui
