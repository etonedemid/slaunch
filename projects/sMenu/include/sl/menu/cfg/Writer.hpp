#pragma once
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <sys/iosupport.h>
#endif

// Settings files, read and written so that nothing in them is lost.
namespace sl::menu::cfg {

    // The next line without its line end, however long; false once there is none.
    // A fixed buffer cuts long ones in two: the rest of a translation, a path or
    // a name was then lost, or read as a line of its own.
    inline bool ReadLine(FILE *fp, std::string &line) {
        line.clear();
        char part[512];
        bool any = false;
        while (fgets(part, sizeof(part), fp)) {
            any = true;
            line += part;
            if (!line.empty() && line.back() == '\n') break;
        }
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        return any;
    }

    // Has what was written on the card before the old file goes: FAT keeps no
    // journal, and libnx's close does not flush.
    inline void Sync(FILE *fp) {
#ifdef __SWITCH__
        // What fsync does. A qlaunch-ext built before this has no fsync to offer
        // the menu, and would refuse to load it.
        if (__handle *h = __get_handle(fileno(fp)))
            if (const devoptab_t *d = devoptab_list[h->device]; d && d->fsync_r) d->fsync_r(__getreent(), h->fileStruct);
#else
        (void)fp;
#endif
    }

    // Puts a whole new file in the old one's place. False: it could not, and
    // whichever of the two is left is kept (see Recover in UserCfg.cpp).
    inline bool SwapIn(const std::string &tmp, const std::string &path) {
        if (rename(tmp.c_str(), path.c_str()) == 0) return true;
        // FAT, the console's card, renames over nothing that is there.
        remove(path.c_str());
        if (rename(tmp.c_str(), path.c_str()) == 0) return true;
        struct stat st;
        if (stat(path.c_str(), &st) == 0) remove(tmp.c_str());
        return false;
    }

    // Writes a settings file whole or not at all: beside its place first, then
    // swapped in when this goes out of scope. Opening the file itself empties
    // it, and a full card, a crash or a flat battery before the last line would
    // take the collections, the order or the themes in it along.
    //
    //     cfg::Writer fp(Path("sort.txt"));
    //     if (!fp) return;
    //     fprintf(fp, "%d\n", sort);
    // A save cut short left the new file beside where it belongs: it goes there.
    inline void Restore(const std::string &path) {
        struct stat st;
        if (stat(path.c_str(), &st) != 0) rename((path + ".tmp").c_str(), path.c_str());
    }

    class Writer {
    public:
        explicit Writer(const std::string &path)
            : m_path(path), m_tmp(path + ".tmp"), m_fp(fopen(m_tmp.c_str(), "w")) {}
        ~Writer() { Commit(); }
        Writer(const Writer &) = delete;
        Writer &operator=(const Writer &) = delete;
        operator FILE *() const { return m_fp; }

        // Now rather than at the end of the scope. False: the old file stands.
        bool Commit() {
            if (!m_fp) return false;
            bool ok = fflush(m_fp) == 0 && !ferror(m_fp);
            if (ok) Sync(m_fp);
            if (fclose(m_fp) != 0) ok = false;   // a full disk often shows only here
            m_fp = nullptr;
            if (!ok) { remove(m_tmp.c_str()); return false; }
            return SwapIn(m_tmp, m_path);
        }

    private:
        std::string m_path, m_tmp;
        FILE       *m_fp;
    };

}
