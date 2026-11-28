p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_setup.cpp'
s = open(p, encoding='utf-8', newline='').read()
crlf = '\r\n' in s
if crlf: s = s.replace('\r\n', '\n')
def rep(old, new):
    global s
    if old not in s: raise SystemExit('NOT FOUND: ' + old[:70])
    s = s.replace(old, new)

i = s.index('void PT4Setup::applyFlatNames')
j = s.index('PT4Setup::PT4Setup(')
s = s[:i] + '''void PT4Setup::applyFlatNames(bool flats) {
    pt4_build_note_names(flats);
}

''' + s[j:]
rep('if (!split || note < 1 || note > 36) return false;', 'if (!split || note < PT4_NOTE_C1 || note > PT4_NOTE_B3) return false;')
rep('int k = note - 1;\n    if (mapS[k] == 0)', 'int k = note - PT4_NOTE_C1;\n    if (mapS[k] == 0)')
rep('outNote = mapN[k] + 1;', 'outNote = mapN[k] + PT4_NOTE_C1;')
rep('pt4_note_names[tune[row][col] + 1], 3, false', 'pt4_note_names[tune[row][col] + PT4_NOTE_C1], 3, false')
rep('for (int n = 1; n <= 36; ++n) {\n                    std::string nm = pt4_note_names[n];', 'for (int n = PT4_NOTE_C1; n <= PT4_NOTE_B3; ++n) {\n                    std::string nm = pt4_note_names[n];')
rep('if (nm == u || nm2 == u2) { v = n - 1; break; }', 'if (nm == u || nm2 == u2) { v = n - PT4_NOTE_C1; break; }')
rep('pt4_note_names[tuneNote + 1]); return true;', 'pt4_note_names[tuneNote + PT4_NOTE_C1]); return true;')
s = s.replace('pt4_note_names[tune[r][1] + 1]', 'pt4_note_names[tune[r][1] + PT4_NOTE_C1]')
s = s.replace('pt4_note_names[tune[r][2] + 1]', 'pt4_note_names[tune[r][2] + PT4_NOTE_C1]')
rep('pt4_note_names[tuneNote + 1], m_gfx', 'pt4_note_names[tuneNote + PT4_NOTE_C1], m_gfx')
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', encoding='utf-8', newline='').write(s)
print('ok')
