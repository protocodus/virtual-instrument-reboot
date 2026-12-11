#pragma once

// Shared playing-layer types used by the machine drivers and engine.
// The hardware boards (Boards/) know nothing about these types.

#include <cstdint>

namespace protocodus::reboot {

// What a channel plays, as the playing layer chooses parts by it.
enum class Voice : std::uint8_t {
    Pulse,     // rectangle with a duty register
    Triangle,  // the 2A03's 32-step triangle, no volume
    Wave,      // a channel playing a wave from RAM
    ModWave,   // the disk unit's wave with its modulator
    Saw,       // the VRC6's accumulator
    Tone,      // a square with no duty register (the 5B)
    Noise,
    Distortion, // the computer's 16-bit pair, its pulses through a polynomial counter's distortion
    HighPass,   // the computer's pair high-passed by the other pair: their beat
};

// A note's settings in the chip's own units. The driver computes `period` with
// PeriodFor, stores the chip's native volume step in `volume` via
// QuantizeVolume, and passes the part's shape and modulation.
struct ChannelSettings {
    Voice voice = Voice::Pulse;
    std::int64_t period = 0;
    int volume = 0;
    int shape = 0;
    int mod = 0;
    // The channel's own units, where it has them (Machine::EnvelopeOf,
    // Machine::HasSweep); a channel without one plays as if they were 0.
    int pace = 0;         // its envelope unit steps the volume once every `pace` of its steps (the 5B's: its period); 0: the volume stays as written
    bool up = false;      // that envelope climbs; else it falls
    int sweep = 0;        // its sweep unit's pitch steps from the start: 1 to 7 a step's size (8 - its shift), + up, - down; 0 none
    int sweepPace = 0;    // the sweep's steps apart, 1 to 8 of the unit's own (a pace past the unit's last is its last)
    bool spread = false;  // the handheld's sides (NR51): pulse 1 left, pulse 2 right, the others both; else every channel both
    // The period without the vibrato's swing, or -1 (1.1.3): where a chip
    // cannot change a register range without a restart (the MMC5's high
    // bits, the disk unit's and the Namco 163's wave folding), the range
    // follows this and the swing past it holds at its edge.
    std::int64_t centre = -1;
};

// A channel's own envelope unit, as a driver must know it to play it.
struct EnvelopeUnit {
    int paces = 0;              // pace codes 1 to `paces`; 0: the channel has none
    double cycles = 0.0;        // the board's cycles one volume step takes at pace 1; pace n takes n times as long
    bool climbs = false;        // it can count up as well as down
    bool fromVolume = false;    // it starts from the volume written; else always from the top
    int top = 15;               // the volume it counts between 0 and: 15, the disk unit's gain 32
    bool shared = false;        // one unit for all of its chip's channels (the 5B's): a trigger restarts it on each
};

// The whole period register nearest in pitch to an exact real one. Every
// pitch here goes as a count or as its inverse, so the nearer count is the
// nearer in ratio: the lower one while count is under the geometric mean
// of the two. Under 1 the count rounds as before, so a key far over a
// channel's top note stays out of its reach.
inline std::int64_t NearestCount(double count) noexcept {
    if (!(count < 1.0e15))
        return std::int64_t { 1 } << 50;
    if (count < 1.0)
        return count >= 0.5 ? 1 : 0;
    const auto low = static_cast<std::int64_t>(count);
    const double l = static_cast<double>(low);
    return count * count < l * (l + 1.0) ? low : low + 1;
}

} // namespace protocodus::reboot
