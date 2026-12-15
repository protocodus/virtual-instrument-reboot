// Each board's parts in tune and at their levels, rendered through the
// board as the engine renders it and measured from the samples: a pitch
// against the formula its chip's documents give for the period the board
// chose, a level against the DAC and mixer figures the boards cite.

#include "DSP/Driver/Machine.h"
#include "DSP/Render/Decimator.h"
#include "DSP/Render/Filters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace protocodus::reboot;

int failures = 0;

void Check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

constexpr int kRate = 48000;
constexpr double kNtscCpu = 236250000.0 / 11.0 / 12.0;    // NESdev, Cycle reference chart
constexpr double kPalCpu = 26601712.5 / 16.0;
// Altirra Hardware Reference Manual, 2.2 Clocks: 14.31818 MHz / 8 and
// 14.18757 MHz / 8.
constexpr double kAtariNtsc = 14318181.818181818 / 8.0;
constexpr double kAtariPal = 3546895.0 / 2.0;    // the core's exact rational, 14.18758 MHz / 8

double KeyHz(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
double Cents(double a, double b) { return 1200.0 * std::log2(a / b); }

struct Setup {
    const char* name;
    MachineSettings settings;
};

const std::vector<Setup>& Setups() {
    static const std::vector<Setup> list = {
        { "handheld", { BoardKind::Handheld, 0, 0, 4, 0 } },
        { "handheld color", { BoardKind::Handheld, 1, 0, 4, 0 } },
        { "console", { BoardKind::Console, 0, 0, 4, 0 } },
        { "console pal", { BoardKind::Console, 2, 0, 4, 0 } },
        { "console vrc6", { BoardKind::Console, 1, Console::kVrc6, 4, 0 } },
        { "console mmc5", { BoardKind::Console, 1, Console::kMmc5, 4, 0 } },
        { "console n163 x1", { BoardKind::Console, 1, Console::kN163, 1, 0 } },
        { "console n163 x8", { BoardKind::Console, 1, Console::kN163, 8, 0 } },
        { "console fds", { BoardKind::Console, 1, Console::kFds, 4, 0 } },
        { "console 5b", { BoardKind::Console, 1, Console::k5B, 4, 0 } },
        { "computer", { BoardKind::Computer, Computer::kNtsc, 0, 4, 0 } },
        { "computer pal", { BoardKind::Computer, Computer::kPal, 0, 4, 0 } },
    };
    return list;
}

// The frequency a period plays, from the documents (each board's PeriodFor
// cites the same formulas; these are written out again on purpose).
double Expected(const MachineSettings& s, Voice voice, std::int64_t p, int shape) {
    const double period = static_cast<double>(p);
    switch (s.board) {
    case BoardKind::Handheld:
        // Pan Docs: 131072 / (2048 - x), the wave channel 65536 / (2048 - x).
        return (voice == Voice::Wave ? 65536.0 : 131072.0) / period;
    case BoardKind::Computer: {
        // Altirra 5.3: a joined pair pulses every N + 7 cycles. The Filter
        // beats two pairs (5.6): their pulse rates' difference. A Tone's
        // pulses per cycle: 2 for the square, 15 for the 4-bit pattern, 62
        // for the square the 5-bit pattern masks (15 toggles in 31).
        const double cpu = s.revision == Computer::kPal ? kAtariPal : kAtariNtsc;
        if (voice == Voice::HighPass)
            return cpu / static_cast<double>((p >> 16) + 7) - cpu / static_cast<double>((p & 0xFFFF) + 7);
        const double pulses[3] = { 2.0, 15.0, 62.0 };
        return cpu / (pulses[shape] * (period + 7.0));
    }
    default: {
        const double cpu = s.revision == Console::kPal ? kPalCpu : kNtscCpu;
        switch (voice) {
        case Voice::Triangle: return cpu / (32.0 * (period + 1.0));     // APU Triangle
        case Voice::Saw: return cpu / (14.0 * (period + 1.0));          // VRC6 audio
        case Voice::Pulse: return cpu / (16.0 * (period + 1.0));        // APU Pulse, VRC6, MMC5
        case Voice::Wave: {                                             // Namco 163 audio
            const int n = s.expansionChannels;
            const double length = 24 * n <= 128 ? 32.0 : 16.0;
            return cpu * period / (15.0 * n * 65536.0 * length);
        }
        case Voice::ModWave: return cpu * period / 4194304.0;           // FDS audio
        default: return cpu / (32.0 * period);                         // Sunsoft 5B audio
        }
    }
    }
}

struct Render {
    std::vector<float> left, right;
};

Render Play(Machine& m, const MachineSettings& s, int channel, const ChannelSettings& note, double seconds, Path path,
            int rate = kRate) {
    m.Prepare(rate);
    m.Reset(s);
    m.Start(channel, note);
    Render r;
    const int total = static_cast<int>(seconds * rate);
    r.left.assign(static_cast<std::size_t>(total), 0.0f);
    r.right.assign(static_cast<std::size_t>(total), 0.0f);
    for (int done = 0; done < total;) {
        const int n = total - done < 256 ? total - done : 256;
        m.Render(n, path, r.left.data() + done, r.right.data() + done);
        done += n;
    }
    return r;
}

// The fundamental's frequency: two band-passes at the expected frequency
// leave a near-sine of whatever the signal's true period is, whose upward
// zero crossings are timed by interpolation across the samples.
double Measure(const std::vector<float>& x, double around, int rate, double skipSeconds) {
    struct Biquad {
        double b0, b2, a1, a2, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double Process(double in) {
            const double y = b0 * in + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1, x1 = in, y2 = y1, y1 = y;
            return y;
        }
    };
    const double w = 2.0 * 3.14159265358979323846 * around / rate;
    const double alpha = std::sin(w) / (2.0 * 3.0);
    const double a0 = 1.0 + alpha;
    Biquad f[2];
    for (Biquad& b : f) {
        b.b0 = alpha / a0;
        b.b2 = -alpha / a0;
        b.a1 = -2.0 * std::cos(w) / a0;
        b.a2 = (1.0 - alpha) / a0;
    }
    double previous = 0.0, first = -1.0, last = -1.0;
    int crossings = 0;
    const auto skip = static_cast<std::size_t>(skipSeconds * rate);
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double y = f[1].Process(f[0].Process(x[i]));
        if (i > skip && previous < 0.0 && y >= 0.0) {
            const double t = static_cast<double>(i) - y / (y - previous);
            if (first < 0.0)
                first = t;
            last = t;
            ++crossings;
        }
        previous = y;
    }
    if (crossings < 20)
        return 0.0;
    return (crossings - 1) * rate / (last - first);
}

