// Host check of RingsNode (tools/hostcheck/run.sh rings): plays it as the graph would, measures what comes out.
#include "RingsNode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>
#include <xmmintrin.h>

using namespace rigalong;

static constexpr int kBlock = 128;
static constexpr double kRate = 44100.0;

struct Rig {
    RingsNode node;
    std::vector<float> buf = std::vector<float>(2 * kBlock);
    MidiBuffer midi;
    std::vector<float> L, R;   // everything rendered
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
        if (keep) {
            L.insert(L.end(), buf.begin(), buf.begin() + kBlock);
            R.insert(R.end(), buf.begin() + kBlock, buf.end());
        }
        return ms;
    }
    void block() { run(true); }
    double timed() { return run(false); }
    void seconds(double s) { for (int i = 0; i < int(s * kRate / kBlock); ++i) block(); }
    void on(int n, int v) { midi.push({0, 0x90, uint8_t(n), uint8_t(v)}); }
    void off(int n) { midi.push({0, 0x80, uint8_t(n), 0}); }
    void cc(int c, int v) { midi.push({0, 0xB0, uint8_t(c), uint8_t(v)}); }
    void set(int p, float v) { node.setParam(p, v); }
};

static float peakOf(const std::vector<float>& a, size_t from, size_t to) {
    float p = 0; for (size_t i = from; i < to && i < a.size(); ++i) p = std::max(p, std::fabs(a[i])); return p;
}
static double db(double x) { return x > 0 ? 20 * std::log10(x) : -999; }

// Strongest partial between lo and hi Hz, by a plain DFT over `n` samples from `from`.
static double strongest(const std::vector<float>& a, size_t from, size_t n, double lo, double hi) {
    double best = 0, bestF = 0;
    for (double f = lo; f <= hi; f += 0.25) {
        double re = 0, im = 0, w = 2 * M_PI * f / kRate;
        for (size_t i = 0; i < n; ++i) {
            double win = 0.5 - 0.5 * std::cos(2 * M_PI * i / (n - 1));
            re += a[from + i] * win * std::cos(w * i); im += a[from + i] * win * std::sin(w * i);
        }
        double m = re * re + im * im;
        if (m > best) { best = m; bestF = f; }
    }
    return bestF;
}

// Seconds from `from` until the signal stays below -80 dBFS for good.
static double tailTo80(const std::vector<float>& L, const std::vector<float>& R, size_t from) {
    size_t last = from;
    for (size_t i = from; i < L.size(); ++i) if (std::fabs(L[i]) > 1e-4f || std::fabs(R[i]) > 1e-4f) last = i;
    return (last - from) / kRate;
}

int main(int argc, char** argv) {
    // As the device's audio thread runs (FPCR.FZ, Denormals.h): denormals flushed.
    _mm_setcsr(_mm_getcsr() | 0x8040);
    const bool quick = argc > 1;

    std::printf("== one middle C (261.63 Hz), velocity 100, held 1 s, per model ==\n");
    for (int m = 0; m < RingsNode::kNumModels; ++m) {
        Rig r; r.set(RingsNode::kModel, m);
        r.on(60, 100); r.seconds(1.0);
        size_t up = r.L.size();
        r.off(60); r.seconds(6.0);
        double f = quick ? 0 : strongest(r.L, 4410, 8192, 100, 600);
        std::printf("%-20s peak %6.1f dBFS  strongest %7.2f Hz  tail after key-up %.2f s  live at end %d\n",
                    RingsNode::modelName(m), db(std::max(peakOf(r.L, 0, up), peakOf(r.R, 0, up))), f,
                    tailTo80(r.L, r.R, up), r.node.activeVoices());
    }

    std::printf("\n== RELEASE: middle C, key up after 0.3 s, tail to -80 dBFS (8 s max) ==\n");
    for (int m = 0; m < RingsNode::kNumModels; ++m) {
        std::printf("%-20s", RingsNode::modelName(m));
        for (float rel : {0.0f, 0.3f, 0.6f, 1.0f}) {
            Rig r; r.set(RingsNode::kModel, m); r.set(RingsNode::kRelease, rel);
            r.on(60, 100); r.seconds(0.3);
            size_t up = r.L.size();
            r.off(60); r.seconds(8.0);
            std::printf("  R%.1f %5.2f s", rel, tailTo80(r.L, r.R, up));
        }
        std::printf("\n");
    }
    {
        Rig r; r.cc(64, 127); r.on(60, 100); r.seconds(0.3);
        r.off(60); r.seconds(1.0);
        size_t pedal = r.L.size(); r.cc(64, 0); r.seconds(6.0);
        std::printf("pedal down: level 1 s after key-up %.1f dBFS; tail after pedal-up %.2f s\n",
                    db(peakOf(r.L, pedal - 4410, pedal)), tailTo80(r.L, r.R, pedal));
    }

    std::printf("\n== VELOCITY: MODAL, middle C ==\n");
    for (int v : {20, 64, 100, 127}) {
        Rig r; r.on(60, v); r.seconds(0.5);
        std::printf("velocity %3d: peak %6.1f dBFS\n", v, db(peakOf(r.L, 0, r.L.size())));
    }

    std::printf("\n== HEADROOM: velocity 100, every model: 4-note chord / 10-note cluster at 127 ==\n");
    for (int m = 0; m < RingsNode::kNumModels; ++m) {
        Rig r; r.set(RingsNode::kModel, m);
        for (int n : {48, 55, 60, 64}) r.on(n, 100);
        r.seconds(1.0);
        Rig c; c.set(RingsNode::kModel, m);
        for (int n = 55; n < 65; ++n) c.on(n, 127);
        c.seconds(1.0);
        std::printf("%-20s chord %6.1f dBFS   cluster %6.1f dBFS\n", RingsNode::modelName(m),
                    db(std::max(peakOf(r.L, 0, r.L.size()), peakOf(r.R, 0, r.R.size()))),
                    db(std::max(peakOf(c.L, 0, c.L.size()), peakOf(c.R, 0, c.R.size()))));
    }

    std::printf("\n== COST per %d-frame block (budget 2.902 ms), this laptop, -O2, denormals flushed ==\n", kBlock);
    for (int m = 0; m < RingsNode::kNumModels; ++m) {
        for (int voices : {1, 12}) {
            Rig r; r.set(RingsNode::kModel, m); r.set(RingsNode::kDamping, 1.0f);
            for (int k = 0; k < voices; ++k) r.on(48 + 2 * k, 100);
            r.seconds(0.2);
            const int blocks = 400;
            double ms = 0; for (int i = 0; i < blocks; ++i) ms += r.timed();
            std::printf("%-20s %2d voices: %.4f ms/block (live %d)\n", RingsNode::modelName(m), voices, ms / blocks, r.node.activeVoices());
        }
    }
    {
        Rig r; r.seconds(0.5);
        double ms = 0; for (int i = 0; i < 1000; ++i) ms += r.timed();
        std::printf("idle: %.5f ms/block\n", ms / 1000);
    }

    if (!quick) {
        std::printf("\n== CHORDS follow the key: strongest partial of C4 and G4 ==\n");
        for (int n : {60, 67}) {
            Rig r; r.set(RingsNode::kModel, 4); r.on(n, 100); r.seconds(1.0);
            std::printf("note %d: strongest %.2f Hz (key %.2f Hz)\n", n, strongest(r.L, 4410, 8192, 60, 1200),
                        440.0 * std::pow(2.0, (n - 69) / 12.0));
        }
    }
    return 0;
}
