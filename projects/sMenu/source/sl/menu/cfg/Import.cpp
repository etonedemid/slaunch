#include <sl/menu/cfg/Import.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <functional>
#include <map>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

// The JSON reader comes with the Discord client, so this builds where that
// does (the console's qext build, the simulator and the PC test), as Menu_Xbox's
// game info does. Elsewhere Find() finds nothing.
#if __has_include("third_party/yyjson.h")
#include "third_party/yyjson.h"
#define SL_IMPORT 1
#endif

namespace sl::menu::cfg::import {

    using u64 = uint64_t;

    std::string ULaunchAccount(u64 uid0, u64 uid1) {
        unsigned char b[16];
        for (int i = 0; i < 8; i++) {
            b[i]     = (unsigned char)(uid0 >> (8 * i));
            b[8 + i] = (unsigned char)(uid1 >> (8 * i));
        }
        // uLaunch's util::FormatAccount: a UUID made of the bytes in this order.
        static const int kOrder[] = { 3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 9, 8, -1,
                                      15, 14, 13, 12, 11, 10 };
        std::string s;
        char h[3];
        for (int i : kOrder) {
            if (i < 0) { s += '-'; continue; }
            snprintf(h, sizeof(h), "%02x", b[i]);
            s += h;
        }
        return s;
    }

    u64 CardsHomebrewId(const std::string &sdmc_path) {
        // CardsNX's Library.cpp listHomebrew. std::hash<std::string> is the same
        // function in every libstdc++ with a 64-bit size_t, devkitA64's included.
        return 0xFF00000000000000ULL | (std::hash<std::string>{}(sdmc_path) & 0x00FFFFFFFFFFFFFFULL);
    }

    std::string Names(const std::vector<Source> &sources) {
        std::string s;
        for (size_t i = 0; i < sources.size(); i++) {
            if (s.find(sources[i].name) != std::string::npos) continue;
            if (!s.empty()) s += " and ";
            s += sources[i].name;
        }
        return s;
    }

    std::string Result::Summary(const char *(*tr)(const char *)) const {
        std::string s;
        auto t = [&](const char *w) { return tr ? tr(w) : w; };
        auto word = [&](const char *w) { s += s.empty() ? "" : ", "; s += t(w); };
        auto add = [&](int n, const char *one, const char *many) {
            if (n <= 0) return;
            char b[96];
            snprintf(b, sizeof(b), "%s%d %s", s.empty() ? "" : ", ", n, t(n == 1 ? one : many));
            s += b;
        };
        add(folders, "folder", "folders");
        if (ordered > 0) word("the order");
        add(names, "name", "names");
        add(hidden, "hidden game", "hidden games");
        add(pins + shortcuts, "homebrew entry", "homebrew entries");
        add(pictures, "picture", "pictures");
        add(wallpapers, "wallpaper", "wallpapers");
        add(songs, "song", "songs");
        if (sgdb_key) word("the SteamGridDB key");
        if (discord)  word("Discord");
        return s;
    }

#ifndef SL_IMPORT
    std::vector<Source> Find(const std::string &, u64, u64) { return {}; }
    Result Run(const Source &, const std::string &, const std::string &, bool) { return {}; }
#else

    namespace {

        // files
        bool Exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }
        bool IsDir(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
        time_t MTime(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 ? st.st_mtime : 0; }

        // A path as the other menu wrote it ("sdmc:/..."), on this card.
        std::string OnCard(const std::string &root, const std::string &p) {
            if (p.compare(0, 5, "sdmc:") == 0) return root + p.substr(5);
            if (!p.empty() && p[0] == '/') return root + p;
            return p;
        }
        // A path on this card as slaunch writes it.
        std::string Sdmc(const std::string &root, const std::string &p) {
            if (p.compare(0, root.size(), root) == 0) return "sdmc:" + p.substr(root.size());
            return p;
        }
        std::string SdmcForm(const std::string &p) {   // "/switch/x.nro" -> "sdmc:/switch/x.nro"
            if (!p.empty() && p[0] == '/') return "sdmc:" + p;
            return p;
        }

        std::string Base(const std::string &p) {
            const size_t s = p.find_last_of('/');
            return s == std::string::npos ? p : p.substr(s + 1);
        }
        std::string Stem(const std::string &p) {
            std::string b = Base(p);
            const size_t d = b.find_last_of('.');
            return d == std::string::npos || d == 0 ? b : b.substr(0, d);
        }
        std::string Dir(const std::string &p) {
            const size_t s = p.find_last_of('/');
            return s == std::string::npos ? std::string() : p.substr(0, s);
        }

        void MkDirs(const std::string &path) {
            for (size_t i = 1; i <= path.size(); i++)
                if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0777);
        }

