#pragma once

// Band-limited rendering of a piecewise-constant signal via ProtocodusDSP's
// 64-bit fixed-point Kaiser-windowed sinc step integrator (bit-exact with
// BlepKernel.h: Q16 level, Q20 taps summing to 2^20, Q14 sub-sample time,
// 16-sample group delay).

#include "ProtocodusDSP/Oscillators/Blep.h"

#include <cstdint>

namespace protocodus::reboot {

using StepBuffer = dsp::oscillators::FixedPointSincStepBuffer;

// A level in the buffer's integer units, from a float level.
inline std::int32_t QuantizeLevel(float level) noexcept {
    return StepBuffer::QuantizeLevel(level);
}

} // namespace protocodus::reboot
