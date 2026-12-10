#pragma once

// POKEY's sound: four channels, each a countdown timer and an output
// flip-flop, three shared polynomial counters, and the AUDCTL options that
// join channels into 16-bit pairs, clock channels 1 and 3 from the machine
// clock and high-pass channels 1 and 2 by channels 3 and 4. Everything here
// is from the Altirra Hardware Reference Manual (Avery Lee, 2026-01-02
// edition; chapter 5, POKEY, pp. 102-112), read 2026-12-10, and reported
// as that manual states it; the page or section is named beside each rule.
// Where it leaves an order open, MAME's pokey.cpp (BSD-3-Clause, read for
// the rule, no code copied) settles it, and says so.
//
// Time is in half machine cycles: the high-pass path's 1.5-cycle delay
// (5.3, High-pass filter) needs them. Every timer fires on a whole cycle.
//
// Like every core here it is integers only and jumps from event to event.
// A channel whose output cannot be heard (volume 0, or volume-only, which
// holds it constant) is not visited: its timer and its flip-flop are caught
// up exactly, in closed form, when something needs them.
//
// Not modelled: the serial port and its two-tone mode, the keyboard, the
// pots and the interrupts, none of which the sound driver touches. The
// 9/17-bit counter's state across a switch between its two lengths is
// taken as each length's own pattern counted from the same start (README,
// Known gaps).

#include "PokeyPoly.h"

#include <cstdint>
#include <initializer_list>

namespace protocodus::reboot::pokey {

// The machine clock in half cycles a second, num / den (5.4, Table 9; 4.1,
// Clocks): NTSC 14.31818 MHz / 8 = 315 / 176 MHz, PAL 2/5 of 4.43361875 MHz.
struct Clock {
    std::int64_t numerator;
    std::int64_t denominator;
};
constexpr Clock kHalfCycles[2] = { { 39375000, 11 }, { 3546895, 1 } };

// AUDCTL ($D208, 5.3 and 5.4).
constexpr std::uint8_t kUsePoly9 = 0x80;     // the 9-bit counter in place of the 17-bit
constexpr std::uint8_t kFast1 = 0x40;     // channel 1 on the machine clock
constexpr std::uint8_t kFast3 = 0x20;     // channel 3 on the machine clock
constexpr std::uint8_t kJoin12 = 0x10;    // channel 2 counts channel 1's underflows
constexpr std::uint8_t kJoin34 = 0x08;    // channel 4 counts channel 3's underflows
constexpr std::uint8_t kHighPass1 = 0x04; // channel 1 high-passed by channel 3
constexpr std::uint8_t kHighPass2 = 0x02; // channel 2 high-passed by channel 4
constexpr std::uint8_t kSlow15 = 0x01;    // the 15 kHz clock in place of the 64 kHz

// AUDCx bits 7-4 (5.3, Distortion selection, Table 8).
constexpr std::uint8_t kNoPoly5 = 0x80;   // set: every timer pulse clocks the output
constexpr std::uint8_t kUsePoly4 = 0x40;     // noise from the 4-bit counter, else the 9/17
constexpr std::uint8_t kPure = 0x20;      // the output toggles, else samples noise
constexpr std::uint8_t kVolumeOnly = 0x10;

namespace detail {

constexpr bool Bit(const std::uint32_t* pattern, std::int64_t i) noexcept {
    return ((pattern[i >> 5] >> (i & 31)) & 1u) != 0;
}

constexpr std::int64_t Mod(std::int64_t a, std::int64_t m) noexcept {
    const std::int64_t r = a % m;
    return r < 0 ? r + m : r;
}

// The 5-bit pattern's ones in each 31 (5.4): an XNOR register never holds
// all ones, so it shows 15 ones to 16 zeros.
constexpr int kPoly5Ones = 15;

} // namespace detail

class Chip {
public:
    static constexpr int kChannels = 4;
    static constexpr std::int64_t kNever = INT64_MAX;

    // Power-up is undefined (5.2): taken as every register 0, which leaves
    // the chip in its initialisation mode, the counters and the slow clocks
    // held, until SKCTL is written.
    void Reset() noexcept { *this = Chip {}; }

