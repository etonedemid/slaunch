#include <sl/menu/hb/Vista.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

namespace sl::menu::hb::vista {

    namespace {

        constexpr const char *kDir        = "sdmc:/switch/vista/";
        constexpr const char *kNro        = "sdmc:/switch/vista/vista.nro";
        constexpr const char *kForwarders = "sdmc:/switch/vista/forwarders";
        // "<title id> <game>" while one of slaunch's own .cfg files is in place.
        constexpr const char *kStarted    = "sdmc:/slaunch/vista_game.txt";

        // Vista's icon has the same id on every console: Vista and sphaira both
        // make it from a hash, of a fixed name and of kNro's path.
        constexpr u64 kIcons[] = {
            0x055043A4E7895000ULL,   // made by Vista
            0x05378EACA0016000ULL,   // made by sphaira, and the .nsp going round
        };

        bool Exists(const std::string &p) {
            struct stat st;
            return stat(p.c_str(), &st) == 0;
        }

        // At most `cap` bytes: a file larger than that is not one of these.
        std::string Read(const std::string &path, size_t cap) {
            std::string out;
            FILE *fp = fopen(path.c_str(), "rb");
            if (!fp) return out;
            char buf[4096];
            size_t n;
            while (out.size() <= cap && (n = fread(buf, 1, sizeof(buf), fp)) > 0) out.append(buf, n);
            fclose(fp);
            if (out.size() > cap) out.clear();
            return out;
        }

        // What Vista accepts after -r.
        bool ValidId(const std::string &id) {
            return !id.empty() && id.size() < 32 &&
                   std::all_of(id.begin(), id.end(), [](unsigned char c) {
                       return isalnum(c) || c == '_' || c == '-';
                   });
        }

        // FNV-1a, as the other shortcuts' icon keys.
        u64 Hash(const std::string &s) {
            u64 h = 1469598103934665603ULL;
            for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
            return h ? h : 1;
        }

        std::string CfgPath(u64 id) {
            char p[80];
            snprintf(p, sizeof(p), "%s/%016llx.cfg", kForwarders, (unsigned long long)id);
            return p;
        }

        // A shortcut's file is "<nro>\0<arguments>\0", the arguments being the
        // .nro again and, for a game's, " -r <title id>".
        struct Cfg { std::string nro, game; };
        Cfg ReadCfg(const std::string &path) {
            const std::string b = Read(path, 4096);
            Cfg c;
            const size_t end = b.find('\0');
            if (end == std::string::npos || end == 0) return c;
            c.nro = b.substr(0, end);
            const std::string args = b.c_str() + end + 1;
            const size_t r = args.find(" -r ");
            if (r != std::string::npos) c.game = args.substr(r + 4, args.find(' ', r + 4) - (r + 4));
            return c;
        }

        bool ReadStarted(u64 &id, std::string &game) {
            unsigned long long v = 0;
            char g[32] = {};
            if (sscanf(Read(kStarted, 256).c_str(), "%llx %31s", &v, g) != 2) return false;
            id = v;
            game = g;
            return true;
        }

        // Vista's icon is itself again: its own file goes back. With none put
        // aside, only a file that still says what slaunch wrote goes: Vista may
        // have written one since, or the console stopped before slaunch did.
        void Restore() {
            u64 id = 0;
            std::string game;
            if (ReadStarted(id, game)) {
                const std::string path = CfgPath(id), saved = path + ".slaunch";
                if (Exists(saved)) {
                    remove(path.c_str());   // FAT renames over nothing that is there
                    rename(saved.c_str(), path.c_str());
                } else if (ReadCfg(path).game == game) {
                    remove(path.c_str());
                }
            }
            remove(kStarted);
        }

        // Where the Vita's drives are: Vista's setting, or beside Vista.
        std::string VitaRoot() {
            const std::string yml = Read(std::string(kDir) + "config.yml", 1 << 20);
            const std::string key = "pref-path:";
            for (size_t p = yml.find(key); p != std::string::npos; p = yml.find(key, p + 1)) {
                if (p && yml[p - 1] != '\n') continue;
                std::string v = yml.substr(p + key.size(), yml.find('\n', p) - (p + key.size()));
                const char *junk = " \t\r\"'";
                const size_t a = v.find_first_not_of(junk);
                if (a == std::string::npos) break;
                v = v.substr(a, v.find_last_not_of(junk) - a + 1);
                if (v.back() != '/') v += '/';
                if (Exists(v + "ux0/app")) return v;
                break;
            }
            return std::string(kDir) + "vita/";
        }

        u32 Le(const std::string &b, size_t at, int bytes) {
            u32 v = 0;
            for (int i = 0; i < bytes; i++) v |= (u32)(unsigned char)b[at + i] << (8 * i);
            return v;
        }

