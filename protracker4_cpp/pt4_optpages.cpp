#include "pt4_optpages.h"
#include "pt4_opttables.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>

using namespace PT4Ops;

PT4OptPages::PT4OptPages(PT4Graphics& gfx, PT4Tracker& tracker, PT4OptHost host)
    : m_gfx(gfx), m_tr(tracker), m_host(host) {
    m_fp.clampAll();
}

// ------------------------------------------------------------------ helpers
const PT4OptBtn* PT4OptPages::table(int page, int& n) const {
    switch (page) {
    case 1: n = pt4_tbl_page1_n; return pt4_tbl_page1;
    case 2: n = pt4_tbl_page2_n; return pt4_tbl_page2;
    case 3: n = pt4_tbl_page3_n; return pt4_tbl_page3;
    case 4: n = pt4_tbl_page4_n; return pt4_tbl_page4;
    case 5: n = pt4_tbl_page5_n; return pt4_tbl_page5;
    case 6: n = pt4_tbl_page6_n; return pt4_tbl_page6;
    case 7: n = pt4_tbl_page7_n; return pt4_tbl_page7;
    case 8: n = pt4_tbl_page8_n; return pt4_tbl_page8;
    }
    n = 0; return nullptr;
}

int PT4OptPages::hit(int page, int x, int y, bool& rep) const {
    int n = 0; const PT4OptBtn* t = table(page, n);
    for (int i = 0; i < n; ++i)
        if (x >= t[i].x1 && x <= t[i].x2 && y >= t[i].y1 && y <= t[i].y2) { rep = t[i].rep != 0; return t[i].id; }
    rep = false; return 0;
}

int PT4OptPages::stepFor(int base, int count) { return base * (1 + count / 12); }

void PT4OptPages::txt(int x, int y, const std::string& s) { m_gfx.drawText(x, y, s, m_gfx.getPaletteColor(3)); }

void PT4OptPages::num(int x, int y, int v, int digits) {
    char b[24]; std::snprintf(b, sizeof(b), "%0*d", digits, v); txt(x, y, b);
}

static std::string padTo(const std::string& s, size_t n) { std::string r = s.substr(0, n); while (r.size() < n) r += ' '; return r; }

static void btnLabel(PT4Graphics& g, int x, int y, int w, const std::string& s) {
    g.fillRect(x, y, w, 6, g.getPaletteColor(2));
    g.drawTextBold(x, y, s.c_str());
}

void PT4OptPages::commit(int idx) {
    PT4Sample& s = m_tr.sampleAt(idx);
    if (s.pcmData.size() & 1) s.pcmData.push_back(0);
    if (s.pcmData.size() > 131070) s.pcmData.resize(131070);
    s.length = (uint32_t)s.pcmData.size();
    if (s.length < 2) { s.length = 0; s.pcmData.clear(); s.loopStart = 0; s.loopLength = 2; }
    else if (s.loopLength > 2) {
        if (s.loopStart >= s.length) { s.loopStart = 0; s.loopLength = 2; }
        else if (s.loopStart + s.loopLength > s.length) s.loopLength = s.length - s.loopStart;
    }
    if (m_host.sampleChanged) m_host.sampleChanged(idx);
}

void PT4OptPages::curSampleRange(PT4Sample& s, Ctx& c) {
    c.pcm = &s.pcmData;
    uint32_t a = 0, b = 0;
    c.hasSel = m_host.samplerSel && m_host.samplerSel(a, b) && b > a;
    c.selA = a; c.selB = b;
    c.clip = m_clip; c.pos = m_pos; c.mod = m_mod;
}

void PT4OptPages::clampFromTo() {
    m_from = std::max(1, std::min(31, m_from));
    m_to = std::max(1, std::min(31, m_to));
}

// ------------------------------------------------------------------ text entry
void PT4OptPages::startEdit(int id, int x, int y, size_t maxLen, bool numeric, const std::string& init) {
    m_edit.active = true; m_edit.page = m_page; m_edit.id = id; m_edit.text = init;
    m_edit.maxLen = maxLen; m_edit.numeric = numeric; m_edit.x = x; m_edit.y = y;
}

bool PT4OptPages::onChar(char ch) {
    if (!m_edit.active) return false;
    if ((unsigned char)ch < 32 || ch == 127) return true;
    if (m_edit.numeric) { if (!((ch >= '0' && ch <= '9') || (ch == '-' && m_edit.text.empty()))) return true; }
    if (m_edit.text.size() < m_edit.maxLen) m_edit.text += ch;
    return true;
}

bool PT4OptPages::onKey(int vk) {
    if (m_edit.active) {
        if (vk == 0x0D) { finishEdit(true); return true; }
        if (vk == 0x1B) { finishEdit(false); return true; }
        if (vk == 0x08) { if (!m_edit.text.empty()) m_edit.text.pop_back(); return true; }
        if (m_edit.page == 8 && (vk == 0x26 || vk == 0x28)) { // up / down between comment lines
            finishEdit(true);
            m_cmtLine = std::max(0, std::min(8, m_cmtLine + (vk == 0x28 ? 1 : -1)));
            startEdit(2 + m_cmtLine, 321, 58 + 6 * m_cmtLine, 40, false, m_tr.songInfo().comment[m_cmtLine]);
            return true;
        }
        return true;
    }
    if (m_page == 8 && vk == 0x1B) { m_page = 5; return true; }
    return false;
}

void PT4OptPages::finishEdit(bool commitIt) {
    if (!m_edit.active) return;
    m_edit.active = false;
    if (!commitIt) return;
    applyEdit(m_edit.page, m_edit.id, m_edit.text);
    if (m_edit.page == 8 && m_edit.id >= 2 && m_edit.id <= 10) {
        // Enter moves to the next line
        // (handled in onKey for Up/Down; plain Enter just closes the line)
    }
}

