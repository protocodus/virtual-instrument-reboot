#pragma once

// Console sound driver: translates notes and controls into legal 6502 CPU
// bus writes onto a Console hardware blackbox (Boards/Console.h) and its
// active Famicom cartridge chip.
//
// - QuantizeVolume exposes each chip's native volume resolution: 0..15 on the
//   APU pulses/noise, VRC6 pulses, MMC5 pulses, Namco 163 and Sunsoft 5B;
//   0..1 gate on the APU triangle; 0..32 on the FDS ($4080); and 0..42 on the
//   VRC6 sawtooth accumulator rate ($B000).
// - On FDS above its 12-bit single-cycle ceiling (~1747 Hz, MIDI 94-108) and
//   8-channel Namco 163 above ~3728 Hz (MIDI 107-108), the driver folds
//   multiple harmonic cycles into the wavetable or halves the wavetable length,
//   playing the full piano compass on the cartridge chip itself.
// - Namco 163 uses $F800 auto-increment burst writes; Sunsoft 5B writes its
//   $C000 register latch only when the selected register changes.
// - The chip's own units, when the playing layer asks for them: the APU's and
//   the MMC5's envelopes (bit 4 of $4000 clear), restarted by the trigger;
//   the disk unit's volume envelope ($4080 bit 7 clear), from the gain a
//   direct write leaves; the 5B's one envelope (R11-R13), restarted by its
//   shape; and the APU pulses' sweeps ($4001), written before a trigger,
//   after which the driver leaves the pulse's period to its sweep, which
//   stops at about an octave (from 1.1.0, Frame).

#include "../Boards/Console.h"
#include "DriverTypes.h"
#include "Waves.h"

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <cstdint>

namespace protocodus::reboot {

class ConsoleDriver {
public:
    static constexpr int kApuChannels = 4;
    static constexpr int kMaxChannels = kApuChannels + 8;

    void Boot(Console& c, int n163Channels, int bias) noexcept {
        n163Count_ = Clamp(n163Channels, 1, 8);
        for (Shadow& s : shadow_)
            s = Shadow {};
        lastS5bAddr_ = -1;
        s5bMixer_ = 0x3F;

        // A sound driver's start: frame IRQs off, the four channels on, the
        // pulses' sweeps negating (so the sweep cannot mute a low note:
        // NESdev, "APU Sweep"), everything silent at constant volume. The
        // $4017 write restarts the frame counter's 4-step sequence 3 CPU
        // cycles after it on an even cycle, 4 on an odd one (NESdev, APU
        // Frame Counter): the half frames that clock the sweeps fall from
        // there.
        region_ = c.Apu().RegionIndex();
        frameCycles_ = region_ == 1 ? 33248 : 29781;   // a frame, rounded up (Machine::FramePeriod)
        const std::int64_t reset = c.NextWriteCycle();
        sequenceStart_ = reset + ((reset & 1) == 0 ? 3 : 4);
        halfBase_ = 0;
        for (int i = 0; i < 2; ++i) {
            sweeps_[i] = SweepCount {};
            sweeps_[i].ones = i == 0;
            watches_[i] = SweepWatch {};
        }
        c.Write(0x4017, 0x40);
        c.Write(0x4015, 0x0F);
        c.Write(0x4000, 0x30);
        c.Write(0x4004, 0x30);
        c.Write(0x400C, 0x30);
        WriteSweep(c, 0, 0x08);
        WriteSweep(c, 1, 0x08);
        c.Write(0x4008, 0x00);
        c.Write(0x4011, static_cast<std::uint8_t>(bias & 0x7F));

        switch (c.CartridgeType()) {
        case Console::kMmc5:
            c.Write(0x5015, 0x03);
            c.Write(0x5000, 0x30);
            c.Write(0x5004, 0x30);
            break;
        case Console::kN163:
            c.Write(0xE000, 0x00);
            c.Write(0xF800, 0x7F);
            c.Write(0x4800, static_cast<std::uint8_t>((n163Count_ - 1) << 4));
            break;
        case Console::kFds:
            c.Write(0x4023, 0x83);
            c.Write(0x4080, 0x80);
            c.Write(0x4084, 0x80);
            c.Write(0x4089, 0x00);
            c.Write(0x408A, 0xE8);
            break;
        case Console::k5B:
            S5BWrite(c, 7, s5bMixer_);
            break;
        default:
            break;
        }
        c.FinishBoot();
    }

    [[nodiscard]] int Channels(const Console& c) const noexcept {
        switch (c.CartridgeType()) {
        case Console::kVrc6: case Console::k5B: return kApuChannels + 3;
        case Console::kMmc5: return kApuChannels + 2;
        case Console::kN163: return kApuChannels + n163Count_;
        case Console::kFds: return kApuChannels + 1;
        default: return kApuChannels;
        }
    }

    [[nodiscard]] static Voice VoiceOf(const Console& c, int channel) noexcept {
        switch (channel) {
        case 0: case 1: return Voice::Pulse;
        case 2: return Voice::Triangle;
        case 3: return Voice::Noise;
        default: break;
        }
        switch (c.CartridgeType()) {
        case Console::kVrc6: return channel == 6 ? Voice::Saw : Voice::Pulse;
        case Console::kMmc5: return Voice::Pulse;
        case Console::kN163: return Voice::Wave;
        case Console::kFds: return Voice::ModWave;
        default: return Voice::Tone;
        }
    }

