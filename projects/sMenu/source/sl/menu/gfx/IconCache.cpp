#include <sl/menu/gfx/IconCache.hpp>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>

namespace sl::menu::gfx {

    // Loads pictures away from the frame. It serves what the screen asked for
    // last, and of that the first; what no frame has asked for in a while has
    // scrolled past, and goes.
    struct IconCache::Worker {
        std::mutex              mx;
        std::condition_variable cv;
        std::vector<Job>        todo, done;
        const IconCache        *busy = nullptr;   // whose picture is being made
        u64                     busy_key = 0;
        bool                    quit = false;
        Thread                  thread {};

        static void Run(void *self) {
            Worker &w = *static_cast<Worker *>(self);
            std::unique_lock<std::mutex> lk(w.mx);
            for (;;) {
                w.cv.wait(lk, [&] { return w.quit || !w.todo.empty(); });
                if (w.quit) return;
                auto next = w.todo.begin();
                for (auto it = next; it != w.todo.end(); ++it) if ((s32)(it->wanted - next->wanted) > 0) next = it;
                Job j = std::move(*next);
                w.todo.erase(next);
                w.busy = j.to; w.busy_key = j.key;
                lk.unlock();
                Make(j);
                lk.lock();
                w.busy = nullptr;
                w.done.push_back(std::move(j));
            }
        }
        bool Start() {
            // Core 1 as the art worker, a step ahead of it: a cover there takes
            // several times as long as one of these.
            if (R_FAILED(threadCreate(&thread, &Run, this, nullptr, 0x20000, 0x3A, 1)) &&
                R_FAILED(threadCreate(&thread, &Run, this, nullptr, 0x20000, 0x3A, -2)))
                return false;
            if (R_SUCCEEDED(threadStart(&thread))) return true;
            threadClose(&thread);
            return false;
        }
        void Stop() {
            { std::lock_guard<std::mutex> lk(mx); quit = true; }
            cv.notify_one();
            threadWaitForExit(&thread);
            threadClose(&thread);
            for (Job &j : done) if (j.surf) SDL_DestroySurface(j.surf);
        }
    };
    IconCache::Worker *IconCache::s_worker = nullptr;

    void IconCache::FreeAll() {
        for (auto &kv : m_map)
            if (kv.second.tex && m_gfx) m_gfx->FreeImage(kv.second.tex);
        for (SDL_Texture *t : m_pool)
            if (m_gfx) m_gfx->FreeImage(t);
        m_map.clear();
        m_pool.clear();
        m_live = 0;
        m_epoch++;
    }

    void IconCache::SetScale(int px) {
        if (px == m_scale) return;
        // Resolution changed: drop cached textures (and the pool, which is
        // sized for the old scale) so they reload at the new size.
        FreeAll();
        m_scale = px;
    }

    int IconCache::Live() const { return m_live; }

    float IconCache::Aspect(u64 key) const {
        auto it = m_map.find(key);
        return it == m_map.end() ? 0.0f : it->second.aspect;
    }

    void IconCache::Drop(u64 key) {
        m_epoch++;   // it may be on its way, from the file of before
        auto it = m_map.find(key);
        if (it == m_map.end()) return;
        if (it->second.tex) { m_gfx->FreeImage(it->second.tex); m_live--; }
        m_map.erase(it);
    }

