// Host check of ObxfNode (tools/hostcheck/run.sh obxf): every bundled patch read and played,
// the init sound's pitch, the panel, and the cost.
#include "ObxfNode.h"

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
    ObxfNode node;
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
    setvbuf(stdout, nullptr, _IONBF, 0);  // through a pipe too: a hang shows where it was
    const std::string dir = argc > 1 ? argv[1] : "";

    std::printf("== the panel (%d parameters) ==\n", Rig().node.numParams());
    { Rig r; for (int i = 0; i < r.node.numParams(); ++i) std::printf("%s%s", i ? ", " : "", r.node.paramName(i)); std::printf("\n"); }

    std::printf("\n== init sound: middle C held 1 s, released ==\n");
    {
        Rig r; r.on(60, 100); r.seconds(1.0); size_t up = r.L.size(); r.off(60); r.seconds(2.0);
        size_t last = up; for (size_t i = up; i < r.L.size(); ++i) if (std::fabs(r.L[i]) > 1e-4f) last = i;
        std::printf("peak %.1f dBFS, strongest %.2f Hz (key 261.63), tail to -80 dBFS %.2f s, finite %d, voices at end %d\n",
                    db(peakOf(r.L)), strongest(r.L, 8820, 8192, 100, 600), (last - up) / kRate, finite(r.L), r.node.activeVoices());
    }

    // One patch across the keyboard: `run.sh obxf <dir> "Drums/Kick Softer"`.
    if (!dir.empty() && argc > 2) {
        obxf::scanPatches({dir});
        std::printf("\n== %s, one note at a time, velocity 100 and 127 ==\n", argv[2]);
        for (int note = 24; note <= 96; note += 12) {
            for (int vel : {100, 127}) {
                Rig r;
                if (!r.node.loadPatchNamed(argv[2])) { std::printf("no such patch\n"); return 1; }
                r.on(note, vel); r.seconds(0.6); r.off(note); r.seconds(0.4);
                std::printf("note %2d vel %3d: peak %6.1f dBFS\n", note, vel, db(std::max(peakOf(r.L), peakOf(r.R))));
            }
        }
        return 0;
    }

    if (!dir.empty()) {
        obxf::scanPatches({dir});
        auto names = obxf::patchNames();
        std::printf("\n== every patch under %s: %zu ==\n", dir.c_str(), names.size());
        int readFail = 0, notFinite = 0, silent = 0, loud = 0;
        float maxPeak = 0; std::string loudest;
        std::vector<std::pair<float, std::string>> peaks;
        // The block that applies a patch, on the render thread: the tablet saw 3.9 ms there.
        std::vector<std::pair<double, std::string>> applyMs;
        for (const auto& name : names) {
            Rig r;
            r.seconds(0.05);
            if (!r.node.loadPatchNamed(name)) { ++readFail; std::printf("  READ FAIL %s\n", name.c_str()); continue; }
            applyMs.emplace_back(r.run(true), name);
            for (int n : {48, 55, 60, 64}) r.on(n, 100);
            r.seconds(1.0);
            for (int n : {48, 55, 60, 64}) r.off(n);
            r.seconds(0.5);
            const float p = std::max(peakOf(r.L), peakOf(r.R));
            if (!finite(r.L) || !finite(r.R)) { ++notFinite; std::printf("  NOT FINITE %s\n", name.c_str()); }
            if (p < 1e-4f) { ++silent; std::printf("  SILENT %s\n", name.c_str()); }
            if (p > 1.0f) ++loud;
            if (p > maxPeak) { maxPeak = p; loudest = name; }
            if (r.node.currentPatchName() != name) std::printf("  NAME MISMATCH %s\n", name.c_str());
            peaks.emplace_back(p, name);
        }
        std::sort(peaks.begin(), peaks.end());
        std::sort(applyMs.begin(), applyMs.end());
        if (!applyMs.empty())
            std::printf("the block that applies a patch: median %.3f ms, max %.3f ms (%s), then %.3f (%s)\n",
                        applyMs[applyMs.size() / 2].first, applyMs.back().first, applyMs.back().second.c_str(),
                        applyMs[applyMs.size() - 2].first, applyMs[applyMs.size() - 2].second.c_str());
        std::printf("read failures %d, non-finite %d, silent %d, over 0 dBFS %d\n", readFail, notFinite, silent, loud);
        if (!peaks.empty())
            std::printf("chord peak: median %.1f dBFS, quietest %.1f (%s), loudest %.1f (%s)\n",
                        db(peaks[peaks.size() / 2].first), db(peaks.front().first), peaks.front().second.c_str(),
                        db(peaks.back().first), peaks.back().second.c_str());
    }

    std::printf("\n== COST per %d-frame block (budget 2.902 ms), this laptop ==\n", kBlock);
    for (int notes : {1, 8, 16, 32}) {
        Rig r; for (int k = 0; k < notes; ++k) r.on(36 + 2 * k, 100);
        r.seconds(0.2);
        double ms = 0; for (int i = 0; i < 400; ++i) ms += r.run(false);
        std::printf("init sound, %2d keys held: %.4f ms/block (voices %d)\n", notes, ms / 400, r.node.activeVoices());
    }
    { Rig r; r.seconds(0.2); double ms = 0; for (int i = 0; i < 1000; ++i) ms += r.run(false); std::printf("idle: %.5f ms/block\n", ms / 1000); }
    return 0;
}
