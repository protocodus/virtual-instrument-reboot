#pragma once

// Computer sound driver: translates notes and controls into 6502 CPU bus
// writes onto a Computer hardware blackbox (Boards/Computer.h).
//
// The driver sets POKEY up as the computer's music players commonly did for
// exact pitch (ours, from the manual's own advice in 5.3: the machine clock
// on channels 1 and 3, each joined to the next as a 16-bit pair): two
// voices, the pairs 1+2 and 3+4, each sounding on its high channel (2 or 4)
// with its low channel silent. The distortion bits of AUDC choose its sound;
// the Filter part uses the pairs together, channel 2 high-passed by channel
// 4 (AUDCTL bit 1), so their two pulse rates beat into a sawtooth at their
// difference (5.3, High-pass filter).
//
// - Tone: pure tone ($A), the 4-bit counter ($C) and the 5-bit counter's
//   masked square ($2). A pulse train sampling a counter of period L
//   repeats every L pulses, so the tone is the pulse rate over 2, 15 or 31;
//   a period sharing a factor with L would cut the pattern short or
//   silence it (5.3, Noise sampling artifacts), so the driver takes the
//   nearest period in pitch that shares none.
// - Noise: the 17-bit counter ($8), the 5-bit-masked 17-bit ($0), the 9-bit
//   ($8 with AUDCTL bit 7), the 5-bit-masked 4-bit ($4) and the 5-bit-masked
//   9-bit ($0 with bit 7). The key picks the pulse rate (ours): the 9-bit and
//   the masked 4-bit repeat every 511 and 465 pulses and play in tune where
//   the timer reaches, the others' rate is the key's times 32, as the
//   console's long noise.
// - Filter: channel 2 at the key times the shape's ratio, channel 4 slower
//   by the key: the shape is how many of channel 2's pulses make one cycle
//   of the saw, few for a coarse staircase, many for a smooth one.
//
// POKEY has no envelope or sweep unit: the driver writes every volume.

#include "../Boards/Computer.h"
#include "DriverTypes.h"

#include <cstdint>
#include <initializer_list>

namespace protocodus::reboot {

class ComputerDriver {
public:
    static constexpr int kChannels = 2;
    static constexpr int kToneShapes = 3;
    static constexpr int kNoiseShapes = 5;
    static constexpr int kFilterShapes = 7;

    // The machine clock in cycles a second.
    [[nodiscard]] static double CyclesPerSecond(const Computer& c) noexcept { return c.ClockHz() / 2.0; }

    void Boot(Computer& c) noexcept {
        for (Shadow& s : shadow_)
            s = Shadow {};
        for (int pair = 0; pair < kChannels; ++pair)
            audf_[pair] = 0, audc_[pair] = kQuiet;
        // SKCTL $03 ends the initialisation mode, as the operating system
        // does at power-up (5.2), and starts the polynomial counters.
        c.Write(0xD20F, 0x03);
        audctl_ = kBaseAudctl;
        c.Write(0xD208, static_cast<std::uint8_t>(audctl_));
        for (int r = 0; r < 4; ++r) {
            c.Write(static_cast<std::uint16_t>(0xD200 + 2 * r), 0x00);
            c.Write(static_cast<std::uint16_t>(0xD201 + 2 * r), kQuiet);
        }
        c.FinishBoot();
    }

    // The 16-bit pulse period a key needs: P = N + 7 cycles (5.3, Linked
    // timers), N 0 to 65535.
    static constexpr std::int64_t kMinPeriod = 7;
    static constexpr std::int64_t kMaxPeriod = 65535 + 7;

    // Pulses per output cycle of a Tone shape, and the pattern its period
    // must share no factor with. Grit toggles on the poly5's ones: 15 in
    // each 31 (5.3's pattern 0000011100100010101111011010011), an odd count,
    // so the square comes back to its start only after 62 pulses.
    static constexpr int kToneLength[kToneShapes] = { 2, 15, 62 };
    static constexpr int kTonePattern[kToneShapes] = { 1, 15, 31 };
    // Noise shapes: the pulses per cycle the key is set to (ours, above),
    // and the pattern lengths the period must share no factor with. Crackle
    // masks the 17-bit pattern with the 5-bit one, so its period must miss
    // 31 as well as 131071: a period of 31's multiple sampled the 5-bit
    // pattern at one place every pulse, and the key fell silent or 30 dB
    // down (1.1.3; F#0 on NTSC, five keys on PAL), as Rattle's 15841 and
    // Growl's 465 already keep 31 out.
    static constexpr int kNoiseRate[kNoiseShapes] = { 32, 32, 511, 465, 511 };
    static constexpr std::int64_t kNoiseLength[kNoiseShapes] = { 131071, 131071LL * 31, 511, 465, 15841 };
    // Filter shapes: channel 2's pulses per cycle of the saw.
    // A saw of 64 pulses is in tune almost nowhere above the bass (BeatFor),
    // so the longest is 32.
    static constexpr int kFilterRatio[kFilterShapes] = { 4, 6, 8, 12, 16, 24, 32 };