void PT4OptPages::applyEdit(int page, int id, const std::string& t) {
    int v = std::atoi(t.c_str());
    PT4SongInfo& info = m_tr.songInfo();
    if (page == 1) {
        if (id == 1) m_tr.setQuantizeStep(std::max(0, std::min(63, v)));
        else if (id == 8) m_tr.setMultiStep(v);
        else if (id == 4) m_tr.setMetronome(m_tr.metroInterval(), m_tr.metroChannel(), v);
        else if (id == 71) m_tr.setMetronome(v, m_tr.metroChannel(), m_tr.metroSample());
        else if (id == 72) m_tr.setMetronome(m_tr.metroInterval(), std::max(0, std::min(4, v)), m_tr.metroSample());
    } else if (page == 2) {
        if (id == 7) m_from = v; else if (id == 10) m_to = v;
        else if (id == 22) m_pos = std::max(0, std::min(65534, v)) & ~1;
        else if (id == 26) m_mod = std::max(-99, std::min(99, v));
        else if (id == 33) m_volPct = std::max(0, std::min(999, v));
        clampFromTo();
    } else if (page == 3) {
        if (id == 1) m_chFrom = std::max(1, std::min(31, v));
        else if (id == 4) m_chTo = std::max(1, std::min(31, v));
        else if (id == 7) m_chCount = std::max(1, std::min(7, v));
    } else if (page == 4) {
        int k = id == 11 ? 0 : (id == 15 ? 1 : 2);
        m_fp.value[k] = v; m_fp.clampAll();
    } else if (page == 5) {
        if (id == 2) m_tr.setSongName(t.substr(0, 20)), (void)0;
        else if (id == 3) info.author = t.substr(0, 26);
        else if (id == 4) m_version = t.substr(0, 3);
    } else if (page == 6) {
        if (id == 1) m_m2Pattern = std::max(0, std::min(99, v));
        else if (id == 2) m_m2Start = std::max(0, std::min(62, v));
        else if (id == 3) m_m2End = std::max(1, std::min(63, v));
        else if (id == 4) m_m2Sample = std::max(1, std::min(31, v));
        else if (id == 8) m_m2Tempo = std::max(32, std::min(255, v));
        if (m_m2End <= m_m2Start) m_m2End = std::min(63, m_m2Start + 1);
    } else if (page == 8) {
        if (id >= 2 && id <= 10) info.comment[id - 2] = t.substr(0, 40);
    }
}

// ------------------------------------------------------------------ mouse
bool PT4OptPages::mouseDown(int x, int y, bool right) {
    if (m_edit.active) finishEdit(true);
    bool rep = false;
    int id = hit(m_page, x, y, rep);
    if (!id) return false;
    bool again = dispatch(m_page, id, right, x, y);
    m_heldId = id; m_heldPage = m_page; m_heldRight = right; m_heldTicks = 0; m_heldRep = rep && again; m_repCount = 0;
    return true;
}

void PT4OptPages::mouseMove(int x, int y) {
    if (m_dragCurve && m_page == 4) {
        int cx = x - 365, cy = y - 56;
        if (cx < 0) cx = 0; if (cx >= PT4_FLT_CURVE_W) cx = PT4_FLT_CURVE_W - 1;
        cy = std::max(0, std::min(PT4_FLT_CURVE_H - 1, cy));
        m_fp.curve[cx] = (uint8_t)cy;
    }
}

void PT4OptPages::mouseUp() { m_heldId = 0; m_heldRep = false; m_dragCurve = false; }

void PT4OptPages::tick() {
    if (!m_heldId || !m_heldRep || m_page != m_heldPage) return;
    ++m_heldTicks;
    if (m_heldTicks > 10 && (m_heldTicks % 2) == 0) { ++m_repCount; dispatch(m_heldPage, m_heldId, m_heldRight, 0, 0); }
}

bool PT4OptPages::dispatch(int page, int id, bool right, int px, int py) {
    switch (page) {
    case 1: return page1(id, right, px);
    case 2: return page2(id, right);
    case 3: return page3(id, right);
    case 4: return page4(id, right, px, py);
    case 5: return page5(id, right);
    case 6: return page6(id, right);
    case 7: return page7(id, right);
    case 8: return page8(id, right, py);
    }
    return false;
}

// ---- page 1 -----------------------------------------------------------------
bool PT4OptPages::page1(int id, bool right, int px) {
    int q = m_tr.getQuantizeStep();
    switch (id) {
    case 1: startEdit(1, 432, 58, 2, true, std::to_string(q)); return false;
    case 2: m_tr.setQuantizeStep(std::min(63, q + 1)); return true;
    case 3: m_tr.setQuantizeStep(std::max(0, q - 1)); return true;
    case 4: startEdit(4, 432, 69, 2, true, std::to_string(m_tr.metroSample())); return false;
    case 5: m_tr.setMetronome(m_tr.metroInterval(), m_tr.metroChannel(), m_tr.metroSample() + 1); return true;
    case 6: m_tr.setMetronome(m_tr.metroInterval(), m_tr.metroChannel(), m_tr.metroSample() - 1); return true;
    case 7:
        if (px >= 452 || px == 0) startEdit(72, 456, 80, 2, true, std::to_string(m_tr.metroChannel()));
        else startEdit(71, 432, 80, 2, true, std::to_string(m_tr.metroInterval()));
        return false;
    case 8: startEdit(8, 432, 91, 2, true, std::to_string(m_tr.getMultiStep())); return false;
    case 17: m_tr.setMultiStep(m_tr.getMultiStep() + 1); return true;
    case 18: m_tr.setMultiStep(m_tr.getMultiStep() - 1); return true;
    case 9: recHold = !recHold; return false;
    case 10: if (m_host.togglePiano) m_host.togglePiano(); return false;
    case 11: sampleMulti = !sampleMulti; return false;
    case 12: recordSong = !recordSong; return false;
    case 13: playNoteMulti = !playNoteMulti; return false;
    case 14: m_tr.setEditDir(m_tr.getEditDir() == 1 ? 0 : 1); return false;
    case 15: m_tr.setInsertMode(!m_tr.getInsertMode()); return false;
    case 16: splitMode = !splitMode; return false;
    }
    return false;
}