    [[nodiscard]] std::int64_t Now() const noexcept { return now_; }
    // A channel's DAC input: its volume while its output is 1, else 0.
    [[nodiscard]] int Out(int channel) const noexcept { return out_[channel]; }
    [[nodiscard]] std::uint8_t Audctl() const noexcept { return audctl_; }
    [[nodiscard]] std::uint8_t Audc(int channel) const noexcept { return ch_[channel].audc; }
    [[nodiscard]] std::uint8_t Audf(int channel) const noexcept { return ch_[channel].audf; }

    // Processes every event before `to`; sink(time) follows any change of
    // the output codes.
    template <class Sink>
    void Run(std::int64_t to, Sink& sink) {
        for (;;) {
            std::int64_t next = to;
            for (const Channel& c : ch_)
                if (c.live && c.due < next)
                    next = c.due;
            for (const std::int64_t at : hpAt_)
                if (at < next)
                    next = at;
            if (next >= to)
                break;
            now_ = next;
            ShowHighPass(now_ + 1);
            // MAME's order within a cycle: channel 3, 4, 1, then 2, a high
            // channel's high-pass capture before its low channel's own pulse.
            for (const int i : { 2, 3, 0, 1 })
                if (ch_[i].live && ch_[i].due == now_)
                    Fire(i);
            if (Update())
                sink(now_);
        }
        now_ = to;
    }

    // A CPU write to $D200-$D20F at Now(), mirrors included (5.1).
    template <class Sink>
    void Write(std::uint16_t address, std::uint8_t value, Sink& sink) {
        CatchUpAll(now_);
        const int reg = address & 0x0F;
        if (reg < 8) {
            Channel& c = ch_[reg >> 1];
            if (reg & 1)
                c.audc = value;
            else
                c.audf = value;    // takes effect at the next reload (5.3, Reload timing)
        } else if (reg == 0x8) {
            WriteAudctl(value);
        } else if (reg == 0x9) {
            Stimer();
        } else if (reg == 0xF) {
            WriteSkctl(value);
        }
        Live();
        if (Update())
            sink(now_);
    }

private:
    struct Channel {
        std::uint8_t audf = 0, audc = 0;
        std::int64_t due = kNever;   // its next timer pulse
        std::int64_t last = -1;      // its last one
        std::int64_t left = 0;       // a joined low channel: pulses after `due` before its pair reloads
        bool ff = false;             // the output flip-flop
        bool live = false;
    };

    // ---- clocks -----------------------------------------------------------

    [[nodiscard]] bool Init() const noexcept { return (skctl_ & 3) == 0; }
    [[nodiscard]] bool Low(int i) const noexcept {
        return (i == 0 && (audctl_ & kJoin12)) || (i == 2 && (audctl_ & kJoin34));
    }
    [[nodiscard]] bool High(int i) const noexcept {
        return (i == 1 && (audctl_ & kJoin12)) || (i == 3 && (audctl_ & kJoin34));
    }
    // Channels 1 and 3 alone may take the machine clock (5.4); a joined
    // channel 2 or 4 counts its low channel's pulses.
    [[nodiscard]] bool Fast(int i) const noexcept {
        return (i == 0 && (audctl_ & kFast1)) || (i == 2 && (audctl_ & kFast3));
    }
    // A slow clock's pulse, in half cycles: every 28 or 114 cycles (5.4).
    [[nodiscard]] std::int64_t Tick() const noexcept { return (audctl_ & kSlow15) ? 228 : 56; }

    // The first slow pulse at or after `t`. The clocks are truncated
    // polynomial counters that pulse 19 (64 kHz) or 78 (15 kHz) cycles
    // after the initialisation mode ends (5.2, Clock reset timing), and are
    // held while it lasts.
    [[nodiscard]] std::int64_t SlowAfter(std::int64_t t) const noexcept {
        if (Init())
            return kNever;
        const std::int64_t first = 2 * epoch_ + ((audctl_ & kSlow15) ? 156 : 38);
        if (t <= first)
            return first;
        return first + (t - first + Tick() - 1) / Tick() * Tick();
    }

    // How a channel counts, to tell when AUDCTL changes it.
    [[nodiscard]] int Mode(int i) const noexcept {
        const int lowOf = High(i) ? i - 1 : i;
        return (Low(i) ? 1 : 0) | (High(i) ? 2 : 0) | (Fast(lowOf) ? 4 : 0) | ((audctl_ & kSlow15) ? 8 : 0);
    }

