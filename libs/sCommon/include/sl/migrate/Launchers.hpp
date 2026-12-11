#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// Other HOME menus a console comes from: uLaunch (XorTroll), and CardsNX with
// HomeNX before it (one project: HomeNX became CardsNX in 2026-11). Each replaces
// qlaunch with atmosphere/contents/0100000000001000/exefs.nsp and leaves tools
// behind that can put it back over slaunch:
//   - uLaunch's uManager calls the menu "active" whenever that folder exists, so
//     its Deactivate deletes the folder - slaunch - and its Update reinstalls
//     uLaunch.
//   - CardsNX's NXToggle writes its exefs.nsp back on Install or Update.
//   - HomeNX and CardsNX put their own loader in sdmc:/hbmenu.nro and keep the
//     user's own as hbmenu.nro.homenx-original. slaunch's homebrew menu runs
//     hbmenu.nro.
//   - CardsNX's "minimal" boot renames a module's boot2.flag (sys-clk) to
//     boot2.homenx-disabled, and only CardsNX turns it back.
// This leaves their settings folders alone: the user can still go back to one,
// and slaunch's first run reads them (projects/sMenu/source/sl/menu/cfg/Import.cpp).
//
// Header-only and nothing Switch-specific: `root` is "sdmc:" on the console (the
// installer and the menu) and a temp folder in scripts/qext/test_import.cpp.
namespace sl::migrate {

