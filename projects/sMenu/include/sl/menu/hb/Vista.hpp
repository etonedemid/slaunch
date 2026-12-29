#pragma once
#include <sl/menu/hb/Shortcuts.hpp>
#include <functional>
#include <string>
#include <vector>

// Vista (github.com/aks796/Vista): PlayStation Vita games on this console.
//
// Vista is a 32-bit program that needs a HOME Menu title of its own, so none of
// slaunch's ways to run a .nro start it: applet mode has too little memory, and
// under a donor game Atmosphere would keep picking slaunch's loader
// (exefs/main) over the core Vista installs there (exefs.nsp).
//
// What does start one of its games is what Vista's own HOME Menu shortcuts do:
// Vista reads sdmc:/switch/vista/forwarders/<its title id>.cfg and goes straight
// into the game that names. So slaunch starts Vista's icon with such a file in
// place, and takes the file away before it starts anything else.
namespace sl::menu::hb::vista {

    inline constexpr const char *kCategory = "Sony - PlayStation Vita";   // as RetroArch names it

    // A path to Vista's .nro, wherever it is on the card.
    bool IsVista(const std::string &nro);

    // The games installed in Vista, by name. An entry of `known` that is still
    // there is taken as it is, so looking again reads only what is new.
    std::vector<Shortcut> Games(const std::vector<Shortcut> &known = {});

    // The Vita title id in one of those shortcuts' argv; empty for any other.
    std::string GameOf(const std::string &argv);

    // The title that starts `game`: the game's own shortcut if Vista made one
    // (`own` is then true), else Vista's icon. 0: neither is installed. `named`
    // is an installed title called Vista, for an icon made some other way.
    u64 TitleFor(const std::string &game, const std::function<bool(u64)> &installed,
                 u64 named, bool &own);

    // The game slaunch last started under Vista's icon `id`; empty if none.
    std::string Started(u64 id);

    // Call before starting any title: `game` starts when `id` (Vista's icon)
    // does. Empty: `id` starts as itself. False: the card could not be written.
    bool Prepare(u64 id, const std::string &game);

} // namespace sl::menu::hb::vista
