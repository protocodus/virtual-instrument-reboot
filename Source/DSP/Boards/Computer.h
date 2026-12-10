#pragma once

// The computer board blackbox: POKEY (Chips/Pokey.h) on the machine clock of
// an 8-bit home computer of 1979 to 1992, its four channel DACs and their
// sum, the 6502 CPU bus, and the machine's two-stage audio amplifier.
//
// Revisions: NTSC and PAL, which differ only in the machine clock (Altirra
// Hardware Reference Manual, 2026-01-02 edition, 5.4 Table 9).
//
// Everything from the pins on is the manual's Appendix E, "Analog Audio
// Model" (pp. 511-516), a model "based on measurements taken from the actual
// hardware" of an NTSC 800XL, read 2026-12-10; reported:
// - E.2, Channel DAC: each channel's four volume bits drop the output by
//   about 0.12, 0.26, 0.56 and 1.12 V while its output is 1.
// - E.2, Non-linear output: the four channels' drops, normalised by
//   (0.12 + 0.26 + 0.56 + 1.12) x 4 = 8.24 V, pass a saturation the manual
//   fits by hand: y = 2.171 x up to x = 0.14, then
//   2.171 (0.14 + (1 - e^(-2.85 (x - 0.14))) / 2.85). It acts on the sum
//   only, so a channel held at a constant level pushes the others into it.
//   That is the Pin path, through the 5 Hz blocker every board's Pin has.
// - E.3, First amplifier stage: AC coupled, a high-pass of time constant
//   2.6 ms (61.2 Hz).
// - E.5, Second amplifier stage: a high-pass of 24.7 ms (6.44 Hz) that also
//   clamps what the first stage gives it to about -0.50 .. +0.65 of the
//   normalised range, more headroom towards high volume. We take the clamp
//   on the first stage's output, before the second stage's coupling (our
//   reading of "this clamp is based on the output of the first amplifier").
// - E.6: no low-pass after it. That is Line.
// The PAL machine's stages are taken as the NTSC 800XL's (sibling: the
// manual measured one machine).

#include "../Chips/Pokey.h"
#include "Board.h"

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <cstdint>

namespace protocodus::reboot {

class Computer {
public:
    enum Revision { kNtsc, kPal, kRevisions };
    static constexpr int kChannels = pokey::Chip::kChannels;

    // Between two units. No crystal tolerance is published for these
    // machines: 30 ppm either way is a typical crystal's (estimate). The
    // warm-up is up to a second (ours, as the handheld's). The level, 5 %,
    // and the corners, 10 %, are what 5 % resistors and 10 % capacitors
    // around the amplifier would give (estimate; README, Known gaps).
    static constexpr UnitSpread kSpread { 3000, 3579545, 0.05, 0.10 };

    // E.2's drops in hundredths of a volt, bit 0 first.
    static constexpr int kDrop[4] = { 12, 26, 56, 112 };
    static constexpr int kMaxDrop = 4 * (12 + 26 + 56 + 112);   // 824: 8.24 V

    // Setup, for the unit with these traits (Board.h).
    void Prepare(int sampleRate, const UnitTraits& traits = {}) {
        rate_ = sampleRate;
        traits_ = traits;
        DesignPinBlocker(pinBlocker_, sampleRate);
        firstStage_.Design(FirstOrder::Kind::HighPass, traits.corner / (dsp::math::kTwoPi * 0.0026), sampleRate);
        secondStage_.Design(FirstOrder::Kind::HighPass, traits.corner / (dsp::math::kTwoPi * 0.0247), sampleRate);
        for (int d = 0; d <= kMaxDrop; ++d) {
            const double x = d / static_cast<double>(kMaxDrop);
            curve_[d] = x <= 0.14 ? 2.171 * x
                                  : 2.171 * (0.14 + (1.0 - dsp::math::Exp(-2.85 * (x - 0.14))) / 2.85);
        }
    }

    // Switched on: the chip as power leaves it, nothing written yet. The
    // unit's crystal runs `trim` (Timebase's units) off its own frequency.
    void Reset(int revision, std::int64_t trim = 0) noexcept {
        revision_ = revision == kPal ? kPal : kNtsc;
        chip_.Reset();
        const pokey::Clock clock = pokey::kHalfCycles[revision_];
        tb_.Set(clock.numerator, clock.denominator, rate_, traits_.clock + trim);
        mix_.Clear();
        bus_.Clear();
        atRest_ = false;
        pinBlocker_.Reset();
        firstStage_.Reset();
        secondStage_.Reset();
        Changed(0);
    }

