#pragma once
#include <algorithm>
#include <cctype>
#include <string>

// The boxes games were sold in, by system, for Flow's shelf. No drawing here:
// scripts/qext/test_cases.cpp checks it on a PC.
namespace sl::menu::ui {

    struct GameCase {
        enum Kind {
            Switch,   // the shelf's own box, with the printed wrap
            Keep,     // plastic with the sleeve under a clear cover: DVD, PSP, DS, Mega Drive
            Jewel,    // CD case: a hinge down the left, the booklet beside it
            Carton,   // printed cardboard, art to the edges
        };
        Kind  kind = Switch;
        float w = 105, h = 170, d = 11;      // millimetres
        unsigned char r = 0, g = 0, b = 0;   // the plastic, or the carton's sides
    };

    // The largest box the row has room for: a DVD case's height, a CD case's
    // width. Bigger ones are shrunk whole, so they keep their shape.
    inline constexpr float kCaseMaxW = 142, kCaseMaxH = 190;

    // By the system's name, as RetroArch names its playlists ("Sony - PlayStation
    // 2") or as people write it in shortcuts.txt ("PS2"). Unknown: a Switch box.
    inline GameCase CaseForSystem(const std::string &system) {
        using C = GameCase;
        static constexpr C kCarton { C::Carton, 130, 178, 25, 46, 46, 52 };
        static constexpr C kCd     { C::Jewel,  142, 125, 10, 30, 30, 34 };
        static constexpr C kDvd    { C::Keep,   135, 190, 14, 24, 24, 28 };
        static constexpr C kPcBox  { C::Carton, 190, 235, 40, 46, 46, 52 };
        // Whole words, first match wins: the longer name goes before the one it
        // contains.
        static constexpr struct { const char *words; C box; } kRows[] = {
            { "playstation 2",        kDvd },
            { "ps2",                  kDvd },
            { "playstation 3",        { C::Keep, 135, 172, 14, 84, 88, 98 } },
            { "ps3",                  { C::Keep, 135, 172, 14, 84, 88, 98 } },
            { "playstation portable", { C::Keep, 105, 177, 14, 200, 203, 210 } },
            { "psp",                  { C::Keep, 105, 177, 14, 200, 203, 210 } },
            { "vita",                 { C::Keep, 105, 135, 13, 22, 92, 178 } },
            { "playstation",          kCd },
            { "ps1",                  kCd },
            { "psx",                  kCd },
            { "dreamcast",            { C::Jewel, 142, 125, 10, 205, 206, 212 } },
            { "saturn",               kCd },
            { "mega cd",              kCd },
            { "sega cd",              kCd },
            { "neo geo cd",           kCd },
            { "pc engine",            kCd },
            { "turbografx",           kCd },
            { "pc fx",                kCd },
            { "3do",                  kCd },
            { "cd32",                 kCd },
            { "cd i",                 kCd },
            { "gamecube",             kDvd },
            { "wii u",                { C::Keep, 135, 190, 14, 0, 140, 196 } },
            { "wii",                  { C::Keep, 135, 190, 14, 226, 228, 232 } },
            { "xbox 360",             { C::Keep, 135, 190, 14, 112, 178, 44 } },
            { "xbox",                 { C::Keep, 135, 190, 14, 26, 112, 40 } },
            { "3ds",                  { C::Keep, 138, 125, 13, 222, 224, 230 } },
            { "nintendo ds",          { C::Keep, 138, 125, 17, 52, 52, 58 } },
            { "nintendo dsi",         { C::Keep, 138, 125, 17, 52, 52, 58 } },
            { "nds",                  { C::Keep, 138, 125, 17, 52, 52, 58 } },
            { "ds",                   { C::Keep, 138, 125, 17, 52, 52, 58 } },
            { "game boy advance",     { C::Carton, 127, 127, 22, 62, 56, 132 } },
            { "gba",                  { C::Carton, 127, 127, 22, 62, 56, 132 } },
            { "game boy",             { C::Carton, 127, 127, 22, 118, 120, 126 } },
            { "gameboy",              { C::Carton, 127, 127, 22, 118, 120, 126 } },
            { "gb",                   { C::Carton, 127, 127, 22, 118, 120, 126 } },
            { "gbc",                  { C::Carton, 127, 127, 22, 118, 120, 126 } },
            { "nintendo 64",          { C::Carton, 185, 130, 28, 132, 24, 30 } },
            { "n64",                  { C::Carton, 185, 130, 28, 132, 24, 30 } },
            { "super nintendo",       { C::Carton, 181, 130, 28, 40, 40, 46 } },
            { "snes",                 { C::Carton, 181, 130, 28, 40, 40, 46 } },
            { "super famicom",        { C::Carton, 105, 190, 28, 40, 40, 46 } },
            { "nintendo entertainment system", { C::Carton, 127, 178, 22, 30, 30, 34 } },
            { "nes",                  { C::Carton, 127, 178, 22, 30, 30, 34 } },
            { "famicom",              kCarton },
            { "family computer",      kCarton },
            { "virtual boy",          { C::Carton, 178, 130, 25, 150, 20, 26 } },
            { "32x",                  kCarton },
            { "mega drive",           { C::Keep, 130, 180, 27, 26, 26, 30 } },
            { "genesis",              { C::Keep, 130, 180, 27, 26, 26, 30 } },
            { "master system",        { C::Keep, 130, 180, 27, 222, 224, 228 } },
            { "game gear",            kCarton },
            { "sg 1000",              kCarton },
            { "neo geo",              kCarton },
            { "wonderswan",           kCarton },
            { "atari",                kCarton },
            { "lynx",                 kCarton },
            { "jaguar",               kCarton },
            { "colecovision",         kCarton },
            { "intellivision",        kCarton },
            { "odyssey2",             kCarton },
            { "vectrex",              kCarton },
            { "msx",                  kCarton },
            { "msx2",                 kCarton },
            { "zx spectrum",          kCarton },
            { "amstrad",              kCarton },
            { "amiga",                kPcBox },
            { "commodore",            kCarton },
            { "dos",                  kPcBox },
            { "scummvm",              kPcBox },
            { "pc 98",                kPcBox },
            { "x68000",               kPcBox },
        };
        // Lower case, everything but letters and digits a space, one at each end.
        std::string s = " ";
        for (unsigned char ch : system) {
            if (std::isalnum(ch)) s += (char)std::tolower(ch);
            else if (s.back() != ' ') s += ' ';
        }
        if (s.back() != ' ') s += ' ';
        for (const auto &row : kRows)
            if (s.find(" " + std::string(row.words) + " ") != std::string::npos) return row.box;
        return {};
    }