    void IconCache::BeginFrame(int budget, bool behind) {
        m_budget = budget;
        m_behind = behind;
        m_frame++;
        if (!s_worker || !m_gfx) return;
        std::vector<Job> ready;
        {
            std::lock_guard<std::mutex> lk(s_worker->mx);
            auto &todo = s_worker->todo, &done = s_worker->done;
            for (auto it = todo.begin(); it != todo.end(); )
                if (it->to == this && (it->epoch != m_epoch || m_frame - it->wanted > 30)) it = todo.erase(it); else ++it;
            for (auto it = done.begin(); it != done.end(); ) {
                const bool stale = it->epoch != m_epoch;
                if (it->to != this || (!stale && budget <= 0)) { ++it; continue; }
                if (!stale) budget--;
                ready.push_back(std::move(*it));
                it = done.erase(it);
            }
        }
        for (Job &j : ready) {
            if (j.epoch == m_epoch && !m_map.count(j.key)) Put(j);
            else if (j.surf) SDL_DestroySurface(j.surf);
        }
    }
    // Known() says no until the answer is in.
    void IconCache::Ask(u64 key) {
        static bool none = false;          // tried once, not every frame
        if (!s_worker && !none) {
            s_worker = new Worker;
            if (!s_worker->Start()) { delete s_worker; s_worker = nullptr; none = true; }
        }
        if (!s_worker) { m_behind = false; return; }   // no thread to be had: as before, a few a frame
        std::lock_guard<std::mutex> lk(s_worker->mx);
        if (s_worker->busy == this && s_worker->busy_key == key) return;
        for (Job &j : s_worker->todo) if (j.to == this && j.key == key && j.epoch == m_epoch) { j.wanted = m_frame; return; }
        for (Job &j : s_worker->done) if (j.to == this && j.key == key && j.epoch == m_epoch) return;
        if (s_worker->todo.size() >= 32) return;       // the next frame asks again
        s_worker->todo.push_back(JobFor(key));
        s_worker->cv.notify_one();
    }

    void IconCache::Trim(int keep) {
        while (m_live > keep) EvictOldest();
        for (SDL_Texture *t : m_pool) m_gfx->FreeImage(t);
        m_pool.clear();
    }

    void IconCache::Exit() {
        // The menu closes both caches together, so whichever is first ends the thread.
        if (s_worker) { s_worker->Stop(); delete s_worker; s_worker = nullptr; }
        FreeAll();
    }

    void IconCache::EvictOldest() {
        auto oldest = m_map.end();
        for (auto it = m_map.begin(); it != m_map.end(); ++it) {
            // Only real textures cost memory; drop the least-recently-used one.
            if (it->second.tex == nullptr) continue;
            if (oldest == m_map.end() || it->second.used < oldest->second.used)
                oldest = it;
        }
        if (oldest != m_map.end()) {
            // Only exactly-m_scale textures are pooled: Load overwrites them
            // whole, so an odd-sized one (see Load's fallback) must go.
            const int w = oldest->second.tex->w, h = oldest->second.tex->h;
            if (m_scale > 0 && w == m_scale && h == m_scale) m_pool.push_back(oldest->second.tex);
            else if (m_gfx) m_gfx->FreeImage(oldest->second.tex);
            m_map.erase(oldest);
            m_live--;
        }
    }

    SDL_Texture *IconCache::Get(u64 app_id) {
        if (!m_gfx) return nullptr;

        auto it = m_map.find(app_id);
        if (it != m_map.end()) {
            it->second.used = ++m_clock;
            return it->second.tex; // may be nullptr (known miss)
        }

        if (m_behind) { Ask(app_id); return nullptr; }

        // Out of decoding budget for this frame: report a miss without
        // recording one, so the next frame tries again rather than caching a
        // permanent nullptr for a perfectly good icon.
        if (m_budget <= 0) return nullptr;
        m_budget--;
        Job j = JobFor(app_id);
        Make(j);
        return Put(j);
    }

    IconCache::Job IconCache::JobFor(u64 key) const {
        Job j;
        j.to = const_cast<IconCache *>(this);
        j.key = key;
        j.epoch = m_epoch;
        j.wanted = m_frame;
        j.path = m_path_fn ? m_path_fn(key) : std::string();
        if (j.path.empty()) {
            char buf[80];
            snprintf(buf, sizeof(buf), "sdmc:/slaunch/%s/%016llX.jpg", m_dir, (unsigned long long)key);
            j.path = buf;
        }
        j.custom = m_custom_fn;
        j.scale = m_scale;
        j.keep_shape = KeepsShape();
        j.look = m_look;
        return j;
    }