// ---- page 2 -----------------------------------------------------------------
void PT4OptPages::applyPage2Op(int id, bool right) {
    int idx = m_tr.getSelectedSampleIndex();
    PT4Sample& s = m_tr.sampleAt(idx);
    Ctx c; curSampleRange(s, c);
    if (s.pcmData.empty() && id != 13) { setStatus("NO SAMPLE"); return; }
    if (m_host.stopAudio) m_host.stopAudio();
    switch (id) {
    case 13: // MIX (right click: mix FROM into TO)
        if (right) {
            PT4Sample& a = m_tr.sampleAt(m_from); PT4Sample& b = m_tr.sampleAt(m_to);
            if (a.pcmData.empty() || m_from == m_to) { setStatus("NOTHING TO MIX"); return; }
            if (b.pcmData.size() < a.pcmData.size()) b.pcmData.resize(a.pcmData.size(), 0);
            for (size_t i = 0; i < a.pcmData.size(); ++i) {
                int v = (int)b.pcmData[i] + a.pcmData[i];
                b.pcmData[i] = m_clip ? (int8_t)std::max(-128, std::min(127, v)) : (int8_t)(v >> 1);
            }
            commit(m_to); setStatus("MIXED FROM + TO");
        } else { mix(c); commit(idx); setStatus("MIXING DONE"); }
        break;
    case 14: boost(c); commit(idx); setStatus("BOOSTING DONE"); break;
    case 15: xfade(c); commit(idx); setStatus("X-FADE DONE"); break;
    case 17: echo(c); commit(idx); setStatus("ECHO DONE"); break;
    case 18: filter(c); commit(idx); setStatus("FILTERING DONE"); break;
    case 19: backwards(c); commit(idx); setStatus("BACKWARDS"); break;
    case 29: {
        int cut = m_pos;
        cutBegin(s.pcmData, cut);
        if (s.loopLength > 2) { s.loopStart = s.loopStart > (uint32_t)cut ? s.loopStart - cut : 0; }
        commit(idx); setStatus("CUT BEGINNING"); break; }
    case 30: fade(c, false); commit(idx); setStatus("FADE DOWN"); break;
    case 31: fade(c, true); commit(idx); setStatus("FADE UP"); break;
    case 32: volume(c, m_volPct); commit(idx); setStatus("VOLUME CHANGED"); break;
    }
}

bool PT4OptPages::page2(int id, bool right) {
    PT4Rect rc;
    switch (id) {
    case 1: // DELETE
        if (m_scope == 2) { m_tr.sampleUseDeleteSong(m_from); setStatus("SAMPLE USE DELETED (SONG)"); }
        else { rc = m_tr.scopeRect(m_scope == 0 ? PT4_SCOPE_TRACK : PT4_SCOPE_PATTERN); m_tr.sampleUseDelete(rc, m_from); setStatus("SAMPLE USE DELETED"); }
        return false;
    case 2: // EXCHGE
        if (m_scope == 2) { m_tr.sampleUseReplaceSong(m_from, m_to, true); m_tr.sampleSwapSlots(m_from, m_to); setStatus("SAMPLES EXCHANGED"); }
        else { rc = m_tr.scopeRect(m_scope == 0 ? PT4_SCOPE_TRACK : PT4_SCOPE_PATTERN); m_tr.sampleUseReplace(rc, m_from, m_to, true); setStatus("SAMPLE USE EXCHANGED"); }
        return false;
    case 5: // KILL
        if (m_host.confirm) {
            int f = m_from;
            m_host.confirm("KILL SAMPLE " + std::to_string(f) + " ?", [this, f](bool yes) {
                if (!yes) return;
                m_tr.sampleClear(f); if (m_host.sampleChanged) m_host.sampleChanged(f); setStatus("SAMPLE KILLED");
            });
        }
        return false;
    case 6: // COPY
        if (m_scope == 2) { m_tr.sampleCopySlot(m_from, m_to); if (m_host.sampleChanged) m_host.sampleChanged(m_to); setStatus("SAMPLE COPIED"); }
        else { rc = m_tr.scopeRect(m_scope == 0 ? PT4_SCOPE_TRACK : PT4_SCOPE_PATTERN); m_tr.sampleUseReplace(rc, m_from, m_to, false); setStatus("SAMPLE USE REPLACED"); }
        return false;
    case 7: m_from = m_tr.getSelectedSampleIndex(); clampFromTo(); return false;
    case 10: m_to = m_tr.getSelectedSampleIndex(); clampFromTo(); return false;
    case 8: ++m_from; clampFromTo(); return true;
    case 9: --m_from; clampFromTo(); return true;
    case 11: ++m_to; clampFromTo(); return true;
    case 12: --m_to; clampFromTo(); return true;
    case 22: startEdit(22, 584, 69, 5, true, std::to_string(m_pos)); return false;
    case 23: m_pos = std::min(65534, m_pos + stepFor(2, m_repCount) * 2) & ~1; return true;
    case 24: m_pos = std::max(0, m_pos - stepFor(2, m_repCount) * 2) & ~1; return true;
    case 26: startEdit(26, 584, 80, 3, true, std::to_string(m_mod)); return false;
    case 27: m_mod = std::min(99, m_mod + 1); return true;
    case 28: m_mod = std::max(-99, m_mod - 1); return true;
    case 33: startEdit(33, 584, 102, 3, true, std::to_string(m_volPct)); return false;
    case 34: m_volPct = std::min(999, m_volPct + stepFor(1, m_repCount)); return true;
    case 35: m_volPct = std::max(0, m_volPct - stepFor(1, m_repCount)); return true;
    case 36: m_clip = !m_clip; return false;
    case 37: m_scope = (m_scope + 1) % 3; return false;
    case 16: // UPSAMP
    case 20: { // DNSAMP
        int idx = m_tr.getSelectedSampleIndex();
        if (m_tr.sampleAt(idx).pcmData.empty()) { setStatus("NO SAMPLE"); return false; }
        if (!m_host.confirm) return false;
        bool up = id == 16;
        m_host.confirm(up ? "UPSAMPLE ?" : "DOWNSAMPLE ?", [this, up, idx](bool yes) {
            if (!yes) return;
            PT4Sample& s = m_tr.sampleAt(idx);
            if (m_host.stopAudio) m_host.stopAudio();
            bool ok = up ? upsample(s.pcmData) : downsample(s.pcmData);
            if (!ok) { setStatus("CAN'T RESAMPLE"); return; }
            if (up) { s.loopStart /= 2; s.loopLength = std::max<uint32_t>(2, s.loopLength / 2); }
            else { s.loopStart *= 2; s.loopLength *= 2; }
            commit(idx); setStatus(up ? "UPSAMPLED" : "DOWNSAMPLED");
        });
        return false; }
    case 3: case 4: case 21: case 25: return false; // labels
    default: break;
    }
    if (id == 13 || id == 14 || id == 15 || id == 17 || id == 18 || id == 19 || id == 29 || id == 30 || id == 31 || id == 32) {
        applyPage2Op(id, right);
        return false;
    }
    return false;
}