double Rms(const std::vector<float>& x, double skipSeconds, int rate = kRate) {
    const auto skip = static_cast<std::size_t>(skipSeconds * rate);
    double mean = 0.0;
    for (std::size_t i = skip; i < x.size(); ++i)
        mean += x[i];
    mean /= static_cast<double>(x.size() - skip);
    double sum = 0.0;
    for (std::size_t i = skip; i < x.size(); ++i)
        sum += (x[i] - mean) * (x[i] - mean);
    return std::sqrt(sum / static_cast<double>(x.size() - skip));
}

double Db(double ratio) { return 20.0 * std::log10(ratio); }

void TestPitch(Machine& m) {
    for (const Setup& setup : Setups()) {
        m.Prepare(kRate);
        m.Reset(setup.settings);
        std::vector<Part> parts;
        for (int i = 0; i < Machine::kParts; ++i)
            if (m.PartOf(i).count > 0)
                parts.push_back(m.PartOf(i));
        for (const Part& part : parts) {
            if (part.voice == Voice::Noise)
                continue;
            const int shapes = m.Shapes(part.first, part.voice);
            for (int shape = 0; shape < shapes; shape += shapes > 2 ? shapes - 1 : 1) {
                int measured = 0;
                for (int key = 12; key <= 120; ++key) {
                    const double hz = KeyHz(key);
                    std::int64_t period = 0;
                    if (!m.PeriodFor(part.first, part.voice, hz, shape, period))
                        continue;
                    const std::string what = std::string(setup.name) + " channel " + std::to_string(part.first) + " shape "
                                             + std::to_string(shape) + " key " + std::to_string(key);
                    const double f = Expected(setup.settings, part.voice, period, shape);
                    // The period is the nearest whole one in pitch. On FDS and
                    // Namco 163 above single-cycle 12-bit/18-bit ceilings, the
                    // driver folds multiple cycles per table, so valid encoded
                    // periods step by 2 or 4.
                    if (part.voice == Voice::HighPass) {
                        // A beat that repeats exactly (Driver/ComputerDriver.h,
                        // BeatFor) lies on a grid of clock / (a (a - 1) k)
                        // that thins out up high: within 2 cents of every key
                        // to C5, 3 to C6 and 7 to C7 on both clocks.
                        const double bound = key <= 72 ? 2.0 : key <= 84 ? 3.0 : 7.0;
                        Check(key > 96 || std::fabs(Cents(f, hz)) <= bound,
                              what + ": the beat is " + std::to_string(Cents(f, hz)) + " cents out");
                    } else {
                    std::int64_t step = 1;
                    if (part.voice == Voice::ModWave)
                        step = period > 2 * 0xFFF ? 4 : period > 0xFFF ? 2 : 1;
                    else if (setup.settings.board == BoardKind::Console && setup.settings.expansion == Console::kN163
                             && part.voice == Voice::Wave)
                        step = period > 2 * 0x3FFFF ? 4 : period > 0x3FFFF ? 2 : 1;
                    // A Tone on a pattern takes only periods that share no
                    // factor with it, so every pattern step is heard.
                    const auto coprime = [&](std::int64_t q) {
                        const std::int64_t pattern = shape == 1 ? 15 : shape == 2 ? 31 : 1;
                        std::int64_t a = q + 7, b = pattern;
                        while (b != 0)
                            a %= b, std::swap(a, b);
                        return part.voice != Voice::Distortion || a == 1;
                    };
                    std::int64_t upPeriod = period + step, downPeriod = period - step;
                    while (!coprime(upPeriod))
                        upPeriod += step;
                    while (!coprime(downPeriod))
                        downPeriod -= step;
                    const double up = Expected(setup.settings, part.voice, upPeriod, shape);
                    const double down = Expected(setup.settings, part.voice, downPeriod, shape);
                    Check(std::fabs(Cents(f, hz)) <= std::fabs(Cents(up, hz)) + 1.0e-9
                              && std::fabs(Cents(f, hz)) <= std::fabs(Cents(down, hz)) + 1.0e-9,
                          what + ": the period is not the nearest");
                    }
                    if (key % 12 != 9 || f < 25.0 || f > 9000.0)
                        continue;
                    ++measured;
                    ChannelSettings note;
                    note.voice = part.voice;
                    note.period = period;
                    note.volume = m.QuantizeVolume(part.first, part.voice, 1.0);
                    note.shape = shape;
                    const double seconds = f < 60.0 ? 2.5 : 1.2;
                    const Render r = Play(m, setup.settings, part.first, note, seconds, Path::Pin);
                    const double got = Measure(r.left, f, kRate, 0.3);
                    Check(got > 0.0 && std::fabs(Cents(got, f)) < 0.5,
                          what + ": plays " + std::to_string(got) + " Hz, the documents give " + std::to_string(f) + " for period " + std::to_string(period));
                }
                Check(measured >= 3, std::string(setup.name) + " channel " + std::to_string(part.first)
                                         + ": too few notes measured (" + std::to_string(measured) + ")");
            }
        }
    }
}

// The lowest notes each part reaches, as the boards' notes say.
void TestRanges(Machine& m) {
    struct Range {
        MachineSettings settings;
        int channel;
        Voice voice;
        double lowest;   // Hz
    };
    const std::vector<Range> ranges = {
        { { BoardKind::Handheld, 0, 0, 4, 0 }, 0, Voice::Pulse, 131072.0 / 2048.0 },   // 64 Hz
        { { BoardKind::Console, 0, 0, 4, 0 }, 0, Voice::Pulse, kNtscCpu / (16.0 * 2048.0) },
        { { BoardKind::Console, 0, 0, 4, 0 }, 2, Voice::Triangle, kNtscCpu / (32.0 * 2048.0) },
    };
    for (const Range& r : ranges) {
        m.Prepare(kRate);
        m.Reset(r.settings);
        std::int64_t period = 0;
        Check(m.PeriodFor(r.channel, r.voice, r.lowest * 1.003, 0, period), "a part does not reach its lowest note");
        Check(!m.PeriodFor(r.channel, r.voice, r.lowest * 0.98, 0, period), "a part reaches under its lowest note");
    }
}

ChannelSettings Note(Machine& m, int channel, Voice voice, double hz, int shape, int volume = 15) {
    ChannelSettings n;
    n.voice = voice;
    Check(m.PeriodFor(channel, voice, hz, shape, n.period), "a note out of reach: voice " + std::to_string(static_cast<int>(voice)) + " at " + std::to_string(hz) + " Hz, shape " + std::to_string(shape));
    n.volume = m.QuantizeVolume(channel, voice, static_cast<double>(volume) / 15.0);
    n.shape = shape;
    return n;
}

