// Copying, moving and deleting for the Files screen, as the console builds it
// (without links) and as a PC does.
//   for o in -DSL_NO_LINKS=1 -DPC; do
//     g++ -std=c++20 $o -Iprojects/sMenu/include scripts/qext/test_filejob.cpp -o /tmp/tf && /tmp/tf
//   done
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/resource.h>
#include <csignal>
#include <unistd.h>
#include <sl/menu/ui/FileJob.hpp>
using sl::menu::ui::FileJob;
using Op = FileJob::Op;
namespace fs = std::filesystem;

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
static bool Run(Op op, const std::string &a, const std::string &b = "") { FileJob j; return j.Run(op, a, b); }

int main() {
    char dir[] = "/tmp/slaunch-filejob-XXXXXX";
    if (!mkdtemp(dir)) return 2;
    const std::string t = dir, big(3 << 20, 'b');
    auto make = [&](const std::string &a) {
        Put(a + "/one.txt", "one"); Put(a + "/sub/big.bin", big); fs::create_directories(a + "/empty");
    };
    auto whole = [&](const std::string &a) {
        return Get(a + "/one.txt") == "one" && Get(a + "/sub/big.bin") == big && fs::is_directory(a + "/empty");
    };
    make(t + "/a");
    {
        FileJob j;
        Ok(j.Run(Op::Copy, t + "/a", t + "/b") && whole(t + "/a") && whole(t + "/b"), "a folder is copied whole");
        Ok(j.Total() == big.size() + 3 && j.Done() == j.Total(), "and counted to the byte");
    }
    Ok(Run(Op::Delete, t + "/b") && !FileJob::Exists(t + "/b") && whole(t + "/a"), "a delete takes all of it, and only it");
    Ok(Run(Op::Move, t + "/a", t + "/c") && !FileJob::Exists(t + "/a") && whole(t + "/c"), "a move leaves nothing behind");

    Put(t + "/taken/one.txt", "mine");
    Ok(!Run(Op::Copy, t + "/c/one.txt", t + "/taken/one.txt") && !Run(Op::Move, t + "/c/one.txt", t + "/taken/one.txt") &&
       Get(t + "/taken/one.txt") == "mine" && whole(t + "/c"), "nothing that exists is written over");
    Ok(!Run(Op::Copy, t + "/c", t + "/c/sub/c") && !Run(Op::Move, t + "/c", t + "/c/c") && whole(t + "/c") &&
       !FileJob::Exists(t + "/c/sub/c"), "a folder does not go inside itself");
    Ok(FileJob::Inside(t + "/c/sub", t + "/c") && FileJob::Inside(t + "/c/", t + "/c") && !FileJob::Inside(t + "/cc", t + "/c") &&
       !FileJob::Inside(t, t + "/c"), "inside is told from beside");
    {
        FileJob j; j.Cancel();
        Ok(!j.Run(Op::Copy, t + "/c", t + "/d") && !FileJob::Exists(t + "/d") && !j.Run(Op::Delete, t + "/c") && whole(t + "/c"),
           "cancelled: the copy gone, the original whole");
    }
    // A card that fills up part way: no file may pass 1 MB here.
    char other[] = "/dev/shm/slaunch-filejob-XXXXXX";
    if (mkdtemp(other)) {
        struct rlimit was {}, now {};
        getrlimit(RLIMIT_FSIZE, &was); now = was; now.rlim_cur = 1 << 20;
        signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &now);
        const std::string o = std::string(other) + "/c";
        const bool copied = Run(Op::Copy, t + "/c", t + "/d"), moved = Run(Op::Move, t + "/c", o);   // another disk: a copy, then a delete
        setrlimit(RLIMIT_FSIZE, &was);
        Ok(!copied && !moved && whole(t + "/c") && !FileJob::Exists(t + "/d") && !FileJob::Exists(o), "a full card: the original whole, no half copy");
        Ok(Run(Op::Move, t + "/c", o) && whole(o) && !FileJob::Exists(t + "/c") && Run(Op::Move, o, t + "/c") && whole(t + "/c"), "moved to another disk and back");
        fs::remove_all(other);
    }
    Ok(FileJob::FreeName(t + "/c", "new.txt", false) == t + "/c/new.txt" && FileJob::FreeName(t + "/c", "one.txt", false) == t + "/c/one (copy).txt" &&
       FileJob::FreeName(t, "taken", true) == t + "/taken (copy)", "a taken name gets (copy)");
    fs::remove_all(t);
    printf(g_bad ? "%d FAILED\n" : "all passed\n", g_bad);
    return g_bad != 0;
}
