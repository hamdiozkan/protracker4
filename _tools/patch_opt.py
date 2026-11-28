p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_optpages.cpp'
s = open(p, encoding='utf-8', newline='').read()
crlf = '\r\n' in s
if crlf: s = s.replace('\r\n', '\n')
def rep(old, new):
    global s
    if old not in s: raise SystemExit('NOT FOUND: ' + old[:70])
    s = s.replace(old, new)
rep('(n > 0 && n <= 36) ? pt4_note_names[n] : "---"', '(n > 0 && n <= 36) ? pt4_note_names[n + PT4_NOTE_C1 - 1] : "---"')
rep('(n >= 1 && n <= 36) ? pt4_note_names[n] : "---"', '(n >= 1 && n <= 36) ? pt4_note_names[n + PT4_NOTE_C1 - 1] : "---"')
rep('m_tr.serializeModule(bytes, true, m_m2Pattern, false);', 'm_tr.serializeModule(bytes, true, m_m2Pattern, false, true);')
rep(' d.noteOffset = 0;', '')
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', encoding='utf-8', newline='').write(s)
print('ok')
