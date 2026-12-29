#pragma once
#include <SDL3/SDL.h>
#ifdef SL_QEXT
#include <switch.h>
#endif
#include <vector>
#include <SDL3_ttf/SDL_ttf.h>
#include <string>
#include <map>
#include <unordered_map>

// Thin SDL3 rendering wrapper for sLaunch's menu.
// Renders at 1280x720. Text uses the console's shared system font (via the
// pl service) so no font file needs to be bundled. Wallpapers are loaded with
// SDL3_image from the SD card.

namespace sl::menu::gfx {

    enum class FontSize { Small = 0, Normal = 1, Large = 2, Title = 3, Count = 4 };

    class Gfx {
    public:
        static constexpr int Width  = 1280;
        static constexpr int Height = 720;

#ifdef SL_QEXT
        static void SetNWindow(NWindow *win);   // call before Init
#endif
        // Opaque art, in two steps so the slow one stays off the render thread:
        // PrepareArt on the worker compresses the surface and keeps the result on
        // it; UploadArt on the main thread makes the texture, from that if it is
        // there. Without compressed textures it is a plain upload.
        static void PrepareArt(SDL_Surface *surf);
        SDL_Texture *UploadArt(SDL_Surface *surf);
        bool Init();
        void Exit();

        SDL_Renderer *Renderer() { return m_renderer; }

        // Frame
        void Clear(SDL_Color c);
        void Present();

        // Primitives
        void FillRect(int x, int y, int w, int h, SDL_Color c);
        // One quad fading from `top` to `bottom` (per-vertex colour, no banding).
        void FillRectGradientV(int x, int y, int w, int h, SDL_Color top, SDL_Color bottom);
        // Triangles, 3 vertices each, textured by tex (blended).
        void DrawGeometry(SDL_Texture *tex, const SDL_Vertex *v, int n);
        // Drawing into a texture of your own (made with TEXTUREACCESS_TARGET), in
        // its own pixels. PushTarget returns what to hand PopTarget afterwards.
        SDL_Texture *PushTarget(SDL_Texture *t);
        void         PopTarget(SDL_Texture *prev);
        void FillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, SDL_Color c);

        // Many rects, one colour, one draw call. The backgrounds build a shape
        // out of hundreds of slivers; issued one at a time that is hundreds of
        // calls a frame for a single line.
        void FillRects(const SDL_Rect *r, int n, SDL_Color c);

        // Same as FillRect but added to what is already there instead of
        // blended over it, so overlapping draws build up light. This is what
        // makes a glow look like light rather than like paint.
        void FillRectAdd(int x, int y, int w, int h, SDL_Color c);

        // Antialiased line, vertical-major. Coverage is split between the two
        // pixels either side of the exact x for each row, which is what stops a
        // near-vertical line from climbing in visible stair steps. Batched, so
        // the whole line is one draw call.
        void LineAA(float x0, float y0, float x1, float y1, SDL_Color c, float width = 1.0f);
        void GradientV(SDL_Color top, SDL_Color bottom);

        // Text
        int  TextWidth(FontSize s, const char *text);
        int  LineHeight(FontSize s);
        void Text(FontSize s, int x, int y, SDL_Color c, const char *text);
        void TextCentered(FontSize s, int cx, int y, SDL_Color c, const char *text);