    [[nodiscard]] static bool EightDuties(const Console& c, int channel) noexcept {
        return c.CartridgeType() == Console::kVrc6 && channel >= 4 && channel < 6;
    }

    // The APU's envelope (NESdev, APU Envelope; spec): with bit 4 of $4000
    // clear, a trigger starts it at 15 and every V + 1 quarter frames it falls
    // a step (V the low nibble, so paces 1 to 16), to 0. The quarter frame is
    // a quarter of the 4-step sequence $4017 = $40 leaves (APU Frame
    // Counter). The MMC5's pulses have the same unit on their own 241 Hz
    // clock (Chips/Famicom.h). The triangle, the DMC, the VRC6's and the
    // 163's channels have none.
    [[nodiscard]] static EnvelopeUnit EnvelopeOf(const Console& c, int channel) noexcept {
        if (channel == 0 || channel == 1 || channel == 3)
            return { 16, static_cast<double>(nes::kFrame[c.Apu().RegionIndex()][0].length) / 4.0, false, false };
        if (c.CartridgeType() == Console::kMmc5 && (channel == kApuChannels || channel == kApuChannels + 1))
            return { 16, static_cast<double>(famicom::Mmc5::kFramePeriod), false, false };
        // The disk unit's volume envelope (NESdev, FDS audio; spec): $4080
        // with bit 7 clear moves the gain one step every 8 x (speed + 1) x
        // (master + 1) cycles, up to 32 or down to 0, from the gain a direct
        // write left; the master is $408A, the BIOS's $E8 (Boot).
        if (c.CartridgeType() == Console::kFds && channel == kApuChannels)
            return { 64, 8.0 * (0xE8 + 1), true, true, 32, false };
        // The 5B's one envelope for its three channels (the AY-3-8910 data
        // manual; spec): 32 steps of E x 16 cycles each (Chips/Ay8910.h), two
        // to a volume step, so a volume step at period 1 is 32 cycles. We
        // play its shapes that fall once ($09) or climb once ($0D), from
        // the top or the bottom.
        if (c.CartridgeType() == Console::k5B && channel >= kApuChannels && channel < kApuChannels + 3)
            return { 0xFFFF, 32.0, true, false, 15, true };
        return {};
    }

    // The APU's pulses have sweeps; the MMC5's do not (NESdev, MMC5 audio).
    [[nodiscard]] static bool HasSweep(int channel) noexcept { return channel == 0 || channel == 1; }

    [[nodiscard]] static int QuantizeVolume(int, Voice voice, double gain) noexcept {
        if (voice == Voice::Triangle)
            return gain > 0.0 ? 1 : 0;
        if (voice == Voice::ModWave)
            return QuantizeGain(gain, 32);
        if (voice == Voice::Saw)
            return QuantizeGain(gain, 42);
        if (voice == Voice::Tone) {
            // The 5B's DAC steps 3 dB a volume step (ours, 1.1.3): a linear
            // quantizer put Level 12 5 dB and velocity 30 12 dB under every
            // other sound, so its step is the one nearest the gain in dB.
            if (!(gain > 0.0))
                return 0;
            const int step = 15 + static_cast<int>(dsp::math::Lround(dsp::math::GainToDecibels(gain) / 3.0));
            return step < 1 ? (gain >= 1.0 / 15.0 ? 1 : 0) : step > 15 ? 15 : step;
        }
        return QuantizeGain(gain, 15);
    }

    // Each channel's effective period register value for `hz`; false when out
    // of reach. For FDS and N163 above single-cycle pitch ceilings, encodes
    // `reg * mult` so `Expected()` stays uniform across the piano compass.
    [[nodiscard]] bool PeriodFor(const Console& c, int channel, Voice, double hz, int shape,
                                 std::int64_t& period) const noexcept {
        if (hz <= 0.0)
            return false;
        const double cpu = c.CpuHz();
        switch (channel) {
        case 0: case 1:
            // CPU / (16 (t + 1)); t under 8 is muted by the sweep unit.
            period = NearestCount(cpu / (16.0 * hz)) - 1;
            return period >= 8 && period <= 0x7FF;
        case 2:
            // CPU / (32 (t + 1)); t under 2 is ultrasonic.
            period = NearestCount(cpu / (32.0 * hz)) - 1;
            return period >= 2 && period <= 0x7FF;
        case 3:
            period = NoiseFor(c, hz, (shape & 1) != 0);
            return true;
        default:
            break;
        }
        switch (c.CartridgeType()) {
        case Console::kVrc6:
            period = NearestCount(cpu / ((channel == 6 ? 14.0 : 16.0) * hz)) - 1;
            return period >= 0 && period <= 0xFFF;
        case Console::kMmc5:
            // The MMC5's pulses have no sweep unit, so no low-period mute.
            period = NearestCount(cpu / (16.0 * hz)) - 1;
            return period >= 0 && period <= 0x7FF;
        case Console::kN163: {
            const int baseLen = N163BaseLength();
            for (int mult = 1; mult <= 4 && baseLen / mult >= 4; mult *= 2) {
                const int len = baseLen / mult;
                const std::int64_t reg = NearestCount(hz * 15.0 * n163Count_ * 65536.0 * len / cpu);
                if (reg >= 1 && reg <= 0x3FFFF) {
                    period = reg * mult;
                    return true;
                }
            }
            return false;
        }
        case Console::kFds: {
            for (int mult : { 1, 2, 4 }) {
                const std::int64_t reg = NearestCount(hz * 4194304.0 / (cpu * mult));
                if (reg >= 1 && reg <= 0xFFF) {
                    period = reg * mult;
                    return true;
                }
            }
            return false;
        }
        case Console::k5B:
            // CPU / (32 TP).
            period = NearestCount(cpu / (32.0 * hz));
            return period >= 1 && period <= 0xFFF;
        default:
            return false;
        }
    }

