// Moving over from uLaunch, CardsNX and HomeNX: the installer's cleanup
// (libs/sCommon/include/sl/migrate/Launchers.hpp) and the menu's import
// (projects/sMenu/source/sl/menu/cfg/Import.cpp), on fake SD cards in a temp folder.
//
// g++ -std=c++17 -fsanitize=address,undefined -I projects/sMenu/include -I libs/sCommon/include -idirafter libs/discord scripts/qext/test_import.cpp projects/sMenu/source/sl/menu/cfg/Import.cpp -x c libs/discord/third_party/yyjson.c -o /tmp/ti && /tmp/ti
#include <sl/menu/cfg/Import.hpp>
#include <sl/migrate/Launchers.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <utime.h>
#include <vector>

namespace imp = sl::menu::cfg::import;
namespace mig = sl::migrate;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECK_EQ(a, b) do { const auto _a = (a); const auto _b = (b); if (!(_a == _b)) { \
    fprintf(stderr, "%s:%d: %s\n   got: %s\n  want: %s\n", __FILE__, __LINE__, #a, Show(_a).c_str(), Show(_b).c_str()); g_fail++; } } while (0)

static std::string Show(const std::string &s) { return "\"" + s + "\""; }
static std::string Show(int v) { return std::to_string(v); }
static std::string Show(size_t v) { return std::to_string(v); }
static std::string Show(const std::vector<std::string> &v) {
    std::string s = "[";
    for (const auto &x : v) s += "\n    " + Show(x);
    return s + "]";
}

static void MkDirs(const std::string &path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0777);
}
static void Put(const std::string &path, const std::string &data) {
    MkDirs(path.substr(0, path.find_last_of('/')));
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) { perror(path.c_str()); exit(2); }
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static std::string Get(const std::string &path) {
    std::string s;
    if (FILE *f = fopen(path.c_str(), "rb")) {
        char b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
        fclose(f);
    }
    return s;
}
static std::vector<std::string> Lines(const std::string &path) {
    std::vector<std::string> v;
    std::string s = Get(path), cur;
    for (char c : s) {
        if (c == '\n') { if (!cur.empty()) v.push_back(cur); cur.clear(); }
        else cur += c;
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}
static bool Exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }
static std::string Hex(uint64_t v) { char b[17]; snprintf(b, sizeof(b), "%016llX", (unsigned long long)v); return b; }

static std::string g_base;
static std::string NewRoot(const char *name) {
    const std::string r = g_base + "/" + name;
    MkDirs(r);
    return r;
}

// Whole pictures, and a JPEG cut short (no end marker).
static const std::string kPng  = std::string("\x89PNG\r\n\x1a\n", 8) + std::string(40, 'p') + std::string("IEND\xae\x42\x60\x82", 8);
static const std::string kJpg  = std::string("\xff\xd8\xff\xe0", 4) + std::string(60, 'j') + std::string("\xff\xd9", 2);
static const std::string kJpgCut = std::string("\xff\xd8\xff\xe0", 4) + std::string(60, 'j');

// An .nro with only what NroName reads: the header, the asset header, a NACP name.
static std::string FakeNro(const char *name) {
    std::string f(0x100 + 0x38 + 0x4000, '\0');
    memcpy(&f[0x10], "NRO0", 4);
    const uint32_t size = 0x100;
    memcpy(&f[0x18], &size, 4);
    memcpy(&f[0x100], "ASET", 4);
    const uint64_t off = 0x38, len = 0x4000;
    memcpy(&f[0x100 + 0x18], &off, 8);
    memcpy(&f[0x100 + 0x20], &len, 8);
    memcpy(&f[0x100 + 0x38], name, strlen(name));
    return f;
}

static void TestNames() {
    CHECK_EQ(imp::ULaunchAccount(0x0706050403020100ULL, 0x0F0E0D0C0B0A0908ULL),
             std::string("03020100-0504-0706-0908-0f0e0d0c0b0a"));
    const uint64_t id = imp::CardsHomebrewId("sdmc:/switch/x.nro");
    CHECK((id >> 56) == 0xFF);
    CHECK(id == imp::CardsHomebrewId("sdmc:/switch/x.nro"));
    CHECK(id != imp::CardsHomebrewId("sdmc:/switch/y.nro"));
    CHECK_EQ(imp::Names({ { imp::From::ULaunch, "uLaunch", "", 2, {} }, { imp::From::CardsNX, "CardsNX", "", 0, {} } }),
             std::string("uLaunch and CardsNX"));
    imp::Result r;
    r.folders = 2; r.names = 1; r.wallpapers = 3; r.sgdb_key = true;
    CHECK_EQ(r.Summary(), std::string("2 folders, 1 name, 3 wallpapers, the SteamGridDB key"));
    CHECK_EQ(imp::Result().Summary(), std::string(""));
    // The menu passes T, so every word comes out in the console's language.
    CHECK_EQ(r.Summary(+[](const char *w) -> const char * {
                 return !strcmp(w, "folders") ? "Ordner" : !strcmp(w, "the SteamGridDB key") ? "den SteamGridDB-Schlüssel" : w; }),
             std::string("2 Ordner, 1 name, 3 wallpapers, den SteamGridDB-Schlüssel"));
}

static void TestCleanup() {
    const std::string r = NewRoot("cleanup");
    const std::string home = r + "/atmosphere/contents/0100000000001000";
    Put(home + "/exefs.nsp", "NSP");
    Put(home + "/exefs.nsp.disabled", "NSP");
    Put(home + "/exefs/main", "SLAUNCH");   // slaunch's own: the cleanup keeps it
    Put(r + "/switch/uManager.nro", "x");
    Put(r + "/switch/NXToggle/NXToggle.nro", "x");
    Put(r + "/switch/NXToggle/sub/more.bin", "x");
    Put(r + "/hbmenu.nro", "LOADER");
    Put(r + "/hbmenu.nro.homenx-original", "ORIGINAL");
    Put(r + "/atmosphere/contents/00FF0000636C6BFF/flags/boot2.homenx-disabled", "");
    Put(r + "/atmosphere/contents/4200000000484D59/flags/boot2.homenx-disabled", "");   // CardsNX's music: left
    Put(r + "/atmosphere/contents/0100000000000ABC/flags/boot2.homenx-disabled", "");   // already has its flag
    Put(r + "/atmosphere/contents/0100000000000ABC/flags/boot2.flag", "");
    Put(r + "/config/CardsNX/settings.json", "{}");
    MkDirs(r + "/ulaunch");
    MkDirs(r + "/atmosphere/contents/0100000000001000-homenx-off");

    const mig::Found f = mig::Detect(r);
    CHECK(f.ulaunch);
    CHECK(f.cardsnx);
    CHECK(!f.homenx);
    CHECK_EQ(f.Names(), std::string("uLaunch and CardsNX"));

    const mig::Plan p = mig::PlanCleanup(r);
    CHECK_EQ(p.fixes.size(), (size_t)6);
    CHECK(p.notes.empty());
    bool sysclk = false;
    for (const auto &x : p.fixes) sysclk |= x.what.find("sys-clk") != std::string::npos;
    CHECK(sysclk);

    CHECK(mig::ApplyCleanup(p.fixes));
    CHECK(!Exists(home + "/exefs.nsp"));
    CHECK(!Exists(home + "/exefs.nsp.disabled"));
    CHECK_EQ(Get(home + "/exefs/main"), std::string("SLAUNCH"));
    CHECK(!Exists(r + "/switch/uManager.nro"));
    CHECK(!Exists(r + "/switch/NXToggle"));
    CHECK_EQ(Get(r + "/hbmenu.nro"), std::string("ORIGINAL"));
    CHECK(!Exists(r + "/hbmenu.nro.homenx-original"));
    CHECK(!Exists(r + "/hbmenu.nro.sl-old"));
    CHECK(Exists(r + "/atmosphere/contents/00FF0000636C6BFF/flags/boot2.flag"));
    CHECK(!Exists(r + "/atmosphere/contents/00FF0000636C6BFF/flags/boot2.homenx-disabled"));
    CHECK(!Exists(r + "/atmosphere/contents/4200000000484D59/flags/boot2.flag"));
    CHECK(Exists(r + "/atmosphere/contents/0100000000000ABC/flags/boot2.homenx-disabled"));
    CHECK(Exists(r + "/config/CardsNX/settings.json"));   // their settings stay
    CHECK(Exists(r + "/ulaunch"));
    CHECK(Exists(r + "/atmosphere/contents/0100000000001000-homenx-off"));

    // Nothing left to do the second time.
    CHECK(mig::PlanCleanup(r).fixes.empty());

    // HomeNX's loader with the user's own hbmenu lost: only a note.
    const std::string r2 = NewRoot("cleanup-loader");
    Put(r2 + "/hbmenu.nro", FakeNro("HomeNX-Loader"));
    CHECK_EQ(mig::NroName(r2 + "/hbmenu.nro"), std::string("HomeNX-Loader"));
    const mig::Plan p2 = mig::PlanCleanup(r2);
    CHECK(p2.fixes.empty());
    CHECK_EQ(p2.notes.size(), (size_t)1);
    Put(r2 + "/hbmenu.nro", FakeNro("nx-hbmenu"));
    CHECK(mig::PlanCleanup(r2).notes.empty());
    Put(r2 + "/hbmenu.nro", "not an nro");
    CHECK_EQ(mig::NroName(r2 + "/hbmenu.nro"), std::string(""));

    // A clean card: nothing found, nothing to do.
    const std::string r3 = NewRoot("cleanup-none");
    CHECK(!mig::Detect(r3).Any());
    CHECK(mig::PlanCleanup(r3).fixes.empty());
}

static void TestULaunch() {
    const std::string r = NewRoot("ulaunch");
    const uint64_t u0 = 0x1122334455667788ULL, u1 = 0x99AABBCCDDEEFF00ULL;
    const std::string acc = imp::ULaunchAccount(u0, u1);
    const std::string m = r + "/ulaunch/sys_" + acc;
    Put(m + "/0.m.json", R"({"type":1,"application_id":72057594037993472,"custom_name":"My Mario"})");
    Put(m + "/1.m.json", R"({"type":2,"nro_path":"sdmc:/switch/foo.nro","nro_argv":"sdmc:/switch/foo.nro",)"
                         R"("custom_name":"Foo App","custom_icon_path":"sdmc:/ulaunch/icons/foo.png"})");
    Put(m + "/2.m.json", R"({"type":3,"name":"RPGs","fs_name":"folder_RPGs_0"})");
    Put(m + "/3.m.json", R"({"type":4})");   // its settings entry: slaunch has its own
    Put(m + "/10.m.json", R"({"type":1,"application_id":72057594038124544})");   // after 3, not after 1
    Put(m + "/11.m.json", R"({"type":2,"nro_path":"/switch/bar.nro","nro_argv":"/switch/bar.nro"})");
    Put(m + "/folder_RPGs_0/0.m.json", R"({"type":1,"application_id":72057594038059008,)"
                                       R"("custom_icon_path":"sdmc:/ulaunch/icons/rpg.jpg"})");
    Put(m + "/folder_RPGs_0/1.m.json", R"({"type":2,"nro_path":"sdmc:/switch/retroarch_switch.nro",)"
                                       R"("nro_argv":"\"sdmc:/switch/retroarch_switch.nro\" \"sdmc:/roms/snes/Zelda.sfc\"",)"
                                       R"("custom_icon_path":"sdmc:/ulaunch/icons/zelda.png"})");
    Put(m + "/folder_RPGs_0/2.m.json", R"({"type":3,"name":"Inner","fs_name":"folder_Inner_0"})");
    Put(m + "/folder_RPGs_0/folder_Inner_0/0.m.json", R"({"type":1,"application_id":72057594038190080})");
    Put(r + "/ulaunch/icons/foo.png", kPng);
    Put(r + "/ulaunch/icons/rpg.jpg", kJpg);
    Put(r + "/ulaunch/icons/zelda.png", kPng);
    // The emuMMC's menu, used longer ago: not this one.
    Put(r + "/ulaunch/emu_" + acc + "/0.m.json", R"({"type":1,"application_id":1})");
    struct utimbuf old = { 1000000, 1000000 };
    utime((r + "/ulaunch/emu_" + acc).c_str(), &old);
    // The theme that was on.
    Put(r + "/ulaunch/cache/active/theme/Manifest.json", R"({"name":"Dark: Blue","format_version":2})");
    Put(r + "/ulaunch/cache/active/ui/Background.png", kPng);
    Put(r + "/ulaunch/cache/active/sound/Main/Bgm.mp3", "ID3 music");