        // Images
        SDL_Texture *LoadImage(const char *path);   // nullptr on failure
        SDL_Texture *SurfaceImage(SDL_Surface *s);  // the same from one decoded already, which it frees
        // The picture in grey (its own light and shade kept), drawn in `tint`.
        SDL_Texture *LoadImageTinted(const char *path, SDL_Color tint);
        // A full-screen still wallpaper, from a pre-scaled copy in the card's
        // cache when there is one (see the .cpp).
        SDL_Texture *LoadWallpaper(const char *path);
        // Load a system-entry icon (a white shape on a solid field). Icons that
        // carry no real alpha channel would blit their field as an opaque black
        // square, welding the background into the artwork; this turns their
        // brightness into the alpha channel so the field becomes a theme colour
        // (Theme::icon_bg) drawn behind them. Files that already have alpha are
        // loaded unchanged. Pass w/h = 0 to keep the file's own resolution.
        SDL_Texture *LoadGlyph(const char *path, int w, int h);
        // Load an image and downscale it once into a wxh static texture, so later
        // per-frame blits are cheap and it uses far less VRAM than the full-size
        // source (used for grid/line app icons). Falls back to the full image if
        // a render target can't be made.
        SDL_Texture *LoadImageScaled(const char *path, int w, int h);
        // Same rescale, left as an RGBA8888 surface for the caller to upload
        // into a texture it already owns (IconCache's pool). Frees raw.
        static SDL_Surface *ScaleSurface(SDL_Surface *raw, int w, int h);
        // Same, from an encoded image already in memory (e.g. embedded cover art).
        SDL_Texture *LoadImageScaled(const void *data, size_t len, int w, int h);
        // Same job, scale-to-cover instead of LoadImageScaled's stretch-to-fit:
        // the larger of the two axis ratios is used, so the target is filled
        // with no border, and whichever axis overflows is centre-cropped - a
        // source that isn't already w:h comes out cropped, not squashed. biasY
        // (0=top, 0.5=centre, 1=bottom) shifts a vertical crop off centre; it
        // has no effect on an axis that isn't being cropped at all.
        SDL_Texture *LoadImageCropped(const char *path, int w, int h, float biasY = 0.5f);
        void         FreeImage(SDL_Texture *tex);
        void         DrawCover(SDL_Texture *tex, Uint8 alpha = 255); // fullscreen cover-fit
        // Blit a texture into the dst rect (scaled to fit exactly; app icons are
        // square so this preserves them). alpha modulates the whole image.
        void         DrawImage(SDL_Texture *tex, int x, int y, int w, int h, Uint8 alpha = 255);
        // Layout explosion. Between BeginCapture and EndCapture everything is
        // drawn onto a clear 1280x720 page instead of the screen, and each text,
        // image and card drawn is listed with its rect. Keep() copies a rect of
        // the page into the atlas the flying pieces are drawn from.
        struct Drawn { SDL_FRect r; Uint64 key; bool solid; };   // solid: image or card, not text
        bool         BeginCapture();
        void         EndCapture();
        const std::vector<Drawn> &Captured() const { return m_drawn; }
        bool         Keep(const SDL_FRect &r, SDL_FRect &atlas_src);   // false: atlas full
        SDL_Texture *Atlas() const { return m_atlas; }
        void         FreeCapture();
        // `src` of the atlas drawn w x h, centred at (cx, cy), rotated.
        void         DrawPiece(const SDL_FRect &src, float cx, float cy, float angle_deg,
                               Uint8 alpha = 255);
        // Same piece as a box `depth` thick, tumbled about its own x and y
        // (rx, ry) before the in-plane turn `a` (all radians), in perspective.
        // The edges of `src` are stretched over the sides like a case spine.
        void         DrawPieceBox(const SDL_FRect &src, float cx, float cy, float a,
                                  float rx, float ry, float depth, Uint8 alpha = 255);
        // Same, but recolours the texture first - for a white-glyph-on-alpha
        // icon (LoadGlyph's output) that has to take the theme's colour, the
        // same way Text() tints a cached glyph rather than shipping one PNG
        // per possible colour.
        void         DrawImageTinted(SDL_Texture *tex, int x, int y, int w, int h,
                                     SDL_Color c, Uint8 alpha = 255);
        // Part of a texture (src in its own pixels) into dst, colour-modulated by c.
        // The screen's own pieces of a full-screen picture, in one draw call.
        void         DrawPieces(SDL_Texture *tex, const SDL_Rect *r, int n);
        void         DrawRegion(SDL_Texture *tex, const SDL_FRect &src, const SDL_FRect &dst,
                                SDL_Color c = { 255, 255, 255, 255 }, Uint8 alpha = 255);
        // A band between two curves, in ONE draw call: n samples in order along
        // it, each a left and a right x at a height, with the texture's u at
        // both (0..1) and its v. For shapes that bend - a blade bowed along its
        // stack, the face between two stacks - which drawn as rows of
        // DrawRegion cost a call a row, a couple of thousand a frame.
        // tex null = flat colour.
        struct BandPt { float xl, xr, y, ul, ur, v; };
        void         DrawBand(SDL_Texture *tex, const BandPt *pts, int n,
                              SDL_Color c = { 255, 255, 255, 255 }, Uint8 alpha = 255);
        // Nine-slice: the corners keep their size (border px of the texture),
        // the edges stretch one way and the middle both, so a framed panel
        // image fits any box without its corners smearing.
        void         Draw9(SDL_Texture *tex, int x, int y, int w, int h, int border,
                           SDL_Color c = { 255, 255, 255, 255 }, Uint8 alpha = 255);

