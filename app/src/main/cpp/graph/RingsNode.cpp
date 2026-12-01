#include "RingsNode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

// Rings itself, from third_party/eurorack, built against Surge's stmlib (see
// the `rings` target in CMakeLists.txt for why there is only one).
#include "rings/dsp/part.h"
#include "rings/dsp/patch.h"
#include "rings/dsp/performance_state.h"

#include "sst/basic-blocks/dsp/LanczosResampler.h"

// Android-free apart from the log, so the host tests can build it too.
#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "rigalong-rings", __VA_ARGS__)
#else
#define LOGI(...) ((void)0)
#endif

namespace {
inline double nowSec() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

const char* const kParamNames[] = {
    "Level", "Model", "Structure", "Brightness", "Damping", "Position",
    "Release", "Velocity", "Width", "Transpose", "Bend Range", "Mod Depth",
};
static_assert(sizeof(kParamNames) / sizeof(kParamNames[0]) ==
                      static_cast<size_t>(rigalong::RingsNode::kNumParams),
              "parameter names and the Param enum have drifted apart");

// rings::ResonatorModel, in its order, which is the order the module's model
// button steps through (the last three are the 1.1 firmware's). Named as the
// manual names them, shortened as Plaits' are: a song stores the name.
const char* const kModelNames[] = {
    "MODAL",                 // modal resonator: a struck body
    "SYMPATHETIC STRINGS",
    "INHARMONIC STRING",     // a modulated / inharmonic string
    "FM VOICE",              // 2-operator FM
    "CHORDS",                // sympathetic strings quantised to chords
    "STRING AND REVERB",
};
static_assert(sizeof(kModelNames) / sizeof(kModelNames[0]) ==
                      static_cast<size_t>(rigalong::RingsNode::kNumModels),
              "model names and rings::ResonatorModel have drifted apart");
static_assert(rigalong::RingsNode::kNumModels == rings::RESONATOR_MODEL_LAST,
              "rings::ResonatorModel has gained or lost a model");

// rings/dsp/dsp.h. A compile-time constant there, so one here.
constexpr float kRingsRate = 48000.0f;
static_assert(rigalong::RingsNode::kMaxVoices > 0 && 24 == rings::kMaxBlockSize,
              "the sub-block must be rings::kMaxBlockSize");

// The module's reverb (STRING AND REVERB) runs in a 32768-sample 16-bit
// buffer, as in rings.cc. One per Part: two Parts sharing one would write over
// each other's tails.
constexpr size_t kReverbBufferSize = 32768;

// STRUCTURE's top, as cv_scaler.cc clamps it: at 1.0 the modal stiffness
// table runs off its end.
constexpr float kStructureMax = 0.9995f;

// A voice is retired after 10 ms below -84 dB. Its key may still be down:
// a struck body that has died away is done whatever the key says, and a new
// strike needs a new note-on anyway.
constexpr float kSilenceFloor = 6e-5f;
constexpr int kSilentSubBlocksToRetire = 20;   // 20 * 24 / 48000 = 10 ms

// Each Part ends in Rings' own soft limiter at 0.8, so one voice can reach
// nearly full scale. Twelve of those summed want headroom, and -- as in
// PlaitsNode -- a fixed scale rather than a divide by the voice count, which
// would duck the instrument every time a note is added.
constexpr float kVoiceHeadroom = 0.25f;

// How far the VELOCITY knob lets a strike move BRIGHTNESS, at its top.
constexpr float kVelocityBrightness = 0.6f;

// RELEASE is two things, because DAMPING alone cannot stop every model: the
// sympathetic strings (SYMPATHETIC STRINGS, CHORDS) take their damping as
// `0.7 + damping * 0.27` in part.cc, a floor of 0.7, and rang on for 6 s after
// a key-up at full RELEASE (host check, LOG 2026-12-01). So a released voice
// gets the lower DAMPING -- the body's own decay, which is what MODAL should
// sound like -- AND fades, as a damper on a real string would. The fade's time
// constant runs from 30 ms at RELEASE 1 to 6 s near 0; at 0 there is none.
inline float releaseSeconds(float release) {
    return 0.03f * std::pow(200.0f, 1.0f - release);
}
}  // namespace

namespace rigalong {

struct RingsImpl {
    struct Voice {
        rings::Part part;
        std::vector<uint16_t> reverb;

        int midiNote = -1;
        float gain = 0.0f;         // from velocity
        float fade = 1.0f;         // the RELEASE fade: 1 while held
        float velocity = 0.0f;     // 0..1
        bool live = false;
        bool keyDown = false;
        bool sustained = false;
        bool strum = false;        // strike on the next sub-block
        int silentSubBlocks = 0;
        uint32_t startedAt = 0;
    };

