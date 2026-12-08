#ifndef PT4_VST_H
#define PT4_VST_H

// VST 2.x host for the Windows port.
//  * VSTi: a sample slot can be assigned to an instrument plugin. The tracker notes played with that
//    sample number become MIDI notes (note = 47 + note index, velocity from the channel volume,
//    pitch bend from slides/vibrato, note off on volume 0 / the next note of the channel).
//  * VST FX: every track can have an effect plugin. The voice of the track is taken out of the
//    replayer mix (libpt4 "tap"), processed by the plugin, and added back to the master. A VSTi that
//    is played on a track with an effect goes through that effect as well.
// Only the plain VST2 ABI is used (declared in this file); plugins are loaded with LoadLibrary.

#ifdef PT4_ANDROID
typedef void* HWND;
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <stdint.h>
#include <mutex>
#include <string>
#include <vector>
#include "libpt4/include/pt4.h"
#include "pt4_tracker.h"

struct PT4VstInfo {
    std::string path;   // full path of the dll
    std::string name;   // display name
    bool synth = false; // instrument (true) or effect
};

class PT4Vst {
public:
    static PT4Vst& get();

    // ---- configuration (UI thread) ----
    void setFolder(const std::string& folder) { m_folder = folder; m_scanned = false; }
    const std::string& folder() const { return m_folder; }
    // scans the folder (recursive); the result is cached in pt4_vstcache.txt
    void scan(bool force = false);
    const std::vector<PT4VstInfo>& plugins() const { return m_plugins; }
    // reason why files of the folder were skipped (also written to pt4_vst_log.txt)
    const std::string& scanLog() const { return m_scanLog; }
    const std::string& scanSummary() const { return m_scanSummary; }

    void setInstrument(int sample, const std::string& path);   // "" = none
    void setTrackFx(int track, const std::string& path);
    std::string instrument(int sample) const { return (sample >= 0 && sample < 64) ? m_instPath[sample] : std::string(); }
    std::string trackFx(int track) const { return (track >= 0 && track < 32) ? m_fxPath[track] : std::string(); }
    bool hasAssignments() const;

    // parameters of built-in (internal) synths / SoundFonts / effects ("synth:", "sf2:", "fx:" paths)
    struct PT4ProcParam { std::string name, text; float value = 0.f; };
    bool procParams(bool fx, int idx, std::vector<PT4ProcParam>& out);   // idx: sample (fx=false) or track
    void setProcParam(bool fx, int idx, int param, float v);              // 0..1

    // (re)creates the plugin instances that the song needs. Call after assignments or notes changed.
    void prepare(const PT4Tracker& tr);
    uint64_t usageHash(const PT4Tracker& tr) const; // cheap hash of "which (sample, track) pairs are used"

    // plugin editor windows
    bool openInstrumentEditor(int sample, HWND owner);
    bool openFxEditor(int track, HWND owner);
    void closeAllEditors();
    std::string lastError() const { return m_error; }

    // sidecar <module>.pt4vst
    bool save(const std::string& modulePath);
    bool load(const std::string& modulePath);
    void clearAll();

    // state accessors (for self-contained .xmod format)
    void refreshAllStates();
    const std::vector<uint8_t>& instrumentState(int s) const;
    const std::vector<uint8_t>& trackFxState(int t) const;
    void setInstrumentWithState(int s, const std::string& path, const std::vector<uint8_t>& st);
    void setTrackFxWithState(int t, const std::string& path, const std::vector<uint8_t>& st);

    // live-swap the SoundFont file for all slots using oldFile (or all sf2: slots if oldFile is empty)
    int replaceSf2File(const std::string& oldFile, const std::string& newFile, const PT4Tracker& tr);

    // offline render of a single note from an assigned sample slot (for baking SF2/Synth/VSTi into MOD/XM PCM)
    bool renderSampleSlot(int sample, int midiNote, float seconds, std::vector<float>& outMono, unsigned rate = 48000);

    // ---- audio thread ----
    bool active() const { return m_active; }
    // replaces pt4_render_s16 while plugins are in use
    size_t render(pt4_song* song, int16_t* out, size_t frames, unsigned rate);
    void allNotesOff() { m_panic = true; }
    // per-channel scope/VU of plugin-driven channels (call from the audio thread right after render())
    // returns false when the channel has no plugin instrument; dst gets the last 512 samples (mono)
    bool trackScope(int track, int16_t* dst, float* level) const {
        if (track < 0 || track >= 32 || !(m_scopeAny & (1u << track))) return false;
        for (int i = 0; i < 512; ++i) dst[i] = m_scopeBuf[track][i];
        if (level) *level = m_scopeLevel[track];
        return true;
    }

    // ---- live play (PC keyboard / piano), works while the song is stopped ----
    // Every sample slot with a VSTi gets its own "live" instance (loaded in the background).
    void ensureLive(int sample);                                  // start loading if needed
    bool liveNote(int sample, int midiNote, int velocity, bool on); // false: instance not ready yet
    void liveAllOff();
    void renderLive(int16_t* out, size_t frames, unsigned rate);  // audio thread: adds into out
    bool takeEditorClosed() { bool b = m_editorClosed; m_editorClosed = false; return b; }
    void noteEditorClosed() { m_editorClosed = true; }

    struct Plugin;
private:
    PT4Vst();
    ~PT4Vst();
    Plugin* loadPlugin(const std::string& path, bool forScan = false);
    void destroy(Plugin* p);
    void updateActive();
    void captureState(Plugin* p, std::vector<uint8_t>& out);
    void applyState(Plugin* p, const std::vector<uint8_t>& st);

    struct ChanState { Plugin* inst = nullptr; int note = 0, period = 0, vol = 0, bend = 8192; };
    static void evCb(void* user, const pt4_event* ev);
    void onEvent(const pt4_event* ev);
    void queue(Plugin* p, unsigned frame, uint8_t st, uint8_t d1, uint8_t d2);
    Plugin* findInst(int sample, int track);
    void process(Plugin* p, const float* inL, const float* inR, float* outL, float* outR, size_t n, bool synth);

    std::mutex m_mx;
    std::string m_folder;
    std::string m_error;
    std::string m_scanLog, m_scanSummary;
    bool m_scanned = false;
    std::vector<PT4VstInfo> m_plugins;
    std::string m_instPath[64];
    std::string m_fxPath[32];
    std::vector<uint8_t> m_instState[64];
    std::vector<uint8_t> m_fxState[32];
    int m_instProgram[64] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<Plugin*> m_insts;      // VSTi instances (sample, track)
    Plugin* m_fxInst[32] = {};
    ChanState m_cs[32];
    Plugin* m_live[64] = {};
    bool m_liveBusy[64] = {};
    std::string m_liveFail[64];      // path that could not be loaded (no endless retries)
    volatile bool m_liveAny = false;
    volatile bool m_editorClosed = false;
    volatile bool m_active = false;
    volatile bool m_panic = false;
    int16_t m_scopeBuf[32][512] = {};
    float m_scopeLevel[32] = {};
    uint32_t m_scopeAny = 0;
    int m_tempo = 125;
};

#endif