        // ---- 3D quads (coverflow) -----------------------------------------
        // Camera sits at the origin looking down +z with y up; a quad is given
        // by its four corners in that space, in the order top-left, top-right,
        // bottom-right, bottom-left, and is perspective projected here.
        //
        // Each quad is cut into vertical strips before being handed to
        // SDL_RenderGeometry. That is not an optimisation, it is a correctness
        // fix: RenderGeometry interpolates texture coordinates linearly in
        // *screen* space, so a steeply rotated quad shears its texture the way
        // PS1 games do. Interpolating the corners in 3D and projecting each
        // strip separately keeps the error inside a strip small enough to
        // vanish. All strips share one texture, so the whole quad still costs a
        // single draw call.
        //
        // alpha_top/alpha_bottom fade down the quad via per-vertex colour,
        // which is what makes the mirrored reflection under a cover free.
        // flip_v mirrors the texture vertically, for that reflection.
        // uv is {u0, v0, u1, v1} in 0..1 and selects a sub-rectangle of the
        // texture. That is what lets one box wrap - back, spine, front in a
        // single image - texture three faces of a 3D box without slicing it
        // into separate textures or compositing a new one per title.
        void DrawQuad3D(SDL_Texture *tex, const float corners[4][3],
                        SDL_Color tint, Uint8 alpha_top, Uint8 alpha_bottom,
                        bool flip_v = false, int strips = 20,
                        const float uv[4] = nullptr);
        // Project a view-space point to screen coordinates. Exposed so layout
        // and touch hit-testing can agree with what was drawn.
        void Project3D(const float p[3], float &sx, float &sy) const;

        // Focal length in pixels. 900 over a 720-tall surface is about a 44
        // degree vertical field of view - wide enough for the row to splay out,
        // narrow enough that the centre cover is not distorted.
        static constexpr float Focal = 900.0f;

        // Fonts
        // The system (pl) font is always loaded and used as the "default".
        // A content font can be loaded from a .ttf/.otf on the SD card; when
        // present it is used for drawing unless UseDefaultFont(true) forces the
        // default (so the Fonts screen stays readable regardless of choice).
        bool LoadContentFont(const char *path); // false on failure (keeps prev)
        void ClearContentFont();                // revert to system font
        bool HasContentFont() const { return m_altLoaded; }
        void UseDefaultFont(bool v) { m_useDefault = v; }
        // A layout with letters of its own: they stand in for the four sizes,
        // on every screen that does not ask for the default font. nullptr ends it.
        // Draws only inside r; null: everywhere again. The full-screen shader
        // passes know nothing of it, so meanwhile they give way to SDL's drawing.
        void Clip(const SDL_Rect *r);
        bool Clipped() const { return m_clipped; }
        void SetLayoutFont(const char *path, const int *pts = nullptr) { m_layoutFont = path; m_layoutPts = pts; }
        // Nothing rounded and no soft shadows: Card draws plain boxes.
        void SetSquare(bool v) { m_square = v; }

