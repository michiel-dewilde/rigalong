#include "AmsynthNode.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>
#include <utility>

// amsynth's own headers, as they are; its warnings are its own.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wextra"
#include "core/controls.h"
#include "core/synth/Preset.h"
#include "core/synth/VoiceAllocationUnit.h"
#include "core/synth/VoiceBoard.h"
#pragma GCC diagnostic pop

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "rigalong-amsynth", __VA_ARGS__)
#else
#define LOGI(...) ((void)0)
#endif

namespace {
inline double nowSec() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

static_assert(kAmsynthParameterCount <= rigalong::amsynth::kMaxParams, "amsynth grew past kMaxParams");

// amsynth's own default (Configuration.cpp: polyphony = 10). Unset, its voice
// allocator allows any number.
constexpr int kMaxVoices = 10;

// amsynth renders at most this many frames per call (VoiceBoard.h).
constexpr int kChunk = VoiceBoard::kMaxProcessBufferSize;

// amsynth is hot: one note of the init sound peaks at -5 dBFS, and a four-note
// chord at velocity 100 at a median of -3.5 dBFS across the 3,482 presets, 209
// of them over 0 (up to +6.2, BriansBank06/Birdcage) -- host check, LOG
// 2026-12-01. 0.4 (-8 dB) puts the median near OB-Xf's -12 and the hottest
// under 0; the song's level does the rest.
constexpr float kHeadroom = 0.4f;

enum : int { kEmpty = 0, kWriting = 1, kWaiting = 2, kReading = 3 };

// --- the library ---------------------------------------------------------------
struct Entry { std::string path; int index; };   // the index-th preset of that bank
std::mutex gLibraryLock;
std::vector<std::pair<std::string, Entry>> gLibrary;   // sorted by name

// The names of the presets in a bank, in order, as "Bank/Preset" (a name
// repeated in one bank gets " (2)", " (3)"). Empty if it is not an amsynth bank.
std::vector<std::string> bankNames(const std::filesystem::path& file) {
    std::ifstream f(file);
    std::string line;
    if (!std::getline(f, line) || line.rfind("amSynth", 0) != 0) return {};
    std::string bank = file.stem().string();
    if (const auto dot = bank.find(".amSynth"); dot != std::string::npos) bank.erase(dot);
    std::vector<std::string> out;
    std::map<std::string, int> seen;
    static const std::string prefix = "<preset> <name> ";
    while (std::getline(f, line)) {
        if (line.rfind(prefix, 0) != 0) continue;
        std::string name = line.substr(prefix.size());
        while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
        const int n = ++seen[name];
        out.push_back(bank + "/" + name + (n > 1 ? " (" + std::to_string(n) + ")" : ""));
    }
    return out;
}
}  // namespace

