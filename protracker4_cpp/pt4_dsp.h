#ifndef PT4_DSP_H
#define PT4_DSP_H

// Built-in sound engines shared by the Windows and the Android port:
//  * "fx:N"                     classic effects (delay, echo, reverb, chorus ...) usable as track effect
//  * "synth:N"                  analog style subtractive synth ("Rebirth" like) with 200+ presets
//  * "sf2:<file>#<bank>#<prog>" SoundFont 2 player
// They are driven exactly like a VST plugin by the PT4Vst rack (MIDI in, audio out).

#include <stdint.h>
#include <string>
#include <vector>

struct PT4Proc {
    bool synth = false;       // instrument (true) or effect (false)
    double sr = 48000.0;
    virtual ~PT4Proc() {}
    virtual void midi(uint8_t status, uint8_t d1, uint8_t d2) { (void)status; (void)d1; (void)d2; }
    // effects: in -> out (dry + wet). instruments: out only. buffers never alias.
    virtual void process(const float* inL, const float* inR, float* outL, float* outR, int n) = 0;
    virtual int paramCount() const { return 0; }
    virtual const char* paramName(int) const { return ""; }
    virtual float getParam(int) const { return 0.f; }   // 0..1
    virtual void setParam(int, float) {}
    virtual std::string paramText(int i) const;
};

bool pt4_is_internal(const std::string& spec);                     // "fx:", "synth:" or "sf2:"
PT4Proc* pt4_proc_create(const std::string& spec, double sampleRate);
std::string pt4_proc_name(const std::string& spec);                // display name

int pt4_fx_count();
const char* pt4_fx_name(int index);

int pt4_synth_count();
const char* pt4_synth_name(int index);
const char* pt4_synth_category(int index);

struct PT4Sf2Preset { int bank = 0, preset = 0; std::string name; };
bool pt4_sf2_list(const std::string& path, std::vector<PT4Sf2Preset>& out);

#endif
