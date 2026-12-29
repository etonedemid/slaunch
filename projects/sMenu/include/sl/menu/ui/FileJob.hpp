#pragma once
// Copying, moving and deleting for the Files screen: no menu, no drawing, so
// it can be tested on its own (the launcher: tests/backends_test.cpp, slaunch:
// scripts/qext/test_filejob.cpp).
//
// Links are never followed: a link is copied, moved and deleted as the link it
// is, and what it leads to stays as it was. Nothing that exists is written over.
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// The console's card has no links, and its C library no calls for them.
#if defined(__SWITCH__) || defined(_WIN32)
#define SL_NO_LINKS 1
#endif

namespace sl::menu::ui {

    class FileJob {
    public:
        enum class Op { None, Copy, Move, Delete };

        // On a worker thread; the other members may be read, and Cancel called,
        // from any thread meanwhile. False if it was cancelled or went wrong. A
        // copy that did not finish is cleared away again; a delete leaves what
        // it had not reached.
        bool Run(Op op, const std::string &src, const std::string &dst = "");
        void Cancel()          { m_cancel.store(true); }
        bool Cancelled() const { return m_cancel.load(); }
        uint64_t Done() const  { return m_done.load(); }      // bytes
        uint64_t Total() const { return m_total.load(); }     // 0 until counted
        // Before the thread that calls Run is started.
        void Reset() { m_cancel.store(false); m_done.store(0); m_total.store(0); }

        // The entry itself, a link included: one that leads nowhere still takes the name.
        static bool Exists(const std::string &p);
        // `dir` is `folder` or somewhere inside it, by whichever path: a link
        // can lead back into the folder it stands beside.
        static bool Inside(const std::string &dir, const std::string &folder);
        // name, "name (copy)", "name (2)", ... in dir: whichever is free, a
        // file's extension kept at the end.
        static std::string FreeName(const std::string &dir, const std::string &name, bool folder);
        static std::string Join(const std::string &dir, const std::string &name) {
            return (!dir.empty() && dir.back() == '/') ? dir + name : dir + "/" + name;
        }

    private:
        uint64_t Bytes(const std::string &p) const;
        bool CopyTree(const std::string &src, const std::string &dst);
        bool CopyNew(const std::string &src, const std::string &dst);
        // finish: see it through, cancelled or not.
        bool DeleteTree(const std::string &p, bool finish);

        std::atomic<bool>     m_cancel{false};
        std::atomic<uint64_t> m_done{0}, m_total{0};
        std::vector<char>     m_buf;
    };

