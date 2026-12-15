#pragma once

// First-order sections for the boards' output stages, run at the host rate
// after the band-limited steps (linear stages commute with them).
//
// An RC corner is discretised by the bilinear transform with its frequency
// prewarped, so the digital corner is the analog one at every host rate.
// The Game Boy's coupling capacitor is Pan Docs' own discrete form instead
// (ChargeHighPass), because its constant is what the evidence gives.
// State is double (`OnePoleSection` TDF-II), and `OnePoleSection` enforces a
// >= 5 Hz corner floor (`kPinBlockerHz = 5.0` sits on that floor, up to 0.45 * fs).

#include "ProtocodusDSP/Filters/OnePole.h"
#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"
#include "ProtocodusDSP/Math/Simd.h"

namespace protocodus::reboot {

class FirstOrder {
public:
    enum class Kind { Pass, HighPass, LowPass };
    struct Coefficients {
        double b0 = 1.0, b1 = 0.0, a1 = 0.0;
    };

    // Setup, not real time: prewarped bilinear coefficients without libm.
    static Coefficients ComputeCoefficients(Kind kind, double cornerHz, double sampleRate) noexcept {
        dsp::filters::OnePoleSection s;
        if (kind == Kind::HighPass)
            s.SetHighPass(sampleRate, cornerHz);
        else if (kind == Kind::LowPass)
            s.SetLowPass(sampleRate, cornerHz);
        return { s.b0, s.b1, s.a1 };
    }

    void Design(Kind kind, double cornerHz, double sampleRate) noexcept {
        kind_ = kind;
        if (kind == Kind::HighPass)
            section_.SetHighPass(sampleRate, cornerHz);
        else if (kind == Kind::LowPass)
            section_.SetLowPass(sampleRate, cornerHz);
        else
            section_.SetUnity();
    }

    void SetCoefficients(Kind kind, const Coefficients& c) noexcept {
        kind_ = kind;
        section_.SetCoefficients(c.b0, c.b1, c.a1);
    }

    void Reset() noexcept { section_.Reset(); }

    // The state after `x` has stood at the input for ever: TDF-II steady state
    // z1 = b1 * x - a1 * y_ss, where y_ss = 0 for high-pass and x otherwise.
    void Settle(double x) noexcept {
        section_.Settle(x);
    }

    double Process(double x) noexcept { return section_.Process(x); }

    [[nodiscard]] Kind kind() const noexcept { return kind_; }

private:
    Kind kind_ = Kind::Pass;
    dsp::filters::OnePoleSection section_;
};

// Stereo pair of FirstOrder sections backed by ProtocodusDSP OnePoleSectionPair.
class FirstOrderPair {
public:
    void Design(FirstOrder::Kind kind, double cornerHz, double sampleRate) noexcept {
        Design(kind, cornerHz, cornerHz, sampleRate);
    }

    void Design(FirstOrder::Kind kind, double leftCornerHz, double rightCornerHz, double sampleRate) noexcept {
        if (kind == FirstOrder::Kind::HighPass)
            pair_.SetHighPass(sampleRate, leftCornerHz, rightCornerHz);
        else if (kind == FirstOrder::Kind::LowPass)
            pair_.SetLowPass(sampleRate, leftCornerHz, rightCornerHz);
        else
            pair_.SetUnity();
    }

    void SetCoefficients(FirstOrder::Kind, const FirstOrder::Coefficients& c) noexcept {
        dsp::filters::OnePoleSection s;
        s.SetCoefficients(c.b0, c.b1, c.a1);
        pair_.SetCoefficients(s);
    }

    void Reset() noexcept {
        pair_.Reset();
    }

    void Settle(double left, double right) noexcept {
        pair_.Settle(dsp::math::Double2::Of(left, right));
    }

    dsp::math::Double2 Process(dsp::math::Double2 x) noexcept {
        return pair_.Process(x);
    }

private:
    dsp::filters::OnePoleSectionPair pair_;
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
        // Silence leaves the charge decaying geometrically into the subnormal
        // range, where a host without flush-to-zero (the Rack) runs every
        // later sample about 5x slower. 1e-100 is -2000 dBFS.
        capacitor_ = dsp::math::FlushDenormal(in - out * factor_);
        return out;
    }
    [[nodiscard]] double factor() const noexcept { return factor_; }

private:
    double factor_ = 1.0;
    double capacitor_ = 0.0;
};

// Stereo pair of ChargeHighPass sections backed by Double2.
class ChargeHighPassPair {
public:
    void Design(double factorPerClock, double sampleRate) noexcept {
        factor_ = dsp::math::Double2::Splat(dsp::filters::PoleAtRate(factorPerClock, sampleRate, 4194304.0));
    }
    void SetFactor(double factor) noexcept { factor_ = dsp::math::Double2::Splat(factor); }
    void Reset() noexcept { capacitor_ = dsp::math::Double2::Splat(0.0); }
    void Settle(double left, double right) noexcept {
        capacitor_ = dsp::math::Double2::Of(left, right);
    }
    dsp::math::Double2 Process(dsp::math::Double2 in) noexcept {
        const dsp::math::Double2 out = in - capacitor_;
        capacitor_ = dsp::math::FlushDenormal(in - out * factor_);
        return out;
    }
    [[nodiscard]] double factor() const noexcept { return factor_[0]; }

private:
    dsp::math::Double2 factor_ = dsp::math::Double2::Splat(1.0);
    dsp::math::Double2 capacitor_ = dsp::math::Double2::Splat(0.0);
};
static_assert(alignof(ChargeHighPassPair) <= 8);

} // namespace protocodus::reboot
