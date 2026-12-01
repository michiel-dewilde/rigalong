// The one file of ours that sees Aeolus (see AeolusEngine.h). It does the
// parts of Aeolus' Model and Audio threads an embedded organ needs: build the
// divisions from the layout, compute or read back the waves, turn stops on and
// off with Aeolus' own actions, map keys, and render a period.

#include "AeolusEngine.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <vector>

#include "addsynth.h"
#include "asection.h"
#include "division.h"
#include "rankwave.h"
#include "reverb.h"
#include "scales.h"

namespace rigalong::aeolus {
namespace {

struct Keyboard { const char* label; bool pedal; };
struct Rank { int divis; char pan; int del; const char* file; };
struct Divis { const char* label; int keybd; int asect; bool swell; bool trem; float tfreq, tmodd; };
struct Element { const char* name; uint32_t action0, action1; };
struct Instrument {
    const char* name;
    float tuningHz;
    int temperament;
    const Rank* ranks; size_t numRanks;
    const Divis* divisions; size_t numDivisions;
    const Element* elements; size_t numElements;
};

#include "AeolusInstrument.inc"

constexpr int kNumKeyboards = static_cast<int>(std::size(kKeyboards));
constexpr int kNumInstruments = static_cast<int>(std::size(kInstruments));
constexpr int kNumElements = static_cast<int>(std::size(kAllElements));
static_assert(kNumKeyboards <= NKEYBD, "more keyboards than Aeolus allows");

// On in a new organ: a principal 8' on manual I in each instrument -- Aeolus2's
// divisions float, so its Great is put on manual I too.
const char* const kDefaultsOn[] = {"I Principal 8", "Great I", "Great Principal 8"};
static_assert(Organ::kPeriod == PERIOD, "Aeolus' period changed");

// Aeolus' own starting values (Audio::init_audio).
constexpr float kVolume = 0.32f;

std::mutex gFolderLock;
std::string gStops, gWaves;
// Pipewave's scratch buffers are shared (rankwave.cc): one build at a time.
std::mutex gBuildLock;

}  // namespace

void setFolders(const std::string& stops, const std::string& waveCache) {
    std::lock_guard<std::mutex> lock(gFolderLock);
    gStops = stops;
    gWaves = waveCache;
}

bool foldersSet() {
    std::lock_guard<std::mutex> lock(gFolderLock);
    return !gStops.empty();
}

int instrumentCount() { return kNumInstruments; }
const char* instrumentName(int i) { return i >= 0 && i < kNumInstruments ? kInstruments[i].name : ""; }
int instrumentIndex(const char* name) {
    for (int i = 0; i < kNumInstruments; ++i) if (std::strcmp(kInstruments[i].name, name) == 0) return i;
    return -1;
}

int keyboardCount() { return kNumKeyboards; }
const char* keyboardLabel(int k) { return k >= 0 && k < kNumKeyboards ? kKeyboards[k].label : ""; }
int defaultKeyboard() {
    for (int k = 0; k < kNumKeyboards; ++k) if (std::strcmp(kKeyboards[k].label, "I") == 0) return k;
    return 0;
}
int elementCount() { return kNumElements; }
const char* elementName(int i) { return i >= 0 && i < kNumElements ? kAllElements[i] : ""; }
bool elementDefault(int i) {
    if (i < 0 || i >= kNumElements) return false;
    for (const char* d : kDefaultsOn) if (std::strcmp(kAllElements[i], d) == 0) return true;
    return false;
}

struct Organ::Impl {
    float fs = 44100.0f;
    int instrument = 0;
    int numDivisions = 0;
    int local[kNumElements];      // element index -> this instrument's own, or -1
    std::vector<Addsynth*> synths;
    std::vector<Rankwave*> waves;
    Asection* asect[NASECT] = {};
    Division* divis[NDIVIS] = {};
    Reverb reverb;
    uint16_t keymap[NNOTES] = {};
    float position = 0.5f;
    float revSize = 0.075f, revTime = 4.0f;

