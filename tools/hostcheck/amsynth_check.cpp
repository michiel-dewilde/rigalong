// Host check of AmsynthNode (tools/hostcheck/run.sh amsynth): every bundled preset read and played,
// the init sound's pitch, the panel, and the cost.
#include "AmsynthNode.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <xmmintrin.h>

using namespace rigalong;

static constexpr int kBlock = 128;
static constexpr double kRate = 44100.0;

struct Rig {
    AmsynthNode node;
    std::vector<float> buf = std::vector<float>(2 * kBlock);
    MidiBuffer midi;
    std::vector<float> L, R;
    Rig() { node.prepare(kRate, kBlock); }
    double run(bool keep) {
        AudioPort out; out.data = buf.data(); out.width = 2; out.mStride = kBlock;
        const MidiBuffer* in[1] = {&midi};
        ProcessArgs a; a.numFrames = kBlock; a.sampleRate = kRate;
        a.audioOut = &out; a.numAudioOut = 1; a.midiIn = in; a.numMidiIn = 1;
        auto t0 = std::chrono::steady_clock::now();
        node.process(a);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        midi.clear();
        if (keep) { L.insert(L.end(), buf.begin(), buf.begin() + kBlock); R.insert(R.end(), buf.begin() + kBlock, buf.end()); }
        return ms;
    }
    void seconds(double s) { for (int i = 0; i < int(s * kRate / kBlock); ++i) run(true); }
    void on(int n, int v) { midi.push({0, 0x90, uint8_t(n), uint8_t(v)}); }
    void off(int n) { midi.push({0, 0x80, uint8_t(n), 0}); }
};

static float peakOf(const std::vector<float>& a) { float p = 0; for (float x : a) p = std::max(p, std::fabs(x)); return p; }
static bool finite(const std::vector<float>& a) { for (float x : a) if (!std::isfinite(x)) return false; return true; }
static double db(double x) { return x > 0 ? 20 * std::log10(x) : -999; }
static double strongest(const std::vector<float>& a, size_t from, size_t n, double lo, double hi) {
    double best = 0, bestF = 0;
    for (double f = lo; f <= hi; f += 0.25) {
        double re = 0, im = 0, w = 2 * M_PI * f / kRate;
        for (size_t i = 0; i < n; ++i) {
            double win = 0.5 - 0.5 * std::cos(2 * M_PI * i / (n - 1));
            re += a[from + i] * win * std::cos(w * i); im += a[from + i] * win * std::sin(w * i);
        }
        if (re * re + im * im > best) { best = re * re + im * im; bestF = f; }
    }
    return bestF;
}

int main(int argc, char** argv) {
    _mm_setcsr(_mm_getcsr() | 0x8040);   // as the device's audio thread runs
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string dir = argc > 1 ? argv[1] : "";

    {
        Rig r;
        std::printf("== the panel (%d parameters) ==\n", r.node.numParams());
        for (int i = 0; i < r.node.numParams(); ++i) {
            const auto range = r.node.paramRange(i);
            std::printf("%s%s [%g..%g%s] %g", i ? ", " : "", r.node.paramName(i), range.min, range.max,
                        range.integer ? " int" : "", r.node.getParam(i));
        }
        std::printf("\n");
    }

    std::printf("\n== init sound: middle C held 1 s, released ==\n");
    {
        Rig r; r.on(60, 100); r.seconds(1.0); size_t up = r.L.size(); r.off(60); r.seconds(3.0);
        size_t last = up; for (size_t i = up; i < r.L.size(); ++i) if (std::fabs(r.L[i]) > 1e-4f) last = i;
        std::printf("peak %.1f dBFS, strongest %.2f Hz (key 261.63), tail to -80 dBFS %.2f s, finite %d\n",
                    db(peakOf(r.L)), strongest(r.L, 8820, 8192, 100, 600), (last - up) / kRate, finite(r.L));
    }

    if (!dir.empty() && argc > 2) {   // one preset across the keyboard
        amsynth::scanBanks({dir});
        for (int note = 24; note <= 96; note += 12) {
            Rig r;
            if (!r.node.loadPresetNamed(argv[2])) { std::printf("no such preset\n"); return 1; }
            r.on(note, 100); r.seconds(0.6); r.off(note); r.seconds(0.4);
            std::printf("note %2d: peak %6.1f dBFS\n", note, db(std::max(peakOf(r.L), peakOf(r.R))));
        }
        return 0;
    }

    if (!dir.empty()) {
        amsynth::scanBanks({dir});
        auto names = amsynth::presetNames();
        std::printf("\n== every preset under %s: %zu ==\n", dir.c_str(), names.size());
        int readFail = 0, notFinite = 0, silent = 0, loud = 0;
        std::vector<std::pair<float, std::string>> peaks;
        for (const auto& name : names) {
            Rig r;
            if (!r.node.loadPresetNamed(name)) { ++readFail; std::printf("  READ FAIL %s\n", name.c_str()); continue; }
            for (int n : {48, 55, 60, 64}) r.on(n, 100);
            r.seconds(1.0);
            for (int n : {48, 55, 60, 64}) r.off(n);
            r.seconds(0.3);
            const float p = std::max(peakOf(r.L), peakOf(r.R));
            if (!finite(r.L) || !finite(r.R)) { ++notFinite; std::printf("  NOT FINITE %s\n", name.c_str()); }
            if (p < 1e-4f) ++silent;
            if (p > 1.0f) ++loud;
            if (r.node.currentPresetName() != name) std::printf("  NAME MISMATCH %s\n", name.c_str());
            peaks.emplace_back(p, name);
        }
        std::sort(peaks.begin(), peaks.end());
        std::printf("read failures %d, non-finite %d, silent %d, over 0 dBFS %d\n", readFail, notFinite, silent, loud);
        if (!peaks.empty()) {
            std::printf("chord peak: median %.1f dBFS, 95th %.1f, quietest %.1f (%s), loudest %.1f (%s)\n",
                        db(peaks[peaks.size() / 2].first), db(peaks[peaks.size() * 95 / 100].first),
                        db(peaks.front().first), peaks.front().second.c_str(),
                        db(peaks.back().first), peaks.back().second.c_str());
            int shown = 0;
            for (const auto& [p, n] : peaks) if (p < 1e-4f && shown++ < 12) std::printf("  silent: %s\n", n.c_str());
        }
    }

    std::printf("\n== COST per %d-frame block (budget 2.902 ms), this laptop ==\n", kBlock);
    for (int notes : {1, 4, 10}) {
        Rig r; for (int k = 0; k < notes; ++k) r.on(36 + 2 * k, 100);
        r.seconds(0.2);
        double ms = 0; for (int i = 0; i < 400; ++i) ms += r.run(false);
        std::printf("init sound, %2d keys held: %.4f ms/block\n", notes, ms / 400);
    }
    { Rig r; r.seconds(0.2); double ms = 0; for (int i = 0; i < 1000; ++i) ms += r.run(false); std::printf("idle: %.5f ms/block\n", ms / 1000); }
    return 0;
}