    // A lone channel's period: N + 4 cycles on the machine clock, N + 1
    // pulses of a slow one (5.3, Timer period).
    [[nodiscard]] std::int64_t Period(int i) const noexcept {
        const std::int64_t n = ch_[i].audf;
        return Fast(i) ? 2 * (n + 4) : Tick() * (n + 1);
    }
    // A joined pair's period, high channel `h`: N + 7 cycles, or N + 1 slow
    // pulses, N = AUDF(low) + 256 AUDF(high) (5.3, Linked timers).
    [[nodiscard]] std::int64_t PairPeriod(int h) const noexcept {
        const std::int64_t n = ch_[h - 1].audf + 256 * static_cast<std::int64_t>(ch_[h].audf);
        return Fast(h - 1) ? 2 * (n + 7) : Tick() * (n + 1);
    }
    // The joined low channel's pulses after its pair reloads: from AUDF(low),
    // then every 256 counts, AUDF(high) + 1 of them, the last three cycles
    // before the high one on the machine clock (5.3, Linked timer fire
    // timing) and on the high one's pulse on a slow clock.
    [[nodiscard]] std::int64_t LowOffset(int l) const noexcept {
        const std::int64_t n = ch_[l].audf;
        return Fast(l) ? 2 * (n + 4) : Tick() * (n + 1);
    }
    [[nodiscard]] std::int64_t LowSpacing(int l) const noexcept { return Fast(l) ? 512 : 256 * Tick(); }

    // ---- the counters -----------------------------------------------------

    // The counters step once a cycle from the initialisation mode's end, and
    // reach channels 1, 2, 3 and 4 a cycle apart, in that order (5.5, Audio
    // channel noise delays). Held, the 5-bit one reads 1 and the others 0.
    [[nodiscard]] std::int64_t PolyIndex(std::int64_t t, int i) const noexcept { return t / 2 - epoch_ - i; }

    [[nodiscard]] bool Poly5(std::int64_t t, int i) const noexcept {
        return Init() || detail::Bit(kPoly5, detail::Mod(PolyIndex(t, i), kPoly5Length));
    }

    [[nodiscard]] bool Noise(std::int64_t t, int i) const noexcept {
        if (Init())
            return false;
        const std::int64_t k = PolyIndex(t, i);
        if (ch_[i].audc & kUsePoly4)
            return detail::Bit(kPoly4, detail::Mod(k, kPoly4Length));
        if (audctl_ & kUsePoly9)
            return detail::Bit(kPoly9, detail::Mod(k, kPoly9Length));
        return detail::Bit(kPoly17, detail::Mod(k, kPoly17Length));
    }

    // ---- one pulse --------------------------------------------------------

    // A timer pulse reaches the output unless the 5-bit counter masks it
    // (AUDC bit 7 clear: MAME's rule, a pulse passes on a 1); it then
    // toggles the flip-flop or loads it with the noise (5.3, Table 8).
    void Clock(int i, std::int64_t t) noexcept {
        Channel& c = ch_[i];
        if (!(c.audc & kNoPoly5) && !Poly5(t, i))
            return;
        c.ff = (c.audc & kPure) ? !c.ff : Noise(t, i);
    }

    void Fire(int i) noexcept {
        Channel& c = ch_[i];
        const std::int64_t t = c.due;
        // A high-pass clock captures its low channel's output before that
        // channel's own pulse in the same cycle (5.3, High-pass filter).
        if (i >= 2)
            Capture(i - 2, t);
        if (High(i)) {
            // The pair reloads together: its low channel's pulses up to this
            // one land first.
            const int l = i - 1;
            if (!ch_[l].live)
                CatchUpLow(l, t + 1);
            Reload(i, t);
        } else if (Low(i)) {
            if (c.left > 0) {
                --c.left;
                c.due += LowSpacing(i);
            } else {
                c.due = kNever;
            }
        } else {
            c.due += Period(i);
        }
        c.last = t;
        Clock(i, t);
    }

    // The high-pass flip-flop of channel `low` (0 or 1) takes its channel's
    // output at a pulse of channel low + 2 when the filter is on, else it is
    // held at 1; the XOR after it sees the change 1.5 cycles later (5.3).
    void Capture(int low, std::int64_t t) noexcept {
        const bool on = (audctl_ & (low == 0 ? kHighPass1 : kHighPass2)) != 0;
        if (on && !ch_[low].live)
            CatchUp(low, t);
        Hold(low, on ? ch_[low].ff : true, t);
    }