void TestLevels(Machine& m) {
    const double pulse15 = 95.88 / (8128.0 / 15.0 + 100.0);      // NESdev, APU Mixer
    const auto level = [&](const MachineSettings& s, int channel, Voice voice, double hz, int shape, int volume = 15,
                           Path path = Path::Pin) {
        m.Prepare(kRate);
        m.Reset(s);
        const ChannelSettings n = Note(m, channel, voice, hz, shape, volume);
        return Rms(Play(m, s, channel, n, 1.0, path).left, 0.3);
    };
    const MachineSettings handheld { BoardKind::Handheld, 0, 0, 4, 0 };
    const MachineSettings console { BoardKind::Console, 0, 0, 4, 0 };
    const MachineSettings famicom { BoardKind::Console, 1, 0, 4, 0 };

    // Pan Docs: a DAC maps 0-15 to +1 to -1, NR50 at 7 passes it whole, so a
    // 50 % square at 15 swings 2 peak to peak on each side.
    Check(std::fabs(level(handheld, 0, Voice::Pulse, 440.0, 2) - 1.0) < 0.01, "handheld pulse level");
    Check(std::fabs(level(handheld, 2, Voice::Wave, 440.0, 3) - 1.0) < 0.01, "handheld wave level");

    // NESdev, APU Mixer: a pulse at 15 alone is 95.88 / (8128 / 15 + 100);
    // the triangle's 32 steps through the tnd formula.
    const double apu = level(console, 0, Voice::Pulse, 440.0, 2);
    Check(std::fabs(Db(apu / (pulse15 / 2.0))) < 0.05, "console pulse level " + std::to_string(apu));
    {
        double sum = 0.0, sum2 = 0.0;
        for (int k = 0; k < 32; ++k) {
            const int t = k < 16 ? 15 - k : k - 16;
            const double v = t > 0 ? 159.79 / (1.0 / (t / 8227.0) + 100.0) : 0.0;
            sum += v, sum2 += v * v;
        }
        const double rms = std::sqrt(sum2 / 32.0 - (sum / 32.0) * (sum / 32.0));
        const double got = level(console, 2, Voice::Triangle, 220.0, 0);
        Check(std::fabs(Db(got / rms)) < 0.1, "console triangle level " + std::to_string(got) + " against " + std::to_string(rms));
    }

    // The cartridges against the APU's pulse at 15, as Boards/Console.h
    // cites them: VRC6 and MMC5 as loud, a 5B square at volume 12 1.3 dB
    // under (the db_5b survey), the Namco 163's loudest square 12 dB over,
    // the disk unit's 2.4 times.
    const double famicomPulse = level(famicom, 0, Voice::Pulse, 440.0, 2);
    const auto cart = [&](int expansion, int channels, Voice voice, int shape, double hz, int volume = 15) {
        const MachineSettings s { BoardKind::Console, 1, expansion, channels, 0 };
        return level(s, ConsoleDriver::kApuChannels, voice, hz, shape, volume) / famicomPulse;
    };
    Check(std::fabs(Db(cart(Console::kVrc6, 4, Voice::Pulse, 7, 440.0))) < 0.05, "vrc6 pulse level");
    Check(std::fabs(Db(cart(Console::kMmc5, 4, Voice::Pulse, 2, 440.0))) < 0.05, "mmc5 pulse level");
    // The driver's volumes reach the 5B's 3 dB steps by level (1.1.3): 5 of
    // 15 writes register 12, 12 of 15 writes 14.
    Check(std::fabs(Db(cart(Console::k5B, 4, Voice::Tone, 0, 440.0, 5)) + 1.3) < 0.05, "5b tone level at register 12");
    Check(std::fabs(Db(cart(Console::k5B, 4, Voice::Tone, 0, 440.0)) - 7.7) < 0.05, "5b tone level at volume 15");
    Check(std::fabs(Db(cart(Console::kN163, 1, Voice::Wave, 3, 440.0)) - 12.0) < 0.1, "n163 square level");
    // The disk unit's own 2 kHz low-pass takes a little of a 110 Hz square.
    const double fds = cart(Console::kFds, 4, Voice::ModWave, 3, 110.0);
    Check(fds > 2.4 * 0.97 && fds < 2.4 * 1.001, "fds square level " + std::to_string(fds));

    // Line: the console's stage is a high-pass at 90 Hz (front-loader) or
    // 37 Hz (Famicom), so a 60 Hz square loses more on the front-loader;
    // the handheld's capacitor passes 440 Hz nearly whole.
    const double front = level(console, 2, Voice::Triangle, 60.0, 0, 15, Path::Line)
                         / level(console, 2, Voice::Triangle, 60.0, 0, 15, Path::Pin);
    const double fami = level(famicom, 2, Voice::Triangle, 60.0, 0, 15, Path::Line)
                        / level(famicom, 2, Voice::Triangle, 60.0, 0, 15, Path::Pin);
    Check(front < fami && fami < 1.0 && front > 0.5, "console line stages " + std::to_string(front) + " " + std::to_string(fami));
    // A cartridge's board before the Famicom's stage. MMC5 (the HVC-ETROM-02
    // drawing): everything through 15 kOhm and 100 nF into an inverting
    // amplifier with 10 kOhm feedback, so a high note keeps 2/3 of its level,
    // inverted, and a low one loses most of it below 106 Hz.
    {
        const MachineSettings mmc5 { BoardKind::Console, 1, Console::kMmc5, 4, 0 };
        const auto line = [&](const MachineSettings& s, double hz) {
            m.Prepare(kRate);
            m.Reset(s);
            return Play(m, s, 2, Note(m, 2, Voice::Triangle, hz, 0), 1.0, Path::Line).left;
        };
        const std::vector<float> plain = line(famicom, 880.0), board = line(mmc5, 880.0);
        const double high = Rms(board, 0.3) / Rms(plain, 0.3);
        Check(std::fabs(high - 2.0 / 3.0) < 0.02, "mmc5 board gain " + std::to_string(high));
        double dot = 0.0;
        for (std::size_t i = plain.size() / 2; i < plain.size(); ++i)
            dot += static_cast<double>(plain[i]) * board[i];
        Check(dot < 0.0, "the mmc5 board does not invert");
        const double low = Rms(line(mmc5, 55.0), 0.3) / Rms(line(famicom, 55.0), 0.3);
        Check(low < 0.5 * 2.0 / 3.0, "mmc5 board high-pass at 55 Hz " + std::to_string(low));
    }
    // 5B (rainwarrior's fit): linear for one square up to volume 14; at 15,
    // 2 dB over the threshold, the 2.7:1 curve gives 0.74 dB, so the square
    // comes out 1.26 dB under its linear level.
    {
        const MachineSettings s5b { BoardKind::Console, 1, Console::k5B, 4, 0 };
        const auto ratio = [&](int volume) {
            return level(s5b, ConsoleDriver::kApuChannels, Voice::Tone, 440.0, 0, volume, Path::Line)
                   / level(s5b, ConsoleDriver::kApuChannels, Voice::Tone, 440.0, 0, volume);
        };
        const double v14 = ratio(12), v15 = ratio(15);   // registers 14 and 15
        Check(std::fabs(Db(v14)) < 0.1, "5b amplifier at volume 14 " + std::to_string(Db(v14)));
        const double squeeze = Db(v15 / v14), expected = 2.0 / 2.7 - 2.0;
        Check(std::fabs(squeeze - expected) < 0.1, "5b amplifier at volume 15 " + std::to_string(squeeze) + " dB");
    }
    const double cap = level(handheld, 0, Voice::Pulse, 440.0, 2, 15, Path::Line) / level(handheld, 0, Voice::Pulse, 440.0, 2);
    Check(cap > 0.97 && cap < 1.01, "handheld capacitor at 440 Hz " + std::to_string(cap));
    // The original's capacitor (Pan Docs' 28 Hz) keeps most of a 71 Hz square.
    // The Color's Line is two high-passes, 176 and 47 Hz, fitted to Herbert
    // Weixelbaum's recording of a 65.41 Hz square: such a square keeps the
    // share of its level the two poles leave its odd harmonics.
    {
        const MachineSettings color { BoardKind::Handheld, 1, 0, 4, 0 };
        const auto line = [&](const MachineSettings& s, double hz) {
            return level(s, 0, Voice::Pulse, hz, 2, 15, Path::Line) / level(s, 0, Voice::Pulse, hz, 2);
        };
        const double original = line(handheld, 71.0);
        Check(original > 0.9, "handheld capacitor at 71 Hz " + std::to_string(original));
        const double hz = 65.41;
        double kept = 0.0, whole = 0.0;
        for (int n = 1; n * hz < 20000.0; n += 2) {
            const double f2 = n * hz * n * hz;
            kept += f2 / (f2 + 176.0 * 176.0) * f2 / (f2 + 47.0 * 47.0) / (n * n);
            whole += 1.0 / (n * n);
        }
        const double later = line(color, hz), expected = std::sqrt(kept / whole);
        Check(std::fabs(Db(later / expected)) < 0.2,
              "the color's line at 65 Hz " + std::to_string(Db(later)) + " dB against " + std::to_string(Db(expected)));
    }
    // Stereo: the handheld sends every channel to both sides.
    {
        m.Prepare(kRate);
        m.Reset(handheld);
        const Render r = Play(m, handheld, 1, Note(m, 1, Voice::Pulse, 523.0, 1), 0.5, Path::Pin);
        Check(r.left == r.right, "the handheld's sides differ");
    }

    // The computer's DAC (Altirra, Appendix E): a channel at volume v
    // drops the sum of its bits' 0.12, 0.26, 0.56 and 1.12 V, out of 8.24
    // for all four channels at 15, then saturates: 2.171 x up to x = 0.14,
    // then 2.171 (0.14 + (1 - e^(-2.85 (x - 0.14))) / 2.85). A square
    // between 0 and that level reads half of it as RMS on the Pin jack.
    {
        const MachineSettings computer { BoardKind::Computer, Computer::kNtsc, 0, 4, 0 };
        const auto dac = [](int volume) {
            const double bits[4] = { 0.12, 0.26, 0.56, 1.12 };
            double v = 0.0;
            for (int b = 0; b < 4; ++b)
                v += (volume >> b) & 1 ? bits[b] : 0.0;
            const double x = v / 8.24;
            return x <= 0.14 ? 2.171 * x : 2.171 * (0.14 + (1.0 - std::exp(-2.85 * (x - 0.14))) / 2.85);
        };
        for (int volume : { 15, 8, 3 }) {
            const double got = level(computer, 0, Voice::Distortion, 440.0, 0, volume);
            Check(std::fabs(Db(got / (dac(volume) / 2.0))) < 0.05,
                  "computer square at volume " + std::to_string(volume) + ": " + std::to_string(got) + " RMS, the DAC gives "
                      + std::to_string(dac(volume) / 2.0));
        }
    }
}