    [[nodiscard]] static bool PeriodFor(const Computer& c, Voice voice, double hz, int shape,
                                        std::int64_t& period) noexcept {
        if (!(hz > 0.0))
            return false;
        const double clock = CyclesPerSecond(c);
        switch (voice) {
        case Voice::Distortion: {
            const int s = Clamp(shape, 0, kToneShapes - 1);
            const std::int64_t p = Nearest(clock / (kToneLength[s] * hz), kTonePattern[s]);
            if (p < kMinPeriod || p > kMaxPeriod)
                return false;
            period = p - kMinPeriod;
            return true;
        }
        case Voice::Noise: {
            const int s = Clamp(shape, 0, kNoiseShapes - 1);
            double p = clock / (kNoiseRate[s] * hz);
            p = p < kMinPeriod ? kMinPeriod : p > kMaxPeriod ? kMaxPeriod : p;
            std::int64_t q = Nearest(p, kNoiseLength[s]);
            if (q > kMaxPeriod)
                q = Nearest(kMaxPeriod - 1.0, kNoiseLength[s]);
            if (q < kMinPeriod)
                q = Nearest(kMinPeriod + 1.0, kNoiseLength[s]);
            period = q - kMinPeriod;
            return true;
        }
        case Voice::HighPass:
            return BeatFor(clock, hz, kFilterRatio[Clamp(shape, 0, kFilterShapes - 1)], period);
        default:
            return false;
        }
    }

    // The saw's frequency for a Filter period (both pairs' N), and the
    // pitch of the others, as the chip plays them.
    [[nodiscard]] static double Frequency(const Computer& c, Voice voice, int shape, std::int64_t period) noexcept {
        const double clock = CyclesPerSecond(c);
        if (voice == Voice::HighPass) {
            const double fast = static_cast<double>((period >> 16) + kMinPeriod);
            const double slow = static_cast<double>((period & 0xFFFF) + kMinPeriod);
            return clock / fast - clock / slow;
        }
        const double pulses = voice == Voice::Noise ? kNoiseRate[Clamp(shape, 0, kNoiseShapes - 1)]
                                                    : kToneLength[Clamp(shape, 0, kToneShapes - 1)];
        return clock / (pulses * static_cast<double>(period + kMinPeriod));
    }

    [[nodiscard]] static int QuantizeVolume(double gain) noexcept {
        if (gain <= 0.0)
            return 0;
        if (gain >= 1.0)
            return 15;
        const int v = static_cast<int>(gain * 15.0 + 0.5);
        return v < 0 ? 0 : v > 15 ? 15 : v;
    }

    void Start(Computer& c, int channel, const ChannelSettings& s) noexcept { Write(c, channel, s, true); }
    void Change(Computer& c, int channel, const ChannelSettings& s) noexcept { Write(c, channel, s, false); }

    void Stop(Computer& c, int channel) noexcept {
        ChannelSettings s;
        s.voice = shadow_[channel].voice;
        s.period = shadow_[channel].period;
        s.shape = shadow_[channel].shape;
        Write(c, channel, s, false);
    }

private:
    struct Shadow {
        bool active = false;
        Voice voice = Voice::Distortion;
        std::int64_t period = -1;
        int shape = -1;
    };

    // Channels 1 and 3 on the machine clock, each pair joined.
    static constexpr int kBaseAudctl = pokey::kFast1 | pokey::kFast3 | pokey::kJoin12 | pokey::kJoin34;
    // A silent low channel: pure tone, volume 0, so nothing masks or samples it.
    static constexpr std::uint8_t kQuiet = 0xA0;
    static constexpr int kToneBits[kToneShapes] = { 0xA0, 0xC0, 0x20 };
    static constexpr int kNoiseBits[kNoiseShapes] = { 0x80, 0x00, 0x80, 0x40, 0x00 };
    static constexpr bool kNoisePoly9[kNoiseShapes] = { false, false, true, false, true };

