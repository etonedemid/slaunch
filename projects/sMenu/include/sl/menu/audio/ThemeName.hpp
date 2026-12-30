#pragma once
#include <sl/menu/ui/Search.hpp>
#include <algorithm>
#include <cstdint>
#include <string>

// Which file in music/titles belongs to which game. No audio here:
// scripts/qext/test_themes.cpp checks it on a PC.
namespace sl::menu::audio {

    // A name as Search compares it (no accents, TM or (R)), in words: whatever is
    // no letter or digit parts them, but for the apostrophe in "Kirby's".
    inline std::string ThemeWords(const std::string &s) {
        std::string out;
        for (const char ch : ui::search::Fold(s)) {
            const unsigned char c = (unsigned char)ch;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) out += ch;
            else if (c != '\'' && !out.empty() && out.back() != ' ') out += ' ';
        }
        if (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }

    // How well a file fits a title, both as words, 0 for not at all. The whole name
    // is best, however it is spaced ("Nier Automata", "NieR:Automata"); then the
    // most of the title's first words: "Halo" is Halo: Combat Evolved as well, but
    // "Cave" is not Caveblazers.
    inline size_t ThemeFit(const std::string &file, const std::string &title) {
        if (file.empty() || title.empty()) return 0;
        auto tight = [](std::string s) { s.erase(std::remove(s.begin(), s.end(), ' '), s.end()); return s; };
        if (tight(file) == tight(title)) return SIZE_MAX;
        return title.size() > file.size() && title[file.size()] == ' ' &&
               title.compare(0, file.size(), file) == 0 ? file.size() : 0;
    }

}