// Every noise part sounds, and its periodic or short mode too.
void TestNoise(Machine& m) {
    for (const Setup& setup : Setups()) {
        m.Prepare(kRate);
        m.Reset(setup.settings);
        for (int i = 0; i < Machine::kParts; ++i) {
            const Part part = m.PartOf(i);
            if (part.count == 0 || part.voice != Voice::Noise)
                continue;
            for (int shape = 0; shape < m.Shapes(part.first, part.voice); ++shape)
                for (int key : { 36, 60, 84 }) {
                    m.Prepare(kRate);
                    m.Reset(setup.settings);
                    const ChannelSettings n = Note(m, part.first, part.voice, KeyHz(key), shape);
                    const double rms = Rms(Play(m, setup.settings, part.first, n, 0.6, Path::Pin).left, 0.2);
                    Check(std::isfinite(rms) && rms > 0.01, std::string(setup.name) + " noise shape " + std::to_string(shape)
                                                                + " key " + std::to_string(key) + " is silent");
                }
        }
    }
}

// A board stopped goes quiet, and the same note at another host rate plays
// the same pitch.
void TestStopAndRates(Machine& m) {
    for (const Setup& setup : Setups()) {
        m.Prepare(kRate);
        m.Reset(setup.settings);
        const Part part = m.PartOf(0);
        ChannelSettings n = Note(m, part.first, part.voice, 440.0, 1);
        Render r = Play(m, setup.settings, part.first, n, 0.5, Path::Pin);
        m.Stop(part.first);
        std::vector<float> tail(48000, 0.0f), right(48000, 0.0f);
        for (int done = 0; done < 48000; done += 256)
            m.Render(256 < 48000 - done ? 256 : 48000 - done, Path::Pin, tail.data() + done, right.data() + done);
        double late = 0.0;
        for (std::size_t i = 24000; i < tail.size(); ++i)
            late = std::fmax(late, std::fabs(tail[i]));
        Check(late < 1.0e-3, std::string(setup.name) + ": still sounding half a second after Stop (" + std::to_string(late) + ")");

        const double f = Expected(setup.settings, part.voice, n.period, 1);
        for (int rate : { 44100, 96000, 192000 }) {
            m.Prepare(rate);
            m.Reset(setup.settings);
            const Render rr = Play(m, setup.settings, part.first, n, 1.0, Path::Pin, rate);
            const double got = Measure(rr.left, f, rate, 0.3);
            Check(std::fabs(Cents(got, f)) < 0.5, std::string(setup.name) + " at " + std::to_string(rate) + " Hz plays "
                                                       + std::to_string(got) + " for " + std::to_string(f));
        }
    }
}