    void Start(Console& c, int channel, const ChannelSettings& s) noexcept { Write(c, channel, s, true); }
    void Change(Console& c, int channel, const ChannelSettings& s) noexcept { Write(c, channel, s, false); }

    void Stop(Console& c, int channel) noexcept {
        ChannelSettings s;
        s.voice = shadow_[channel].voice;
        s.period = shadow_[channel].period;
        s.shape = shadow_[channel].shape;
        s.mod = shadow_[channel].mod;
        Write(c, channel, s, false);
    }

    // A frame of the player's, the next at about `next`: the APU pulses'
    // sweeps stopped at about an octave.
    //
    // Ours (1.1.0; owner, 2026-12-10), a player routine's technique: the
    // chip's sweep units run as they do, and the driver counts their steps
    // from the rules and clocks the documents give (NESdev, APU Sweep and
    // APU Frame Counter): each divider runs on every half frame from the
    // driver's start, as the driver's own $4001 writes reload it. Of the
    // periods a sweep reaches while it does not mute its pulse, the one
    // nearest half or twice the trigger's count (an octave up or down) is
    // its stop; at the frame nearest it the driver writes $08, disabled
    // and negating with shift 0, which never mutes a note (Boot). The
    // pulse's period stays where the sweep left it until the next trigger.
    // At the sweep's pace 1 it steps on both half frames, twice a frame, so
    // the stop can land a step either side.
    void Frame(Console& c, std::int64_t next) noexcept {
        for (int channel = 0; channel < 2; ++channel)
            StopSweep(c, channel, next);
    }

    void SetBias(Console& c, int level) noexcept {
        c.Write(0x4011, static_cast<std::uint8_t>(level & 0x7F));
    }

private:
    struct Shadow {
        bool active = false;
        Voice voice = Voice::Pulse;
        std::int64_t period = -1;
        std::int64_t regPitch = -1;
        int volume = -1;
        int shape = -1;
        int mod = -1;
        int mult = 1;
        int control = -1;        // what the channel's $4000 (or $5000) holds
        int pace = 0;            // the envelope it was triggered with
        bool up = false;
        int sweepRegister = 0x08;  // what $4001 holds, as Boot leaves it
        bool sweep = false;      // the pulse sweeps: its period is the sweep's
    };

    // $4000's low six bits (and $400C's, $5000's): the length counter halted
    // and the volume constant, or the envelope at pace V + 1.
    static int ControlBits(const ChannelSettings& s, int volume) noexcept {
        const int pace = Clamp(s.pace, 0, 16);
        return pace == 0 ? 0x30 | volume : pace - 1;
    }

    // The length a trigger loads ($4003 bits 7-3): index 31 under the halt
    // bit, where it does not count; else index 1, 254 half frames (APU
    // Length Counter), longer than the slowest envelope's 240 quarter frames.
    static int LengthBits(const ChannelSettings& s) noexcept {
        return s.pace > 0 ? 0x08 : 0xF8;
    }

    static bool NewEnvelope(const Shadow& sh, const ChannelSettings& s) noexcept {
        return s.pace > 0 && (s.pace != sh.pace || s.up != sh.up);
    }

    // An APU pulse's sweep unit as the driver counts it (NESdev, APU Sweep;
    // spec): its divider, clocked on every half frame, steps the period to
    // the target whenever it is at 0 with the unit enabled, a shift and the
    // pulse not muted, then reloads with P (or counts down); a $4001 write
    // reloads it at the next half frame. The target is the period plus or
    // minus period >> shift (pulse 1 negates in ones' complement), and the
    // pulse is muted under period 8 or with a target past $7FF.
    struct SweepCount {
        int reg = 0x08;          // what $4001 holds
        int period = 0;          // the pulse's period register t
        int divider = 0, steps = 0;
        bool reload = false, ones = false;
        std::int64_t half = 0;   // the half frames counted

