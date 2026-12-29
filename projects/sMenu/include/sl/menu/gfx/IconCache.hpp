#pragma once
#include <switch.h>
#include <SDL3/SDL.h>
#include <sl/menu/gfx/Gfx.hpp>
#include <unordered_map>
#include <vector>
#include <functional>
#include <string>
#include <cstdint>

// Bounded texture cache for application icons. The JPEGs are extracted to
// slaunch/cache/icons/<id>.jpg by the menu process (see sMenu/main.cpp); this
// turns them into GPU textures on demand for the icon-based UI modes.
//
// Only a screenful of icons is ever visible at once, so the cache keeps at most
// Capacity textures and evicts the least-recently-used when full - this bounds
// applet-heap use no matter how many games are installed. A title that has no
// cached icon file is remembered as a miss so we don't stat() it every frame.

namespace sl::menu::gfx {

    class IconCache {
    public:
        // subdir is under sdmc:/slaunch/ (e.g. "cache/icons" or "cache/boxart").
        void Init(Gfx *gfx, const char *subdir = "cache/icons") { m_gfx = gfx; m_dir = subdir; }
        void Exit();                       // free every texture (call before Gfx::Exit)

        // Returns the icon texture for app_id, loading it if needed, or nullptr
        // when the title has no cached icon. Touching an entry marks it recent.
        SDL_Texture *Get(u64 app_id);

        // Load resolution for subsequent Get()s. 0 = original (used by Line mode,
        // which draws few large covers); a positive value downscales once at load
        // (Grid/List, many small tiles). Changing it drops cached textures so
        // they reload at the new size.
        void SetScale(int px);

        // How every picture is drawn. `ramp`: in these eight colours, dark to
        // light, or in its own (nullptr). `cell`: dithered, in square pixels
        // this many of the texture's wide, or smooth (0). True when that
        // changed anything, and everything loads again.
        bool SetLook(int cell, const SDL_Color *ramp);
        bool Plain() const { return m_look.cell == 0 && !m_look.tint; }
        // A picture from anywhere, made the way this cache makes its own when
        // it draws pixels, and as LoadImage does when not. The caller frees it.
        SDL_Texture *LoadAs(SDL_IOStream *from, int px);   // px: as large as it is drawn; closes `from`

        // Width / height of the picture as it is on the card, 0 while it is not
        // loaded: BoxScale squeezes every picture into a square texture.
        float Aspect(u64 key) const;
        // The shape to draw its texture in: 1 when the picture is not squeezed.
        float Stretch(u64 key) const { return KeepsShape() ? 1.0f : Aspect(key); }

        // Get() has an answer for this key, a picture or none: not still waiting
        // for its turn to load.
        bool Known(u64 key) const { return m_map.count(key) != 0; }

        // Memory is short: keep the few used last.
        void Trim(int keep);

        // Forget one key, so its next Get() reloads the file.
        void Drop(u64 key);

        // Decoding budget for the current frame.
        //
        // Get() decodes synchronously, and the layouts call it once per visible
        // entry while drawing, so the first frame after the menu opens used to
        // decode an image for every entry on screen before anything appeared -
        // most of the wait between pressing HOME and seeing the menu. With a
        // budget, a frame decodes a few and returns nullptr for the rest; the
        // layouts already draw a placeholder for a missing icon, so the art
        // streams in over the next handful of frames instead of gating the
        // first one.
        //
        // `behind`: Get() only asks for a picture, a thread of its own reads,
        // decodes and paints it, and this uploads what is ready, `budget` a
        // frame. On the console one picture takes most of a frame, so a row
        // scrolling along stuttered at every new one. A layout that uses this
        // asks for the next few either side as well (see Known).
        void BeginFrame(int budget, bool behind = false);
        static constexpr int GridScale = 192;   // default downscale for grid/list
        static constexpr int BoxScale  = 512;   // box art, drawn as tall as the shelf

