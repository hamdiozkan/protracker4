// Setup layout tables (set_GadPage1/2 and SV_* text positions).
// Coordinates are in the 640x121 setup screen. flag 1 = auto repeat.
#ifndef PT4_SETUPTABLES_H
#define PT4_SETUPTABLES_H
#include <stdint.h>

struct PT4SetupGad { uint16_t id; uint8_t rep; uint16_t x1, y1, x2, y2; };

static const PT4SetupGad pt4_setup_gads1[] = {
    { 0x01, 1, 0, 0, 107, 10 },
    { 0x02, 1, 0, 11, 83, 21 },
    { 0x03, 1, 0, 22, 83, 32 },
    { 0x04, 0, 84, 11, 107, 32 },
    { 0x05, 1, 0, 33, 107, 43 },
    { 0x06, 0, 108, 0, 193, 10 },
    { 0x07, 0, 194, 0, 204, 10 },
    { 0x08, 0, 205, 0, 215, 10 },
    { 0x09, 0, 108, 11, 193, 21 },
    { 0x0a, 0, 194, 11, 204, 21 },
    { 0x0b, 0, 205, 11, 215, 21 },
    { 0x0c, 1, 108, 22, 215, 32 },
    { 0x0e, 0, 206, 33, 215, 43 },
    { 0x0f, 0, 195, 33, 204, 43 },
    { 0x10, 0, 307, 33, 317, 43 },
    { 0x11, 0, 296, 33, 306, 43 },
    { 0x12, 1, 137, 88, 215, 98 },
    { 0x13, 1, 32, 99, 66, 109 },
    { 0x14, 1, 67, 99, 101, 109 },
    { 0x15, 1, 102, 99, 136, 109 },
    { 0x16, 1, 32, 110, 66, 120 },
    { 0x17, 1, 67, 110, 101, 120 },
    { 0x18, 1, 102, 110, 136, 120 },
    { 0x1a, 1, 264, 0, 317, 10 },
    { 0x1b, 0, 318, 11, 419, 54 },
    { 0x40, 1, 0, 77, 31, 87 },
    { 0x41, 1, 32, 77, 77, 87 },
    { 0x42, 1, 0, 88, 31, 98 },
    { 0x43, 1, 32, 88, 77, 98 },
    { 0x44, 1, 78, 88, 107, 98 },
    { 0x45, 1, 78, 77, 92, 87 },
    { 0x46, 1, 93, 77, 107, 87 },
    { 0x47, 0, 81, 47, 105, 71 },
    { 0x48, 0, 108, 44, 136, 98 },
    { 0x49, 0, 22, 46, 78, 51 },
    { 0x4a, 0, 22, 57, 78, 62 },
    { 0x4b, 0, 22, 68, 78, 73 },
    { 0x4c, 0, 137, 44, 215, 74 },
    { 0x50, 1, 216, 0, 263, 10 },
    { 0x51, 0, 216, 11, 317, 21 },
    { 0x52, 0, 216, 22, 295, 32 },
    { 0x53, 0, 296, 22, 306, 32 },
    { 0x54, 0, 307, 22, 317, 32 },
    { 0x63, 1, 624, 0, 639, 10 },
    { 0x76, 0, 296, 110, 306, 120 },
    { 0x86, 0, 307, 110, 317, 120 },
    { 0x88, 1, 137, 110, 215, 120 },
    { 0x89, 1, 137, 99, 215, 109 },
    { 0xa0, 1, 420, 0, 521, 10 },
    { 0xa1, 1, 522, 0, 623, 10 },
    { 0xb3, 1, 137, 77, 215, 87 },
    { 0x83, 1, 216, 55, 317, 65 },
    { 0x80, 1, 216, 66, 317, 76 },
    { 0x2b, 1, 216, 77, 317, 87 },
    { 0x64, 1, 216, 88, 317, 98 },
    { 0x65, 1, 216, 99, 317, 109 },
    { 0x2f, 1, 318, 66, 419, 76 },
    { 0x67, 1, 318, 77, 419, 87 },
    { 0x68, 1, 318, 88, 419, 98 },
    { 0x66, 1, 318, 99, 419, 109 },
    { 0xa2, 1, 420, 22, 639, 32 },
    { 0x87, 1, 420, 33, 507, 43 },
    { 0xb8, 0, 508, 33, 518, 43 },
    { 0xb9, 0, 519, 33, 529, 43 },
    { 0xb6, 1, 530, 33, 639, 43 },
    { 0xa3, 0, 618, 44, 628, 54 },
    { 0xa4, 0, 629, 44, 639, 54 },
    { 0x69, 1, 420, 55, 529, 65 },
    { 0x84, 1, 530, 55, 639, 65 },
    { 0xb4, 0, 508, 66, 518, 76 },
    { 0xb5, 0, 519, 66, 529, 76 },
    { 0xb7, 1, 530, 66, 639, 76 },
    { 0xa5, 1, 420, 77, 639, 87 },
    { 0xa6, 0, 618, 88, 628, 98 },
    { 0xa7, 0, 629, 88, 639, 98 },
    { 0xa8, 0, 618, 99, 628, 109 },
    { 0xa9, 0, 629, 99, 639, 109 },
};
static const int pt4_setup_gads1_n = 77;

