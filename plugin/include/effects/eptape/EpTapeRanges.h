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

// Three echo modes (the tape topology):
//   0 Echo -- the classic single-echo tape delay: the record stage writes the
//     tape rings, the read head returns them through the tone bank, and the
//     SUSTAIN control sets the feedback (self-oscillation near 5).
//   1 Off  -- the delay is out of the circuit: the preamp + tape-colour stage
//     only (the record write is gated off; the rings drain).
//   2 SoundOnSound -- the looping tape-recorder topology: the wet return is
//     additionally written into a second, longer loop buffer (~20 s) whose
//     read passes attenuate ~1 dB per loop; the SUSTAIN control is NOT
//     operative in this mode (the loop runs at its ring gain).
static constexpr int kEpNumModes = 3;
inline const char* epModeName(int index)
{
    static const char* names[kEpNumModes] = { "Echo", "Off", "SoundOnSound" };
    return names[index < 0 ? 0 : (index >= kEpNumModes ? kEpNumModes - 1 : index)];
}
inline bool epModeIsOff(int index) { return index == 1; }
inline bool epModeIsSoundOnSound(int index) { return index == 2; }

// Factory default mode: Echo (slot 0). The slot INT is the save contract and
// never moves; this is the fresh-insert default every default-seeding surface
// reads.
static constexpr int kEpModeDefault = 0;

// Two preamp characters (the record-stage colour):
//   0 Early -- the brighter front end: ~2.2 kHz pre-emphasis into an
//              asymmetric soft-clip stage.
//   1 Late  -- the darker, softer stage: gentler symmetric saturation with a
//              warmer low-mid bend.
// The ints are the save contract (append-only); the names are display-only.
static constexpr int kEpNumPreampTypes = 2;
inline const char* epPreampTypeName(int index)
{
    static const char* names[kEpNumPreampTypes] = { "Early", "Late" };
    return names[index < 0 ? 0 : (index >= kEpNumPreampTypes ? kEpNumPreampTypes - 1 : index)];
}

// Factory default preamp character: Early (slot 0).
static constexpr int kEpPreampTypeDefault = 0;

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
static_assert(kEpNumModes == 3, "mode axis moved");
static_assert(kEpModeDefault == 0, "factory mode moved");
static_assert(kEpNumPreampTypes == 2, "preamp axis moved");
static_assert(kEpPreampTypeDefault == 0, "factory preamp moved");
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