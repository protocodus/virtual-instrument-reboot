#pragma once

// The factory bank every front end and the demo renderer read: sounds of our
// own on every device, named for what they do, never after a game, a
// console or a chip. Times are in ms (RebootControls.h). A preset is the Init patch (RebootControls.h) with the
// settings it lists.

#include "RebootControls.h"

#include <array>

namespace protocodus::reboot {

struct Setting {
    int control = kControlCount; // kControlCount: unused
    double value = 0.0;
};

struct Preset {
    const char* name;
    std::array<Setting, 24> settings;

    Controls ToControls() const {
        Controls c;
        for (const Setting& s : settings)
            if (s.control < kControlCount)
                c[s.control] = s.value;
        return c;
    }
};

// The bank covers every device's best sounds, single and with Double, short
// and long, and a few arpeggios (owner, 2026-12-11: "a rich subset of a
// cartesian of: all devices * best sounds * single vs. double * short vs.
// long, few of them might be arps"). The first is the default: the console's
// quarter pulse, doubled, with a vibrato that waits a moment ("definitely a
// double with some vibrato, sounding very recognizable and authentic").
inline constexpr std::array<Preset, 28> kPresets { {
    { "Pulse Lead", { { { kBoard, 1 }, { kShape, 1 }, { kLevel, 13 }, { kDecay, 260 }, { kSustain, 11 },
                        { kRelease, 380 }, { kVibratoDepth, 14 }, { kVibratoRate, 5.8 }, { kVibratoDelay, 220 },
                        { kDouble, 1 }, { kDetune, 10 } } } },
    // Handheld.
    { "Pocket Lead", { { { kLevel, 13 }, { kDecay, 130 }, { kSustain, 11 }, { kRelease, 550 },
                         { kVibratoDepth, 12 }, { kVibratoDelay, 250 }, { kDouble, 1 }, { kDetune, 6 } } } },
    { "Pocket Pluck", { { { kShape, 2 }, { kLevel, 14 }, { kDecay, 180 }, { kSustain, 0 }, { kRelease, 120 } } } },
    { "Pocket Duet", { { { kShape, 0 }, { kSides, 1 }, { kLevel, 13 }, { kDecay, 300 }, { kSustain, 9 },
                         { kRelease, 300 }, { kVibratoDepth, 8 }, { kVibratoDelay, 300 } } } },
    { "Wave Bass", { { { kMode, 1 }, { kGlide, 40 }, { kPart, 1 }, { kShape, 1 }, { kLevel, 15 },
                       { kSustain, 15 }, { kRelease, 250 }, { kTranspose, -12 } } } },
    { "Wave Pad", { { { kPart, 1 }, { kShape, 5 }, { kLevel, 14 }, { kAttack, 350 }, { kSustain, 13 },
                      { kRelease, 1200 }, { kVibratoDepth, 6 }, { kVibratoDelay, 400 }, { kDouble, 1 },
                      { kDetune, 14 } } } },
    { "Pocket Arp", { { { kRevision, 1 }, { kMode, 2 }, { kArpRate, 2 }, { kShape, 1 }, { kDecay, 100 },
                        { kSustain, 8 }, { kRelease, 400 } } } },
    { "Static Snare", { { { kPart, 2 }, { kShape, 0 }, { kLevel, 15 }, { kDecay, 500 }, { kSustain, 0 },
                          { kRelease, 0 }, { kVelocity, 0.8 } } } },
    // Console.
    { "Pulse Pluck", { { { kBoard, 1 }, { kShape, 2 }, { kLevel, 14 }, { kDecay, 150 }, { kSustain, 0 },
                         { kRelease, 100 } } } },
    { "Pulse Glide", { { { kBoard, 1 }, { kMode, 1 }, { kGlide, 120 }, { kVibratoDepth, 20 },
                         { kVibratoDelay, 300 }, { kShape, 1 }, { kDecay, 330 }, { kSustain, 10 },
                         { kRelease, 500 }, { kDouble, 1 }, { kDetune, 12 } } } },
    { "Chip Chords", { { { kBoard, 1 }, { kShape, 0 }, { kPolyChannels, 1 }, { kLevel, 12 }, { kDecay, 350 },
                         { kSustain, 6 }, { kRelease, 250 }, { kDouble, 1 }, { kDetune, 6 } } } },
    { "Triangle Bass", { { { kBoard, 1 }, { kMode, 1 }, { kPart, 1 }, { kLevel, 15 }, { kSustain, 15 },
                           { kRelease, 0 }, { kTranspose, -12 } } } },
    { "Triangle Flute", { { { kBoard, 1 }, { kMode, 1 }, { kGlide, 25 }, { kPart, 1 }, { kSustain, 15 },
                            { kRelease, 150 }, { kVibratoDepth, 18 }, { kVibratoDelay, 280 } } } },
    { "Rising Arp", { { { kBoard, 1 }, { kMode, 2 }, { kArpRate, 2 }, { kArpOrder, 2 }, { kShape, 1 },
                        { kDecay, 90 }, { kSustain, 6 }, { kRelease, 200 }, { kDouble, 1 } } } },
    { "Noise Hat", { { { kBoard, 1 }, { kPart, 2 }, { kShape, 1 }, { kLevel, 12 }, { kDecay, 70 }, { kSustain, 0 },
                       { kRelease, 0 }, { kVelocity, 0.8 } } } },
    // Cartridge A (Cart 1): the saw and the eight-step pulse.
    { "Saw Lead", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 1 }, { kMode, 1 }, { kGlide, 30 },
                      { kVibratoDepth, 10 }, { kVibratoDelay, 200 }, { kPart, 4 }, { kLevel, 13 },
                      { kSustain, 15 }, { kRelease, 750 } } } },
    { "Saw Brass", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 1 }, { kPart, 4 }, { kLevel, 14 },
                       { kAttack, 60 }, { kDecay, 400 }, { kSustain, 12 }, { kRelease, 500 },
                       { kVibratoDepth, 10 }, { kVibratoDelay, 350 }, { kDouble, 1 }, { kDetune, 12 } } } },
    { "Pulse Keys", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 1 }, { kPart, 3 }, { kShape, 3 },
                        { kLevel, 13 }, { kDecay, 250 }, { kSustain, 4 }, { kRelease, 300 }, { kDouble, 1 },
                        { kDetune, 8 } } } },
    // Cartridge B (Cart 1).
    { "Pulse Stab", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 2 }, { kPart, 3 }, { kShape, 1 },
                        { kLevel, 14 }, { kDecay, 200 }, { kSustain, 0 }, { kRelease, 150 } } } },
    // Cartridges C, D and E (Cart 2).
    { "Wave Choir", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 3 }, { kPart, 3 }, { kShape, 5 },
                        { kLevel, 14 }, { kAttack, 400 }, { kSustain, 13 }, { kRelease, 1500 },
                        { kVibratoDepth, 8 }, { kVibratoDelay, 400 }, { kDouble, 1 }, { kDetune, 12 } } } },
    { "Disk Organ", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 4 }, { kPart, 3 },
                        { kShape, 5 }, { kLevel, 15 }, { kAttack, 250 }, { kSustain, 15 }, { kRelease, 1000 },
                        { kMod, 12 } } } },
    { "Disk Bell", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 4 }, { kPart, 3 }, { kShape, 0 },
                       { kLevel, 15 }, { kDecay, 900 }, { kSustain, 0 }, { kRelease, 900 }, { kMod, 24 } } } },
    { "Bright Square", { { { kBoard, 1 }, { kRevision, 1 }, { kExpansion, 5 }, { kPart, 3 }, { kLevel, 13 },
                           { kDecay, 300 }, { kSustain, 11 }, { kRelease, 500 }, { kVibratoDepth, 10 },
                           { kVibratoDelay, 250 }, { kDouble, 1 }, { kDetune, 8 } } } },
    // Computer.
    { "Filter Bass", { { { kBoard, 2 }, { kMode, 1 }, { kGlide, 30 }, { kPart, 1 }, { kShape, 2 }, { kLevel, 15 },
                         { kSustain, 15 }, { kRelease, 150 }, { kTranspose, -12 } } } },
    { "Buzz Lead", { { { kBoard, 2 }, { kMode, 1 }, { kGlide, 20 }, { kShape, 1 }, { kLevel, 14 }, { kDecay, 250 },
                       { kSustain, 12 }, { kRelease, 400 }, { kVibratoDepth, 15 }, { kVibratoDelay, 250 } } } },
    { "Tone Chords", { { { kBoard, 2 }, { kShape, 0 }, { kLevel, 13 }, { kDecay, 300 }, { kSustain, 5 },
                         { kRelease, 250 }, { kDouble, 1 }, { kDetune, 8 } } } },
    { "Grit Arp", { { { kBoard, 2 }, { kRevision, 1 }, { kMode, 2 }, { kArpRate, 3 }, { kShape, 2 }, { kDecay, 120 },
                      { kSustain, 7 }, { kRelease, 300 } } } },
    { "Metal Hits", { { { kBoard, 2 }, { kPart, 2 }, { kShape, 2 }, { kLevel, 15 }, { kDecay, 350 }, { kSustain, 0 },
                        { kRelease, 0 }, { kVelocity, 0.8 } } } },
} };

} // namespace protocodus::reboot