    SDL_Texture *IconCache::Put(Job &j) {
        // Evict before adding so we never exceed Capacity live textures. The
        // live count is tracked rather than recounted: this used to walk the
        // whole map on every lookup, which was nothing against a few dozen
        // games but thousands of iterations per icon per frame once a scanned
        // ROM library put an entry in here for every ROM.
        if (m_live >= Capacity()) EvictOldest();

        // Remembered misses cost no GPU memory but the map still grows one
        // entry per key ever asked for, and a ROM library asks for thousands.
        // They are only an optimisation - dropping them all costs one retried
        // load apiece - so the map gets a ceiling too.
        if (m_map.size() >= MissCapacity) {
            for (auto it = m_map.begin(); it != m_map.end(); ) {
                if (it->second.tex) { ++it; continue; }   // keep live textures
                it = m_map.erase(it);
            }
        }
        SDL_Texture *tex = j.surf ? Upload(j.surf) : nullptr;
        j.surf = nullptr;
        m_map[j.key] = Entry{ tex, ++m_clock, j.aspect };
        if (tex) m_live++;
        return tex;
    }

    bool IconCache::SetLook(int cell, const SDL_Color *ramp) {
        if (cell == m_look.cell && (ramp != nullptr) == m_look.tint && (!ramp || !memcmp(ramp, m_look.ramp, sizeof(m_look.ramp)))) return false;
        m_look.cell = cell;
        m_look.tint = ramp != nullptr;
        if (ramp) memcpy(m_look.ramp, ramp, sizeof(m_look.ramp));
        FreeAll();
        return true;
    }

