// included by diag.cpp: format round trip tests
static void buildTestSong(PT4Tracker& tr) {
    tr.newSong(8);
    tr.setSongName("FMT TEST");
    tr.setSpeed(6); tr.setTempo(125);
    for (int smp = 1; smp <= 3; ++smp) {
        PT4Sample& s = tr.sampleAt(smp);
        const int L = 64 * smp;
        s.pcmData.resize(L);
        for (int i = 0; i < L; ++i) s.pcmData[i] = (int8_t)std::lround(100.0 * std::sin(2 * 3.14159265358979 * i / L) * (smp == 3 ? 0.5 : 1.0));
        s.length = L; s.loopStart = 0; s.loopLength = L; s.volume = 40 + smp * 8; s.finetune = (smp == 2) ? 3 : (smp == 3 ? -3 : 0);
        std::snprintf(s.name, sizeof(s.name), "SMP%d", smp);
    }
    tr.setSongLength(1);
    tr.ensurePattern(0);
    for (int r = 0; r < 64; ++r) {
        for (int c = 0; c < 8; ++c) {
            PT4Cell& cell = tr.getCell(0, r, c);
            if ((r + c) % 3 == 0) { cell.note = (uint8_t)(13 + ((r * 7 + c * 13) % 96)); cell.sample = (uint8_t)(1 + (r + c) % 3); }
        }
    }
    // effects
    tr.getCell(0, 1, 0).effect = 0x1; tr.getCell(0, 1, 0).param = 0x05;
    tr.getCell(0, 2, 1).effect = 0x2; tr.getCell(0, 2, 1).param = 0x08;
    tr.getCell(0, 3, 2).effect = 0x3; tr.getCell(0, 3, 2).param = 0x10;
    tr.getCell(0, 4, 3).effect = 0x4; tr.getCell(0, 4, 3).param = 0x35;
    tr.getCell(0, 5, 4).effect = 0xA; tr.getCell(0, 5, 4).param = 0x04;
    tr.getCell(0, 6, 5).effect = 0xC; tr.getCell(0, 6, 5).param = 0x20;
    tr.getCell(0, 7, 6).effect = 0xE; tr.getCell(0, 7, 6).param = 0x12;
    tr.getCell(0, 8, 7).effect = 0xE; tr.getCell(0, 8, 7).param = 0xC3;
    tr.getCell(0, 9, 0).effect = 0xA; tr.getCell(0, 9, 0).param = 0x30;
    tr.getCell(0, 10, 1).effect = 0x9; tr.getCell(0, 10, 1).param = 0x01;
    tr.getCell(0, 11, 2).effect = 0x0; tr.getCell(0, 11, 2).param = 0x37;
    tr.getCell(0, 12, 3).effect = 0xE; tr.getCell(0, 12, 3).param = 0xA2;
    tr.getCell(0, 13, 4).effect = 0xE; tr.getCell(0, 13, 4).param = 0xB3;
    tr.getCell(0, 14, 5).effect = 0xF; tr.getCell(0, 14, 5).param = 0x04;
    tr.getCell(0, 63, 6).effect = 0xD; tr.getCell(0, 63, 6).param = 0x00;
}

static int compareSongs(const PT4Tracker& a, const PT4Tracker& b, const char* tag, bool noteOffsetOk = false) {
    int bad = 0, shown = 0;
    for (int r = 0; r < 64; ++r)
        for (int c = 0; c < 8; ++c) {
            const PT4Cell& x = a.getCell(0, r, c);
            const PT4Cell& y = b.getCell(0, r, c);
            bool same = x.note == y.note && x.effect == y.effect && x.param == y.param && (x.note == 0 || x.sample == y.sample);
            if (!same) {
                ++bad;
                if (shown++ < 8) std::printf("  [%s] r%02d c%d: note %d/%d smp %d/%d fx %X%02X / %X%02X\n", tag, r, c, x.note, y.note, x.sample, y.sample, x.effect, x.param, y.effect, y.param);
            }
        }
    for (int s = 1; s <= 3; ++s) {
        const PT4Sample& p = a.getSample(s); const PT4Sample& q = b.getSample(s);
        if (p.pcmData != q.pcmData || p.finetune != q.finetune || p.volume != q.volume || p.loopLength != q.loopLength)
            std::printf("  [%s] sample %d differs: len %zu/%zu ft %d/%d vol %d/%d loop %u/%u\n", tag, s, p.pcmData.size(), q.pcmData.size(), p.finetune, q.finetune, p.volume, q.volume, p.loopLength, q.loopLength);
    }
    std::printf("%s: %d cell differences\n", tag, bad);
    (void)noteOffsetOk;
    return bad;
}

static void testFormats(const std::string& tmpDir) {
    PT4Tracker src; buildTestSong(src);
    std::string err;
    {
        std::string f = tmpDir + "/t.s3m";
        bool ok = pt4_save_s3m(f, src, err);
        PT4Tracker dst; bool ok2 = ok && pt4_load_s3m(f, dst, err);
        std::printf("S3M save %d load %d %s\n", ok, ok2, err.c_str());
        if (ok2) compareSongs(src, dst, "S3M");
    }
    {
        std::string f = tmpDir + "/t.it";
        bool ok = pt4_save_it(f, src, err);
        PT4Tracker dst; bool ok2 = ok && pt4_load_it(f, dst, err);
        std::printf("IT save %d load %d %s\n", ok, ok2, err.c_str());
        if (ok2) compareSongs(src, dst, "IT");
    }
    {
        std::string f = tmpDir + "/t.xm";
        bool ok = pt4_save_xm(f, src, err);
        PT4Tracker dst; bool ok2 = ok && pt4_load_xm(f, dst, err);
        std::printf("XM save %d load %d %s\n", ok, ok2, err.c_str());
        if (ok2) compareSongs(src, dst, "XM");
    }
    {
        std::string f = tmpDir + "/t.xmod";
        bool ok = pt4_save_xmod(f, src, err);
        PT4Tracker dst; bool ok2 = ok && pt4_load_xmod(f, dst, err);
        std::printf("XMOD save %d load %d %s\n", ok, ok2, err.c_str());
        if (ok2) compareSongs(src, dst, "XMOD");
    }
    {   // .mod save folds out-of-range notes and keeps 63 samples through PT4X
        PT4Tracker t2; buildTestSong(t2);
        PT4Sample& s = t2.sampleAt(40); s.pcmData.assign(200, 20); s.length = 200; s.volume = 33; s.loopLength = 2;
        t2.getCell(0, 20, 0).note = 70; t2.getCell(0, 20, 0).sample = 40;
        std::string f = tmpDir + "/t.mod";
        bool ok = t2.saveModule(f);
        auto bytes = readAll(f);
        PT4Tracker dst; bool ok2 = dst.loadModuleFromMemory(bytes.data(), bytes.size());
        std::printf("MOD save %d load %d folded=%d sample40 len=%zu vol=%d cell(20,0)=%d/%d\n", ok, ok2, t2.lastSaveFolded(),
                    dst.getSample(40).pcmData.size(), dst.getSample(40).volume, dst.getCell(0, 20, 0).note, dst.getCell(0, 20, 0).sample);
    }
}
