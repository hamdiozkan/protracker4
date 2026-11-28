#ifndef PT4_FORMATS_H
#define PT4_FORMATS_H

#include "pt4_tracker.h"
#include <string>

// Renders any SF2 / Synth / VSTi sample slots (1..31) that have empty PCM into 8-bit signed PCM
// pitched to ProTracker C-2 (8287.14 Hz = MIDI 60) so classic .MOD / .XM exports play standalone.
// Returns the number of slots baked.
int pt4_bake_instruments_for_mod(PT4Tracker& tr, bool forceAll = false);

// Standard MIDI File (.mid, Type 0 / Type 1) import and export.
// When generalSf2 is non-empty and valid, each MIDI program/drum kit is automatically assigned
// to sf2:<generalSf2>#<bank>#<program>; otherwise a matching built-in synth preset is assigned.
bool pt4_load_midi(const std::string& path, PT4Tracker& tr, const std::string& generalSf2, std::string& err);
bool pt4_save_midi(const std::string& path, const PT4Tracker& tr, std::string& err);

// FastTracker II Extended Module (.xm) import and export.
bool pt4_load_xm(const std::string& path, PT4Tracker& tr, std::string& err);
bool pt4_save_xm(const std::string& path, PT4Tracker& tr, std::string& err);

// Scream Tracker 3 (.s3m) and Impulse Tracker (.it) import and export (implemented in pt4_modformats.cpp).
// The IT export is samples-only; the import reads IT214/IT215 compressed samples, instruments (note -> sample map)
// and the volume column. Notes are mapped to the 1..120 cell scale with exact pitch.
bool pt4_load_s3m(const std::string& path, PT4Tracker& tr, std::string& err);
bool pt4_save_s3m(const std::string& path, PT4Tracker& tr, std::string& err);
bool pt4_load_it(const std::string& path, PT4Tracker& tr, std::string& err);
bool pt4_save_it(const std::string& path, PT4Tracker& tr, std::string& err);

// ProTracker 4.1 Extended Module (.xmod): self-contained MOD + 64 extended instruments
// (PCM + Synth/SF2/VSTi spec + binary state chunk) + 32 Track FX + Song Info.
bool pt4_load_xmod(const std::string& path, PT4Tracker& tr, std::string& err);
bool pt4_save_xmod(const std::string& path, const PT4Tracker& tr, std::string& err);

#endif