    // Schedules a CPU bus write to $D200-$D20F with 6502 store timing: 4
    // cycles for STA abs with the value already in A, 6 for LDA #imm; STA
    // abs (time here is in half cycles).
    void Write(std::uint16_t address, std::uint8_t value) noexcept {
        atRest_ = false;
        const int step = (bus_.HasLast() && bus_.LastValue() == value) ? 8 : 12;
        if (bus_.Full()) {
            const BusWrite w = bus_.Pop();
            WriteImmediate(w.address, w.value);
        }
        const std::int64_t now = chip_.Now();
        if (bus_.CanExecuteNow(now)) {
            WriteImmediate(address, value);
            bus_.MarkImmediate(now, step, address, value);
        } else {
            bus_.Schedule(now, step, address, value);
        }
    }

    // Ours: a unit is heard as one that has stood since its driver's start.
    void FinishBoot() noexcept {
        settling_ = true;
        const std::int64_t end = bus_.Empty() ? 0 : bus_.LastCycle() + 1;
        RunTo(end > traits_.warmUp ? end : traits_.warmUp);
        settling_ = false;
        const double level = mix_.Land(0);
        pinBlocker_.Settle(level);
        firstStage_.Settle(level);
        secondStage_.Settle(0.0);
        tb_.Restart(chip_.Now());
        bus_.ResetTiming(chip_.Now());
        atRest_ = true;
    }

    [[nodiscard]] std::int64_t CycleAt(int frame) const noexcept { return tb_.CycleAt(frame); }
    [[nodiscard]] std::int64_t Now() const noexcept { return chip_.Now(); }
    [[nodiscard]] double ClockHz() const noexcept {
        const pokey::Clock clock = pokey::kHalfCycles[revision_];
        return static_cast<double>(clock.numerator) / static_cast<double>(clock.denominator);
    }
    [[nodiscard]] std::int64_t Position(std::int64_t cycle) const noexcept {
        return settling_ ? 0 : tb_.Position(cycle, StepBuffer::kSubBits);
    }
    [[nodiscard]] std::int64_t CycleAtPosition(std::int64_t position) const noexcept {
        return tb_.CycleAtPosition(position, StepBuffer::kSubBits);
    }
    void SetTrim(std::int64_t trim) noexcept { tb_.Trim(traits_.clock + trim); }

    void RunTo(std::int64_t cycle) {
        Sink sink { this };
        while (!bus_.Empty() && bus_.Front().cycle < cycle) {
            const BusWrite w = bus_.Pop();
            if (w.cycle > chip_.Now())
                chip_.Run(w.cycle, sink);
            WriteImmediate(w.address, w.value);
        }
        if (chip_.Now() < cycle)
            chip_.Run(cycle, sink);
    }

    void Render(int frames, Path path, float* left, float* right) {
        RunTo(tb_.CycleAt(frames));
        if (atRest_) {
            tb_.Advance(frames);
            return;
        }
        float bus[StepBuffer::kMaxFrames] {};
        mix_.Read(0, bus, frames);
        for (int i = 0; i < frames; ++i) {
            const double pin = pinBlocker_.Process(bus[i]);
            double first = firstStage_.Process(bus[i]);
            first = first < -0.50 ? -0.50 : first > 0.65 ? 0.65 : first;
            const double line = secondStage_.Process(first);
            const float output = static_cast<float>((path == Path::Line ? line : pin) * traits_.level);
            left[i] += output;
            right[i] += output;
        }
        tb_.Advance(frames);
    }

    [[nodiscard]] const pokey::Chip& Chip() const noexcept { return chip_; }
    [[nodiscard]] int Revision() const noexcept { return revision_; }
    // The normalised output for a total drop in hundredths of a volt.
    [[nodiscard]] double Curve(int drop) const noexcept { return curve_[drop]; }

private:
    struct Sink {
        Computer* board;
        void operator()(std::int64_t cycle) const { board->Changed(cycle); }
    };

    void WriteImmediate(std::uint16_t address, std::uint8_t value) noexcept {
        Sink sink { this };
        if (address >= 0xD200 && address < 0xD300)
            chip_.Write(address, value, sink);
    }

    void Changed(std::int64_t cycle) noexcept {
        if (!settling_)
            atRest_ = false;
        int drop = 0;
        for (int c = 0; c < kChannels; ++c) {
            const int code = chip_.Out(c);
            for (int b = 0; b < 4; ++b)
                if (code & (1 << b))
                    drop += kDrop[b];
        }
        const float levels[1] = { static_cast<float>(curve_[drop]) };
        mix_.Set(0, Position(cycle), levels);
    }

    int rate_ = 48000;
    int revision_ = kNtsc;
    UnitTraits traits_;
    bool settling_ = false;
    bool atRest_ = false;
    pokey::Chip chip_;
    Timebase tb_;
    BusWriteQueue<> bus_;
    StepMix<1, 1> mix_;
    FirstOrder pinBlocker_, firstStage_, secondStage_;
    double curve_[kMaxDrop + 1] {};
};

} // namespace protocodus::reboot