    static int Clamp(int v, int lo, int hi) noexcept { return v < lo ? lo : v > hi ? hi : v; }

    // The whole period nearest `p` in pitch (DriverTypes.h, NearestCount)
    // that shares no factor with `length` (1: any): the nearest count, else
    // the nearer in pitch of the two a step further either side.
    static std::int64_t Nearest(double p, std::int64_t length) noexcept {
        const std::int64_t n = NearestCount(p);
        if (length <= 1 || Gcd(n, length) == 1)
            return n;
        for (std::int64_t step = 1; step < 64; ++step) {
            std::int64_t best = 0;
            double bestRatio = 0.0;
            for (const std::int64_t q : { n - step, n + step }) {
                if (q < 1 || Gcd(q, length) != 1)
                    continue;
                const double ratio = static_cast<double>(q) > p ? static_cast<double>(q) / p : p / static_cast<double>(q);
                if (best == 0 || ratio < bestRatio)
                    best = q, bestRatio = ratio;
            }
            if (best != 0)
                return best;
        }
        return n;
    }

    static std::int64_t Gcd(std::int64_t a, std::int64_t b) noexcept {
        while (b != 0) {
            const std::int64_t t = a % b;
            a = b;
            b = t;
        }
        return a;
    }

    // Channel 2's period P and channel 4's P + d, as both pairs' N in
    // (N2 << 16) | N4, for a saw at `hz` about `ratio` of channel 2's pulses
    // long. The saw is their pulse rates' difference, clock d / (P (P + d))
    // (5.6), a = (P + d) / d pulses long. It repeats exactly only when d
    // divides P, so both rates are whole multiples of it; otherwise where
    // its steps fall against the reset wanders by up to one pulse, 1 / a of
    // a cycle, from cycle to cycle. Two kinds of pair are looked at: every
    // exact one, a from 3 to twice the ratio (clock / (a (a - 1) k)), and
    // those near the ratio's own P (clock / (ratio hz), within an eighth of
    // it, 32 to 256). Of those within 2 cents of the key, the one that
    // strays least from the ratio, counting a wandering pair's 1 / a as
    // straying; else the nearest in pitch (all ours: the highest keys leave
    // no long saw in tune).
    static bool BeatFor(double clock, double hz, int ratio, std::int64_t& period) noexcept {
        // 2 cents: 2^(2/1200).
        static constexpr double kClose = 1.0011559929;
        bool found = false;
        double bestError = 0.0, bestStray = 0.0;
        std::int64_t best = 0;
        const auto consider = [&](std::int64_t p, std::int64_t d) {
            if (d < 1 || p < kMinPeriod || p + d > kMaxPeriod)
                return;
            const double pd = static_cast<double>(p), dd = static_cast<double>(d);
            const double f = clock * dd / (pd * (pd + dd));
            const double error = f > hz ? f / hz : hz / f;
            const bool close = error <= kClose, bestClose = found && bestError <= kClose;
            // Rule a pair out before its stray, which only ranks pairs in
            // tune: most of the thousand looked at are not, and the stray's
            // division and logarithm were most of a note-on's cost.
            if (found && (close ? false : bestClose || !(error < bestError)))
                return;
            double stray = 0.0;
            if (close) {
                const double a = (pd + dd) / dd;
                stray = a > ratio ? a / ratio : ratio / a;
                stray = Log2Approx(stray) + (p % d == 0 ? 0.0 : 1.0 / a);
                if (bestClose && !(stray < bestStray))
                    return;
            }
            found = true;
            bestError = error;
            bestStray = stray;
            best = ((p - kMinPeriod) << 16) | (p + d - kMinPeriod);
        };
        for (std::int64_t a = 3; a <= 2 * ratio; ++a) {
            const auto k = static_cast<std::int64_t>(clock / (static_cast<double>(a * (a - 1)) * hz));
            consider((a - 1) * k, k);
            consider((a - 1) * (k + 1), k + 1);
        }
        // An exact pair at the ratio itself strays not at all, and only a
        // smaller stray replaces the best: in tune, nothing can beat it.
        // Through the bass the exact pairs are fine enough to reach it, and
        // the search near the ratio, most of a note-on's cost, is skipped.
        if (found && bestError <= kClose && bestStray == 0.0) {
            period = best;
            return true;
        }
        const auto centre = static_cast<std::int64_t>(clock / (ratio * hz) + 0.5);
        const std::int64_t reach = centre / 8 < 32 ? 32 : centre / 8 > 256 ? 256 : centre / 8;
        for (std::int64_t p = centre - reach; p <= centre + reach; ++p) {
            if (p < kMinPeriod || clock <= hz * static_cast<double>(p))
                continue;
            const double pd = static_cast<double>(p);
            const auto d = static_cast<std::int64_t>(hz * pd * pd / (clock - hz * pd));
            consider(p, d);
            consider(p, d + 1);
        }
        if (!found)
            return false;
        period = best;
        return true;
    }

