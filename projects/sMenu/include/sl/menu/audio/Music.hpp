#pragma once
#include <switch.h>
#include <string>
#include <vector>
#include <atomic>

// Background music for the main menu. Tracks are loaded from sdmc:/slaunch/music
// (mp3/ogg/flac/opus/mod). The current track + play position are persisted so
// playback resumes where it left off after launching a game and returning - the
// menu applet is torn down on launch, so we save on Exit and restore on Init.
//
// Played through SDL3_mixer, which reports the real playback position.

struct MIX_Mixer;
struct MIX_Track;
struct MIX_Audio;

namespace sl::menu::audio {

    // The one mixer (made by Music::Init); null when audio never came up.
    // Sound effects and video sound play on it too.
    MIX_Mixer *Mixer();

    // The audio device the mixer plays through. A game must not start with
    // the menu still holding one: the console's audio service can abort
    // (fatal 2162-0002, issue #38). Suspend closes the device, and the audio
    // renderer session with it; Resume opens it again. Everything loaded stays
    // loaded, and tracks pick up where they were: nothing is mixed in between.
    // Both may be called before Music::Init has finished, from any thread.
    // Resume is false when there is a mixer but its device would not open.
    void SuspendOutput();
    bool ResumeOutput();

    class Music {
    public:
        bool Init();     // open the mixer, scan tracks, load saved state, resume
        void Exit();     // save state (incl. position), stop, close the mixer
        void Update();   // advance position + auto-advance to the next track at end

        void SetEnabled(bool on);
        bool Enabled() const { return m_enabled; }
        void SetVolume(int vol);         // 0..100
        int  Volume() const { return m_volume; }
        void ToggleShuffle();
        bool Shuffle() const { return m_shuffle; }
        // What happens when a track ends: go on to the next (All), play it
        // again (One), or go on and stop after the last one (Off).
        enum Repeat { RepeatAll = 0, RepeatOne, RepeatOff, RepeatCount };
        void   CycleRepeat();
        Repeat RepeatMode() const { return m_repeat; }

        double Position() const { return m_pos; }   // seconds into the current track
        // Length of track i in seconds, read from the file's own headers (so
        // the playlist needs no decoder per track) and cached. 0 when unknown.
        double Duration(int i);
        void   Seek(double seconds);                // within the current track

        void Next();
        void Prev();
        void SelectTrack(int i);         // pick by playlist index and play it

        int  TrackCount() const { return (int)m_tracks.size(); }
        int  TrackIndex() const { return m_index; }
        std::string TrackName(int i) const;   // display name (file base, no ext)
        std::string CurrentName() const;
        // Encoded cover image for track i (jpg/png bytes), empty if it has none:
        // a sidecar <track>.jpg/.png beside it, else a picture embedded in the
        // file's ID3v2 tag (mp3) or FLAC metadata.
        std::vector<u8> CoverArt(int i) const;

        void SaveState();
        // Re-list the music folder (files copied on or off over USB), keeping
        // the current track where it is. Playback is left alone.
        void Rescan();

        // Title themes: sdmc:/slaunch/music/titles holds one file per game,
        // named by its title ID (0100ABCD12345000.mp3) or by its name as the
        // menu shows it, or the first words of that ("Halo.mp3"; see ThemeName.hpp).
        // Called every frame with what the cursor rests on (app_id 0 and an
        // empty name for nothing). Once it has rested there a moment, that
        // game's theme fades in and loops while the playlist fades out and
        // pauses; leaving it fades the playlist back in where it stopped.
        void SetFocus(u64 app_id, const std::string &name);
        bool ThemePlaying() const { return m_theme_audio != nullptr; }

    private:
        void ScanTracks();
        void LoadState();
        void PlayCurrent(double start_seconds = 0.0, int dir = 1);   // dir: where to look past a broken file
        void ApplyVolume();

        // Loading + seeking an MP3 to resume position can take ~2s, so the initial
        // resume runs on a worker thread instead of blocking the menu-start path.
        // While it runs, m_loading is set and the main thread leaves the mixer alone.
        static void ResumeTrampoline(void *self);
        void StartResumeLoad(double start_seconds);

        Thread m_load_thread{};
        bool   m_load_running = false;
        std::atomic<bool> m_loading{false};
        double m_load_pos = 0.0;

        bool   m_ok       = false;   // the mixer is open
        bool   m_enabled  = true;
        bool   m_ended    = false;   // off because the list ran out: themes still play
        int    m_volume   = 55;      // 0..100
        bool   m_shuffle  = false;
        Repeat m_repeat   = RepeatAll;
        std::vector<std::string> m_tracks;   // full paths
        std::vector<double>      m_dur;      // Duration cache, -1 = not read yet
        int    m_index    = 0;
        double m_pos      = 0.0;     // seconds into the current track
        MIX_Track *m_track = nullptr;
        MIX_Audio *m_music = nullptr; // the current track, decoded as it plays

        // --- title themes ---
        void ScanThemes();
        std::string ThemeFor(u64 app_id, const std::string &name) const;
        void UpdateThemes();
        void DropTheme();
        static void ThemeTrampoline(void *self);

        std::vector<std::pair<std::string, std::string>> m_themes;   // key, path
        MIX_Track  *m_theme_track = nullptr;
        MIX_Audio  *m_theme_audio = nullptr;   // the theme playing now
        std::string m_theme_path;              // ...and its file
        float       m_theme_gain  = 0.0f;      // eased by UpdateThemes; let go of at 0
        u64         m_focus_app   = 0;         // what the cursor is on...
        std::string m_focus_name;
        std::string m_focus_path;              // ...and its theme ("" = none)
        u64         m_focus_tick  = 0;         // when the cursor got there
        // One load at a time, on a worker: opening a file must not stall a scroll.
        Thread      m_theme_thread{};
        bool        m_theme_thread_running = false;
        std::atomic<bool> m_theme_loading{false};
        std::string m_theme_load_path;         // what the worker is opening
        MIX_Audio  *m_theme_loaded = nullptr;  // what it opened (null: failed)
        // Playlist volume factor, 1 = full, eased towards 0 while a theme plays.
        float       m_duck        = 1.0f;
        u64         m_duck_tick   = 0;
        bool        m_paused_for_theme = false;
    };

} // namespace sl::menu::audio
