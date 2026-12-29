#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Text into lines. Breaks at spaces and, because Japanese and Chinese are
// written without any, between their characters, except where a line may not
// begin (a closing bracket, a full stop, a small kana) or end (an opening one).
namespace sl::menu::ui::wrap {

    // The character at s[i]; n is how many bytes it takes.
    inline uint32_t At(const std::string &s, size_t i, size_t &n) {
        const unsigned char c = (unsigned char)s[i];
        const size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        uint32_t cp = len == 4 ? c & 0x07 : len == 3 ? c & 0x0F : len == 2 ? c & 0x1F : c;
        for (n = 1; n < len && i + n < s.size() && ((unsigned char)s[i + n] & 0xC0) == 0x80; n++)
            cp = (cp << 6) | ((unsigned char)s[i + n] & 0x3F);
        return n == len ? cp : 0xFFFD;   // cut short
    }

    inline bool In(uint32_t c, const char32_t *set) {
        for (; *set; set++) if ((uint32_t)*set == c) return true;
        return false;
    }

    // Written without spaces. Korean is not here: it has them.
    inline bool Spaceless(uint32_t c) {
        return (c >= 0x2E80 && c <= 0x312F) || (c >= 0x31A0 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF)
            || (c >= 0xFF01 && c <= 0xFF9F) || (c >= 0x20000 && c <= 0x3FFFF);
    }

    inline bool CanBreak(uint32_t before, uint32_t after) {
        if (!Spaceless(before) && !Spaceless(after)) return false;
        return !In(after,  U")]},.!?:;%…‥—―’”、。〃々〉》」』】〕〗〞〟〜ゝゞーヽヾ・！％），．：；？］｝｠｡｣､･ｰ"
                           U"ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ")
            && !In(before, U"([{‘“〈《「『【〔〖〝（［｛｟｢");
    }

    // fits(line) says whether a line is narrow enough. At most `max` lines if
    // it is not 0; the last then holds all that is left, for the caller to cut
    // short. A word too long for a line of its own is cut, unless !cut.
    template <typename Fits>
    std::vector<std::string> Lines(const std::string &text, Fits &&fits, size_t max = 0, bool cut = true) {
        std::vector<std::string> out;
        std::string line, unit;
        bool space = false;   // one stood before the unit
        auto last = [&]() { return max && out.size() + 1 >= max; };
        auto place = [&]() {
            if (unit.empty()) return;
            std::string cand = line;
            if (space && !line.empty()) cand += ' ';
            cand += unit;
            if (last() || fits(cand)) {
                line = std::move(cand);
            } else {
                if (!line.empty()) { out.push_back(std::move(line)); line.clear(); }
                while (cut && !last() && !fits(unit)) {
                    size_t end = 0, n = 0;
                    At(unit, 0, end);   // one character at least
                    for (size_t i = end; i < unit.size(); i += n) {
                        At(unit, i, n);
                        if (!fits(unit.substr(0, i + n))) break;
                        end = i + n;
                    }
                    if (end >= unit.size()) break;
                    out.push_back(unit.substr(0, end));
                    unit.erase(0, end);
                }
                line = std::move(unit);
            }
            unit.clear();
            space = false;
        };
        uint32_t before = 0;
        for (size_t i = 0, n = 0; i < text.size(); i += n) {
            const uint32_t c = At(text, i, n);
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') { place(); space = true; before = 0; continue; }
            if (!unit.empty() && CanBreak(before, c)) place();
            unit.append(text, i, n);
            before = c;
        }
        place();
        if (!line.empty()) out.push_back(std::move(line));
        return out;
    }

}
