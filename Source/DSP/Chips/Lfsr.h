#pragma once

// Compile-time O(log k) jump-ahead for linear and affine GF(2) shift registers,
// backed by ProtocodusDSP/Math/Lfsr.h.

#include "ProtocodusDSP/Math/Lfsr.h"

namespace protocodus::reboot {

using LfsrStep = dsp::math::LfsrStepFn;
using LfsrJump = dsp::math::LfsrJump;

} // namespace protocodus::reboot