        // ---- extra faces ----------------------------------------------------
        // A typeface at any point size, outside the four FontSize slots, for a
        // layout defined by its type (Metro draws in Selawik, the open stand-in
        // for Segoe). Opened once per (path, size) and kept until Exit. The
        // system font backs it for anything it has no glyph for, so a Japanese
        // game name still renders. nullptr if the file will not open: draw
        // with a FontSize instead.
        TTF_Font *Face(const char *path, int pt);
        TTF_Font *Covering(TTF_Font *f, const char *text);   // f, or the console's font if f lacks a letter
        int  TextWidth(TTF_Font *f, const char *text);
        int  LineHeight(TTF_Font *f);
        void Text(TTF_Font *f, int x, int y, SDL_Color c, const char *text);
        // Turned a quarter clockwise, reading top to bottom from (x, y): the
        // left edge of the box it fills is x, its top is y.
        void TextDown(TTF_Font *f, int x, int y, SDL_Color c, const char *text, bool up = false);
        // Text as a texture for a 3D face: white, broken into lines w layout
        // pixels wide at most. Free with FreeImage.
        SDL_Texture *TextBlock(FontSize s, const char *text, int w);
        // An image filling w x h, cropped to that shape rather than stretched.
        void DrawImageCrop(SDL_Texture *tex, int x, int y, int w, int h, Uint8 alpha = 255);

        // ---- supersampling (desktop simulator only) -------------------------
        // Render the same 1280x720 layout into a surface N times larger, for
        // screenshots that are actually high resolution rather than an upscale.
        //
        // Everything the menu draws stays in 1280x720 coordinates: SDL's logical
        // size maps them onto the bigger target, and fonts are opened N times
        // larger so glyphs are rasterised at the output resolution instead of
        // being stretched. Text metrics are therefore divided back down by N,
        // which is exact at N=1 and can differ by a pixel above it - so trust
        // N=1 for pixel-exact layout checks and use N>1 for pictures.
        //
        // Must be called before Init(). The console always runs at 1.
        void SetSupersample(int n) { m_ss = (n < 1) ? 1 : (n > 4 ? 4 : n); }
        int  Supersample() const { return m_ss; }
        float TextScale() const { return m_ts; }   // text texture pixels per layout pixel

        // Anti-aliasing, by drawing the whole frame into an offscreen surface
        // twice the size and letting the filtered copy-down average it. Must be
        // set BEFORE Init - it decides how text is rasterised and whether the
        // offscreen surface is made at all. Ignored when SetSupersample has
        // already asked for a larger window (the simulator), which is the same
        // thing done a different way.
        void SetAntialias(bool on) { m_aa = on; }
        bool Antialias() const { return m_aa_on; }
        // Open a window (simulator) instead of the console's single fullscreen
        // surface. No effect on hardware, where SDL has one window anyway.
        void SetWindowTitle(const char *title) { m_title = title; }

        // ---- live effects ---------------------------------------------------
        // The frame is drawn into a texture instead of straight to the screen,
        // which is what makes these possible: they sample the menu as it is
        // this frame, not a still prepared earlier. Costs one extra fullscreen
        // blit per frame. If the GPU will not give us a render target the
        // capture is skipped and everything below degrades to nothing drawn,
        // never to a broken frame.

        // Blur whatever has been drawn so far behind this rect, and draw it
        // there - frosted glass over the live menu. downscale is the blur
        // strength: the scene is sampled through a 1/n texture, so 8 is soft
        // and 2 is barely there.
        void DrawSceneBlurred(int x, int y, int w, int h, int downscale = 8,
                              Uint8 alpha = 255);

