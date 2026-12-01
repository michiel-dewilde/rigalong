#include "AeolusNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "rigalong-aeolus", __VA_ARGS__)
#else
#define LOGI(...) ((void)0)
#endif

namespace {
inline double nowSec() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

const char* const kFixedNames[] = {"Level", "Manual", "Swell", "Reverb Time", "Reverb Size", "Position"};
static_assert(sizeof(kFixedNames) / sizeof(kFixedNames[0]) == rigalong::AeolusNode::kFirstElement,
              "the fixed parameters and their names have drifted apart");

// Measured: I Principal 8 alone peaks at -19.5 dBFS on middle C, and the
// plenum of manual I and the pedal on a four-note chord at -5.1 -- with manuals
// II and III coupled in on top it would pass 0 (host check, LOG 2026-12-01).
// 0.6 keeps the full organ under it; a single stop sits near -24.
constexpr float kHeadroom = 0.6f;
}  // namespace

namespace rigalong {

AeolusNode::AeolusNode() {
    mNumParams = kFirstElement + std::min(aeolus::elementCount(), static_cast<int>(kMaxElements));
    mParams[kLevel] = 1.0f;
    mParams[kManual] = static_cast<float>(aeolus::defaultKeyboard());
    mParams[kSwell] = 1.0f;
    mParams[kReverbTime] = 4.0f;    // Aeolus' own defaults (Audio::init_audio)
    mParams[kReverbSize] = 0.075f;
    mParams[kPosition] = 0.5f;
    for (int i = kFirstElement; i < mNumParams; ++i)
        mParams[i] = aeolus::elementDefault(i - kFirstElement) ? 1.0f : 0.0f;
    mKeyboard = aeolus::defaultKeyboard();
}

AeolusNode::~AeolusNode() {
    mStop.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mBuildLock);
        if (mBuilder.joinable()) mBuilder.join();
    }
    delete mPending.exchange(nullptr);
    delete mRetired.exchange(nullptr);
    delete mActive;
}

const char* AeolusNode::paramName(int i) const {
    if (i >= 0 && i < kFirstElement) return kFixedNames[i];
    return i < mNumParams ? aeolus::elementName(i - kFirstElement) : "";
}

ParamRange AeolusNode::paramRange(int i) const {
    switch (i) {
        case kManual: return {0.0f, static_cast<float>(aeolus::keyboardCount() - 1), true};
        case kReverbTime: return {2.0f, 7.0f, false};
        case kReverbSize: return {0.025f, 0.15f, false};
        case kPosition: return {-1.0f, 1.0f, false};
        default: return i >= kFirstElement && i < mNumParams ? ParamRange{0.0f, 1.0f, true} : ParamRange{};
    }
}

bool AeolusNode::paramDisplay(int i, float v, char* out, int capacity) const {
    if (capacity <= 0) return false;
    if (i == kManual) {
        std::snprintf(out, static_cast<size_t>(capacity), "%s", aeolus::keyboardLabel(static_cast<int>(std::lround(v))));
        return true;
    }
    if (i >= kFirstElement && i < mNumParams) {
        std::snprintf(out, static_cast<size_t>(capacity), "%s", v >= 0.5f ? "on" : "off");
        return true;
    }
    return false;
}

void AeolusNode::prepare(double sampleRate, int maxFrames) {
    mRate = sampleRate > 0 ? sampleRate : 44100.0;
    mGain.prepare(mRate, mParams[kLevel] * kHeadroom);
    mOutPos = kPeriod;
    mInitialised = true;
    mWantRate.store(mRate, std::memory_order_release);
    requestBuild();
}

// -------------------------------------------------------------- the builder

bool AeolusNode::setInstrument(const char* name) {
    const int i = aeolus::instrumentIndex(name);
    if (i < 0) return false;
    if (mWantInstrument.exchange(i, std::memory_order_acq_rel) != i) requestBuild();
    return true;
}

const char* AeolusNode::instrumentName() const {
    return aeolus::instrumentName(mWantInstrument.load(std::memory_order_acquire));
}