    // log2(x) for x >= 1 to a few per cent, enough to rank strays without
    // libm: the exponent, then two terms of the mantissa's series.
    static double Log2Approx(double x) noexcept {
        double e = 0.0;
        while (x >= 2.0)
            x *= 0.5, e += 1.0;
        const double t = (x - 1.0) / (x + 1.0);
        return e + 2.0 * (t + t * t * t / 3.0) * 1.4426950408889634;
    }

    [[nodiscard]] static int AudctlFor(Voice voice, int shape) noexcept {
        if (voice == Voice::HighPass)
            return kBaseAudctl | pokey::kHighPass2;
        if (voice == Voice::Noise && kNoisePoly9[Clamp(shape, 0, kNoiseShapes - 1)])
            return kBaseAudctl | pokey::kUsePoly9;
        return kBaseAudctl;
    }

    [[nodiscard]] static int DistortionOf(Voice voice, int shape) noexcept {
        switch (voice) {
        case Voice::Noise: return kNoiseBits[Clamp(shape, 0, kNoiseShapes - 1)];
        case Voice::HighPass: return 0xA0;
        default: return kToneBits[Clamp(shape, 0, kToneShapes - 1)];
        }
    }

    // A pair's AUDF registers, written only where they change: a new period
    // takes effect at the pair's next reload (5.3), so a vibrato never cuts
    // a pulse short.
    void SetPeriod(Computer& c, int pair, std::int64_t n) noexcept {
        const std::uint16_t base = static_cast<std::uint16_t>(0xD200 + 4 * pair);
        const std::int64_t old = audf_[pair];
        if (old < 0 || (n & 0xFF) != (old & 0xFF))
            c.Write(base, static_cast<std::uint8_t>(n & 0xFF));
        if (old < 0 || (n >> 8) != (old >> 8))
            c.Write(static_cast<std::uint16_t>(base + 2), static_cast<std::uint8_t>(n >> 8));
        audf_[pair] = n;
    }

    // A pair's high channel's AUDC (channel 2 or 4).
    void SetAudc(Computer& c, int pair, int value) noexcept {
        if (value == audc_[pair])
            return;
        c.Write(static_cast<std::uint16_t>(0xD203 + 4 * pair), static_cast<std::uint8_t>(value));
        audc_[pair] = value;
    }

    void Write(Computer& c, int channel, const ChannelSettings& s, bool start) noexcept {
        Shadow& sh = shadow_[channel];
        const bool trigger = start || !sh.active;
        const int audctl = AudctlFor(s.voice, s.shape);
        if (audctl != audctl_) {
            c.Write(0xD208, static_cast<std::uint8_t>(audctl));
            audctl_ = audctl;
        }
        const int audc = DistortionOf(s.voice, s.shape) | Clamp(s.volume, 0, 15);
        if (s.voice == Voice::HighPass) {
            // The Filter plays on both pairs, from channel 0's place.
            SetPeriod(c, 0, s.period >> 16);
            SetPeriod(c, 1, s.period & 0xFFFF);
            SetAudc(c, 1, kQuiet);
            // STIMER starts both timers together, so each note's saw begins
            // on the same step (ours).
            if (trigger)
                c.Write(0xD209, 0x00);
            SetAudc(c, 0, audc);
        } else {
            SetPeriod(c, channel, s.period);
            SetAudc(c, channel, audc);
        }
        sh.active = true;
        sh.voice = s.voice;
        sh.period = s.period;
        sh.shape = s.shape;
    }

    Shadow shadow_[kChannels];
    int audctl_ = kBaseAudctl;
    std::int64_t audf_[kChannels] { 0, 0 };   // as Boot leaves them
    int audc_[kChannels] { kQuiet, kQuiet };
};

} // namespace protocodus::reboot