        // TITLE in a param.sfo: a 20-byte header, then 16 bytes per entry that
        // point into a table of names and a table of values.
        std::string SfoTitle(const std::string &b) {
            if (b.size() < 20 || memcmp(b.data(), "\0PSF", 4) != 0) return {};
            const u64 keys = Le(b, 8, 4), data = Le(b, 12, 4), n = Le(b, 16, 4);
            for (u64 i = 0; i < n && 20 + (i + 1) * 16 <= b.size(); i++) {
                const size_t e = 20 + i * 16;
                const u64 key = keys + Le(b, e, 2), len = Le(b, e + 4, 4), at = data + Le(b, e + 12, 4);
                if (key >= b.size() || strcmp(b.c_str() + key, "TITLE") != 0) continue;
                if (at > b.size() || len > b.size() - at) return {};
                std::string t = b.substr(at, len);
                t.resize(strlen(t.c_str()));                   // the length counts the NUL
                for (char &c : t) if ((unsigned char)c < ' ') c = ' ';   // some titles have two lines
                const size_t a = t.find_first_not_of(' ');
                return a == std::string::npos ? std::string() : t.substr(a, t.find_last_not_of(' ') - a + 1);
            }
            return {};
        }

    } // namespace

    bool IsVista(const std::string &nro) {
        const size_t slash = nro.find_last_of('/');
        return strcasecmp(nro.c_str() + (slash == std::string::npos ? 0 : slash + 1), "vista.nro") == 0;
    }

    std::vector<Shortcut> Games(const std::vector<Shortcut> &known) {
        std::vector<Shortcut> out;
        if (!Exists(kDir)) return out;
        const std::string apps = VitaRoot() + "ux0/app/";
        DIR *d = opendir(apps.c_str());
        if (!d) return out;
        while (struct dirent *e = readdir(d)) {
            const std::string id = e->d_name;
            if (!ValidId(id)) continue;
            Shortcut s;
            s.nro = kNro;
            // The game's folder and not "-r <id>": nothing hands this to Vista
            // (see Prepare), and the menu names an entry's own picture after the
            // last part of its argv.
            s.argv = "\"" + s.nro + "\" \"" + apps + id + "\"";
            if (s.argv.size() >= 512) continue;
            const auto k = std::find_if(known.begin(), known.end(),
                                        [&](const Shortcut &o) { return o.argv == s.argv; });
            if (k != known.end()) { out.push_back(*k); continue; }

            const std::string sfo = Read(apps + id + "/sce_sys/param.sfo", 1 << 16);
            if (sfo.empty()) continue;   // not a game, or not all there yet
            s.name = SfoTitle(sfo);
            if (s.name.empty()) s.name = id;
            s.category = kCategory;
            s.icon_path = std::string(kDir) + "icons/" + id + ".png";   // chosen in Vista
            if (!Exists(s.icon_path)) s.icon_path = apps + id + "/sce_sys/icon0.png";
            s.icon_key = Hash("vita:" + id);
            out.push_back(std::move(s));
        }
        closedir(d);
        std::sort(out.begin(), out.end(), [](const Shortcut &a, const Shortcut &b) {
            const int c = strcasecmp(a.name.c_str(), b.name.c_str());
            return c != 0 ? c < 0 : a.argv < b.argv;
        });
        return out;
    }

    std::string GameOf(const std::string &argv) {
        const std::string mark = "/ux0/app/";
        const size_t p = argv.rfind(mark);
        if (p == std::string::npos) return {};
        std::string id = argv.substr(p + mark.size());
        if (!id.empty() && id.back() == '"') id.pop_back();
        return ValidId(id) ? id : std::string();
    }

    u64 TitleFor(const std::string &game, const std::function<bool(u64)> &installed,
                 u64 named, bool &own) {
        own = false;
        u64 ours = 0;
        std::string started;
        ReadStarted(ours, started);
        if (DIR *d = game.empty() ? nullptr : opendir(kForwarders)) {
            u64 found = 0;
            while (struct dirent *e = readdir(d)) {
                char *end = nullptr;
                const u64 id = strtoull(e->d_name, &end, 16);
                if (end != e->d_name + 16 || strcmp(end, ".cfg") != 0) continue;
                if (id == ours || !installed(id)) continue;
                if (ReadCfg(CfgPath(id)).game == game) { found = id; break; }
            }
            closedir(d);
            if (found) { own = true; return found; }
        }
        for (u64 id : kIcons) if (installed(id)) return id;
        return named;
    }

    std::string Started(u64 id) {
        u64 at = 0;
        std::string game;
        return ReadStarted(at, game) && at == id ? game : std::string();
    }

    bool Prepare(u64 id, const std::string &game) {
        Restore();
        if (game.empty()) return true;
        if (!ValidId(game)) return false;

        const std::string path = CfgPath(id), saved = path + ".slaunch";
        std::string nro = ReadCfg(path).nro;
        if (nro.empty()) nro = kNro;
        const std::string quoted = nro.find_first_of(" \t") == std::string::npos ? nro : "\"" + nro + "\"";
        const std::string body = nro + '\0' + quoted + " -r " + game + '\0';

        mkdir(kForwarders, 0777);
        // Noted first, so a crash halfway is still put right by the next Restore.
        FILE *fp = fopen(kStarted, "w");
        if (!fp) return false;
        fprintf(fp, "%016llx %s\n", (unsigned long long)id, game.c_str());
        bool ok = fclose(fp) == 0;
        if (ok && Exists(path)) {
            remove(saved.c_str());
            ok = rename(path.c_str(), saved.c_str()) == 0;
        }
        if (ok) {
            fp = fopen(path.c_str(), "wb");
            ok = fp && fwrite(body.data(), 1, body.size(), fp) == body.size();
            if (fp && fclose(fp) != 0) ok = false;
        }
        if (!ok) Restore();
        return ok;
    }

} // namespace sl::menu::hb::vista