    Voice voices[RingsNode::kMaxVoices];
    std::unique_ptr<sst::basic_blocks::dsp::LanczosResampler<128>> resampler;

    float silence[24] = {};   // the IN jack: nothing patched, the internal exciter strikes
    float out[24] = {};
    float aux[24] = {};
    float mixL[24] = {};
    float mixR[24] = {};

    std::vector<float> tmpL, tmpR;
};

RingsNode::RingsNode() : mImpl(std::make_unique<RingsImpl>()) {
    for (auto& v : mImpl->voices) v.reverb.assign(kReverbBufferSize, 0);
    mParams[kLevel] = 1.0f;
    mParams[kModel] = 0.0f;
    mParams[kStructure] = 0.3f;
    mParams[kBrightness] = 0.5f;
    mParams[kDamping] = 0.7f;
    mParams[kPosition] = 0.3f;
    mParams[kRelease] = 0.6f;
    mParams[kVelocity] = 0.5f;
    mParams[kWidth] = 1.0f;
    mParams[kTranspose] = 0.0f;
    mParams[kBendRange] = 2.0f;
    mParams[kModDepth] = 0.0f;
}

RingsNode::~RingsNode() = default;

const char* RingsNode::modelName(int index) {
    if (index < 0 || index >= kNumModels) return "";
    return kModelNames[index];
}

const char* RingsNode::paramName(int index) const {
    if (index < 0 || index >= kNumParams) return "";
    return kParamNames[index];
}

bool RingsNode::paramDisplay(int index, float value, char* out, int capacity) const {
    if (index != kModel || capacity <= 0) return false;
    const int m = std::clamp(static_cast<int>(std::lround(value)), 0, kNumModels - 1);
    std::snprintf(out, static_cast<size_t>(capacity), "%s", kModelNames[m]);
    return true;
}

void RingsNode::prepare(double sampleRate, int maxFrames) {
    mRate = sampleRate > 0 ? sampleRate : 44100.0;
    mGain.prepare(mRate, mParams[kLevel] * kVoiceHeadroom);

    // prepare() initialises; process() never allocates.
    for (auto& v : mImpl->voices) {
        std::fill(v.reverb.begin(), v.reverb.end(), 0);
        v.part.Init(v.reverb.data());
        v.part.set_polyphony(1);
        v.live = false;
        v.keyDown = false;
        v.sustained = false;
        v.strum = false;
        v.midiNote = -1;
    }

    mImpl->resampler = std::make_unique<sst::basic_blocks::dsp::LanczosResampler<128>>(
            kRingsRate, static_cast<float>(mRate));

    const int cap = std::max(maxFrames, 128);
    mImpl->tmpL.assign(static_cast<size_t>(cap), 0.0f);
    mImpl->tmpR.assign(static_cast<size_t>(cap), 0.0f);

    mSilentBlocks = 0;
    mResamplerIdle = false;
    mInitialised = true;
    LOGI("rings ready: %d voices, %.0f Hz -> %.0f Hz, %zu bytes per voice",
         kMaxVoices, kRingsRate, mRate,
         sizeof(RingsImpl::Voice) + kReverbBufferSize * sizeof(uint16_t));
}

// --------------------------------------------------------------------- params

void RingsNode::setParam(int index, float value) {
    if (index < 0 || index >= kNumParams) return;
    mParams[index] = value;      // so the UI reads back what it just wrote
    mQueue.push(index, value);
}

void RingsNode::setParamRealtime(int index, float value) {
    if (index < 0 || index >= kNumParams) return;
    mParams[index] = value;
    mRtQueue.push(index, value);
}

float RingsNode::getParam(int index) const {
    if (index < 0 || index >= kNumParams) return 0.0f;
    return mParams[index];
}

void RingsNode::applyParam(int index, float value) {
    if (index < 0 || index >= kNumParams) return;
    mParams[index] = value;
}

// --------------------------------------------------------------------- voices

int RingsNode::activeVoices() const {
    int n = 0;
    for (const auto& v : mImpl->voices) if (v.live) ++n;
    return n;
}

bool RingsNode::anyVoiceLive() const {
    for (const auto& v : mImpl->voices) if (v.live) return true;
    return false;
}

int RingsNode::chooseVoice(int midiNote) {
    // The same key again strikes its own voice again: one body, struck twice.
    for (int i = 0; i < kMaxVoices; ++i) {
        if (mImpl->voices[i].live && mImpl->voices[i].midiNote == midiNote) return i;
    }
    for (int i = 0; i < kMaxVoices; ++i) {
        if (!mImpl->voices[i].live) return i;
    }
    // Steal the oldest released voice before anything still held.
    int best = -1;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < kMaxVoices; ++i) {
        const auto& v = mImpl->voices[i];
        if (v.keyDown || v.sustained) continue;
        if (v.startedAt < oldest) { oldest = v.startedAt; best = i; }
    }
    if (best >= 0) return best;
    for (int i = 0; i < kMaxVoices; ++i) {
        if (mImpl->voices[i].startedAt < oldest) {
            oldest = mImpl->voices[i].startedAt;
            best = i;
        }
    }
    return best < 0 ? 0 : best;
}