    // What this account had already.
    const std::string ud = r + "/slaunch/config/users/X";
    Put(ud + "/order.txt", "g0100000000099999\ng0100000000010000\n");
    Put(ud + "/names.txt", "0100000000010000=Already named\n");
    Put(ud + "/settings.txt", "retroarch=0\nlang=en\n");
    Put(r + "/slaunch/icons_custom/homebrew/Zelda.jpg", kJpg);   // a picture already there: the import keeps it

    const auto found = imp::Find(r, u0, u1);
    CHECK_EQ(found.size(), (size_t)1);
    if (found.size() != 1) return;
    CHECK_EQ(found[0].name, std::string("uLaunch"));
    CHECK_EQ(found[0].dir, m);
    CHECK_EQ(found[0].ulaunch_format, 2);
    CHECK(imp::Find(r, u0 + 1, u1).size() == 1);   // another account: the theme still, no menu
    CHECK(imp::Find(r, u0 + 1, u1)[0].dir.empty());

    const imp::Result res = imp::Run(found[0], r, ud, false);
    const std::string ra = "h\"sdmc:/switch/retroarch_switch.nro\" \"sdmc:/roms/snes/Zelda.sfc\"";
    CHECK_EQ(Lines(ud + "/order.txt"), (std::vector<std::string>{
        "g0100000000010000", "hsdmc:/switch/foo.nro", "cRPGs", "g0100000000030000", "hsdmc:/switch/bar.nro",
        "g0100000000020000", ra, "g0100000000040000", "g0100000000099999" }));
    CHECK_EQ(Lines(ud + "/collections.txt"), (std::vector<std::string>{
        "[RPGs]", "g0100000000020000", ra, "g0100000000040000" }));
    CHECK_EQ(Lines(ud + "/names.txt"), (std::vector<std::string>{ "0100000000010000=Already named" }));
    CHECK_EQ(Lines(ud + "/hb_names.txt"), (std::vector<std::string>{ "hsdmc:/switch/foo.nro\tFoo App" }));
    CHECK_EQ(Lines(ud + "/homebrew.txt"), (std::vector<std::string>{ "sdmc:/switch/foo.nro", "sdmc:/switch/bar.nro" }));
    CHECK_EQ(Lines(ud + "/shortcuts.txt"), (std::vector<std::string>{
        "sdmc:/switch/retroarch_switch.nro\tZelda\t\"sdmc:/switch/retroarch_switch.nro\" \"sdmc:/roms/snes/Zelda.sfc\"\t\t" }));
    CHECK_EQ(Lines(ud + "/settings.txt"), (std::vector<std::string>{ "retroarch=1", "lang=en" }));
    CHECK_EQ(Get(ud + "/sort.txt"), std::string("0\n"));
    CHECK_EQ(Get(r + "/slaunch/icons_custom/homebrew/foo.png"), kPng);
    CHECK_EQ(Get(r + "/slaunch/icons_custom/homebrew/Zelda.jpg"), kJpg);
    CHECK(!Exists(r + "/slaunch/icons_custom/homebrew/Zelda.png"));
    CHECK_EQ(Get(r + "/slaunch/custom/0100000000020000/icon.jpg"), kJpg);
    CHECK_EQ(Get(r + "/slaunch/themes/uLaunch - Dark_ Blue.png"), kPng);
    CHECK_EQ(Get(r + "/slaunch/music/uLaunch - Dark_ Blue.mp3"), std::string("ID3 music"));
    CHECK_EQ(res.wallpaper, std::string(r + "/slaunch/themes/uLaunch - Dark_ Blue.png").replace(0, r.size(), "sdmc:"));
    CHECK_EQ(res.theme, std::string("uLaunch - Dark_ Blue"));
    CHECK_EQ(res.folders, 1);
    CHECK_EQ(res.ordered, 8);
    CHECK_EQ(res.names, 1);
    CHECK_EQ(res.pins, 2);
    CHECK_EQ(res.shortcuts, 1);
    CHECK_EQ(res.pictures, 2);
    CHECK_EQ(res.wallpapers, 1);
    CHECK_EQ(res.songs, 1);