    namespace filejob {
        // The names in a folder. False if it cannot be read: not the same as empty.
        inline bool Names(const std::string &dir, std::vector<std::string> &out) {
            DIR *d = opendir(dir.c_str());
            if (!d) return false;
            while (struct dirent *e = readdir(d))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) out.push_back(e->d_name);
            closedir(d);
            return true;
        }
#ifdef SL_NO_LINKS
        inline int  Stat(const std::string &p, struct stat &st) { return stat(p.c_str(), &st); }
        inline bool IsLink(const struct stat &) { return false; }
        inline bool CopyLink(const std::string &, const std::string &) { return false; }
        inline std::string Real(const std::string &p) { return p.size() > 1 && p.back() == '/' ? p.substr(0, p.size() - 1) : p; }
        inline void KeepStamp(const std::string &, const struct stat &) {}
#else
        inline int  Stat(const std::string &p, struct stat &st) { return lstat(p.c_str(), &st); }
        inline bool IsLink(const struct stat &st) { return S_ISLNK(st.st_mode); }
        inline bool CopyLink(const std::string &src, const std::string &dst) {
            char to[PATH_MAX];
            const ssize_t n = readlink(src.c_str(), to, sizeof(to) - 1);
            if (n <= 0) return false;
            to[n] = '\0';
            return symlink(to, dst.c_str()) == 0;
        }
        inline std::string Real(const std::string &p) {
            char buf[PATH_MAX];
            return realpath(p.c_str(), buf) ? buf : p;
        }
        // A program stays one, and a photo keeps its day.
        inline void KeepStamp(const std::string &dst, const struct stat &st) {
            chmod(dst.c_str(), st.st_mode & 0777);
            const struct timespec t[2] = { st.st_atim, st.st_mtim };
            utimensat(AT_FDCWD, dst.c_str(), t, 0);
        }
#endif
    }

    inline bool FileJob::Exists(const std::string &p) {
        struct stat st {};
        return filejob::Stat(p, st) == 0;
    }

    inline bool FileJob::Inside(const std::string &dir, const std::string &folder) {
        const std::string d = filejob::Real(dir), f = filejob::Real(folder);
        return d == f || f == "/" || d.compare(0, f.size() + 1, f + "/") == 0;
    }

    inline std::string FileJob::FreeName(const std::string &dir, const std::string &name, bool folder) {
        if (!Exists(Join(dir, name))) return Join(dir, name);
        const size_t dot = name.find_last_of('.');
        const bool ext = !folder && dot != std::string::npos && dot > 0;
        const std::string stem = ext ? name.substr(0, dot) : name;
        const std::string tail = ext ? name.substr(dot) : std::string();
        for (int i = 1; i < 1000; i++) {
            const std::string cand = Join(dir, stem + (i == 1 ? std::string(" (copy)") : " (" + std::to_string(i) + ")") + tail);
            if (!Exists(cand)) return cand;
        }
        return Join(dir, name + ".copy");
    }

    inline uint64_t FileJob::Bytes(const std::string &p) const {
        struct stat st {};
        if (m_cancel.load() || filejob::Stat(p, st) != 0) return 0;
        if (S_ISREG(st.st_mode)) return (uint64_t)st.st_size;
        if (!S_ISDIR(st.st_mode)) return 0;
        uint64_t total = 0;
        std::vector<std::string> names;
        filejob::Names(p, names);
        for (const std::string &n : names) total += Bytes(Join(p, n));
        return total;
    }

    inline bool FileJob::CopyTree(const std::string &src, const std::string &dst) {
        if (m_cancel.load()) return false;
        struct stat st {};
        if (filejob::Stat(src, st) != 0) return false;
        if (filejob::IsLink(st)) return filejob::CopyLink(src, dst);
        if (S_ISDIR(st.st_mode)) {
            std::vector<std::string> names;
            if (!filejob::Names(src, names) || mkdir(dst.c_str(), 0777) != 0) return false;
            for (const std::string &n : names)
                if (!CopyTree(Join(src, n), Join(dst, n))) return false;
            filejob::KeepStamp(dst, st);                   // last: it may be read-only
            return true;
        }
        if (!S_ISREG(st.st_mode)) return false;   // a pipe or a socket: opening one would wait for ever
        FILE *in = fopen(src.c_str(), "rb");
        if (!in) return false;
        FILE *out = fopen(dst.c_str(), "wb");
        if (!out) { fclose(in); return false; }
        bool ok = true;
        size_t n;
        while ((n = fread(m_buf.data(), 1, m_buf.size(), in)) > 0) {
            if (m_cancel.load() || fwrite(m_buf.data(), 1, n, out) != n) { ok = false; break; }
            m_done.fetch_add(n);
        }
        if (ferror(in)) ok = false;
        fclose(in);
        if (fclose(out) != 0) ok = false;         // a full disk often shows only here
        if (ok) filejob::KeepStamp(dst, st);
        else    unlink(dst.c_str());              // no half files left behind
        return ok;
    }

    // To a free name, so all of a failed or cancelled copy is ours to clear up.
    inline bool FileJob::CopyNew(const std::string &src, const std::string &dst) {
        if (Exists(dst)) return false;            // taken since: not ours
        if (CopyTree(src, dst)) return true;
        if (Exists(dst)) DeleteTree(dst, true);
        return false;
    }

    inline bool FileJob::DeleteTree(const std::string &p, bool finish) {
        if (!finish && m_cancel.load()) return false;
        struct stat st {};
        if (filejob::Stat(p, st) != 0) return false;
        if (S_ISDIR(st.st_mode)) {
            std::vector<std::string> names;
            filejob::Names(p, names);
            for (const std::string &n : names)
                if (!DeleteTree(Join(p, n), finish)) return false;
            return rmdir(p.c_str()) == 0;
        }
        if (unlink(p.c_str()) != 0) return false;
        if (S_ISREG(st.st_mode) && !finish) m_done.fetch_add((uint64_t)st.st_size);
        return true;
    }

    inline bool FileJob::Run(Op op, const std::string &src, const std::string &dst) {
        if (!Exists(src)) return false;
        if (op == Op::Delete) {
            m_total.store(Bytes(src));
            return DeleteTree(src, false);
        }
        if (op != Op::Copy && op != Op::Move) return false;
        struct stat st {};
        const bool folder = filejob::Stat(src, st) == 0 && S_ISDIR(st.st_mode);
        const size_t slash = dst.rfind('/');
        const std::string into = slash == std::string::npos ? "." : slash == 0 ? "/" : dst.substr(0, slash);
        if (Exists(dst) || (folder && Inside(into, src))) return false;
        // On one disk a rename is instant; across two it takes a copy, then
        // deleting what was copied in full.
        if (op == Op::Move && ::rename(src.c_str(), dst.c_str()) == 0) return true;
        m_total.store(Bytes(src));
        m_buf.resize(1 << 20);
        const bool ok = CopyNew(src, dst) && (op == Op::Copy || DeleteTree(src, true));
        m_buf = {};
        return ok;
    }

} // namespace sl::menu::ui
