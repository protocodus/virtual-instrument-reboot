#pragma once

// First-order sections for the boards' output stages, run at the host rate
// after the band-limited steps (linear stages commute with them).
//
// An RC corner is discretised by the bilinear transform with its frequency
// prewarped, so the digital corner is the analog one at every host rate.
// The Game Boy's coupling capacitor is Pan Docs' own discrete form instead
// (ChargeHighPass), because its constant is what the evidence gives.
// State is double: the lowest corners are a few hertz at 192 kHz.

#include "ProtocodusDSP/Filters/OnePole.h"
#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

namespace protocodus::reboot {

class FirstOrder {
public:
    enum class Kind { Pass, HighPass, LowPass };
    struct Coefficients {
        double b0 = 1.0, b1 = 0.0, a1 = 0.0;
    };

    // Setup, not real time: prewarped bilinear coefficients without libm.
    static Coefficients ComputeCoefficients(Kind kind, double cornerHz, double sampleRate) noexcept {
        if (kind == Kind::Pass)
            return {};
        // A corner at or past Nyquist (the console's 14 kHz at a 22 kHz
        // rate) would turn the prewarp's tangent negative: such a corner is
        // taken just under Nyquist.
        if (cornerHz > 0.45 * sampleRate)
            cornerHz = 0.45 * sampleRate;
        const double k = dsp::math::Tan(dsp::math::kPi * cornerHz / sampleRate);
        const double a1 = (k - 1.0) / (k + 1.0);
        if (kind == Kind::HighPass) {
            const double b0 = 1.0 / (1.0 + k);
            return { b0, -b0, a1 };
        }
        const double b0 = k / (1.0 + k);
        return { b0, b0, a1 };
    }

    void Design(Kind kind, double cornerHz, double sampleRate) noexcept {
        SetCoefficients(kind, ComputeCoefficients(kind, cornerHz, sampleRate));
    }

    void SetCoefficients(Kind kind, const Coefficients& c) noexcept {
        kind_ = kind;
        pole_.b0 = c.b0;
        pole_.b1 = c.b1;
        pole_.a1 = c.a1;
    }

    void Reset() noexcept { pole_.Reset(); }

    // The state after `x` has stood at the input for ever.
    void Settle(double x) noexcept {
        pole_.x1 = x;
        pole_.y1 = kind_ == Kind::HighPass ? 0.0 : x;
    }

    double Process(double x) noexcept { return pole_.Process(x); }

    [[nodiscard]] Kind kind() const noexcept { return kind_; }

private:
    Kind kind_ = Kind::Pass;
    // MatchedPole is used only as a DF-I state/recurrence holder with bilinear-prewarped
    // coefficients set via SetCoefficients (not its Nyquist-matched Set()); Low() flushes denormals.
    dsp::filters::MatchedPole pole_;
};

// Packed stereo pair of FirstOrder sections backed by ProtocodusDSP MatchedPolePair.
class FirstOrderPair {
public:
    void Design(FirstOrder::Kind kind, double cornerHz, double sampleRate) noexcept {
        SetCoefficients(kind, FirstOrder::ComputeCoefficients(kind, cornerHz, sampleRate));
    }

    void Design(FirstOrder::Kind kind, double leftCornerHz, double rightCornerHz, double sampleRate) noexcept {
        const FirstOrder::Coefficients l = FirstOrder::ComputeCoefficients(kind, leftCornerHz, sampleRate);
        const FirstOrder::Coefficients r = FirstOrder::ComputeCoefficients(kind, rightCornerHz, sampleRate);
        kind_ = kind;
        pair_.b0 = dsp::math::Double2::Of(l.b0, r.b0);
        pair_.b1 = dsp::math::Double2::Of(l.b1, r.b1);
        pair_.a1 = dsp::math::Double2::Of(l.a1, r.a1);
    }

    void SetCoefficients(FirstOrder::Kind kind, const FirstOrder::Coefficients& c) noexcept {
        kind_ = kind;
        pair_.b0 = dsp::math::Double2::Splat(c.b0);
        pair_.b1 = dsp::math::Double2::Splat(c.b1);
        pair_.a1 = dsp::math::Double2::Splat(c.a1);
    }

    void Reset() noexcept { pair_.Reset(); }

    void Settle(double left, double right) noexcept {
        pair_.x1 = dsp::math::Double2::Of(left, right);
        pair_.y1 = kind_ == FirstOrder::Kind::HighPass ? dsp::math::Double2::Splat(0.0) : pair_.x1;
    }

    dsp::math::Double2 Process(dsp::math::Double2 x) noexcept { return pair_.Process(x); }

private:
    FirstOrder::Kind kind_ = FirstOrder::Kind::Pass;
    dsp::filters::MatchedPolePair pair_;
};

// Pan Docs, Audio details, Obscure Behavior: out = in - capacitor;
// capacitor = in - out * factor, with factor per 4194304 Hz clock raised to
// 4194304 / rate at another rate. The handheld board says which factor.
class ChargeHighPass {
public:
    void Design(double factorPerClock, double sampleRate) noexcept {
        factor_ = dsp::filters::PoleAtRate(factorPerClock, sampleRate, 4194304.0);
    }
    void Reset() noexcept { capacitor_ = 0.0; }
    void Settle(double in) noexcept { capacitor_ = in; }
    double Process(double in) noexcept {
        const double out = in - capacitor_;
        capacitor_ = in - out * factor_;
        return out;
    }
    [[nodiscard]] double factor() const noexcept { return factor_; }

private:
    double factor_ = 1.0;
    double capacitor_ = 0.0;
};

} // namespace protocodus::reboot