        // ---- GPU effects ------------------------------------------------------
        // Shader programs drawn by talking to GL directly, between SDL draws
        // (see the raw GL section of Gfx.cpp for how the two share a context).
        // A program is a vertex + fragment body, compiled once and cached by
        // the vs pointer - pass string literals. Positions are in 1280x720
        // menu space via Clip(); fragment output is premultiplied, so
        // vec4(rgb*a, a) blends and vec4(rgb, 0) adds.
        //
        // FxProgram returns -1 and FxBegin false whenever GL is unavailable,
        // a shader fails to build, or sdmc:/slaunch/config/no_gpu_fx exists -
        // callers keep their rect-drawn version for exactly that case.
        int  FxProgram(const char *vs, const char *fs);
        // A background shader file, base path without the extension: GL reads
        // base.frag, deko3d base.dksh (scripts/bg-shader.py). -1 = none / broken.
        int  FxProgramFile(const char *base);
        bool FxBegin(int prog);
        void FxSet(const char *name, float a);
        void FxSet(const char *name, float a, float b, float c, float d);
        void FxSet(const char *name, SDL_Color c);   // rgba as 0..1
        void FxStrip(int columns);   // aV.x = column 0..n-1, aV.y = 0 / 1 edge
        void FxQuads(int count);     // aV.z = quad index, Corner() = 0..1 corner
        void FxEnd();
        // Bind a texture for the open program's `uTex` sampler (null = white).
        // Its coordinates must be multiplied by `uTexScale.xy`.
        void FxTexture(SDL_Texture *tex);
        // End any open pass. Gfx's own SDL draws do this themselves; code that
        // calls SDL directly (render targets, clip rects) must do it first.
        void FxClose();

        // A rounded card, drawn on the GPU in the open pass: image (or fill),
        // anti-aliased corners, a soft drop shadow, a selection ring + glow
        // and optionally a fading floor reflection. Returns false when the
        // GPU path is unavailable, so the caller can draw its plain version.
        struct CardStyle {
            float     radius  = 14.0f;
            float     shadow  = 18.0f;        // 0 = none
            float     glow    = 0.0f;         // 0..1, selection
            SDL_Color glow_col{ 255, 255, 255, 255 };
            SDL_Color fill{ 0, 0, 0, 0 };     // under the image, or on its own
            bool      glyph   = false;        // tex is a mask: paint it in `tint`
            SDL_Color tint{ 255, 255, 255, 255 };
            float     band    = 0.0f;         // darkened strip at the bottom, px
            bool      reflect = false;
        };
        bool Card(SDL_Texture *tex, float x, float y, float w, float h,
                  const CardStyle &style, Uint8 alpha = 255);
        bool CardsOk();   // Card will draw (textured ones included)

        // A blurred copy of src, made on the GPU (see Gfx.cpp); radius is in
        // full-size pixels. nullptr if render targets are unavailable.
        SDL_Texture *Blurred(SDL_Texture *src, int radius);

        // A folder face: up to four textures in a 2x2 (one fills it) on a
        // plate, size x size. Free with FreeImage. nullptr without RT support.
        // aspect: each picture's own width / height, when its texture's is not it.
        SDL_Texture *Mosaic(SDL_Texture *const *src, int n, int size, SDL_Color plate,
                            const float *aspect = nullptr);

        // Additive halo around a rect. No render target: concentric rects in
        // ADD blending, which at this size reads the same as a real bloom and
        // costs `spread` fills.
        void GlowRect(int x, int y, int w, int h, SDL_Color c, int spread = 12);

