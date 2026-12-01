#pragma once

#include <memory>
#include <string>
#include <vector>

// OB-Xf's engine behind a wall: nothing here includes OB-Xf or the JUCE shim,
// so ObxfNode (and anything else of ours) compiles with our own warnings on
// and without OB-Xf's include path. ObxfEngine.cpp is the one translation unit
// that sees SynthEngine; it is the `obxf` target in CMakeLists.txt.
//
// OB-Xf (Surge Synth Team, GPL-3-or-later) is the open continuation of OB-Xd:
// discoDSP has since taken OB-Xd freeware and closed, and its GPL code lives on here.

namespace rigalong::obxf {

// --- the parameters, by OB-Xf's streaming names ------------------------------
// Values are what a patch stores and what the engine's setters take: 0..1.
int paramCount();
const char* paramId(int index);         // "FilterCutoff"; "" out of range
float paramDefault(int index);          // the 0..1 default
int paramIndex(const char* id);         // -1 if OB-Xf has no such parameter

// The mod matrix of a patch, as plain values (OB-Xf's MatrixRow, by number).
constexpr int kMatrixRows = 8;
struct MatrixRowValues {
    int source = 0;      // MatrixSource::None
    int target = 0;      // MatrixTarget::None
    float depth = 0.0f;
};

// A patch, read off its file: every parameter (the file's value, or the
// default where it has none), and the matrix. Plain data, so it can be handed
// to the render thread without allocating there.
struct Patch {
    static constexpr int kMaxParams = 128;
    float values[kMaxParams] = {};
    MatrixRowValues matrix[kMatrixRows];
};

// Reads an .fxp (an FPCh chunk holding JUCE's binary XML: "VC2!", a size, the
// text). False if it is not an OB-Xf patch. File IO and parsing: never on the
// render thread.
bool readPatch(const std::string& path, Patch& out, std::string* error = nullptr);

// The patch library: every .fxp under the given folders, by the name a song
// stores -- "Category/Name", its path under the folder without the extension,
// as Surge XT's patches are named. Built once (a loader thread), read by
// anyone after. Two folders with the same name: the first folder wins.
void scanPatches(const std::vector<std::string>& dirs);
std::vector<std::string> patchNames();
std::string patchPath(const std::string& name);   // "" if there is none

// --- one engine ---------------------------------------------------------------
// Render thread only, after setSampleRate; setSampleRate and the constructor
// off it.
class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void setSampleRate(float rate);

    void setParam(int index, float value);
    void applyPatch(const Patch& p);    // every parameter, then the matrix

    void noteOn(int note, float velocity01);
    void noteOff(int note);
    void sustain(bool down);
    void pitchBend(float minus1to1);
    void modWheel(float value01);
    void allNotesOff();
    void allSoundOff();

    // Once per block, before render: OB-Xf's LFOs follow the tempo.
    void beginBlock(double bpm, int frames, double rate);
    void render(float* left, float* right, int frames);
    int activeVoices() const;

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

}  // namespace rigalong::obxf
