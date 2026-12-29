#include <sl/menu/audio/Music.hpp>
#include <sl/menu/cfg/UserCfg.hpp>
#include <string>
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <mutex>

namespace sl::menu::audio {

    static MIX_Mixer *g_mixer = nullptr;
    MIX_Mixer *Mixer() { return g_mixer; }

    // The mixer is made without a device (MIX_CreateMixer) and fed to one of
    // our own, so the device can be closed and opened again under it.
    static SDL_AudioSpec    g_spec{};
    static SDL_AudioStream *g_out = nullptr;   // the open device, or null
    static bool             g_out_wanted = true;   // false between Suspend and Resume
    static std::mutex       g_out_mx;              // g_out, g_out_wanted

    namespace {
        // Device thread: it wants `additional` more bytes; the mixer makes them.
        void SDLCALL FeedDevice(void *, SDL_AudioStream *stream, int additional, int) {
            static float buf[2048];
            const int frame = (int)sizeof(float) * g_spec.channels;   // whole frames only
            additional = (additional + frame - 1) / frame * frame;
            while (additional > 0) {
                const int n = std::min(additional, (int)sizeof(buf));
                if (MIX_Generate(g_mixer, buf, n) < 0) return;   // < 0: an error, >= 0: n bytes written
                SDL_PutAudioStreamData(stream, buf, n);
                additional -= n;
            }
        }

        bool OpenOutputLocked() {
            if (g_out) return true;
            g_out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &g_spec, FeedDevice, nullptr);
            if (!g_out) return false;
            SDL_ResumeAudioStreamDevice(g_out);   // opened paused
            return true;
        }

