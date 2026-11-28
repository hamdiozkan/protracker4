#ifndef PT4_SAMPLEOPS_H
#define PT4_SAMPLEOPS_H

// Platform neutral sample processing used by the option pages (sample editor, chord editor,
// filter editor, MOD2SAMPLE). Ported from protracker4-main/src/ui/smpops.asm and filter41.asm.
#include <stdint.h>
#include <stddef.h>
#include <vector>

namespace PT4Ops {

typedef std::vector<int8_t> Pcm;

// Context for the page 2 operations. The selection (sampler range) limits the operation, if set.
struct Ctx {
    Pcm* pcm = nullptr;
    bool hasSel = false;
    uint32_t selA = 0, selB = 0; // [selA, selB) in bytes
    bool clip = true;            // CLIP (true) or HALF (false)
    int pos = 0;                 // POS value (bytes)
    int mod = 0;                 // MOD value (read pointer modulation, -99..99)
    void range(size_t& a, size_t& b) const;
};

// page 2 (EDIT OPTIONS / SAMPLE EDITOR)
void mix(Ctx& c);               // MIX     sample + sample delayed by POS
void echo(Ctx& c);              // right click on MIX / ECHO button (feedback echo, in place)
void boost(Ctx& c);             // BOOST   treble boost
void filter(Ctx& c);            // FILTER  2 point average
void xfade(Ctx& c);             // X-FADE  symmetrise (end meets start)
void backwards(Ctx& c);         // BACKWD
void volume(Ctx& c, int percent);          // VOL
void cutBegin(Pcm& pcm, int bytes);        // CUTBEG
void fade(Ctx& c, bool up);                // FU / FD
bool upsample(Pcm& pcm);        // UPSAMP: half the length (average pairs)
bool downsample(Pcm& pcm);      // DNSAMP: double the length (interpolate)

// page 3 (CHORD EDITOR)
// notes: note indices 1..36 (C-1..B-3). Returns false if there is nothing to do.
bool makeChord(const Pcm& src, uint32_t loopStart, uint32_t loopLen, const int* notes, int count,
               bool adjust, Pcm& out);

// page 4 (FILTER EDITOR)
enum { PT4_FLT_TYPES = 10, PT4_FLT_CURVE_W = 270, PT4_FLT_CURVE_H = 31 };
struct FilterDef {
    const char* name;      // 16 chars
    const char* label[3];  // parameter labels, NULL = unused
    int minv[3];
    int maxv[3];
    bool curve;            // the curve applies to parameter 1
};
extern const FilterDef filterDefs[PT4_FLT_TYPES];
extern const char* const curveNames[5];
struct FilterParams {
    int type = 0;
    int value[3] = {110, 1, 0};
    int curveMode = 0; // 0 none, 1 freehand, 2 sinus, 3 max->min, 4 min->max
    uint8_t curve[PT4_FLT_CURVE_W]; // 0 = top (maximum) .. 30 = bottom (minimum)
    FilterParams();
    void clampAll();
    void buildCurve(int mode); // fills curve for the preset modes
};
// Runs the filter over [a,b) of pcm.
void runFilter(Pcm& pcm, size_t a, size_t b, const FilterParams& fp);

// page 6 (MOD2SAMPLE)
// Renders rows [startRow..endRow] of the (single pattern) module "mod" (M.K. bytes) at the pitch
// of "note" (1..36) and the given tempo. Mono, 8 bit. Returns false on error.
bool renderModule(const std::vector<uint8_t>& mod, int startRow, int endRow, int note, int tempo,
                  bool normalise, Pcm& out, int& rateOut);

// Period lookup for finetune 0 (shared with the chord maker)
int notePeriod(int note);

} // namespace PT4Ops

#endif