void AeolusNode::requestBuild() {
    if (mWantRate.load(std::memory_order_acquire) <= 0.0) return;   // not prepared yet
    std::lock_guard<std::mutex> lock(mBuildLock);
    if (mBuilding.exchange(true, std::memory_order_acq_rel)) return;   // the running one looks again
    if (mBuilder.joinable()) mBuilder.join();
    mBuilder = std::thread([this] { builder(); });
}

void AeolusNode::builder() {
    for (;;) {
        const double rate = mWantRate.load(std::memory_order_acquire);
        const int instrument = mWantInstrument.load(std::memory_order_acquire);
        if (mStop.load(std::memory_order_acquire)) break;
        if ((rate != mBuiltRate || instrument != mBuiltInstrument) && aeolus::foldersSet()) {
            const double t0 = nowSec();
            std::string error;
            auto organ = aeolus::Organ::build(instrument, static_cast<float>(rate), &error);
            if (organ) {
                mBuiltRate = rate;
                mBuiltInstrument = instrument;
                // The one the last hand-over retired goes BEFORE this one is
                // offered, so the render thread always finds mRetired empty.
                delete mRetired.exchange(nullptr, std::memory_order_acq_rel);
                delete mPending.exchange(organ.release(), std::memory_order_acq_rel);   // one never taken
                LOGI("organ %s built at %.0f Hz in %.2f s", aeolus::instrumentName(instrument), rate, nowSec() - t0);
            } else {
                LOGI("organ not built: %s", error.c_str());
            }
        }
        delete mRetired.exchange(nullptr, std::memory_order_acq_rel);
        mBuilding.store(false, std::memory_order_release);
        // Asked for another rate (or the folders came) while building? Go again.
        const bool again = (mWantRate.load(std::memory_order_acquire) != mBuiltRate ||
                            mWantInstrument.load(std::memory_order_acquire) != mBuiltInstrument) &&
                           aeolus::foldersSet() && !mStop.load(std::memory_order_acquire);
        if (!again || mBuilding.exchange(true, std::memory_order_acq_rel)) break;
    }
}

// --------------------------------------------------------------------- params

void AeolusNode::setParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mQueue.push(i, v);
}

void AeolusNode::setParamRealtime(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mRtQueue.push(i, v);
}

float AeolusNode::getParam(int i) const { return i >= 0 && i < mNumParams ? mParams[i] : 0.0f; }

void AeolusNode::applyParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    aeolus::Organ* o = mActive;
    if (o == nullptr) return;        // the whole set goes on when the organ arrives (applyAll)
    switch (i) {
        case kLevel: break;
        case kManual: {
            // The keys move to the other keyboard: what is held goes off where it was.
            o->allKeysOff();
            std::fill(std::begin(mDown), std::end(mDown), false);
            std::fill(std::begin(mSustained), std::end(mSustained), false);
            mKeyboard = std::clamp(static_cast<int>(std::lround(v)), 0, aeolus::keyboardCount() - 1);
            break;
        }
        case kSwell: o->setSwell(std::clamp(v, 0.0f, 1.0f) * mExpression); break;
        case kReverbTime:
        case kReverbSize: o->setReverb(mParams[kReverbSize], mParams[kReverbTime]); break;
        case kPosition: o->setPosition(mParams[kPosition]); break;
        default: o->setElement(i - kFirstElement, v >= 0.5f); break;
    }
}

void AeolusNode::applyAll(aeolus::Organ& o) {
    for (int i = kFirstElement; i < mNumParams; ++i) if (mParams[i] >= 0.5f) o.setElement(i - kFirstElement, true);
    o.setSwell(std::clamp(mParams[kSwell], 0.0f, 1.0f) * mExpression);
    o.setReverb(mParams[kReverbSize], mParams[kReverbTime]);
    o.setPosition(mParams[kPosition]);
    mKeyboard = std::clamp(static_cast<int>(std::lround(mParams[kManual])), 0, aeolus::keyboardCount() - 1);
    for (int n = 0; n < 128; ++n) if (mDown[n] || mSustained[n]) o.key(n, mKeyboard, true);
}

