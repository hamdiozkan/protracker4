#ifndef PT4_PLUGHOST_H
#define PT4_PLUGHOST_H

// Plugin back end of the Windows edition, taken from FastTracker 3 (ft3-reborn src/core/Plugin.cpp):
//  * VST2 64-bit: loaded in process
//  * VST2 32-bit: hosted by pt4-pluginserver32.exe (audio / MIDI over shared memory, pt4_plugbridge.h)
//  * VST3: own minimal COM ABI (no SDK needed)
//  * scanning: every file is tried in a throw-away child process ("--pt4scan"), so a plugin that
//    crashes while loading cannot take the program down.


#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace pt4ph {

struct NoteEv {
    int offset = 0;
    int midi = 0;
    bool on = true;
    float vel = 0.8f;
    int track = -1;
    uint8_t raw[3] = {0, 0, 0}; // raw[0] != 0: a CC / pitch bend message instead of a note
    bool isRaw() const { return raw[0] != 0; }
};

struct Instance {
    virtual ~Instance() = default;
    virtual int paramCount() const = 0;
    virtual std::string paramName(int) const = 0;
    virtual float getParam(int) const = 0;
    virtual void setParam(int, float) = 0;
    virtual void note(const NoteEv&) = 0;
    virtual void process(const float* inL, const float* inR, float* outL, float* outR, int n, int rate) = 0;
    virtual std::vector<uint8_t> chunk() const = 0;
    virtual void setChunk(const uint8_t*, int) = 0;
    virtual int programCount() const { return 0; }
    virtual int program() const { return 0; }
    virtual std::string programName(int) const { return {}; }
    virtual void setProgram(int) {}
    // name of the preset loaded right now, as the plugin reports it (also one picked in the
    // plugin window); "" = unknown. Use presetNameOf() for the name to show.
    virtual std::string currentProgramName() const { return programCount() > 0 ? programName(program()) : std::string(); }
    virtual std::string openEditor() { return "this plugin has no window"; }
    virtual void closeEditor() {}
    virtual void idleEditor() {}
    virtual void editorResized(int, int) {}
    virtual void* editorWindow() const { return nullptr; }
    // PT4 state saving (bank + program chunk of VST2; the other kinds have one state blob)
    virtual bool usesChunks() const { return true; }
    virtual bool hasEditor() const { return true; }
    virtual std::vector<uint8_t> bankChunk() const { return chunk(); }
    virtual std::vector<uint8_t> programChunk() const { return {}; }
    virtual void setBankChunk(const uint8_t* d, int n) { setChunk(d, n); }
    virtual void setProgramChunk(const uint8_t*, int) {}
    std::vector<NoteEv> notes;
    int rate = 0;
};

struct ScanItem {
    std::string path;   // .dll, or the .vst3 file / bundle folder
    std::string name;
    int kind = 0;       // 1 VST2, 2 VST3
    bool synth = false;
    uint8_t cid[16]{};  // VST3 class id
};

// sample rate and tempo reported to plugins (VstTimeInfo / ProcessContext)
void setHostTiming(double rate, int tempo);
// owner of the editor windows (stay above the main window) and "editor closed by the user"
void setEditorOwner(void* hwnd);
void setEditorClosedCallback(void (*fn)());

// kind 1: VST2 (a 32-bit dll goes to the plugin server), kind 2: VST3 (cid = class id)
std::unique_ptr<Instance> open(int kind, const std::string& path, const uint8_t* cid, std::string& err);

// scans one file in a child process; found plugins are appended to out, the log gets one line.
// Returns a short result for the progress list ("" = nothing found is reported as "not a plugin").
std::string scanFileIsolated(const std::string& file, int kind, std::ofstream& log, std::vector<ScanItem>& out);
// "ProTracker41_Native.exe --pt4scan <kind> <file> <outfile>": run before anything else in main.
// Returns -1 when the command line is not a scan request.
int scanChild();

// the preset name to show for an instrument (as FT3's PluginHost::currentPresetName): the plugin's
// own report, else (Roland Cloud: one program, no name) the tone name found in its saved state.
// UI thread only; call it about twice a second.
std::string presetNameOf(Instance& p);
void forgetPresetState(const Instance* p); // call before an instance is destroyed (UI thread)

const char* vst3Folder(); // C:\Program Files\Common Files\VST3
bool isPe32File(const std::string& path);
std::string hexCid(const uint8_t* c);
void parseCid(const std::string& s, uint8_t* c);

} // namespace pt4ph

#endif
