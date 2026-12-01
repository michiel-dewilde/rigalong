#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include <rigalong/Gain.h>
#include <rigalong/Graph.h>
#include <rigalong/ParamQueue.h>

#include "aeolus/AeolusEngine.h"

// Aeolus as a graph node: Fons Adriaensen's additive pipe organ -- three
// manuals and a pedal, 49 ranks, its own space and reverb (AeolusEngine.h).
//
// THE KEYS PLAY ONE KEYBOARD, chosen by MANUAL (default I, the great organ).
// The CP-88 is one keyboard; a split across two of the organ's keyboards is two
// zones on two instances, or the couplers, which Aeolus has: "I I+II" puts
// manual II's division under manual I's keys.
//
// THE SOUND IS THE REGISTRATION: every stop, coupler and tremulant is a
// parameter, 0 or 1, by the name its group and label give it ("I Principal 8",
// "II Rohrflöte 8", "I I+II", "III Tremulant") -- what a song stores; the
// parameters are every instrument's elements together, and one the loaded
// instrument lacks does nothing. A new organ draws a principal 8' on manual I.
//
// THE PRESET IS THE INSTRUMENT: "Aeolus" (the default), "Aeolus1", "Aeolus2",
// the three organs Aeolus's stops define. Choosing one builds it; the one
// playing plays on until it is ready.
//
// THE ORGAN IS COMPUTED, NOT LOADED: every pipe's wavetable is made from the
// stop definitions at the running rate -- 6.6 s for all 49 ranks on the laptop
// -- and kept in a cache of Aeolus' own .ae1 files, so the next start reads
// them back. That happens on this node's own builder thread, at construction
// and again when prepare() brings a different rate or the stops folder
// arrives; the render thread plays silence until the organ is handed over,
// then gives it every parameter as it stands.
//
// Aeolus advances in periods of 64 frames; the node renders whole periods and
// hands them out as the graph asks, so a key lands on the next period (at most
// 1.45 ms late, as FluidSynth's 64-frame quantisation; FINDINGS 5f).

namespace rigalong {

class AeolusNode : public Node {
public:
    AeolusNode();
    ~AeolusNode() override;

    static constexpr const char* kTypeName = "Aeolus";
    const char* typeName() const override { return kTypeName; }

    int numInputs() const override { return 1; }
    PinSpec inputPin(int) const override { return {DataType::Midi, 1, "midi"}; }
    int numOutputs() const override { return 1; }
    PinSpec outputPin(int) const override { return {DataType::Audio, 2, "out"}; }

    void prepare(double sampleRate, int maxFrames) override;
    void process(const ProcessArgs& args) override;

    enum Param {
        kLevel = 0,
        kManual = 1,       // which of the organ's keyboards the keys play
        kSwell = 2,        // the swell boxes, 0..1 (times the expression pedal, CC 11)
        kReverbTime = 3,   // seconds, 2..7 (Aeolus' REVTIME)
        kReverbSize = 4,   // seconds, 0.025..0.15 (REVSIZE)
        kPosition = 5,     // -1..1 (STPOSIT)
        kFirstElement = 6, // then every stop, coupler and tremulant
    };
    int numParams() const override { return mNumParams; }
    void setParam(int index, float value) override;
    void setParamRealtime(int index, float value) override;
    float getParam(int index) const override;
    const char* paramName(int index) const override;
    ParamRange paramRange(int index) const override;
    bool paramDisplay(int index, float value, char* out, int capacity) const override;

    void allNotesOff() override;
    float lastRenderPeak() const override { return mLastPeak; }
    float maxRenderMs() const { return mMaxRenderMs; }
    void resetProfile() { mMaxRenderMs = 0.0f; }

    // Off the render thread: build (again) if the organ there is not for this
    // rate and instrument, or there is none -- the rack calls it when the stops
    // folder arrives.
    void requestBuild();
    // The instrument, by name ("Aeolus", "Aeolus1", "Aeolus2"); false if there
    // is no such one. Builds it.
    bool setInstrument(const char* name);
    const char* instrumentName() const;
    bool building() const { return mBuilding.load(std::memory_order_acquire); }

private:
    static constexpr int kMaxElements = 160;
    static constexpr int kPeriod = aeolus::Organ::kPeriod;

    void applyParam(int index, float value);
    void applyAll(aeolus::Organ& o);
    void builder();

    int mNumParams;
    float mParams[kFirstElement + kMaxElements] = {};
    double mRate = 44100.0;
    bool mInitialised = false;

    // The organ: built by the builder, handed over in mPending, played from
    // mActive (render thread only), the one it replaced left in mRetired for
    // the builder to delete -- the render thread never frees one.
    std::atomic<aeolus::Organ*> mPending{nullptr};
    aeolus::Organ* mActive = nullptr;
    std::atomic<aeolus::Organ*> mRetired{nullptr};

    std::mutex mBuildLock;            // the builder thread and what it is asked for
    std::thread mBuilder;
    std::atomic<bool> mBuilding{false};
    std::atomic<bool> mStop{false};
    std::atomic<double> mWantRate{0.0};
    std::atomic<int> mWantInstrument{0};
    double mBuiltRate = 0.0;          // builder thread only
    int mBuiltInstrument = -1;        // builder thread only

    // The keys, as the player holds them: note -> down, and held by the pedal.
    bool mDown[128] = {};
    bool mSustained[128] = {};
    bool mPedal = false;
    float mExpression = 1.0f;         // CC 11
    int mKeyboard = 0;                // the one the keys are on in the organ now

    float mOut[2][kPeriod] = {};
    int mOutPos = kPeriod;            // frames of mOut already handed out

    ParamQueue<256> mQueue;
    ParamQueue<64> mRtQueue;
    float mMaxRenderMs = 0.0f;
    float mLastPeak = 0.0f;
    SmoothedGain mGain;
};

}  // namespace rigalong