    // What X > Box offers: names for CaseForSystem, and what boxes.txt holds.
    inline constexpr const char *kBoxNames[] = {
        "Nintendo Switch", "NES", "SNES", "Nintendo 64", "GameCube", "Wii", "Wii U",
        "Game Boy", "Game Boy Advance", "Nintendo DS", "Nintendo 3DS",
        "PlayStation", "PlayStation 2", "PlayStation 3", "PSP", "PS Vita",
        "Master System", "Mega Drive", "Saturn", "Dreamcast", "Xbox", "Xbox 360", "PC (DOS)",
    };

    // The box for this art (width / height, 0 while it is not known). A region
    // had its own shapes, and the art is a scan of the front: a carton takes
    // the art's shape, and tall art on a CD system is a long box.
    inline GameCase FitCase(GameCase c, float aspect) {
        if (aspect > 0.0f && c.kind == GameCase::Carton) {
            aspect = std::clamp(aspect, 0.5f, 1.8f);
            const float side = std::max(c.w, c.h);
            c.w = aspect >= 1.0f ? side : side * aspect;
            c.h = aspect >= 1.0f ? side / aspect : side;
        } else if (aspect > 0.0f && aspect < 0.8f && c.kind == GameCase::Jewel) {
            c.kind = GameCase::Keep;
            c.w = 142; c.h = 215; c.d = 20;
        }
        const float s = std::min({ 1.0f, kCaseMaxW / c.w, kCaseMaxH / c.h });
        c.w *= s; c.h *= s; c.d *= s;
        return c;
    }

} // namespace sl::menu::ui
