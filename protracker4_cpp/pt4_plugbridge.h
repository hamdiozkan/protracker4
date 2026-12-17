#pragma once
// (taken from FastTracker 3 src/core/PluginBridge.h)
// Shared-memory protocol between ProTracker41_Native.exe (64-bit host) and pt4-pluginserver32.exe
// (32-bit helper that loads 32-bit VST2 plugins). Both sides include this header,
// so every field uses fixed-size types and the layout is identical in 32 and 64 bit.

#include <cstdint>

namespace pt4bridge {

constexpr int kMaxFrames = 2048;
constexpr int kMaxNotes = 256; // notes and raw MIDI messages per block
constexpr int kChunkMax = 4 * 1024 * 1024;
constexpr int kProtocolVersion = 3;

enum Cmd : int32_t {
    kNone = 0,
    kProcess = 1,
    kSetParam = 2,
    kGetParam = 3,
    kParamName = 4,
    kSetProgram = 5,
    kProgramName = 6,
    kGetChunk = 7,
    kSetChunk = 8,
    kOpenEditor = 9,
    kCloseEditor = 10,
    kQuit = 11,
};

struct Note {
    int32_t offset;
    int32_t midi; // on == 2: raw MIDI message, status | data1 << 8 | data2 << 16
    int32_t on;   // 1 note on, 0 note off, 2 raw message (CC, pitch bend)
    float vel;
};

struct Block {
    int32_t cmd;
    int32_t result;
    // host increments seq for every request; the server copies it into ackSeq when done,
    // so a late answer to a timed-out request can never be mistaken for the next one.
    int32_t seq;
    int32_t ackSeq;
    // kOpenEditor: the editor's top-level HWND (HWNDs are 32-bit values, valid in both processes)
    uint32_t editorHwnd;
    int32_t reserved0;
    int32_t a;
    int32_t b;
    float f;
    int32_t rate;
    int32_t frames;
    int32_t nNotes;
    // filled by the server once the plugin is loaded
    int32_t numParams;
    int32_t numPrograms;
    int32_t numInputs;
    int32_t numOutputs;
    int32_t curProgram;
    int32_t hasEditor;
    int32_t isSynth;
    int32_t chunkSize;
    char text[128];
    Note notes[kMaxNotes];
    float in[2][kMaxFrames];
    float out[2][kMaxFrames];
    uint8_t chunk[kChunkMax];
};

} // namespace pt4bridge
