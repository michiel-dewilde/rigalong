#pragma once

// NOT JUCE: what OB-Xf's Lfo.h takes from juce_dsp -- one sine approximation,
// the same Pade form JUCE uses (FastMathApproximations::sin, accurate on -pi..pi).
// See juce_core/juce_core.h for why this directory exists.
#include "../juce_core/juce_core.h"

namespace juce::dsp
{
struct FastMathApproximations
{
    template <typename T> static T sin(T x) noexcept
    {
        auto x2 = x * x;
        auto numerator = -x * (-(T)11511339840 + x2 * ((T)1640635920 + x2 * (-(T)52785432 + x2 * (T)479249)));
        auto denominator = (T)11511339840 + x2 * ((T)277920720 + x2 * ((T)3177720 + x2 * (T)18361));
        return numerator / denominator;
    }
};
} // namespace juce::dsp
