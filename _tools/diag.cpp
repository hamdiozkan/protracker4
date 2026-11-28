// Diagnostic harness (not part of the product): engine / tracker / format tests without the UI.
#include "pt4_tracker.h"
#include "pt4_formats.h"
#include "pt4.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <fstream>
#include <iterator>
#include <filesystem>

static std::vector<uint8_t> readAll(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static std::vector<int16_t> render(const std::vector<uint8_t>& b, double seconds, unsigned rate = 44100, int* err = nullptr) {
    int e = 0;
    pt4_song* s = pt4_open(b.data(), b.size(), nullptr, &e);
    if (err) *err = e;
    std::vector<int16_t> out;
    if (!s) return out;
    size_t frames = (size_t)(seconds * rate);
    out.resize(frames * 2);
    size_t got = pt4_render_s16(s, out.data(), frames, rate);
    out.resize(got * 2);
    pt4_close(s);
    return out;
}

static uint64_t fnv(const std::vector<int16_t>& v) {
    uint64_t h = 1469598103934665603ull;
    for (int16_t x : v) { h ^= (uint16_t)x; h *= 1099511628211ull; }
    return h;
}

// frequency by zero crossings (left channel)
static double measureHz(const std::vector<int16_t>& v, unsigned rate) {
    long first = -1, last = -1; int cnt = 0;
    for (size_t i = 1; i + 1 < v.size() / 2; ++i) {
        int a = v[(i - 1) * 2], b = v[i * 2];
        if (a < 0 && b >= 0) {
            double frac = (double)(-a) / (double)(b - a);
            double pos = (double)(i - 1) + frac;
            if (first < 0) first = (long)(pos * 1000); last = (long)(pos * 1000); ++cnt;
        }
    }
    if (cnt < 3) return 0;
    return (double)(cnt - 1) * rate / ((last - first) / 1000.0);
}

#include "diag_fmt.inc"

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "mods" || mode == "all") {
        std::string dir = argc > 2 ? argv[2] : "Modules";
        int same = 0, diff = 0;
        for (auto& e : std::filesystem::directory_iterator(dir)) {
            if (e.path().extension() != ".mod") continue;
            auto bytes = readAll(e.path().string());
            PT4Tracker tr;
            if (!tr.loadModuleFromMemory(bytes.data(), bytes.size())) { std::printf("%-22s LOAD FAIL\n", e.path().filename().string().c_str()); continue; }
            auto a = render(bytes, 6.0);
            std::vector<uint8_t> re;
            tr.serializeModule(re, false, 0, true, true);
            int err = 0;
            auto b = render(re, 6.0, 44100, &err);
            bool eq = a.size() == b.size() && fnv(a) == fnv(b);
            (eq ? same : diff)++;
            std::printf("%-22s %s (a=%zu b=%zu err=%d) xnote=%d\n", e.path().filename().string().c_str(), eq ? "SAME" : "DIFF", a.size(), b.size(), err, 0);
        }
        std::printf("round trip: %d same, %d different\n", same, diff);
    }
    if (mode == "pitch" || mode == "all") {
        // one-cycle sine loop; note n at ft 0..: measured frequency vs ideal
        double maxErr = 0; int worst = 0;
        for (int ft = 0; ft <= 0; ++ft) {
            for (int n = 1; n <= 120; ++n) {
                PT4Tracker tr; tr.newSong(4);
                PT4Sample& s = tr.sampleAt(1);
                const int L = 64;
                s.pcmData.resize(L);
                for (int i = 0; i < L; ++i) s.pcmData[i] = (int8_t)std::lround(100.0 * std::sin(2 * 3.14159265358979 * i / L));
                s.length = L; s.loopStart = 0; s.loopLength = L; s.volume = 64; s.finetune = ft;
                PT4Cell& c = tr.getCell(0, 0, 0); c.note = (uint8_t)n; c.sample = 1;
                std::vector<uint8_t> b; tr.serializeModule(b, true, 0, false, true);
                double secs = n < 25 ? 6.0 : 1.5;
                auto pcm = render(b, secs);
                double hz = measureHz(pcm, 44100);
                double period = 856.0 * std::pow(2.0, -(n - 49) / 12.0);
                double ideal = 3546894.6 / period / L;
                double cents = hz > 0 ? 1200.0 * std::log2(hz / ideal) : 9999;
                if (std::fabs(cents) > maxErr) { maxErr = std::fabs(cents); worst = n; }
                if (n % 6 == 1 || std::fabs(cents) > 12) std::printf("n=%3d hz=%10.3f ideal=%10.3f cents=%+.2f\n", n, hz, ideal, cents);
            }
        }
        std::printf("max error %.2f cents at n=%d\n", maxErr, worst);
    }
    if (mode == "load") {
        for (int ai = 2; ai < argc; ++ai) {
            std::string f = argv[ai], err;
            std::string ext = std::filesystem::path(f).extension().string();
            for (auto& ch : ext) ch = (char)tolower((unsigned char)ch);
            PT4Tracker tr;
            bool ok = ext == ".xm" ? pt4_load_xm(f, tr, err) : ext == ".s3m" ? pt4_load_s3m(f, tr, err) : ext == ".it" ? pt4_load_it(f, tr, err) : false;
            if (!ok) { std::printf("%s: LOAD FAILED %s\n", f.c_str(), err.c_str()); continue; }
            int slots = 0, notes = 0, nmin = 999, nmax = 0, lowNotes = 0, highNotes = 0;
            for (int i = 1; i < PT4_MAX_SAMPLES; ++i) if (!tr.getSample(i).pcmData.empty()) ++slots;
            for (int p = 0; p < tr.getNumPatterns(); ++p) for (int r = 0; r < 64; ++r) for (int c = 0; c < tr.getNumChannels(); ++c) {
                int n = tr.getCell(p, r, c).note; if (!n) continue; ++notes; nmin = std::min(nmin, n); nmax = std::max(nmax, n);
                if (n < 49) ++lowNotes; if (n > 84) ++highNotes;
            }
            std::vector<uint8_t> b; tr.serializeModule(b, false, 0, false, true);
            auto pcm = render(b, 20.0);
            double peak = 0, sum = 0; for (int16_t x : pcm) { peak = std::max(peak, (double)std::abs(x)); sum += (double)x * x; }
            double rms = pcm.empty() ? 0 : std::sqrt(sum / pcm.size());
            std::printf("%s: ch=%d pats=%d orders=%d slots=%d notes=%d range=%d..%d (below C-1: %d above B-3: %d) speed=%d tempo=%d peak=%.0f rms=%.0f\n",
                        std::filesystem::path(f).filename().string().c_str(), tr.getNumChannels(), tr.getNumPatterns(), tr.getSongLength(), slots, notes, nmin, nmax, lowNotes, highNotes, tr.getSpeed(), tr.getTempo(), peak, rms);
            std::string wav = "_build_diag/tmp/" + std::filesystem::path(f).stem().string() + ".wav";
            FILE* w = fopen(wav.c_str(), "wb");
            if (w) {
                uint32_t dataBytes = (uint32_t)(pcm.size() * 2), rate = 44100;
                uint8_t h[44] = { 'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0 };
                uint32_t riff = 36 + dataBytes, br = rate * 4;
                std::memcpy(h + 4, &riff, 4); std::memcpy(h + 24, &rate, 4); std::memcpy(h + 28, &br, 4); std::memcpy(h + 40, &dataBytes, 4);
                fwrite(h, 1, 44, w); fwrite(pcm.data(), 2, pcm.size(), w); fclose(w);
            }
        }
    }
    if (mode == "fmt") { std::filesystem::create_directories("_build_diag/tmp"); testFormats("_build_diag/tmp"); }
    return 0;
}
