#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Brings someone's setup over from the HOME menu they had before slaunch, at
// their first run (and later from Theming). What comes over:
//
//   uLaunch (1.x per account, 1.0-1.1's shared menu, 0.3.x's entries):
//     the menu's order, folders, renamed games and homebrew, homebrew and
//     RetroArch entries (as pins and shortcuts), custom icons, and the active
//     theme's background (a wallpaper) and main music (a track).
//   CardsNX, or HomeNX before it (the console's, not one account's):
//     folders and custom pages (as collections), its own order and sort,
//     hidden cards, renames, the covers and backgrounds the user picked for
//     games, the wallpaper and the pictures in its backgrounds folder, the
//     SteamGridDB key, the language, and - only when the user says yes - the
//     Discord sign-ins (slaunch runs the same Discord client, same file).
//
// It changes and removes nothing of theirs, and replaces nothing of slaunch's:
// it merges into this account's lists and keeps any picture already in place.
// Pure file I/O, nothing Switch-specific: `root` is "sdmc:" on the console and
// a temp folder in scripts/qext/test_import.cpp.
namespace sl::menu::cfg::import {

    enum class From { ULaunch, CardsNX };

    struct Source {
        From        from = From::ULaunch;
        std::string name;                 // "uLaunch", "CardsNX" or "HomeNX"
        std::string dir;                  // uLaunch: this account's menu; CardsNX: its config folder
        int         ulaunch_format = 0;   // 1: 0.3.x entries/*.json, 2: 1.x <n>.m.json
        std::vector<std::string> discord; // its Discord sign-ins, by name
    };

    // What this account can bring over (uid = AccountUid's two halves).
    // Empty when there is nothing, or the build has no JSON reader.
    std::vector<Source> Find(const std::string &root, uint64_t uid0, uint64_t uid1);

    // "uLaunch", "uLaunch and CardsNX"
    std::string Names(const std::vector<Source> &sources);

    struct Result {
        int folders = 0, ordered = 0, names = 0, hidden = 0, pins = 0, shortcuts = 0;
        int pictures = 0, wallpapers = 0, songs = 0;
        bool sgdb_key = false, discord = false;
        std::string wallpaper;   // the copy of the wallpaper that was on: the new theme's
        std::string theme;       // a name for that theme ("uLaunch - Name", "CardsNX")
        // "3 folders, 12 names, 2 wallpapers"; `tr` translates each word (the menu's T).
        std::string Summary(const char *(*tr)(const char *) = nullptr) const;
    };

    // Writes into `user_dir` (this account's slaunch config folder) and the
    // shared folders under root/slaunch. Copies Discord sign-ins only with `discord`.
    Result Run(const Source &src, const std::string &root, const std::string &user_dir, bool discord);

    // uLaunch's folder name for an account: its bytes as 3210-54-76-98-15..10.
    std::string ULaunchAccount(uint64_t uid0, uint64_t uid1);
    // CardsNX's id for an .nro: 0xFF in the top byte, std::hash of the path below.
    uint64_t CardsHomebrewId(const std::string &sdmc_path);

}
