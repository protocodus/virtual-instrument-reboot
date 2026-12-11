# Decisions

What was decided, by whom and on what grounds. A direction chosen by ear is
recorded as chosen by ear; a measured one names its measure.

## 2026-12-11 — 1.1.3: Bias glides instead of stepping

**Owner report** (2026-12-11): "i aso noticed the instrument "hums" when
you change bias value on the back". The cause was measured: a Bias change
was played as the hardware's `$4011` jump, and through the AC coupling each
jump clicked, so the run of steps a turned knob sends buzzed, -22 dBFS peak
above 20 Hz with no note held (a 1 s sweep in 1024-sample steps).

- **Chosen:** the console's mixer holds the DMC code it had and glides to
  the new one, critically damped (60 rad/s, about 80 ms to settle), moved
  every 4 samples; the residual is under -55 dBFS peak above 20 Hz and
  under -84 dBFS rms above 100 Hz. Bias is a setting on the back, not a
  sound to play, so its live step is not kept for accuracy's sake.
- **Kept:** Bias at reset settles the output stages as before; the
  settled level, the mixer's nonlinearity and every demo are unchanged.
- **Pin** still swells with the DC through its 5 Hz blocker, which is
  infrasonic.

## 2026-12-11 — 1.1.3: vibrato across a pulse's high bits

**Owner report** (2026-12-11): "console - pulse - shape 3, line, model 2 F1
behaves weirldy, differnt than neighbouring notes"; "similar behaviour for
A1, A2"; "seems it is vibrato - it disappears when i set deth to zero. why
only certain notes are impacted?"

- **Cause:** a held pulse note's vibrato that crosses a multiple of 256 in
  its period writes $4003, which restarts the sequencer and the envelope
  (NESdev, APU Pulse). F1's period is $500, A2's $3F8; a cycle measured by
  its rising crossings came out up to 29 times its neighbours' (B0 150).
  A0 and A1 swing past the pulse's reach and were handed to the triangle,
  or silenced, twice a vibrato cycle.
- **Chosen:** carry the high bits with the sweep unit, a technique of the
  era's player routines (CarryHigh in ConsoleDriver.h), and judge hand-offs
  on the pitch without its vibrato. Every cycle now stays within 28 % of
  its neighbours' at 50 cents (the vibrato's own change); the demos are
  unchanged. Kept: a trigger, or a step the driver's count of the sweep
  unit cannot vouch for, still writes $4003.

## 2026-12-11 — 1.1.3: a sweep of every sound

**Owner direction** (2026-12-11): "can you run all notes at 3 velocities,
all devices and sound, and see if you notice any artifact or quirk, also
volume?" Every board, revision, cartridge, part and distinct shape, all
128 keys at velocities 30, 80 and 127 (62 208 notes, 350 ms each), measured
for level, pitch, onset, DC, clipping and non-finite samples.

- **Fixed:** Crackle's dead keys (its period now misses 31) and the 5B's
  Level and velocity law (its quantizer works in dB), both measured above.