    private:
        void         SettleTarget();
        SDL_Texture *ScaleToTexture(SDL_Surface *raw, int w, int h);   // frees raw
        bool FxTexturesWork();
        bool FxTextureSelfTest();
        bool Quad3DGpu(SDL_Texture *tex, const float c[4][3], SDL_Color tint,
                       Uint8 alpha_top, Uint8 alpha_bottom, bool flip_v, const float uv[4]);
        SDL_Surface *CoverSurface(SDL_Surface *raw, int w, int h, float biasY);   // frees raw
        static constexpr const char *kWallCacheDir = "sdmc:/slaunch/cache/wallpaper";
        void SetLogical();   // 1280x720 layout on the current target, if scaled
        struct Perf {
            Uint64 frame_start = 0, window_start = 0;
            Uint64 draw = 0, present = 0, worst = 0;
            unsigned frames = 0;
            bool opened = false;   // perf.log truncated this session
        } m_perf;
        void PerfSample(Uint64 t_present);
        void BeginScene();   // called by Clear
        void EndScene();     // called by Present
        bool ShaderFxInit();              // compile on first use; false = unavailable
        unsigned m_fx_vbo = 0;
        SDL_Texture *m_fx_tex = nullptr;   // bound by FxTexture in the open pass
        bool m_fx_tex_ok = false;          // SDL_GL_BindTexture really binds
        bool m_gles = false;               // SDL's GLES2 renderer (the console's)
        int      m_fx_tried = 0;          // 0 not yet, 1 ready, -1 gave up

        SDL_Texture *m_scene = nullptr;   // this frame, as a texture
        SDL_Texture *m_page = nullptr, *m_atlas = nullptr, *m_cap_prev = nullptr;   // BeginCapture
        bool         m_capturing = false;
        std::vector<Drawn> m_drawn;
        float        m_ax = 0, m_ay = 0, m_arow = 0;   // atlas shelf packing
        void         Record(float x, float y, float w, float h, Uint64 key, bool solid = false);
        SDL_Texture *m_small = nullptr;   // downscale scratch for the blur
        int          m_small_div = 0;     // what m_small was built for

        SDL_Window   *m_window   = nullptr;
        SDL_Renderer *m_renderer = nullptr;
        TTF_Font     *m_sysFonts[(int)FontSize::Count] = {}; // system (pl) - default
        TTF_Font     *m_altFonts[(int)FontSize::Count] = {}; // selected content font
        bool          m_altLoaded  = false;
        bool          m_useDefault = false;
        bool          m_square = false;
        const char   *m_layoutFont = nullptr;
        bool m_clipped = false;
        const int  *m_layoutPts = nullptr;   // its four sizes, when not the usual
        int           m_ss         = 1;        // content scale (text raster, layout)
        // Window pixels per layout pixel: m_ss, or 1.5 when anti-aliasing runs
        // 720p layout in a 1080p window. Glyphs are rasterised at this scale so
        // they land on the screen 1:1; at m_ss (2) they were shrunk to 0.75
        // and the filtering pulled in specks of neighbouring atlas glyphs.
        float         m_ts         = 1.0f;
        bool          m_aa         = false;    // requested before Init
        bool          m_aa_on      = false;    // the larger window was created
        // Scratch for DrawQuad3D's subdivision. A member so a face split into
        // a few hundred cells does not allocate every frame.
        std::vector<SDL_Vertex> m_geom;
        std::vector<int>        m_geomIdx;   // DrawBand's triangles
        std::vector<SDL_FRect>  m_frects;   // FillRects' conversion scratch
        const char   *m_title      = "sLaunch";

        // Content-font sizes are opened on first use, not all at once.
        //
        // TTF_OpenFont re-reads and re-parses the file per call, and a CJK font
        // is tens of megabytes - opening all four sizes up front read 74 MB off
        // the SD card before the menu could draw anything, which measured as the
        // single largest cost in start-up. A layout typically draws two of the
        // four sizes, and the rest are opened only if something asks for them.
        std::string   m_altPath;
        TTF_Font     *Font(FontSize s);
        void FreeAltFonts();

