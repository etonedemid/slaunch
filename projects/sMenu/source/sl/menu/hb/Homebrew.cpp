#include <sl/menu/hb/Homebrew.hpp>
#include <sl/menu/cfg/UserCfg.hpp>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <unordered_map>
#include <mutex>

#ifdef SL_LIBNX_MASTER   // see os::GetAppName
#define SL_NACP_LANG(n) (n).lang_data.lang
#else
#define SL_NACP_LANG(n) (n).lang
#endif

namespace sl::menu::hb {

    namespace {
        // NRO header: "NRO0" magic at 0x10, total NRO size (u32) at 0x18. Right
        // after the NRO (at file offset == size) sits an optional asset blob:
        //   struct AssetHeader { u32 magic("ASET"); u32 version;
        //                        AssetSection icon, nacp, romfs; };
        //   struct AssetSection { u64 offset; u64 size; };  // offsets from ASET start
        struct AssetSection { u64 offset; u64 size; };
        struct AssetHeader {
            u32 magic;
            u32 version;
            AssetSection icon;
            AssetSection nacp;
            AssetSection romfs;
        };
        constexpr u32 NroMagic = 0x304F524E; // "NRO0"
        constexpr u32 AsetMagic = 0x54455341; // "ASET"

        // Small FNV-1a hash of the path -> stable icon cache key.
        u64 HashPath(const std::string &s) {
            u64 h = 1469598103934665603ULL;
            for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
            return h ? h : 1;
        }

        std::string BaseName(const std::string &path) {
            size_t slash = path.find_last_of('/');
            std::string b = (slash == std::string::npos) ? path : path.substr(slash + 1);
            size_t dot = b.find_last_of('.');
            if (dot != std::string::npos) b = b.substr(0, dot);
            return b;
        }

        // Pull the display name (NACP) + extract the icon JPEG for one NRO.
        void ReadMeta(HbEntry &e) {
            FILE *fp = fopen(e.path.c_str(), "rb");
            if (!fp) return;

            u32 magic = 0, nro_size = 0;
            if (fseek(fp, 0x10, SEEK_SET) != 0 || fread(&magic, 4, 1, fp) != 1 ||
                magic != NroMagic ||
                fseek(fp, 0x18, SEEK_SET) != 0 || fread(&nro_size, 4, 1, fp) != 1) {
                fclose(fp); return;
            }

            AssetHeader ah = {};
            if (fseek(fp, nro_size, SEEK_SET) != 0 || fread(&ah, sizeof(ah), 1, fp) != 1 ||
                ah.magic != AsetMagic) {
                fclose(fp); return;   // no assets -> keep the file-base name
            }

            // NACP name: American English (index 0), else the first non-empty.
            if (ah.nacp.size >= sizeof(NacpStruct)) {
                static NacpStruct nacp;   // 0x4000 bytes - keep off the stack
                if (fseek(fp, nro_size + ah.nacp.offset, SEEK_SET) == 0 &&
                    fread(&nacp, sizeof(nacp), 1, fp) == 1) {
                    const NacpLanguageEntry *pick = nullptr;
                    if (SL_NACP_LANG(nacp)[0].name[0]) pick = &SL_NACP_LANG(nacp)[0];
                    else for (int i = 1; i < 16; i++)
                        if (SL_NACP_LANG(nacp)[i].name[0]) { pick = &SL_NACP_LANG(nacp)[i]; break; }
                    if (pick) {
                        char nm[0x201] = {};
                        memcpy(nm, pick->name, sizeof(pick->name));
                        if (nm[0]) e.name = nm;
                    }
                }
            }

            // Icon: extract the JPEG to the cache so the UI can load it. Every
            // caller into ReadMeta has already decided a (re-)extract is
            // warranted (the mtime check in Scan/Resolve, or ReadOne's caller
            // asking for this one NRO specifically), so this just writes -
            // no same-size-means-same-content guess, which a same-sized but
            // different icon would have quietly defeated anyway.
            if (ah.icon.size > 0 && ah.icon.size < 512 * 1024) {
                e.icon_key = HashPath(e.path);
                char out[96];
                snprintf(out, sizeof(out), "sdmc:/slaunch/%s/%016llX.jpg",
                         IconDir, (unsigned long long)e.icon_key);
                std::vector<u8> buf(ah.icon.size);
                if (fseek(fp, nro_size + ah.icon.offset, SEEK_SET) == 0 &&
                    fread(buf.data(), 1, buf.size(), fp) == buf.size()) {
                    FILE *of = fopen(out, "wb");
                    if (of) { fwrite(buf.data(), 1, buf.size(), of); fclose(of); }
                }
            }
            fclose(fp);
        }

        // Manifest: one line per .nro we've already parsed, so we never re-read an
        // NRO we've seen before - unless its mtime has moved on, which is what
        // makes replacing a .nro (a new build, a new icon) actually take effect
        // instead of leaving the previous run's name/icon stuck until the cache
        // is cleared by hand. Line format: key\tpath\tname\tmtime
        constexpr const char *ManifestPath = "sdmc:/slaunch/cache/hb_manifest.txt";

        // Serialises manifest read-modify-write: Scan() (browser thread) and
        // Resolve() (pin-resolve thread) can run at once and must not clobber it.
        std::mutex g_manifest_mutex;

        struct CacheRec { u64 icon_key; std::string name; time_t mtime = 0; };

