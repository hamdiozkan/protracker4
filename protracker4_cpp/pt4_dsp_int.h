#ifndef PT4_DSP_INT_H
#define PT4_DSP_INT_H
#include "pt4_dsp.h"
// factories of the individual engines (internal)
PT4Proc* pt4_fx_create(int type, double sr);
PT4Proc* pt4_synth_create(int preset, double sr);
PT4Proc* pt4_sf2_create(const std::string& path, int bank, int preset, double sr);
std::string pt4_sf2_preset_name(const std::string& path, int bank, int preset);
#endif
