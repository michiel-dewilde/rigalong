#pragma once

// NOT JUCE. The few pieces of juce_core that OB-Xf's ENGINE uses
// (third_party/obxf/src/engine, core/Constants.h), so the engine builds
// without JUCE -- the way Surge XT is built here with SURGE_SKIP_JUCE_FOR_RACK
// and Dexed's msfa without the plugin. Found before anything else on the
// `obxf` target's include path; nothing upstream is patched for it.
//
// What is here, and why each is enough:
//   MathConstants, jlimit/jmax/jmin, roundToInt  -- arithmetic, as JUCE defines it.
//   ByteOrder                                     -- core/Constants.h's fxp magic helpers.
//   Random                                        -- JUCE's own 48-bit LCG and float
//                                                    mapping, so a voice's "slop" and the
//                                                    LFO's sample-and-hold behave as in the
//                                                    plugin.
//   String                                        -- Program.h keeps names in an
//                                                    unordered_map; we never build a Program.
//   XmlElement                                    -- VoiceMatrix::toElement/fromElement must
//                                                    COMPILE; we never call them (ObxfEngine
//                                                    reads patches itself and fills the
//                                                    matrix rows directly).
//   AbstractFifo                                  -- MatrixUpdateFifo is a template whose
//                                                    members name it; a working SPSC index
//                                                    pair, though only the plugin uses it.

// juce_core.h drags in most of the standard library, and OB-Xf's headers lean
// on that (std::cout in OBLOG, std::unordered_set in VoiceMatrix.h, ...).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define JUCE_LITTLE_ENDIAN 1
#define JUCE_DECLARE_NON_COPYABLE(className)                                                       \
    className(const className &) = delete;                                                         \
    className &operator=(const className &) = delete;
#define JUCE_DECLARE_NON_MOVEABLE(className)                                                       \
    className(className &&) = delete;                                                              \
    className &operator=(className &&) = delete;
#define JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(className) JUCE_DECLARE_NON_COPYABLE(className)

namespace juce
{
using int64 = std::int64_t;
using uint32 = std::uint32_t;

template <typename T> struct MathConstants
{
    static constexpr T pi = static_cast<T>(3.141592653589793238L);
    static constexpr T twoPi = static_cast<T>(2 * 3.141592653589793238L);
    static constexpr T halfPi = static_cast<T>(3.141592653589793238L / 2);
    static constexpr T euler = static_cast<T>(2.71828182845904523536L);
    static constexpr T sqrt2 = static_cast<T>(1.41421356237309504880L);
};

template <typename T> constexpr T jlimit(T lo, T hi, T v) { return v < lo ? lo : (hi < v ? hi : v); }
template <typename T> constexpr T jmax(T a, T b) { return a < b ? b : a; }
template <typename T> constexpr T jmin(T a, T b) { return b < a ? b : a; }
inline int roundToInt(double v) { return static_cast<int>(std::lround(v)); }
inline int roundToInt(float v) { return static_cast<int>(std::lround(v)); }

struct ByteOrder
{
    static constexpr uint32 swap(uint32 n)
    {
        return (n << 24) | ((n << 8) & 0x00ff0000u) | ((n >> 8) & 0x0000ff00u) | (n >> 24);
    }
    static constexpr uint32 swapIfLittleEndian(uint32 n) { return swap(n); }
    static uint32 littleEndianInt(const void *bytes)
    {
        const auto *b = static_cast<const unsigned char *>(bytes);
        return uint32(b[0]) | (uint32(b[1]) << 8) | (uint32(b[2]) << 16) | (uint32(b[3]) << 24);
    }
    static uint32 bigEndianInt(const void *bytes)
    {
        const auto *b = static_cast<const unsigned char *>(bytes);
        return uint32(b[3]) | (uint32(b[2]) << 8) | (uint32(b[1]) << 16) | (uint32(b[0]) << 24);
    }
};

// juce::Random, the same generator: seed' = (seed * 0x5deece66d + 11) mod 2^48.
class Random
{
  public:
    Random() : seed(1) {}
    explicit Random(int64 s) : seed(s) {}
    void setSeed(int64 s) { seed = s; }
    int nextInt()
    {
        seed = (int64)(((((std::uint64_t)seed) * 0x5deece66dLL) + 11) & 0xffffffffffffLL);
        return (int)(seed >> 16);
    }
    float nextFloat()
    {
        auto r = static_cast<float>(static_cast<uint32>(nextInt())) /
                 (static_cast<float>(std::numeric_limits<uint32>::max()) + 1.0f);
        return r == 1.0f ? std::nextafter(1.0f, 0.0f) : r;
    }
    // JUCE seeds its system Random from the clock and more; the clock is enough here.
    static Random &getSystemRandom()
    {
        static Random r((int64)std::chrono::steady_clock::now().time_since_epoch().count());
        return r;
    }