- **Kept, the chips' own:** the console pulse's hand-off to the triangle
  below its reach (a 4 to 6 dB step at A0 on the Famicom); the top keys'
  period grid (the disk unit's G#7, the PAL pulse's F#8); the Computer
  Filter's tuning grid (README, The computer); a pulse note's first step,
  whose length depends on where the timer is, since $4003 does not reset
  it, so notes start 2 to 5 ms after the key with or without a short step.

## 2026-12-10 — 1.1.2: Mono retriggers on every key-down

**Owner direction** (2026-12-10, relayed by the project's coordinator):
"when switching or plying note too fast, the instrument does not react",
then, on the cause found, "use retrigger mode i guess? since if we alter
the same pair of notes quickly, the envelope ends soon and instrument
becomes silent". A legato Mono move changed the pitch only, so a fast
trill, which overlaps its keys, rode one envelope: on a patch that decays
to Sustain 0 at Decay 300 ms, a 100 ms trill fell under -80 dBFS by its
fourth note and stayed silent on every board with either envelope.

- **Every Mono key-down starts the envelope again** (attack from the start,
  as a new note's), whether or not the previous key is still held; so
  does the return to a still-held key when the top key lifts. In Chip the
  trigger is written as a Poly note's, with no further quirk. Glide still
  applies, from the pitch the note had reached.
- **Kept:** a channel handoff with no key-down (a bend under the pulses'
  floor) keeps the envelope where it is; Arp keeps its Arp retrigger.
- **Moved:** Buzz Lead's demo (Mono, Decay 250 ms, Sustain 12). The other
  Mono presets' demos do not overlap their keys.

## 2026-12-10 — 1.1.2: Double wins over Spread

**Owner direction** (2026-12-10, relayed by the project's coordinator):
"do double and spread go well together? i do not think so. maybe we should
disable one when other is active", and the coordinator's choice that
Double wins. Double folds each set to one side, so Spread's left and right
pulses were summed back together, 6 dB under Sides Both, with no stereo.

- **With Double on, the engine ignores Spread**, and a handheld chord plays
  as with Sides Both, bit for bit. Without Double, Spread is unchanged.
- `Reboot.ParameterReach` checks Spread with Double off; a Rack panel dims
  Spread while Double is on.

## 2026-12-10 — 1.1.1: the step table integrated over each sample (by ear)

Every step a board makes reaches the host through the shared library's
step buffer (`FixedPointSincStepBuffer`), which adds a table of taps for
the step and sums them. Its table held the band-limited impulse's point
samples, and summing point samples is not the continuous integral: the
steps carried a 1/sinc(f/fs) treble lift, +0.63, +1.65 and +2.63 dB at 10,
16 and 20 kHz at 48 kHz and 1x, which nothing asked for. Removing it is
audible on bright parts, and whether that is an improvement was put to the
ear: a set in `dsp-audit-2026-12-10/listening/reboot-step-buffer/` in the
project's files, Square Lead's committed demo at 48 kHz, 1x, block 256,
matched on whole-file RMS (B trimmed +0.033 dB).

| Letter | The step table | Chosen |
| --- | --- | --- |
| A (1.0.2, library 0.26.0) | the windowed sinc's point samples, summed: the treble lift above, worst alias under 20 kHz -79.9 dBc (a square, f0 2 to 9.5 kHz) | |
| B | the same windowed sinc (Kaiser beta 10, 33 taps, 256 phases, rows summing to exactly one) integrated over each sample: flat (0.00 dB at 10 and 16 kHz, -0.01 at 20), worst alias -85.1 dBc, a step half a sample earlier, the same cost | **B**, the owner's choice (2026-12-10) |

Licensed by that choice: the library's integrated table (ProtocodusDSP
0.29.0, its generator `Tools/generate_blep_table.py` and its check
`ProtocodusDSP.BlepTable`) and Reboot's pin on it, the level trims written
again for it (`RebootLevels --write`: 409 of the 498 parts and shapes
moved by 0.05 dB or more, at most 2.71 dB, each trim raised, since
losing the lift left the parts quieter), and `Reboot.Boards` measuring the
rendered step's passband rather than the taps'. The flatness is a
measurement; that it is the better sound is the owner's ear. The reported
latency stays at the step buffer's 16 samples at 1x, the whole sample at
or after a step's midpoint, which the Rack device reports too.

## 2026-12-10 — 1.1.0: Mono glides from the last note, always

**Owner direction** (2026-12-10, relayed by the project's coordinator):
"glide should not work on overlapping notes only - generally, in synths,
it acts no matter what distance there is between the notes". Mono glided
only on a legato move; a detached note started on its own pitch.

- **Every Mono note glides** from the pitch the last Mono note's glide had
  reached on each set's driver, whether that note is held, releasing or
  silent (StartMono), over Glide's time. A glide the last note had not
  finished goes on in the silence, as a mono synth's portamento holds the
  last key's pitch and keeps sliding to it after the gate closes.
- **Nothing to glide from** after a load, Reset, Panic or a revoicing (a
  change that plays the held keys again): the first Mono note starts on its
  own pitch. Glide 0, Poly and Arp are unchanged.
- **The reach test** (`Reboot.ParameterReach`) found the frozen first form
  wrong: a probe chord struck at once ends on its top key, so with a glide
  frozen at the last note's end the probe after a long glide started where
  the long glide had stopped, while the run that never changed did not.
  Letting the glide go on in the silence, as an analog portamento does,
  is what a synth plays and settles both runs alike.

## 2026-12-10 — 1.1.0: a pitch sweep stops at about an octave

**Owner direction** (2026-12-10, on a card): "Stop the pitch sweep once it
has moved an octave": "The driver switches the sweep off at the step
nearest an octave up or down, as a player routine could." A sweep ran on
until the chip stopped it: on the handheld the period climbs to the top of
the range and the channel turns off; on the console a rising sweep
mutes under period 8.

- **Ours, a player routine's technique**, on the chips' own rules: the
  driver counts the sweep's steps from the documented clocks (the
  handheld's DIV-APU from power-on, its sweep on steps 2 and 6; the
  console's half frames from the frame counter's restart at the driver's
  `$4017` write), picks the period nearest half or twice the trigger's
  among those the note still plays at, and on the frame nearest it writes
  the sweep off. It never reads the chip.
- **The handheld** writes pace 0, keeping a falling sweep's subtract bit,
  since clearing it after a subtraction turns CH1 off (Pan Docs, Obscure
  Behavior). **The console** writes `$08`, as its boot already did: enable
  clear, negate set, shift 0, whose target never passes `$7FF`, so the
  channel is never muted by it.
- **A step either side.** The driver writes on its frames only, so at the
  paces whose steps come about as often as a frame or more often the stop
  can land a step from the nearest; `Reboot.Engine` (TestSweepOctave) holds
  every size and pace, up and down, on both boards to within one step.
  The console's old test that a rising sweep was not muted under period 8
  now checks that it stops near A5 and plays on.
- No factory preset uses Sweep, so the presets and demos are unchanged.

## 2026-12-10 — 1.1.0: the envelope follows Sync

**Owner direction** (2026-12-10, relayed by the project's coordinator):
"when "sync" is checked, ensure envelope, vibrat, arp, glide are
time-synced". Arp rate, Vibrato rate, Vibrato delay and Glide already were
(0.8.0, 0.9.0, 0.11.0); the envelope was not, though Sync sits in the Rack
panel's Envelope row.

- **Attack, Decay and Release sync time** join at the end of the controls,
  with Glide's times (Off, 1/64 to 1/1). Defaults Off, 1/4 and 1/8, the
  note values nearest the ms defaults (0, 400 and 250 ms) at 120 BPM; no
  factory preset turns Sync on, so the presets and demos are unchanged.
- **Both envelope modes** take them, since both start from the same three
  times: the Driver steps the volume over them, and Chip picks the envelope
  unit's pace nearest them (PaceFor), so a synced time lands where an ms
  time of the same length would, never on an envelope the chip lacks.

## 2026-12-10 — 1.0.1: a third machine, the computer's POKEY, before release

**Owner direction** (2026-12-10): asked to raise the Rack panel and add one
more faithfully emulated chip in the same architecture, then "focus on
distinct sound", "or different chip - we only need it to be described so we
can replicate its audio microcode and circuitry"; chose **Atari 8-bit
POKEY** on a card, and "do it 1.0.0".

- **No version of its own.** An exception the owner made ("do it 1.0.0"):
  the computer joins before the first upload, so it takes no bump. While
  it was on a branch, 1.0.1 (the Handheld's denormal fix) reached main, and
  versions only go up, so the computer ships in 1.0.1 with that fix rather
  than as 1.0.2.
- **Why POKEY.** It is described to the cycle by a public reference (the
  Altirra Hardware Reference Manual, chapter 5 and Appendix E), and it
  sounds unlike the other two machines: polynomial-masked squares and
  buzzes, and a saw no other board can make, from two timers beating
  through its high-pass flip-flop.
- **Three parts, chosen for distinct sound (ours).** Tone (square, buzz,
  grit), Filter (the high-pass saw, 4 to 32 steps) and Noise (five
  colours). Two 16-bit voices, so every note has the full pitch range. The
  serial two-tone mode and the slow clocks are in the core but no part
  plays them.
- **The Filter's pairs (ours, measured).** A saw that repeats exactly
  needs channel 4's period to be a whole multiple of the pair's
  difference; those pairs alone cannot keep long saws in tune past the
  bass, so the driver takes them when one is within 2 cents of the key
  and otherwise the nearest pair to the shape's length within 2 cents,
  whose steps wander by a pulse a cycle. `Reboot.Boards` holds every key
  within 2 cents to C5, 3 to C6 and 7 to C7. A 64-step shape was dropped:
  it is in tune almost nowhere above the bass.
- **Not decided by ear.** No one has listened to the computer against a
  machine; the demos were not auditioned before this entry.

## 2026-12-04 — 0.11.0: two envelope modes, no Driver rate, a synced vibrato delay

**Owner direction** (2026-12-04): "remove "loop" env mode, just keep chip and
driver"; "when sync, also delays are note-based"; of Driver rate, "i see no
difference - we can remove it?".

- **Envelope is Driver or Chip.** The looping console, MMC5 and 5B envelopes
  are gone from the engine and the drivers. `envelope` keeps its id and
  becomes a two-step switch; a stored 2 clamps to 1, Chip, the nearest of the
  two (the same unit, falling once).
- **Driver rate is retired.** The driver ticks once a frame. `driver_rate`
  keeps its place in `RebootControls.h` so no id moves or is reused; the
  engine ignores it and front ends hide it. Arp rate now counts frames, so an
  older session with a higher Driver rate plays its arpeggio slower.
- **Vibrato delay sync time** joins at the end of the controls: with Sync,
  Vibrato delay is Off or 1/64 to 1/1 at the song's tempo, like Glide sync
  time. Its default, Off, plays as Vibrato delay's default of 0 ms.

## 2026-11-18 — 0.5.0: strict hardware blackbox and CPU-bus sound drivers

**Owner direction** (2026-11-18): "research and enhance authenticity, fidelity
and realism of the sound engine. the desired architecture is as follows: use
chip + related analog electronic as a blackbox (implemented as faithfully as
possible) and then having a driver above that will process MIDI played by the
user, trying to implement whatever is played as instructions to the black box -
only instructions that the real unit accepts are possible to be send."

- **Pure CPU-bus blackbox boundary (`Chips/` + `Boards/`).** Removed all
  synthetic backdoors (`SetWaveExtension`, `LoadWave`, `ChannelSettings`,
  `Shadow`, `PeriodFor`, `Start`/`Change`/`Stop`, and driver headers) from
  `Chips/` and `Boards/`. `Handheld` and `Console` expose only `Write(address,
  value)`, `Read(address)`, `FinishBoot()`, `RunTo(cycle)`, and `Render()`.
  Multi-register sequences pass through a cycle-accurate `BusWriteQueue` using
  SM83 timing (`8`/`12` T-cycles) on `Handheld` and 6502 store timing (`4`/`6`
  CPU cycles) on `Console`, with 6502 address decoding (including Sunsoft 5B
  `$C000`/`$E000` register latch addressing).
- **Driver layer (`Driver/`) handles musical play within hardware limits.**
  `HandheldDriver` and `ConsoleDriver` translate MIDI, envelopes, fallback
  routing, and waves strictly into legal CPU bus writes:
  - Handheld CH3 below 32 Hz (`A0`–`B0`) runs a master-cycle `NR32` timer ISR
    writing output levels at 32 steps per cycle against an all-`$FF` Wave RAM
    instead of modifying chip period registers. On `Start()` when a channel is
    already silently parked at `$08` (`sh.active && sh.volume == 0 && volume
    == 0`), the driver skips rewriting `$08` to `NRx2` before trigger so DMG
    zombie increments cannot bump `0 -> 1` across the bus spacing to `NRx4`.
  - Handheld `< 64 Hz` Pulse fallback onto CH3 loads exact 32-nibble Pulse duty
    waves matching the selected duty shape.
  - Handheld Noise retriggers when switching between 15-bit and 7-bit LFSR
    widths mid-note to prevent all-1s lock-up.
  - Console FDS (over ~1747 Hz) and Namco 163 (8-ch over ~3728 Hz) fold
    multiple harmonic cycles into the wavetable (`mult = 1, 2, 4`) so the
    entire piano range up to C8 plays natively on the cartridge chip without
    falling back to APU Triangle.
  - Native volume quantization preserves hardware DAC ranges (`0..32` on FDS
    `$4080`, `0..42` on VRC6 sawtooth `$B000`, `0..3` on GB CH3, `0..1` gate on
    APU Triangle, `0..15` elsewhere).
- **Hardware & analog fidelity fixes.** Added CH3 6-T-cycle trigger delay,
  2-T-cycle DMG Wave RAM retrigger corruption window + `buffer = waveRam_[0]`,
  active Wave RAM lock/CGB byte redirect, CGB-04/DMG `NRx2` zombie mode guarded
  by `channel.on` and `Envelope::halted`, DMG `NR52=0` length preservation,
  `50 us` continuous BLEP-aligned (`StepBuffer::ReadDelta`) DAC-off decay on
  `Handheld::Path::Line`, VRC6 `$B002` `E=0` sawtooth accumulator reset,
  rainwarrior RP2C33 FDS negative-bias modulator rounding + `latchedGain_` + lazy
  `CatchUp()`, MMC5 `$5011` PCM DAC output, and FDS `$4089` master-volume
  2–2R impedance corner shifting (`2 / 3 / 4 / 5 kHz`).
- **A–Z listening review verdict (owner, 2026-11-18).** Rendered five
  RMS-matched sets (48 kHz, 64-frame blocks, `Path = Line`, `A` = shipping
  `0.5.0`) testing: (1) sub-64 Hz CH3 Pulse duty table (`A`) vs `kWaves[0]`
  (`B`); (2) FDS `2x`/`4x` folded wavetables up to `C8` (`A`) vs single-cycle
  ceiling handing off to APU Triangle (`B`); (3) VRC6 native `0..42` sawtooth
  volume resolution (`A`) vs 4-bit 16-step quantization (`B`); (4) FDS
  `$4089 = 0` (`2 kHz` LPF) with RP2C33 negative-bias modulator rounding (`A`)
  vs `$4089 = 3` (`5 kHz` LPF, level-matched `B`) vs naive symmetric modulator
  scaling (`C`); and (5) Color `47 Hz` + `176 Hz` dual-pole Line fit (`A`) vs
  Pocket `25 Hz` + `96 Hz` (`B`) vs DMG `28 Hz` single-pole (`C`). Owner
  direction ("keep the most advanced model") kept `A` across all five sets;
  every retained candidate already matches the hardware measurements and
  specifications implemented in `0.5.0`.

## 2026-11-18 — 0.4.0: one voice, two machines

**Owner direction** (2026-11-18): "remove two layers - keep only one. keep
double mode. keep only handheld and console devices. ... cleanup all
remaining devices, etc - not needed (no backwards compatibility needed).
check why the envelope (adsr) is not respected by device. ensure consistent
output level across devices and tones. keep authenticity of the hardware."

- **The PSG and the micro are removed**, with the SN76489 and beeper cores
  and their tests. The AY core stays as the 5B's. No listening test: the
  owner's scope decision.
- **No backwards compatibility.** Every control is renumbered and the `a_`
  and `b_` ids are gone (`Source/DSP/RebootControls.h`). This is the one
  exception to "never rename or reuse a control id", granted by the owner
  for 0.4.0 because no build has reached users; it does not license another.
- **One layer, Double kept.** The two layers' machines are one set again;
  Double still gives a second set on the right.

## 2026-11-18 — the envelope in milliseconds

**Why the envelope seemed ignored.** Attack, Decay and Release were frames
a volume step (0 to 15). One step at 15 levels made 1 already a quarter of
a second at 60 Hz, a setting of 0 was instant and nothing lay between; the
arpeggio did not restart it, so on Arp presets only the first step had an
attack; and the triangle has no volume, so there the envelope only gates.
**Decision:** times in ms (0 to 5000, a cubic knob), the envelope moved a
fraction of a step each frame and the chip written the whole step reached,
once a frame (the chip still sees only what it accepts); each Arp step
restarts it. Tagged **ours** (the playing layer). Measured, not by ear:
`Reboot.Engine`'s envelope checks hold the times to a frame.

## 2026-11-18 — the level trims

**Decision:** a trim after the machine brings every part and shape of every
machine, revision, cartridge and path to the loudness of a 50 % square at
`Engine::kReferenceRms`, by ITU-R BS.1770's K-weighted mean square over C3,
C4 and C5 (`Tools/RebootLevels.cpp`, its protocol at its head;
`Reboot.Levels` holds every one to 0.05 dB). Before it the parts ranged from
5 dB under to 4 dB over. Tagged **ours**: the chips and boards are not
changed, only how loud each part arrives.

Not decided by ear: whether K-weighted loudness or plain RMS matches parts
better to a listener (they differ most for the bright 163 waves and the
noise). If it is questioned, the A–Z test is K-weighted (A, shipping)
against RMS (B), the same phrase on every part, level-matched by the measure
under test. Until then K-weighting stands as the standard loudness measure.

## 2026-11-18 — a machine starts at rest

`Reboot.ParameterMatrix` found a DC offset of 0.098 (limit 0.05) with eight
consoles at Bias 64 on Pin: every reset stepped each console from nothing to
its rest level (the triangle's held first step and the DMC at Bias, up to
0.7 of full scale at Bias 127), a thump through the 5 Hz Pin blocker.
**Decision:** a reset machine's output stages start settled on its rest
level (`Console::Reset`), so a reset is silent; a Bias moved while playing
still steps as the $4011 write does. Tagged **ours**: a machine chosen is
heard as one that has stood switched on. The limit was not changed.
`Reboot.Boards` checks a machine at rest gives no output on either path at
Bias 0 and 127.
