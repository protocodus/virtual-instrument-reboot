#pragma once

// Oversampling's way back to the host rate: one to three 2:1 Kaiser-windowed
// halfband stages (67-tap beta=10, ProtocodusDSP/Oversampling/LinearPhaseHalfband.h).
// Each stage keeps the odd input samples, so with a half-length of 33 it delays
// its output by 16 of its output samples, and the chain by a whole number of
// host samples at every factor (0 / 16 / 24 / 28, Engine::LatencySamples).

#include "StepBuffer.h"
#include "ProtocodusDSP/Math/Simd.h"
#include "ProtocodusDSP/Oversampling/LinearPhaseHalfband.h"

namespace protocodus::reboot {

// Brings `factor` (1, 2, 4 or 8) times the host rate down to it, in place.
class Decimator {
public:
    using Chain = dsp::oversampling::KaiserHalfbandDecimatorChain<17, 3, double, 1>;

    // The delay in host samples the stages add: 16 output samples a stage (0/16/24/28).
    static constexpr int DelayFor(int factor) noexcept {
        return Chain::DelayFor(factor);
    }

    Decimator() noexcept {
        chain_.LoadOuterToInnerTaps(dsp::oversampling::kKaiser67Beta10Taps, 0.5);
    }

    void Prepare(int factor) noexcept {
        chain_.Prepare(factor);
    }

    void Reset() noexcept {
        chain_.Reset();
    }

    // `frames` host samples from frames * 2^stages input samples in `buffer`.
    void Process(float* buffer, int frames) noexcept {
        const int stages = chain_.ActiveStages();
        if (stages == 0 || frames <= 0)
            return;
        const int maxChunk = StepBuffer::kMaxFrames >> stages;
        const float* in = buffer;
        float* out = buffer;
        int remaining = frames;
        while (remaining > 0) {
            const int chunk = remaining < maxChunk ? remaining : maxChunk;
            const int hi = chunk << stages;
            double buf[StepBuffer::kMaxFrames];
            for (int i = 0; i < hi; ++i)
                buf[i] = static_cast<double>(in[i]);
            chain_.ProcessInPlace(buf, chunk);
            for (int i = 0; i < chunk; ++i)
                out[i] = static_cast<float>(buf[i]);
            in += hi;
            out += chunk;
            remaining -= chunk;
        }
    }

private:
    Chain chain_;
};

// Packed Double2 stereo halfband decimator chain (KaiserHalfbandDecimatorChain<17, 3, Double2, 1>).
class StereoDecimator {
public:
    using Chain = dsp::oversampling::KaiserHalfbandDecimatorChain<17, 3, dsp::math::Double2, 1>;

    static constexpr int DelayFor(int factor) noexcept {
        return Chain::DelayFor(factor);
    }

    StereoDecimator() noexcept {
        chain_.LoadOuterToInnerTaps(dsp::oversampling::kKaiser67Beta10Taps, 0.5);
    }

    void Prepare(int factor) noexcept {
        chain_.Prepare(factor);
    }

    void Reset() noexcept {
        chain_.Reset();
    }

    void Process(float* left, float* right, int frames) noexcept {
        const int stages = chain_.ActiveStages();
        if (stages == 0 || frames <= 0)
            return;
        const int maxChunk = StepBuffer::kMaxFrames >> stages;
        const float* inLeft = left;
        const float* inRight = right;
        float* outLeft = left;
        float* outRight = right;
        int remaining = frames;
        while (remaining > 0) {
            const int chunk = remaining < maxChunk ? remaining : maxChunk;
            const int hi = chunk << stages;
            dsp::math::Double2 buf[StepBuffer::kMaxFrames];
            for (int i = 0; i < hi; ++i)
                buf[i] = dsp::math::Double2::Of(static_cast<double>(inLeft[i]), static_cast<double>(inRight[i]));
            chain_.ProcessInPlace(buf, chunk);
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
    Chain chain_;
};

} // namespace protocodus::reboot