        std::vector<std::string> Lines(const std::string &path) {
            std::vector<std::string> out;
            FILE *f = fopen(path.c_str(), "r");
            if (!f) return out;
            char line[1100];
            while (fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n")] = '\0';
                if (line[0]) out.push_back(line);
            }
            fclose(f);
            return out;
        }
        bool WriteLines(const std::string &path, const std::vector<std::string> &lines) {
            MkDirs(Dir(path));
            FILE *f = fopen(path.c_str(), "w");
            if (!f) return false;
            for (const auto &l : lines) fprintf(f, "%s\n", l.c_str());
            fclose(f);
            return true;
        }
        std::string ReadText(const std::string &path) {
            std::string s;
            if (FILE *f = fopen(path.c_str(), "rb")) {
                char b[4096];
                size_t n;
                while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
                fclose(f);
            }
            return s;
        }
        std::string Trim(std::string s) {
            while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
            size_t i = 0;
            while (i < s.size() && (unsigned char)s[i] <= ' ') i++;
            return s.substr(i);
        }

        bool CopyFile(const std::string &from, const std::string &to) {
            FILE *in = fopen(from.c_str(), "rb");
            if (!in) return false;
            MkDirs(Dir(to));
            FILE *out = fopen(to.c_str(), "wb");
            if (!out) { fclose(in); return false; }
            static char buf[64 * 1024];
            size_t n;
            bool ok = true;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
                if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
            fclose(in);
            if (fclose(out) != 0) ok = false;
            if (!ok) remove(to.c_str());
            return ok;
        }

        // A name that can be a file name: no path separators or characters
        // FAT refuses, no line breaks, and short enough that a wallpaper's
        // whole path fits the theme's 96 bytes. Cut on a UTF-8 boundary.
        std::string FileName(std::string s, size_t max = 48) {
            for (char &c : s)
                if (strchr("/\\:*?\"<>|\t\r\n", c)) c = '_';
            s = Trim(s);
            if (s.size() > max) {
                size_t n = max;
                while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
                s = Trim(s.substr(0, n));
            }
            return s;
        }
        // A name for one of slaunch's line-based files.
        std::string OneLine(std::string s) {
            for (char &c : s)
                if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            return Trim(s);
        }

        std::string Hex16(u64 v) {
            char b[17];
            snprintf(b, sizeof(b), "%016llX", (unsigned long long)v);
            return b;
        }
        u64 ParseHex(const std::string &s) {
            if (s.empty() || s.size() > 16) return 0;
            for (char c : s)
                if (!isxdigit((unsigned char)c)) return 0;
            return strtoull(s.c_str(), nullptr, 16);
        }