// ---- page 3 -----------------------------------------------------------------
void PT4OptPages::doMakeChord() {
    PT4Sample& src = m_tr.sampleAt(m_chFrom);
    if (src.pcmData.empty()) { setStatus("FROM SAMPLE IS EMPTY"); return; }
    if (m_chFrom == m_chTo) { setStatus("FROM = TO"); return; }
    int notes[7], n = 0;
    for (int i = 0; i < m_chCount && i < 7; ++i) if (m_chNotes[i] > 0) notes[n++] = m_chNotes[i];
    if (n < 1) { setStatus("NO NOTES"); return; }
    auto run = [this, notes, n]() mutable {
        PT4Sample& s = m_tr.sampleAt(m_chFrom);
        Pcm out;
        if (!makeChord(s.pcmData, s.loopStart, s.loopLength, notes, n, m_chAdjust, out)) { setStatus("CHORD FAILED"); return; }
        PT4Sample& d = m_tr.sampleAt(m_chTo);
        d.pcmData = out; d.finetune = s.finetune; d.volume = s.volume;
        d.loopStart = s.loopStart; d.loopLength = s.loopLength;
        std::memcpy(d.name, s.name, sizeof(d.name)); d.name[21] = 0;
        commit(m_chTo); setStatus("CHORD MADE");
    };
    if (!m_tr.sampleAt(m_chTo).pcmData.empty() && m_host.confirm) {
        int cnt = n; int nn[7]; std::memcpy(nn, notes, sizeof(notes));
        m_host.confirm("OVERWRITE THE SAMPLE ?", [this, cnt, nn](bool yes) mutable {
            if (!yes) return;
            PT4Sample& s = m_tr.sampleAt(m_chFrom);
            Pcm out;
            if (!makeChord(s.pcmData, s.loopStart, s.loopLength, nn, cnt, m_chAdjust, out)) { setStatus("CHORD FAILED"); return; }
            PT4Sample& d = m_tr.sampleAt(m_chTo);
            d.pcmData = out; d.finetune = s.finetune; d.volume = s.volume;
            d.loopStart = s.loopStart; d.loopLength = s.loopLength;
            std::memcpy(d.name, s.name, sizeof(d.name)); d.name[21] = 0;
            commit(m_chTo); setStatus("CHORD MADE");
        });
    } else run();
}

bool PT4OptPages::page3(int id, bool right) {
    switch (id) {
    case 1: m_chFrom = m_tr.getSelectedSampleIndex(); return false;
    case 2: m_chFrom = std::min(31, m_chFrom + 1); return false;
    case 3: m_chFrom = std::max(1, m_chFrom - 1); return false;
    case 4: m_chTo = m_tr.getSelectedSampleIndex(); return false;
    case 5: m_chTo = std::min(31, m_chTo + 1); return false;
    case 6: m_chTo = std::max(1, m_chTo - 1); return false;
    case 7: startEdit(7, 488, 69, 1, true, std::to_string(m_chCount)); return false;
    case 8: m_chCount = std::min(7, m_chCount + 1); return false;
    case 9: m_chCount = std::max(1, m_chCount - 1); return false;
    case 10: doMakeChord(); return false;
    case 11: m_chAdjust = !m_chAdjust; return false;
    default: break;
    }
    if (id >= 20 && id <= 26) {
        int i = id - 20;
        if (right) { m_chNotes[i] = std::max(0, m_chNotes[i] - 1); m_chordArmed = -1; }
        else { m_chordArmed = i; setStatus("PRESS A KEY FOR NOTE " + std::to_string(i + 1) + " (RIGHT CLICK = DOWN)"); if (m_chNotes[i] == 0) m_chNotes[i] = 13; }
    }
    return false;
}

void PT4OptPages::onNoteKey(int note) {
    if (m_page != 3 || m_chordArmed < 0) return;
    int oct = m_tr.getOctave();
    int n = std::max(1, std::min(36, (oct - 1) * 12 + note + 1));
    m_chNotes[m_chordArmed] = n;
    m_chordArmed = (m_chordArmed + 1) % 7;
}

