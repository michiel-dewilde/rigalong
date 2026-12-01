#pragma once

#include <cstdint>
#include <memory>

#include <rigalong/Gain.h>
#include <rigalong/Graph.h>
#include <rigalong/ParamQueue.h>

// Mutable Instruments Rings as a graph node: the resonator -- a modal body,
// sympathetic strings, an inharmonic string, and the 1.1 firmware's FM voice,
// chords and string-with-reverb -- played from the keys.
//
// THE MODULE HAS NO GATE, NO NOTE-OFF AND NO VELOCITY. A trigger strums the
// next of at most four voices, the old one rings on, and DAMPING alone says how
// long anything sounds. That is the instrument on a rack; on a keyboard it
// would mean four notes and keys that do nothing when let go. So this node
// plays it as a keyboard instrument while keeping each voice exactly the
// module's (LOG 2026-12-01):
//
// * ONE rings::Part PER VOICE, each at polyphony 1. The module shares 64 modes
//   between its voices (`64 / polyphony - 4`); one voice per Part gets all 60,
//   the full resolution, for every key.
// * RELEASE: when a key goes up (and the pedal is not down) that voice's
//   DAMPING drops toward zero. Rings recomputes its filters from DAMPING every
//   24 samples, so this shortens the ring at once and without a click. At 0 a
//   key-up does nothing: the module's own behaviour.
// * VELOCITY scales the voice. The resonators are linear, so scaling the
//   output is scaling the strike; and the VELOCITY knob also opens BRIGHTNESS
//   with it, which is what a harder strike does to a real body.
//
// The pitch goes in as the TONIC with the note at 0, so everything Rings tunes
// relative to the note -- the sympathetic strings, the chords -- is built on
// the key played.
//
// Rings runs at a compile-time 48 kHz (`kSampleRate` in rings/dsp/dsp.h), like
// Plaits, so the voices are summed at 48 kHz and ONE resampler converts the
// mix. The module's two outputs, ODD and EVEN (the two sets of modes, or two
// pickups on a string), are a stereo pair here as they are on the panel;
// WIDTH narrows them to mono.

namespace rigalong {

struct RingsImpl;   // the Parts, their reverb buffers and the resampler

class RingsNode : public Node {
public:
    RingsNode();
    ~RingsNode() override;

    // What a song stores as the node's kind, and how the app asks for one.
    static constexpr const char* kTypeName = "Rings";
    const char* typeName() const override { return kTypeName; }

    int numInputs() const override { return 1; }
    PinSpec inputPin(int) const override { return {DataType::Midi, 1, "midi"}; }
    int numOutputs() const override { return 1; }
    PinSpec outputPin(int) const override { return {DataType::Audio, 2, "out"}; }

    void prepare(double sampleRate, int maxFrames) override;
    void process(const ProcessArgs& args) override;

    // The names (paramName) are what a song stores: never rename one.
    enum Param {
        kLevel = 0,
        kModel = 1,        // 0..5, rings::ResonatorModel
        kStructure = 2,    // 0..1, the STRUCTURE knob (the chord, in CHORDS)
        kBrightness = 3,   // 0..1
        kDamping = 4,      // 0..1: how long a voice rings while its key is held
        kPosition = 5,     // 0..1: where the body is struck / the string plucked
        kRelease = 6,      // 0..1: how much a key-up damps (0: not at all)
        kVelocity = 7,     // 0..1: how far velocity opens BRIGHTNESS
        kWidth = 8,        // 0..1: ODD/EVEN as a stereo pair (1) or mono (0)
        kTranspose = 9,    // semitones, -24..24
        kBendRange = 10,   // semitones, 0..12
        kModDepth = 11,    // mod wheel -> BRIGHTNESS, 0..1
        kNumParams = 12,
    };

    static constexpr int kNumModels = 6;
    static const char* modelName(int index);

    int numParams() const override { return kNumParams; }
    void setParam(int index, float value) override;
    void setParamRealtime(int index, float value) override;
    float getParam(int index) const override;
    const char* paramName(int index) const override;
    ParamRange paramRange(int i) const override {
        switch (i) {
            case kModel: return {0, kNumModels - 1, true};
            case kTranspose: return {-24, 24, true};
            case kBendRange: return {0, 12, true};
            default: return {};
        }
    }
    bool paramDisplay(int index, float value, char* out, int capacity) const override;

    float maxRenderMs() const { return mMaxRenderMs; }
    void resetProfile() { mMaxRenderMs = 0.0f; }
    int activeVoices() const;
    void allNotesOff() override { panic(); }
    float lastRenderPeak() const override { return mLastPeak; }

    // Polyphony. A Part is about 110 kB plus a 64 kB reverb buffer, so memory
    // is not the limit; CPU is. MEASURED ON THE TABLET (2026-12-01, STRESS 30,
    // the worst block): 12 voices cost 1.5-2.1 ms of a 4 ms block on the 48 kHz
    // speaker path -- about 1.0-1.4 ms of the stage's 2.9 ms, a third to a half,
    // for one instrument (CHORDS and the strings dearest, then MODAL). Eight is
    // two thirds of that, and twice what the module itself plays.
    static constexpr int kMaxVoices = 8;

private:
    // rings::kMaxBlockSize. Not ours to choose: the note filter and the
    // parameter interpolators advance once per call and are scaled by it.
    static constexpr int kSubBlock = 24;

    void noteOn(int midiNote, int velocity);
    void noteOff(int midiNote);
    void releaseSustained();
    void panic();
    int chooseVoice(int midiNote);
    void applyParam(int index, float value);
    void renderSubBlock();
    bool anyVoiceLive() const;

    std::unique_ptr<RingsImpl> mImpl;

    double mRate = 44100.0;
    bool mInitialised = false;
    float mParams[kNumParams] = {};
    bool mSustain = false;

    // As in PlaitsNode: once quiet for a few blocks, stop feeding the
    // resampler silence, and re-sync it on the way back in.
    static constexpr int kBlocksBeforeIdle = 8;
    int mSilentBlocks = 0;
    bool mResamplerIdle = false;
    float mBend = 0.0f;       // -1..1
    float mModWheel = 0.0f;   // 0..1
    uint32_t mVoiceTick = 0;

    ParamQueue<256> mQueue;
    // Filled and drained by the render thread alone (setParamRealtime).
    ParamQueue<64> mRtQueue;

    float mMaxRenderMs = 0.0f;
    float mLastPeak = 0.0f;   // before this node's level: see Node::lastRenderPeak
    SmoothedGain mGain;
};

}  // namespace rigalong