static const PT4SetupGad pt4_setup_gads2[] = {
    { 0x01, 1, 0, 0, 107, 10 },
    { 0x63, 1, 624, 0, 639, 10 },
    { 0xa0, 1, 420, 0, 521, 10 },
    { 0xa1, 1, 522, 0, 623, 10 },
    { 0xaa, 1, 108, 11, 419, 21 },
    { 0xab, 1, 108, 22, 419, 32 },
    { 0xac, 0, 398, 33, 408, 43 },
    { 0xad, 0, 409, 33, 419, 43 },
    { 0xae, 0, 294, 44, 304, 54 },
    { 0xaf, 0, 305, 44, 315, 54 },
    { 0xb1, 0, 398, 44, 408, 54 },
    { 0xb2, 0, 409, 44, 419, 54 },
    { 0x6a, 1, 108, 55, 211, 65 },
    { 0x6b, 1, 212, 55, 315, 65 },
    { 0xb0, 1, 316, 55, 419, 65 },
    { 0x81, 1, 420, 22, 529, 32 },
    { 0x82, 1, 420, 33, 529, 43 },
    { 0x78, 1, 420, 44, 529, 54 },
    { 0x77, 1, 420, 55, 529, 65 },
    { 0x2e, 1, 420, 66, 529, 76 },
    { 0x6c, 1, 420, 77, 529, 87 },
    { 0x6d, 1, 420, 88, 529, 98 },
    { 0x8a, 1, 420, 99, 529, 109 },
    { 0x6e, 1, 530, 22, 639, 32 },
    { 0x6f, 1, 530, 33, 639, 43 },
    { 0x70, 1, 530, 44, 639, 54 },
    { 0x71, 1, 530, 55, 639, 65 },
    { 0x72, 1, 530, 66, 639, 76 },
    { 0x73, 1, 530, 77, 639, 87 },
    { 0x74, 1, 530, 88, 639, 98 },
    { 0x75, 1, 530, 99, 639, 109 },
    { 0x2c, 1, 420, 110, 529, 120 },
    { 0x2d, 1, 530, 110, 639, 120 },
};
static const int pt4_setup_gads2_n = 33;

