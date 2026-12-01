#include "ObxfNode.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <thread>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "rigalong-obxf", __VA_ARGS__)
#else
#define LOGI(...) ((void)0)
#endif

namespace {
inline double nowSec() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

// The front panel: what a player reaches for on an OB-X, by OB-Xf's streaming
// names. A patch sets all 104; these are the ones a song may set over it.
// Never rename one -- a song stores the name.
const char* const kPanel[] = {
    "FilterCutoff", "FilterResonance", "FilterEnvAmount",
    "FilterEnvAttack", "FilterEnvDecay", "FilterEnvSustain", "FilterEnvRelease",
    "AmpEnvAttack", "AmpEnvDecay", "AmpEnvSustain", "AmpEnvRelease",
    "Osc2Detune", "OscBrightness", "Osc1Mix", "Osc2Mix", "NoiseMix",
    "Portamento", "UnisonDetune", "VibratoRate", "LFO1Rate",
    "VelToAmpEnv", "VelToFilterEnv",
};
constexpr int kPanelSize = static_cast<int>(sizeof(kPanel) / sizeof(kPanel[0]));

// OB-Xf's patches are hot: a four-note chord at velocity 100 peaks at a median
// of -5.9 dBFS across the 493, and 19 of them pass 0 dBFS (up to +5.2) -- host
// check, LOG 2026-12-01. Half takes the median to about -12 and the hottest
// under 0, where Plaits and Rings sit; the song's level does the rest.
constexpr float kHeadroom = 0.5f;

// The slot's states (ObxfNode.h).
enum : int { kEmpty = 0, kWriting = 1, kWaiting = 2, kReading = 3 };
}  // namespace

namespace rigalong {

ObxfNode::ObxfNode() {
    static_assert(kPanelSize <= kMaxPanel, "kMaxPanel is too small for the panel");
    mParams[kLevel] = 1.0f;
    mEngineIndex[kLevel] = -1;
    mNumParams = 1;
    for (int k = 0; k < kPanelSize; ++k) {
        const int e = obxf::paramIndex(kPanel[k]);
        if (e < 0) {
            LOGI("OB-Xf has no parameter %s -- left off the panel", kPanel[k]);
            continue;
        }
        mEngineIndex[mNumParams] = e;
        mParams[mNumParams] = obxf::paramDefault(e);
        ++mNumParams;
    }
}

ObxfNode::~ObxfNode() = default;

int ObxfNode::numParams() const { return mNumParams; }

const char* ObxfNode::paramName(int i) const {
    if (i == kLevel) return "Level";
    return i > 0 && i < mNumParams ? obxf::paramId(mEngineIndex[i]) : "";
}

void ObxfNode::prepare(double sampleRate, int maxFrames) {
    mRate = sampleRate > 0 ? sampleRate : 44100.0;
    mGain.prepare(mRate, mParams[kLevel] * kHeadroom);
    mEngine.setSampleRate(static_cast<float>(mRate));
    // The panel as it stands, over the defaults setSampleRate put on.
    for (int i = 1; i < mNumParams; ++i) mEngine.setParam(mEngineIndex[i], mParams[i]);
    mInitialised = true;
}

// --------------------------------------------------------------------- params

void ObxfNode::setParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mQueue.push(i, v);
}

void ObxfNode::setParamRealtime(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mRtQueue.push(i, v);
}

float ObxfNode::getParam(int i) const {
    return i >= 0 && i < mNumParams ? mParams[i] : 0.0f;
}

void ObxfNode::applyParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    if (i != kLevel) mEngine.setParam(mEngineIndex[i], v);
}

// -------------------------------------------------------------------- patches

bool ObxfNode::loadPatchNamed(const std::string& name) {
    const std::string path = obxf::patchPath(name);
    if (path.empty()) {
        LOGI("no OB-Xf patch '%s'", name.c_str());
        return false;
    }
    obxf::Patch patch;
    std::string error;
    if (!obxf::readPatch(path, patch, &error)) {
        LOGI("OB-Xf patch '%s' would not read: %s", name.c_str(), error.c_str());
        return false;
    }
    // Into the slot: from empty, or over a patch still waiting (the newer one
    // wins); never while the render thread is copying out of it.
    for (;;) {
        int s = mSlotState.load(std::memory_order_acquire);
        if (s == kReading || s == kWriting) { std::this_thread::yield(); continue; }
        if (mSlotState.compare_exchange_weak(s, kWriting, std::memory_order_acq_rel)) break;
    }
    mSlot = patch;
    {
        std::lock_guard<std::mutex> lock(mNameLock);
        mCurrentName = name;
        if (mMissingName == name) mMissingName.clear();
    }
    mSlotState.store(kWaiting, std::memory_order_release);
    return true;
}

std::string ObxfNode::currentPatchName() const {
    std::lock_guard<std::mutex> lock(mNameLock);
    return mCurrentName;
}