// ---- page 4 -----------------------------------------------------------------
void PT4OptPages::doFilter(bool tryIt) {
    int idx = m_tr.getSelectedSampleIndex();
    PT4Sample& s = m_tr.sampleAt(idx);
    if (tryIt && m_tryActive) { // second TRY IT restores the sample
        PT4Sample& b = m_tr.sampleAt(m_tryIdx);
        b.pcmData = m_tryBackup; commit(m_tryIdx);
        m_tryActive = false; setStatus("FILTER UNDONE"); return;
    }
    if (!tryIt && m_tryActive) { m_tryActive = false; setStatus("FILTER KEPT"); return; }
    if (s.pcmData.empty()) { setStatus("NO SAMPLE"); return; }
    if (m_host.stopAudio) m_host.stopAudio();
    uint32_t a = 0, b = 0; size_t from = 0, to = s.pcmData.size();
    if (m_host.samplerSel && m_host.samplerSel(a, b) && b > a) { from = a; to = std::min<size_t>(b, s.pcmData.size()); }
    if (tryIt) { m_tryBackup = s.pcmData; m_tryIdx = idx; m_tryActive = true; }
    if (m_fp.curveMode == 2 || m_fp.curveMode == 3 || m_fp.curveMode == 4) m_fp.buildCurve(m_fp.curveMode);
    runFilter(s.pcmData, from, to, m_fp);
    commit(idx);
    setStatus(tryIt ? "TRY IT: PRESS AGAIN TO UNDO" : "FILTER APPLIED");
}

bool PT4OptPages::page4(int id, bool right, int px, int py) {
    const FilterDef& d = filterDefs[m_fp.type];
    auto step = [&](int k, int dir) {
        int base = right ? 1 : 10;
        m_fp.value[k] += dir * base; m_fp.clampAll();
    };
    switch (id) {
    case 1:
        if (d.curve) {
            m_fp.curveMode = 1; m_dragCurve = true; mouseMove(px, py);
        }
        return false;
    case 2: m_fp.type = (m_fp.type + (right ? PT4_FLT_TYPES - 1 : 1)) % PT4_FLT_TYPES; m_fp.clampAll(); return false;
    case 3:
        if (d.curve) {
            int m = (m_fp.curveMode + (right ? 4 : 1)) % 5;
            m_fp.curveMode = m; if (m >= 2) m_fp.buildCurve(m);
            if (m == 1 || m == 0) { /* keeps drawn curve */ }
        }
        return false;
    case 4: doFilter(false); return false;
    case 5: doFilter(true); return false;
    case 11: if (d.label[0]) startEdit(11, 427, 102, 5, true, std::to_string(m_fp.value[0])); return false;
    case 12: if (d.label[0]) step(0, 1); return true;
    case 13: if (d.label[0]) step(0, -1); return true;
    case 15: if (d.label[1]) startEdit(15, 427, 113, 5, true, std::to_string(m_fp.value[1])); return false;
    case 16: if (d.label[1]) step(1, 1); return true;
    case 17: if (d.label[1]) step(1, -1); return true;
    case 19: if (d.label[2]) startEdit(19, 567, 102, 5, true, std::to_string(m_fp.value[2])); return false;
    case 20: if (d.label[2]) step(2, 1); return true;
    case 21: if (d.label[2]) step(2, -1); return true;
    }
    return false;
}

// ---- page 5 -----------------------------------------------------------------
bool PT4OptPages::page5(int id, bool) {
    PT4SongInfo& info = m_tr.songInfo();
    switch (id) {
    case 1: { // CREATE
        std::time_t t = std::time(nullptr); std::tm* lt = std::localtime(&t);
        static const char* mon[12] = { "JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC" };
        char b[40];
        std::snprintf(b, sizeof(b), "%02d-%s-%02d %02d:%02d:%02d", lt->tm_mday, mon[lt->tm_mon], lt->tm_year % 100, lt->tm_hour, lt->tm_min, lt->tm_sec);
        info.created = b;
        if (info.author.empty()) info.author = "UNNAMED AUTHOR";
        setStatus("SONG INFO CREATED");
        return false; }
    case 2: startEdit(2, 424, 58, 20, false, m_tr.getSongName()); return false;
    case 3: startEdit(3, 424, 69, 26, false, info.author); return false;
    case 4: startEdit(4, 584, 91, 3, false, m_version); return false;
    case 5: m_page = 8; m_cmtLine = 0; return false;
    }
    return false;
}

// ---- page 6 -----------------------------------------------------------------
void PT4OptPages::doMixIt() {
    if (m_host.stopAudio) m_host.stopAudio();
    std::vector<uint8_t> bytes;
    m_tr.serializeModule(bytes, true, m_m2Pattern, false, true);
    Pcm out; int rate = 0;
    if (!renderModule(bytes, m_m2Start, m_m2End, m_m2Note, m_m2Tempo, true, out, rate)) { setStatus("MOD2SAMPLE FAILED"); return; }
    PT4Sample& d = m_tr.sampleAt(m_m2Sample);
    d.pcmData = out; d.volume = 64; d.finetune = 0; d.loopStart = 0; d.loopLength = 2;
    std::memset(d.name, 0, sizeof(d.name)); std::strncpy(d.name, "MOD2SAMPLE", 21);
    commit(m_m2Sample);
    m_tr.selectSample(m_m2Sample);
    setStatus("MIXED TO SAMPLE " + std::to_string(m_m2Sample));
}