namespace rigalong {

namespace amsynth {

int paramCount() { return kAmsynthParameterCount; }

const char* paramName(int i) {
    static const Preset names;   // amsynth's own names, from its parameter specs
    return i >= 0 && i < kAmsynthParameterCount ? names.getParameter(i).getName() : "";
}

void scanBanks(const std::vector<std::string>& dirs) {
    namespace fs = std::filesystem;
    std::vector<std::pair<std::string, Entry>> found;
    for (const auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        std::vector<fs::path> banks;
        for (auto it = fs::directory_iterator(d, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec) && it->path().extension() == ".bank") banks.push_back(it->path());
        std::sort(banks.begin(), banks.end());
        for (const auto& b : banks) {
            const auto names = bankNames(b);
            for (int k = 0; k < static_cast<int>(names.size()); ++k) {
                if (std::none_of(found.begin(), found.end(), [&](const auto& e) { return e.first == names[k]; }))
                    found.push_back({names[k], Entry{b.string(), k}});
            }
        }
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::lock_guard<std::mutex> lock(gLibraryLock);
    gLibrary = std::move(found);
}

std::vector<std::string> presetNames() {
    std::lock_guard<std::mutex> lock(gLibraryLock);
    std::vector<std::string> out;
    out.reserve(gLibrary.size());
    for (const auto& e : gLibrary) out.push_back(e.first);
    return out;
}

bool readPreset(const std::string& name, PresetValues& out) {
    Entry entry;
    {
        std::lock_guard<std::mutex> lock(gLibraryLock);
        auto it = std::lower_bound(gLibrary.begin(), gLibrary.end(), name,
                                   [](const auto& e, const std::string& n) { return e.first < n; });
        if (it == gLibrary.end() || it->first != name) return false;
        entry = it->second;
    }
    // As amsynth's readBankFile: the preset starts at the defaults, and every
    // "<parameter> name value" line it has sets that one.
    Preset preset;
    std::ifstream f(entry.path);
    std::string line;
    int index = -1;
    static const std::string presetPrefix = "<preset> <name> ", paramPrefix = "<parameter> ";
    while (std::getline(f, line)) {
        if (line.rfind(presetPrefix, 0) == 0) {
            if (++index > entry.index) break;
            continue;
        }
        if (index != entry.index || line.rfind(paramPrefix, 0) != 0) continue;
        const size_t sep = line.find(' ', paramPrefix.size());
        if (sep == std::string::npos) continue;
        const std::string pname = line.substr(paramPrefix.size(), sep - paramPrefix.size());
        for (int i = 0; i < kAmsynthParameterCount; ++i) {
            if (pname == preset.getParameter(i).getName()) {
                preset.getParameter(i).setValue(std::strtof(line.c_str() + sep + 1, nullptr));
                break;
            }
        }
    }
    if (index < entry.index) return false;
    for (int i = 0; i < kAmsynthParameterCount; ++i) out.values[i] = preset.getParameter(i).getValue();
    return true;
}

}  // namespace amsynth

// --------------------------------------------------------------------- node

AmsynthNode::AmsynthNode()
    : mVoices(std::make_unique<VoiceAllocationUnit>()), mPreset(std::make_unique<Preset>()) {
    mVoices->SetMaxVoices(kMaxVoices);
    mParams[kLevel] = 1.0f;
    mNumParams = 1 + kAmsynthParameterCount;
    for (int i = 0; i < kAmsynthParameterCount; ++i) mParams[1 + i] = mPreset->getParameter(i).getValue();
}

AmsynthNode::~AmsynthNode() = default;

int AmsynthNode::numParams() const { return mNumParams; }

const char* AmsynthNode::paramName(int i) const {
    if (i == kLevel) return "Level";
    return i > 0 && i < mNumParams ? mPreset->getParameter(i - 1).getName() : "";
}

ParamRange AmsynthNode::paramRange(int i) const {
    if (i <= 0 || i >= mNumParams) return {};
    const Parameter& p = mPreset->getParameter(i - 1);
    // A parameter with steps of 1 (waveforms, octave, modes) is a whole number.
    return {p.getMin(), p.getMax(), p.getStep() >= 1.0f};
}

void AmsynthNode::prepare(double sampleRate, int maxFrames) {
    mRate = sampleRate > 0 ? sampleRate : 44100.0;
    mGain.prepare(mRate, mParams[kLevel] * kHeadroom);
    if (!mInitialised) {
        // The voices watch the preset: every value set on it reaches them
        // (VoiceAllocationUnit::parameterDidChange). notify = true sends them
        // the whole preset now.
        mVoices->SetSampleRate(static_cast<int>(mRate));
        mPreset->addObserver(mVoices.get(), true);
    } else {
        mVoices->SetSampleRate(static_cast<int>(mRate));
    }
    mInitialised = true;
}

// --------------------------------------------------------------------- params

void AmsynthNode::setParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mQueue.push(i, v);
}

void AmsynthNode::setParamRealtime(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    mRtQueue.push(i, v);
}

float AmsynthNode::getParam(int i) const { return i >= 0 && i < mNumParams ? mParams[i] : 0.0f; }

void AmsynthNode::applyParam(int i, float v) {
    if (i < 0 || i >= mNumParams) return;
    mParams[i] = v;
    if (i != kLevel) mPreset->getParameter(i - 1).setValue(v);
}

// -------------------------------------------------------------------- presets

bool AmsynthNode::loadPresetNamed(const std::string& name) {
    amsynth::PresetValues values;
    if (!amsynth::readPreset(name, values)) {
        LOGI("no amsynth preset '%s'", name.c_str());
        return false;
    }
    for (;;) {
        int s = mSlotState.load(std::memory_order_acquire);
        if (s == kReading || s == kWriting) { std::this_thread::yield(); continue; }
        if (mSlotState.compare_exchange_weak(s, kWriting, std::memory_order_acq_rel)) break;
    }
    mSlot = values;
    {
        std::lock_guard<std::mutex> lock(mNameLock);
        mCurrentName = name;
        if (mMissingName == name) mMissingName.clear();
    }
    mSlotState.store(kWaiting, std::memory_order_release);
    return true;
}

std::string AmsynthNode::currentPresetName() const {
    std::lock_guard<std::mutex> lock(mNameLock);
    return mCurrentName;
}

void AmsynthNode::requestPresetNamed(const std::string& name) {
    std::lock_guard<std::mutex> lock(mNameLock);
    mWantedName = name;
}

bool AmsynthNode::wantsPreset() const {
    std::lock_guard<std::mutex> lock(mNameLock);
    return !mWantedName.empty() && mWantedName != mCurrentName && mWantedName != mMissingName;
}

void AmsynthNode::libraryChanged() {
    std::lock_guard<std::mutex> lock(mNameLock);
    mMissingName.clear();
}

void AmsynthNode::applyRequested() {
    for (;;) {
        std::string want;
        {
            std::lock_guard<std::mutex> lock(mNameLock);
            if (mWantedName.empty() || mWantedName == mCurrentName || mWantedName == mMissingName) return;
            want = mWantedName;
        }
        if (!loadPresetNamed(want)) {
            std::lock_guard<std::mutex> lock(mNameLock);
            mMissingName = want;
        }
    }
}

void AmsynthNode::allNotesOff() { mVoices->HandleMidiAllSoundOff(); }

// --------------------------------------------------------------------- render

void AmsynthNode::process(const ProcessArgs& args) {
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

    // A waiting preset first, then the queues (AmsynthNode.h).
    int s = kWaiting;
    if (mSlotState.compare_exchange_strong(s, kReading, std::memory_order_acq_rel)) {
        for (int i = 0; i < kAmsynthParameterCount; ++i) {
            mPreset->getParameter(i).setValue(mSlot.values[i]);
            mParams[1 + i] = mPreset->getParameter(i).getValue();
        }
        mSlotState.store(kEmpty, std::memory_order_release);
    }
    mQueue.drain([this](int i, float v) { applyParam(i, v); });
    mRtQueue.drain([this](int i, float v) { applyParam(i, v); });

    float scratchR[512];
    float* right = outR ? outR : (n <= 512 ? scratchR : outL);
    std::fill_n(outL, n, 0.0f);
    if (right != outL) std::fill_n(right, n, 0.0f);

    int done = 0;
    auto renderTo = [&](int upto) {
        while (done < upto) {
            const int k = std::min(kChunk, upto - done);
            mVoices->Process(outL + done, right + done, static_cast<unsigned>(k));
            done += k;
        }
    };
    if (args.numMidiIn > 0 && args.midiIn[0] != nullptr) {
        const MidiBuffer& midi = *args.midiIn[0];
        for (int k = 0; k < midi.size(); ++k) {
            const MidiEvent& e = midi[k];
            renderTo(std::min(static_cast<int>(e.frame), n));
            switch (e.status & 0xf0) {
                case 0x80: mVoices->HandleMidiNoteOff(e.data1, 0.0f); break;
                case 0x90:
                    if (e.data2 == 0) mVoices->HandleMidiNoteOff(e.data1, 0.0f);
                    else mVoices->HandleMidiNoteOn(e.data1, static_cast<float>(e.data2) / 127.0f);
                    break;
                case 0xB0:
                    switch (e.data1) {
                        case 64: mVoices->HandleMidiSustainPedal(e.data2); break;
                        case 120: mVoices->HandleMidiAllSoundOff(); break;
                        case 123: mVoices->HandleMidiAllNotesOff(); break;
                        default: break;
                    }
                    break;
                // 0xC0 dropped, as everywhere (the CP-88 sends one per voice change).
                case 0xE0:
                    mVoices->HandleMidiPitchWheel(
                            (static_cast<float>((static_cast<int>(e.data2) << 7) | e.data1) - 8192.0f) / 8192.0f);
                    break;
                default: break;
            }
        }
    }
    renderTo(n);
    if (!outR && right != outL) for (int i = 0; i < n; ++i) outL[i] = 0.5f * (outL[i] + right[i]);

    mLastPeak = blockPeak(outL, n, outR ? blockPeak(outR, n) : 0.0f);
    mGain.apply(outL, outR, n, mParams[kLevel] * kHeadroom);

    const auto ms = static_cast<float>((nowSec() - t0) * 1000.0);
    if (ms > mMaxRenderMs) mMaxRenderMs = ms;
}

}  // namespace rigalong