void RingsNode::noteOn(int midiNote, int velocity) {
    auto& v = mImpl->voices[chooseVoice(midiNote)];
    v.midiNote = midiNote;
    v.velocity = static_cast<float>(velocity) / 127.0f;
    // Scaling a linear resonator's output is scaling its strike. A power above
    // one keeps soft playing soft: half velocity is -9 dB, not -6.
    v.gain = std::pow(v.velocity, 1.5f);
    v.fade = 1.0f;
    v.live = true;
    v.keyDown = true;
    v.sustained = false;
    v.strum = true;
    v.silentSubBlocks = 0;
    v.startedAt = mVoiceTick++;
}

void RingsNode::noteOff(int midiNote) {
    for (auto& v : mImpl->voices) {
        if (!v.live || v.midiNote != midiNote || !v.keyDown) continue;
        v.keyDown = false;
        v.sustained = mSustain;
    }
}

void RingsNode::releaseSustained() {
    for (auto& v : mImpl->voices) v.sustained = false;
}

void RingsNode::panic() {
    for (auto& v : mImpl->voices) {
        v.live = false;
        v.keyDown = false;
        v.sustained = false;
        v.strum = false;
        v.midiNote = -1;
    }
    mSustain = false;
}

// ---------------------------------------------------------------- the 48k mix

void RingsNode::renderSubBlock() {
    RingsImpl& m = *mImpl;
    std::fill_n(m.mixL, kSubBlock, 0.0f);
    std::fill_n(m.mixR, kSubBlock, 0.0f);

    const auto model = static_cast<rings::ResonatorModel>(
            std::clamp(static_cast<int>(std::lround(mParams[kModel])), 0, kNumModels - 1));
    const float pitchShift = mParams[kTranspose] + mBend * mParams[kBendRange];
    const float damping = std::clamp(mParams[kDamping], 0.0f, 1.0f);
    const float release = std::clamp(mParams[kRelease], 0.0f, 1.0f);
    const float released = damping * (1.0f - release);
    // The per-sample factor of the release fade; 1 (none) at RELEASE 0.
    const float fadeStep = release > 0.0f
            ? std::exp(-1.0f / (releaseSeconds(release) * kRingsRate)) : 1.0f;
    const float wheel = mModWheel * mParams[kModDepth];

    for (auto& v : m.voices) {
        if (!v.live) continue;
        const bool held = v.keyDown || v.sustained;

        rings::Patch patch;
        patch.structure = std::clamp(mParams[kStructure], 0.0f, kStructureMax);
        patch.brightness = std::clamp(mParams[kBrightness] + wheel +
                                      mParams[kVelocity] * kVelocityBrightness * (v.velocity - 0.5f),
                                      0.0f, 1.0f);
        patch.damping = held ? damping : released;
        patch.position = std::clamp(mParams[kPosition], 0.0f, 1.0f);

        rings::PerformanceState ps;
        ps.strum = v.strum;
        ps.internal_exciter = true;
        ps.internal_strum = false;
        ps.internal_note = false;
        // The key as the TONIC, the note at 0: Rings builds the sympathetic
        // strings and the chords on `tonic + note`, so they follow the key.
        ps.tonic = static_cast<float>(v.midiNote) + pitchShift;
        ps.note = 0.0f;
        ps.fm = 0.0f;
        // In CHORDS, STRUCTURE picks the chord, as cv_scaler.cc does it (without
        // its hysteresis, which is for a noisy pot).
        ps.chord = std::clamp(static_cast<int>(patch.structure * (rings::kNumChords - 1) + 0.5f),
                              0, rings::kNumChords - 1);
        v.strum = false;

        v.part.set_model(model);
        v.part.Process(ps, patch, m.silence, m.out, m.aux, kSubBlock);

        float peak = 0.0f;
        const float step = held ? 1.0f : fadeStep;
        for (int j = 0; j < kSubBlock; ++j) {
            v.fade *= step;
            const float g = v.gain * v.fade;
            m.mixL[j] += m.out[j] * g;
            m.mixR[j] += m.aux[j] * g;
            peak = std::max(peak, std::max(std::fabs(m.out[j]), std::fabs(m.aux[j])) * g);
        }
        if (peak < kSilenceFloor) {
            if (++v.silentSubBlocks >= kSilentSubBlocksToRetire) {
                v.live = false;
                v.midiNote = -1;
                v.silentSubBlocks = 0;
            }
        } else {
            v.silentSubBlocks = 0;
        }
    }

    for (int j = 0; j < kSubBlock; ++j) m.resampler->push(m.mixL[j], m.mixR[j]);
}

