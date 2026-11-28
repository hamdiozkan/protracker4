import sys, os
base = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp'
files = ['libpt4/src/replay.c','libpt4/src/voice.c','libpt4/src/api.c','libpt4/src/load.c','libpt4/src/pt4_internal.h','libpt4/include/pt4.h',
         'pt4_tracker.cpp','pt4_types.cpp','pt4_types.h','pt4_formats.cpp','pt4_ui.cpp','pt4_ui.h','pt4_optpages.cpp','pt4_setup.cpp','pt4_tracker.h','pt4_vst.cpp','pt4_sampleops.cpp','pt4_formats.h','main.cpp','CMakeLists.txt']
for f in files:
    b = open(os.path.join(base, f), 'rb').read()
    crlf = b.count(b'\r\n'); lf = b.count(b'\n') - crlf
    print(f, 'CRLF=%d LF=%d' % (crlf, lf), 'BOM' if b[:3] == b'\xef\xbb\xbf' else '')