        // pictures
        // What a picture is, from its first bytes, and whether it is all there.
        // A JPEG cut short crashes the menu inside libjpeg (see net::ImageLooksWhole),
        // so this only takes one with its end marker. "" for anything else.
        std::string PictureKind(const std::string &path) {
            FILE *f = fopen(path.c_str(), "rb");
            if (!f) return {};
            unsigned char head[12] = {}, tail[64] = {};
            const size_t hn = fread(head, 1, sizeof(head), f);
            fseek(f, 0, SEEK_END);
            const long size = ftell(f);
            const long tn = size < (long)sizeof(tail) ? size : (long)sizeof(tail);
            fseek(f, size - tn, SEEK_SET);
            const size_t got = fread(tail, 1, (size_t)tn, f);
            fclose(f);
            if (size <= 0 || size > 16L * 1024 * 1024) return {};
            if (hn >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) {
                for (size_t i = 0; i + 1 < got; i++)
                    if (tail[i] == 0xFF && tail[i + 1] == 0xD9) return "jpg";
                return {};
            }
            if (hn >= 8 && !memcmp(head, "\x89PNG", 4)) {
                for (size_t i = 0; i + 4 <= got; i++)
                    if (!memcmp(tail + i, "IEND", 4)) return "png";
                return {};
            }
            if (hn >= 2 && head[0] == 'B' && head[1] == 'M') return "bmp";
            if (hn >= 12 && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WEBP", 4)) return "webp";
            return {};
        }

        enum class Copied { No, Yes, Already };
        // Copies `from` to `to_noext`.<its kind>, unless a picture already sits there
        // under any extension (`out` then names that one). Only kinds in `exts`.
        Copied CopyPicture(const std::string &from, const std::string &to_noext,
                           std::initializer_list<const char *> exts, std::string *out = nullptr) {
            for (const char *e : { "png", "jpg", "jpeg", "bmp", "webp" }) {
                const std::string there = to_noext + "." + e;
                if (Exists(there)) { if (out) *out = there; return Copied::Already; }
            }
            const std::string kind = PictureKind(from);
            if (kind.empty()) return Copied::No;
            bool allowed = false;
            for (const char *e : exts) allowed |= kind == e;
            if (!allowed) return Copied::No;
            const std::string to = to_noext + "." + kind;
            if (!CopyFile(from, to)) return Copied::No;
            if (out) *out = to;
            return Copied::Yes;
        }

        // JSON
        struct Json {
            yyjson_doc *doc = nullptr;
            Json() = default;
            Json(const Json &) = delete;
            Json &operator=(const Json &) = delete;
            ~Json() { if (doc) yyjson_doc_free(doc); }
            bool Load(const std::string &path) {
                if (!Exists(path)) return false;
                doc = yyjson_read_file(path.c_str(), YYJSON_READ_NOFLAG, nullptr, nullptr);
                return doc != nullptr;
            }
            yyjson_val *Root() const { return doc ? yyjson_doc_get_root(doc) : nullptr; }
        };
        std::string Str(yyjson_val *o, const char *k) {
            const char *s = yyjson_get_str(yyjson_obj_get(o, k));
            return s ? s : "";
        }
        long long Int(yyjson_val *o, const char *k, long long def) {
            yyjson_val *v = yyjson_obj_get(o, k);
            if (yyjson_is_uint(v)) return (long long)yyjson_get_uint(v);
            if (yyjson_is_sint(v)) return yyjson_get_sint(v);
            return def;
        }
        // A title id, as a number or as hex text (the menus write both).
        u64 Id(yyjson_val *v) {
            if (yyjson_is_uint(v)) return yyjson_get_uint(v);
            if (yyjson_is_sint(v)) return yyjson_get_sint(v) > 0 ? (u64)yyjson_get_sint(v) : 0;
            if (yyjson_is_str(v)) return ParseHex(yyjson_get_str(v));
            return 0;
        }
        template <class F> void EachArr(yyjson_val *arr, F f) {
            if (!yyjson_is_arr(arr)) return;
            size_t i, n;
            yyjson_val *v;
            yyjson_arr_foreach(arr, i, n, v) f(v);
        }
        template <class F> void EachObj(yyjson_val *obj, F f) {
            if (!yyjson_is_obj(obj)) return;
            size_t i, n;
            yyjson_val *k, *v;
            yyjson_obj_foreach(obj, i, n, k, v) {
                const char *ks = yyjson_get_str(k);
                if (ks) f(std::string(ks), v);
            }
        }

        std::vector<std::string> DiscordNames(const std::string &path) {
            std::vector<std::string> out;
            Json j;
            if (!j.Load(path)) return out;
            EachArr(yyjson_obj_get(j.Root(), "accounts"), [&](yyjson_val *a) {
                if (Str(a, "token").empty()) return;
                std::string n = Str(a, "global_name");
                if (n.empty()) n = Str(a, "username");
                out.push_back(n.empty() ? "an account" : n);
            });
            if (out.empty() && !Str(j.Root(), "token").empty()) out.push_back("an account");
            return out;
        }

        // what slaunch gets
        // This gathers everything first, then Write merges it into the account's
        // files in one go, so the importers can read a source in any order.
        struct Out {
            std::vector<std::string> order;
            std::set<std::string>    in_order;
            std::vector<std::pair<std::string, std::vector<std::string>>> colls;
            std::vector<std::string> hidden;
            std::vector<std::pair<u64, std::string>> names;
            std::vector<std::pair<std::string, std::string>> hb_names;
            std::vector<std::string> pins;
            std::vector<std::string> shortcuts;   // whole shortcuts.txt lines
            std::vector<std::pair<std::string, std::string>> settings;
            int sort = -1;   // SortMode, -1 = leave it

            void Order(const std::string &key) {
                if (!key.empty() && in_order.insert(key).second) order.push_back(key);
            }
            void Coll(const std::string &name, const std::string &key) {
                const std::string n = OneLine(name);
                if (n.empty() || key.empty()) return;
                for (auto &c : colls)
                    if (c.first == n) {
                        if (std::find(c.second.begin(), c.second.end(), key) == c.second.end())
                            c.second.push_back(key);
                        return;
                    }
                colls.push_back({ n, { key } });
            }
            void Setting(const std::string &k, const std::string &v) {
                for (auto &s : settings) if (s.first == k) { s.second = v; return; }
                settings.push_back({ k, v });
            }
        };

        // SortMode in Menu.hpp: Default (the custom order), TitleAsc, TitleDesc,
        // GamecardFirst, RecentlyPlayed, MostPlayed.
        enum { kSortDefault = 0, kSortTitle = 1, kSortRecent = 4, kSortMost = 5 };

        void Write(const Out &o, const std::string &ud, Result &r) {
            if (!o.order.empty()) {
                // Theirs first, then whatever this account had placed already.
                std::vector<std::string> all = o.order;
                for (const auto &l : Lines(ud + "/order.txt"))
                    if (!o.in_order.count(l)) all.push_back(l);
                if (WriteLines(ud + "/order.txt", all)) r.ordered = (int)o.order.size();
            }
            if (!o.colls.empty()) {
                std::vector<std::pair<std::string, std::vector<std::string>>> have;
                for (const auto &l : Lines(ud + "/collections.txt")) {
                    if (l.size() > 2 && l.front() == '[' && l.back() == ']') have.push_back({ l.substr(1, l.size() - 2), {} });
                    else if (!have.empty()) have.back().second.push_back(l);
                }
                for (const auto &c : o.colls) {
                    auto it = std::find_if(have.begin(), have.end(), [&](const auto &h) { return h.first == c.first; });
                    if (it == have.end()) { have.push_back(c); r.folders++; continue; }
                    for (const auto &k : c.second)
                        if (std::find(it->second.begin(), it->second.end(), k) == it->second.end())
                            it->second.push_back(k);
                }
                std::vector<std::string> lines;
                for (const auto &h : have) {
                    lines.push_back("[" + h.first + "]");
                    for (const auto &k : h.second) lines.push_back(k);
                }
                WriteLines(ud + "/collections.txt", lines);
            }
            auto append = [&](const char *file, const std::vector<std::string> &add,
                              std::function<std::string(const std::string &)> id) {
                if (add.empty()) return 0;
                std::vector<std::string> lines = Lines(ud + "/" + file);
                std::set<std::string> seen;
                for (const auto &l : lines) seen.insert(id(l));
                int n = 0;
                for (const auto &a : add)
                    if (seen.insert(id(a)).second) { lines.push_back(a); n++; }
                if (n) WriteLines(ud + "/" + file, lines);
                return n;
            };
            auto whole = [](const std::string &l) { return l; };
            r.hidden += append("hidden.txt", o.hidden, whole);
            {
                std::vector<std::string> add;
                for (const auto &n : o.names) add.push_back(Hex16(n.first) + "=" + n.second);
                r.names += append("names.txt", add, [](const std::string &l) {
                    return Trim(l.substr(0, l.find('=')));   // the id, in whatever case
                });
            }
            {
                std::vector<std::string> add;
                for (const auto &n : o.hb_names) add.push_back(n.first + "\t" + n.second);
                r.names += append("hb_names.txt", add, [](const std::string &l) { return l.substr(0, l.find('\t')); });
            }
            r.pins += append("homebrew.txt", o.pins, whole);
            r.shortcuts += append("shortcuts.txt", o.shortcuts, [](const std::string &l) {
                // A shortcut is its argv (the third field; the path when empty).
                size_t a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
                if (b == std::string::npos) return l.substr(0, a);
                const size_t c = l.find('\t', b + 1);
                return l.substr(b + 1, c == std::string::npos ? std::string::npos : c - b - 1);
            });
            if (o.sort >= 0)
                if (FILE *f = fopen((ud + "/sort.txt").c_str(), "w")) { fprintf(f, "%d\n", o.sort); fclose(f); }
            if (!o.settings.empty()) {
                std::vector<std::string> lines = Lines(ud + "/settings.txt");
                for (const auto &s : o.settings) {
                    const std::string k = s.first + "=";
                    auto it = std::find_if(lines.begin(), lines.end(), [&](const std::string &l) { return l.compare(0, k.size(), k) == 0; });
                    if (it != lines.end()) *it = k + s.second;
                    else lines.push_back(k + s.second);
                }
                WriteLines(ud + "/settings.txt", lines);
            }
        }

        // uLaunch
        // Entry types (ul::menu::EntryType): 1 game, 2 homebrew, 3 folder, then
        // its system entries, which slaunch has its own of.
        enum { kUlGame = 1, kUlHomebrew = 2, kUlFolder = 3 };

        struct UlEntry {
            unsigned index = 0;
            int type = 0;
            u64 app = 0;
            std::string nro, argv, folder, fs_name, name, icon;
        };

        std::vector<UlEntry> UlRead(const std::string &dir) {
            std::vector<UlEntry> out;
            DIR *d = opendir(dir.c_str());
            if (!d) return out;
            while (dirent *e = readdir(d)) {
                const std::string n = e->d_name;
                if (n.size() <= 7 || n.compare(n.size() - 7, 7, ".m.json") != 0) continue;
                Json j;
                if (!j.Load(dir + "/" + n)) continue;
                yyjson_val *r = j.Root();
                UlEntry u;
                u.index   = (unsigned)strtoul(n.c_str(), nullptr, 10);
                u.type    = (int)Int(r, "type", 0);
                u.app     = Id(yyjson_obj_get(r, "application_id"));
                u.nro     = Str(r, "nro_path");
                u.argv    = Str(r, "nro_argv");
                u.folder  = Str(r, "name");
                u.fs_name = Str(r, "fs_name");
                u.name    = Str(r, "custom_name");
                u.icon    = Str(r, "custom_icon_path");
                out.push_back(std::move(u));
            }
            closedir(d);
            std::sort(out.begin(), out.end(), [](const UlEntry &a, const UlEntry &b) { return a.index < b.index; });
            return out;
        }

        // The last argument of an argv line without its quotes: a ROM's path.
        std::string LastArg(const std::string &argv) {
            std::string cur, last;
            bool quoted = false, any = false;
            for (char c : argv) {
                if (c == '"') { quoted = !quoted; any = true; continue; }
                if (c == ' ' && !quoted) { if (any) last = cur; cur.clear(); any = false; continue; }
                cur += c;
                any = true;
            }
            return any ? cur : last;
        }

        // slaunch's key for one game or homebrew entry; records its name and icon
        // on the way. "" for anything slaunch has no entry for.
        std::string UlItem(const UlEntry &e, const std::string &root, Out &o, Result &r) {
            if (e.type == kUlGame && e.app) {
                if (!e.name.empty()) o.names.push_back({ e.app, OneLine(e.name) });
                if (!e.icon.empty() &&
                    CopyPicture(OnCard(root, e.icon), root + "/slaunch/custom/" + Hex16(e.app) + "/icon",
                                { "png", "jpg", "bmp" }) == Copied::Yes)
                    r.pictures++;
                return "g" + Hex16(e.app);
            }
            if (e.type != kUlHomebrew || e.nro.empty()) return {};
            const std::string nro = SdmcForm(e.nro);
            const std::string q   = "\"" + nro + "\"";
            const std::string a   = Trim(e.argv);
            std::string key, icon_stem;
            if (a.empty() || a == nro || a == q || a == e.nro || a == "\"" + e.nro + "\"") {
                // A plain .nro: a pin, since the entry sat on uLaunch's main menu.
                o.pins.push_back(nro);
                key = "h" + nro;
                if (!e.name.empty()) o.hb_names.push_back({ key, OneLine(e.name) });
                icon_stem = Stem(nro);
            } else {
                // An .nro with arguments (a RetroArch core and its ROM): a
                // shortcut, whose argv starts with the .nro itself.
                auto starts = [&](const std::string &p) { return a.compare(0, p.size(), p) == 0; };
                const std::string full = starts(q) || starts(nro) || starts("\"" + e.nro + "\"") || starts(e.nro)
                                         ? a : q + " " + a;
                if (full.size() >= 512) return {};   // the launch request's argv field
                const std::string rom = LastArg(full);
                const std::string name = e.name.empty() ? Stem(rom) : OneLine(e.name);
                o.shortcuts.push_back(nro + "\t" + name + "\t" + full + "\t\t");
                o.Setting("retroarch", "1");   // the menu lists shortcuts with "RetroArch games" on
                key = "h" + full;
                icon_stem = Stem(rom);
            }
            if (!e.icon.empty() && !icon_stem.empty() &&
                CopyPicture(OnCard(root, e.icon), root + "/slaunch/icons_custom/homebrew/" + FileName(icon_stem, 120),
                            { "png", "jpg", "webp" }) == Copied::Yes)
                r.pictures++;
            return key;
        }

        // Puts a folder's entries into one collection; a folder inside it adds its
        // entries to the same one (collections do not nest).
        void UlFolder(const std::string &dir, const std::string &coll, const std::string &root,
                      Out &o, Result &r, std::vector<std::string> &inner, int depth) {
            if (depth > 4) return;
            for (const UlEntry &e : UlRead(dir)) {
                if (e.type == kUlFolder) {
                    if (!e.fs_name.empty() && e.fs_name.find('/') == std::string::npos)
                        UlFolder(dir + "/" + e.fs_name, coll, root, o, r, inner, depth + 1);
                    continue;
                }
                const std::string key = UlItem(e, root, o, r);
                if (key.empty()) continue;
                o.Coll(coll, key);
                inner.push_back(key);
            }
        }

        void ImportULaunch(const Source &src, const std::string &root, Out &o, Result &r) {
            if (src.ulaunch_format == 2 && !src.dir.empty()) {
                // <index>.m.json is a place on the menu: the order is the index.
                std::vector<std::string> inner;
                for (const UlEntry &e : UlRead(src.dir)) {
                    if (e.type == kUlFolder) {
                        if (e.folder.empty() || e.fs_name.empty() || e.fs_name.find('/') != std::string::npos) continue;
                        UlFolder(src.dir + "/" + e.fs_name, e.folder, root, o, r, inner, 0);
                        o.Order("c" + OneLine(e.folder));
                        continue;
                    }
                    o.Order(UlItem(e, root, o, r));
                }
                for (const auto &k : inner) o.Order(k);   // inside folders, in their own order
                if (!o.order.empty()) o.sort = kSortDefault;
            } else if (src.ulaunch_format == 1 && !src.dir.empty()) {
                // 0.3.x: one file per entry, a folder by name, no order. Its
                // custom icon is "icon" (uLaunch 1.0's converter read the
                // wrong key and lost them).
                DIR *d = opendir(src.dir.c_str());
                while (d) {
                    dirent *de = readdir(d);
                    if (!de) break;
                    const std::string n = de->d_name;
                    if (n.size() <= 5 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
                    Json j;
                    if (!j.Load(src.dir + "/" + n)) continue;
                    yyjson_val *v = j.Root();
                    UlEntry e;
                    e.type = (int)Int(v, "type", 0);
                    e.app  = Id(yyjson_obj_get(v, "application_id"));
                    e.nro  = Str(v, "nro_path");
                    e.argv = Str(v, "nro_argv");
                    e.name = Str(v, "name");
                    e.icon = Str(v, "icon");
                    const std::string key = UlItem(e, root, o, r);
                    const std::string folder = Str(v, "folder");
                    if (!key.empty() && !folder.empty()) o.Coll(folder, key);
                }
                if (d) closedir(d);
            }

            // The theme that was on, as uLaunch unpacked it: its background
            // becomes a wallpaper and its menu music a track.
            const std::string act = root + "/ulaunch/cache/active";
            if (IsDir(act)) {
                Json m;
                std::string tname = m.Load(act + "/theme/Manifest.json") ? Str(m.Root(), "name") : "";
                tname = FileName(tname.empty() ? std::string("theme") : tname, 40);
                const std::string base = "uLaunch - " + tname;
                for (const char *ext : { "png", "jpg", "jpeg" }) {
                    const std::string bg = act + "/ui/Background." + ext;
                    if (!Exists(bg)) continue;
                    std::string got;
                    const Copied c = CopyPicture(bg, root + "/slaunch/themes/" + base, { "png", "jpg", "bmp" }, &got);
                    if (c == Copied::Yes) r.wallpapers++;
                    if (c != Copied::No) { r.wallpaper = Sdmc(root, got); r.theme = base; }
                    break;
                }
                const std::string bgm = act + "/sound/Main/Bgm.mp3", song = root + "/slaunch/music/" + base + ".mp3";
                if (Exists(bgm) && !Exists(song) && CopyFile(bgm, song)) r.songs++;
            }
        }

        // CardsNX / HomeNX
        // Its homebrew ids hash the .nro's path, so this matches them by
        // hashing every .nro where CardsNX looks: sdmc:/switch, one folder deep,
        // and sdmc:/hbmenu.nro.
        std::map<u64, std::string> CardsHomebrew(const std::string &root) {
            std::map<u64, std::string> out;
            std::function<void(const std::string &, int)> scan = [&](const std::string &rel, int depth) {
                DIR *d = opendir((root + rel).c_str());
                if (!d) return;
                while (dirent *e = readdir(d)) {
                    if (e->d_name[0] == '.') continue;
                    const std::string p = rel + "/" + e->d_name;
                    if (IsDir(root + p)) { if (depth > 0) scan(p, depth - 1); continue; }
                    const size_t n = strlen(e->d_name);
                    if (n > 4 && !strcasecmp(e->d_name + n - 4, ".nro"))
                        out[CardsHomebrewId("sdmc:" + p)] = "sdmc:" + p;
                }
                closedir(d);
            };
            scan("/switch", 1);
            if (Exists(root + "/hbmenu.nro")) out[CardsHomebrewId("sdmc:/hbmenu.nro")] = "sdmc:/hbmenu.nro";
            return out;
        }

        void ImportCards(const Source &src, const std::string &root, Out &o, Result &r, bool discord) {
            const std::string cfg = src.dir;
            const std::string cards_cfg = root + "/config/CardsNX";   // the card look's, in either
            const auto hb = CardsHomebrew(root);
            // A card id (hex) or an .nro path, as slaunch's key.
            auto key = [&](const std::string &s) -> std::string {
                if (s.compare(0, 5, "sdmc:") == 0) return "h" + s;
                const u64 id = ParseHex(s);
                if (!id) return {};
                if ((id >> 56) == 0xFF) {
                    auto it = hb.find(id);
                    return it == hb.end() ? std::string() : "h" + it->second;
                }
                if ((id >> 56) == 0xF1) return {};   // one of HomeNX's folders
                return "g" + Hex16(id);
            };
            auto keyOf = [&](yyjson_val *v) -> std::string {
                if (yyjson_is_str(v)) return key(yyjson_get_str(v));
                const u64 id = Id(v);
                return id ? key(Hex16(id)) : std::string();
            };

            // Which look the user had on: CardsNX's cards, or HomeNX's Wii U menu.
            std::string look = Trim(ReadText(cfg + "/frontend.txt"));
            if (look.empty()) look = Trim(ReadText(cards_cfg + "/frontend.txt"));

            // HomeNX's Wii U menu: folders, and the grid's order.
            Json fj, lj;
            std::map<u64, std::string> folder_names;
            if (fj.Load(cfg + "/folders.json"))
                EachArr(yyjson_obj_get(fj.Root(), "folders"), [&](yyjson_val *f) {
                    const std::string name = Str(f, "name");
                    if (name.empty()) return;
                    folder_names[0xF100000000000000ULL | (u64)Int(f, "id", 0)] = OneLine(name);
                    EachArr(yyjson_obj_get(f, "titles"), [&](yyjson_val *t) { o.Coll(name, keyOf(t)); });
                });
            // HomeNX before CardsNX had only that look, and no frontend.txt.
            const bool home_look = (look == "homenx" || src.name == "HomeNX" ||
                                    (look.empty() && !Exists(cards_cfg + "/settings.json"))) &&
                                   lj.Load(cfg + "/layout.json");
            if (home_look) {
                EachArr(yyjson_obj_get(lj.Root(), "slots"), [&](yyjson_val *v) {
                    const u64 id = Id(v);
                    if ((id >> 56) == 0xF1) {
                        auto it = folder_names.find(id);
                        if (it != folder_names.end()) o.Order("c" + it->second);
                    } else if (id) {
                        o.Order(keyOf(v));
                    }
                });
                if (!o.order.empty()) o.sort = kSortDefault;
            }
            Json hn;
            if (hn.Load(cfg + "/homenx_names.json"))
                EachObj(hn.Root(), [&](const std::string &k, yyjson_val *v) {
                    const char *s = yyjson_get_str(v);
                    const u64 id = ParseHex(k);
                    if (s && *s && id && (id >> 56) != 0xFF) o.names.push_back({ id, OneLine(s) });
                });

            // CardsNX's own settings.
            Json cj;
            std::string wallpaper;
            if (cj.Load(cards_cfg + "/settings.json")) {
                yyjson_val *c = cj.Root();
                auto folder = [&](yyjson_val *f) {
                    const std::string name = Str(f, "name");
                    EachArr(yyjson_obj_get(f, "titles"), [&](yyjson_val *t) { o.Coll(name, keyOf(t)); });
                };
                EachArr(yyjson_obj_get(c, "folders"), folder);
                EachArr(yyjson_obj_get(c, "customPages"), folder);   // a page of its own: a collection too
                if (!home_look) {
                    for (const char *k : { "orderGames", "orderHomebrew", "orderNintendo", "orderMedia" })
                        EachArr(yyjson_obj_get(c, k), [&](yyjson_val *v) { o.Order(keyOf(v)); });
                    // 0 last played, 1 title, 2 most played, 3 its own order
                    switch (Int(c, "sortOrder", -1)) {
                        case 0: o.sort = kSortRecent; break;
                        case 1: o.sort = kSortTitle; break;
                        case 2: o.sort = kSortMost; break;
                        case 3: o.sort = kSortDefault; break;
                        default: break;
                    }
                }
                EachObj(yyjson_obj_get(c, "hiddenCards"), [&](const std::string &k, yyjson_val *) {
                    const std::string h = key(k);
                    if (!h.empty()) o.hidden.push_back(h);
                });
                EachObj(yyjson_obj_get(c, "names"), [&](const std::string &k, yyjson_val *v) {
                    const char *s = yyjson_get_str(v);
                    if (!s || !*s) return;
                    const std::string h = key(k);
                    if (h.empty()) return;
                    if (h[0] == 'g') o.names.push_back({ ParseHex(h.substr(1)), OneLine(s) });
                    else             o.hb_names.push_back({ h, OneLine(s) });
                });
                const std::string lang = Str(c, "language");   // "" follows the console
                if (!lang.empty() && lang.size() < 8) o.Setting("lang", lang);
                wallpaper = Str(c, "wallpaper");
            }

            // The SteamGridDB key, which both looks share.
            Json hj;
            if (hj.Load(Exists(cfg + "/home.json") ? cfg + "/home.json" : cfg + "/settings.json")) {
                const std::string k = Trim(Str(hj.Root(), "steamGridDbApiKey"));
                const std::string mine = root + "/slaunch/config/steamgriddb.txt";
                if (!k.empty() && !Exists(mine)) {
                    MkDirs(root + "/slaunch/config");
                    if (FILE *f = fopen(mine.c_str(), "w")) {
                        fprintf(f, "%s\n", k.c_str());
                        fclose(f);
                        r.sgdb_key = true;
                        o.Setting("sgdb", "1");
                    }
                }
            }

            // The covers and backgrounds the user picked for games (not its downloads).
            for (const std::string &dir : { cfg + "/cards", cards_cfg + "/cards" }) {
                DIR *d = opendir(dir.c_str());
                if (!d) continue;
                while (dirent *e = readdir(d)) {
                    const std::string n = e->d_name;
                    const size_t dot = n.find('.');
                    if (dot != 16) continue;
                    const std::string ext = n.substr(dot);
                    const char *slot = ext == ".coverme" ? "cover" : ext == ".bgme" ? "hero" : nullptr;
                    const u64 id = ParseHex(n.substr(0, 16));
                    if (!slot || !id || (id >> 56) == 0xFF) continue;
                    if (CopyPicture(dir + "/" + n, root + "/slaunch/custom/" + Hex16(id) + "/" + slot,
                                    { "png", "jpg", "bmp" }) == Copied::Yes)
                        r.pictures++;
                }
                closedir(d);
                if (cfg == cards_cfg) break;
            }

            // Wallpapers: the one that was on, the lock screen's, and the
            // pictures the user put in its backgrounds folder to choose from.
            std::vector<std::string> pics;
            auto pic = [&](const std::string &p) {
                if (p.empty()) return;
                const std::string c = OnCard(root, p);
                if (std::find(pics.begin(), pics.end(), c) == pics.end()) pics.push_back(c);
            };
            pic(wallpaper);
            for (const std::string &d : { cards_cfg, cfg }) {
                pic(Trim(ReadText(d + "/lock_picture.txt")));
                for (const auto &l : Lines(d + "/lock_pictures.txt")) pic(Trim(l));
            }
            for (const std::string &dir : { cfg + "/backgrounds", cards_cfg + "/backgrounds" }) {
                std::vector<std::string> names;
                if (DIR *d = opendir(dir.c_str())) {
                    while (dirent *e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
                    closedir(d);
                }
                std::sort(names.begin(), names.end());
                for (const auto &n : names) pic(Sdmc(root, dir + "/" + n));
            }
            const std::string label = src.name;
            int copied = 0;
            for (size_t i = 0; i < pics.size() && copied < 64; i++) {
                std::string got;
                const Copied c = CopyPicture(pics[i], root + "/slaunch/themes/" + label + " - " + FileName(Stem(pics[i]), 40),
                                             { "png", "jpg", "bmp" }, &got);
                if (c == Copied::No) continue;
                if (c == Copied::Yes) { r.wallpapers++; copied++; }
                if (i == 0 && !wallpaper.empty()) { r.wallpaper = Sdmc(root, got); r.theme = label; }
            }

            // Discord: the same client and file as slaunch's own, so this copies
            // the sign-ins - when the user says yes, and slaunch has none.
            const std::string mine = root + "/slaunch/config/discord.json";
            if (discord && !src.discord.empty() && !Exists(mine) && CopyFile(cfg + "/discord.json", mine))
                r.discord = true;
        }

        bool HasAny(const std::string &dir, std::initializer_list<const char *> names) {
            for (const char *n : names)
                if (Exists(dir + "/" + n)) return true;
            return false;
        }

    } // namespace

    std::vector<Source> Find(const std::string &root, u64 uid0, u64 uid1) {
        std::vector<Source> out;
        const std::string ul = root + "/ulaunch";
        if (IsDir(ul)) {
            // 1.2+: a menu per account, for sysMMC and emuMMC each. With both
            // there, the one the user used last.
            const std::string acc = ULaunchAccount(uid0, uid1);
            const std::string sys = ul + "/sys_" + acc, emu = ul + "/emu_" + acc;
            Source s;
            s.from = From::ULaunch;
            s.name = "uLaunch";
            s.ulaunch_format = 2;
            if (IsDir(sys) && IsDir(emu)) s.dir = MTime(emu) > MTime(sys) ? emu : sys;
            else if (IsDir(sys))          s.dir = sys;
            else if (IsDir(emu))          s.dir = emu;
            else if (IsDir(ul + "/menu")) s.dir = ul + "/menu";                  // 1.0 - 1.1
            else if (IsDir(ul + "/entries")) { s.dir = ul + "/entries"; s.ulaunch_format = 1; }   // 0.3.x
            if (!s.dir.empty() || IsDir(ul + "/cache/active")) out.push_back(std::move(s));
        }
        // CardsNX v2 keeps everything in config/CardsNX (it merged HomeNX's
        // config/SwitchU in and renamed its settings.json to home.json); a
        // console that never updated from HomeNX still has config/SwitchU.
        const std::string cards = root + "/config/CardsNX", home = root + "/config/SwitchU";
        std::string cfg;
        if (Exists(cards + "/home.json") || !IsDir(home)) cfg = IsDir(cards) ? cards : "";
        else cfg = home;
        if (!cfg.empty() &&
            (HasAny(cfg, { "settings.json", "home.json", "folders.json", "layout.json", "homenx_names.json",
                           "discord.json", "cards", "backgrounds", "lock_picture.txt" }) ||
             HasAny(cards, { "settings.json", "backgrounds" }))) {
            Source s;
            s.from = From::CardsNX;
            s.name = cfg == home ? "HomeNX" : "CardsNX";
            s.dir  = cfg;
            s.discord = DiscordNames(cfg + "/discord.json");
            out.push_back(std::move(s));
        }
        return out;
    }

    Result Run(const Source &src, const std::string &root, const std::string &user_dir, bool discord) {
        Result r;
        Out o;
        if (src.from == From::ULaunch) ImportULaunch(src, root, o, r);
        else                           ImportCards(src, root, o, r, discord);
        Write(o, user_dir, r);
        return r;
    }

#endif

}