  private:
    int64 seed;
};

struct String : std::string
{
    using std::string::string;
    String() = default;
    String(const std::string &s) : std::string(s) {}
    std::string toStdString() const { return *this; }
    bool isEmpty() const { return empty(); }
};

class XmlElement
{
  public:
    explicit XmlElement(const String &) {}
    void setAttribute(const String &, int) {}
    void setAttribute(const String &, double) {}
    void setAttribute(const String &, const String &) {}
    void setAttribute(const String &, const char *) {}
    void setAttribute(const String &, const std::string &) {}
    void addChildElement(XmlElement *e) { delete e; }
    std::vector<XmlElement *> getChildIterator() const { return {}; }
    int getIntAttribute(const String &, int d = 0) const { return d; }
    double getDoubleAttribute(const String &, double d = 0) const { return d; }
    String getStringAttribute(const String &, const String &d = {}) const { return d; }
    bool hasAttribute(const String &) const { return false; }
    XmlElement *getChildByName(const String &) const { return nullptr; }
};

class AbstractFifo
{
  public:
    explicit AbstractFifo(int capacity) : size(capacity) {}
    struct Scope
    {
        int startIndex1 = 0, blockSize1 = 0, startIndex2 = 0, blockSize2 = 0;
        AbstractFifo *owner = nullptr;
        bool writing = false;
        Scope() = default;
        Scope(const Scope &) = delete;
        Scope(Scope &&o) noexcept { *this = std::move(o); }
        Scope &operator=(Scope &&o) noexcept
        {
            startIndex1 = o.startIndex1; blockSize1 = o.blockSize1;
            startIndex2 = o.startIndex2; blockSize2 = o.blockSize2;
            owner = o.owner; writing = o.writing; o.owner = nullptr;
            return *this;
        }
        ~Scope()
        {
            if (owner == nullptr) return;
            const int n = blockSize1 + blockSize2;
            auto &pos = writing ? owner->writePos : owner->readPos;
            pos.store((pos.load() + n) % owner->size);
        }
    };
    int getNumReady() const
    {
        const int w = writePos.load(), r = readPos.load();
        return w >= r ? w - r : size - (r - w);
    }
    int getFreeSpace() const { return size - getNumReady() - 1; }
    Scope write(int n) { return prepare(writePos.load(), std::min(n, getFreeSpace()), true); }
    Scope read(int n) { return prepare(readPos.load(), std::min(n, getNumReady()), false); }

  private:
    Scope prepare(int start, int n, bool writing)
    {
        Scope s;
        s.startIndex1 = start;
        s.blockSize1 = std::min(n, size - start);
        s.startIndex2 = 0;
        s.blockSize2 = n - s.blockSize1;
        s.owner = this;
        s.writing = writing;
        return s;
    }
    int size;
    std::atomic<int> writePos{0}, readPos{0};
};
} // namespace juce

template <> struct std::hash<juce::String>
{
    size_t operator()(const juce::String &s) const noexcept { return std::hash<std::string>{}(s); }
};