        void LoadManifest(std::unordered_map<std::string, CacheRec> &m) {
            FILE *fp = fopen(ManifestPath, "r");
            if (!fp) return;
            std::string text;
            while (cfg::ReadLine(fp, text)) {
                char *line = text.data();
                char *p = line, *end = nullptr;
                u64 key = strtoull(p, &end, 10); if (*end != '\t') continue; p = end + 1;
                char *tab = strchr(p, '\t'); if (!tab) continue;  // path \t name \t mtime
                *tab = '\0';
                char *name = tab + 1;
                // Older manifests (pre-mtime) have no trailing field; treat as
                // mtime 0, which will simply miss every entry once and refresh
                // it - a one-time cost, not a bug.
                char *mtab = strrchr(name, '\t');
                long long mtime = 0;
                if (mtab) { *mtab = '\0'; mtime = strtoll(mtab + 1, nullptr, 10); }
                if (p[0]) m[p] = CacheRec{ key, std::string(name), (time_t)mtime };
            }
            fclose(fp);
        }

        void SaveManifest(const std::unordered_map<std::string, CacheRec> &m) {
            FILE *fp = fopen(ManifestPath, "w");
            if (!fp) return;
            for (auto &kv : m) {
                // Names never contain tab/newline in practice; guard anyway.
                std::string nm = kv.second.name;
                for (char &c : nm) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
                fprintf(fp, "%llu\t%s\t%s\t%lld\n",
                        (unsigned long long)kv.second.icon_key, kv.first.c_str(), nm.c_str(),
                        (long long)kv.second.mtime);
            }
            fclose(fp);
        }

        time_t FileMtime(const std::string &path) {
            struct stat st;
            return stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
        }

        void ScanDir(const std::string &dir, std::vector<HbEntry> &out, int depth,
                     std::unordered_map<std::string, CacheRec> &old_m,
                     std::unordered_map<std::string, CacheRec> &new_m, bool &changed) {
            if (depth > 6) return;   // guard against symlink loops / deep trees
            DIR *d = opendir(dir.c_str());
            if (!d) return;
            struct dirent *ent;
            while ((ent = readdir(d)) != nullptr) {
                if (ent->d_name[0] == '.') continue;
                std::string p = dir + "/" + ent->d_name;
                if (ent->d_type == DT_DIR) {
                    ScanDir(p, out, depth + 1, old_m, new_m, changed);
                } else {
                    size_t n = strlen(ent->d_name);
                    if (n <= 4 || strcasecmp(ent->d_name + n - 4, ".nro") != 0) continue;

                    HbEntry e;
                    e.path = p;
                    const time_t mtime = FileMtime(p);
                    auto it = old_m.find(p);
                    if (it != old_m.end() && it->second.mtime == mtime) {
                        e.name     = it->second.name;   // unchanged since last scan: no read
                        e.icon_key = it->second.icon_key;
                    } else {
                        // New, or replaced since the last scan: parse NACP + extract icon.
                        e.name = BaseName(p);
                        ReadMeta(e);
                        changed = true;
                    }
                    new_m[p] = CacheRec{ e.icon_key, e.name, mtime };
                    out.push_back(std::move(e));
                }
            }
            closedir(d);
        }
    }

    HbEntry ReadOne(const std::string &path) {
        mkdir("sdmc:/slaunch", 0777);
        mkdir("sdmc:/slaunch/cache", 0777);
        mkdir("sdmc:/slaunch/cache/hbicons", 0777);
        HbEntry e;
        e.path = path;
        e.name = BaseName(path);
        ReadMeta(e);
        return e;
    }

    void Resolve(std::vector<HbEntry> &entries) {
        mkdir("sdmc:/slaunch", 0777);
        mkdir("sdmc:/slaunch/cache", 0777);
        mkdir("sdmc:/slaunch/cache/hbicons", 0777);

        std::lock_guard<std::mutex> lk(g_manifest_mutex);
        std::unordered_map<std::string, CacheRec> m;
        LoadManifest(m);
        bool changed = false;
        for (auto &e : entries) {
            const time_t mtime = FileMtime(e.path);
            auto it = m.find(e.path);
            if (it != m.end() && it->second.mtime == mtime) {
                e.name     = it->second.name;      // unchanged since last resolve: no read
                e.icon_key = it->second.icon_key;
            } else {
                if (e.name.empty()) e.name = BaseName(e.path);
                ReadMeta(e);                        // new, or replaced: parse + extract icon
                m[e.path] = CacheRec{ e.icon_key, e.name, mtime };
                changed = true;
            }
        }
        if (changed) SaveManifest(m);   // merge-only (never prunes other entries)
    }

    std::vector<HbEntry> Scan() {
        mkdir("sdmc:/slaunch", 0777);
        mkdir("sdmc:/slaunch/cache", 0777);
        mkdir("sdmc:/slaunch/cache/hbicons", 0777);

        // Reuse manifest names/icons for any .nro we've seen before (icons already
        // on disk); parse only ones new to the manifest. Rewrite only if it changed.
        std::lock_guard<std::mutex> lk(g_manifest_mutex);
        std::unordered_map<std::string, CacheRec> old_m, new_m;
        LoadManifest(old_m);

        std::vector<HbEntry> out;
        out.reserve(4096);
        bool changed = false;
        ScanDir("sdmc:/switch", out, 0, old_m, new_m, changed);

        if (changed || new_m.size() != old_m.size())   // adds, edits, or removals
            SaveManifest(new_m);

        std::sort(out.begin(), out.end(), [](const HbEntry &a, const HbEntry &b) {
            return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
        });
        return out;
    }

} // namespace sl::menu::hb