struct PT4SetupPos { int x, y, n; };
static const PT4SetupPos pt4_sv_accidental = { 302, 80, 1 };
static const PT4SetupPos pt4_sv_ahi = { 48, 91, 7 };
static const PT4SetupPos pt4_sv_ahiflt = { 598, 69, 5 };
static const PT4SetupPos pt4_sv_ahimode = { 488, 80, 18 };
static const PT4SetupPos pt4_sv_autodir = { 608, 69, 3 };
static const PT4SetupPos pt4_sv_autoexit = { 608, 80, 3 };
static const PT4SetupPos pt4_sv_blankzero = { 392, 80, 3 };
static const PT4SetupPos pt4_sv_channels = { 472, 36, 4 };
static const PT4SetupPos pt4_sv_chip = { 48, 69, 7 };
static const PT4SetupPos pt4_sv_cpu = { 48, 25, 7 };
static const PT4SetupPos pt4_sv_cuttobuff = { 608, 102, 3 };
static const PT4SetupPos pt4_sv_design = { 384, 58, 3 };
static const PT4SetupPos pt4_sv_fast = { 48, 80, 7 };
static const PT4SetupPos pt4_sv_filter = { 480, 58, 3 };
static const PT4SetupPos pt4_sv_font = { 464, 102, 8 };
static const PT4SetupPos pt4_sv_fps = { 152, 47, 6 };
static const PT4SetupPos pt4_sv_fpu = { 48, 36, 7 };
static const PT4SetupPos pt4_sv_hint = { 112, 113, 38 };
static const PT4SetupPos pt4_sv_keyb = { 282, 69, 4 };
static const PT4SetupPos pt4_sv_kick = { 48, 47, 7 };
static const PT4SetupPos pt4_sv_laced = { 280, 58, 3 };
static const PT4SetupPos pt4_sv_loadloop = { 608, 58, 3 };
static const PT4SetupPos pt4_sv_midi = { 472, 69, 4 };
static const PT4SetupPos pt4_sv_mixer = { 56, 113, 6 };
static const PT4SetupPos pt4_sv_mixrate = { 488, 47, 16 };
static const PT4SetupPos pt4_sv_multicache = { 608, 91, 3 };
static const PT4SetupPos pt4_sv_nodate = { 486, 36, 4 };
static const PT4SetupPos pt4_sv_nomod = { 486, 25, 4 };
static const PT4SetupPos pt4_sv_nosamples = { 608, 36, 3 };
static const PT4SetupPos pt4_sv_notes = { 184, 80, 3 };
static const PT4SetupPos pt4_sv_now = { 424, 113, 26 };
static const PT4SetupPos pt4_sv_ntsc = { 176, 58, 3 };
static const PT4SetupPos pt4_sv_onload = { 600, 36, 4 };
static const PT4SetupPos pt4_sv_os = { 48, 58, 7 };
static const PT4SetupPos pt4_sv_output = { 488, 25, 16 };
static const PT4SetupPos pt4_sv_override = { 608, 25, 3 };
static const PT4SetupPos pt4_sv_pack = { 486, 47, 4 };
static const PT4SetupPos pt4_sv_pattern = { 282, 58, 4 };
static const PT4SetupPos pt4_sv_ppeff = { 478, 69, 6 };
static const PT4SetupPos pt4_sv_prtfield = { 536, 113, 12 };
static const PT4SetupPos pt4_sv_rows = { 360, 47, 4 };
static const PT4SetupPos pt4_sv_rtg = { 192, 14, 28 };
static const PT4SetupPos pt4_sv_rtgcard = { 48, 102, 7 };
static const PT4SetupPos pt4_sv_scale = { 192, 36, 25 };
static const PT4SetupPos pt4_sv_scopeval = { 336, 113, 8 };
static const PT4SetupPos pt4_sv_screenmode = { 192, 25, 28 };
static const PT4SetupPos pt4_sv_showdec = { 392, 91, 3 };
static const PT4SetupPos pt4_sv_showdirs = { 608, 47, 3 };
static const PT4SetupPos pt4_sv_softint = { 600, 58, 4 };
static const PT4SetupPos pt4_sv_split = { 288, 91, 3 };
static const PT4SetupPos pt4_sv_stat_gfx = { 112, 102, 38 };
static const PT4SetupPos pt4_sv_stat_mix = { 112, 91, 38 };
static const PT4SetupPos pt4_sv_stat_snd = { 112, 80, 38 };
static const PT4SetupPos pt4_sv_stereo = { 488, 102, 16 };
static const PT4SetupPos pt4_sv_transdel = { 288, 102, 3 };
static const PT4SetupPos pt4_sv_undyniff = { 496, 80, 3 };
static const PT4SetupPos pt4_sv_undynmod = { 496, 91, 3 };
static const PT4SetupPos pt4_sv_volume = { 488, 91, 16 };
static const PT4SetupPos pt4_sv_vumeter = { 382, 69, 4 };
static const PT4SetupPos pt4_sv_xpk = { 486, 58, 4 };
#endif
