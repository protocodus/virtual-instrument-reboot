#pragma once

// Reloading cycle divider and earliest-cycle helper, backed by
// ProtocodusDSP/Timing/RationalClock.h.

#include "ProtocodusDSP/Timing/RationalClock.h"

namespace protocodus::reboot {

using Divider = dsp::timing::ClockDivider;

inline constexpr std::int64_t Earliest(std::int64_t a, std::int64_t b) noexcept {
    return dsp::timing::EarliestCycle(a, b);
}

} // namespace protocodus::reboot