// --------------------------------------------------------------------- render

void RingsNode::process(const ProcessArgs& args) {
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
    mQueue.drain([this](int index, float value) { applyParam(index, value); });
    mRtQueue.drain([this](int index, float value) { applyParam(index, value); });

    // Skip the resampler while there is provably nothing to resample: voices
    // stay live until 10 ms of silence, and any MIDI takes the full path.
    const bool haveMidi = args.numMidiIn > 0 && args.midiIn[0] != nullptr &&
                          args.midiIn[0]->size() > 0;
    if (!anyVoiceLive() && !haveMidi) {
        if (mSilentBlocks >= kBlocksBeforeIdle) {
            std::fill_n(outL, n, 0.0f);
            if (outR) std::fill_n(outR, n, 0.0f);
            mResamplerIdle = true;
            mLastPeak = 0.0f;
            return;
        }
        ++mSilentBlocks;
    } else {
        mSilentBlocks = 0;
    }
    if (mResamplerIdle) {
        mImpl->resampler->snapOutToIn();
        mResamplerIdle = false;
    }

    int written = 0;
    auto renderTo = [&](int upto) {
        while (written < upto) {
            const size_t need = static_cast<size_t>(upto - written);
            while (mImpl->resampler->inputsRequiredToGenerateOutputs(need) > 0) renderSubBlock();
            const size_t got = mImpl->resampler->populateNext(mImpl->tmpL.data(), mImpl->tmpR.data(), need);
            if (got == 0) { renderSubBlock(); continue; }   // never spin
            std::memcpy(outL + written, mImpl->tmpL.data(), got * sizeof(float));
            if (outR) std::memcpy(outR + written, mImpl->tmpR.data(), got * sizeof(float));
            else for (size_t i = 0; i < got; ++i) outL[written + static_cast<int>(i)] += mImpl->tmpR[i];
            written += static_cast<int>(got);
        }
    };

    if (args.numMidiIn > 0 && args.midiIn[0] != nullptr) {
        const MidiBuffer& midi = *args.midiIn[0];
        for (int i = 0; i < midi.size(); ++i) {
            const MidiEvent& e = midi[i];
            renderTo(std::min(static_cast<int>(e.frame), n));
            switch (e.status & 0xf0) {
                case 0x80: noteOff(e.data1); break;
                case 0x90: if (e.data2 == 0) noteOff(e.data1); else noteOn(e.data1, e.data2); break;
                case 0xB0:
                    switch (e.data1) {
                        case 1: mModWheel = static_cast<float>(e.data2) / 127.0f; break;
                        case 64:
                            mSustain = e.data2 >= 64;
                            if (!mSustain) releaseSustained();
                            break;
                        case 120: case 123: panic(); break;
                        default: break;
                    }
                    break;
                // 0xC0 dropped, as everywhere: the CP-88 sends a program change
                // on every voice change of its own.
                case 0xE0:
                    mBend = (static_cast<float>((static_cast<int>(e.data2) << 7) | e.data1) - 8192.0f) / 8192.0f;
                    break;
                default: break;
            }
        }
    }
    renderTo(n);
    mImpl->resampler->renormalizePhases();

    // WIDTH: ODD and EVEN as they are (1), folded to their middle (0).
    if (outR) {
        const float w = std::clamp(mParams[kWidth], 0.0f, 1.0f);
        if (w < 1.0f) {
            for (int i = 0; i < n; ++i) {
                const float mid = 0.5f * (outL[i] + outR[i]);
                const float side = 0.5f * (outL[i] - outR[i]) * w;
                outL[i] = mid + side;
                outR[i] = mid - side;
            }
        }
    }

    mLastPeak = blockPeak(outL, n, outR ? blockPeak(outR, n) : 0.0f);
    mGain.apply(outL, outR, n, mParams[kLevel] * kVoiceHeadroom);

    const auto ms = static_cast<float>((nowSec() - t0) * 1000.0);
    if (ms > mMaxRenderMs) mMaxRenderMs = ms;
}

}  // namespace rigalong