    void Hold(int low, bool value, std::int64_t t) noexcept {
        // Nothing to show: no event (a channel 3 or 4 pulse with the filter
        // off would otherwise stop the run 1.5 cycles later for nothing).
        if (hpAt_[low] == kNever && hpShown_[low] == value)
            return;
        if (hpAt_[low] != kNever)
            hpShown_[low] = hpNext_[low];
        hpNext_[low] = value;
        hpAt_[low] = t + 3;
    }

    void ShowHighPass(std::int64_t before) noexcept {
        for (int i = 0; i < 2; ++i)
            if (hpAt_[i] < before) {
                hpShown_[i] = hpNext_[i];
                hpAt_[i] = kNever;
            }
    }

    // A joined pair's reload at `t`: the next period, and its low channel's
    // pulses within it, from the AUDF values now (5.3, Reload timing).
    void Reload(int h, std::int64_t t) noexcept {
        Channel& l = ch_[h - 1];
        ch_[h].due = t + PairPeriod(h);
        l.due = t + LowOffset(h - 1);
        l.left = ch_[h].audf;
    }

    // Starts a channel's count afresh from a reload at `t`: STIMER, the end
    // of the initialisation mode, or a change of how it counts.
    void Restart(int i, std::int64_t t) noexcept {
        const int lowOf = High(i) ? i - 1 : i;
        if (!Fast(lowOf)) {
            const std::int64_t pulse = SlowAfter(t);
            t = pulse == kNever ? kNever : pulse - Tick();
        }
        if (t == kNever) {
            ch_[i].due = kNever;
            if (Low(i))
                ch_[i].left = 0;
            return;
        }
        if (High(i))
            Reload(i, t);
        else if (!Low(i))
            ch_[i].due = t + Period(i);
    }

    // ---- registers --------------------------------------------------------

    void WriteAudctl(std::uint8_t value) noexcept {
        int before[kChannels];
        for (int i = 0; i < kChannels; ++i)
            before[i] = Mode(i);
        audctl_ = value;
        // A change of clock or joining restarts the count (our reading: the
        // manual gives no rule for a change while the timers run).
        for (const int i : { 1, 3, 0, 2 })
            if (Mode(i) != before[i] || (High(i) && Mode(i - 1) != before[i - 1]))
                Restart(i, now_);
        // A disabled filter holds its flip-flop at 1 (5.3, High-pass filter).
        if (!(audctl_ & kHighPass1))
            Hold(0, true, now_);
        if (!(audctl_ & kHighPass2))
            Hold(1, true, now_);
    }

    // STIMER reloads every timer, three cycles on, and sets every output
    // flip-flop to 1, without a pulse (5.3, Resetting the timers; Reload
    // timing). A joined pair's reload is taken at the same moment.
    void Stimer() noexcept {
        for (const int i : { 1, 3, 0, 2 })
            Restart(i, now_ + 6);
        for (Channel& c : ch_)
            c.ff = true;
    }

    // SKCTL bits 0 and 1 both clear hold the counters and the slow clocks
    // (5.2, Initialization mode); leaving it starts them from all zeros.
    void WriteSkctl(std::uint8_t value) noexcept {
        const bool wasInit = Init();
        skctl_ = value;
        if (wasInit == Init())
            return;
        if (!wasInit) {
            for (int i = 0; i < kChannels; ++i) {
                const int lowOf = High(i) ? i - 1 : i;
                if (!Fast(lowOf)) {
                    ch_[i].due = kNever;
                    ch_[i].left = 0;
                }
            }
            return;
        }
        epoch_ = now_ / 2;
        for (const int i : { 1, 3, 0, 2 }) {
            const int lowOf = High(i) ? i - 1 : i;
            if (!Fast(lowOf))
                Restart(i, now_);
        }
    }

    // ---- what is heard ----------------------------------------------------

    [[nodiscard]] bool Audible(int i) const noexcept {
        return (ch_[i].audc & 0x0F) != 0 && !(ch_[i].audc & kVolumeOnly);
    }

