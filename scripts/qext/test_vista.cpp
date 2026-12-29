// Vista's games and what starts one (projects/sMenu/source/sl/menu/hb/Vista.cpp),
// on a fake SD card: a folder called "sdmc:" in a temp folder.
//
// g++ -std=c++20 -fsanitize=address,undefined -Iprojects/sMenu/sim/include -Iprojects/sMenu/include -Ilibs/sCommon/include scripts/qext/test_vista.cpp projects/sMenu/source/sl/menu/hb/Vista.cpp -o /tmp/tv && /tmp/tv
#include <sl/menu/hb/Vista.hpp>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <unistd.h>
namespace fs = std::filesystem;
namespace vista = sl::menu::hb::vista;

static int g_bad = 0;
static void Ok(bool ok, const char *what) {
    printf("%-5s %s\n", ok ? "ok" : "FAIL", what);
    g_bad += !ok;
}
static void Put(const std::string &p, const std::string &s) {
    fs::create_directories(fs::path(p).parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
static std::string Get(const std::string &p) {
    std::stringstream s; s << std::ifstream(p, std::ios::binary).rdbuf(); return s.str();
}
static std::string Le(u32 v, int n) { std::string s; while (n--) { s += (char)(v & 255); v >>= 8; } return s; }

// A param.sfo with these text entries, laid out as the Vita's tools do.
static std::string Sfo(const std::vector<std::pair<std::string, std::string>> &kv) {
    std::string index, keys, data;
    for (const auto &[k, v] : kv) {
        const u32 len = (u32)v.size() + 1, max = (len + 3) & ~3u;
        index += Le((u32)keys.size(), 2) + Le(0x0204, 2) + Le(len, 4) + Le(max, 4) + Le((u32)data.size(), 4);
        keys += k + '\0';
        data += v + std::string(max - v.size(), '\0');
    }
    keys.resize((keys.size() + 3) & ~3u);
    const u32 at = 20 + (u32)index.size();
    return std::string("\0PSF", 4) + Le(0x101, 4) + Le(at, 4) + Le(at + (u32)keys.size(), 4) +
           Le((u32)kv.size(), 4) + index + keys + data;
}
// What Vista itself makes of a .cfg (switch32_shortcut_title): the game or "".
static std::string Boots(const std::string &path) {
    const std::string b = Get(path);
    const size_t len = b.find('\0');
    if (len == std::string::npos || len == 0 || len + 1 >= b.size()) return "";
    const char *r = strstr(b.c_str() + len + 1, " -r ");
    std::string id;
    if (r) for (r += 4; isalnum((unsigned char)*r) || *r == '_' || *r == '-'; r++) id += *r;
    return id;
}

int main() {
    char dir[] = "/tmp/slaunch-vista-XXXXXX";
    if (!mkdtemp(dir) || chdir(dir) != 0) return 2;
    const std::string v = "sdmc:/switch/vista/", apps = v + "vita/ux0/app/", fw = v + "forwarders/";
    const u64 kSphaira = 0x05378EACA0016000ULL, kVista = 0x055043A4E7895000ULL, kOwn = 0x0512345678901000ULL;
    const std::string spCfg = fw + "05378eaca0016000.cfg", viCfg = fw + "055043a4e7895000.cfg";
    const std::string icon("sdmc:/switch/vista/vista.nro\0sdmc:/switch/vista/vista.nro\0", 58);
    std::set<u64> have;
    const auto installed = [&](u64 id) { return have.count(id) != 0; };
    bool own = false;
    fs::create_directories("sdmc:/slaunch");

    Ok(vista::Games().empty(), "no Vista: no games");
    Ok(vista::Prepare(0x0100000000010000ULL, "") && !fs::exists("sdmc:/switch"), "and an ordinary launch touches nothing");

    Put(apps + "PCSB00001/sce_sys/param.sfo", Sfo({ { "CATEGORY", "gd" }, { "STITLE", "Short" }, { "TITLE", "Zeta\nTwo " }, { "TITLE_ID", "PCSB00001" } }));
    Put(apps + "PCSE00002/sce_sys/param.sfo", Sfo({ { "TITLE", "alpha" }, { "TITLE_00", "other" } }));
    Put(apps + "VITASHELL/sce_sys/param.sfo", std::string("\0PSF garbage", 12));
    Put(apps + "TRUNCATED/sce_sys/param.sfo", Sfo({ { "TITLE", "A long enough title" } }).substr(0, 50));
    fs::create_directories(apps + "PCSE00003");           // still being installed
    Put(apps + "bad name/sce_sys/param.sfo", Sfo({ { "TITLE", "No" } }));
    Put(v + "icons/PCSE00002.png", "png");
    auto g = vista::Games();
    Ok(g.size() == 4 && g[0].name == "alpha" && g[1].name == "TRUNCATED" && g[2].name == "VITASHELL" && g[3].name == "Zeta Two",
       "names from param.sfo, the id where it has none, sorted");
    Ok(g.size() == 4 && vista::GameOf(g[0].argv) == "PCSE00002" && vista::GameOf(g[3].argv) == "PCSB00001", "each knows its id");
    Ok(g.size() == 4 && g[0].icon_path == v + "icons/PCSE00002.png" && g[3].icon_path == apps + "PCSB00001/sce_sys/icon0.png",
       "the icon chosen in Vista, else the game's");
    Ok(vista::GameOf("\"sdmc:/retroarch/cores/x.nro\" \"/roms/a.sfc\"").empty() && vista::GameOf("").empty(), "other shortcuts are not Vita games");
    Ok(vista::IsVista("sdmc:/switch/vista/Vista.nro") && !vista::IsVista("sdmc:/switch/notvista.nro"), "Vista's .nro is known by name");

    fs::remove_all(apps + "PCSB00001");
    Put(apps + "PCSE00002/sce_sys/param.sfo", Sfo({ { "TITLE", "read again" } }));
    Put(apps + "PCSG00004/sce_sys/param.sfo", Sfo({ { "TITLE", "New" } }));
    g = vista::Games(g);
    Ok(g.size() == 4 && g[0].name == "alpha" && g[1].name == "New", "looking again reads only what is new");

    Put(v + "config.yml", "a: 1\npref-path: \"sdmc:/games/vita\"\nb: 2\n");
    Ok(vista::Games().size() == 4, "a Vita folder that is not there: the usual one");
    Put("sdmc:/games/vita/ux0/app/PCSA00009/sce_sys/param.sfo", Sfo({ { "TITLE", "Moved" } }));
    g = vista::Games();
    Ok(g.size() == 1 && g[0].name == "Moved" && vista::GameOf(g[0].argv) == "PCSA00009", "a Vita folder moved in Vista's settings");
    fs::remove(v + "config.yml");

    Ok(vista::TitleFor("PCSE00002", installed, 0, own) == 0 && !own, "no icon: nothing to start");
    Ok(vista::TitleFor("PCSE00002", installed, 0x05AA, own) == 0x05AA, "an icon made some other way, by its name");
    have = { kSphaira };
    Ok(vista::TitleFor("PCSE00002", installed, 0, own) == kSphaira && !own, "sphaira's icon");
    have = { kSphaira, kVista };
    Ok(vista::TitleFor("", installed, 0, own) == kVista, "Vista's own first");

    // An icon without a file of its own.
    Ok(vista::Prepare(kSphaira, "PCSE00002") && Boots(spCfg) == "PCSE00002" && vista::Started(kSphaira) == "PCSE00002", "a game under sphaira's icon");
    Ok(vista::Started(kVista).empty(), "which is not running under the other");
    Ok(Get(spCfg) == std::string("sdmc:/switch/vista/vista.nro\0sdmc:/switch/vista/vista.nro -r PCSE00002\0", 71), "the file is byte for byte what Vista writes");
    Ok(vista::Prepare(kSphaira, "PCSG00004") && Boots(spCfg) == "PCSG00004", "then another game");
    Ok(vista::Prepare(0x0100000000010000ULL, "") && !fs::exists(spCfg) && vista::Started(kSphaira).empty(), "any other title: the icon is itself again");

    // Vista's own icon has one, which has to come back.
    Put(viCfg, icon);
    Ok(vista::Prepare(kVista, "PCSE00002") && Boots(viCfg) == "PCSE00002", "a game under Vista's own icon");
    Ok(vista::Prepare(kVista, "PCSG00004") && Boots(viCfg) == "PCSG00004", "then another");
    Ok(vista::Prepare(kVista, "") && Get(viCfg) == icon && !fs::exists(viCfg + ".slaunch"), "Vista itself: its own file is back");

    // A game with a shortcut of its own needs nothing put in place.
    Put(fw + "0512345678901000.cfg", std::string("sdmc:/switch/vista/vista.nro\0sdmc:/switch/vista/vista.nro -r PCSE00002\0", 71));
    Ok(vista::TitleFor("PCSE00002", installed, 0, own) == kVista && !own, "a shortcut deleted from the HOME Menu does not count");
    have.insert(kOwn);
    Ok(vista::TitleFor("PCSE00002", installed, 0, own) == kOwn && own, "a game's own shortcut");
    fs::remove(fw + "0512345678901000.cfg");
    vista::Prepare(kVista, "PCSE00002");
    Ok(vista::TitleFor("PCSE00002", installed, 0, own) == kVista && !own, "slaunch's own file is not taken for one");
    vista::Prepare(kVista, "");

    // Stopped halfway.
    Put("sdmc:/slaunch/vista_game.txt", "055043A4E7895000 PCSE00002\n");
    vista::Prepare(1, "");
    Ok(Get(viCfg) == icon, "stopped before anything moved");
    Put("sdmc:/slaunch/vista_game.txt", "055043A4E7895000 PCSE00002\n");
    fs::rename(viCfg, viCfg + ".slaunch");
    Put(viCfg, "sdmc:/swi");
    vista::Prepare(1, "");
    Ok(Get(viCfg) == icon && !fs::exists(viCfg + ".slaunch"), "stopped while writing");
    Ok(!vista::Prepare(kVista, "../x") && Get(viCfg) == icon, "an id Vista would not take is refused");
    fs::remove_all("sdmc:/slaunch");
    Ok(!vista::Prepare(kVista, "PCSE00002") && Get(viCfg) == icon, "a card that takes no files changes nothing");

    chdir("/");
    fs::remove_all(dir);
    printf(g_bad ? "%d FAILED\n" : "all ok\n", g_bad);
    return g_bad != 0;
}
