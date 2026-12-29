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
        int    m_volume   = 55;      // 0..100
        bool   m_shuffle  = false;
        Repeat m_repeat   = RepeatAll;
        std::vector<std::string> m_tracks;   // full paths
        std::vector<double>      m_dur;      // Duration cache, -1 = not read yet
        int    m_index    = 0;
        double m_pos      = 0.0;     // seconds into the current track
        MIX_Track *m_track = nullptr;
        MIX_Audio *m_music = nullptr; // the current track, decoded as it plays
    };

} // namespace sl::menu::audio
