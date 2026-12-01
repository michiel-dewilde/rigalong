#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rigalong/Gain.h>
#include <rigalong/Graph.h>
#include <rigalong/ParamQueue.h>

// amsynth as a graph node: Nick Dowell's two-oscillator analogue-modelling
// subtractive synth (GPL-2-or-later, so it combines with this project's GPL-3),
// with its own distortion and freeverb in the voice path.
//
// Only amsynth's DSP is built -- VoiceAllocationUnit and what it renders with.
// Its Synthesizer, PresetController, configuration and filesystem code are not:
// they find their folders through $HOME and XDG and write a default bank on
// first use, none of which belongs on a stage tablet. Instead the node owns an
// amsynth Preset that the voice allocator observes, and banks are read here.
//
// A SOUND IS A PRESET BY NAME, "Bank/Preset" -- the bank file's name without
// its extension, and the preset's own; a name repeated inside one bank gets
// " (2)", " (3)" in file order. The 28 banks amsynth ships (3,482 presets) come
// from the APK; .bank files in the external `amsynth/` folder are searched
// first. Every one of amsynth's 41 parameters is on the panel, by amsynth's own
// names and in its own values, as a .bank file has them.
//
// Loading, the slot and the order on the render thread are OB-Xf's (ObxfNode.h):
// a preset waiting is applied before the parameter queue is drained, so a
// song's own values always land on top of it.

class VoiceAllocationUnit;
class Preset;

namespace rigalong {

namespace amsynth {
constexpr int kMaxParams = 64;
struct PresetValues {
    float values[kMaxParams] = {};
};
// The library: every preset of every .bank under `dirs`, by name; the first
// folder wins for a name. Built on a loader, read by anyone.
void scanBanks(const std::vector<std::string>& dirs);
std::vector<std::string> presetNames();
// Reads one preset off its bank. False if there is no such preset.
bool readPreset(const std::string& name, PresetValues& out);
int paramCount();
const char* paramName(int index);     // amsynth's own: "filter_cutoff"
}  // namespace amsynth

class AmsynthNode : public Node {
public:
    AmsynthNode();
    ~AmsynthNode() override;

    static constexpr const char* kTypeName = "amsynth";
    const char* typeName() const override { return kTypeName; }

    int numInputs() const override { return 1; }
    PinSpec inputPin(int) const override { return {DataType::Midi, 1, "midi"}; }
    int numOutputs() const override { return 1; }
    PinSpec outputPin(int) const override { return {DataType::Audio, 2, "out"}; }

    void prepare(double sampleRate, int maxFrames) override;
    void process(const ProcessArgs& args) override;

    // 0 is ours; 1.. are amsynth's parameters in its own order.
    static constexpr int kLevel = 0;
    int numParams() const override;
    void setParam(int index, float value) override;
    void setParamRealtime(int index, float value) override;
    float getParam(int index) const override;
    const char* paramName(int index) const override;
    ParamRange paramRange(int index) const override;

    void allNotesOff() override;
    float lastRenderPeak() const override { return mLastPeak; }
    float maxRenderMs() const { return mMaxRenderMs; }
    void resetProfile() { mMaxRenderMs = 0.0f; }

    // --- presets (off the render thread), as ObxfNode's patches ---------------
    bool loadPresetNamed(const std::string& name);
    std::string currentPresetName() const;
    void requestPresetNamed(const std::string& name);
    void applyRequested();
    bool wantsPreset() const;
    void libraryChanged();

private:
    void applyParam(int index, float value);

    std::unique_ptr<VoiceAllocationUnit> mVoices;
    std::unique_ptr<Preset> mPreset;     // what the voices observe
    double mRate = 44100.0;
    bool mInitialised = false;

    int mNumParams = 1;
    float mParams[1 + amsynth::kMaxParams] = {};

    std::atomic<int> mSlotState{0};     // 0 empty, 1 writing, 2 waiting, 3 reading
    amsynth::PresetValues mSlot;
    mutable std::mutex mNameLock;
    std::string mCurrentName, mWantedName, mMissingName;   // guarded by mNameLock

    ParamQueue<256> mQueue;
    ParamQueue<64> mRtQueue;

    float mMaxRenderMs = 0.0f;
    float mLastPeak = 0.0f;
    SmoothedGain mGain;
};

}  // namespace rigalong
