// Host check of AeolusNode (tools/hostcheck/run.sh aeolus): the organ built (computed, then read
// back from the wave cache), Principal 8 in tune, a full registration's level and cost.
#include "AeolusNode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <xmmintrin.h>

using namespace rigalong;

static constexpr int kBlock = 128;
static constexpr double kRate = 44100.0;

struct Rig {
    AeolusNode node;
    std::vector<float> buf = std::vector<float>(2 * kBlock);
    MidiBuffer midi;
    std::vector<float> L, R;
    double buildSeconds = 0;
    Rig() {
        auto t0 = std::chrono::steady_clock::now();
        node.prepare(kRate, kBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        while (node.building()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        buildSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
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
    void on(int n) { midi.push({0, 0x90, uint8_t(n), 100}); }
    void off(int n) { midi.push({0, 0x80, uint8_t(n), 0}); }
    int param(const char* name) { for (int i = 0; i < node.numParams(); ++i) if (!std::strcmp(node.paramName(i), name)) return i; return -1; }
    void set(const char* name, float v) { int i = param(name); if (i < 0) std::printf("  NO PARAMETER %s\n", name); else node.setParam(i, v); }
};

static float peakOf(const std::vector<float>& a, size_t from = 0) { float p = 0; for (size_t i = from; i < a.size(); ++i) p = std::max(p, std::fabs(a[i])); return p; }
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
    _mm_setcsr(_mm_getcsr() | 0x8040);
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) { std::printf("usage: aeolus_check <stops dir> <wave cache dir>\n"); return 1; }
    aeolus::setFolders(argv[1], argv[2]);

    {
        Rig r;
        std::printf("== the organ: %d parameters; built in %.2f s (first: computed, or read back if cached) ==\n",
                    r.node.numParams(), r.buildSeconds);
        for (int i = 0; i < r.node.numParams(); ++i) std::printf("%s%s", i ? " | " : "", r.node.paramName(i));
        std::printf("\n");
    }
    Rig r;   // the second organ reads the waves back
    std::printf("\n== a second organ: built in %.2f s ==\n", r.buildSeconds);

    std::printf("\n== I Principal 8 alone (the default): middle C, held 2 s ==\n");
    r.on(60); r.seconds(2.0); size_t up = r.L.size(); r.off(60); r.seconds(3.0);
    size_t last = up; for (size_t i = up; i < r.L.size(); ++i) if (std::fabs(r.L[i]) > 1e-4f) last = i;
    std::printf("peak %.1f dBFS, strongest %.2f Hz (C4 261.63 equal-tempered; the organ's temperament differs), "
                "tail to -80 dBFS %.2f s, finite %d\n",
                db(std::max(peakOf(r.L), peakOf(r.R))), strongest(r.L, 44100, 16384, 200, 600), (last - up) / kRate,
                finite(r.L) && finite(r.R));

    std::printf("\n== the plenum: every stop and coupler on manual I and the pedal, a four-note chord ==\n");
    Rig f;
    for (int i = AeolusNode::kFirstElement; i < f.node.numParams(); ++i) {
        const char* n = f.node.paramName(i);
        if ((n[0] == 'I' && n[1] == ' ') || (n[0] == 'P' && n[1] == ' ')) f.node.setParam(i, 1.0f);
    }
    for (int n : {48, 55, 60, 64}) f.on(n);
    f.seconds(2.0);
    std::printf("peak %.1f dBFS, finite %d\n", db(std::max(peakOf(f.L), peakOf(f.R))), finite(f.L) && finite(f.R));
    double ms = 0; for (int i = 0; i < 400; ++i) ms += f.run(false);
    std::printf("cost: %.4f ms per 128-frame block (laptop)\n", ms / 400);

    std::printf("\n== the pedal: MANUAL to P, Subbass 16, C2 (65.4 Hz) ==\n");
    Rig p;
    p.set("I Principal 8", 0.0f); p.set("P Subbass 16", 1.0f); p.set("Manual", 3.0f);
    p.on(36); p.seconds(2.0);
    std::printf("peak %.1f dBFS, strongest %.2f Hz\n", db(peakOf(p.L)), strongest(p.L, 44100, 32768, 30, 200));

    std::printf("\n== every instrument, as a new organ draws it: middle C ==\n");
    for (int k = 0; k < aeolus::instrumentCount(); ++k) {
        Rig x;
        auto t0 = std::chrono::steady_clock::now();
        x.node.setInstrument(aeolus::instrumentName(k));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        while (x.node.building()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const double built = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        x.seconds(0.1);   // the hand-over
        x.L.clear(); x.R.clear();
        x.on(60); x.seconds(2.0);
        std::printf("%-8s built in %5.2f s: peak %6.1f dBFS, strongest %.2f Hz, finite %d\n",
                    x.node.instrumentName(), built, db(std::max(peakOf(x.L), peakOf(x.R))),
                    strongest(x.L, 44100, 16384, 200, 600), finite(x.L) && finite(x.R));
    }

    { Rig i; i.seconds(0.5); double t = 0; for (int k = 0; k < 1000; ++k) t += i.run(false); std::printf("\nidle: %.5f ms/block\n", t / 1000); }
    return 0;
}
