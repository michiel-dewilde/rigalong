// Calibration (tools/hostcheck/run.sh calibrate): PlaitsNode as STRESS 30 leaves it -- 16 voices held, model 0 --
// timed per block, against the tablet's 0.140 ms (MEASUREMENTS 5e); then Rings the same way.
#include "PlaitsNode.h"
#include "RingsNode.h"
#include <chrono>
#include <cstdio>
#include <vector>
#include <xmmintrin.h>
using namespace rigalong;
template <class N> double cost(N& node, int notes, int blocks, int model, int modelParam) {
    node.prepare(44100.0, 128);
    node.setParam(modelParam, model);
    std::vector<float> buf(256); MidiBuffer midi;
    for (int i = 0; i < notes; ++i) midi.push({0, 0x90, uint8_t(21 + ((21 + i * 3) % 87)), uint8_t(40 + ((21 * 7 + i * 11) % 80))});
    auto run = [&] {
        AudioPort out; out.data = buf.data(); out.width = 2; out.mStride = 128;
        const MidiBuffer* in[1] = {&midi};
        ProcessArgs a; a.numFrames = 128; a.audioOut = &out; a.numAudioOut = 1; a.midiIn = in; a.numMidiIn = 1;
        auto t0 = std::chrono::steady_clock::now(); node.process(a);
        midi.clear();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    for (int i = 0; i < 517; ++i) { run(); if (i == 0 || i == 100 || i == 516) std::printf("  [warm-up block %d: live %d]\n", i, node.activeVoices()); }
    double ms = 0; for (int i = 0; i < blocks; ++i) ms += run();
    return ms / blocks;
}
int main() {
    _mm_setcsr(_mm_getcsr() | 0x8040);
    // The cost first, then the count: as two printf arguments their order is unspecified,
    // and the count read before the run said "live 0".
    { PlaitsNode p; const double ms = cost(p, 30, 400, 0, PlaitsNode::kEngine);
      std::printf("Plaits, STRESS 30 (16 held, VIRTUAL ANALOG): %.4f ms/block  live %d   (tablet: 0.140)\n", ms, p.activeVoices()); }
    for (int m = 0; m < RingsNode::kNumModels; ++m) {
        RingsNode r; double ms = cost(r, 30, 400, m, RingsNode::kModel);
        std::printf("Rings %-20s STRESS 30: %.4f ms/block  live %d\n", RingsNode::modelName(m), ms, r.activeVoices());
    }
}
