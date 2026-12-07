#pragma once

// Oversampling's way back to the host rate: one to three 2:1 halfband
// stages (HalfbandKernel.h, Tools/generate_halfband.py). Each stage keeps the
// odd input samples, so with the kernel's half length of 33 it delays its
// output by exactly 16 of its output samples, and the chain by a whole number
// of host samples at every factor (Engine::LatencySamples).

#include "HalfbandKernel.h"
#include "StepBuffer.h"
#include "ProtocodusDSP/Math/Simd.h"
#include "ProtocodusDSP/Oversampling/LinearPhaseHalfband.h"

#include <array>
#include <cstddef>

namespace protocodus::reboot {

namespace detail {

template <typename Sample>
inline void LoadHalfbandStage(dsp::oversampling::KaiserHalfband2xN<halfband::kSideTaps, Sample, 1>& stage) noexcept {
    std::array<double, halfband::kSideTaps> outerToInner {};
    for (int k = 0; k < halfband::kSideTaps; ++k)
        outerToInner[static_cast<std::size_t>(k)] = halfband::kSide[halfband::kSideTaps - 1 - k];
    stage.LoadOuterToInnerTaps(outerToInner, 0.5);
}

} // namespace detail

// Brings `factor` (1, 2, 4 or 8) times the host rate down to it, in place.
class Decimator {
public:
    // The delay in host samples the stages add: 16 output samples a stage.
    static constexpr int DelayFor(int factor) noexcept {
        return factor >= 8 ? 28 : factor >= 4 ? 24 : factor >= 2 ? 16 : 0;
    }

    Decimator() noexcept {
        for (auto& h : halves_)
            detail::LoadHalfbandStage(h);
    }

    void Prepare(int factor) noexcept {
        stages_ = factor >= 8 ? 3 : factor >= 4 ? 2 : factor >= 2 ? 1 : 0;
        Reset();
    }

    void Reset() noexcept {
        for (auto& h : halves_)
            h.Reset();
    }

    // `frames` host samples from frames * 2^stages input samples in `buffer`.
    void Process(float* buffer, int frames) noexcept {
        if (stages_ == 0 || frames <= 0)
            return;
        const int maxChunk = StepBuffer::kMaxFrames >> stages_;
        const float* in = buffer;
        float* out = buffer;
        int remaining = frames;
        while (remaining > 0) {
            const int chunk = remaining < maxChunk ? remaining : maxChunk;
            const int hi = chunk << stages_;
            double buf[StepBuffer::kMaxFrames];
            for (int i = 0; i < hi; ++i)
                buf[i] = static_cast<double>(in[i]);
            for (int s = 0; s < stages_; ++s) {
                const int nextSamples = hi >> (s + 1);
                halves_[s].DecimateBlock(buf, buf, nextSamples);
                if (s + 1 < stages_) {
                    for (int i = 0; i < nextSamples; ++i)
                        buf[i] = static_cast<double>(static_cast<float>(buf[i]));
                }
            }
            for (int i = 0; i < chunk; ++i)
                out[i] = static_cast<float>(buf[i]);
            in += hi;
            out += chunk;
            remaining -= chunk;
        }
    }

private:
    dsp::oversampling::KaiserHalfband2xN<halfband::kSideTaps, double, 1> halves_[3];
    int stages_ = 0;
};

// Packed Double2 stereo halfband decimator chain (KaiserHalfband2xN<17, Double2, 1>).
class StereoDecimator {
public:
    static constexpr int DelayFor(int factor) noexcept {
        return Decimator::DelayFor(factor);
    }

    StereoDecimator() noexcept {
        for (auto& h : halves_)
            detail::LoadHalfbandStage(h);
    }

    void Prepare(int factor) noexcept {
        stages_ = factor >= 8 ? 3 : factor >= 4 ? 2 : factor >= 2 ? 1 : 0;
        Reset();
    }

    void Reset() noexcept {
        for (auto& h : halves_)
            h.Reset();
    }

    void Process(float* left, float* right, int frames) noexcept {
        if (stages_ == 0 || frames <= 0)
            return;
        const int maxChunk = StepBuffer::kMaxFrames >> stages_;
        const float* inLeft = left;
        const float* inRight = right;
        float* outLeft = left;
        float* outRight = right;
        int remaining = frames;
        while (remaining > 0) {
            const int chunk = remaining < maxChunk ? remaining : maxChunk;
            const int hi = chunk << stages_;
            dsp::math::Double2 buf[StepBuffer::kMaxFrames];
            for (int i = 0; i < hi; ++i)
                buf[i] = dsp::math::Double2::Of(static_cast<double>(inLeft[i]), static_cast<double>(inRight[i]));
            for (int s = 0; s < stages_; ++s) {
                const int nextSamples = hi >> (s + 1);
                halves_[s].DecimateBlock(buf, buf, nextSamples);
                if (s + 1 < stages_) {
                    for (int i = 0; i < nextSamples; ++i)
                        buf[i] = dsp::math::Double2::Of(
                            static_cast<double>(static_cast<float>(buf[i][0])),
                            static_cast<double>(static_cast<float>(buf[i][1])));
                }
            }
            for (int i = 0; i < chunk; ++i) {
                outLeft[i] = static_cast<float>(buf[i][0]);
                outRight[i] = static_cast<float>(buf[i][1]);
            }
            inLeft += hi;
            inRight += hi;
            outLeft += chunk;
            outRight += chunk;
            remaining -= chunk;
        }
    }

private:
    static_assert(halfband::kSideTaps == 17, "Expected 17-tap halfband kernel");
    dsp::oversampling::KaiserHalfband2xN<17, dsp::math::Double2, 1> halves_[3];
    int stages_ = 0;
};

} // namespace protocodus::reboot