        [[nodiscard]] int Target() const noexcept {
            const int change = period >> (reg & 7);
            return (reg & 8) ? period - change - (ones ? 1 : 0) : period + change;
        }
        [[nodiscard]] bool Muted() const noexcept { return period < 8 || Target() > 0x7FF; }
        [[nodiscard]] bool Sweeps() const noexcept { return (reg & 0x80) && (reg & 7); }
        void Step() noexcept {
            const int target = Target();
            period = target < 0 ? 0 : target;
            ++steps;
        }
        void Clock() noexcept {
            if (divider == 0 && Sweeps() && !Muted())
                Step();
            if (divider == 0 || reload) {
                divider = (reg >> 4) & 7;
                reload = false;
            } else {
                --divider;
            }
        }
        // Every half frame before `cycle`; while the unit cannot step, the
        // divider's count at once.
        void RunTo(std::int64_t cycle, const ConsoleDriver& d) noexcept {
            const std::int64_t due = d.HalvesBefore(cycle);
            if (due <= half)
                return;
            if (!Sweeps()) {
                std::int64_t n = due - half;
                if (reload) {
                    divider = (reg >> 4) & 7;
                    reload = false;
                    --n;
                }
                const std::int64_t length = ((reg >> 4) & 7) + 1;
                divider = static_cast<int>(((divider - n) % length + length) % length);
                half = due;
                return;
            }
            for (; half < due; ++half)
                Clock();
        }
    };

    struct SweepWatch {
        bool on = false;
        int start = 0;     // the trigger's count, t + 1
        int target = 0;    // the step to stop after
        int from = 0;      // the steps counted at the trigger
    };

    // The half frames before `cycle`: the 4-step sequence's second and
    // fourth steps (NESdev, APU Frame Counter), from its last restart, after
    // the `halfBase_` counted before it.
    [[nodiscard]] std::int64_t HalvesBefore(std::int64_t cycle) const noexcept {
        if (cycle <= sequenceStart_)
            return halfBase_;
        const nes::FrameSequence& f = nes::kFrame[region_][0];
        const std::int64_t into = cycle - sequenceStart_;
        const std::int64_t whole = into / f.length, rest = into % f.length;
        return halfBase_ + 2 * whole + (rest > f.at[1] ? 1 : 0) + (rest > f.at[3] ? 1 : 0);
    }

    // A held note's period across a change of its high bits, without $4003
    // and so without restarting its sequencer and envelope: a vibrato
    // across them clicked and started the note again five or six times a
    // second, on the few keys whose period sits at a multiple of 256 (F1,
    // A2; owner, 2026-12-11). Ours (1.1.3), a player routine's technique
    // (NESdev, APU Sweep; the sweep unit's period write does not touch the
    // sequencer): the low byte to $FF (up) or $00 (down), the sweep enabled
    // at P 0 and shift 7, adding (up) or negating, so its target is in the
    // next high value whatever the low byte; a $4017 write of $C0, whose
    // 5-step mode clocks a half frame at its restart; then the frame
    // counter back to its 4-step sequence ($40, as Boot) and the sweep off.
    // The restart clocks every unit's quarter and half frame once more: an
    // envelope or a length counter steps a frame's quarter early there. A
    // step the unit's count cannot vouch for (its divider not at 0, or a
    // half frame of the sequence landing between the writes) falls back
    // to $4003. False when it did.
    bool CarryHigh(Console& c, int channel, std::int64_t period) noexcept {
        if (shadow_[channel].sweepRegister != 0x08)
            return false;
        const std::uint16_t base = static_cast<std::uint16_t>(0x4000 + 4 * channel);
        SweepCount& count = sweeps_[channel];
        const int want = static_cast<int>((period >> 8) & 7);
        for (int guard = 0; guard < 8 && (count.period >> 8) != want; ++guard) {
            count.RunTo(c.NextWriteCycle(), *this);
            if (count.divider != 0)
                return false;
            const bool up = want > (count.period >> 8);
            const int from = count.period >> 8;
            c.Write(base + 2, up ? 0xFF : 0x00);
            count.period = (count.period & 0x700) | (up ? 0xFF : 0x00);
            WriteSweep(c, channel, up ? 0x87 : 0x8F);
            const std::int64_t w = c.NextWriteCycle();
            const std::int64_t reset = w + ((w & 1) == 0 ? 3 : 4);
            c.Write(0x4017, 0xC0);
            for (SweepCount& k : sweeps_)
                k.RunTo(reset, *this);
            const std::int64_t halves = HalvesBefore(reset) + 1;
            for (SweepCount& k : sweeps_) {
                k.Clock();
                k.half = halves;
            }
            halfBase_ = halves;
            sequenceStart_ = reset;     // the 5-step sequence's first step is far off
            const std::int64_t w2 = c.NextWriteCycle();
            c.Write(0x4017, 0x40);
            sequenceStart_ = w2 + ((w2 & 1) == 0 ? 3 : 4);
            WriteSweep(c, channel, 0x08);
            if ((count.period >> 8) != from + (up ? 1 : -1))
                return false;
        }
        return (count.period >> 8) == want;
    }

    // A $4001 write: the unit counted to the cycle it lands on, then
    // reloaded.
    void WriteSweep(Console& c, int channel, int value) noexcept {
        SweepCount& count = sweeps_[channel];
        count.RunTo(c.NextWriteCycle(), *this);
        count.reg = value;
        count.reload = true;
        c.Write(static_cast<std::uint16_t>(0x4001 + 4 * channel), static_cast<std::uint8_t>(value));
    }