    // SetLook's work. The colours of the ramp go by brightness, stretched so a
    // pale or a dark picture still uses them all. Dithered, the shades between
    // two of them are woven from both (a 4x4 Bayer pattern); without a ramp the
    // same is done to red, green and blue, four steps each.
    SDL_Surface *IconCache::Paint(SDL_Surface *in, const Look &look) {
        static constexpr Uint8 kBayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
        const int cell = std::max(1, look.cell);
        SDL_Surface *src = in->format == SDL_PIXELFORMAT_RGBA32 ? in : SDL_ConvertSurface(in, SDL_PIXELFORMAT_RGBA32);
        if (src != in) SDL_DestroySurface(in);
        SDL_Surface *out = src ? SDL_CreateSurface(src->w * cell, src->h * cell, SDL_PIXELFORMAT_RGBA32) : nullptr;
        if (!out) { if (src) SDL_DestroySurface(src); return nullptr; }
        auto luma = [](const Uint8 *p) { return (p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8; };
        int lo = 0, span = 255;
        if (look.tint) {
            int hist[256] = {}, n = 0, hi = 255;
            for (int y = 0; y < src->h; y++) {
                const Uint8 *p = (const Uint8 *)src->pixels + y * src->pitch;
                for (int x = 0; x < src->w; x++, p += 4) if (p[3] > 127) { hist[luma(p)]++; n++; }
            }
            for (int c = 0; lo < 255 && (c += hist[lo]) <= n / 50; lo++) {}
            for (int c = 0; hi > 0 && (c += hist[hi]) <= n / 50; hi--) {}
            span = std::max(48, hi - lo);
        }
        // On a light theme the ramp runs from light to dark.
        const bool turned = look.ramp[0].r + look.ramp[0].g + look.ramp[0].b > look.ramp[7].r + look.ramp[7].g + look.ramp[7].b;
        auto shade = [&](int i) { return look.ramp[turned ? 7 - std::min(7, i) : std::min(7, i)]; };
        for (int y = 0; y < src->h; y++) {
            const Uint8 *p = (const Uint8 *)src->pixels + y * src->pitch;
            Uint8 *first = (Uint8 *)out->pixels + y * cell * out->pitch, *d = first;
            for (int x = 0; x < src->w; x++, p += 4) {
                Uint8 px[4] = { p[0], p[1], p[2], (Uint8)(look.cell == 0 ? p[3] : p[3] > 127 ? 255 : 0) };
                const int weave = kBayer[y & 3][x & 3];
                if (look.tint) {
                    const int v = std::clamp((luma(p) - lo) * 7 * 16 / span, 0, 7 * 16);
                    if (look.cell > 0) {
                        const SDL_Color c = shade((v + weave) / 16);
                        px[0] = c.r; px[1] = c.g; px[2] = c.b;
                    } else {
                        const SDL_Color a = shade(v / 16), b = shade(v / 16 + 1);
                        const int f = v % 16;
                        px[0] = (Uint8)(a.r + (b.r - a.r) * f / 16);
                        px[1] = (Uint8)(a.g + (b.g - a.g) * f / 16);
                        px[2] = (Uint8)(a.b + (b.b - a.b) * f / 16);
                    }
                } else {
                    for (int k = 0; k < 3; k++) px[k] = (Uint8)(std::min(3, (p[k] * 3 * 16 / 255 + weave) / 16) * 85);
                }
                for (int k = 0; k < cell; k++, d += 4) memcpy(d, px, 4);
            }
            for (int k = 1; k < cell; k++) memcpy(first + k * out->pitch, first, (size_t)out->w * 4);
        }
        SDL_DestroySurface(src);
        return out;
    }

    SDL_Texture *IconCache::LoadAs(SDL_IOStream *from, int px) {
        SDL_Surface *raw = m_gfx && !Plain() && from ? IMG_Load_IO(from, true) : nullptr;
        if (!raw) return nullptr;
        const int size = m_look.cell > 0 ? std::max(1, px / 2) : px;
        SDL_Surface *surf = m_gfx->ScaleSurface(raw, size, size);
        if (surf) surf = Paint(surf, m_look);
        if (!surf) return nullptr;
        SDL_Texture *tex = SDL_CreateTextureFromSurface(m_gfx->Renderer(), surf);
        if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_DestroySurface(surf);
        return tex;
    }

    void IconCache::Make(Job &j) {
        const std::string own = j.custom ? j.custom(j.key) : std::string();
        SDL_Surface *raw = IMG_Load((own.empty() ? j.path : own).c_str());
        if (!raw) return;
        if (raw->h > 0) j.aspect = (float)raw->w / (float)raw->h;
        if (j.scale <= 0) {                       // full resolution
            j.surf = Gfx::ScaleSurface(raw, raw->w, raw->h);
            return;
        }
        SDL_Surface *surf = nullptr;
        const int size = j.look.cell > 0 ? std::max(1, j.scale / j.look.cell) : j.scale;   // of the picture, before its pixels are blown up
        if (j.keep_shape && j.aspect > 0 && (j.aspect < 0.96f || j.aspect > 1.04f)) {
            const int w = j.aspect < 1 ? std::max(1, (int)(size * j.aspect)) : size;
            const int h = j.aspect > 1 ? std::max(1, (int)(size / j.aspect)) : size;
            surf = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32);   // clear to start with
            if (surf) {
                SDL_Surface *in = Gfx::ScaleSurface(raw, w, h);
                if (!in) { SDL_DestroySurface(surf); return; }
                SDL_SetSurfaceBlendMode(in, SDL_BLENDMODE_NONE);
                const SDL_Rect to { (size - w) / 2, (size - h) / 2, w, h };
                SDL_BlitSurfaceScaled(in, nullptr, surf, &to, SDL_SCALEMODE_LINEAR);
                SDL_DestroySurface(in);
            }
        }
        if (!surf) surf = Gfx::ScaleSurface(raw, size, size);
        if (surf && (j.look.cell > 0 || j.look.tint)) surf = Paint(surf, j.look);
        j.surf = surf;
    }

    SDL_Texture *IconCache::Upload(SDL_Surface *surf) {
        SDL_Texture *tex = nullptr;
        if (m_scale > 0 && surf->w == m_scale && surf->h == m_scale) {
            if (!m_pool.empty()) { tex = m_pool.back(); m_pool.pop_back(); }
            else {
                // ponytail: OOM in applet slot, return nullptr rather than crash
                tex = SDL_CreateTexture(m_gfx->Renderer(), SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_STATIC, m_scale, m_scale);
                if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
            }
            if (tex && !SDL_UpdateTexture(tex, nullptr, surf->pixels, surf->pitch)) {
                m_gfx->FreeImage(tex);
                tex = nullptr;
            }
        } else {
            // Full resolution, or scaling fell back to the source size (out of
            // memory): an odd-sized texture that must not enter the pool,
            // which assumes m_scale.
            tex = SDL_CreateTextureFromSurface(m_gfx->Renderer(), surf);
        }
        SDL_DestroySurface(surf);
        return tex;
    }

} // namespace sl::menu::gfx