        void CloseOutputLocked() {
            // Destroying the stream closes the device it opened; the Switch
            // backend then ends its audio renderer session (audrenExit).
            if (g_out) { SDL_DestroyAudioStream(g_out); g_out = nullptr; }
        }
    }

    void SuspendOutput() {
        std::lock_guard<std::mutex> lk(g_out_mx);
        g_out_wanted = false;
        CloseOutputLocked();
    }

    bool ResumeOutput() {
        std::lock_guard<std::mutex> lk(g_out_mx);
        g_out_wanted = true;
        return !g_mixer || OpenOutputLocked();
    }

    namespace {
        constexpr const char *kDir   = "sdmc:/slaunch/music";
        // The tracks are shared; which one is playing, how loud, and whether
        // music is on at all is per account.
        inline std::string StatePath() { return cfg::Path("music.txt"); }

        bool HasAudioExt(const char *name) {
            size_t n = strlen(name);
            auto ends = [&](const char *e) {
                size_t k = strlen(e);
                return n > k && strcasecmp(name + n - k, e) == 0;
            };
            return ends(".mp3") || ends(".ogg") || ends(".flac") ||
                   ends(".opus") || ends(".mod") || ends(".wav");
        }

        std::string BaseName(const std::string &path) {
            size_t slash = path.find_last_of("/\\");
            std::string b = (slash == std::string::npos) ? path : path.substr(slash + 1);
            size_t dot = b.find_last_of('.');
            if (dot != std::string::npos) b = b.substr(0, dot);
            return b;
        }

        bool ReadFile(const std::string &path, std::vector<u8> &out) {
            FILE *fp = fopen(path.c_str(), "rb");
            if (!fp) return false;
            fseek(fp, 0, SEEK_END);
            const long n = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (n > 0 && n < (16 << 20)) {
                out.resize((size_t)n);
                if (fread(out.data(), 1, out.size(), fp) != out.size()) out.clear();
            }
            fclose(fp);
            return !out.empty();
        }

        u32 Be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
        u32 Syncsafe(const u8 *p) { return (u32)p[0] << 21 | (u32)p[1] << 14 | (u32)p[2] << 7 | p[3]; }

        // Picture out of an ID3v2.2/2.3/2.4 tag: the front cover (type 3) if
        // there is one, else the first picture.
        // ponytail: ignores tag-wide unsynchronisation; a tag written that way
        // just yields a broken image, which the decoder rejects.
        std::vector<u8> Id3Picture(FILE *fp) {
            u8 h[10];
            if (fread(h, 1, 10, fp) != 10 || memcmp(h, "ID3", 3) != 0) return {};
            const int ver = h[3];
            if (ver < 2 || ver > 4) return {};
            const u32 size = Syncsafe(h + 6);
            if (size == 0 || size > (16u << 20)) return {};
            std::vector<u8> tag(size);
            if (fread(tag.data(), 1, size, fp) != size) return {};

            size_t pos = 0;
            if ((h[5] & 0x40) && ver >= 3 && size >= 4)   // extended header
                pos = (ver == 4) ? Syncsafe(tag.data()) : Be32(tag.data()) + 4;

            const size_t hdr = (ver == 2) ? 6 : 10;
            std::vector<u8> first;
            while (pos + hdr <= size && tag[pos] != 0) {
                const u8 *f = tag.data() + pos;
                const u32 flen = (ver == 2) ? ((u32)f[3] << 16 | (u32)f[4] << 8 | f[5])
                               : (ver == 4) ? Syncsafe(f + 4) : Be32(f + 4);
                if (flen > size - pos - hdr) break;
                const bool pic = (ver == 2) ? memcmp(f, "PIC", 3) == 0
                                            : memcmp(f, "APIC", 4) == 0;
                if (pic && flen > 4) {
                    const u8 *d = f + hdr, *end = d + flen;
                    const u8 enc = *d++;
                    if (ver == 2) d += 3;                     // "JPG"/"PNG"
                    else { while (d < end && *d) d++; d++; }  // mime + NUL
                    const u8 type = (d < end) ? *d++ : 0;
                    // Description, terminated by a NUL of the text encoding's width.
                    if (enc == 1 || enc == 2) {
                        while (d + 1 < end && (d[0] || d[1])) d += 2;
                        d += 2;
                    } else {
                        while (d < end && *d) d++;
                        d += 1;
                    }
                    if (d < end) {
                        std::vector<u8> img(d, end);
                        if (type == 3) return img;
                        if (first.empty()) first = std::move(img);
                    }
                }
                pos += hdr + flen;
            }
            return first;
        }

        u32 Le32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
        u64 Le64(const u8 *p) { return (u64)Le32(p) | (u64)Le32(p + 4) << 32; }

        // ---- track length, per container ------------------------------------
        // MP3: skip any ID3v2 tag, read the first frame header, and take the
        // frame count from a Xing/Info or VBRI header when there is one; a
        // plain CBR file has none, so its length is size over bitrate.
        double Mp3Seconds(FILE *fp, long size) {
            u8 h[10];
            long off = 0;
            if (fread(h, 1, 10, fp) == 10 && memcmp(h, "ID3", 3) == 0)
                off = 10 + (long)Syncsafe(h + 6) + ((h[5] & 0x10) ? 10 : 0);
            std::vector<u8> b(8192);
            fseek(fp, off, SEEK_SET);
            const size_t n = fread(b.data(), 1, b.size(), fp);
            for (size_t i = 0; i + 4 <= n; i++) {
                if (b[i] != 0xFF || (b[i + 1] & 0xE0) != 0xE0) continue;
                const int ver  = (b[i + 1] >> 3) & 3;      // 3 = MPEG1, 2 = MPEG2, 0 = 2.5
                const int lay  = (b[i + 1] >> 1) & 3;      // 1 = layer III
                const int bri  = b[i + 2] >> 4, sri = (b[i + 2] >> 2) & 3;
                if (ver == 1 || lay != 1 || bri == 0 || bri == 15 || sri == 3) continue;
                static const int kBr1[] = { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320 };
                static const int kBr2[] = { 0,8,16,24,32,40,48,56,64,80,96,112,128,144,160 };
                static const int kSr[]  = { 44100, 48000, 32000 };
                const bool mpeg1 = (ver == 3);
                const int  rate  = kSr[sri] >> (mpeg1 ? 0 : (ver == 2 ? 1 : 2));
                const int  kbps  = mpeg1 ? kBr1[bri] : kBr2[bri];
                const int  spf   = mpeg1 ? 1152 : 576;
                const bool mono  = ((b[i + 3] >> 6) & 3) == 3;
                const size_t side = mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
                const size_t x = i + 4 + side;
                if (x + 12 <= n && (!memcmp(&b[x], "Xing", 4) || !memcmp(&b[x], "Info", 4)) &&
                    (b[x + 7] & 1))
                    return (double)Be32(&b[x + 8]) * spf / rate;
                if (i + 36 + 18 <= n && !memcmp(&b[i + 36], "VBRI", 4))
                    return (double)Be32(&b[i + 36 + 14]) * spf / rate;
                return (double)(size - off - (long)i) * 8.0 / (kbps * 1000.0);
            }
            return 0.0;
        }
        // FLAC: total samples over sample rate, from STREAMINFO.
        double FlacSeconds(FILE *fp) {
            u8 h[4 + 4 + 18];
            if (fread(h, 1, sizeof(h), fp) != sizeof(h) || memcmp(h, "fLaC", 4) != 0) return 0.0;
            const u8 *d = h + 8;
            const u32 rate  = (u32)d[10] << 12 | (u32)d[11] << 4 | d[12] >> 4;
            const u64 total = (u64)(d[13] & 0x0F) << 32 | Be32(d + 14);
            return rate ? (double)total / rate : 0.0;
        }
        // Ogg Vorbis / Opus: the last page's granule position is the sample
        // count; the first page says which codec, and so the rate.
        double OggSeconds(FILE *fp, long size) {
            u8 h[64];
            if (fread(h, 1, sizeof(h), fp) != sizeof(h) || memcmp(h, "OggS", 4) != 0) return 0.0;
            const u8 *pk = h + 27 + h[26];                 // first packet, past the segment table
            if (pk + 19 > h + sizeof(h)) return 0.0;
            double rate = 0.0; u64 preskip = 0;
            if (!memcmp(pk, "\x01vorbis", 7))  rate = Le32(pk + 12);
            else if (!memcmp(pk, "OpusHead", 8)) { rate = 48000.0; preskip = (u64)pk[10] | (u64)pk[11] << 8; }
            if (rate <= 0.0) return 0.0;
            const long tail = std::min(size, 65536L);
            std::vector<u8> b((size_t)tail);
            fseek(fp, size - tail, SEEK_SET);
            if (fread(b.data(), 1, b.size(), fp) != b.size()) return 0.0;
            for (long i = tail - 14; i >= 0; i--)
                if (!memcmp(&b[(size_t)i], "OggS", 4)) {
                    const u64 g = Le64(&b[(size_t)i + 6]);
                    return g > preskip ? (double)(g - preskip) / rate : 0.0;
                }
            return 0.0;
        }
        // WAV: the data chunk's size over the format's byte rate.
        double WavSeconds(FILE *fp) {
            u8 h[12];
            if (fread(h, 1, 12, fp) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0.0;
            u32 byte_rate = 0;
            u8 c[8];
            while (fread(c, 1, 8, fp) == 8) {
                const u32 len = Le32(c + 4);
                if (!memcmp(c, "fmt ", 4)) {
                    u8 f[16];
                    if (len < 16 || fread(f, 1, 16, fp) != 16) return 0.0;
                    byte_rate = Le32(f + 8);
                    fseek(fp, (long)(len - 16 + (len & 1)), SEEK_CUR);
                } else if (!memcmp(c, "data", 4)) {
                    return byte_rate ? (double)len / byte_rate : 0.0;
                } else {
                    fseek(fp, (long)(len + (len & 1)), SEEK_CUR);
                }
            }
            return 0.0;
        }

        // PICTURE metadata block out of a native FLAC file, same preference.
        std::vector<u8> FlacPicture(FILE *fp) {
            u8 h[4];
            if (fread(h, 1, 4, fp) != 4 || memcmp(h, "fLaC", 4) != 0) return {};
            std::vector<u8> first;
            for (bool last = false; !last;) {
                if (fread(h, 1, 4, fp) != 4) break;
                last = (h[0] & 0x80) != 0;
                const u32 len = (u32)h[1] << 16 | (u32)h[2] << 8 | h[3];
                if ((h[0] & 0x7F) != 6) { fseek(fp, len, SEEK_CUR); continue; }
                std::vector<u8> b(len);
                if (fread(b.data(), 1, len, fp) != len) break;
                // type, mime, description, 4x u32 geometry, then length + data.
                size_t p = 0;
                auto u32at = [&](u32 &v) { if (p + 4 > len) return false; v = Be32(&b[p]); p += 4; return true; };
                u32 type, n, skip, dl;
                if (!u32at(type) || !u32at(n) || (p += n) > len || !u32at(n) ||
                    (p += n) > len || !u32at(skip) || !u32at(skip) || !u32at(skip) ||
                    !u32at(skip) || !u32at(dl) || dl > len - p) continue;
                std::vector<u8> img(b.begin() + p, b.begin() + p + dl);
                if (type == 3) return img;
                if (first.empty()) first = std::move(img);
            }
            return first;
        }
    }

    bool Music::Init() {
        ScanTracks();
        ScanThemes();
        LoadState();

        // gfx.Init only brought up VIDEO|JOYSTICK. Tolerate failure - music
        // is optional and must never take the menu down.
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { m_ok = false; return false; }
        if (!MIX_Init()) { SDL_QuitSubSystem(SDL_INIT_AUDIO); m_ok = false; return false; }
        // Stereo float at the device's own rate, which is what a device mixer
        // would have picked (video sound needs the two channels).
        g_spec = SDL_AudioSpec{ SDL_AUDIO_F32, 2, 48000 };
        SDL_AudioSpec dev{};
        int dev_frames = 0;
        if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, &dev_frames) && dev.freq > 0)
            g_spec.freq = dev.freq;
        MIX_Mixer *mixer = MIX_CreateMixer(&g_spec);
        m_track = mixer ? MIX_CreateTrack(mixer) : nullptr;
        // Title themes get a track of their own, so the playlist keeps its place.
        m_theme_track = m_track ? MIX_CreateTrack(mixer) : nullptr;
        bool out_ok = false;
        if (m_track) {
            std::lock_guard<std::mutex> lk(g_out_mx);
            g_mixer = mixer;
            // A game launched while this ran has already asked for the device
            // to stay shut: ResumeOutput opens it when the menu is back.
            out_ok = !g_out_wanted || OpenOutputLocked();
            if (!out_ok) g_mixer = nullptr;
        }
        if (!out_ok) {
            if (m_theme_track) MIX_DestroyTrack(m_theme_track);
            m_theme_track = nullptr;
            if (m_track) MIX_DestroyTrack(m_track);
            m_track = nullptr;
            if (mixer) MIX_DestroyMixer(mixer);
            MIX_Quit();
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            m_ok = false;
            return false;
        }
        m_ok = true;
        ApplyVolume();

        if (m_enabled && !m_tracks.empty())
            StartResumeLoad(m_pos);   // resume where we left off, off the main thread
        return true;
    }

    // Load + seek the current track on a worker so a ~2s MP3 seek never freezes the
    // menu on start. The main thread leaves the mixer alone while m_loading is set.
    void Music::ResumeTrampoline(void *self) {
        Music *m = static_cast<Music *>(self);
        m->PlayCurrent(m->m_load_pos);
        m->m_loading.store(false, std::memory_order_release);
    }

    void Music::StartResumeLoad(double start_seconds) {
        m_load_pos = start_seconds;
        m_loading.store(true, std::memory_order_release);
        if (R_SUCCEEDED(threadCreate(&m_load_thread, &Music::ResumeTrampoline, this,
                                     nullptr, 0x20000, 0x3B, -2))) {
            threadStart(&m_load_thread);
            m_load_running = true;
        } else {
            PlayCurrent(start_seconds);   // fallback: synchronous
            m_loading.store(false, std::memory_order_release);
        }
    }

    void Music::Exit() {
        if (m_load_running) {   // let the resume worker finish before we free anything
            threadWaitForExit(&m_load_thread);
            threadClose(&m_load_thread);
            m_load_running = false;
        }
        if (m_theme_thread_running) {   // and the theme loader
            threadWaitForExit(&m_theme_thread);
            threadClose(&m_theme_thread);
            m_theme_thread_running = false;
        }
        if (m_theme_loaded) { MIX_DestroyAudio(m_theme_loaded); m_theme_loaded = nullptr; }
        SaveState();
        {
            // The device thread mixes from g_mixer: shut it first. The next
            // Init starts with the device wanted, whatever came before.
            std::lock_guard<std::mutex> lk(g_out_mx);
            CloseOutputLocked();
            g_out_wanted = true;
        }
        if (m_ok) {
            if (m_theme_track) { MIX_DestroyTrack(m_theme_track); m_theme_track = nullptr; }
            if (m_theme_audio) { MIX_DestroyAudio(m_theme_audio); m_theme_audio = nullptr; }
            m_theme_path.clear();
            MIX_DestroyTrack(m_track);          // stops it
            m_track = nullptr;
            if (m_music) { MIX_DestroyAudio(m_music); m_music = nullptr; }
            MIX_DestroyMixer(g_mixer);
            g_mixer = nullptr;
            MIX_Quit();
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            m_ok = false;
        }
    }

    void Music::ScanTracks() {
        m_tracks.clear();
        DIR *d = opendir(kDir);
        if (!d) return;
        struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (e->d_name[0] == '.') continue;
            if (HasAudioExt(e->d_name))
                m_tracks.push_back(std::string(kDir) + "/" + e->d_name);
        }
        closedir(d);
        std::sort(m_tracks.begin(), m_tracks.end());
    }

    void Music::Rescan() {
        // The resume worker owns the track list while it runs.
        if (m_loading.load(std::memory_order_acquire)) return;
        const std::string cur = (m_index >= 0 && m_index < (int)m_tracks.size())
                              ? m_tracks[m_index] : std::string();
        ScanTracks();
        ScanThemes();
        m_focus_app = ~0ull;   // look the focused game's theme up again
        const auto f = std::find(m_tracks.begin(), m_tracks.end(), cur);
        if (f != m_tracks.end())             m_index = (int)(f - m_tracks.begin());
        else if (m_index >= (int)m_tracks.size()) m_index = 0;
    }

    void Music::PlayCurrent(double start_seconds, int dir) {
        if (!m_ok || m_tracks.empty()) return;
        if (m_index < 0 || m_index >= (int)m_tracks.size()) m_index = 0;

        MIX_StopTrack(m_track, 0);
        MIX_SetTrackAudio(m_track, nullptr);
        if (m_music) { MIX_DestroyAudio(m_music); m_music = nullptr; }
        // Decoded as it plays (predecode off), like SDL2's Mix_Music was.
        // A file that will not open is passed over, or the music would end there.
        MIX_Audio *mus = nullptr;
        for (size_t tries = 0; tries < m_tracks.size(); tries++) {
            if ((mus = MIX_LoadAudio(g_mixer, m_tracks[m_index].c_str(), false))) break;
            start_seconds = 0.0;
            const int n = (int)m_tracks.size();
            if (dir > 0 && m_index + 1 == n && m_repeat == RepeatOff && !m_shuffle) {
                m_index = 0; m_pos = 0.0; m_enabled = false;   // that was the end of the list
                return;
            }
            m_index = (m_index + dir + n) % n;
        }
        if (!mus) { m_pos = 0.0; return; }
        m_music = mus;
        MIX_SetTrackAudio(m_track, mus);

        // Once through; Update() moves on at the end.
        if (start_seconds < 0.5) start_seconds = 0.0;
        const SDL_PropertiesID opts = SDL_CreateProperties();
        SDL_SetNumberProperty(opts, MIX_PROP_PLAY_START_MILLISECOND_NUMBER,
                              (Sint64)(start_seconds * 1000.0));
        m_pos = MIX_PlayTrack(m_track, opts) ? start_seconds : 0.0;
        SDL_DestroyProperties(opts);
    }

    void Music::Update() {
        // While the resume worker loads/seeks, leave the mixer alone.
        if (m_loading.load(std::memory_order_acquire)) return;
        UpdateThemes();
        if (!m_ok || !m_enabled || m_tracks.empty()) return;

        if (MIX_TrackPlaying(m_track)) {
            const Sint64 ms = MIX_TrackFramesToMS(m_track, MIX_GetTrackPlaybackPosition(m_track));
            if (ms >= 0) m_pos = (double)ms / 1000.0;
        } else if (m_music && !MIX_TrackPaused(m_track)) {
            // Track finished.
            if (m_repeat == RepeatOne) {
                PlayCurrent(0.0);
            } else if (m_repeat == RepeatOff && !m_shuffle &&
                       m_index + 1 >= (int)m_tracks.size()) {
                m_index = 0;                    // end of the list: stop, ready
                m_pos = 0.0;                    // to start again from the top
                m_enabled = false;
                MIX_SetTrackAudio(m_track, nullptr);
                MIX_DestroyAudio(m_music);
                m_music = nullptr;
                SaveState();
            } else {
                Next();
            }
        }
    }

    void Music::SetEnabled(bool on) {
        if (m_loading.load(std::memory_order_acquire)) return;   // don't race the resume worker
        if (on == m_enabled) return;
        m_enabled = on;
        if (!m_ok) { SaveState(); return; }
        if (on) {
            if (m_music && MIX_TrackPaused(m_track)) MIX_ResumeTrack(m_track);
            else PlayCurrent(m_pos);
        } else {
            if (MIX_TrackPlaying(m_track)) MIX_PauseTrack(m_track);
        }
        SaveState();
    }

    void Music::ApplyVolume() {
        if (!m_ok) return;
        MIX_SetTrackGain(m_track, m_volume / 100.0f * m_duck);
        if (m_theme_track) MIX_SetTrackGain(m_theme_track, m_volume / 100.0f);
    }

    // ---------------------------------------------------------------- title themes

    namespace {
        constexpr const char *kThemeDir = "sdmc:/slaunch/music/titles";
        constexpr u64 kDwellMs   = 450;   // how long the cursor rests before a theme starts
        constexpr int kFadeInMs  = 700;
        constexpr int kFadeOutMs = 450;   // back to the playlist
        constexpr int kSwapOutMs = 250;   // one theme making way for another
        constexpr float kDuckSecs = 0.5f; // playlist fade, either way

        // Letters and digits only, lower case: "Need for Speed: Most Wanted"
        // and "need for speed most wanted.mp3" meet, and so does a title ID
        // written in either case.
        std::string NormKey(const std::string &s) {
            std::string k;
            for (unsigned char c : s) {
                if (c >= 'A' && c <= 'Z') k += (char)(c - 'A' + 'a');
                else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) k += (char)c;
            }
            return k;
        }

        u64 MsSince(u64 tick) {
            return (armGetSystemTick() - tick) * 1000 / armGetSystemTickFreq();
        }
    }

    void Music::ScanThemes() {
        m_themes.clear();
        DIR *d = opendir(kThemeDir);
        if (!d) return;
        struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (e->d_name[0] == '.' || !HasAudioExt(e->d_name)) continue;
            std::string stem = e->d_name;
            stem = stem.substr(0, stem.find_last_of('.'));
            m_themes.emplace_back(NormKey(stem), std::string(kThemeDir) + "/" + e->d_name);
        }
        closedir(d);
        std::sort(m_themes.begin(), m_themes.end());
    }

    std::string Music::ThemeFor(u64 app_id, const std::string &name) const {
        if (m_themes.empty()) return {};
        if (app_id) {
            char hex[17];
            snprintf(hex, sizeof(hex), "%016lx", (unsigned long)app_id);
            for (const auto &t : m_themes) if (t.first == hex) return t.second;
        }
        const std::string key = NormKey(name);
        if (key.empty()) return {};
        for (const auto &t : m_themes) if (t.first == key) return t.second;
        // No exact match: a file named after the start of the title ("Halo"
        // for "Halo: Combat Evolved"), the longest such name winning.
        const std::pair<std::string, std::string> *best = nullptr;
        for (const auto &t : m_themes)
            if (t.first.size() >= 4 && key.compare(0, t.first.size(), t.first) == 0 &&
                (!best || t.first.size() > best->first.size()))
                best = &t;
        return best ? best->second : std::string();
    }

    void Music::SetFocus(u64 app_id, const std::string &name) {
        if (app_id == m_focus_app && name == m_focus_name) return;
        m_focus_app  = app_id;
        m_focus_name = name;
        m_focus_path = (app_id || !name.empty()) ? ThemeFor(app_id, name) : std::string();
        m_focus_tick = armGetSystemTick();
    }

    void Music::ThemeTrampoline(void *self) {
        Music *m = static_cast<Music *>(self);
        m->m_theme_loaded = MIX_LoadAudio(g_mixer, m->m_theme_load_path.c_str(), false);
        m->m_theme_loading.store(false, std::memory_order_release);
    }

    void Music::StopTheme(int fade_ms) {
        if (!m_theme_audio || m_theme_stopping) return;
        m_theme_stopping = true;
        MIX_StopTrack(m_theme_track, MIX_TrackMSToFrames(m_theme_track, fade_ms));
    }

    void Music::ApplyDuck() {
        const u64 now = armGetSystemTick();
        const float dt = m_duck_tick ? (float)(now - m_duck_tick) / (float)armGetSystemTickFreq() : 0.0f;
        m_duck_tick = now;
        // Down while a theme plays, and also while one theme hands over to the
        // next: if the playlist is already (partly) faded out and the cursor
        // sits on another game with a theme, it stays out through the swap
        // instead of surfacing between the two themes.
        const bool down = (m_theme_audio && !m_theme_stopping) ||
                          (m_enabled && !m_focus_path.empty() && m_duck < 1.0f);
        const float before = m_duck;
        const float step = std::min(1.0f, dt / kDuckSecs);
        m_duck = down ? std::max(0.0f, m_duck - step) : std::min(1.0f, m_duck + step);

        if (down && m_duck <= 0.0f && MIX_TrackPlaying(m_track)) {
            MIX_PauseTrack(m_track);            // silent now: hold its place
            m_paused_for_theme = true;
        } else if (!down && m_paused_for_theme) {
            m_paused_for_theme = false;
            if (m_enabled && m_music && MIX_TrackPaused(m_track)) MIX_ResumeTrack(m_track);
        }
        if (m_duck != before) ApplyVolume();
    }

    void Music::UpdateThemes() {
        if (!m_ok || !m_theme_track) return;

        // A theme that has gone quiet (faded out, or a file that ended) is let go.
        if (m_theme_audio && !MIX_TrackPlaying(m_theme_track)) {
            MIX_SetTrackAudio(m_theme_track, nullptr);
            MIX_DestroyAudio(m_theme_audio);
            m_theme_audio = nullptr;
            m_theme_path.clear();
            m_theme_stopping = false;
        }

        // What should be playing: the focused game's theme once the cursor has
        // rested on it, kept while it stays there; nothing while music is off.
        std::string target;
        if (m_enabled && !m_focus_path.empty() &&
            (m_focus_path == m_theme_path || MsSince(m_focus_tick) >= kDwellMs))
            target = m_focus_path;

        // The loader finished: play what it opened if it is still wanted.
        if (m_theme_thread_running && !m_theme_loading.load(std::memory_order_acquire)) {
            threadWaitForExit(&m_theme_thread);
            threadClose(&m_theme_thread);
            m_theme_thread_running = false;
            MIX_Audio *a = m_theme_loaded;
            m_theme_loaded = nullptr;
            if (a && !m_theme_audio && m_theme_load_path == target) {
                MIX_SetTrackAudio(m_theme_track, a);
                const SDL_PropertiesID opts = SDL_CreateProperties();
                SDL_SetNumberProperty(opts, MIX_PROP_PLAY_LOOPS_NUMBER, -1);
                SDL_SetNumberProperty(opts, MIX_PROP_PLAY_FADE_IN_MILLISECONDS_NUMBER, kFadeInMs);
                if (MIX_PlayTrack(m_theme_track, opts)) {
                    m_theme_audio = a;
                    m_theme_path  = m_theme_load_path;
                    m_theme_stopping = false;
                } else {
                    MIX_SetTrackAudio(m_theme_track, nullptr);
                    MIX_DestroyAudio(a);
                    m_focus_path.clear();   // unplayable: let the playlist back in
                }
                SDL_DestroyProperties(opts);
            } else if (a) {
                MIX_DestroyAudio(a);
            } else if (m_theme_load_path == target) {
                m_focus_path.clear();       // file would not open: let the playlist back in
            }
        }

        if (target != m_theme_path) {
            if (m_theme_audio) {
                StopTheme(target.empty() ? kFadeOutMs : kSwapOutMs);
            } else if (!target.empty() && !m_theme_thread_running) {
                m_theme_load_path = target;
                m_theme_loaded = nullptr;
                m_theme_loading.store(true, std::memory_order_release);
                if (R_SUCCEEDED(threadCreate(&m_theme_thread, &Music::ThemeTrampoline, this,
                                             nullptr, 0x20000, 0x3B, -2))) {
                    threadStart(&m_theme_thread);
                    m_theme_thread_running = true;
                } else {
                    m_theme_loading.store(false, std::memory_order_release);
                    m_focus_path.clear();   // could not start a loader: leave this game silent
                }
            }
        }

        ApplyDuck();
    }

    void Music::SetVolume(int vol) {
        m_volume = std::min(100, std::max(0, vol));
        ApplyVolume();
        SaveState();
    }

    void Music::ToggleShuffle() { m_shuffle = !m_shuffle; SaveState(); }

    void Music::Next() {
        if (m_loading.load(std::memory_order_acquire)) return;
        if (m_tracks.empty()) return;
        if (m_shuffle && m_tracks.size() > 1) {
            int n = m_index;
            while (n == m_index) n = (int)(randomGet64() % m_tracks.size());
            m_index = n;
        } else {
            m_index = (m_index + 1) % (int)m_tracks.size();
        }
        if (m_enabled) PlayCurrent(0.0);
        SaveState();
    }

    void Music::Prev() {
        if (m_loading.load(std::memory_order_acquire)) return;
        if (m_tracks.empty()) return;
        // A few seconds in, "previous" means the start of this track - the
        // way every player's back button works.
        if (m_pos > 3.0 && m_music) { Seek(0.0); return; }
        m_index = (m_index + (int)m_tracks.size() - 1) % (int)m_tracks.size();
        if (m_enabled) PlayCurrent(0.0, -1);
        SaveState();
    }

    void Music::SelectTrack(int i) {
        if (m_loading.load(std::memory_order_acquire)) return;
        if (i < 0 || i >= (int)m_tracks.size()) return;
        m_index = i;
        if (m_enabled) PlayCurrent(0.0);
        SaveState();
    }

    std::string Music::TrackName(int i) const {
        if (i < 0 || i >= (int)m_tracks.size()) return "";
        return BaseName(m_tracks[i]);
    }

    std::string Music::CurrentName() const { return TrackName(m_index); }

    double Music::Duration(int i) {
        if (i < 0 || i >= (int)m_tracks.size()) return 0.0;
        if (m_dur.size() != m_tracks.size()) m_dur.assign(m_tracks.size(), -1.0);
        if (m_dur[i] >= 0.0) return m_dur[i];
        double d = 0.0;
        if (FILE *fp = fopen(m_tracks[i].c_str(), "rb")) {
            fseek(fp, 0, SEEK_END);
            const long size = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            const char *ext = strrchr(m_tracks[i].c_str(), '.');
            if (ext && !strcasecmp(ext, ".mp3"))       d = Mp3Seconds(fp, size);
            else if (ext && !strcasecmp(ext, ".flac")) d = FlacSeconds(fp);
            else if (ext && (!strcasecmp(ext, ".ogg") || !strcasecmp(ext, ".opus"))) d = OggSeconds(fp, size);
            else if (ext && !strcasecmp(ext, ".wav"))  d = WavSeconds(fp);
            fclose(fp);
        }
        m_dur[i] = (d > 0.0 && d < 24 * 3600.0) ? d : 0.0;
        return m_dur[i];
    }

    void Music::Seek(double seconds) {
        if (m_loading.load(std::memory_order_acquire) || !m_ok || !m_music) return;
        const double dur = Duration(m_index);
        if (seconds < 0.0) seconds = 0.0;
        if (dur > 0.0 && seconds > dur - 1.0) seconds = std::max(0.0, dur - 1.0);
        if (seconds < 0.5) seconds = 0.0;
        if (MIX_SetTrackPlaybackPosition(m_track, MIX_TrackMSToFrames(m_track, (Sint64)(seconds * 1000.0))))
            m_pos = seconds;
    }

    void Music::CycleRepeat() {
        m_repeat = (Repeat)((m_repeat + 1) % RepeatCount);
        SaveState();
    }

    std::vector<u8> Music::CoverArt(int i) const {
        std::vector<u8> out;
        if (i < 0 || i >= (int)m_tracks.size()) return out;
        const std::string &path = m_tracks[i];
        const std::string stem  = path.substr(0, path.find_last_of('.'));
        for (const char *ext : { ".jpg", ".png", ".jpeg" })
            if (ReadFile(stem + ext, out)) return out;

        FILE *fp = fopen(path.c_str(), "rb");
        if (!fp) return out;
        out = Id3Picture(fp);
        if (out.empty()) { fseek(fp, 0, SEEK_SET); out = FlacPicture(fp); }
        fclose(fp);
        return out;
    }

    void Music::LoadState() {
        FILE *fp = fopen(StatePath().c_str(), "r");
        if (!fp) return;
        std::string text;
        std::string want;
        while (cfg::ReadLine(fp, text)) {
            char *line = text.data();
            int v = 0; double d = 0;
            if (sscanf(line, "enabled=%d", &v) == 1)      m_enabled = (v != 0);
            else if (sscanf(line, "volume=%d", &v) == 1)  m_volume  = std::min(100, std::max(0, v));
            else if (sscanf(line, "shuffle=%d", &v) == 1) m_shuffle = (v != 0);
            else if (sscanf(line, "repeat=%d", &v) == 1)  m_repeat  = (Repeat)((unsigned)v % RepeatCount);
            else if (sscanf(line, "pos=%lf", &d) == 1)    m_pos     = (d > 0 ? d : 0);
            else if (strncmp(line, "track=", 6) == 0)     want = line + 6;
        }
        fclose(fp);
        if (!want.empty())
            for (int i = 0; i < (int)m_tracks.size(); i++)
                if (BaseName(m_tracks[i]) == want) { m_index = i; break; }
    }

    void Music::SaveState() {
        cfg::EnsureDir();
        cfg::Writer fp(StatePath());
        if (!fp) return;
        fprintf(fp, "enabled=%d\n", m_enabled ? 1 : 0);
        fprintf(fp, "volume=%d\n",  m_volume);
        fprintf(fp, "shuffle=%d\n", m_shuffle ? 1 : 0);
        fprintf(fp, "repeat=%d\n",  (int)m_repeat);
        fprintf(fp, "pos=%.2f\n",   m_pos);
        if (!m_tracks.empty() && m_index >= 0 && m_index < (int)m_tracks.size())
            fprintf(fp, "track=%s\n", BaseName(m_tracks[m_index]).c_str());
    }

} // namespace sl::menu::audio