// A machine chosen starts as one that has stood at rest (Console::Reset):
// the triangle's held step and the DMC's level reach no output, on either
// path, however high Bias holds it.
void TestRestAfterReset(Machine& m) {
    for (const Setup& setup : Setups())
        for (int bias : { 0, 127 })
            for (Path path : { Path::Pin, Path::Line }) {
                MachineSettings s = setup.settings;
                s.bias = bias;
                m.Prepare(kRate);
                m.Reset(s);
                std::vector<float> left(4800, 0.0f), right(4800, 0.0f);
                for (int done = 0; done < 4800; done += 256)
                    m.Render(256 < 4800 - done ? 256 : 4800 - done, path, left.data() + done, right.data() + done);
                double peak = 0.0;
                for (std::size_t i = 0; i < left.size(); ++i)
                    peak = std::fmax(peak, std::fmax(std::fabs(left[i]), std::fabs(right[i])));
                Check(peak < 1.0e-6, std::string(setup.name) + " bias " + std::to_string(bias) + " path "
                                         + std::to_string(static_cast<int>(path)) + ": " + std::to_string(peak)
                                         + " out of a machine at rest");
            }
}

// Selecting another jack on a running board must reveal the signal already
// there, including its filter history. Compare the first samples after
// switching to a separate run monitored at that jack throughout.
void TestMonitorPathSwitch(Machine& m) {
    for (const Setup& setup : Setups()) {
        for (Path destination : { Path::Pin, Path::Line }) {
            const Path other = destination == Path::Pin ? Path::Line : Path::Pin;
            const auto capture = [&](Path initial) {
                m.Prepare(kRate);
                m.Reset(setup.settings);
                m.Start(0, Note(m, 0, m.PartOf(0).voice, 130.81, 0));
                m.SetBias(127);
                for (int block = 0; block < 64; ++block) {
                    float left[256] {}, right[256] {};
                    m.Render(256, initial, left, right);
                }
                Render r { std::vector<float>(256), std::vector<float>(256) };
                m.Render(256, destination, r.left.data(), r.right.data());
                return r;
            };
            const Render steady = capture(destination), switched = capture(other);
            Check(steady.left == switched.left && steady.right == switched.right,
                  std::string(setup.name) + (destination == Path::Line ? " switching to Line" : " switching to Pin")
                      + " must preserve the output circuit's history");
        }
    }
}

} // namespace

// The two kernels, measured from their coefficients. The step
// kernel's 257 phases together sample its taps' shape every 1/256 of a
// sample, so their sum of tones is its response at any frequency; the
// halfband's taps are its response at its input rate. Each tap is the
// band-limited impulse integrated over one sample, a box of sinc(f), and
// the buffer's running sum turns that box back into the band-limited step:
// against an ideal step the rendered one is the taps' response over
// sinc(f), which is what must be flat. An alias and the tone it lands on
// pass the same running sum, so the taps' own response above the band is
// what each step's aliases keep.
void TestKernels() {
    // The library publishes the step kernel only as this table, which
    // StepBuffer reads; the test measures the very taps the renderer uses.
    const auto& kStepTable = protocodus::dsp::oscillators::detail::kFixedBlepTable;
    const auto stepResponse = [&](double f) {
        double re = 0.0, im = 0.0;
        for (int p = 0; p < StepBuffer::kPhases; ++p)
            for (int j = 0; j < StepBuffer::kTaps; ++j) {
                const double t = j - StepBuffer::kDelay - static_cast<double>(p) / StepBuffer::kPhases;
                const double v = kStepTable[p][j] / static_cast<double>(1 << StepBuffer::kUnitBits);
                re += v * std::cos(2.0 * 3.141592653589793 * f * t);
                im -= v * std::sin(2.0 * 3.141592653589793 * f * t);
            }
        return 20.0 * std::log10(std::hypot(re, im) / StepBuffer::kPhases + 1.0e-30);
    };
    for (int p = 0; p <= StepBuffer::kPhases; ++p) {
        std::int64_t sum = 0;
        for (int j = 0; j < StepBuffer::kTaps; ++j) {
            const std::int32_t tap = kStepTable[p][j];
            constexpr int maxTap = 1 << StepBuffer::kUnitBits;
            Check(tap >= -maxTap && tap <= maxTap, "step kernel exceeds its signed interpolation range");
            sum += tap;
        }
        Check(sum == (std::int64_t { 1 } << StepBuffer::kUnitBits), "step kernel phase " + std::to_string(p) + " does not sum to 1");
    }
    // The step flat to 0.4 of the rate, the taps at least 99 dB down from
    // 0.6 to 4 times it.
    for (int i = 0; i <= 80; ++i) {
        const double f = 0.4 * i / 80.0, x = 3.141592653589793 * f;
        const double db = stepResponse(f) - 20.0 * std::log10(i == 0 ? 1.0 : std::sin(x) / x);
        Check(std::fabs(db) < 0.001, "step at " + std::to_string(f) + " of the rate: " + std::to_string(db) + " dB");
    }
    for (int i = 0; i <= 680; ++i) {
        const double f = 0.6 + 3.4 * i / 680.0;
        Check(stepResponse(f) < -99.0, "step kernel at " + std::to_string(f) + " of the rate: " + std::to_string(stepResponse(f)) + " dB");
    }

    const auto halfResponse = [](double f) {
        constexpr std::size_t n = protocodus::dsp::oversampling::kKaiser67Beta10Taps.size();
        double h = 0.5;
        for (std::size_t k = 0; k < n; ++k)
            h += 2.0 * protocodus::dsp::oversampling::kKaiser67Beta10Taps[n - 1 - k]
                 * std::cos(2.0 * 3.141592653589793 * f * static_cast<double>(2 * k + 1));
        return 20.0 * std::log10(std::fabs(h) + 1.0e-30);
    };
    // Flat to 0.2 of the stage's input rate, at least 98 dB down from 0.3
    // to its Nyquist (Tools/generate_halfband.py).
    for (int i = 0; i <= 200; ++i) {
        const double f = 0.2 * i / 200.0, db = halfResponse(f);
        Check(std::fabs(db) < 0.001, "halfband at " + std::to_string(f) + " of its rate: " + std::to_string(db) + " dB");
    }
    for (int i = 0; i <= 200; ++i) {
        const double f = 0.3 + 0.2 * i / 200.0, db = halfResponse(f);
        Check(db < -98.0, "halfband at " + std::to_string(f) + " of its rate: " + std::to_string(db) + " dB");
    }
    // The decimator passes a tone at its level and folds nothing back: a
    // 1 kHz tone and a 30 kHz one through the 8x chain at 48 kHz.
    for (double hz : { 1000.0, 30000.0 }) {
        Decimator d;
        d.Prepare(8);
        std::vector<float> x(8 * 4800);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * static_cast<double>(i) / 384000.0));
        for (std::size_t at = 0; at < x.size(); at += 256)
            d.Process(x.data() + at, 32);
        std::vector<float> y(4800);
        for (std::size_t i = 0; i < 150; ++i)
            for (int k = 0; k < 32; ++k)
                y[i * 32 + static_cast<std::size_t>(k)] = x[i * 256 + static_cast<std::size_t>(k)];
        double sum = 0.0;
        for (std::size_t i = 480; i < y.size(); ++i)
            sum += static_cast<double>(y[i]) * y[i];
        const double db = 10.0 * std::log10(sum / static_cast<double>(y.size() - 480) * 2.0 + 1.0e-30);
        if (hz < 20000.0)
            Check(std::fabs(db) < 0.01, "the decimator moves a 1 kHz tone by " + std::to_string(db) + " dB");
        else
            Check(db < -95.0, "the decimator folds a 30 kHz tone back at " + std::to_string(db) + " dB");
    }
}

