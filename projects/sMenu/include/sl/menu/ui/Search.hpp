#pragma once
#include <sl/menu/ui/Wrap.hpp>
#include <algorithm>

// What Search compares: names as they would be typed. The on-screen keyboard
// has no accents, so "pokemon" has to find "Pokémon"; case is dropped in Latin,
// Greek and Cyrillic, katakana reads as hiragana, and (R), TM and the like go.
namespace sl::menu::ui::search {

    inline std::string Fold(const std::string &s) {
        // U+00C0 to U+017F without their accents.
        static const char *const kLatin[] = {
            "a","a","a","a","a","a","ae","c","e","e","e","e","i","i","i","i",
            "d","n","o","o","o","o","o","x","o","u","u","u","u","y","th","ss",
            "a","a","a","a","a","a","ae","c","e","e","e","e","i","i","i","i",
            "d","n","o","o","o","o","o","","o","u","u","u","u","y","th","y",
            "a","a","a","a","a","a","c","c","c","c","c","c","c","c","d","d",
            "d","d","e","e","e","e","e","e","e","e","e","e","g","g","g","g",
            "g","g","g","g","h","h","h","h","i","i","i","i","i","i","i","i",
            "i","i","ij","ij","j","j","k","k","k","l","l","l","l","l","l","l",
            "l","l","l","n","n","n","n","n","n","n","n","n","o","o","o","o",
            "o","o","oe","oe","r","r","r","r","r","r","s","s","s","s","s","s",
            "s","s","t","t","t","t","t","t","u","u","u","u","u","u","u","u",
            "u","u","u","u","w","w","y","y","y","z","z","z","z","z","z","s",
        };
        std::string out;
        out.reserve(s.size());
        auto put = [&](uint32_t c) {
            if (c < 0x80) out += (char)c;
            else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 0x3F)); }
            else if (c < 0x10000) { out += (char)(0xE0 | c >> 12); out += (char)(0x80 | (c >> 6 & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
            else { out += (char)(0xF0 | c >> 18); out += (char)(0x80 | (c >> 12 & 0x3F)); out += (char)(0x80 | (c >> 6 & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
        };
        for (size_t i = 0, n = 0; i < s.size(); i += n) {
            uint32_t c = wrap::At(s, i, n);
            if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;                      // full-width ASCII
            if (c == 0x3000 || c == 0xA0) c = ' ';
            if (c >= 'A' && c <= 'Z') c += 32;
            else if (c >= 0xC0 && c < 0x180) { out += kLatin[c - 0xC0]; continue; }
            else if (c >= 0x300 && c < 0x370) continue;                       // an accent on its own
            else if (c == 0xA9 || c == 0xAE || c == 0x2122 || c == 0x2120) continue;
            else if (c == 0x2018 || c == 0x2019) c = '\'';
            else if (c >= 0x2010 && c <= 0x2015) c = '-';
            else if (c >= 0x391 && c <= 0x3A9) c += 32;                       // Greek
            else if (c >= 0x410 && c <= 0x42F) c += 32;                       // Cyrillic
            else if (c >= 0x400 && c <= 0x40F) c += 80;
            else if (c >= 0x30A1 && c <= 0x30F6) c -= 0x60;                   // katakana
            if (c == 0x451) c = 0x435;                                        // ё is mostly written е
            put(c);
        }
        return out;
    }

    // Every word of the query is in the name, in any order: "mario 8" is
    // Mario Kart 8. Both already folded.
    inline bool Has(const std::string &name, const std::string &query) {
        for (size_t i = 0; i < query.size(); ) {
            const size_t end = std::min(query.find(' ', i), query.size());
            if (end > i && name.find(query.substr(i, end - i)) == std::string::npos) return false;
            i = end + 1;
        }
        return true;
    }

}