bool PT4OptPages::page6(int id, bool right) {
    int cur = m_tr.getCurrentPattern();
    auto clampAll = [&]() {
        m_m2Note = std::max(1, std::min(36, m_m2Note)); m_m2Pattern = std::max(0, std::min(99, m_m2Pattern));
        m_m2Start = std::max(0, std::min(62, m_m2Start)); m_m2End = std::max(1, std::min(63, m_m2End));
        if (m_m2End <= m_m2Start) m_m2End = std::min(63, m_m2Start + 1);
        m_m2Sample = std::max(1, std::min(31, m_m2Sample)); m_m2Tempo = std::max(32, std::min(255, m_m2Tempo));
    };
    int s = right ? 9 : 1; (void)s;
    switch (id) {
    case 1: startEdit(1, 432, 69, 2, true, std::to_string(m_m2Pattern)); return false;
    case 2: startEdit(2, 432, 80, 2, true, std::to_string(m_m2Start)); return false;
    case 3: startEdit(3, 432, 91, 2, true, std::to_string(m_m2End)); return false;
    case 4: startEdit(4, 432, 102, 2, true, std::to_string(m_m2Sample)); return false;
    case 8: startEdit(8, 432, 113, 3, true, std::to_string(m_m2Tempo)); return false;
    case 7: m_m2Note = m_m2Note % 36 + 1; return false;
    case 16: ++m_m2Note; clampAll(); return true;
    case 17: --m_m2Note; clampAll(); return true;
    case 18: ++m_m2Pattern; clampAll(); return true;
    case 19: --m_m2Pattern; clampAll(); return true;
    case 20: ++m_m2Start; clampAll(); return true;
    case 21: --m_m2Start; clampAll(); return true;
    case 22: ++m_m2End; clampAll(); return true;
    case 23: --m_m2End; clampAll(); return true;
    case 24: ++m_m2Sample; clampAll(); return true;
    case 25: --m_m2Sample; clampAll(); return true;
    case 26: m_m2Tempo += right ? 1 : 10; clampAll(); return true;
    case 27: m_m2Tempo -= right ? 1 : 10; clampAll(); return true;
    case 14: m_m2Pattern = m_tr.getOrder(m_tr.getCurrentOrder()); (void)cur; return false;
    case 15: m_m2Start = std::min(62, m_tr.getCurrentRow()); clampAll(); return false;
    case 9: m_m2End = std::max(1, m_tr.getCurrentRow()); clampAll(); return false;
    case 6: m_m2Sample = std::min(31, m_tr.getSelectedSampleIndex()); return false;
    case 5: m_m2Tempo = m_tr.getTempo(); clampAll(); return false;
    case 13: // GRAB ALL
        m_m2Pattern = m_tr.getOrder(m_tr.getCurrentOrder());
        m_m2Sample = std::min(31, m_tr.getSelectedSampleIndex());
        m_m2Tempo = m_tr.getTempo(); clampAll(); return false;
    case 10: case 11: { // FILTER / BOOST on the destination sample
        PT4Sample& smp = m_tr.sampleAt(m_m2Sample);
        if (smp.pcmData.empty()) { setStatus("NO SAMPLE"); return false; }
        Ctx c; curSampleRange(smp, c);
        if (id == 10) filter(c); else boost(c);
        commit(m_m2Sample); setStatus(id == 10 ? "FILTERING DONE" : "BOOSTING DONE");
        return false; }
    case 28: doMixIt(); return false;
    }
    return false;
}

// ---- page 7 -----------------------------------------------------------------
bool PT4OptPages::page7(int id, bool) {
    PT4EditScope sc = (PT4EditScope)m_p7Scope;
    switch (id) {
    case 1: m_p7Scope = (m_p7Scope + 1) % 4; return false;
    case 2: m_tr.scopeCut(sc); return false;
    case 3: m_tr.scopeCopy(sc); return false;
    case 4: m_tr.scopePaste(sc); return false;
    case 5: m_tr.scopeClear(sc); return false;
    case 6: m_tr.scopeInsert(sc); return true;
    case 7: m_tr.scopeDelete(sc); return true;
    case 8: m_tr.scopeFlip(sc); return false;
    case 9: return false; // EXCHG: no-op in the original
    case 10: m_tr.scopeTranspose(sc, 12, sampleMulti ? 0 : m_tr.getSelectedSampleIndex()); return true;
    case 11: m_tr.scopeTranspose(sc, -12, sampleMulti ? 0 : m_tr.getSelectedSampleIndex()); return true;
    case 12: m_tr.scopeTranspose(sc, 1, sampleMulti ? 0 : m_tr.getSelectedSampleIndex()); return true;
    case 13: m_tr.scopeTranspose(sc, -1, sampleMulti ? 0 : m_tr.getSelectedSampleIndex()); return true;
    case 14: m_tr.scopeScroll(sc, true, false); return true;
    case 15: m_tr.scopeScroll(sc, false, false); return true;
    case 16: m_tr.scopeScroll(sc, true, true); return true;
    case 17: m_tr.scopeScroll(sc, false, true); return true;
    case 18: radioSaveSongs = !radioSaveSongs; return false;
    }
    return false;
}

// ---- page 8 (comment editor) --------------------------------------------------
bool PT4OptPages::page8(int id, bool, int) {
    PT4SongInfo& info = m_tr.songInfo();
    if (id == 1) { m_page = 5; return false; }
    if (id == 11) { for (auto& l : info.comment) l.clear(); return false; }
    if (id >= 2 && id <= 10) {
        m_cmtLine = id - 2;
        startEdit(id, 321, 58 + 6 * m_cmtLine, 40, false, info.comment[m_cmtLine]);
    }
    return false;
}

// ------------------------------------------------------------------ rendering
void PT4OptPages::render() {
    switch (m_page) {
    case 1: renderPage1(); break;
    case 2: renderPage2(); break;
    case 3: renderPage3(); break;
    case 4: renderPage4(); break;
    case 5: renderPage5(); break;
    case 6: renderPage6(); break;
    case 7: renderPage7(); break;
    case 8: renderPage8(); break;
    }
    if (m_edit.active && m_edit.page == m_page) {
        int w = (int)m_edit.maxLen * 8;
        m_gfx.fillRect(m_edit.x - 1, m_edit.y - 1, w + 2, 8, PT4Colors::Black);
        std::string t = m_edit.text;
        bool cur = (std::clock() / (CLOCKS_PER_SEC / 3)) % 2 == 0;
        t += cur ? "_" : " ";
        m_gfx.drawText(m_edit.x, m_edit.y, t, m_gfx.getPaletteColor(3));
    }
}

