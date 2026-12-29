// Settings files on a card like the console's: a rename never replaces a file,
// and the card can stop taking changes at any step.
//   g++ -std=c++20 -Iprojects/sMenu/include scripts/qext/test_writer.cpp -o /tmp/tw && /tmp/tw
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static int g_left = 1000;   // changes the card still takes
static bool g_no_rename = false;
static bool Exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int FatRename(const char *a, const char *b) {
    if (Exists(b)) { errno = EEXIST; return -1; }
    if (g_no_rename || g_left-- <= 0) { errno = EIO; return -1; }
    return std::rename(a, b);
}
static int FatRemove(const char *p) {
    if (g_left-- <= 0) { errno = EIO; return -1; }
    return std::remove(p);
}
#define rename FatRename
#define remove FatRemove
#include <sl/menu/cfg/Writer.hpp>
#undef rename
#undef remove

using namespace sl::menu;

static std::string Read(const std::string &p) {
    std::string s, line;
    if (FILE *f = fopen(p.c_str(), "r")) { while (cfg::ReadLine(f, line)) s += line + "|"; fclose(f); }
    return s;
}
static int g_bad = 0;
static void Check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); g_bad += !ok; }

int main() {
    char dir[] = "/tmp/slaunch-writer-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    const std::string path = std::string(dir) + "/order.txt", tmp = path + ".tmp";
    auto put = [&](const char *text) { cfg::Writer f(path); fprintf(f, "%s\n", text); return f.Commit(); };

    Check(put("old") && Read(path) == "old|" && !Exists(tmp.c_str()), "a first save");
    Check(put("new") && Read(path) == "new|" && !Exists(tmp.c_str()), "a save over an old file");

    for (int left = 0; left < 3; left++) {
        g_left = 1000; std::remove(tmp.c_str()); put("old");
        g_left = left;
        const bool ok = put("new");
        g_left = 1000;
        const std::string a = Read(path), b = Read(tmp);
        char what[64];
        snprintf(what, sizeof(what), "the card stops after %d change%s", left, left == 1 ? "" : "s");
        Check((a == "old|" || a == "new|" || b == "new|") && ok == (a == "new|"), what);
    }
    put("old");
    g_no_rename = true;
    const bool ok = put("new");
    g_no_rename = false;
    Check(!ok && Read(tmp) == "new|", "the new file cannot take the old one's place: it is kept beside it");
    std::remove(tmp.c_str()); put("a");
    {
        const std::string wide(3000, 'x');
        cfg::Writer f(path);
        fprintf(f, "k=%s\r\n\nlast", wide.c_str());
        f.Commit();
        Check(Read(path) == "k=" + wide + "||last|", "long lines, empty ones and a last one without an end");
    }
    std::remove(path.c_str()); std::remove(tmp.c_str()); rmdir(dir);
    return g_bad ? 1 : 0;
}
