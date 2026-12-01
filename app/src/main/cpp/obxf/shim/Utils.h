#pragma once

// NOT OB-Xf's Utils.h. engine/AudioUtils.h includes <Utils.h> -- the plugin's
// file, folder, theme and version utilities, all JUCE and fmt -- and the
// engine needs exactly one thing from it: getPitch(), which the oscillators
// call. That one function is copied here as upstream has it (OB-Xf is
// GPL-3-or-later, as this project is), after the two headers the real file
// includes for it; the rest stays out.

#include <cmath>
#include <Constants.h>
#include <engine/ParamScales.h>

inline static float getPitch(float index) { return 440.f * std::exp(mult * index); };