    // Again: nothing new, nothing doubled, the theme still offered.
    const imp::Result again = imp::Run(found[0], r, ud, false);
    CHECK_EQ(Lines(ud + "/order.txt").size(), (size_t)9);
    CHECK_EQ(Lines(ud + "/collections.txt").size(), (size_t)4);
    CHECK_EQ(Lines(ud + "/homebrew.txt").size(), (size_t)2);
    CHECK_EQ(Lines(ud + "/shortcuts.txt").size(), (size_t)1);
    CHECK_EQ(again.folders + again.names + again.pins + again.shortcuts + again.pictures + again.wallpapers + again.songs, 0);
    CHECK_EQ(again.wallpaper, res.wallpaper);

    // 0.3.x: one file per entry, folders by name, no order.
    const std::string r2 = NewRoot("ulaunch03");
    Put(r2 + "/ulaunch/entries/a.json", R"({"type":1,"application_id":"0100000000040000","folder":"Faves","name":"Forty"})");
    Put(r2 + "/ulaunch/entries/b.json", R"({"type":2,"nro_path":"sdmc:/switch/baz.nro","nro_argv":"","folder":"Faves",)"
                                        R"("icon":"sdmc:/ulaunch/user/baz.png"})");
    Put(r2 + "/ulaunch/entries/c.json", "{ not json");
    Put(r2 + "/ulaunch/user/baz.png", kPng);
    const std::string ud2 = r2 + "/slaunch/config/users/Y";
    const auto f2 = imp::Find(r2, 1, 2);
    CHECK_EQ(f2.size(), (size_t)1);
    if (f2.size() != 1) return;
    CHECK_EQ(f2[0].ulaunch_format, 1);
    const imp::Result r2r = imp::Run(f2[0], r2, ud2, false);
    CHECK(!Exists(ud2 + "/order.txt"));
    CHECK(!Exists(ud2 + "/sort.txt"));
    const auto c2 = Lines(ud2 + "/collections.txt");
    CHECK_EQ(c2.size(), (size_t)3);
    CHECK(c2.size() == 3 && c2[0] == "[Faves]");
    CHECK_EQ(Lines(ud2 + "/names.txt"), (std::vector<std::string>{ "0100000000040000=Forty" }));
    CHECK_EQ(Lines(ud2 + "/homebrew.txt"), (std::vector<std::string>{ "sdmc:/switch/baz.nro" }));
    CHECK_EQ(Get(r2 + "/slaunch/icons_custom/homebrew/baz.png"), kPng);
    CHECK_EQ(r2r.folders, 1);
    CHECK(r2r.wallpaper.empty());
}

static void TestCardsNX() {
    const std::string r = NewRoot("cardsnx");
    const std::string c = r + "/config/CardsNX";
    Put(r + "/switch/app/app.nro", "x");
    Put(r + "/switch/top.nro", "x");
    Put(r + "/switch/deep/er/no.nro", "x");
    Put(r + "/hbmenu.nro", "x");
    const std::string app = Hex(imp::CardsHomebrewId("sdmc:/switch/app/app.nro"));
    const std::string top = Hex(imp::CardsHomebrewId("sdmc:/switch/top.nro"));
    const std::string hbm = Hex(imp::CardsHomebrewId("sdmc:/hbmenu.nro"));
    const std::string gone = Hex(imp::CardsHomebrewId("sdmc:/switch/deleted.nro"));
    Put(c + "/frontend.txt", "cards\n");
    Put(c + "/settings.json",
        "{\"folders\":[{\"name\":\"Party\",\"page\":0,\"titles\":[\"0100000000050000\",\"" + app + "\",\"" + gone + "\"]}],"
        "\"customPages\":[{\"name\":\"Retro\",\"titles\":[\"0100000000060000\"]},{\"name\":\"Party\",\"titles\":[\"0100000000060000\"]}],"
        "\"orderGames\":[\"0100000000060000\",\"0100000000050000\"],"
        "\"orderHomebrew\":[\"" + top + "\",\"" + hbm + "\"],"
        "\"orderNintendo\":[],"
        "\"sortOrder\":2,"
        "\"hiddenCards\":{\"0100000000070000\":\"Hidden Game\"},"
        "\"names\":{\"0100000000050000\":\"Party\\nGame\",\"sdmc:/switch/top.nro\":\"Top\"},"
        "\"wallpaper\":\"sdmc:/config/CardsNX/backgrounds/b.jpg\","
        "\"language\":\"de\"}");
    Put(c + "/home.json", R"({"steamGridDbApiKey":" abc123 "})");
    Put(c + "/cards/0100000000050000.coverme", kPng);
    Put(c + "/cards/0100000000050000.bgme", kJpgCut);    // cut short: not taken
    Put(c + "/cards/0100000000060000.bgme", kJpg);
    Put(c + "/cards/" + top + ".coverme", kPng);          // homebrew: slaunch has no covers for it
    Put(c + "/backgrounds/a.png", kPng);
    Put(c + "/backgrounds/b.jpg", kJpg);
    Put(c + "/backgrounds/notes.txt", "hello");
    Put(c + "/lock_picture.txt", "sdmc:/pics/lock.jpg\n");
    Put(r + "/pics/lock.jpg", kJpg);
    Put(c + "/discord.json", R"({"current":"1","accounts":[{"id":"1","username":"neo","global_name":"Neo",)"
                             R"("avatar":"","token":"TEST-NOT-A-TOKEN"}],"signed_out":false})");

    const auto found = imp::Find(r, 1, 2);
    CHECK_EQ(found.size(), (size_t)1);
    if (found.size() != 1) return;
    CHECK_EQ(found[0].name, std::string("CardsNX"));
    CHECK_EQ(found[0].dir, c);
    CHECK_EQ(found[0].discord, (std::vector<std::string>{ "Neo" }));

    const std::string ud = r + "/slaunch/config/users/X";
    const imp::Result res = imp::Run(found[0], r, ud, false);
    CHECK_EQ(Lines(ud + "/order.txt"), (std::vector<std::string>{
        "g0100000000060000", "g0100000000050000", "hsdmc:/switch/top.nro", "hsdmc:/hbmenu.nro" }));
    CHECK_EQ(Get(ud + "/sort.txt"), std::string("5\n"));
    CHECK_EQ(Lines(ud + "/collections.txt"), (std::vector<std::string>{
        "[Party]", "g0100000000050000", "hsdmc:/switch/app/app.nro", "g0100000000060000", "[Retro]", "g0100000000060000" }));
    CHECK_EQ(Lines(ud + "/hidden.txt"), (std::vector<std::string>{ "g0100000000070000" }));
    CHECK_EQ(Lines(ud + "/names.txt"), (std::vector<std::string>{ "0100000000050000=Party Game" }));
    CHECK_EQ(Lines(ud + "/hb_names.txt"), (std::vector<std::string>{ "hsdmc:/switch/top.nro\tTop" }));
    CHECK_EQ(Lines(ud + "/settings.txt"), (std::vector<std::string>{ "lang=de", "sgdb=1" }));
    CHECK_EQ(Get(r + "/slaunch/config/steamgriddb.txt"), std::string("abc123\n"));
    CHECK_EQ(Get(r + "/slaunch/custom/0100000000050000/cover.png"), kPng);
    CHECK(!Exists(r + "/slaunch/custom/0100000000050000/hero.jpg"));
    CHECK_EQ(Get(r + "/slaunch/custom/0100000000060000/hero.jpg"), kJpg);
    CHECK(!Exists(r + "/slaunch/custom/" + top));
    CHECK_EQ(Get(r + "/slaunch/themes/CardsNX - b.jpg"), kJpg);
    CHECK_EQ(Get(r + "/slaunch/themes/CardsNX - a.png"), kPng);
    CHECK_EQ(Get(r + "/slaunch/themes/CardsNX - lock.jpg"), kJpg);
    CHECK(!Exists(r + "/slaunch/themes/CardsNX - notes.txt"));
    CHECK_EQ(res.wallpaper, std::string("sdmc:/slaunch/themes/CardsNX - b.jpg"));
    CHECK_EQ(res.theme, std::string("CardsNX"));
    CHECK_EQ(res.wallpapers, 3);
    CHECK_EQ(res.pictures, 2);
    CHECK_EQ(res.folders, 2);
    CHECK_EQ(res.hidden, 1);
    CHECK_EQ(res.names, 2);
    CHECK(res.sgdb_key);
    CHECK(!res.discord);
    CHECK(!Exists(r + "/slaunch/config/discord.json"));

    // Said yes to Discord: the sign-ins come over; the rest is already there.
    const imp::Result again = imp::Run(found[0], r, ud, true);
    CHECK(again.discord);
    CHECK_EQ(Get(r + "/slaunch/config/discord.json"), Get(c + "/discord.json"));
    CHECK(!again.sgdb_key);
    CHECK_EQ(again.folders + again.names + again.hidden + again.pictures + again.wallpapers, 0);
    CHECK_EQ(Lines(ud + "/order.txt").size(), (size_t)4);
    CHECK_EQ(Lines(ud + "/collections.txt").size(), (size_t)6);
    CHECK_EQ(Lines(ud + "/settings.txt").size(), (size_t)2);
    CHECK_EQ(again.wallpaper, res.wallpaper);
    // The import never replaces slaunch's own sign-ins.
    Put(r + "/slaunch/config/discord.json", "{}");
    CHECK(!imp::Run(found[0], r, ud, true).discord);
    CHECK_EQ(Get(r + "/slaunch/config/discord.json"), std::string("{}"));

    // The user picked the HomeNX look in CardsNX: its grid is the order.
    Put(c + "/frontend.txt", "homenx\n");
    Put(c + "/layout.json", R"({"slots":["0100000000080000","0",72057594038517760,"F100000000000003"]})");
    Put(c + "/folders.json", R"({"version":2,"folders":[{"id":3,"name":"Kids","color":1,"size":0,"pages":1,"titles":["0100000000050000"]}]})");
    const std::string ud2 = r + "/slaunch/config/users/Z";
    imp::Run(found[0], r, ud2, false);
    CHECK_EQ(Lines(ud2 + "/order.txt"), (std::vector<std::string>{ "g0100000000080000", "g0100000000090000", "cKids" }));
    CHECK_EQ(Get(ud2 + "/sort.txt"), std::string("0\n"));
}

static void TestHomeNX() {
    // A console that never updated from HomeNX: config/SwitchU, no frontend.txt.
    const std::string r = NewRoot("homenx");
    const std::string c = r + "/config/SwitchU";
    Put(c + "/settings.json", R"({"steamGridDbApiKey":"k2","theme":"dark"})");
    Put(c + "/folders.json", R"({"version":2,"folders":[{"id":1,"name":"Kids","color":0,"size":0,"pages":1,)"
                             R"("titles":["0100000000080000"]}]})");
    Put(c + "/layout.json", R"({"slots":["0100000000090000","F100000000000001","0","0"]})");
    Put(c + "/homenx_names.json", R"({"0100000000090000":"Nine"})");

    const mig::Found f = mig::Detect(r);
    CHECK(f.cardsnx);
    CHECK(f.homenx);
    CHECK_EQ(f.Names(), std::string("HomeNX"));

    const auto found = imp::Find(r, 1, 2);
    CHECK_EQ(found.size(), (size_t)1);
    if (found.size() != 1) return;
    CHECK_EQ(found[0].name, std::string("HomeNX"));
    CHECK_EQ(found[0].dir, c);
    CHECK(found[0].discord.empty());

    const std::string ud = r + "/slaunch/config/users/X";
    const imp::Result res = imp::Run(found[0], r, ud, true);
    CHECK_EQ(Lines(ud + "/order.txt"), (std::vector<std::string>{ "g0100000000090000", "cKids" }));
    CHECK_EQ(Get(ud + "/sort.txt"), std::string("0\n"));
    CHECK_EQ(Lines(ud + "/collections.txt"), (std::vector<std::string>{ "[Kids]", "g0100000000080000" }));
    CHECK_EQ(Lines(ud + "/names.txt"), (std::vector<std::string>{ "0100000000090000=Nine" }));
    CHECK_EQ(Get(r + "/slaunch/config/steamgriddb.txt"), std::string("k2\n"));
    CHECK(!res.discord);
    CHECK(res.wallpaper.empty());

    // CardsNX v2 after moving it over: config/CardsNX with home.json.
    const std::string r2 = NewRoot("homenx-moved");
    Put(r2 + "/config/CardsNX/home.json", R"({"steamGridDbApiKey":"k3"})");
    Put(r2 + "/config/CardsNX/layout.json", R"({"slots":["0100000000090000"]})");
    const mig::Found f2 = mig::Detect(r2);
    CHECK(f2.cardsnx && !f2.homenx);
    const auto found2 = imp::Find(r2, 1, 2);
    CHECK(found2.size() == 1 && found2[0].name == "CardsNX");
    if (found2.size() == 1) imp::Run(found2[0], r2, r2 + "/u", false);
    CHECK_EQ(Get(r2 + "/slaunch/config/steamgriddb.txt"), std::string("k3\n"));
    CHECK_EQ(Lines(r2 + "/u/order.txt"), (std::vector<std::string>{ "g0100000000090000" }));

    // Nothing of theirs: nothing found.
    const std::string r3 = NewRoot("nothing");
    MkDirs(r3 + "/config/CardsNX");   // an empty folder is not a setup
    CHECK(imp::Find(r3, 1, 2).empty());
}

int main() {
    const char *tmp = getenv("TMPDIR");
    std::string tmpl = std::string(tmp && *tmp ? tmp : "/tmp") + "/sl-import-XXXXXX";
    if (!mkdtemp(&tmpl[0])) { perror("mkdtemp"); return 2; }
    g_base = tmpl;

    TestNames();
    TestCleanup();
    TestULaunch();
    TestCardsNX();
    TestHomeNX();

    if (g_fail) { fprintf(stderr, "%d failed (files kept in %s)\n", g_fail, g_base.c_str()); return 1; }
    mig::DeleteTree(g_base);
    printf("import: all passed\n");
    return 0;
}
