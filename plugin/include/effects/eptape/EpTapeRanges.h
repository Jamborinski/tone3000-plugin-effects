// EpTapeRanges.h — the 'EP Tape' stereo tape-echo's shared parameter law
// table. Framework-free (no JUCE, no engine includes) so the engine, the
// wrapper, the processor state and the UI knob readouts all read ONE spelling
// of every face->unit law. Precedent: ampspring/AmpSpringRanges.h.
//
// Face convention: every continuous control is stored and moved as a
// normalised 0..1 face; the engine maps faces to real units here and the UI
// readouts invert the same laws for display. The discrete choices are
// plain int indices into the name tables below — the ints are the
// save-compat contract and are never renumbered (append-only).
//
// Anti-drift: the static_asserts at the bottom pin the table endpoints to
// fixed literals, so a law that drifts from the DSP fails the build instead
// of silently mis-displaying.

#pragma once

#include <cmath>

namespace eptape
{

// ---------------------------------------------------------------------------
// Face -> unit law kinds (same vocabulary as the stress-8 / AmpSpring tables).
// ---------------------------------------------------------------------------
enum class EpMapKind
{
    Percent,   // display = face * 100 %
    Linear,    // display = lo + face * (hi - lo)
    Log,       // display = lo * (hi / lo) ^ face (logarithmic skew)
    Detent,    // display = round(face * positions) over `positions` steps
};

// Plain aggregate (no default member initializers, engine POD style -- the
// ASParamRange precedent): every kEp* row below initializes all five fields
// explicitly, so defaults would be documentation only.
struct EpParamRange {
  EpMapKind kind;             // how face -> real units maps
  double lo;                  // real-unit endpoint at face 0
  double hi;                  // real-unit endpoint at face 1
  int detents;                // Detent: steps above position 0 (unused: 0)
  bool faceInverted;          // engine reads the 1 - face (unused: false)
};

// ---------------------------------------------------------------------------
// Continuous-control laws. Order here is documentation only; the fields are
// addressed by name.
// ---------------------------------------------------------------------------
inline constexpr EpParamRange kEpDelay     { EpMapKind::Linear, 10.0, 1500.0, 0, false };   // face -> echo delay ms (10..1500; the RackDelay time-span precedent)
inline constexpr EpParamRange kEpSustain   { EpMapKind::Linear, 0.0, 10.0, 0, false };      // face -> sustain 0..10 (the feedback control; self-oscillation lands near 5)
inline constexpr EpParamRange kEpRecord    { EpMapKind::Linear, 0.0, 1.0, 0, false };       // face -> record level (1 = unity record gain; the capture write into the tape rings)
inline constexpr EpParamRange kEpVolume    { EpMapKind::Linear, 0.0, 1.0, 0, false };       // face -> echo volume (the wet-return scalar; <= 0.001 = dry-only)
inline constexpr EpParamRange kEpBass      { EpMapKind::Linear, -15.0, 15.0, 0, false };    // face -> echo tone bass shelf dB (-15..+15; the centre face IS 0 dB)
inline constexpr EpParamRange kEpTreble    { EpMapKind::Linear, -15.0, 15.0, 0, false };    // face -> echo tone treble shelf dB (-15..+15; the centre face IS 0 dB)
inline constexpr EpParamRange kEpVarispeed { EpMapKind::Linear, 3.0, 15.0, 0, false };      // face -> tape speed in IPS (3..15; the factory 6.2 IPS sits at face 0.2667)
inline constexpr EpParamRange kEpNoise     { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> noise/hum bed level %
inline constexpr EpParamRange kEpDucking   { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> ducking depth % (the dry-input detector pulls the wet down under a hot input)
inline constexpr EpParamRange kEpAge       { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> tape age % (100 = freshly aligned: clean, no jitter; 0 = worn: dark + wobbly)
inline constexpr EpParamRange kEpIn        { EpMapKind::Linear, -48.0, 48.0, 0, false };    // face -> input trim dB (-48..+48; the centre face IS 0 dB)
inline constexpr EpParamRange kEpOut       { EpMapKind::Linear, -48.0, 48.0, 0, false };    // face -> output trim dB (-48..+48; the centre face IS 0 dB)
inline constexpr EpParamRange kEpMix       { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> engine wet/dry mix % (the block-level Mix is separate surrounding machinery)
inline constexpr EpParamRange kEpMid       { EpMapKind::Linear, -12.0, 12.0, 0, false };    // face -> echo tone mid bell dB (-12..+12; the centre face IS 0 dB = flat/transparent)
inline constexpr EpParamRange kEpWow       { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> wow depth scale % (100 = the full wear wobble law; 0 = a steady transport)
inline constexpr EpParamRange kEpFlutter   { EpMapKind::Percent, 0.0, 100.0, 0, false };    // face -> read-path flutter modulation depth % (0 = off / pure regular read)

// Factory default faces (the quiet/unity-ish operating point): the delay
// mid-scale, gentle 30 % feedback, unity record at -3 dB, full echo volume, tone
// centred, the 6.2 IPS factory tape speed, silent bed, no ducking, freshly
// aligned tape, trims centred, half wet. The engine's wet-path calibration
// trim is set at this operating point so a quiet sine renders at unity RMS
// through the wet leg (the loudness regression test pins it).
inline constexpr double kEpDelayDefaultFace = 260.0 / 1490.0;  // 270 ms (the RackDelay time default face -- the house delay precedent)
inline constexpr double kEpSustainDefaultFace = 0.30;          // 30 % feedback at the factory (engine 3.0 units -- gentle repeats below the ~5 self-oscillation point)
inline constexpr double kEpRecordDefaultFace = 0.707;          // -3 dB record (the spec's unity-reference point)
inline constexpr double kEpVolumeDefaultFace = 1.0;            // full echo volume
inline constexpr double kEpBassDefaultFace = 0.5;              // 0 dB (centre)
inline constexpr double kEpTrebleDefaultFace = 0.5;            // 0 dB (centre)
inline constexpr double kEpVarispeedDefaultFace = 0.26666666666666666; // 6.2 IPS ((6.2 - 3) / 12)
inline constexpr double kEpNoiseDefaultFace = 0.0;             // silent bed
inline constexpr double kEpDuckingDefaultFace = 0.0;           // off
inline constexpr double kEpAgeDefaultFace = 1.0;               // 100 % = cleanest (the spec's factory position)
inline constexpr double kEpInDefaultFace = 0.5;                // 0 dB (centre)
inline constexpr double kEpOutDefaultFace = 0.5;               // 0 dB (centre)
inline constexpr double kEpMixDefaultFace = 0.5;               // 50 %
inline constexpr double kEpMidDefaultFace = 0.5;               // 0 dB (centre = flat; the bell is transparent here)
inline constexpr double kEpWowDefaultFace = 1.0;               // 100 % -- the full wear wobble law (factory character unchanged)
inline constexpr double kEpFlutterDefaultFace = 0.25;          // 25 % -- a subtle factory shimmer

// Unit-law evaluators (clamped face -> real units). The engine and the UI
// readouts both go through these -- ONE spelling per concept.
inline double epClamp01(double face)
{
    return face < 0.0 ? 0.0 : (face > 1.0 ? 1.0 : face);
}

inline double epDelayMs(double face)
{
    const double t = epClamp01(face);
    return kEpDelay.lo + t * (kEpDelay.hi - kEpDelay.lo);
}
inline double epDelayFaceFromMs(double ms)
{
    if (!(ms > kEpDelay.lo)) return 0.0;
    const double f = (ms - kEpDelay.lo) / (kEpDelay.hi - kEpDelay.lo);
    return f > 1.0 ? 1.0 : f;
}
inline double epSustain(double face)
{
    const double t = epClamp01(face);
    return kEpSustain.lo + t * (kEpSustain.hi - kEpSustain.lo);
}
inline double epRecordLevel(double face)
{
    const double t = epClamp01(face);
    return kEpRecord.lo + t * (kEpRecord.hi - kEpRecord.lo);
}
inline double epEchoVolume(double face)
{
    const double t = epClamp01(face);
    return kEpVolume.lo + t * (kEpVolume.hi - kEpVolume.lo);
}
inline double epBassDb(double face)
{
    const double t = epClamp01(face);
    return kEpBass.lo + t * (kEpBass.hi - kEpBass.lo);
}
inline double epTrebleDb(double face)
{
    const double t = epClamp01(face);
    return kEpTreble.lo + t * (kEpTreble.hi - kEpTreble.lo);
}
inline double epVarispeedIps(double face)
{
    const double t = epClamp01(face);
    return kEpVarispeed.lo + t * (kEpVarispeed.hi - kEpVarispeed.lo);
}
inline double epNoisePercent(double face)
{
    const double t = epClamp01(face);
    return kEpNoise.lo + t * (kEpNoise.hi - kEpNoise.lo);
}
inline double epDuckingPercent(double face)
{
    const double t = epClamp01(face);
    return kEpDucking.lo + t * (kEpDucking.hi - kEpDucking.lo);
}
inline double epAgePercent(double face)
{
    const double t = epClamp01(face);
    return kEpAge.lo + t * (kEpAge.hi - kEpAge.lo);
}
inline double epInDb(double face)
{
    const double t = epClamp01(face);
    return kEpIn.lo + t * (kEpIn.hi - kEpIn.lo);
}
inline double epOutDb(double face)
{
    const double t = epClamp01(face);
    return kEpOut.lo + t * (kEpOut.hi - kEpOut.lo);
}
inline double epMixPercent(double face)
{
    const double t = epClamp01(face);
    return kEpMix.lo + t * (kEpMix.hi - kEpMix.lo);
}
inline double epMidDb(double face)
{
    const double t = epClamp01(face);
    return kEpMid.lo + t * (kEpMid.hi - kEpMid.lo);
}
inline double epWowPercent(double face)
{
    const double t = epClamp01(face);
    return kEpWow.lo + t * (kEpWow.hi - kEpWow.lo);
}
inline double epFlutterPercent(double face)
{
    const double t = epClamp01(face);
    return kEpFlutter.lo + t * (kEpFlutter.hi - kEpFlutter.lo);
}

// ---------------------------------------------------------------------------
// Discrete choice axes. The ints are the save contract (append-only).
// ---------------------------------------------------------------------------

// Ten echo modes: the three original tape TOPOLOGIES (0-2) + seven appended
// CHARACTER voicings (3-9). The topologies:
//   0 Echo -- the classic single-echo tape delay: the record stage writes the
//     tape rings, the read head returns them through the tone bank, and the
//     SUSTAIN control sets the feedback (self-oscillation near 5).
//   1 Off  -- the delay is out of the circuit: the preamp + tape-colour stage
//     only (the record write is gated off; the rings drain).
//   2 SoundOnSound -- the looping tape-recorder topology: the wet return is
//     additionally written into a second, longer loop buffer (~20 s) whose
//     read passes attenuate ~1 dB per loop; the SUSTAIN control is NOT
//     operative in this mode (the loop runs at its ring gain).
// The character voicings (append-only; ALL Echo topology -- the engine layers
// each one's kEpModeVoicings row over the EXISTING mechanisms only: tone
// bank, wear-wobble, noise bed, feedback law, wet trim -- no new DSP blocks):
//   3 Studio  -- clean / modern / wideband.
//   4 Vintage -- darker, more wear character, Early-preamp-leaning norms.
//   5 Worn    -- damaged tape: more jitter / dropouts / hiss.
//   6 Slap    -- tight / bright / short-throw voicing norms.
//   7 Dub     -- deep, dark, max-feedback washes.
//   8 Cosmic  -- ambient cosmic-echo: heavy wow/flutter, lifted noise bed,
//                long dreaming tails.
//   9 Punch   -- mid-forward, snappy, tight-decay aggression: the
//                in-your-face modern-rock character (a lifted mid bell,
//                a fresh tight transport, repeats that decay dark and
//                short instead of ringing).
// The ints are the save contract (append-only; 0-2 never move) and the names
// are display-only.
static constexpr int kEpNumModes = 10;
inline const char* epModeName(int index)
{
    static const char* names[kEpNumModes] = {
        "Echo", "Off", "SoundOnSound",
        "Studio", "Vintage", "Worn", "Slap", "Dub", "Cosmic", "Punch"};
    return names[index < 0 ? 0 : (index >= kEpNumModes ? kEpNumModes - 1 : index)];
}
inline bool epModeIsOff(int index) { return index == 1; }
inline bool epModeIsSoundOnSound(int index) { return index == 2; }
// The appended character voicings (all Echo topology): the engine applies
// their kEpModeVoicings rows; the transport re-init law fires only on a
// TOPOLOGY change (see EpTapeDSP.cpp's mode-change law), never between two
// character modes.
inline bool epModeIsCharacter(int index) { return index >= 3; }

// Factory default mode: Echo (slot 0). The slot INT is the save contract and
// never moves; this is the fresh-insert default every default-seeding surface
// reads.
static constexpr int kEpModeDefault = 0;

// Nine preamp characters (the record-stage colour; append-only):
//   0 Early -- the brighter front end: ~2.2 kHz pre-emphasis into an
//              asymmetric soft-clip stage.
//   1 Late  -- the darker, softer stage: gentler symmetric saturation with a
//              warmer low-mid bend.
//   2 FET   -- tight lows, fast aggressive clip, mid crunch.
//   3 Tube  -- soft saturation, gentle compression, rolled-off top.
//   4 Clean -- transparent, high headroom.
//   5 Grit  -- hard-edged dirty.
//   6 Modern -- hi-fi wideband, subtle glue.
//   7 Fat   -- thick low-mid weight (saturation density; the BASS knob owns
//              the literal low end).
//   8 Air   -- extended shimmering top: an air-band presence shelf.
// The ints are the save contract (append-only; 0-1 never move); the names
// are display-only. The calibration points live in kEpPreampVoicings below.
static constexpr int kEpNumPreampTypes = 9;
inline const char* epPreampTypeName(int index)
{
    static const char* names[kEpNumPreampTypes] = {
        "Early", "Late", "FET", "Tube", "Clean", "Grit", "Modern", "Fat", "Air"};
    return names[index < 0 ? 0 : (index >= kEpNumPreampTypes ? kEpNumPreampTypes - 1 : index)];
}

// Factory default preamp character: Early (slot 0).
static constexpr int kEpPreampTypeDefault = 0;

// ---------------------------------------------------------------------------
// The character voicing tables (the modes wave).
//
// A mode voicing is a set of OFFSETS over the EXISTING mechanisms only (the
// tone bank, the wear-wobble, the noise bed, the feedback law, the wet trim)
// -- no new DSP blocks. The engine applies the rows unconditionally; rows
// 0-2 are the all-identity entries, so the legacy modes render bit-
// identically to the pre-wave engine (+0.0 / *1.0 / +0.0-Db are exact no-ops
// in IEEE 754). trimDb is the level-match calibration: measured so switching
// modes at identical faces moves the steady-state RMS < 0.5 dB (the house
// level-match law, pinned by eptape_tests.cpp's ModeSwitchLevelMatched). The
// 2026-12 modes-wave calibration measured each row's quiet-sine deviation
// from Echo at the factory faces (feedback 0) and baked the compensating
// trim in (residual spread ~0.27 dB, dominated by the bit-identical legacy
// Off/SOS rows' own +0.26/+0.22 dB calibration offsets).
// ---------------------------------------------------------------------------
struct EpModeVoicing {
  double bassOffDb;      // added to the bass-shelf knob law
  double midOffDb;       // added to the mid-bell knob law
  double trebleOffDb;    // added to the treble-shelf knob law
  double ageBias;        // added to the age fraction (negative = more worn:
                         //   more wobble, darker head-gap, more jitter)
  double wowScale;       // multiplier on the wear-wobble wow depth
  double flutScale;      // multiplier on BOTH flutter layers (wear + knob)
  double noiseFloor;     // added to the noise-bed fraction (0 = knob-only)
  double loopGainScale;  // multiplier on the feedback loop gain
  double trimDb;         // the wet-path level-match trim
  double loopLpHz;       // per-mode in-loop one-pole HF loss corner (Hz);
                         //   0 = off (bit-identical). The high-loop-gain
                         //   character modes (Dub/Cosmic) carry a corner that
                         //   darkens every lap (deep/dark repeats instead of
                         //   a whiny standing line) AND pulls the in-loop
                         //   bandpass-family loop gain below unity through the
                         //   whole 30-50 % Feedback range (the 2026-12
                         //   oscillation-audit retune: Dub oscillated AT the
                         //   factory 30 % -- measured +17.6 dB / 12 s).
};

// The record-stage character calibration (the TapePreamp design points): the
// Early/Late rows are bit-identical to the pre-wave design points (the
// 2026-12 calibration makeups 0.9232 / 1.0); the appended rows are calibrated
// character points over the SAME mechanisms (the pre-emphasis shelf corner,
// the soft-clip threshold, the pre-emph amount, the level makeup) -- the odd
// clip law itself never changes (the bounded-feedback contract and the
// Early/Late rendering are untouched).
struct EpPreampVoicing {
  double preLpHz;     // the pre-emphasis shelf corner (the lifted band starts here)
  double clipThresh;  // the soft-clip threshold (lower = earlier, harder compression)
  double preEmph;     // the pre-emphasis lift amount (0 = flat front end)
  double makeup;      // the character level trim (unity small-signal slope law)
};

static constexpr EpModeVoicing kEpModeVoicings[kEpNumModes] = {
    // 0 Echo / 1 Off / 2 SoundOnSound: the identity rows (bit-identical).
    {0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0, 0.0, 0.0},
    {0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0, 0.0, 0.0},
    {0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0, 0.0, 0.0},
    // 3 Studio: clean / modern / wideband -- a touch of top, calmer flutter,
    //   no added wear (the fresh-transport character).
    {0.0, 0.0, 1.0, 0.15, 0.7, 0.7, 0.0, 1.0, -0.01, 0.0},
    // 4 Vintage: darker, more wear, Early-preamp-leaning norms.
    {2.0, 0.0, -2.5, -0.20, 1.3, 1.2, 0.02, 1.0, 0.07, 0.0},
    // 5 Worn: damaged tape -- heavy jitter, dark head-gap, lifted hiss.
    {1.0, -0.5, -3.5, -0.45, 1.8, 1.6, 0.10, 1.0, 1.40, 0.0},
    // 6 Slap: tight / bright / short-throw -- fresh, forward, minimal wobble.
    {-1.0, 1.5, 3.0, 0.30, 0.3, 0.3, 0.0, 1.0, -1.52, 0.0},
    // 7 Dub: deep, dark, max-feedback washes. The 2026-12 oscillation-audit
    //   retune: loopGainScale 2.2 -> 1.15 + the 500 Hz in-loop loss. The old
    //   row self-oscillated AT the factory 30 % feedback (measured +17.6 dB
    //   over 12 s, a -26 dB standing line at 981 Hz): the (sus/5)^2 law x 2.2
    //   x the tanh's 1.5 small-signal slope = 1.19 effective loop gain > 1.
    //   The measured retune keeps the dark heavy-repeat character (the in-loop
    //   loss darkens every lap; bass +3 / treble -4.5 unchanged) with the
    //   oscillation onset moved up from the factory 30 % to the 50 % house
    //   edge -- the face where the legacy Echo resonance law starts to build
    //   (verified 2026-12-20: +24.3 dB/12 s pre-retune vs +0.43 dB post, no
    //   standing line; quiet to 48 %).
    {3.0, -1.5, -4.5, -0.10, 1.2, 1.0, 0.03, 1.15, 1.55, 500.0},
    // 8 Cosmic: ambient cosmic-echo -- heavy wow/flutter, lifted noise bed,
    //   long dreaming tails. Same audit: loopGainScale 1.5 -> 1.05 + the
    //   650 Hz in-loop loss (the old row's onset sat at ~40 % -- verified
    //   2026-12-20: +9.7 dB/10 s at the 40 % face, a -16 dB standing line at
    //   823 Hz; the retuned row is quiet through 45 % with its tail on the
    //   noise floor, the operator's "cosmic also oscillates pretty easily"
    //   complaint measured away).
    {1.5, 0.0, -1.5, -0.35, 2.5, 2.2, 0.15, 1.05, 0.64, 650.0},
    // 9 Punch: mid-forward, snappy, tight-decay aggression. A +2.5 dB lift
    //   on the 1 kHz mid bell with the treble centred (mid-forward, NOT
    //   top-forward like Slap), a fresh tight transport (the age bias +
    //   the 0.4 wow/flutter scales), a slightly tightened loop (x0.95) and
    //   the 1500 Hz in-loop loss: every lap loses its top, so the repeats
    //   decay dark and short instead of ringing. trimDb carries the
    //   quiet-sine deviation into the < 0.5 dB mode level-match gate.
    {0.0, 2.5, 0.0, 0.25, 0.4, 0.4, 0.0, 0.95, -2.50, 1500.0},
};

static constexpr EpPreampVoicing kEpPreampVoicings[kEpNumPreampTypes] = {
    // 0 Early / 1 Late: bit-identical to the pre-wave design points.
    {2200.0, 1.1, 0.5, 0.9232},
    {2200.0, 1.8, 0.0, 1.0},
    // 2 FET: the mid crunch -- the lift corner drops to 1.6 kHz and the knee
    //   goes fast and low (0.7). The makeup carries the measured +0.99 dB
    //   quiet-sine deviation (the low corner makes the pre-emph lift active
    //   at the 1 kHz calibration point) -- the 2026-12 levels pass.
    {1600.0, 0.7, 0.45, 0.8920},
    // 3 Tube: the soft stage -- a high, gentle knee (2.4), no lift (the
    //   rolled-off top).
    {2200.0, 2.4, 0.0, 1.0},
    // 4 Clean: transparent, high headroom (the knee barely engages).
    {2200.0, 4.0, 0.0, 1.0},
    // 5 Grit: hard-edged dirty -- the lowest knee (0.45) + the brightest
    //   lift corner (+0.48 dB measured deviation, makeup-carried).
    {2600.0, 0.45, 0.55, 0.9463},
    // 6 Modern: hi-fi wideband, subtle glue -- a light knee + a touch of
    //   lift (+0.26 dB measured deviation, makeup-carried).
    {2200.0, 1.6, 0.2, 0.9710},
    // 7 Fat: transformer weight -- saturation density (the 0.9 knee); the
    //   bass knob owns the literal low end (+0.17 dB measured deviation,
    //   makeup-carried).
    {2200.0, 0.9, 0.15, 0.9808},
    // 8 Air: the air band -- the lift corner rises to 6.5 kHz so ONLY the
    //   shimmering top gets the presence shelf (+0.06 dB measured deviation,
    //   makeup-carried).
    {6500.0, 1.6, 0.5, 0.9930},
};

inline const EpModeVoicing& epModeVoicing(int index)
{
    return kEpModeVoicings[index < 0 ? 0
                                     : (index >= kEpNumModes ? kEpNumModes - 1 : index)];
}
inline const EpPreampVoicing& epPreampVoicing(int index)
{
    return kEpPreampVoicings[index < 0 ? 0
                                       : (index >= kEpNumPreampTypes ? kEpNumPreampTypes - 1
                                                                      : index)];
}

constexpr bool epModeVoicingIsIdentity(const EpModeVoicing& v)
{
    return v.bassOffDb == 0.0 && v.midOffDb == 0.0 && v.trebleOffDb == 0.0
        && v.ageBias == 0.0 && v.wowScale == 1.0 && v.flutScale == 1.0
        && v.noiseFloor == 0.0 && v.loopGainScale == 1.0 && v.trimDb == 0.0
        && v.loopLpHz == 0.0;
}

// ---------------------------------------------------------------------------
// Playback heads (the TapeEcho house precedent): H1 reads the base delay
// law (kEpDelay, 10..1500 ms); H2/H3 are fixed MULTIPLIERS on that same
// base (1.9x / 2.75x). The heads are pure 0/1 routing toggles (no per-head
// gain/EQ/pan): the active heads' reads sum and are NORMALIZED by the
// active-head count (the head-count loop-gain law -- the sum feeds the
// SHARED feedback path, so an unweighted sum scaled the per-lap loop gain
// ~N x and the multi-head configs self-oscillated at the factory 30 %
// feedback; the divide keeps the loop gain calibrated at any head count
// and is exactly 1.0 with one head, so the H1-alone factory rendering is
// untouched). The wear-wobble modulation
// carries a per-head phase offset (0 / 1/3 / 2/3 of the wow cycle) so the
// heads ENSEMBLE instead of triple-copying one wobble; there is NO per-head
// detune (the phase offsets are the decorrelation -- the simpler law).
// ---------------------------------------------------------------------------
inline constexpr double kEpHeadMult[3] = {1.0, 1.9, 2.75};
inline constexpr double kEpHeadWowPhaseOff[3] = {0.0, 1.0 / 3.0, 2.0 / 3.0};
// Factory head routing: H1 on, H2/H3 off (the TapeEcho default law) -- the
// defaults keep every pre-heads rendering bit-identical.
inline constexpr double kEpHead1Default = 1.0;
inline constexpr double kEpHead2Default = 0.0;
inline constexpr double kEpHead3Default = 0.0;

// ---------------------------------------------------------------------------
// Engine calibration constants shared by the law table (documented here so
// the UI/test waves can read the same spellings).
// ---------------------------------------------------------------------------

// The factory tape speed (IPS) the varispeed law centres on.
constexpr double kEpVarispeedFactoryIps = 6.2;
// The reference speed the read-rate offset is measured against: the engine
// reads the tape line at (ips / ref - 1) x 3 % longer/shorter than the knob's
// nominal delay, so the 6.2 IPS factory setting is the bit-neutral point.
constexpr double kEpVarispeedRefIps = 6.2;
// The sound-on-sound loop buffer length (seconds).
constexpr double kEpSosLoopSeconds = 20.0;
// The sound-on-sound per-loop-pass attenuation (dB).
constexpr double kEpSosLoopLossDb = -1.0;
// The loop-capture preamp stage (dB): every capture write into the tape rings
// passes through this fixed stage.
constexpr double kEpPreampStageDb = -5.0;
// The tape-transport phase-counter wrap length (samples at the reference
// rate; the engine scales it with the sample rate).
constexpr double kEpPhaseCapSamples = 10000.0;
// The tone-bank mid bell: the centre/Q of the peaking filter. 1 kHz is the
// house tone-bank calibration point (the preamp level makeup is matched
// there) and sits between the 100 Hz bass shelf and the 3.3 kHz treble
// shelf; Q = 1.0 is the mid-width musical bell (the tape-tone precedent).
constexpr double kEpMidBellHz = 1000.0;
constexpr double kEpMidBellQ = 1.0;
// The FLUTTER modulation layer (the fast irregular read-path shimmer):
// an 8 Hz sine mixed with lowpassed LCG noise (the tape-transport idiom the
// wear wobble uses), scaled by the knob over the read length. The 100 %
// depth is 0.1 % of the delay -- twice the wear flutter's full-wear depth,
// so the 25 % factory face is a subtle shimmer; the noise LP corner keeps
// the irregular part inside the flutter band.
constexpr double kEpFlutterKnobHz = 8.0;
constexpr double kEpFlutterKnobDepth = 0.001;
constexpr double kEpFlutterNoiseHz = 30.0;
constexpr double kEpFlutterSineMix = 0.75;

// ---------------------------------------------------------------------------
// Anti-drift pins: the table endpoints ARE the parameter bounds.
// ---------------------------------------------------------------------------
static_assert(kEpDelay.lo == 10.0 && kEpDelay.hi == 1500.0, "delay law moved");
static_assert(kEpSustain.lo == 0.0 && kEpSustain.hi == 10.0, "sustain law moved");
static_assert(kEpRecord.lo == 0.0 && kEpRecord.hi == 1.0, "record law moved");
static_assert(kEpVolume.lo == 0.0 && kEpVolume.hi == 1.0, "volume law moved");
static_assert(kEpBass.lo == -15.0 && kEpBass.hi == 15.0, "bass law moved");
static_assert(kEpTreble.lo == -15.0 && kEpTreble.hi == 15.0, "treble law moved");
static_assert(kEpVarispeed.lo == 3.0 && kEpVarispeed.hi == 15.0, "varispeed law moved");
static_assert(kEpNoise.lo == 0.0 && kEpNoise.hi == 100.0, "noise law moved");
static_assert(kEpDucking.lo == 0.0 && kEpDucking.hi == 100.0, "ducking law moved");
static_assert(kEpAge.lo == 0.0 && kEpAge.hi == 100.0, "age law moved");
static_assert(kEpIn.lo == -48.0 && kEpIn.hi == 48.0, "In law moved (bipolar house convention)");
static_assert(kEpOut.lo == -48.0 && kEpOut.hi == 48.0, "Out law moved (bipolar house convention)");
static_assert(kEpMix.lo == 0.0 && kEpMix.hi == 100.0, "mix law moved");
static_assert(kEpMid.lo == -12.0 && kEpMid.hi == 12.0, "mid law moved");
static_assert(kEpWow.lo == 0.0 && kEpWow.hi == 100.0, "wow law moved");
static_assert(kEpFlutter.lo == 0.0 && kEpFlutter.hi == 100.0, "flutter law moved");
static_assert(kEpNumModes == 10, "mode axis moved");
static_assert(kEpModeDefault == 0, "factory mode moved");
static_assert(kEpNumPreampTypes == 9, "preamp axis moved");
static_assert(kEpPreampTypeDefault == 0, "factory preamp moved");
// The append-only law: the three legacy mode rows stay the all-identity
// voicing (modes 0-2 render bit-identically to the pre-wave engine), and the
// two legacy preamp rows stay the pre-wave design points bit-exact.
static_assert(epModeVoicingIsIdentity(kEpModeVoicings[0])
                  && epModeVoicingIsIdentity(kEpModeVoicings[1])
                  && epModeVoicingIsIdentity(kEpModeVoicings[2]),
              "legacy mode voicing moved");
static_assert(kEpPreampVoicings[0].preLpHz == 2200.0 && kEpPreampVoicings[0].clipThresh == 1.1
                  && kEpPreampVoicings[0].preEmph == 0.5 && kEpPreampVoicings[0].makeup == 0.9232
              && kEpPreampVoicings[1].preLpHz == 2200.0 && kEpPreampVoicings[1].clipThresh == 1.8
                  && kEpPreampVoicings[1].preEmph == 0.0 && kEpPreampVoicings[1].makeup == 1.0,
              "legacy preamp voicing moved");
static_assert(kEpDelayDefaultFace == 260.0 / 1490.0 && kEpSustainDefaultFace == 0.30
                  && kEpRecordDefaultFace == 0.707 && kEpVolumeDefaultFace == 1.0
                  && kEpBassDefaultFace == 0.5 && kEpTrebleDefaultFace == 0.5
                  && kEpVarispeedDefaultFace == 0.26666666666666666
                  && kEpNoiseDefaultFace == 0.0 && kEpDuckingDefaultFace == 0.0
                  && kEpAgeDefaultFace == 1.0 && kEpInDefaultFace == 0.5
                  && kEpOutDefaultFace == 0.5 && kEpMixDefaultFace == 0.5
                  && kEpMidDefaultFace == 0.5 && kEpWowDefaultFace == 1.0
                  && kEpFlutterDefaultFace == 0.25,
              "factory default faces moved");
static_assert(kEpVarispeedFactoryIps == 6.2 && kEpVarispeedRefIps == 6.2,
              "varispeed reference moved");
static_assert(kEpSosLoopSeconds == 20.0 && kEpSosLoopLossDb == -1.0,
              "sound-on-sound loop laws moved");
static_assert(kEpPreampStageDb == -5.0, "loop-capture preamp stage moved");
static_assert(kEpHeadMult[0] == 1.0 && kEpHeadMult[1] == 1.9 && kEpHeadMult[2] == 2.75,
              "head multiplier law moved");
static_assert(kEpHead1Default == 1.0 && kEpHead2Default == 0.0 &&
                  kEpHead3Default == 0.0,
              "factory head routing moved");

}  // namespace eptape