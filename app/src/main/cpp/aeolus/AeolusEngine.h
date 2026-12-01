#pragma once

#include <cstdint>
#include <memory>
#include <string>

// Aeolus behind a wall: nothing here includes Aeolus, so AeolusNode compiles
// with our warnings on. AeolusEngine.cpp is the one file of ours that sees
// Aeolus' classes; it is built with Aeolus' synthesis sources as the `aeolus`
// target (CMakeLists.txt).
//
// Aeolus (Fons Adriaensen, GPL-3-or-later) is an additive pipe organ: no
// samples -- every pipe's wavetable is COMPUTED from the stop definitions
// (.ae0, GPL-2-or-later) at the running sample rate. What is reused as it is:
// Addsynth (a stop), Rankwave/Pipewave (its pipes, computed and played),
// Division (ranks, swell, tremulant), Asection (the space), Reverb. What is
// not: Aeolus' Model and Audio threads, which talk over clthreads' message
// passing and own JACK/ALSA, a GUI and the MIDI; this file is their part.
//
// The layout of the organ -- keyboards, divisions, ranks, and the stops,
// couplers and tremulants as named elements with Aeolus' own actions -- is
// generated at build time (tools/gen_aeolus.py -> AeolusInstrument.inc), so
// the elements are known before anything on the device has been read.

namespace rigalong::aeolus {

// The folder the .ae0 files are in, and one for computed waves (Aeolus' .ae1
// files, which hold the rate they were made for). Set once at start.
void setFolders(const std::string& stops, const std::string& waveCache);
bool foldersSet();

// The instruments the stops define -- "Aeolus" (the default), "Aeolus1",
// "Aeolus2" -- each a different organ on the same four keyboards.
int instrumentCount();
const char* instrumentName(int i);
int instrumentIndex(const char* name);   // -1 if there is none

int keyboardCount();
const char* keyboardLabel(int k);     // "III", "II", "I", "P"
int defaultKeyboard();                // the great organ's manual: "I"
// Every instrument's stops, couplers and tremulants together, by name; an
// element the loaded instrument does not have does nothing.
int elementCount();
const char* elementName(int i);       // "I Principal 8", "II II+III", "Great I"
bool elementDefault(int i);           // on in a new organ: a principal 8' on manual I, in each instrument

// One organ, of one instrument. build() is slow -- it reads every .ae0 and computes (or reads
// back) every rank's waves: seconds -- so it runs on a loader, never the
// render thread, and never two at once (Aeolus' wave generation shares
// scratch buffers; build() holds a lock). The rest is render thread only.
class Organ {
public:
    static constexpr int kPeriod = 64;     // Aeolus' PERIOD: everything advances in these

    static std::unique_ptr<Organ> build(int instrument, float sampleRate, std::string* error);
    ~Organ();
    Organ(const Organ&) = delete;
    Organ& operator=(const Organ&) = delete;

    float sampleRate() const;
    int instrument() const;

    // A stop, coupler or tremulant, by its index in elementName(): Aeolus' own
    // action for it (Audio::proc_queue), or nothing if this instrument has none.
    void setElement(int i, bool on);
    void key(int note, int keyboard, bool down);   // MIDI note, 36..96 sound
    void allKeysOff();
    void setSwell(float value01);      // every division that has a swell box
    void setReverb(float sizeSeconds, float timeSeconds);
    void setPosition(float stereo);    // Aeolus' STPOSIT, -1..1

    // One period of stereo, kPeriod frames.
    void render(float* left, float* right);

private:
    Organ();
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

}  // namespace rigalong::aeolus
