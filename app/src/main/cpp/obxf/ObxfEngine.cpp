// The one translation unit that sees OB-Xf's engine (see ObxfEngine.h). Built
// as the `obxf` target with the JUCE shim first on its path and OB-Xf's
// warnings off; OB-Xf's own sources are used as they are.

#include "ObxfEngine.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string_view>
#include <unordered_map>

#include "engine/SynthEngine.h"

namespace {

enum class ObxfKind { Float, Int, Bool };

struct ParamEntry {
    const char* id;
    float defaultValue;   // 0..1, as a patch stores it
    float min, max;       // the natural range, for people
    ObxfKind kind;
    void (*set)(SynthEngine&, float);
};

const ParamEntry kParams[] = {
#include "ObxfParams.inc"
};
constexpr int kNumParams = static_cast<int>(sizeof(kParams) / sizeof(kParams[0]));
static_assert(kNumParams <= rigalong::obxf::Patch::kMaxParams, "Patch::kMaxParams is too small");
static_assert(rigalong::obxf::kMatrixRows == NUM_MATRIX_ROWS, "OB-Xf's matrix changed size");

// --- a small XML reader, for the one shape an OB-Xf patch has ----------------
// <OB-Xf name="value" ...> <VoiceMatrix> <row idx=".." source=".." .../> </VoiceMatrix> </OB-Xf>

std::string unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const size_t semi = s.find(';', i);
        if (semi == std::string_view::npos) { out += s[i]; continue; }
        const std::string_view e = s.substr(i + 1, semi - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (!e.empty() && e[0] == '#') {
            const long cp = e.size() > 1 && (e[1] == 'x' || e[1] == 'X')
                    ? std::strtol(std::string(e.substr(2)).c_str(), nullptr, 16)
                    : std::strtol(std::string(e.substr(1)).c_str(), nullptr, 10);
            if (cp > 0 && cp < 0x80) out += static_cast<char>(cp);   // names here are ASCII
        } else {
            out.append(s.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

// The attributes of the element starting at `pos` ('<' of it); `end` past its '>'.
std::unordered_map<std::string, std::string> attributes(std::string_view x, size_t pos, size_t* end) {
    std::unordered_map<std::string, std::string> out;
    size_t i = x.find_first_of(" \t\r\n/>", pos + 1);
    while (i < x.size()) {
        while (i < x.size() && std::isspace(static_cast<unsigned char>(x[i]))) ++i;
        if (i >= x.size() || x[i] == '>' || x[i] == '/') break;
        const size_t eq = x.find('=', i);
        if (eq == std::string_view::npos) break;
        std::string name(x.substr(i, eq - i));
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        size_t q = eq + 1;
        while (q < x.size() && std::isspace(static_cast<unsigned char>(x[q]))) ++q;
        if (q >= x.size() || (x[q] != '"' && x[q] != '\'')) break;
        const size_t close = x.find(x[q], q + 1);
        if (close == std::string_view::npos) break;
        out[name] = unescape(x.substr(q + 1, close - q - 1));
        i = close + 1;
    }
    const size_t gt = x.find('>', i);
    if (end) *end = gt == std::string_view::npos ? x.size() : gt + 1;
    return out;
}

// OB-Xf's streaming version, "2025-12-13" -> 0x20251213, as its Utils.h reads it.
uint64_t version(const std::string& v) {
    if (v.size() != 10 || v[4] != '-' || v[7] != '-') return 0;
    auto hex = [&](size_t at, size_t n) { return std::strtoull(v.substr(at, n).c_str(), nullptr, 16); };
    return hex(0, 4) << 16 | hex(5, 2) << 8 | hex(8, 2);
}

// --- the library --------------------------------------------------------------
std::mutex gLibraryLock;
std::vector<std::pair<std::string, std::string>> gLibrary;   // name, path; sorted by name

}  // namespace

namespace rigalong::obxf {

int paramCount() { return kNumParams; }
const char* paramId(int i) { return i >= 0 && i < kNumParams ? kParams[i].id : ""; }
float paramDefault(int i) { return i >= 0 && i < kNumParams ? kParams[i].defaultValue : 0.0f; }
int paramIndex(const char* id) {
    for (int i = 0; i < kNumParams; ++i) if (std::strcmp(kParams[i].id, id) == 0) return i;
    return -1;
}

bool readPatch(const std::string& path, Patch& out, std::string* error) {
    auto fail = [&](const char* why) { if (error) *error = why; return false; };
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail("cannot open");
    const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    // The chunk is JUCE's binary XML: "VC2!", a little-endian length, the text.
    const size_t magic = bytes.find("VC2!");
    if (magic == std::string::npos || magic + 8 > bytes.size()) return fail("no OB-Xf chunk (VC2!)");
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.data() + magic + 4);
    const size_t len = size_t(p[0]) | size_t(p[1]) << 8 | size_t(p[2]) << 16 | size_t(p[3]) << 24;
    const std::string_view xml(bytes.data() + magic + 8, std::min(len, bytes.size() - magic - 8));

    const size_t root = xml.find("<OB-Xf");
    if (root == std::string_view::npos) return fail("not an OB-Xf program");
    size_t afterRoot = 0;
    const auto attr = attributes(xml, root, &afterRoot);

    // As StateManager::populateProgramFromXml: each parameter from the file, or
    // its default; and the one legacy mapping the bundled patches need -- before
    // 2025-12-13 UnisonVoices counted pannings (0..7), not voices.
    const auto ver = version(attr.count("ob-xf_version") ? attr.at("ob-xf_version") : std::string());
    for (int i = 0; i < kNumParams; ++i) {
        float v = kParams[i].defaultValue;
        if (auto it = attr.find(kParams[i].id); it != attr.end()) v = std::strtof(it->second.c_str(), nullptr);
        if (ver < 0x20251213 && std::strcmp(kParams[i].id, "UnisonVoices") == 0) {
            const int old = std::clamp(static_cast<int>(std::round(v * (MAX_PANNINGS - 1))), 0, MAX_PANNINGS - 1);
            v = static_cast<float>(old) / static_cast<float>(MAX_VOICES - 1);
        }
        out.values[i] = std::clamp(v, 0.0f, 1.0f);
    }

    // The matrix: rows by index, as VoiceMatrix::fromElement reads them.
    for (auto& r : out.matrix) r = MatrixRowValues{};
    const size_t vm = xml.find("<VoiceMatrix", afterRoot);
    if (vm != std::string_view::npos) {
        const size_t vmEnd = xml.find("</VoiceMatrix>", vm);
        size_t at = vm;
        while ((at = xml.find("<row", at + 1)) != std::string_view::npos &&
               (vmEnd == std::string_view::npos || at < vmEnd)) {
            const auto row = attributes(xml, at, nullptr);
            const int idx = row.count("idx") ? std::atoi(row.at("idx").c_str()) : -1;
            if (idx < 0 || idx >= kMatrixRows) continue;
            out.matrix[idx].source = static_cast<int>(matrixSourceFromString(row.count("source") ? row.at("source") : ""));
            out.matrix[idx].target = static_cast<int>(matrixTargetFromString(row.count("target") ? row.at("target") : ""));
            out.matrix[idx].depth = row.count("depth") ? std::strtof(row.at("depth").c_str(), nullptr) : 0.0f;
        }
    }
    return true;
}

void scanPatches(const std::vector<std::string>& dirs) {
    namespace fs = std::filesystem;
    std::vector<std::pair<std::string, std::string>> found;
    for (const auto& d : dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(d, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".fxp") continue;
            auto rel = fs::relative(it->path(), d, ec).replace_extension().generic_string();
            if (std::none_of(found.begin(), found.end(), [&](const auto& e) { return e.first == rel; }))
                found.emplace_back(rel, it->path().string());
        }
    }
    std::sort(found.begin(), found.end());
    std::lock_guard<std::mutex> lock(gLibraryLock);
    gLibrary = std::move(found);
}

std::vector<std::string> patchNames() {
    std::lock_guard<std::mutex> lock(gLibraryLock);
    std::vector<std::string> out;
    out.reserve(gLibrary.size());
    for (const auto& e : gLibrary) out.push_back(e.first);
    return out;
}

std::string patchPath(const std::string& name) {
    std::lock_guard<std::mutex> lock(gLibraryLock);
    auto it = std::lower_bound(gLibrary.begin(), gLibrary.end(), name,
                               [](const auto& e, const std::string& n) { return e.first < n; });
    return it != gLibrary.end() && it->first == name ? it->second : std::string();
}

// --- the engine ---------------------------------------------------------------

struct Engine::Impl {
    SynthEngine synth;
    double ppq = -1.0;   // a playhead of our own, as the plugin keeps one without a host's
};

Engine::Engine() : mImpl(std::make_unique<Impl>()) {}
Engine::~Engine() = default;

void Engine::setSampleRate(float rate) {
    mImpl->synth.setSampleRate(rate);
    // Every parameter at its default, so an instance with no patch yet is
    // OB-Xf's init sound rather than whatever the constructors left.
    for (int i = 0; i < kNumParams; ++i) kParams[i].set(mImpl->synth, kParams[i].defaultValue);
    mImpl->synth.getMotherboard()->tuning.updateMTSESPStatus(false, false);
}

void Engine::setParam(int i, float v) {
    if (i >= 0 && i < kNumParams) kParams[i].set(mImpl->synth, std::clamp(v, 0.0f, 1.0f));
}

void Engine::applyPatch(const Patch& p) {
    for (int i = 0; i < kNumParams; ++i) kParams[i].set(mImpl->synth, p.values[i]);
    auto* mb = mImpl->synth.getMotherboard();
    for (int r = 0; r < kMatrixRows; ++r) {
        mb->voiceMatrix.rows[r].source = static_cast<MatrixSource>(p.matrix[r].source);
        mb->voiceMatrix.rows[r].target = static_cast<MatrixTarget>(p.matrix[r].target);
        mb->voiceMatrix.rows[r].depth = p.matrix[r].depth;
    }
    mb->recalculateAllMatrices();
}

void Engine::noteOn(int note, float velocity01) { mImpl->synth.processNoteOn(note, velocity01, 0); }
void Engine::noteOff(int note) { mImpl->synth.processNoteOff(note, 0.0f, 0); }
void Engine::sustain(bool down) { down ? mImpl->synth.sustainOn() : mImpl->synth.sustainOff(); }
void Engine::pitchBend(float v) { mImpl->synth.processPitchWheel(v); }
void Engine::modWheel(float v) { mImpl->synth.processModWheel(v); }
void Engine::allNotesOff() { mImpl->synth.sustainOff(); mImpl->synth.allNotesOff(); }
void Engine::allSoundOff() { mImpl->synth.sustainOff(); mImpl->synth.allSoundOff(); }

void Engine::beginBlock(double bpm, int frames, double rate) {
    // The plugin without a host's transport: a playhead that starts once and
    // runs at the song's tempo (ObxfProcessor::processBlock).
    const bool reset = mImpl->ppq < 0.0;
    mImpl->ppq = reset ? 0.0 : mImpl->ppq + frames * bpm / (60.0 * rate);
    mImpl->synth.setPlayHead(static_cast<float>(bpm), static_cast<float>(mImpl->ppq), reset);
    mImpl->synth.getMotherboard()->tuning.updateMTSESPStatus(false, false);
}

void Engine::render(float* left, float* right, int frames) { mImpl->synth.processBlock(left, right, frames); }

int Engine::activeVoices() const {
    int n = 0;
    auto* mb = mImpl->synth.getMotherboard();
    for (int i = 0; i < MAX_VOICES; ++i) if (mb->voices[i].isSounding()) ++n;
    return n;
}

}  // namespace rigalong::obxf
