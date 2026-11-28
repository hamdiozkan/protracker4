import re
def patch(p, reps):
    s = open(p, encoding='utf-8', newline='').read()
    crlf = '\r\n' in s
    if crlf: s = s.replace('\r\n', '\n')
    for old, new in reps:
        if old not in s: raise SystemExit('NOT FOUND: ' + old[:80])
        s = s.replace(old, new, 1)
    if crlf: s = s.replace('\n', '\r\n')
    open(p, 'w', encoding='utf-8', newline='').write(s)

base = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\\'
patch(base + 'pt4_ui.cpp', [
('ext == ".xmod" || ext == ".xm" || ext == ".mid" || ext == ".midi" || ext.empty();',
 'ext == ".xmod" || ext == ".xm" || ext == ".s3m" || ext == ".it" || ext == ".mid" || ext == ".midi" || ext.empty();'),
('''    } else if (ext == ".mid" || ext == ".midi") {
        ok = pt4_load_midi(fullPath, m_tracker, m_generalSf2, err);''', '''    } else if (ext == ".s3m") {
        ok = pt4_load_s3m(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".it") {
        ok = pt4_load_it(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".mid" || ext == ".midi") {
        ok = pt4_load_midi(fullPath, m_tracker, m_generalSf2, err);'''),
('(ext == ".xm" ? "XM LOADED......" : (ext == ".xmod" ? "XMOD LOADED...." : "PLAY MODULE...."))',
 '(ext == ".xm" ? "XM LOADED......" : (ext == ".s3m" ? "S3M LOADED....." : (ext == ".it" ? "IT LOADED......." : (ext == ".xmod" ? "XMOD LOADED...." : "PLAY MODULE...."))))'),
('''    if (ext == ".mid" || ext == ".midi") {
        if (!pt4_save_midi(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }''', '''    if (ext == ".s3m") {
        if (!pt4_save_s3m(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED S3M: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".it") {
        if (!pt4_save_it(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED IT: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".mid" || ext == ".midi") {
        if (!pt4_save_midi(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }'''),
('''    setStatusMessage(baked > 0 ? ("SAVED MOD (" + std::to_string(baked) + " INST BAKED)") : ("SAVED " + fs::path(fullPath).filename().string()));''',
 '''    int folded = m_tracker.lastSaveFolded();
    std::string msg = baked > 0 ? ("SAVED MOD (" + std::to_string(baked) + " INST BAKED)") : ("SAVED " + fs::path(fullPath).filename().string());
    if (folded > 0) msg += " - " + std::to_string(folded) + " NOTES FOLDED TO C-1..B-3";
    setStatusMessage(msg);'''),
('if (type == 1 && ext != ".xmod" && ext != ".xm" && ext != ".mid" && ext != ".midi" && ext != ".mod") {',
 'if (type == 1 && ext != ".xmod" && ext != ".xm" && ext != ".s3m" && ext != ".it" && ext != ".mid" && ext != ".midi" && ext != ".mod") {'),
('''            "SAVE .XM (FASTTRACKER)",
            "SAVE .MID (MIDI FILE)",''', '''            "SAVE .XM (FASTTRACKER)",
            "SAVE .S3M (SCREAM TRACKER)",
            "SAVE .IT (IMPULSE TRACKER)",
            "SAVE .MID (MIDI FILE)",'''),
('''static const char* exts[5] = { ".mod", ".xmod", ".xm", ".mid", ".wav" };
            if (r < 0 || r >= 5) return;''', '''static const char* exts[7] = { ".mod", ".xmod", ".xm", ".s3m", ".it", ".mid", ".wav" };
            if (r < 0 || r >= 7) return;'''),
('case 1: path = (ext == ".xmod" || ext == ".xm" || ext == ".mid" || ext == ".midi") ? base : withExt(".mod"); break;',
 'case 1: path = (ext == ".xmod" || ext == ".xm" || ext == ".s3m" || ext == ".it" || ext == ".mid" || ext == ".midi") ? base : withExt(".mod"); break;'),
('"All Songs (*.mod;*.xmod;*.xm;*.mid)\\0*.mod;*.xmod;*.xm;*.mid;*.midi\\0ProTracker MOD (*.mod)\\0*.mod\\0Extended XMOD (*.xmod)\\0*.xmod\\0FastTracker XM (*.xm)\\0*.xm\\0',
 '"All Songs (*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid)\\0*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid;*.midi\\0ProTracker MOD (*.mod)\\0*.mod\\0Extended XMOD (*.xmod)\\0*.xmod\\0FastTracker XM (*.xm)\\0*.xm\\0Scream Tracker S3M (*.s3m)\\0*.s3m\\0Impulse Tracker IT (*.it)\\0*.it\\0'),
('(C-0 .. B-7 are split into pitch bands, see pt4_load_xm) and of synth', '(C-0 .. B-7 of an XM song, notes 13..108 of the cell scale) and of synth'),
])
patch(base + 'main.cpp', [
('''                        else if (le == ".xmod") lok = pt4_load_xmod(lp, app.tracker, lerr);''',
 '''                        else if (le == ".xmod") lok = pt4_load_xmod(lp, app.tracker, lerr);
                        else if (le == ".s3m") lok = pt4_load_s3m(lp, app.tracker, lerr);
                        else if (le == ".it") lok = pt4_load_it(lp, app.tracker, lerr);'''),
])
print('ok')