        // --- Text --------------------------------------------------------
        // Drawn by SDL3_ttf's renderer text engine: each glyph is rasterised
        // once into atlas textures the engine keeps, and each label is a
        // TTF_Text - laid out once, then drawn as geometry out of the atlas.
        // Scrolling a list of long names therefore creates no textures at
        // all. Per-label textures used to, which is what the slot pool that
        // stood here existed to contain (1207 allocations over 600 frames of
        // scrolling before it, and on SDL_GPU still an allocation per label).
        // Cleared when the active font changes; `used` is an LRU stamp.
        struct CachedText { TTF_Text *text; uint64_t used; };
        TTF_TextEngine *m_textEngine = nullptr;
        // Layouts, not textures: small, so bounded by count.
        static constexpr size_t kTextCacheMax = 1024;
        std::unordered_map<std::string, CachedText> m_textCache;
        std::vector<TTF_Text *> m_textRetired;    // destroyed in Present, see below
        std::vector<TTF_Font *> m_fontRetired;    // closed after them
        std::unordered_map<std::string, int> m_widthCache;   // TextWidth memo
        // Face(): the faces, their system-font fallbacks (closed after them),
        // and TextDown's rasterised labels. All live until Exit.
        struct FaceAt { std::string path; int pt; TTF_Font *font; };
        std::vector<FaceAt> m_faces;   // a handful, asked for several times per label: no key to build
        std::vector<TTF_Font *> m_faceFallbacks;
        std::unordered_map<TTF_Font *, TTF_Font *> m_fallbackOf;   // face -> its console-font fallback
        std::map<std::pair<TTF_Font *, Uint32>, bool> m_ownGlyph;   // Covering's per-face answers
        std::unordered_map<std::string, SDL_Texture *> m_downText;
        const void *m_plFontAddr = nullptr;
        size_t      m_plFontSize = 0;
        uint64_t m_textClock = 0;
        // Accounting, for the debug overlay and the sim: `creates` counts
        // layouts made since start and should go flat once a list has been
        // seen; there are no text textures, hence no slots and no bytes.
        struct TexStats { long creates; long failures; long slots; long cached; size_t cached_bytes; };
    public:
        TexStats Textures() const {
            return { m_texCreates, m_texFailures, 0, (long)m_textCache.size(), 0 };
        }
    private:
        long m_texCreates = 0;
        long m_texFailures = 0;   // layouts the engine refused
        // Evicted textures (and text layouts, whose release can free an atlas
        // texture) wait here and are destroyed in Present(), never mid-frame. Freeing one while Mesa still has it bound leaves a buffer
        // object in its context pointing at released memory, and the next
        // draw's pushbuf_validate walks that list and dereferences the null.
        // That is the crash; SDL only flushes its own pending command queue on
        // destroy, which does not cover a binding Mesa is still holding.
        std::vector<SDL_Texture *> m_textGraveyard;
        TTF_Text *GetText(TTF_Font *font, const char *text);
        void EvictText(size_t count);       // retire least-recently-used entries
        void ReapTextures();                // destroy the retired ones (Present only)
        void ClearTextCache();

        // --- Gradient background cache ------------------------------------
        // GradientV would otherwise issue 720 draw calls per frame; instead we
        // bake it into a 1xHeight texture and stretch-blit it, regenerating
        // only when the theme Colors change.
        SDL_Texture *m_gradTex = nullptr;
        // 1x1 opaque white, created on demand. DrawQuad3D substitutes it for a
        // null texture: SDL_RenderGeometry is documented to accept NULL and draw
        // flat colour, but on this backend those triangles do not appear, which
        // silently loses every untextured face. Modulating a white pixel by the
        // vertex colour gives the same result and always draws.
        SDL_Texture *m_whiteTex = nullptr;
        SDL_Texture *WhiteTexture();
        SDL_Color    m_gradTop = {}, m_gradBottom = {};
        bool         m_gradValid = false;
    };

} // namespace sl::menu::gfx
