#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include <rigalong/Gain.h>
#include <rigalong/Graph.h>
#include <rigalong/ParamQueue.h>

#include "obxf/ObxfEngine.h"

// OB-Xf as a graph node: the Oberheim-style polysynth, the open continuation
// of OB-Xd (Surge Synth Team, GPL-3-or-later). Its engine sits behind
// obxf::Engine, so this file never sees OB-Xf or the JUCE shim.
//
// A SOUND IS A PATCH BY NAME, "Category/Name", as Surge XT's are: the 493
// patches OB-Xf ships (seeded from the APK) and any .fxp in the external
// `obxf/` folder. A patch sets all 104 of OB-Xf's parameters and its mod
// matrix. The node exposes a front panel of them -- filter, envelopes, mix,
// glide, vibrato -- by OB-Xf's own streaming names and in its own 0..1 values,
// so what a song stores reads the same as what an .fxp does.
//
// LOADING: the file is read and parsed off the render thread (Rack, on a
// loader), and handed over in a single slot. The render thread applies a
// waiting patch BEFORE it drains the parameter queue, and the loader marks it
// waiting BEFORE it says it is done -- so a song's own values, which EngineRack
// sends once the instance is no longer busy, always land on top of the patch.
//
// OB-Xf renders at any rate (no resampler, unlike Plaits and Rings) and splits
// at every MIDI event here as the plugin does.

namespace rigalong {

class ObxfNode : public Node {
public:
    ObxfNode();
    ~ObxfNode() override;

    static constexpr const char* kTypeName = "OB-Xf";
    const char* typeName() const override { return kTypeName; }

    int numInputs() const override { return 1; }
    PinSpec inputPin(int) const override { return {DataType::Midi, 1, "midi"}; }
    int numOutputs() const override { return 1; }
    PinSpec outputPin(int) const override { return {DataType::Audio, 2, "out"}; }

    void prepare(double sampleRate, int maxFrames) override;
    void process(const ProcessArgs& args) override;

    // 0 is ours; the rest are OB-Xf's, by its names (kPanel in the .cpp).
    static constexpr int kLevel = 0;
    int numParams() const override;
    void setParam(int index, float value) override;
    void setParamRealtime(int index, float value) override;
    float getParam(int index) const override;
    const char* paramName(int index) const override;

    void allNotesOff() override;
    float lastRenderPeak() const override { return mLastPeak; }
    float maxRenderMs() const { return mMaxRenderMs; }
    void resetProfile() { mMaxRenderMs = 0.0f; }
    int activeVoices() const { return mVoices.load(std::memory_order_relaxed); }

    // --- patches (off the render thread) -------------------------------------
    // Reads `name` from the library and hands it to the render thread. False if
    // there is no such patch or it would not read; the current one stays.
    bool loadPatchNamed(const std::string& name);
    // The patch it has, by name ("" for OB-Xf's init sound).
    std::string currentPatchName() const;

    // A patch asked for, remembered even when the library is not up yet: the
    // rack calls applyRequested() on a loader now, and again once the library
    // has been scanned (recipe item 6: content by name, honoured late).
    void requestPatchNamed(const std::string& name);
    // Loads what was asked for until nothing newer is waiting -- the latest
    // request wins. Returns once it has what was asked for, or what was asked
    // for is not in the library (then nothing is tried again until
    // libraryChanged()).
    void applyRequested();
    bool wantsPatch() const;   // asked for something it does not have
    void libraryChanged();     // the library was scanned: a missing patch may be there now

private:
    static constexpr int kMaxPanel = 32;

    void applyParam(int index, float value);

    obxf::Engine mEngine;
    double mRate = 44100.0;
    bool mInitialised = false;

    int mNumParams = 1;
    float mParams[1 + kMaxPanel] = {};
    int mEngineIndex[1 + kMaxPanel] = {};   // our index -> OB-Xf's; -1 for Level

    // The single slot a loaded patch waits in: 0 empty, 1 being written by the
    // loader, 2 waiting for the render thread, 3 being read by it.
    std::atomic<int> mSlotState{0};
    obxf::Patch mSlot;
    mutable std::mutex mNameLock;
    std::string mCurrentName;   // what it has (guarded by mNameLock)
    std::string mWantedName;    // what was last asked for (guarded by mNameLock)
    std::string mMissingName;   // asked for and not in the library (guarded by mNameLock)

    ParamQueue<256> mQueue;
    ParamQueue<64> mRtQueue;

    std::atomic<int> mVoices{0};
    float mMaxRenderMs = 0.0f;
    float mLastPeak = 0.0f;
    SmoothedGain mGain;
};

}  // namespace rigalong