void PT4OptPages::renderPage1() {
    num(432, 58, m_tr.getQuantizeStep(), 2);
    num(432, 69, m_tr.metroSample(), 2);
    num(432, 80, m_tr.metroInterval(), 2);
    num(456, 80, m_tr.metroChannel(), 2);
    num(432, 91, m_tr.getMultiStep(), 2);
    { // up / down arrows at the right end of the MULTI box (x = 453..474, y = 88..98)
        uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
        for (int b = 0; b < 2; ++b) {
            int x1 = 453 + b * 11, x2 = x1 + 10, y1 = 88, y2 = 98;
            m_gfx.fillRect(x1, y1, 11, 11, mid);
            m_gfx.drawLine(x1, y1, x2, y1, fg); m_gfx.drawLine(x1, y1, x1, y2, fg);
            m_gfx.drawLine(x1, y2, x2, y2, dark); m_gfx.drawLine(x2, y1, x2, y2, dark);
            int cx = x1 + 5;
            uint32_t ac = PT4Colors::White;
            if (b == 0) { // up arrow
                m_gfx.drawLine(cx, 90, cx, 90, ac); m_gfx.drawLine(cx - 1, 91, cx + 1, 91, ac);
                m_gfx.drawLine(cx - 2, 92, cx + 2, 92, ac); m_gfx.drawLine(cx, 93, cx, 96, ac);
            } else {      // down arrow
                m_gfx.drawLine(cx, 90, cx, 93, ac); m_gfx.drawLine(cx - 2, 94, cx + 2, 94, ac);
                m_gfx.drawLine(cx - 1, 95, cx + 1, 95, ac); m_gfx.drawLine(cx, 96, cx, 96, ac);
            }
        }
    }
    txt(440, 102, recHold ? "ON " : "OFF");
    static const char* dirs[2] = { "Down ", "Right" };
    std::string v[6] = { sampleMulti ? "Multi " : "Single", recordSong ? "Song   " : "Pattern",
        playNoteMulti ? "Multi " : "Single", dirs[m_tr.getEditDir() == 1 ? 1 : 0],
        m_tr.getInsertMode() ? "Insert" : "NoIns.", splitMode ? "Split  " : "NoSplit" };
    static const int ys[6] = { 58, 69, 80, 91, 102, 113 };
    for (int i = 0; i < 6; ++i) btnLabel(m_gfx, 582, ys[i], 52, v[i]);

    // Row 7 empty slot (x = 360..474, y = 110..120): Piano keyboard toggle with mini piano icon
    if (m_host.togglePiano) {
        bool on = m_host.pianoOpen && m_host.pianoOpen();
        uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
        uint32_t acc = m_gfx.getPaletteColor(3);
        const int x1 = 360, y1 = 110, x2 = 474, y2 = 120;
        m_gfx.fillRect(x1, y1, x2 - x1 + 1, y2 - y1 + 1, mid);
        m_gfx.drawLine(x1, y1, x2, y1, on ? dark : fg);
        m_gfx.drawLine(x1, y1, x1, y2, on ? dark : fg);
        m_gfx.drawLine(x1, y2, x2, y2, on ? fg : dark);
        m_gfx.drawLine(x2, y1, x2, y2, on ? fg : dark);
        // Mini piano icon (7 white keys + 5 black keys) at x = 365..392, y = 112..118
        const int ix = 365, iy = 112;
        uint32_t keyCol = on ? PT4Colors::Yellow : PT4Colors::White;
        m_gfx.fillRect(ix, iy, 28, 7, dark);
        for (int k = 0; k < 7; ++k) {
            m_gfx.fillRect(ix + k * 4, iy, 3, 7, keyCol);
        }
        static const int blk[5] = { 3, 7, 15, 19, 23 };
        for (int b : blk) {
            m_gfx.fillRect(ix + b - 1, iy, 2, 4, PT4Colors::Black);
        }
        m_gfx.drawTextBold(398, 113, "PIANO:");
        m_gfx.drawText(442, 113, on ? "ON " : "OFF", on ? PT4Colors::Yellow : acc);
    }
}

void PT4OptPages::renderPage2() {
    static const char* scopes[3] = { "Track  ", "Pattern", "Sample " };
    btnLabel(m_gfx, 364, 58, 52, scopes[m_scope]);
    num(408, 91, m_from, 3);
    num(408, 102, m_to, 3);
    num(584, 69, m_pos, 5);
    char b[16]; std::snprintf(b, sizeof(b), "%c%02d", m_mod < 0 ? '-' : '+', std::abs(m_mod)); txt(584, 80, b);
    std::snprintf(b, sizeof(b), "%03d%%", m_volPct); txt(584, 102, b);
    btnLabel(m_gfx, 593, 58, 40, m_clip ? "CLIP  " : "HALF  ");
}

void PT4OptPages::renderPage3() {
    num(384, 69, m_chFrom, 3);
    num(384, 91, m_chTo, 3);
    num(488, 69, m_chCount, 1);
    txt(528, 80, m_chAdjust ? "ON " : "OFF");
    for (int i = 0; i < 7; ++i) {
        int n = m_chNotes[i];
        std::string s = (n > 0 && n <= 36) ? pt4_note_names[n + PT4_NOTE_C1 - 1] : "---";
        if (i == m_chordArmed) s = "???";
        txt(369 + 40 * i, 113, s);
    }
}

