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
        const double y = kind_ == Kind::HighPass ? 0.0 : x;
        section_.z1 = dsp::math::FlushDenormal(section_.b1 * x - section_.a1 * y);
    }

    double Process(double x) noexcept { return section_.Process(x); }

    [[nodiscard]] Kind kind() const noexcept { return kind_; }

private:
    Kind kind_ = Kind::Pass;
    dsp::filters::OnePoleSection section_;
};

// Stereo pair of FirstOrder sections backed by ProtocodusDSP OnePoleSection.
class FirstOrderPair {
public:
    void Design(FirstOrder::Kind kind, double cornerHz, double sampleRate) noexcept {
        Design(kind, cornerHz, cornerHz, sampleRate);
    }

    void Design(FirstOrder::Kind kind, double leftCornerHz, double rightCornerHz, double sampleRate) noexcept {
        sections_[0].Design(kind, leftCornerHz, sampleRate);
        sections_[1].Design(kind, rightCornerHz, sampleRate);
    }

    void SetCoefficients(FirstOrder::Kind kind, const FirstOrder::Coefficients& c) noexcept {
        sections_[0].SetCoefficients(kind, c);
        sections_[1].SetCoefficients(kind, c);
    }

    void Reset() noexcept {
        sections_[0].Reset();
        sections_[1].Reset();
    }

    void Settle(double left, double right) noexcept {
        sections_[0].Settle(left);
        sections_[1].Settle(right);
    }

    dsp::math::Double2 Process(dsp::math::Double2 x) noexcept {
        return dsp::math::Double2::Of(sections_[0].Process(x[0]), sections_[1].Process(x[1]));
    }

private:
    FirstOrder sections_[2];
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

} // namespace protocodus::reboot