    inline bool Exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }
    inline bool IsDir(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

    // The application name in an .nro's NACP, "" when it has none or the file
    // is not an .nro. Header at 0x10 ("NRO0", total size at +8), then the asset
    // section ("ASET") at that size, whose NACP entry is {offset, size} at +0x18
    // from the asset header. The first language's name is the NACP's first 0x200.
    inline std::string NroName(const std::string &path) {
        FILE *f = fopen(path.c_str(), "rb");
        if (!f) return {};
        std::string name;
        unsigned char hdr[0x20] = {};
        if (fseek(f, 0x10, SEEK_SET) == 0 && fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
            !memcmp(hdr, "NRO0", 4)) {
            uint32_t size = 0;
            memcpy(&size, hdr + 8, 4);
            unsigned char aset[0x38] = {};
            if (fseek(f, (long)size, SEEK_SET) == 0 && fread(aset, 1, sizeof(aset), f) == sizeof(aset) &&
                !memcmp(aset, "ASET", 4)) {
                uint64_t off = 0, len = 0;
                memcpy(&off, aset + 0x18, 8);
                memcpy(&len, aset + 0x20, 8);
                char n[0x201] = {};
                if (len >= 0x200 && fseek(f, (long)(size + off), SEEK_SET) == 0 &&
                    fread(n, 1, 0x200, f) == 0x200)
                    name = n;
            }
        }
        fclose(f);
        return name;
    }

    struct Found {
        bool ulaunch = false;
        bool cardsnx = false;      // CardsNX, or HomeNX before it
        bool homenx  = false;      // HomeNX's folder names: the user never updated to CardsNX
        bool Any() const { return ulaunch || cardsnx; }
        // "uLaunch", "CardsNX", "uLaunch and HomeNX", ...
        std::string Names() const {
            std::string s = ulaunch ? "uLaunch" : "";
            if (cardsnx) s += std::string(s.empty() ? "" : " and ") + (homenx ? "HomeNX" : "CardsNX");
            return s;
        }
    };

    inline Found Detect(const std::string &root) {
        Found f;
        f.ulaunch = IsDir(root + "/ulaunch") || Exists(root + "/switch/uManager.nro");
        const bool cards = IsDir(root + "/config/CardsNX") || IsDir(root + "/switch/CardsNX");
        const bool home  = IsDir(root + "/config/SwitchU") || IsDir(root + "/switch/SwitchU");
        f.cardsnx = cards || home || IsDir(root + "/switch/NXToggle") ||
                    Exists(root + "/hbmenu.nro.homenx-original") ||
                    IsDir(root + "/atmosphere/contents/0100000000001000-homenx-off");
        // CardsNX v2 moves config/SwitchU into config/CardsNX and renames its
        // settings.json to home.json, so home.json is what an update leaves.
        f.homenx = home && !Exists(root + "/config/CardsNX/home.json") && !IsDir(root + "/switch/CardsNX");
        return f;
    }

    // One change that keeps an old menu from coming back over slaunch.
    struct Fix {
        enum Kind { Delete, DeleteTree, Move } kind;
        std::string path;
        std::string to;     // Move only
        std::string what;   // one line for the screen
    };
    struct Plan {
        std::vector<Fix>         fixes;
        std::vector<std::string> notes;   // what it found but cannot fix
    };

    inline Plan PlanCleanup(const std::string &root) {
        Plan p;
        const std::string home = root + "/atmosphere/contents/0100000000001000";
        // Atmosphere takes exefs.nsp as the whole program and lays loose exefs/
        // files over it, so slaunch would still run - but on what remains of the
        // other menu's files, and only until something deletes the loose ones.
        if (Exists(home + "/exefs.nsp"))
            p.fixes.push_back({Fix::Delete, home + "/exefs.nsp", "", "Deletes the old menu's HOME file (exefs.nsp)"});
        if (Exists(home + "/exefs.nsp.disabled"))
            p.fixes.push_back({Fix::Delete, home + "/exefs.nsp.disabled", "", "Deletes CardsNX's switched-off HOME file"});
        if (Exists(root + "/switch/uManager.nro"))
            p.fixes.push_back({Fix::Delete, root + "/switch/uManager.nro", "",
                               "Deletes uManager, which deletes slaunch when it turns uLaunch off"});
        for (const char *d : { "/switch/NXToggle", "/switch/HomeNX-Toggle" })
            if (IsDir(root + d))
                p.fixes.push_back({Fix::DeleteTree, root + d, "",
                                   "Deletes " + std::string(d + 8) + ", which can put CardsNX back over slaunch"});
        // The loader puts the user's own hbmenu back when it runs with no
        // request; slaunch never sends it one, so this does it instead.
        const std::string hb = root + "/hbmenu.nro";
        if (Exists(hb + ".homenx-original"))
            p.fixes.push_back({Fix::Move, hb + ".homenx-original", hb,
                               "Puts your own hbmenu.nro back in place of HomeNX's loader"});
        else if (NroName(hb) == "HomeNX-Loader")
            p.notes.push_back("Copy Atmosphere's hbmenu.nro over HomeNX's loader in sdmc:/hbmenu.nro");
        // Modules CardsNX's minimal boot stopped. Its own music module is the
        // exception: that one only ever runs for CardsNX.
        if (DIR *d = opendir((root + "/atmosphere/contents").c_str())) {
            while (dirent *e = readdir(d)) {
                const std::string id = e->d_name;
                if (id.size() != 16 || id == "4200000000484D59") continue;
                const std::string flags = root + "/atmosphere/contents/" + id + "/flags";
                if (!Exists(flags + "/boot2.homenx-disabled") || Exists(flags + "/boot2.flag")) continue;
                const std::string name = id == "00FF0000636C6BFF" ? "sys-clk" : id;
                p.fixes.push_back({Fix::Move, flags + "/boot2.homenx-disabled", flags + "/boot2.flag",
                                   "Lets " + name + " start with the console again (CardsNX stopped it)"});
            }
            closedir(d);
        }
        return p;
    }

    inline void DeleteTree(const std::string &path) {
        if (DIR *d = opendir(path.c_str())) {
            while (dirent *e = readdir(d)) {
                const std::string n = e->d_name;
                if (n != "." && n != "..") DeleteTree(path + "/" + n);
            }
            closedir(d);
            rmdir(path.c_str());
        } else {
            remove(path.c_str());
        }
    }

    // Applies every fix and returns false if any did not take; it still tries
    // the rest. A Move over an existing file goes through a side name, because
    // the console's file system will not rename onto a file that is there: it
    // deletes the old one only once the new one is in place.
    inline bool ApplyCleanup(const std::vector<Fix> &fixes) {
        bool ok = true;
        for (const Fix &f : fixes) {
            switch (f.kind) {
                case Fix::Delete:     remove(f.path.c_str()); break;
                case Fix::DeleteTree: DeleteTree(f.path);     break;
                case Fix::Move: {
                    const std::string side = f.to + ".sl-old";
                    const bool had = Exists(f.to);
                    if (had && rename(f.to.c_str(), side.c_str()) != 0) { ok = false; continue; }
                    if (rename(f.path.c_str(), f.to.c_str()) == 0) { if (had) remove(side.c_str()); }
                    else if (had) rename(side.c_str(), f.to.c_str());
                    break;
                }
            }
            if (Exists(f.path)) ok = false;
        }
        return ok;
    }

}