void PT4OptPages::renderPage4() {
    const FilterDef& d = filterDefs[m_fp.type];
    btnLabel(m_gfx, 386, 91, 128, padTo(d.name, 16));
    btnLabel(m_gfx, 526, 91, 64, padTo(d.curve ? curveNames[m_fp.curveMode] : "None", 8));
    char b[16];
    static const int lx[3] = { 365, 365, 505 }, ly[3] = { 102, 113, 102 }, vx[3] = { 427, 427, 567 };
    for (int k = 0; k < 3; ++k) {
        m_gfx.fillRect(lx[k], ly[k], 58, 6, m_gfx.getPaletteColor(2));
        if (!d.label[k]) continue;
        m_gfx.drawTextBold(lx[k], ly[k], d.label[k]);
        std::snprintf(b, sizeof(b), "%5d", m_fp.value[k]); txt(vx[k], ly[k], b);
    }
    // curve display (x 365..634, y 56..86)
    m_gfx.fillRect(365, 56, PT4_FLT_CURVE_W, PT4_FLT_CURVE_H, PT4Colors::Black);
    if (d.curve && m_fp.curveMode != 0) {
        for (int x = 0; x < PT4_FLT_CURVE_W; ++x) {
            m_gfx.setPixel(365 + x, 56 + m_fp.curve[x], m_gfx.getPaletteColor(3));
            if (x) m_gfx.drawLine(364 + x, 56 + m_fp.curve[x - 1], 365 + x, 56 + m_fp.curve[x], m_gfx.getPaletteColor(3));
        }
    } else {
        for (int x = 0; x < PT4_FLT_CURVE_W; x += 2) m_gfx.setPixel(365 + x, 56, m_gfx.getPaletteColor(3));
    }
    if (m_tryActive) txt(365, 58, "TRY");
}

void PT4OptPages::renderPage5() {
    PT4SongInfo& info = m_tr.songInfo();
    txt(424, 58, padTo(m_tr.getSongName(), 26));
    txt(424, 69, padTo(info.author, 26));
    {
        std::string dt = info.created.empty() ? "-" : info.created, hh, mm;
        size_t sp = dt.find(' ');
        if (sp != std::string::npos) {
            std::string tm = dt.substr(sp + 1); dt = dt.substr(0, sp);
            hh = tm.substr(0, 2); if (tm.size() >= 5) mm = tm.substr(3, 2);
        }
        txt(424, 80, padTo(dt, 9)); txt(512, 80, hh); txt(556, 80, mm);
    }
    txt(424, 91, "PT4.1");
    txt(584, 91, padTo(m_version, 3));
    num(448, 102, m_tr.getNumPatterns(), 3);
    txt(528, 102, m_host.timingVBL && m_host.timingVBL() ? "VBL " : "CIA ");
    num(432, 113, m_tr.getNumChannels(), 2);
    num(536, 113, m_tr.getTempo(), 3);
}

void PT4OptPages::renderPage6() {
    int n = m_m2Note;
    txt(432, 58, (n >= 1 && n <= 36) ? pt4_note_names[n + PT4_NOTE_C1 - 1] : "---");
    num(432, 69, m_m2Pattern, 2);
    num(432, 80, m_m2Start, 2);
    num(432, 91, m_m2End, 2);
    num(432, 102, m_m2Sample, 2);
    num(432, 113, m_m2Tempo, 3);
}

void PT4OptPages::renderPage7() {
    static const char* sc[4] = { "Track   ", "Pattern ", "Commands", "Block   " };
    btnLabel(m_gfx, 393, 58, 64, sc[m_p7Scope]);
    // Row 5 (y = 88..98): RADIO SETUP header
    m_gfx.fillRect(360, 88, 279, 10, m_gfx.getPaletteColor(2));
    m_gfx.drawTextBold(456, 90, "RADIO SETUP");
    // Row 6 (y = 99..109): SAVE DOWNLOADED SONGS toggle
    m_gfx.fillRect(360, 99, 279, 10, m_gfx.getPaletteColor(2));
    m_gfx.drawAmigaButton(360, 99, 279, 11, radioSaveSongs ? "SAVE DOWNLOADED SONGS: ON " : "SAVE DOWNLOADED SONGS: OFF", radioSaveSongs);
}

void PT4OptPages::renderPage8() {
    // comment editor: 9 lines of 40 characters over a cleared page
    m_gfx.fillRect(320, 44, 320, 77, m_gfx.getPaletteColor(2));
    m_gfx.fillRect(321, 57, 318, 54, PT4Colors::Black);
    PT4SongInfo& info = m_tr.songInfo();
    for (int i = 0; i < 9; ++i) txt(321, 58 + 6 * i, padTo(info.comment[i], 40));
    m_gfx.drawTextBold(324, 47, "COMMENT");
    btnLabel(m_gfx, 600, 114, 36, " EXIT ");
    btnLabel(m_gfx, 556, 114, 36, "CLEAR ");
}

// ------------------------------------------------------------------ song info sidecar
bool PT4OptPages::saveInfo(const PT4SongInfo& info, const std::string& modulePath) {
    std::string p = modulePath + ".pt4info";
    if (!info.hasData()) { std::remove(p.c_str()); return true; }
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f << "PT4INFO1\n" << info.author << "\n" << info.created << "\n";
    for (int i = 0; i < 9; ++i) f << info.comment[i] << "\n";
    return true;
}

bool PT4OptPages::loadInfo(PT4SongInfo& info, const std::string& modulePath) {
    info = PT4SongInfo();
    std::ifstream f(modulePath + ".pt4info", std::ios::binary);
    if (!f) return false;
    std::string l;
    if (!std::getline(f, l) || l.compare(0, 8, "PT4INFO1") != 0) return false;
    auto rd = [&](std::string& s) { if (std::getline(f, s)) { while (!s.empty() && (s.back() == '\r')) s.pop_back(); } else s.clear(); };
    rd(info.author); rd(info.created);
    for (int i = 0; i < 9; ++i) rd(info.comment[i]);
    return true;
}