    // Which channels are visited: each whose output can be heard to change,
    // the high-pass clock of such a channel, and the high channel of a pair
    // whose low channel is visited, which reloads it.
    void Live() noexcept {
        bool live[kChannels];
        for (int i = 0; i < kChannels; ++i)
            live[i] = Audible(i);
        if ((audctl_ & kHighPass1) && live[0])
            live[2] = true;
        if ((audctl_ & kHighPass2) && live[1])
            live[3] = true;
        for (const int h : { 1, 3 })
            if (High(h) && live[h - 1])
                live[h] = true;
        for (int i = 0; i < kChannels; ++i)
            ch_[i].live = live[i];
    }

    // The output codes; true when one changed. Volume-only forces the
    // output on after the high-pass XOR, which channels 1 and 2 take always:
    // a disabled filter's flip-flop at 1 inverts them (5.3).
    bool Update() noexcept {
        bool changed = false;
        for (int i = 0; i < kChannels; ++i) {
            const Channel& c = ch_[i];
            bool on = c.ff;
            if (i < 2)
                on = on != hpShown_[i];
            if (c.audc & kVolumeOnly)
                on = true;
            const int code = on ? (c.audc & 0x0F) : 0;
            changed |= code != out_[i];
            out_[i] = static_cast<std::uint8_t>(code);
        }
        return changed;
    }

    // ---- catching up a channel not visited --------------------------------

    // The 5-bit counter's ones at n pulses t0 + k delta of channel i. The
    // counter's index steps delta / 2 a pulse; 31 is prime, so unless that
    // step is a multiple of it the index visits every value in 31 pulses.
    [[nodiscard]] std::int64_t Passes(int i, std::int64_t t0, std::int64_t delta, std::int64_t n) const noexcept {
        if (n <= 0)
            return 0;
        if (Init())
            return n;
        const std::int64_t g = detail::Mod(PolyIndex(t0, i), kPoly5Length);
        const std::int64_t d = detail::Mod(delta / 2, kPoly5Length);
        if (d == 0)
            return detail::Bit(kPoly5, g) ? n : 0;
        std::int64_t count = n / kPoly5Length * detail::kPoly5Ones;
        for (std::int64_t k = 0; k < n % kPoly5Length; ++k)
            count += detail::Bit(kPoly5, (g + k * d) % kPoly5Length) ? 1 : 0;
        return count;
    }

    // The last of those pulses the 5-bit counter lets through, or -1.
    [[nodiscard]] std::int64_t LastPass(int i, std::int64_t t0, std::int64_t delta, std::int64_t n) const noexcept {
        for (std::int64_t k = n - 1; k >= 0 && k >= n - kPoly5Length; --k)
            if (Poly5(t0 + k * delta, i))
                return k;
        return -1;
    }

    // The flip-flop after n pulses t0 + k delta.
    void Pulses(int i, std::int64_t t0, std::int64_t delta, std::int64_t n) noexcept {
        if (n <= 0)
            return;
        Channel& c = ch_[i];
        c.last = t0 + (n - 1) * delta;
        const bool masked = !(c.audc & kNoPoly5);
        if (c.audc & kPure) {
            if ((masked ? Passes(i, t0, delta, n) : n) & 1)
                c.ff = !c.ff;
            return;
        }
        const std::int64_t k = masked ? LastPass(i, t0, delta, n) : n - 1;
        if (k >= 0)
            c.ff = Noise(t0 + k * delta, i);
    }

    // The flip-flop after `periods` whole periods of a joined low channel,
    // the first's pulses from `base`, `count` of them `spacing` apart, each
    // period `period` later. The 5-bit counter repeats every 31 periods.
    void LowPeriods(int l, std::int64_t base, std::int64_t period, std::int64_t spacing, std::int64_t count,
                    std::int64_t periods) noexcept {
        if (periods <= 0)
            return;
        Channel& c = ch_[l];
        const std::int64_t lastBase = base + (periods - 1) * period;
        c.last = lastBase + (count - 1) * spacing;
        const bool masked = !(c.audc & kNoPoly5);
        if (c.audc & kPure) {
            std::int64_t n = periods * count;
            if (masked) {
                const std::int64_t cycle = periods < kPoly5Length ? periods : kPoly5Length;
                std::int64_t whole = 0, part = 0;
                for (std::int64_t p = 0; p < cycle; ++p) {
                    const std::int64_t s = Passes(l, base + p * period, spacing, count);
                    whole += s;
                    if (p < periods % kPoly5Length)
                        part += s;
                }
                n = periods >= kPoly5Length ? periods / kPoly5Length * whole + part : whole;
            }
            if (n & 1)
                c.ff = !c.ff;
            return;
        }
        if (!masked) {
            c.ff = Noise(c.last, l);
            return;
        }
        for (std::int64_t p = periods - 1; p >= 0 && p >= periods - kPoly5Length; --p) {
            const std::int64_t k = LastPass(l, base + p * period, spacing, count);
            if (k >= 0) {
                c.ff = Noise(base + p * period + k * spacing, l);
                return;
            }
        }
    }