    // How far `count` is from an octave off `start`, as a ratio: 1 is an
    // octave up or down exactly.
    static double OctaveMiss(int start, int count) noexcept {
        const double c = static_cast<double>(count), s = static_cast<double>(start);
        const double r = count <= start ? 2.0 * c / s : c / (2.0 * s);
        return r >= 1.0 ? r : 1.0 / r;
    }

    // A pulse triggered: the sweep's stop, the step whose count is nearest
    // an octave off the trigger's among those that leave the pulse
    // unmuted.
    void Watch(int channel, bool sweeps) noexcept {
        SweepWatch& w = watches_[channel];
        w = SweepWatch {};
        SweepCount c = sweeps_[channel];
        if (!sweeps || !c.Sweeps() || c.Muted())
            return;
        w.start = c.period + 1;
        w.from = c.steps;
        double best = OctaveMiss(w.start, w.start);
        for (int k = 1; k <= 2048; ++k) {
            const int before = c.period;
            c.Step();
            if (c.Muted() || c.period == before)
                break;
            const double miss = OctaveMiss(w.start, c.period + 1);
            if (miss < best)
                best = miss, w.target = k;
            else if (k > w.target)
                break;   // past the octave, and farther from here on
        }
        w.on = true;
    }

    // The stop's frame (Frame): now, or at about `next`.
    void StopSweep(Console& c, int channel, std::int64_t next) noexcept {
        SweepWatch& w = watches_[channel];
        if (!w.on)
            return;
        SweepCount& now = sweeps_[channel];
        now.RunTo(c.NextWriteCycle(), *this);
        const int done = now.steps - w.from;
        if (now.Muted()) {
            w.on = false;
            return;
        }
        bool stop = done >= w.target;
        if (!stop) {
            SweepCount later = now;
            later.RunTo(next, *this);
            const int ahead = later.steps - w.from;
            // Muted before the next frame, or past the stop by then: of this
            // frame and the next, the one within a step of the stop, and of
            // two such the nearer an octave.
            if (later.Muted()) {
                stop = true;
            } else if (ahead > w.target) {
                const bool nowNear = w.target - done <= 1, laterNear = ahead - w.target <= 1;
                stop = nowNear != laterNear ? nowNear
                                            : OctaveMiss(w.start, now.period + 1) <= OctaveMiss(w.start, later.period + 1);
            }
        }
        if (stop) {
            WriteSweep(c, channel, 0x08);
            shadow_[channel].sweepRegister = 0x08;
            w.on = false;
        }
    }

    // $4001 (NESdev, APU Sweep; spec): enabled, the divider's period P (P + 1
    // half frames), negate (the period falls, so the pitch rises), the shift.
    // A step's size `amount` 1 to 7 is 8 - shift. No sweep is $08, negating
    // with shift 0, which never mutes a low note (Boot).
    static int SweepRegister(const ChannelSettings& s) noexcept {
        if (s.sweep == 0)
            return 0x08;
        const int amount = Clamp(s.sweep < 0 ? -s.sweep : s.sweep, 1, 7);
        return 0x80 | ((Clamp(s.sweepPace, 1, 8) - 1) << 4) | (s.sweep > 0 ? 0x08 : 0x00) | (8 - amount);
    }

    static int Clamp(int v, int lo, int hi) noexcept { return v < lo ? lo : v > hi ? hi : v; }
    static std::int64_t Clamp64(std::int64_t v, std::int64_t lo, std::int64_t hi) noexcept { return v < lo ? lo : v > hi ? hi : v; }

    static void Took(Shadow& sh, const ChannelSettings& s, int control) noexcept {
        sh.control = control;
        TookEnvelope(sh, s);
        sh.shape = s.shape & 3;
    }
    static void TookEnvelope(Shadow& sh, const ChannelSettings& s) noexcept {
        sh.pace = s.pace;
        sh.up = s.up;
    }

    static int QuantizeGain(double gain, int maxStep) noexcept {
        if (gain <= 0.0)
            return 0;
        if (gain >= 1.0)
            return maxStep;
        const int v = static_cast<int>(gain * static_cast<double>(maxStep) + 0.5);
        return v < 0 ? 0 : v > maxStep ? maxStep : v;
    }

    // The noise period whose LFSR clock, CPU / period, is nearest `hz`
    // times the register's cycle: 93 steps in short mode, so it plays in
    // tune, and 32 in long mode (ours: the key picks the noise's colour).
    [[nodiscard]] static std::int64_t NoiseFor(const Console& c, double hz, bool shortMode) noexcept {
        const double target = hz * (shortMode ? 93.0 : 32.0);
        const int region = c.Apu().RegionIndex();
        const double cpuHz = c.CpuHz();
        int best = 0;
        double bestRatio = 0.0;
        for (int i = 0; i < 16; ++i) {
            const double rate = cpuHz / nes::kNoisePeriod[region][i];
            const double ratio = rate > target ? rate / target : target / rate;
            if (bestRatio == 0.0 || ratio < bestRatio)
                bestRatio = ratio, best = i;
        }
        return best;
    }