void AeolusNode::allNotesOff() {
    std::fill(std::begin(mDown), std::end(mDown), false);
    std::fill(std::begin(mSustained), std::end(mSustained), false);
    mPedal = false;
    if (mActive) mActive->allKeysOff();
}

// --------------------------------------------------------------------- render

void AeolusNode::process(const ProcessArgs& args) {
    if (args.numAudioOut < 1) return;
    const AudioPort& out = args.audioOut[0];
    float* outL = out.channel(0);
    float* outR = out.width > 1 ? out.channel(1) : nullptr;
    const int n = args.numFrames;
    const double t0 = nowSec();

    // A new organ: take it, retire the old one for the builder, give it everything.
    if (aeolus::Organ* fresh = mPending.exchange(nullptr, std::memory_order_acq_rel)) {
        aeolus::Organ* old = mActive;
        mActive = fresh;
        applyAll(*fresh);
        // Empty by construction: the builder empties it before it offers an organ.
        if (old) mRetired.store(old, std::memory_order_release);
        mOutPos = kPeriod;
    }
    mQueue.drain([this](int i, float v) { applyParam(i, v); });
    mRtQueue.drain([this](int i, float v) { applyParam(i, v); });

    aeolus::Organ* o = mActive;
    if (args.numMidiIn > 0 && args.midiIn[0] != nullptr) {
        const MidiBuffer& midi = *args.midiIn[0];
        for (int k = 0; k < midi.size(); ++k) {
            const MidiEvent& e = midi[k];
            const int note = e.data1 & 127;
            switch (e.status & 0xf0) {
                case 0x90:
                    if (e.data2 > 0) {
                        mDown[note] = true;
                        mSustained[note] = false;
                        if (o) o->key(note, mKeyboard, true);
                        break;
                    }
                    [[fallthrough]];
                case 0x80:
                    mDown[note] = false;
                    if (mPedal) mSustained[note] = true;
                    else if (o) o->key(note, mKeyboard, false);
                    break;
                case 0xB0:
                    switch (e.data1) {
                        case 11:   // expression: the swell pedal
                            mExpression = static_cast<float>(e.data2) / 127.0f;
                            if (o) o->setSwell(std::clamp(mParams[kSwell], 0.0f, 1.0f) * mExpression);
                            break;
                        case 64:
                            mPedal = e.data2 >= 64;
                            if (!mPedal) {
                                for (int m = 0; m < 128; ++m) {
                                    if (mSustained[m] && !mDown[m] && o) o->key(m, mKeyboard, false);
                                    mSustained[m] = false;
                                }
                            }
                            break;
                        case 120: case 123: allNotesOff(); break;
                        default: break;
                    }
                    break;
                // 0xC0 dropped, as everywhere (the CP-88 sends one per voice change).
                default: break;
            }
        }
    }

    // Silence until there is an organ for this rate.
    if (!mInitialised || o == nullptr || o->sampleRate() != static_cast<float>(mRate)) {
        std::fill_n(outL, n, 0.0f);
        if (outR) std::fill_n(outR, n, 0.0f);
        mLastPeak = 0.0f;
        return;
    }

    int done = 0;
    while (done < n) {
        if (mOutPos == kPeriod) {
            o->render(mOut[0], mOut[1]);
            mOutPos = 0;
        }
        const int k = std::min(kPeriod - mOutPos, n - done);
        if (outR) {
            std::memcpy(outL + done, mOut[0] + mOutPos, static_cast<size_t>(k) * sizeof(float));
            std::memcpy(outR + done, mOut[1] + mOutPos, static_cast<size_t>(k) * sizeof(float));
        } else {
            for (int j = 0; j < k; ++j) outL[done + j] = 0.5f * (mOut[0][mOutPos + j] + mOut[1][mOutPos + j]);
        }
        mOutPos += k;
        done += k;
    }

    mLastPeak = blockPeak(outL, n, outR ? blockPeak(outR, n) : 0.0f);
    mGain.apply(outL, outR, n, mParams[kLevel] * kHeadroom);
    const auto ms = static_cast<float>((nowSec() - t0) * 1000.0);
    if (ms > mMaxRenderMs) mMaxRenderMs = ms;
}

}  // namespace rigalong