    ~Impl() {
        for (auto* d : divis) delete d;          // Division does not delete its ranks
        for (auto* w : waves) delete w;
        for (auto* s : synths) delete s;
        for (auto* a : asect) delete a;
        reverb.fini();
    }

    void action(uint32_t q) {
        const int c = (q >> 24) & 255, i = (q >> 16) & 255, j = (q >> 8) & 255, k = q & 255;
        if (j >= numDivisions || divis[j] == nullptr) return;
        switch (c) {                             // Audio::proc_queue
            case 4: divis[j]->clr_div_mask(k); break;
            case 5: divis[j]->set_div_mask(k); break;
            case 6: divis[j]->clr_rank_mask(i, k); break;
            case 7: divis[j]->set_rank_mask(i, k); break;
            case 16: if (k) divis[j]->trem_on(); else divis[j]->trem_off(); break;
            default: break;
        }
    }
};

Organ::Organ() : mImpl(std::make_unique<Impl>()) {}
Organ::~Organ() = default;

float Organ::sampleRate() const { return mImpl->fs; }
int Organ::instrument() const { return mImpl->instrument; }

std::unique_ptr<Organ> Organ::build(int instrument, float sampleRate, std::string* error) {
    std::string stops, waves;
    {
        std::lock_guard<std::mutex> lock(gFolderLock);
        stops = gStops;
        waves = gWaves;
    }
    auto fail = [&](const std::string& why) { if (error) *error = why; return std::unique_ptr<Organ>(); };
    if (stops.empty()) return fail("no stops folder");
    if (instrument < 0 || instrument >= kNumInstruments) return fail("no such instrument");
    const Instrument& in = kInstruments[instrument];
    if (in.numDivisions > static_cast<size_t>(NDIVIS)) return fail("more divisions than Aeolus allows");
    // Each instrument its own cache: the waves carry its tuning and temperament.
    if (!waves.empty()) {
        waves += "/";
        waves += in.name;
        std::error_code ec;
        std::filesystem::create_directories(waves, ec);
    }

    std::unique_ptr<Organ> organ(new Organ());
    Impl& m = *organ->mImpl;
    m.fs = sampleRate;
    m.instrument = instrument;
    m.numDivisions = static_cast<int>(in.numDivisions);
    for (int e = 0; e < kNumElements; ++e) {
        m.local[e] = -1;
        for (size_t l = 0; l < in.numElements; ++l)
            if (std::strcmp(in.elements[l].name, kAllElements[e]) == 0) m.local[e] = static_cast<int>(l);
    }
    float* scale = scales[in.temperament]._data;
    const int numRanks = static_cast<int>(in.numRanks);

    // Every rank: its stop read, its waves read back from the cache when they
    // were made for this rate and tuning (Rankwave::load checks), else computed
    // and kept there -- Aeolus' own MT_LOAD_RANK / MT_SAVE_RANK.
    {
        std::lock_guard<std::mutex> lock(gBuildLock);
        for (int r = 0; r < numRanks; ++r) {
            auto* a = new Addsynth;
            std::strncpy(a->_filename, in.ranks[r].file, sizeof(a->_filename) - 1);
            if (a->load(stops.c_str())) {
                delete a;
                return fail(std::string("cannot read stop ") + in.ranks[r].file);
            }
            a->_pan = in.ranks[r].pan;
            a->_del = in.ranks[r].del;
            m.synths.push_back(a);
            auto* w = new Rankwave(a->_n0, a->_n1);
            m.waves.push_back(w);
            if (waves.empty() || w->load(waves.c_str(), a, m.fs, in.tuningHz, scale)) {
                w->gen_waves(a, m.fs, in.tuningHz, scale);
                if (!waves.empty()) w->save(waves.c_str(), a, m.fs, in.tuningHz, scale);
            }
        }
    }

    // The space and the room, as Audio::init_audio sets them.
    for (auto& a : m.asect) {
        a = new Asection(m.fs);
        a->set_size(m.revSize);
    }
    m.reverb.init(m.fs);
    m.reverb.set_delay(m.revSize);
    m.reverb.set_t60mf(m.revTime);
    m.reverb.set_t60lo(m.revTime * 1.50f, 250.0f);
    m.reverb.set_t60hi(m.revTime * 0.50f, 3e3f);

    // The divisions (Audio::proc_mesg MT_NEW_DIVIS), then their ranks in order.
    int rankInDivision[NDIVIS] = {};
    for (int d = 0; d < m.numDivisions; ++d) {
        auto* dv = new Division(m.asect[in.divisions[d].asect], m.fs);
        if (in.divisions[d].keybd >= 0) dv->set_div_mask(in.divisions[d].keybd);
        dv->set_swell(1.0f);
        dv->set_tfreq(in.divisions[d].tfreq);
        dv->set_tmodd(in.divisions[d].tmodd);
        m.divis[d] = dv;
    }
    for (int r = 0; r < numRanks; ++r) {
        const int d = in.ranks[r].divis;
        m.divis[d]->set_rank(rankInDivision[d]++, m.waves[r], m.synths[r]->_pan, m.synths[r]->_del);
    }
    return organ;
}

void Organ::setElement(int i, bool on) {
    if (i < 0 || i >= kNumElements || mImpl->local[i] < 0) return;
    const Element& e = kInstruments[mImpl->instrument].elements[mImpl->local[i]];
    mImpl->action(on ? e.action1 : e.action0);
}

void Organ::key(int note, int keyboard, bool down) {
    const int n = note - 36;
    if (n < 0 || n >= NNOTES || keyboard < 0 || keyboard >= kNumKeyboards) return;
    uint16_t& k = mImpl->keymap[n];
    if (down) k |= static_cast<uint16_t>(1 << keyboard);
    else k &= static_cast<uint16_t>(~(1 << keyboard));
    k |= KMAP_SET;
}

void Organ::allKeysOff() {
    for (auto& k : mImpl->keymap) if (k & KMAP_ALL) k = KMAP_SET;
}

void Organ::setSwell(float v) {
    const Instrument& in = kInstruments[mImpl->instrument];
    for (int d = 0; d < mImpl->numDivisions; ++d) if (in.divisions[d].swell) mImpl->divis[d]->set_swell(v);
}

void Organ::setReverb(float size, float time) {
    Impl& m = *mImpl;
    if (std::fabs(size - m.revSize) > 0.001f) {
        m.revSize = size;
        m.reverb.set_delay(size);
        for (auto* a : m.asect) a->set_size(size);
    }
    if (std::fabs(time - m.revTime) > 0.1f) {
        m.revTime = time;
        m.reverb.set_t60mf(time);
        m.reverb.set_t60lo(time * 1.50f, 250.0f);
        m.reverb.set_t60hi(time * 0.50f, 3e3f);
    }
}

void Organ::setPosition(float p) { mImpl->position = p; }

void Organ::render(float* left, float* right) {
    Impl& m = *mImpl;
    // Keys that changed (Audio::proc_keys1), then ranks whose masks changed (proc_keys2).
    for (int n = 0; n < NNOTES; ++n) {
        uint16_t k = m.keymap[n];
        if (!(k & KMAP_SET)) continue;
        k ^= KMAP_SET;
        m.keymap[n] = k;
        for (int d = 0; d < m.numDivisions; ++d) m.divis[d]->update(n, k & KMAP_ALL);
    }
    for (int d = 0; d < m.numDivisions; ++d) m.divis[d]->update(m.keymap);

    // Audio::proc_synth, one period, mixed to stereo as it does.
    float W[PERIOD] = {}, X[PERIOD] = {}, Y[PERIOD] = {}, Z[PERIOD] = {}, R[PERIOD] = {};
    for (int d = 0; d < m.numDivisions; ++d) m.divis[d]->process();
    for (auto* a : m.asect) a->process(kVolume, W, X, Y, R);
    m.reverb.process(PERIOD, kVolume, R, W, X, Y, Z);
    for (int j = 0; j < PERIOD; ++j) {
        left[j] = W[j] + m.position * X[j] + Y[j];
        right[j] = W[j] + m.position * X[j] - Y[j];
    }
}

}  // namespace rigalong::aeolus