    // Wave length in samples: 32 while every channel's 32 samples fit in
    // the RAM under the channel registers, else 16.
    // (16 bytes and 8 of registers a channel: up to five channels.)
    [[nodiscard]] int N163BaseLength() const noexcept { return 24 * n163Count_ <= 128 ? 32 : 16; }

    static void N163Poke(Console& c, int address, std::uint8_t value) noexcept {
        c.Write(0xF800, static_cast<std::uint8_t>(address & 0x7F));
        c.Write(0x4800, value);
    }

    void S5BWrite(Console& c, int r, std::uint8_t value) noexcept {
        if (lastS5bAddr_ != r) {
            c.Write(0xC000, static_cast<std::uint8_t>(r));
            lastS5bAddr_ = r;
        }
        c.Write(0xE000, value);
    }

    void Write(Console& c, int channel, const ChannelSettings& s, bool start) noexcept {
        Shadow& sh = shadow_[channel];
        const bool trigger = start || !sh.active;
        int writtenVolume = Clamp(s.volume, 0, 15);
        switch (channel) {
        case 0: case 1: {
            const std::uint16_t base = static_cast<std::uint16_t>(0x4000 + 4 * channel);
            const bool restart = trigger || NewEnvelope(sh, s);
            const int control = ((s.shape & 3) << 6) | ControlBits(s, writtenVolume);
            if (restart || control != sh.control)
                c.Write(base, static_cast<std::uint8_t>(control));
            if (restart) {
                const int sweep = SweepRegister(s);
                if (sweep != sh.sweepRegister)
                    WriteSweep(c, channel, sweep);
                sh.sweepRegister = sweep;
                sh.sweep = s.sweep != 0;
            }
            if (restart || (s.period != sh.period && !sh.sweep)) {
                SweepCount& count = sweeps_[channel];
                count.RunTo(c.NextWriteCycle(), *this);
                // $4003 restarts the sequencer and the envelope: a driver
                // writes it only on a trigger, and carries a held note's
                // high bits with the sweep unit (CarryHigh, 1.1.3).
                const bool high = restart || (s.period >> 8) != (sh.period >> 8);
                const bool carried = !restart && high && CarryHigh(c, channel, s.period);
                c.Write(base + 2, static_cast<std::uint8_t>(s.period & 0xFF));
                count.period = (count.period & 0x700) | static_cast<int>(s.period & 0xFF);
                if (high && !carried) {
                    count.RunTo(c.NextWriteCycle(), *this);
                    count.period = static_cast<int>(s.period & 0x7FF);
                    c.Write(base + 3, static_cast<std::uint8_t>(LengthBits(s) | ((s.period >> 8) & 7)));
                }
            }
            Took(sh, s, control);
            if (restart) {
                Watch(channel, sh.sweep);
                // A stop before the first frame is written at once.
                StopSweep(c, channel, c.Now() + frameCycles_);
            }
            break;
        }
        case 2: {
            // No volume: the linear counter held open or closed. $4008 with
            // its control bit set holds the counter at 127; clear and 0, it
            // closes at the next quarter frame. Only $400B sets the reload
            // flag that opens it again, and it leaves the phase alone.
            const bool on = s.volume > 0;
            const bool wasOn = sh.volume > 0;
            writtenVolume = on ? 1 : 0;
            if (trigger || on != wasOn)
                c.Write(0x4008, on ? 0xFF : 0x00);
            if (trigger || s.period != sh.period)
                c.Write(0x400A, static_cast<std::uint8_t>(s.period & 0xFF));
            if (trigger || (s.period >> 8) != (sh.period >> 8) || (on && !wasOn))
                c.Write(0x400B, static_cast<std::uint8_t>(0xF8 | ((s.period >> 8) & 7)));
            break;
        }
        case 3: {
            const bool restart = trigger || NewEnvelope(sh, s);
            const int control = ControlBits(s, writtenVolume);
            if (restart || control != sh.control)
                c.Write(0x400C, static_cast<std::uint8_t>(control));
            if (restart || s.period != sh.period || (s.shape & 1) != sh.shape)
                c.Write(0x400E, static_cast<std::uint8_t>(((s.shape & 1) << 7) | (s.period & 15)));
            if (restart)
                c.Write(0x400F, static_cast<std::uint8_t>(LengthBits(s)));
            Took(sh, s, control);
            sh.shape = s.shape & 1;
            break;
        }
        default:
            writtenVolume = WriteCartridge(c, channel, s, trigger);
            break;
        }
        sh.active = true;
        sh.voice = s.voice;
        sh.period = s.period;
        sh.volume = writtenVolume;
        sh.mod = s.mod;
    }

