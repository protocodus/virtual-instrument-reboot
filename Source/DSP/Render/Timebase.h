#pragma once

// A board's master clock against the host's sample clock, in exact integers.
// Backed by ProtocodusDSP/Timing/RationalClock.h.

#include "ProtocodusDSP/Timing/RationalClock.h"

namespace protocodus::reboot {

using Timebase = dsp::timing::RationalClock;

} // namespace protocodus::reboot