    // A joined low channel's pulses before `to` in its pair's current period.
    void CatchUpLow(int l, std::int64_t to) noexcept {
        Channel& c = ch_[l];
        if (c.due >= to)
            return;
        const std::int64_t spacing = LowSpacing(l);
        std::int64_t n = (to - c.due - 1) / spacing + 1;
        if (n > c.left + 1)
            n = c.left + 1;
        Pulses(l, c.due, spacing, n);
        c.left -= n;
        if (c.left < 0) {
            c.left = 0;
            c.due = kNever;
        } else {
            c.due += n * spacing;
        }
    }

    // A channel's pulses before `to`; for a joined pair, both channels'.
    void CatchUp(int i, std::int64_t to) noexcept {
        if (Low(i) && ch_[i + 1].live) {
            CatchUpLow(i, to);
            return;
        }
        if (Low(i) || High(i)) {
            const int h = Low(i) ? i + 1 : i, l = h - 1;
            Channel& high = ch_[h];
            CatchUpLow(l, high.due < to ? high.due + 1 : to);
            if (high.due >= to)
                return;
            const std::int64_t period = PairPeriod(h);
            const std::int64_t reloads = (to - high.due - 1) / period + 1;
            const std::int64_t first = high.due;
            Pulses(h, first, period, reloads);
            // Whole periods between the reloads, then the last one's pulses
            // so far.
            LowPeriods(l, first + LowOffset(l), period, LowSpacing(l), high.audf + 1, reloads - 1);
            Reload(h, first + (reloads - 1) * period);
            CatchUpLow(l, to);
            return;
        }
        Channel& c = ch_[i];
        if (c.due >= to)
            return;
        const std::int64_t period = Period(i);
        const std::int64_t n = (to - c.due - 1) / period + 1;
        Pulses(i, c.due, period, n);
        c.due += n * period;
    }

    // Everything not visited, to `to`: the high-pass clocks first, then
    // their low channels to each capture, so the flip-flops hold what the
    // last capture took.
    void CatchUpAll(std::int64_t to) noexcept {
        for (const int i : { 2, 3 })
            if (!ch_[i].live)
                CatchUp(i, to);
        std::int64_t capture[2] = { -1, -1 };
        for (int low = 0; low < 2; ++low) {
            const std::int64_t clock = ch_[low + 2].last;
            if (!ch_[low + 2].live && !ch_[low].live && clock >= synced_)
                capture[low] = clock;
        }
        const int first = capture[0] <= capture[1] ? 0 : 1;
        for (const int low : { first, 1 - first }) {
            if (capture[low] < 0)
                continue;
            for (int i = 0; i < 2; ++i)
                if (!ch_[i].live)
                    CatchUp(i, capture[low]);
            const bool on = (audctl_ & (low == 0 ? kHighPass1 : kHighPass2)) != 0;
            Hold(low, on ? ch_[low].ff : true, capture[low]);
        }
        for (const int i : { 0, 1 })
            if (!ch_[i].live)
                CatchUp(i, to);
        ShowHighPass(to + 1);
        synced_ = to;
    }

    std::int64_t now_ = 0;
    std::int64_t epoch_ = 0;       // the cycle the counters started from
    std::int64_t synced_ = 0;      // where CatchUpAll last left the channels not visited
    Channel ch_[kChannels];
    std::uint8_t audctl_ = 0, skctl_ = 0;
    bool hpShown_[2] { true, true };   // what the XOR sees
    bool hpNext_[2] { true, true };
    std::int64_t hpAt_[2] { kNever, kNever };
    std::uint8_t out_[kChannels] {};
};

} // namespace protocodus::reboot::pokey