// Compare the shared FIR history with two independent chains. A short
// identical passage must retain the preceding stereo tail; a long one may
// share the chain, but splitting again must start from that shared history.
void TestStereoDecimatorHistory() {
    for (int factor : { 1, 2, 4, 8 }) {
        StereoDecimator stereo;
        Decimator left, right;
        stereo.Prepare(factor);
        left.Prepare(factor);
        right.Prepare(factor);
        int sample = 0;
        for (int block = 0; block < 150; ++block) {
            const int frames = 1 + (block * 7) % 29;
            const bool different = block == 7 || block == 9 || block == 56 || block > 102;
            if (block == 104) {
                stereo.Reset();
                left.Reset();
                right.Reset();
            }
            std::array<float, 256> l {}, r {};
            for (int i = 0; i < frames * factor; ++i, ++sample) {
                l[i] = static_cast<float>((sample * 13) % 197 - 98) / 128.0f;
                r[i] = different ? l[i] * -0.75f : l[i];
            }
            std::array<float, 256> a = l, b = r;
            stereo.Process(l.data(), r.data(), frames);
            left.Process(a.data(), frames);
            right.Process(b.data(), frames);
            const auto bytes = sizeof(float) * static_cast<std::size_t>(frames);
            Check(std::memcmp(l.data(), a.data(), bytes) == 0 && std::memcmp(r.data(), b.data(), bytes) == 0,
                  "shared decimator loses stereo history at oversampling " + std::to_string(factor));
        }
    }
}