        // Small icons keep their shape: one that is not square lies in the
        // middle of its tile with nothing either side, not stretched over it.
        void KeepShape() { m_keep_shape = true; }

        // Live textures held (misses excluded), for the debug overlay.
        int Live() const;

        // Where a key's image lives, when it is not the cache directory. Set by
        // the menu for launcher shortcuts, whose art is RetroArch's own
        // thumbnail folder rather than anything sLaunch extracted - a .png,
        // under a name, outside slaunch/. Returning an empty string (or leaving
        // this unset) keeps the built-in "<dir>/<key>.jpg" layout, so the NRO
        // and title icons sharing a cache with them are unaffected.
        void SetPathFn(std::function<std::string(u64)> fn) { m_path_fn = std::move(fn); }
        // A picture that comes before any of those, looked for on the card, so
        // on whichever thread loads it.
        void SetCustomFn(std::string (*fn)(u64)) { m_custom_fn = fn; }

    private:
        static constexpr int kCapacity = 48;
        // Box art is a megabyte apiece, seven times a small icon: enough for the
        // row on screen and a few either side.
        int Capacity() const { return m_scale > GridScale ? 24 : kCapacity; }
        // Ceiling on remembered misses (see Get). Generous next to the ~48 live
        // textures, small next to a ROM library.
        static constexpr size_t MissCapacity = 512;

        struct Entry {
            SDL_Texture *tex = nullptr; // null = known miss (no file)
            uint64_t     used = 0;      // last-access tick for LRU
            float        aspect = 0;    // of the file, see Aspect()
        };

        // Textures of evicted entries, kept for reuse. At a fixed scale every
        // icon is the same size, so a new one is uploaded into an old texture
        // instead of destroying one and creating another. Scrolling a ROM
        // library used to do that up to twice a frame, for as long as the
        // stick was held - the same GPU allocation churn that once took the
        // text cache down (see Gfx::EvictText) - and the pool caps it at
        // Capacity() allocations for the life of the cache.
        std::vector<SDL_Texture *> m_pool;

        struct Look { int cell = 0; bool tint = false; SDL_Color ramp[8] = {}; };   // SetLook
        // One picture to load, with all it takes, so that any thread can.
        struct Job {
            IconCache   *to = nullptr;
            u64          key = 0;
            u32          epoch = 0;          // m_epoch when it was asked for
            u32          wanted = 0;         // the frame that last asked for it
            std::string  path;
            std::string (*custom)(u64) = nullptr;
            int          scale = 0;
            bool         keep_shape = false;
            Look         look;
            SDL_Surface *surf = nullptr;     // the result: nullptr is a miss
            float        aspect = 0;
        };
        struct Worker;                       // the thread, one for all the caches
        static Worker *s_worker;

        Gfx        *m_gfx  = nullptr;
        const char *m_dir  = "cache/icons";
        uint64_t    m_clock = 0;
        int         m_scale = GridScale;   // current load size (0 = original)
        bool        m_keep_shape = false;
        Look        m_look;
        int         m_budget = 9999;       // decodes left this frame
        bool        m_behind = false;      // BeginFrame
        u32         m_epoch  = 0;          // bumped by FreeAll: what is on its way is stale
        u32         m_frame  = 0;
        int         m_live   = 0;          // live textures, tracked not recounted
        std::function<std::string(u64)> m_path_fn;
        std::string (*m_custom_fn)(u64) = nullptr;
        std::unordered_map<u64, Entry> m_map;

        bool KeepsShape() const { return m_keep_shape && (m_scale <= GridScale || m_look.cell > 0); }
        static SDL_Surface *Paint(SDL_Surface *in, const Look &look);   // frees in
        void EvictOldest();
        void FreeAll();
        void Ask(u64 key);
        Job  JobFor(u64 key) const;
        static void  Make(Job &j);           // reads, decodes, scales and paints
        SDL_Texture *Put(Job &j);            // into a texture, and the map; frees j.surf
        SDL_Texture *Upload(SDL_Surface *surf);
    };

} // namespace sl::menu::gfx
