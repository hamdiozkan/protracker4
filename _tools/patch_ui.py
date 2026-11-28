p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_ui.cpp'
s = open(p, encoding='utf-8', newline='').read()
crlf = '\r\n' in s
if crlf: s = s.replace('\r\n', '\n')
def rep(old, new):
    global s
    if old not in s: raise SystemExit('NOT FOUND: ' + old[:70])
    s = s.replace(old, new)

rep('''std::snprintf(buf, sizeof(buf), "%1dNO", std::clamp(m_tracker.getOctave(), 1, 7));''',
    '''std::snprintf(buf, sizeof(buf), "%dNO", std::clamp(m_tracker.getOctave(), PT4_NOTE_OCT_MIN, PT4_NOTE_OCT_MAX));''')
rep('''if (cell.note > 0 && cell.note <= 36) {
                    std::snprintf(notePart, sizeof(notePart), "%s", pt4_note_names[cell.note]);''',
    '''if (cell.note > 0 && cell.note <= PT4_NOTE_MAX) {
                    std::snprintf(notePart, sizeof(notePart), "%s", pt4_note_names[cell.note]);''')
rep('''uint16_t period = (cell.note > 0 && cell.note <= 36) ? pt4_note_to_period(cell.note, 0) : 0;
    o[0]''', '''uint16_t period = (cell.note > 0 && cell.note <= PT4_NOTE_MAX) ? pt4_note_to_period(pt4_note_fold(cell.note), 0) : 0;   // PTCF files hold classic notes
    o[0]''')
rep('''if (cell.sample > 31) { cell.sample = 0; ++fixes; }
                if (cell.note > 36) { cell.note = 0; ++fixes; }''', '''if (cell.sample >= PT4_MAX_SAMPLES) { cell.sample = 0; ++fixes; }
                if (cell.note > PT4_NOTE_MAX) { cell.note = 0; ++fixes; }''')
rep('''(cell.note > 0 && cell.note <= 36) ? pt4_note_names[cell.note] : "---"''', '''(cell.note > 0 && cell.note <= PT4_NOTE_MAX) ? pt4_note_names[cell.note] : "---"''')
rep('''m_tracker.setOctave(std::max(1, (k - 36) / 12 + 1));''', '''m_tracker.setOctave((k - 36 + 120) / 12 - 10 + 1);''')
rep('''if (c.note >= 1 && c.note <= 36) {
                note = c.note; smp = c.sample;''', '''if (c.note >= 1 && c.note <= PT4_NOTE_MAX) {
                note = c.note; smp = c.sample;''')
rep('''int k = note + m_tracker.getSample(smp).noteOffset - 1 + PT4_PIANO_C1;''', '''int k = note - PT4_NOTE_C1 + PT4_PIANO_C1;   // the piano covers the notes 13..108''')
rep('''    smp.noteOffset = 0;   // a freshly loaded sample has no XM pitch-band offset
''', '')
rep('''The key is the TRUE pitch (cell note + the sample's noteOffset).''', '''The key is the note of the cell (key k = note - 13).''')
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', encoding='utf-8', newline='').write(s)
print('ok')