void TestBlackboxBus() {
    // Handheld blackbox: SM83 bus timing (8/12 cycles), NR52/register reads,
    // and Path::Line 50 us DAC disable decay on CH3.
    {
        Handheld hh;
        hh.Prepare(kRate);
        hh.Reset(Handheld::kColor);
        hh.Write(0xFF26, 0x80);
        hh.Write(0xFF24, 0x77);
        hh.Write(0xFF25, 0xFF);
        hh.FinishBoot();
        Check((hh.Read(0xFF26) & 0x80) == 0x80, "handheld NR52 read back power bit");

        const std::int64_t t0 = hh.Now();
        hh.Write(0xFF17, 0x00); // executes immediately at t0; nextCycle = t0 + 12, lastAddr = 0xFF17
        hh.Write(0xFF17, 0xF8); // same-address write scheduled at t0 + 12; nextCycle = t0 + 12 + 8 = t0 + 20
        hh.Write(0xFF19, 0x80); // different-address write scheduled at t0 + 20; nextCycle = t0 + 32
        Check(hh.Now() == t0 && !hh.Chip().DacOn(1), "handheld immediate first write leaves DAC off at t0");
        hh.RunTo(t0 + 12);
        Check(!hh.Chip().DacOn(1), "handheld second write not yet applied before t0 + 12");
        hh.RunTo(t0 + 13);
        Check(hh.Chip().DacOn(1) && (hh.Read(0xFF26) & 0x02) == 0,
              "handheld same-address write applied at +12, trigger not yet at +13");
        hh.RunTo(t0 + 20);
        Check((hh.Read(0xFF26) & 0x02) == 0, "handheld trigger write spaced +8 T-cycles after repeated $FF17");
        hh.RunTo(t0 + 21);
        Check((hh.Read(0xFF26) & 0x02) == 0x02, "handheld trigger write lands at t0 + 20 (+8 T-cycles)");

        // Load all-$FF CH3 wave, let Line's DC coupling settle while playing, then
        // turn off CH3 DAC and verify the 50 us residual decay transitions smoothly
        // and settles back toward zero.
        hh.Reset(Handheld::kColor);
        hh.Write(0xFF26, 0x80);
        hh.Write(0xFF24, 0x77);
        hh.Write(0xFF25, 0xFF);
        hh.FinishBoot();
        for (std::uint16_t a = 0xFF30; a <= 0xFF3F; ++a)
            hh.Write(a, 0xFF);
        hh.Write(0xFF1A, 0x80);
        hh.Write(0xFF1C, 0x20);
        hh.Write(0xFF1D, 0x00);
        hh.Write(0xFF1E, 0x84);
        for (int b = 0; b < 16; ++b) {
            float warmL[128] {};
            float warmR[128] {};
            hh.Render(128, Path::Line, warmL, warmR);
        }
        hh.Write(0xFF1A, 0x00);
        float earlyL[128] {};
        float earlyR[128] {};
        hh.Render(128, Path::Line, earlyL, earlyR);
        double earlyPeak = 0.0;
        double maxDeriv = 0.0;
        for (int i = 0; i < 128; ++i) {
            earlyPeak = std::max(earlyPeak, std::fabs(static_cast<double>(earlyL[i])));
            if (i > 0)
                maxDeriv = std::max(maxDeriv, std::fabs(static_cast<double>(earlyL[i] - earlyL[i - 1])));
        }
        float lateL[128] {};
        float lateR[128] {};
        for (int b = 0; b < 16; ++b) {
            std::fill(std::begin(lateL), std::end(lateL), 0.0f);
            std::fill(std::begin(lateR), std::end(lateR), 0.0f);
            hh.Render(128, Path::Line, lateL, lateR);
        }
        double latePeak = 0.0;
        for (float s : lateL)
            latePeak = std::max(latePeak, std::fabs(static_cast<double>(s)));
        Check(earlyPeak > 0.1 && maxDeriv < earlyPeak * 0.65 && latePeak < earlyPeak * 0.25,
              "handheld Path::Line CH3 DAC off fades over 50 us decay (early=" + std::to_string(earlyPeak)
                  + " deriv=" + std::to_string(maxDeriv) + " late=" + std::to_string(latePeak) + ")");

        // Reloading CH3 Wave RAM (NR30 = $00 -> 16 Wave RAM writes -> NR30 = $80,
        // ~48.6 us) must clamp the floating 50 us decay upon re-enable instead of
        // superposing the residual tail onto the newly driven rail.
        hh.Reset(Handheld::kColor);
        hh.Write(0xFF26, 0x80);
        hh.Write(0xFF24, 0x77);
        hh.Write(0xFF25, 0xFF);
        hh.FinishBoot();
        for (std::uint16_t a = 0xFF30; a <= 0xFF3F; ++a)
            hh.Write(a, 0x00); // code 0 -> +1.0 rail
        hh.Write(0xFF1A, 0x80);
        hh.Write(0xFF1C, 0x20);
        hh.Write(0xFF1D, 0x00);
        hh.Write(0xFF1E, 0x80);
        float railL[256] {}, railR[256] {};
        hh.Render(256, Path::Line, railL, railR);
        double steadyRail = 0.0;
        for (float s : railL)
            steadyRail = std::max(steadyRail, std::fabs(static_cast<double>(s)));
        hh.Write(0xFF1A, 0x00);
        for (std::uint16_t a = 0xFF30; a <= 0xFF3F; ++a)
            hh.Write(a, 0x00);
        hh.Write(0xFF1A, 0x80);
        hh.Write(0xFF1E, 0x80);
        float reloadL[256] {}, reloadR[256] {};
        hh.Render(256, Path::Line, reloadL, reloadR);
        double reloadPeak = 0.0;
        for (float s : reloadL)
            reloadPeak = std::max(reloadPeak, std::fabs(static_cast<double>(s)));
        Check(reloadPeak <= steadyRail * 1.05,
              "handheld CH3 Wave RAM reload must clamp floating DAC tail without rail overshoot (reload="
                  + std::to_string(reloadPeak) + " rail=" + std::to_string(steadyRail) + ")");
    }

    // Console blackbox: 6502 bus spacing, 5B $C000/$E000 latch, MMC5 $5011 PCM
    // inverted step, and FDS $4089 2/3/4/5 kHz RC corner shift.
    {
        Console con;
        con.Prepare(kRate);
        con.Reset(Console::kFamicom, Console::k5B);
        con.FinishBoot();
        con.Write(0xC000, 0x07);
        con.Write(0xE000, 0x3E);
        con.Write(0xC000, 0x08);
        con.Write(0xE000, 0x0F);
        con.Write(0xC000, 0x00);
        con.Write(0xE000, 0xA0);
        con.Write(0xC000, 0x01);
        con.Write(0xE000, 0x00);
        double peak5B = 0.0;
        for (int b = 0; b < 2; ++b) {
            float left[256] {};
            float right[256] {};
            con.Render(256, Path::Pin, left, right);
            for (float s : left)
                peak5B = std::max(peak5B, std::fabs(static_cast<double>(s)));
        }
        Check(peak5B > 0.01, "console 5B plays via $C000/$E000 bus writes");

        con.Reset(Console::kFamicom, Console::kMmc5);
        con.Write(0x5015, 0x00);
        con.Write(0x5010, 0x00);
        con.Write(0x5011, 0x00);
        con.FinishBoot();
        con.Write(0x5011, 0xFF);
        float left[256] {};
        float right[256] {};
        con.Render(256, Path::Pin, left, right);
        double minSample = 0.0;
        for (float s : left)
            minSample = std::min(minSample, static_cast<double>(s));
        Check(minSample < -0.15, "console MMC5 $5011 step outputs inverted PCM on mixer");

        auto fdsAmp = [&](int master, int waveCycles) {
            con.Reset(Console::kFamicom, Console::kFds);
            con.Write(0x4023, 0x83);
            con.Write(0x4080, 0xA0);
            con.Write(0x4084, 0x80);
            con.Write(0x408A, 0xE8);
            con.Write(0x4089, static_cast<std::uint8_t>(0x80 | (master & 3)));
            for (int i = 0; i < 64; ++i) {
                const int halfPeriod = 32 / waveCycles;
                const std::uint8_t sample = ((i / halfPeriod) & 1) ? 63 : 0;
                con.Write(static_cast<std::uint16_t>(0x4040 + i), sample);
            }
            con.Write(0x4089, static_cast<std::uint8_t>(master & 3));
            con.Write(0x4082, 0x27);
            con.Write(0x4083, 0x09); // ~1000 Hz * waveCycles
            con.FinishBoot();
            double peak = 0.0;
            for (int b = 0; b < 8; ++b) {
                float bufL[256] {};
                float bufR[256] {};
                con.Render(256, Path::Line, bufL, bufR);
                if (b >= 3) {
                    for (float s : bufL)
                        peak = std::max(peak, std::fabs(static_cast<double>(s)));
                }
            }
            return peak;
        };
        const double r0 = fdsAmp(0, 4) / fdsAmp(0, 1);
        const double r3 = fdsAmp(3, 4) / fdsAmp(3, 1);
        Check(r3 > r0 * 1.25, "console FDS $4089 master volume shifts RC corner higher (2 kHz vs 5 kHz)");
    }
}

void TestLongBoardInitialization() {
    // Rack oversampling can put the machines at 384 kHz. The bus timeline
    // then spans multiple render windows during a long setup sequence.
    const auto settled = [](auto& board) {
        std::array<float, 64> l {}, r {};
        board.FinishBoot();
        const bool aligned = board.Now() == board.CycleAt(0);
        board.Render(64, Path::Pin, l.data(), r.data());
        return aligned && std::all_of(l.begin(), l.end(), [](float x) { return x == 0.0f; })
                       && std::all_of(r.begin(), r.end(), [](float x) { return x == 0.0f; });
    };
    Handheld handheld;
    handheld.Prepare(384000);
    handheld.Reset(Handheld::kOriginal);
    handheld.Write(0xFF26, 0x80);
    handheld.Write(0xFF25, 0x11);
    handheld.Write(0xFF12, 0xF0);
    for (int i = 0; i < 800; ++i)
        handheld.Write(0xFF24, i % 2 == 0 ? 0x11 : 0x77);
    Check(settled(handheld) && handheld.Read(0xFF24) == 0x77,
          "long handheld boot must land its final mixer setting at rest");

    Console console;
    console.Prepare(384000);
    console.Reset(Console::kFamicom, Console::kNone);
    for (int i = 0; i < 800; ++i)
        console.Write(0x4011, i % 2 == 0 ? 63 : 127);
    Check(settled(console) && console.Apu().Out(nes::Apu::kDmc) == 127,
          "long console boot must land its final DAC setting at rest");
}