void ObxfNode::requestPatchNamed(const std::string& name) {
    std::lock_guard<std::mutex> lock(mNameLock);
    mWantedName = name;
}

bool ObxfNode::wantsPatch() const {
    std::lock_guard<std::mutex> lock(mNameLock);
    return !mWantedName.empty() && mWantedName != mCurrentName && mWantedName != mMissingName;
}

void ObxfNode::libraryChanged() {
    std::lock_guard<std::mutex> lock(mNameLock);
    mMissingName.clear();
}

void ObxfNode::applyRequested() {
    for (;;) {
        std::string want;
        {
            std::lock_guard<std::mutex> lock(mNameLock);
            if (mWantedName.empty() || mWantedName == mCurrentName || mWantedName == mMissingName) return;
            want = mWantedName;
        }
        if (!loadPatchNamed(want)) {
            // Not in the library (yet): remembered, and tried again when the
            // library is scanned -- not again and again before then.
            std::lock_guard<std::mutex> lock(mNameLock);
            mMissingName = want;
        }
    }
}

void ObxfNode::allNotesOff() {
    // From the gate, between blocks (Rack::updateGates): voices off, tails cut.
    mEngine.allSoundOff();
}

// --------------------------------------------------------------------- render

void ObxfNode::process(const ProcessArgs& args) {
    if (args.numAudioOut < 1) return;
    const AudioPort& out = args.audioOut[0];
    float* outL = out.channel(0);
    float* outR = out.width > 1 ? out.channel(1) : nullptr;
    const int n = args.numFrames;
    if (!mInitialised) {
        std::fill_n(outL, n, 0.0f);
        if (outR) std::fill_n(outR, n, 0.0f);
        return;
    }
    const double t0 = nowSec();

    // A waiting patch FIRST, then the queues: a value a song sent after the
    // patch was loaded lands on top of it (ObxfNode.h).
    int s = kWaiting;
    if (mSlotState.compare_exchange_strong(s, kReading, std::memory_order_acq_rel)) {
        mEngine.applyPatch(mSlot);
        for (int i = 1; i < mNumParams; ++i) mParams[i] = mSlot.values[mEngineIndex[i]];
        mSlotState.store(kEmpty, std::memory_order_release);
    }
    mQueue.drain([this](int i, float v) { applyParam(i, v); });
    mRtQueue.drain([this](int i, float v) { applyParam(i, v); });

    mEngine.beginBlock(args.tempo > 0 ? args.tempo : 120.0, n, mRate);

    // OB-Xf wants a right channel to write; a mono port gets a scratch one.
    float scratchR[512];
    float* right = outR ? outR : (n <= 512 ? scratchR : outL);

    int done = 0;
    auto renderTo = [&](int upto) {
        if (upto > done) mEngine.render(outL + done, right + done, upto - done);
        done = std::max(done, upto);
    };
    if (args.numMidiIn > 0 && args.midiIn[0] != nullptr) {
        const MidiBuffer& midi = *args.midiIn[0];
        for (int k = 0; k < midi.size(); ++k) {
            const MidiEvent& e = midi[k];
            renderTo(std::min(static_cast<int>(e.frame), n));
            switch (e.status & 0xf0) {
                case 0x80: mEngine.noteOff(e.data1); break;
                case 0x90:
                    if (e.data2 == 0) mEngine.noteOff(e.data1);
                    else mEngine.noteOn(e.data1, static_cast<float>(e.data2) / 127.0f);
                    break;
                case 0xB0:
                    switch (e.data1) {
                        case 1: mEngine.modWheel(static_cast<float>(e.data2) / 127.0f); break;
                        case 64: mEngine.sustain(e.data2 >= 64); break;
                        case 120: mEngine.allSoundOff(); break;
                        case 123: mEngine.allNotesOff(); break;
                        default: break;
                    }
                    break;
                // 0xC0 dropped, as everywhere: the CP-88 sends a program change
                // on every voice change of its own.
                case 0xE0:
                    mEngine.pitchBend((static_cast<float>((static_cast<int>(e.data2) << 7) | e.data1) - 8192.0f) / 8192.0f);
                    break;
                default: break;
            }
        }
    }
    renderTo(n);
    if (!outR && right != outL) for (int i = 0; i < n; ++i) outL[i] = 0.5f * (outL[i] + right[i]);

    mLastPeak = blockPeak(outL, n, outR ? blockPeak(outR, n) : 0.0f);
    mGain.apply(outL, outR, n, mParams[kLevel] * kHeadroom);
    mVoices.store(mEngine.activeVoices(), std::memory_order_relaxed);

    const auto ms = static_cast<float>((nowSec() - t0) * 1000.0);
    if (ms > mMaxRenderMs) mMaxRenderMs = ms;
}

}  // namespace rigalong