    int WriteCartridge(Console& c, int channel, const ChannelSettings& s, bool trigger) noexcept {
        Shadow& sh = shadow_[channel];
        const int k = channel - kApuChannels;
        switch (c.CartridgeType()) {
        case Console::kVrc6: {
            const std::uint16_t base = static_cast<std::uint16_t>(0x9000 + 0x1000 * k);
            int volume;
            if (k < 2) {
                volume = Clamp(s.volume, 0, 15);
                const int duty = s.shape & 7;
                if (trigger || volume != sh.volume || duty != sh.shape)
                    c.Write(base, static_cast<std::uint8_t>((duty << 4) | volume));
                sh.shape = duty;
            } else {
                // The saw's accumulator rate is natively 0..42 (above 42
                // overflows; NESdev: VRC6 audio).
                volume = Clamp(s.volume, 0, 42);
                if (trigger || volume != sh.volume)
                    c.Write(base, static_cast<std::uint8_t>(volume));
            }
            if (trigger || s.period != sh.period) {
                c.Write(base + 1, static_cast<std::uint8_t>(s.period & 0xFF));
                c.Write(base + 2, static_cast<std::uint8_t>(0x80 | ((s.period >> 8) & 15)));
            }
            return volume;
        }
        case Console::kMmc5: {
            const int volume = Clamp(s.volume, 0, 15);
            const std::uint16_t base = static_cast<std::uint16_t>(0x5000 + 4 * k);
            const bool restart = trigger || NewEnvelope(sh, s);
            const int control = ((s.shape & 3) << 6) | ControlBits(s, volume);
            if (restart || control != sh.control)
                c.Write(base, static_cast<std::uint8_t>(control));
            // The MMC5's pulses have no sweep unit to carry the high bits
            // (CarryHigh), and $5003 restarts the note: ours (1.1.3), the
            // high bits follow the pitch without its vibrato, and the swing
            // past them holds at their edge, $xFF or $x00. A glide or a bend
            // across them still writes $5003, as a driver must.
            std::int64_t period = s.period;
            if (s.centre >= 0 && (period >> 8) != (s.centre >> 8))
                period = (s.centre & 0x700) | (period > s.centre ? 0xFF : 0x00);
            if (restart || period != sh.regPitch) {
                c.Write(base + 2, static_cast<std::uint8_t>(period & 0xFF));
                if (restart || (period >> 8) != (sh.regPitch >> 8))
                    c.Write(base + 3, static_cast<std::uint8_t>(LengthBits(s) | ((period >> 8) & 7)));
            }
            sh.regPitch = period;
            Took(sh, s, control);
            return volume;
        }
        case Console::kN163: {
            const int volume = Clamp(s.volume, 0, 15);
            // Channel k is the chip's channel 8 - k, registers at $78 - 8k.
            const int reg = 0x78 - 8 * k;
            const int baseLen = N163BaseLength();
            // The folding follows the pitch without its vibrato (1.1.3): a
            // swing across $3FFFF refolded the wave twice a cycle; past
            // the ceiling it holds there.
            const std::int64_t fold = s.centre >= 0 ? s.centre : s.period;
            const int mult = fold > 2 * 0x3FFFF ? 4 : fold > 0x3FFFF ? 2 : 1;
            const int length = baseLen / mult;
            const std::int64_t freq = Clamp64(s.period / mult, 1, 0x3FFFF);
            const int shape = s.shape % kWaveCount;
            // The chip reads its RAM as it plays, so a held note takes a new
            // wave (or shorter wave length above single-cycle pitch) as written.
            if (shape != sh.shape || mult != sh.mult) {
                const int step = 32 / length;
                c.Write(0xF800, static_cast<std::uint8_t>(0x80 | (k * (baseLen / 2))));
                for (int i = 0; i < length / 2; ++i) {
                    const int a = kWaves[shape].samples[(2 * i) * step];
                    const int b = kWaves[shape].samples[(2 * i + 1) * step];
                    // Low nibble first (NESdev).
                    c.Write(0x4800, static_cast<std::uint8_t>(a | (b << 4)));
                }
                N163Poke(c, reg + 6, static_cast<std::uint8_t>(k * baseLen));
                sh.shape = shape;
            }
            if (trigger) {
                c.Write(0xF800, static_cast<std::uint8_t>(0x80 | reg));
                c.Write(0x4800, static_cast<std::uint8_t>(freq & 0xFF));
                c.Write(0x4800, 0x00);
                c.Write(0x4800, static_cast<std::uint8_t>((freq >> 8) & 0xFF));
                c.Write(0x4800, 0x00);
                c.Write(0x4800, static_cast<std::uint8_t>(((256 - length) & 0xFC) | ((freq >> 16) & 3)));
                c.Write(0x4800, 0x00);
            } else if (freq != sh.regPitch || mult != sh.mult) {
                N163Poke(c, reg + 0, static_cast<std::uint8_t>(freq & 0xFF));
                N163Poke(c, reg + 2, static_cast<std::uint8_t>((freq >> 8) & 0xFF));
                N163Poke(c, reg + 4, static_cast<std::uint8_t>(((256 - length) & 0xFC) | ((freq >> 16) & 3)));
            }
            if (trigger || volume != sh.volume) {
                const std::uint8_t high = reg == 0x78 ? static_cast<std::uint8_t>((n163Count_ - 1) << 4) : 0;
                N163Poke(c, reg + 7, static_cast<std::uint8_t>(high | volume));
            }
            sh.mult = mult;
            sh.regPitch = freq;
            return volume;
        }
        case Console::kFds: {
            const int volume = Clamp(s.volume, 0, 32);
            // The folding follows the pitch without its vibrato (1.1.3): a
            // swing across $FFF rewrote the wave and the modulation table
            // twice a cycle (A6, A7); past the ceiling it holds there.
            const std::int64_t folding = s.centre >= 0 ? s.centre : s.period;
            const int mult = folding > 2 * 0xFFF ? 4 : folding > 0xFFF ? 2 : 1;
            const std::int64_t regPitch = Clamp64(s.period / mult, 1, 0xFFF);
            const int shape = s.shape % kWaveCount;
            // The wave is writable while $4089 holds the output (NESdev), so
            // a held note takes a new wave (or multi-cycle octave table).
            if (shape != sh.shape || mult != sh.mult) {
                c.Write(0x4089, 0x80);
                for (int i = 0; i < 64; ++i)
                    c.Write(static_cast<std::uint16_t>(0x4040 + i), kWaves64[shape][(i * mult) & 63]);
                c.Write(0x4089, 0x00);
                sh.shape = shape;
            }
            // Its own envelope starts from the gain a direct write sets (a
            // write in envelope mode leaves the gain as it is), and only a
            // direct write takes it back.
            if (s.pace > 0) {
                if (trigger || NewEnvelope(sh, s)) {
                    c.Write(0x4080, static_cast<std::uint8_t>(0x80 | volume));
                    c.Write(0x4080, static_cast<std::uint8_t>((s.up ? 0x40 : 0x00) | (Clamp(s.pace, 1, 64) - 1)));
                }
            } else if (trigger || volume != sh.volume || sh.pace > 0) {
                c.Write(0x4080, static_cast<std::uint8_t>(0x80 | volume));
            }
            TookEnvelope(sh, s);
            // The modulator at the carrier's own rate (its accumulator runs
            // on the same scale, folded to 2 or 4 cycles above $FFF with matching
            // depth compensation so FM stays 1:1 harmonic across the top octave).
            const int fold = mult == 4 ? 2 : mult == 2 ? 1 : 0;
            const int depth = Clamp((s.mod * kModPeak[0] + kModPeak[fold] / 2) / kModPeak[fold], 0, 63);
            if (trigger || mult != sh.mult) {
                c.Write(0x4087, 0x80);
                for (int i = 0; i < 32; ++i)
                    c.Write(0x4088, kModTables[fold][i]);
                c.Write(0x4085, 0x00);
            }
            if (trigger || s.mod != sh.mod || mult != sh.mult)
                c.Write(0x4084, static_cast<std::uint8_t>(0x80 | depth));
            if (trigger || regPitch != sh.regPitch || mult != sh.mult) {
                c.Write(0x4082, static_cast<std::uint8_t>(regPitch & 0xFF));
                c.Write(0x4083, static_cast<std::uint8_t>((regPitch >> 8) & 15));
                c.Write(0x4086, static_cast<std::uint8_t>(regPitch & 0xFF));
                c.Write(0x4087, static_cast<std::uint8_t>((regPitch >> 8) & 15));
            }
            sh.mult = mult;
            sh.regPitch = regPitch;
            return volume;
        }
        case Console::k5B: {
            const int volume = Clamp(s.volume, 0, 15);
            if (trigger || s.period != sh.period) {
                S5BWrite(c, 2 * k, static_cast<std::uint8_t>(s.period & 0xFF));
                S5BWrite(c, 2 * k + 1, static_cast<std::uint8_t>((s.period >> 8) & 15));
            }
            // The envelope: its period, then the shape, whose write starts
            // it, then the channel's M bit, so the channel takes it from its
            // start. The playing layer has the chip's other channels off it
            // first (RebootEngine.cpp, BeginChip).
            if (s.pace > 0) {
                if (trigger || NewEnvelope(sh, s)) {
                    const int period = Clamp(s.pace, 1, 0xFFFF);
                    S5BWrite(c, 11, static_cast<std::uint8_t>(period & 0xFF));
                    S5BWrite(c, 12, static_cast<std::uint8_t>(period >> 8));
                    S5BWrite(c, 13, s.up ? 0x0D : 0x09);
                    S5BWrite(c, 8 + k, 0x10);
                }
            } else if (trigger || volume != sh.volume || sh.pace > 0) {
                S5BWrite(c, 8 + k, static_cast<std::uint8_t>(volume));
            }
            TookEnvelope(sh, s);
            if (trigger) {
                // Tone on (bit k clear), noise off, in the shared mixer.
                s5bMixer_ = static_cast<std::uint8_t>((s5bMixer_ & ~(1 << k)) | (8 << k));
                S5BWrite(c, 7, s5bMixer_);
            }
            return volume;
        }
        default:
            return 0;
        }
    }

    int n163Count_ = 4;
    int lastS5bAddr_ = -1;
    std::uint8_t s5bMixer_ = 0x3F;
    Shadow shadow_[kMaxChannels];
    // The APU pulses' sweeps as the driver counts them, and their stops.
    SweepCount sweeps_[2];
    SweepWatch watches_[2];
    int region_ = 0;
    std::int64_t frameCycles_ = 29781;
    std::int64_t sequenceStart_ = 0;   // the frame counter's last restart
    std::int64_t halfBase_ = 0;        // the half frames before it
};

} // namespace protocodus::reboot