// A disk driver can write $4089 several times in one output sample. Its
// analog filter must see the same settings across any legal block partition.
void TestDiskMasterWrites() {
    for (const int rate : { 48000, 384000 }) {
        const auto render = [rate](int block) {
            Console board;
            board.Prepare(rate);
            board.Reset(Console::kFamicom, Console::kFds);
            board.Write(0x4023, 0x83);
            board.Write(0x4080, 0xA0);
            board.Write(0x4089, 0x80);
            for (int i = 0; i < 64; ++i)
                board.Write(static_cast<std::uint16_t>(0x4040 + i), static_cast<std::uint8_t>(i));
            board.Write(0x4089, 0);
            board.Write(0x4082, 0x27);
            board.Write(0x4083, 0x09);
            board.FinishBoot();
            for (int i = 0; i < 128; ++i)
                board.Write(0x4089, static_cast<std::uint8_t>(i % 4));
            std::array<float, 512> left {}, right {};
            for (int at = 0; at < 512; at += block)
                board.Render(std::min(block, 512 - at), Path::Line, left.data() + at, right.data() + at);
            return left;
        };
        const auto reference = render(1);
        Check(*std::max_element(reference.begin(), reference.end()) > .01f,
              "disk master volume sequence must produce an audible waveform");
        for (const int block : { 3, 64, 256 })
            Check(render(block) == reference, "disk RC master writes changed with render block size");
    }
}

// Every unit of a board is drawn from its serial within the board's spread
// (Board.h, UnitSpread): serial 0 is the nominal unit, no two of a set of
// sixteen share a crystal, and a crystal's pull moves a held note by its
// ratio, the period unchanged.
void TestUnits() {
    for (BoardKind kind : { BoardKind::Handheld, BoardKind::Console, BoardKind::Computer }) {
        const char* name = kind == BoardKind::Handheld ? "handheld" : kind == BoardKind::Console ? "console" : "computer";
        const UnitSpread spread = kind == BoardKind::Handheld ? Handheld::kSpread
                                  : kind == BoardKind::Console ? Console::kSpread
                                                               : Computer::kSpread;
        const UnitTraits nominal = Machine::TraitsOf(kind, 0);
        Check(nominal.clock == 0 && nominal.warmUp == 0 && nominal.level == 1.0 && nominal.corner == 1.0,
              std::string(name) + ": unit 0 is not the nominal unit");
        std::vector<std::int64_t> clocks;
        for (int serial = 1; serial < 16; ++serial) {
            const UnitTraits t = Machine::TraitsOf(kind, serial);
            Check(std::llabs(t.clock) <= spread.clock && t.warmUp >= 0 && t.warmUp <= spread.warmUp
                      && std::fabs(t.level - 1.0) <= spread.level && std::fabs(t.corner - 1.0) <= spread.corner,
                  std::string(name) + ": unit " + std::to_string(serial) + " lies outside the board's spread");
            Check(std::find(clocks.begin(), clocks.end(), t.clock) == clocks.end(),
                  std::string(name) + ": unit " + std::to_string(serial) + " shares another's crystal");
            clocks.push_back(t.clock);
        }
    }
    // One percent fast is 17.2 cents sharp.
    const double pull = 1200.0 * std::log2(1.01);
    for (const Setup& setup : { Setups()[0], Setups()[2] }) {
        auto m = std::make_unique<Machine>();
        ChannelSettings note;
        note.voice = Voice::Pulse;
        note.shape = 2;
        note.volume = m->QuantizeVolume(0, Voice::Pulse, 1.0);
        Check(m->PeriodFor(0, Voice::Pulse, KeyHz(57), note.shape, note.period), std::string(setup.name) + ": A3 out of reach");
        const Render plain = Play(*m, setup.settings, 0, note, 1.0, Path::Pin);
        m->Prepare(kRate);
        m->Reset(setup.settings, Timebase::kTrimUnit / 100);
        m->Start(0, note);
        Render pulled;
        pulled.left.assign(kRate, 0.0f);
        pulled.right.assign(kRate, 0.0f);
        for (int done = 0; done < kRate; done += 256)
            m->Render(std::min(256, kRate - done), Path::Pin, pulled.left.data() + done, pulled.right.data() + done);
        const double moved = Cents(Measure(pulled.left, KeyHz(57), kRate, 0.2), Measure(plain.left, KeyHz(57), kRate, 0.2));
        Check(std::fabs(moved - pull) < 0.2, std::string(setup.name) + ": a 1 % crystal pull moves A3 "
              + std::to_string(moved) + " cents, not " + std::to_string(pull));
    }
}

// Silence after a loud step must leave the coupling capacitor exactly zero,
// not decaying through the subnormal range (flush-to-zero is off in the Rack).
void TestChargeHighPassLandsOnZero() {
    static_assert(alignof(Handheld) <= 8);
    static_assert(alignof(ChargeHighPassPair) <= 8);
    ChargeHighPass hp;
    ChargeHighPass hpRight;
    ChargeHighPassPair pair;
    hp.Design(0.999958, kRate);   // the original handheld's factor per clock
    hpRight.Design(0.999958, kRate);
    pair.Design(0.999958, kRate);
    for (int i = 0; i < 1000; ++i) {
        const double l = 0.5;
        const double r = -0.25;
        const double sl = hp.Process(l);
        const double sr = hpRight.Process(r);
        const auto p = pair.Process(protocodus::dsp::math::Double2::Of(l, r));
        Check(p[0] == sl && p[1] == sr, "ChargeHighPassPair must be bit-exact with scalar ChargeHighPass");
    }
    double last = 1.0;
    protocodus::dsp::math::Double2 lastPair {};
    for (int i = 0; i < 60 * kRate; ++i) {
        last = hp.Process(0.0);
        hpRight.Process(0.0);
        lastPair = pair.Process(protocodus::dsp::math::Double2::Splat(0.0));
    }
    Check(last == 0.0, "ChargeHighPass output is exactly zero after a minute of silence");
    Check(lastPair[0] == 0.0 && lastPair[1] == 0.0, "ChargeHighPassPair output is exactly zero after a minute of silence");
    Check(std::fpclassify(hp.Process(0.0)) == FP_ZERO, "ChargeHighPass holds no subnormal state");
    const auto zeroPair = pair.Process(protocodus::dsp::math::Double2::Splat(0.0));
    Check(std::fpclassify(zeroPair[0]) == FP_ZERO && std::fpclassify(zeroPair[1]) == FP_ZERO,
          "ChargeHighPassPair holds no subnormal state");
}

int main() {
    TestChargeHighPassLandsOnZero();
    TestKernels();
    TestStereoDecimatorHistory();
    auto machine = std::make_unique<Machine>();
    TestPitch(*machine);
    TestRanges(*machine);
    TestLevels(*machine);
    TestNoise(*machine);
    TestStopAndRates(*machine);
    TestRestAfterReset(*machine);
    TestMonitorPathSwitch(*machine);
    TestBlackboxBus();
    TestDiskMasterWrites();
    TestLongBoardInitialization();
    TestUnits();
    if (failures == 0)
        std::printf("Reboot.Boards: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
