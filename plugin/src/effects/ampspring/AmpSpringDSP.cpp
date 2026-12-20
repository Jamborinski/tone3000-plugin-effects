// AmpSpringDSP.cpp — the Amp Spring stereo spring-reverb engine.
//
// Every comment here describes FUNCTION only (house de-brand rule: no
// vendor/product/circuit provenance anywhere in shipped code). The signal
// flow, control laws and threading contract are documented on the class in
// AmpSpringDSP.h; this file is the per-sample implementation.
//
// Real-time contract: process() allocates nothing and takes no locks — every
// buffer (the tank loop lines, the pre-delay lines) is armed in prepare(),
// and every filter is a fixed-order streaming form. setParams() runs on the
// message thread and is the only place coefficients are redesigned.

#include "AmpSpringDSP.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

double dbToLinear(double db) { return std::pow(10.0, db / 20.0); }

double linearToDb(double lin) {
  return 20.0 * std::log10(lin > 1e-12 ? lin : 1e-12);
}

// The meter floor (-60 dBFS) — the house meter domain.
constexpr double kMeterFloorDb = -60.0;

// Loop stability: the recirculating loop gain (self + inter-channel spill)
// times the full tank-cascade peak must stay at or below this ceiling at
// EVERY frequency, so no knob extreme can drive a limit cycle. (The spill
// scale itself is AmpSpringDSP::kSpillScale.)
constexpr double kLoopStabilityCeil = 0.97;

// Low-band recirculation damping (the multi-pitch fix): the tank's low band
// used to ride through the loop damping bank OPEN, so every LF loop mode
// (the ~47..176 Hz region, per model) recirculated at the full loop gain.
// Measured consequence: the tail carried near-pure sustained LF tones
// (autocorrelation 0.85..0.98 at the mode period; the tank spectrum measured
// tonal to -106..-149 dB spectral flatness) in a closely-spaced cluster that
// beat and rectified (the 2f shimmer) -- the "multi-pitch / octave /
// harmonizer" artifact, on every model (the low band is shared machinery).
// The per-pass loss below shortens the LF modes' ring and pulls the cluster
// down while the mid/high spring ring (the boing) is untouched -- it keeps
// its own per-model damping amounts. The LF beat pair rides in the same band
// and stays audible (the LfPairRings bar measures the 71-vs-150 Hz ratio,
// which the flat per-pass loss preserves).
constexpr double kLoopLfDamp = 0.85;
// The house wash-bed feed level (the washInGain_ member default); the
// per-model rows scale it through row.bedDrive (round 6).
constexpr double kWashInBase = 0.5;

// Attack-shaped LF loop damping (the round-3 attack fix). The wet output is
// the tank read only -- the strike reaches the ear one loop delay (~16 ms) in,
// and the wash bed rides in later still (67 ms+ lines) and above the rumble
// band (the 320 Hz feed HP). So the FRONT of every note arrives as the tank's
// LF comb standing alone: measured +15..+22 dB of 45-115 Hz over the note's
// own 300 Hz-1 kHz body, with the ~57 Hz comb teeth sharp (peak/notch +-20 dB)
// where the settled tail is smooth. That front reads as a rumbling, comb-
// filtered low end. The gate below adds LF loop damping only while the
// strike transient is live (the fast-vs-slow excitation envelope, the same
// detector the models 6/7 transient boost rides); it decays to zero as the
// note settles, so the sanctioned tail LF -- the boing, the LF beat pair, the
// multi-pitch floors -- is untouched. <= 0.85 everywhere: the write can only
// lose LF energy, never add it.
constexpr double kAttackLfDamp = 0.4;

// The wash bed (house design): four prime-ish line lengths in ms (the
// orthogonal Hadamard feedback keeps the bed unconditionally stable at any
// loop gain below 1) and the per-line HF damping corner.
constexpr double kWashLineMs[4] = {67.0, 89.0, 113.0, 151.0};
constexpr double kWashDampHz = 4500.0;
// The bed-feed high-pass corner: the bed's LF content combs against the
// tank's low end (the recirculating lines notch whatever rides through
// them -- a ~32 dB p-p LF ripple measured across the model set), so the
// bed rides ABOVE the rumble band; the two aligned section Qs below are
// the 4th-order Butterworth alignment (the house HP pairing). The corner
// is measured, not guessed: the bed's decode sits at or above the tank's
// up to ~300 Hz on the dark-voiced models, and the darkest tank (Tock) is
// weak enough that the bed's residual LF still combs with it below ~320;
// 320 Hz clears every model's low end (the bed now measures 19..66 dB
// UNDER the tank at 30-150 Hz on all eight) while the mid-band density --
// the wash character -- rides through untouched.
constexpr double kWashFeedHpHz = 320.0;
constexpr double kWashFeedHpQ1 = 0.5412;
constexpr double kWashFeedHpQ2 = 1.3066;

// The preamp clipper: the house fifth-order odd polynomial (unity
// small-signal slope, bounded) scaled by the per-character threshold — the
// drive stage's saturation law. Higher drive pushes the signal further into
// the knee: that rise of harmonic content WITH drive is the drive
// character (the unit tests pin it).
double preClip(double x, double thresh) {
  const double c = x / thresh;
  const double cc = c < -2.0 ? -2.0 : (c > 2.0 ? 2.0 : c);
  const double c2 = cc * cc;
  return ((c2 * 0.01618172839506173 - 0.18962962962962962) * c2 + 1.0) * cc *
         thresh;
}

// The FET voice's clipper: the SAME house polynomial with the two
// polarities knee'd apart (the positive swing bends at threshPos, the
// negative at threshNeg) -- the asymmetry is the even-order content that
// gives the voice its tight, compressed edge. House-invented; both branches
// pass through the origin with unity slope, so the law stays continuous,
// monotonic and bounded.
double preClipAsym(double x, double threshPos, double threshNeg) {
  return preClip(x, x >= 0.0 ? threshPos : threshNeg);
}

// Per-voice clipper laws (the house-invented character set; the Tube/Germ
// values are frozen). Clean sits high enough that the knee engages only on
// hot drive (light saturation); FET knees its two polarities apart; HiFi's
// threshold is far above any legal level -- a trivial cushion on a
// near-linear stage, never engaged.
constexpr double kCleanClipThresh = 8.0;
constexpr double kFetClipThreshPos = 1.1;
constexpr double kFetClipThreshNeg = 1.8;
constexpr double kHifiClipThresh = 1000.0;

// The tank's tangential drive saturation: a smooth odd limit scaled by the
// per-model threshold. The recirculating signal bends around the threshold
// instead of hard-clipping — the spring's "breaking up" character.
double tankSat(double x, double thresh) {
  return std::tanh(x / thresh) * thresh;
}

// Per-section soft clamp (the spring-throb gate): transparent below the
// threshold, compressing the excess above it with a soft knee (C1-continuous
// at the threshold, asymptoting at 3x). Applied INSIDE every tank cascade
// section, the level-dependent gating makes hard attacks momentarily latch
// against the resonances — the attack "boing". Monotonic and bounded, so it
// can only reduce loop gain at high levels (stability-safe inside the
// recirculating loop).
double sectionClamp(double y, double thresh) {
  if (thresh <= 0.0) return y;
  const double a = std::fabs(y);
  if (a <= thresh) return y;
  const double over = a - thresh;
  const double knee = 2.0 * thresh;
  return std::copysign(thresh + knee * (1.0 - std::exp(-over / knee)), y);
}

// The flutter transport's slot offsets live on the class (they read the
// private slot-cycle constants); see the .cpp definition.

// Fractional read of a masked power-of-two delay line at `readOff` samples
// behind the write head (linear interpolation — the documented read law).
// The write head is kept masked; the offset is always shorter than the line,
// so the wrapped position lands in freshly-written territory (zeros before
// the first write = silence, never stale audio).
double readDelayed(const float* line, int lineLen, int writeIdx,
                   double readOff) {
  double pos = static_cast<double>(writeIdx) - readOff;
  if (pos < 0.0) pos += static_cast<double>(lineLen);
  const int i0 = static_cast<int>(pos) & (lineLen - 1);
  const int i1 = (i0 + 1) & (lineLen - 1);
  const double frac = pos - std::floor(pos);
  const double a = static_cast<double>(line[i0]);
  const double b = static_cast<double>(line[i1]);
  return a + frac * (b - a);
}

// ---------------------------------------------------------------------------
// The tank characters (fixed order = the save contract). Each row: the
// cascade sections (kind 0 = low-pass, 1 = peak; frequency/Q from the
// character's documented resonance signature), the per-section soft-clamp
// thresholds, the low-frequency resonance pair (the tail beat set), the
// multi-band damping amount, the per-model loop-gain color, the tangential
// saturation threshold, the post-filter
// air peak, the level-match trim, the width detune scale, the section-
// frequency tuning flag and the per-pass cluster absorber spec (the
// multi-pitch fix, wave 2: up to two multiplicative peaking cuts in the
// recirculation write at the model's inharmonic loop-cluster bands; the
// clusters are comb-anchored -- the tuning-sharing pair measures them at
// the SAME frequencies -- so the absorbers ride the tension scale, never
// the model tuning; absCount 0 = no absorbers). The trims are calibrated to the REAL-MATERIAL
// loudness operating point (a 50 ms noise burst per model). THE BAR IS THE
// BS.1770 K-WEIGHTED (PERCEPTUAL) loudness: the
// RealMaterialLoudnessMatchedAtDefaults test pins the gated K-weighted LKFS
// spread (< 0.3 dB). The trims used to serve an A-weighted Leq bar --
// measured "matched" to 0.02 dB -- but the user still heard the round-9
// variants and Bark as quieter (A-weighting masks it: the variants carry
// less low end, Bark is mid-focused). The recalibration LIFTED the five
// perceptually-quiet models (Bark/Glint/Tick/Tink/Surf) to the mean K-LKFS
// of the three reference models (Zing/Drone/Clank -- the user is happy with
// those levels, so they never move); the trim is an overall gain, so each
// model's spectral character is untouched. The quiet-sine unity ratios and
// the A-Leq/Z-RMS stay printed secondary readouts (the sine and the burst
// convert to different per-model tail energy).
// ---------------------------------------------------------------------------
struct TankRow {
  int sectionCount;
  double kind[8];
  double hz[8];
  double q[8];
  double peakDb[8];
  // Per-section soft-clamp thresholds (slots 0..sectionCount-1 = the
  // character cascade; the last two slots serve the LF resonance pair).
  double clamp[10];
  int lfCount;
  double lfHz[2];   // the beat pair (closely spaced -> tail beating)
  double lfQ[2];
  double lfDb[2];
  // The recirculation low-band damping gain (the multi-pitch fix's LF loop
  // damping; kLoopLfDamp is the house default -- rows whose sub band rode
  // too loud take a deeper value). Must stay <= 1: the low band can only
  // lose energy per pass relative to an open loop.
  double loopLfDamp;
  // The per-model wash-bed feed scale (round 6): the bed DSP itself is
  // model-independent, so the scale lowers the shared bed relative to a
  // quiet tank before the loudness trims re-balance. 1.0 = the house feed.
  double bedDrive;
  double dampAmt;    // the multi-band damping amount (0..1)
  double loopColor;  // the per-model loop-gain color
  double satThresh;
  double airHz, airQ, airGainDb;
  double trim;
  double stereoFactor;
  double tuning;
  // The decoded decay-fraction chain (out = min(p^E1*S1 + O1, 0.99)) for
  // the rows that carry it (E1 > 0); E1 <= 0 selects the house loop-gain
  // law (the IR-wave tuned voicing). Index-keyed: the chain belongs to the
  // model slot, never to a source name. (Struct tail: the row tables are
  // positional aggregates -- append-only.)
  double decayE1, decayS1, decayO1;
  // The per-pass cluster absorbers (the multi-pitch fix, wave 2): up to two
  // multiplicative peaking cuts in the recirculation write, each pulling the
  // per-pass loop gain down at one inharmonic cluster band (absDb < 0, dB).
  // A peaking cut is <= 1 at every frequency, so the write can only lose
  // energy -- the stability guard's contract is untouched.
  int absCount;
  double absHz[2];
  double absQ[2];
  double absDb[2];
  // Round-7 additions (append-only tail -- the row tables are positional):
  // the per-model LF output shelf (a low-shelf cut on the wet path, OUTSIDE
  // the recirculation loop: it scales the output's low band without touching
  // the loop-stability guard; shelfDb == 0 is a passthrough/identity) and the
  // per-model flutter depth scale (1.0 = the house depth; the round-7 Snap
  // ring-mod fix rides a lower scale).
  double shelfHz;
  double shelfDb;
  double flutterDepthScale;
};

const TankRow kTankRows[AmpSpringDSP::kNumModels] = {
    // Snap — warm-mid with a dark top: two mid rings over a low corner,
    // the wideband corner stack and the upper ring of the set. Round 6:
    // loopLfDamp 0.50 + lfDb 0.3 -- the user flagged too much low end (the
    // loudest 30-150 of the set).
    { 8, {1, 1, 1, 0, 0, 0, 1, 0},
      {872.1, 2100, 2416, 2572, 4968, 5012, 5333, 176.4},
      {1.47, 1.449, 1.201, 0.7071, 0.7071, 0.7071, 1.76, 0.707},
      {6.5, 2.0, 3.0, 0, 0, 0, 1.5, 0},
      {1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.32, 1.32},
      2, {62, 65}, {3.0, 3.0}, {0.3, 0.0}, 0.50, 1.0,
      0.04, 1.0, 1.1, 2600, 1.0, 2.5, 10.570, 0.3, 1.0,
      0.5849625007211557, 0.30, 0.60,
      0, {0, 0}, {0, 0}, {0, 0}, 0.0, 0.0, 0.5 },
    // Thud — dark, dense, low-ringing: stacked low-passes with deep low and
    // mid rings; the earliest HF damping of the set.
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {207, 792.6, 1100, 3402, 4100, 428.3, 144.3, 2500},
      {0.9731, 0.6519, 0.707, 0.7071, 0.7071, 2.361, 1.2, 1.233},
      {0, 0, 0, 0, 0, 2.5, 4.0, 1.5},
      {0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 0.96, 0.96},
      2, {68, 55}, {3.0, 3.0}, {1.2, 1.2}, kLoopLfDamp, 1.0,
      0.25, 0.68, 0.8, 3400, 1.0, 1.5, 11.569, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      1, {185.0, 0.0}, {1.1, 0.0}, {-8.0, 0.0}, 0.0, 0.0, 1.0 },
    // Clang — mid-focused with a strong ring: the low corner, the corner
    // pair + wideband stack and the ringing mid peaks (one high-Q).
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {126.7, 2994, 3000, 4248, 5022, 2222, 1404, 2222},
      {0.707, 0.7071, 0.7071, 0.7071, 0.6449, 3.006, 1.47, 0.8404},
      {0, 0, 0, 0, 0, 3.0, 2.0, 1.0},
      {1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.44, 1.44},
      2, {54, 61}, {3.0, 3.0}, {2.0, 0.0}, kLoopLfDamp, 1.0,
      0.16, 0.97, 1.2, 2600, 1.0, 3.5, 10.3300, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      0, {0, 0}, {0, 0}, {0, 0}, 0.0, 0.0, 1.0 },
    // Honk — warm, mid-dense: a low corner, the corner stack spanning the
    // upper mid and three peaks across the mid.
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {84.71, 3331, 3622, 3795, 4460, 5965, 1000, 338.7},
      {0.707, 0.7142, 0.7071, 0.7071, 0.7071, 1.358, 1.4, 1.089},
      {0, 0, 0, 0, 0, 2.0, 2.5, 2.0},
      {1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.20, 1.20},
      2, {65, 67}, {3.0, 3.0}, {1.2, 1.2}, kLoopLfDamp, 1.0,
      0.18, 0.55, 1.0, 2600, 1.0, 2.5, 11.5928, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      0, {0, 0}, {0, 0}, {0, 0}, 0.0, 0.0, 1.0 },
    // Spark (round-9 variant of Snap) — the bright/tight/lively Snap: the
    // same sparse upper-mid ring character, but the top opened further (air
    // 4000/+4.0, damping 0.02), the sustained sub pulled down (the 150 Hz
    // shelf cut -10.0 -- deepened in the STC wave for the user's "more dip
    // in the low end"; the shelf is OUTPUT-side, so the loop keeps its
    // internal energy -- the ring and the saturation character -- while the
    // output sub drops), and the spring lively: the LF pair rides the
    // loop-tooth region ({65,60}) with a boost (Snap's 0.3), the strike
    // offset up (kOff +4.5) and the pair clamps loosened for throb. "Tight
    // but lively": less mud, more spring. The attack gate (the LF damping
    // relief while the transient is live) keeps the strike ring alive;
    // bedDrive 0.94 keeps the bed's HF shimmer (the bed rides above 320 Hz
    // -- it is not the sub weight). STC mid trim: the 872 Hz ring eased
    // +6.5 -> +3.0 and the 2100 Hz ring +2.0 -> +1.0 ("a little less mids"
    // -- a mild trim of the warmth peak, NOT the Yowl scoop; the top rings
    // and the LF pair are untouched).
    { 8, {1, 1, 1, 0, 0, 0, 1, 0},
      {872.1, 2100, 2416, 2572, 4968, 5012, 5333, 176.4},
      {1.47, 1.449, 1.201, 0.7071, 0.7071, 0.7071, 1.76, 0.707},
      {3.0, 1.0, 3.0, 0, 0, 0, 1.5, 0},
      {1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.21, 1.38, 1.38},
      2, {65, 60}, {3.0, 3.0}, {1.2, 1.2}, 0.60, 0.94,
      0.02, 1.0, 1.1, 4000, 1.0, 4.0, 10.4546, 0.3, 1.0,
      0.5849625007211557, 0.30, 0.60,
      0, {0, 0}, {0, 0}, {0, 0}, 150.0, -10.0, 0.5 },
    // Tock (round-9 variant of Thud) — the light/tight Thud: the dense mid
    // ring character kept, but the dark top opened (damping 0.25 -> 0.12,
    // air 4200/+4.5), the deep low ring raised toward the low-mids and
    // boosted for the springy tail ({206,193}, +1.8), the sustained sub cut
    // (the 150 Hz shelf -10.0 -- deepened in the STC wave for the user's
    // "more dip in the low end"; the shelf is OUTPUT-side, so the loop keeps
    // its internal energy -- the saturation harmonics that feed the open top
    // -- while the output sub drops -- + bedDrive 0.75), and the strike
    // offset up (kOff +10.0). The 185 Hz absorber stays (the pitch hygiene
    // of the base row). STC mid trim: the 428 Hz ring eased +2.5 -> +1.0
    // ("a little less mids" -- the ring sits on the 440 Hz note's skirt, so
    // the trim reaches the 500-2000 band without touching the LP stack or
    // the top; the air peak rides +3.5 -> +4.5 to hold the open top against
    // the dip's loop-energy drop (the sustained tilt was measuring -1.8).
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {207, 792.6, 1100, 3402, 4100, 428.3, 144.3, 2500},
      {0.9731, 0.6519, 0.707, 0.7071, 0.7071, 2.361, 1.2, 1.233},
      {0, 0, 0, 0, 0, 1.0, 4.0, 1.5},
      {0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 0.88, 1.04, 1.04},
      2, {206, 193}, {3.0, 3.0}, {1.8, 1.8}, 0.92, 0.75,
      0.12, 0.68, 0.8, 4200, 1.0, 4.5, 12.6647, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      1, {185.0, 0.0}, {1.1, 0.0}, {-8.0, 0.0}, 150.0, -10.0, 1.0 },
    // Chink (round-9 variant of Clang) — the bright/tight Clang: the strong
    // ring character kept and boosted (the pair {61,55} rides the loop-tooth
    // region like the base's, lfDb up from {2.0,0.0}), the heaviest sub of
    // the good four pulled down (the 150 Hz shelf -9.0 -- deepened in the
    // STC wave for the user's "more dip in the low end"; the shelf is
    // OUTPUT-side, so the loop keeps its internal energy while the output
    // sub drops),
    // the top opened (damping 0.08, air 3200/+4.5), and the strike offset up
    // (kOff +3.0). bedDrive keeps the bed's HF shimmer (the bed rides
    // above 320 Hz -- cutting it would cost the top, not the sub). STC mid
    // trim (measured): the 1404 Hz ring eased +2.0 -> -0.5 and the 2222 Hz
    // rings +3.0/+1.0 -> +1.5/+0.0 (the in-band and skirt-riding peaks --
    // the ring character stands); and bedDrive 0.88 -> 0.80 (the wash bed
    // carries the burst mid -- the tank-only mid is 13 dB quieter -- and all
    // of the HF; the trim is mild so the top's shimmer stands). The flutter
    // depth stays at the house 1.0: measured, the 0.75 trim collapsed the
    // tail-ring contrast (-26.9 dB -- the ring profile reads as flutter
    // sidebands), so the boing outranks the mid trim there.
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {126.7, 2994, 3000, 4248, 5022, 2222, 1404, 2222},
      {0.707, 0.7071, 0.7071, 0.7071, 0.6449, 3.006, 1.47, 0.8404},
      {0, 0, 0, 0, 0, 1.5, -0.5, 0.0},
      {1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.32, 1.50, 1.50},
      2, {61, 55}, {3.0, 3.0}, {2.5, 1.5}, 0.90, 0.80,
      0.08, 0.97, 1.2, 3200, 1.0, 4.5, 12.3154, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      0, {0, 0}, {0, 0}, {0, 0}, 150.0, -9.0, 1.0 },
    // Yowl (round-9 variant of Honk, SCOOPED) — the honk character with the
    // mids pulled: the 1 kHz bark peak inverted to a cut (-7.0) and the
    // 338 Hz peak eased to a cut (-2.5) -- the classic scoop -- while the
    // 5965 Hz sparkle stays; the top opened (damping 0.10, air 3400/+4.0),
    // the sub tightened (loopLfDamp 0.80 + the 150 Hz shelf -4.5), and the
    // spring lively (the pair raised to {200,198} onto the shared low-mid
    // resonance + boosted 2.0, the strike offset +3.0, the pair clamps
    // loosened). Tight, bright, scooped.
    { 8, {0, 0, 0, 0, 0, 1, 1, 1},
      {84.71, 3331, 3622, 3795, 4460, 5965, 1000, 338.7},
      {0.707, 0.7142, 0.7071, 0.7071, 0.7071, 1.358, 1.4, 1.089},
      {0, 0, 0, 0, 0, 2.0, -7.0, -2.5},
      {1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.10, 1.30, 1.30},
      2, {200, 198}, {3.0, 3.0}, {2.0, 2.0}, 0.80, 0.8,
      0.10, 0.55, 1.0, 3400, 1.0, 4.0, 12.9417, 1.0, 1.0 ,
      0.0, 0.0, 0.0,
      0, {0, 0}, {0, 0}, {0, 0}, 150.0, -4.5, 1.0 },
};

// Per-mix-mode output level trims, measured at the CONTINUOUS operating
// point (a -18 dBFS 1 kHz sine at the factory defaults) so switching mix
// modes does not jump in level (the ModeSwitchLevelMatched test pins the
// spread). The basis tracks the factory model's Verb level: the per-model
// trims now serve the REAL-MATERIAL loudness bar (see kTankRows), so the
// Pre trim is re-derived against the factory model's post-recalibration
// Verb sine level -- Pre mode's level is model-independent (the tank is not
// in its path), so the per-model trims apply to the Verb modes only.
// Round-8 re-calibration for the decoded M/S width law: the decoded Verb no
// longer rides the legacy two-core detune mix (1.5*core0 - 0.5*core1), which
// measured +4.6 dB hotter than the decoded core-direct output on the quiet
// sine -- the Pre trim comes down with it (2.1826 -> 1.2845). The Duck trim
// cancels the decoded out4 law (10^((4-2.4w)/20) = +1.6 dB at the factory
// width) so the mode switch stays level-matched at the operating point; the
// out4 width dependence is preserved (narrower widths still ride the source's
// lift). Verb (kModeTrim[1] = 1.0) is untouched, so the REAL-MATERIAL bar is
// unchanged. K-weighted wave: the factory default is now Surf (slot 7) and
// its post-recalibration trim lifted Surf's Verb sine level, so the Pre trim
// came down with the documented re-derivation (1.2845 -> 0.8636, -3.45 dB --
// the measured Pre-vs-Surf-Verb sine gap the ModeSwitchLevelMatched bar
// pins; the Duck trim is unchanged -- Duck rides row.trim like Verb, so it
// tracks the model automatically).
constexpr double kModeTrim[AmpSpringDSP::kNumMixModes] = {0.8636, 1.0, 0.8318};

}  // namespace

// ---------------------------------------------------------------------------
// RBJ coefficient writers (biquad). Low-pass, high-pass, peaking EQ and low
// shelf, normalised so a0 == 1 — the Stress8DSP forms. A degenerate
// frequency/Q yields a passthrough.
// ---------------------------------------------------------------------------
void AmpSpringDSP::biquadLowPass(Biquad& b, double fs, double f0, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha;
  b.b0 = (1.0 - cw) * 0.5 / a0;
  b.b1 = (1.0 - cw) / a0;
  b.b2 = (1.0 - cw) * 0.5 / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha) / a0;
}

void AmpSpringDSP::biquadHighPass(Biquad& b, double fs, double f0, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha;
  b.b0 = (1.0 + cw) * 0.5 / a0;
  b.b1 = -(1.0 + cw) / a0;
  b.b2 = (1.0 + cw) * 0.5 / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha) / a0;
}

void AmpSpringDSP::biquadPeaking(Biquad& b, double fs, double f0,
                                 double gainDb, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha / A;
  b.b0 = (1.0 + alpha * A) / a0;
  b.b1 = -2.0 * cw / a0;
  b.b2 = (1.0 - alpha * A) / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha / A) / a0;
}

// RBJ low shelf, alpha = sin(w0)/(2Q) — the JUCE IIRCoefficients makeLowShelf
// structure, in double precision. NOTE the b2 term carries MINUS (A-1)·cos(w0):
// that sign is what puts the shelf's DC gain at A^2 (the linear gain).
void AmpSpringDSP::biquadLowShelf(Biquad& b, double fs, double f0,
                                  double gainDb, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double sqA2a = 2.0 * std::sqrt(A) * alpha;
  b.b0 =  A * ((A + 1.0) - (A - 1.0) * cw + sqA2a);
  b.b1 =  2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
  b.b2 =  A * ((A + 1.0) - (A - 1.0) * cw - sqA2a);
  const double a0 = (A + 1.0) + (A - 1.0) * cw + sqA2a;
  b.a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw) / a0;
  b.a2 = ((A + 1.0) + (A - 1.0) * cw - sqA2a) / a0;
  b.b0 /= a0;
  b.b1 /= a0;
  b.b2 /= a0;
}

// ---------------------------------------------------------------------------
// prepare / reset / setParams
// ---------------------------------------------------------------------------

void AmpSpringDSP::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  armRateDependent();
  // ALL allocation happens here (message thread): the tank loop lines, the
  // pre-delay lines, the ducking sidechain lines and the wash-bed lines,
  // zeroed.
  for (int c = 0; c < 2; ++c) {
    tankLine_[c].assign(static_cast<size_t>(kTankLineMask) + 1, 0.0f);
    preLine_[c].assign(static_cast<size_t>(kPreLineMask) + 1, 0.0f);
    duckLine_[c].assign(static_cast<size_t>(kDuckLineMask) + 1, 0.0f);
  }
  // The wash-bed capacity: the next power of two STRICTLY above the longest
  // line at this rate (a read offset equal to the capacity would alias onto
  // the write head).
  double washNeedMs = 0.0;
  for (int l = 0; l < 4; ++l) washNeedMs = std::max(washNeedMs, kWashLineMs[l]);
  int washCap = 1;
  while (static_cast<double>(washCap) <= washNeedMs * 0.001 * sampleRate_)
    washCap <<= 1;
  washLineMask_ = washCap - 1;
  for (int l = 0; l < kNumWashLines; ++l)
    washLine_[l].assign(static_cast<size_t>(washCap), 0.0f);
  designCoefs();
  reset();
  prepared_ = true;
}

void AmpSpringDSP::reset() {
  for (int c = 0; c < 2; ++c) {
    tankLine_[c].assign(tankLine_[c].size(), 0.0f);
    preLine_[c].assign(preLine_[c].size(), 0.0f);
    tankWrite_[c] = 0;
    preWrite_[c] = 0;
    // Snap the glided offsets onto the current targets (a fresh block has
    // no history to glide from).
    tankRead_[c] = tankTarget_[c];
    preRead_[c] = preTarget_[c];
    for (auto& band : preEq_[c]) band.reset();
    preHp_[c].reset();
    preLp_[c].reset();
    for (auto& band : washHp_[c]) band.reset();
    for (auto& band : cascade_[c]) band.reset();
    for (auto& band : clusterAbs_[c]) band.reset();
    for (auto& ps : post_[c]) ps.reset();
    shelf_[c].reset();
    sagFast_[c] = 0.0;
    sagSlow_[c] = 0.0;
    excFast_[c] = 0.0;
    excSlow_[c] = 0.0;
    tankFast_[c] = 0.0;
    tankSlow_[c] = 0.0;
    frontGate_[c] = 0.0;
    crossLowMem_[c] = 0.0;
    crossMidMem_[c] = 0.0;
    lastDamp_[c] = 0.0;
    duckLine_[c].assign(duckLine_[c].size(), 0.0f);
    duckWrite_[c] = 0;
    duckEnv_[c] = 0.0;
    tap_[c] = 0.0;
    // The flutter modulation restarts at its per-channel phase origin
    // (channel 1 carries the fixed 120-degree decorrelation offset; the
    // isolation seam false runs both channels in phase).
    flutterPhase_[c] =
        (c == 1 && flutterPhaseOffsetTestOn_) ? (2.0 * kPi / 3.0) : 0.0;
  }
  // The user modulator restarts frozen at its phase origin with no travel
  // (a fresh engine has no drift history to preserve; the OFF state IS the
  // pre-modulator state).
  modPhase_ = 0.0;
  modDepthSamp_ = 0.0;
  for (int l = 0; l < kNumWashLines; ++l) {
    washLine_[l].assign(washLine_[l].size(), 0.0f);
    washWrite_[l] = 0;
    washDamp_[l] = 0.0;
  }
  // Snap the post-filter glides onto their targets too (a fresh engine has
  // no glide history to preserve).
  snapGlides();
  inMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
  outMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
  bulbMeter_.store(0.0f, std::memory_order_relaxed);
}

void AmpSpringDSP::setParams(const Params& p) {
  params_ = p;
  // Clamp EVERY carrier into its legal domain (the save contract: params()
  // must never hand back an out-of-table value, whatever a corrupt state or
  // a host automation spike carried in).
  params_.drive = ampspring::asClamp01(p.drive);
  params_.hpf = ampspring::asClamp01(p.hpf);
  params_.lpf = ampspring::asClamp01(p.lpf);
  params_.preampType = std::clamp(p.preampType, 0, kNumPreampTypes - 1);
  params_.predelay = ampspring::asClamp01(p.predelay);
  params_.tension = ampspring::asClamp01(p.tension);
  params_.decay = ampspring::asClamp01(p.decay);
  params_.excitation = ampspring::asClamp01(p.excitation);
  params_.width = ampspring::asClamp01(p.width);
  params_.ducking = ampspring::asClamp01(p.ducking);
  params_.mid = ampspring::asClamp01(p.mid);
  params_.presence = ampspring::asClamp01(p.presence);
  params_.volume = ampspring::asClamp01(p.volume);
  params_.model = std::clamp(p.model, 0, kNumModels - 1);
  params_.mixMode = std::clamp(p.mixMode, 0, kNumMixModes - 1);
  params_.modRate = ampspring::asClamp01(p.modRate);
  params_.modDepth = ampspring::asClamp01(p.modDepth);
  designCoefs();
}

// Snap every post-filter glide onto its target (prepare/reset: no ramp).
void AmpSpringDSP::snapGlides() {
  for (int c = 0; c < 2; ++c) {
    for (auto& ps : post_[c]) ps.cur = ps.target;
  }
}

void AmpSpringDSP::armRateDependent() {
  const double fs = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  rateScale_ = fs / 48000.0;
  // The retention poles: exp(-1 / (tau_seconds * fs)) — a one-pole covering
  // ~63% of the way in the stated time (the house form).
  sagFastCoef_ = std::exp(-1.0 / (0.0125 * fs));   // 12.5 ms
  sagSlowCoef_ = std::exp(-1.0 / (0.1667 * fs));   // 166.7 ms
  excFastCoef_ = std::exp(-1.0 / (0.002 * fs));    // 2 ms
  excSlowCoef_ = std::exp(-1.0 / (0.2 * fs));      // 200 ms
  flutterGateFastCoef_ = std::exp(-1.0 / (0.1 * fs));  // 100 ms
  flutterGateSlowCoef_ = std::exp(-1.0 / (0.5 * fs));  // 500 ms
  flutterGateReleaseCoef_ = std::exp(-1.0 / (0.6 * fs));  // 600 ms release
  duckAttCoef_ = std::exp(-1.0 / (0.005 * fs));    // 5 ms
  duckRelCoef_ = std::exp(-1.0 / (0.2 * fs));      // 200 ms
  // The documented post-filter coefficient glide: k = 0.001 at 48 kHz,
  // scaled linearly with the sample rate (the adopted rate law).
  postGlideCoef_ = 0.001 * fs / 48000.0;
  // The delay-offset glides (loop length + pre-delay): ~2 ms time constant —
  // fast enough to feel immediate, slow enough to stay click-free.
  delayGlideCoef_ = 1.0 - std::exp(-1.0 / (0.002 * fs));
  // The flutter modulation's phase increment (the decoded rate law):
  // a FIXED 2*pi*96/44100 radians per sample (NOT SR-scaled — the decoded
  // transport's countdown structure verbatim), so the modulation rate
  // SR * 96/44100 emerges sample-rate-scaled: 96 Hz @44.1k, 104.49 Hz
  // @48k, 208.98 Hz @96k (the sample-locked transport).
  //
  // SUBSTITUTION NOTE (measured): the decoded source reads through a
  // wrapped crossfade transport (a countdown wraps every 459.375 samples,
  // the read steps to a new tap and crossfades across ~92 samples with the
  // folded weight f = clamp(frac*5 - 2, 0, 1)). Every BOUNDED-slot
  // instantiation of that transport measures at a fundamental of <= half
  // the wrap rate (the per-wrap read trajectory is monotone — hold, ramp,
  // hold — so any slot cycle repeats at a subharmonic: 48-52 Hz at the
  // standard rates), which misses the decoded 96-209 Hz signature. The
  // sinusoidal-equivalent delay modulation below carries the decoded rate
  // as a clean single-rate modulation (the sanctioned substitution); the
  // depth is the house voicing (the source's tap table was not recoverable).
  flutterStep_ = 2.0 * kPi * (96.0 / 44100.0);
  // The multi-band damping crossovers (fixed 350/2500 Hz; the band amounts
  // are per-model) and the wash-bed per-line damping + fixed read offsets.
  crossLowCoef_ = 1.0 - std::exp(-2.0 * kPi * 350.0 / fs);
  crossMidCoef_ = 1.0 - std::exp(-2.0 * kPi * 2500.0 / fs);
  washDampCoef_ = 1.0 - std::exp(-2.0 * kPi * kWashDampHz / fs);
  for (int l = 0; l < kNumWashLines; ++l)
    washDelaySamp_[l] = kWashLineMs[l] * 0.001 * fs;
}

void AmpSpringDSP::designCoefs() {
  const double fs = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  model_ = std::clamp(params_.model, 0, kNumModels - 1);
  mixMode_ = std::clamp(params_.mixMode, 0, kNumMixModes - 1);
  params_.preampType = std::clamp(params_.preampType, 0, kNumPreampTypes - 1);
  const TankRow& row = kTankRows[model_];

  // ---- The control laws (single spelling: AmpSpringRanges.h). ----
  // The colouring amount rides the POSITIVE half of the bipolar In law (the
  // cut half attenuates ahead of the stage -- it adds no colour): face 0.5
  // (0 dB, the clean reference) = 0, face 1.0 (+24 dB) = 1. Under the old
  // unipolar law this was the raw face; the (face-0.5)*2 remap keeps every
  // migrated setting's Tube/Germ top dip at exactly the dB it had before
  // (face 0.75 = +12 dB carries the old face-0.5 dip).
  const double driveFace =
      juce::jlimit(0.0, 1.0, (ampspring::asClamp01(params_.drive) - 0.5) * 2.0);
  driveGain_ = dbToLinear(ampspring::asDriveDb(params_.drive));
  // House In semantics (the raw input gain -- the block In rail and the
  // Stress-8 input trim both ride raw): the Dwell knob's dB rides the OUTPUT
  // level -- a cut attenuates, a boost raises the level AND pushes MORE
  // signal into the clipper and the sag follower (the saturation character).
  // Unity sits at the defaults (face 0.5 = 0 dB), as before (the loudness
  // regression test pins the defaults); the old level-neutral driveNorm_
  // compensation is gone with the rename -- Dwell is an input gain now, not
  // a normalised saturation control.
  // ---- The preamp voice laws (the stored ints are the save contract:
  // Tube/Germ frozen, Clean/FET/HiFi appended). sagDepth: the legacy voices'
  // envelope-sag colouration; the appended voices run dry (tight staging).
  switch (params_.preampType) {
    case 1:  // Germ: the tighter legacy voice
      clipThresh_ = 1.2; clipThreshNeg_ = 1.2; clipAsym_ = false; sagDepth_ = 0.3;
      break;
    case 2:  // Clean: light saturation -- the knee engages only on hot drive
      clipThresh_ = kCleanClipThresh; clipThreshNeg_ = kCleanClipThresh;
      clipAsym_ = false; sagDepth_ = 0.0;
      break;
    case 3:  // FET: asymmetric knees -- the tight, compressed edge
      clipThresh_ = kFetClipThreshPos; clipThreshNeg_ = kFetClipThreshNeg;
      clipAsym_ = true; sagDepth_ = 0.0;
      break;
    case 4:  // HiFi: near-linear gain staging (trivial cushion)
      clipThresh_ = kHifiClipThresh; clipThreshNeg_ = kHifiClipThresh;
      clipAsym_ = false; sagDepth_ = 0.0;
      break;
    default:  // Tube: the warm legacy voice
      clipThresh_ = 1.5; clipThreshNeg_ = 1.5; clipAsym_ = false; sagDepth_ = 0.3;
      break;
  }
  volGain_ = dbToLinear(ampspring::asVolumeDb(params_.volume));

  const double tensionFace = ampspring::asClamp01(params_.tension);
  resonanceScale_ = 0.85 + 0.3 * tensionFace;
  loopDelaySamp_ = (26.0 - 20.0 * tensionFace) * 0.001 * fs;
  predelaySamp_ = ampspring::asPredelayMs(params_.predelay) * 0.001 * fs;

  const double decayFace = ampspring::asClamp01(params_.decay);
  // The Decay knob IS the loop damping. Two law families, per row: the
  // decoded decay-fraction chain min(p^E1*S1 + O1, 0.99) where the row
  // carries one (E1 > 0), else the house loop-gain law (0.55..0.97) scaled
  // by the per-model loop-gain color (the IR-wave tuned voicing).
  if (row.decayE1 > 0.0) {
    loopGain_ = std::min(std::pow(decayFace, row.decayE1) * row.decayS1 +
                             row.decayO1,
                         0.99);
  } else {
    loopGain_ = (0.55 + 0.42 * decayFace) * row.loopColor;
  }

  {
    // The excitation law (all eight models): a 5-point dB curve,
    // piecewise-linear over the knob face, plus the per-model strike offset,
    // rendered linear. The curve mutes the tank at the bottom face (-60 dB)
    // and Reinforces the strike up to +5 dB (+ the offset) at the top -- the
    // Excitation knob IS the strike strength into the tank. The per-model
    // offset is the strike character; the round-9 roster gave every slot the
    // strike law (the two house-invented rows that rode the envelope-transient
    // law were replaced by variants of the decoded-law models).
    static const double kT[5] = {-60.0, -10.0, 0.0, 2.5, 5.0};
    static const double kOff[kNumModels] = {3.0, 9.0, 0.0, 0.0,
                                            4.5, 10.0, 3.0, 3.0};
    const double p5 = ampspring::asClamp01(params_.excitation);
    const double x = 4.0 * p5;
    int idx = static_cast<int>(x);
    if (idx > 3) idx = 3;
    if (idx < 0) idx = 0;
    const double fr = x - idx;
    const double dB = kT[idx] + fr * (kT[idx + 1] - kT[idx]) + kOff[model_];
    exciteGain_ = dbToLinear(dB);
  }
  // The duck depth law: the Ducking knob x (-40) dB, rendered as the
  // subtractive depth (full depth = -40 dB under the envelope).
  duckDepth_ = 1.0 - dbToLinear(-40.0 * ampspring::asClamp01(params_.ducking));

  // The wash bed's recirculation follows the Decay knob steeply (at no
  // decay the bed must die with the tank -- a persistent bed would set a
  // tail floor that swamps the Decay knob's range; the orthogonal feedback
  // is unconditionally stable below unity).
  washLoopGain_ = 0.05 + 0.73 * decayFace;
  // The per-model bed feed scale (round 6): the bed DSP is model-independent,
  // so the scale lowers the shared bed relative to a quiet tank before the
  // loudness trims re-balance (row.bedDrive; 1.0 = the house feed).
  washInGain_ = kWashInBase * row.bedDrive;

  const double widthFace = ampspring::asClamp01(params_.width);
  if (msWidthDecodedTestOn_) {
    // The decoded M/S width law: the cores are IDENTICAL (the detune term is
    // gone -- an inter-core loop offset is a time-varying comb, the
    // ring-mod/robotic read) and the Width knob is the M/S side gain on the
    // wet pair. The decoded mapper identities (out1+out0 = 1, out1-out0 = w)
    // give the mode laws: Verb L' = M + w*S / R' = M - w*S; Duck the side
    // swing 0.6w + its width-dependent output trim; Pre the mono sum (the
    // output stage collapses L' = R').
    stereoDetuneSamp_ = 0.0;
    if (mixMode_ == 2) {
      sideGain_ = 0.6 * widthFace;
      duckWidthTrim_ = dbToLinear(4.0 - 2.4 * widthFace);
    } else {
      sideGain_ = widthFace;
      duckWidthTrim_ = 1.0;
    }
  } else {
    // The legacy house law (the isolation arm): side gain 2w + the per-core
    // loop detune; the stereoDetuneTestOn_ seam isolates the detune term.
    sideGain_ = 2.0 * widthFace;  // 0 = mono wet, 0.5 face = unity, 1 = widest
    stereoDetuneSamp_ = stereoDetuneTestOn_
                            ? widthFace * row.stereoFactor * 0.0018 * fs
                            : 0.0;
    duckWidthTrim_ = 1.0;
  }

  presenceDb_ = ampspring::asPresenceDb(params_.presence);
  // The Midrange bell: -12..+12 dB at 800 Hz, Q 1.0 (the laws live in
  // AmpSpringRanges.h). The factory default face 0.5 IS 0 dB -- the RBJ
  // peaking's exact passthrough -- so the fresh-insert sound is untouched.
  midDb_ = ampspring::asMidDb(params_.mid);
  // The user MODULATOR (the mod wave): the drift LFO's per-sample phase
  // increment (rate = face^2 * 8 Hz, SR-scaled) and the glided read-travel
  // target (face * 2 ms in samples). At the defaults (off) both design to 0
  // -- the read offset is untouched (ModOffIsByteIdentical pins it).
  modStep_ = 2.0 * kPi * ampspring::asModRateHz(params_.modRate) / fs;
  modDepthTarget_ = ampspring::asModDepthMs(params_.modDepth) * 0.001 * fs;
  // The multi-band damping amounts: the low band takes the per-row LF loop
  // damping (row.loopLfDamp -- the multi-pitch fix's kLoopLfDamp is the house
  // default; it used to ride open), the mid loses half the damping amount,
  // the high band the square of what is left (the house crossover recipe).
  dampMidGain_ = 1.0 - 0.5 * row.dampAmt;
  dampHighGain_ = (1.0 - row.dampAmt) * (1.0 - row.dampAmt);
  dampLowGain_ = row.loopLfDamp;
  outScale_ = (mixMode_ == 0) ? kModeTrim[0]
                              : row.trim * kModeTrim[mixMode_];

  const auto passthrough = [](Biquad& b) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
  };

  // ---- Preamp tone cascade (3 bands). The two legacy voices carry their
  // shelf/hump + the drive-scaled top dip (the "darkening as it sags" law);
  // the three appended voices (Clean / FET / HiFi) run FLAT -- no bells, no
  // dip: their character lives entirely in the clipper law, so the preamp
  // adds no EQ coloration of its own. ----
  passthrough(preEq_[0][0].coef);
  passthrough(preEq_[0][1].coef);
  passthrough(preEq_[0][2].coef);
  if (params_.preampType == 0) {  // Tube
    biquadLowShelf(preEq_[0][0].coef, fs, 118.0, 3.0, 0.707);
    biquadPeaking(preEq_[0][1].coef, fs, 770.0, 3.0, 1.5);
    biquadPeaking(preEq_[0][2].coef, fs, 4081.0, -15.29 * driveFace, 1.0);
  } else if (params_.preampType == 1) {  // Germ
    biquadPeaking(preEq_[0][1].coef, fs, 940.0, 3.0, 1.5);
    biquadPeaking(preEq_[0][2].coef, fs, 4081.0, -15.29 * driveFace, 1.0);
  }
  for (int s = 0; s < 3; ++s) preEq_[1][s].coef = preEq_[0][s].coef;

  // ---- The HP/LP knobs (Butterworth slopes; Off = passthrough). ----
  const double hpfHz = ampspring::asHpfHz(params_.hpf);
  if (hpfHz > 0.0) {
    biquadHighPass(preHp_[0].coef, fs, hpfHz, 0.707);
  } else {
    passthrough(preHp_[0].coef);
  }
  const double lpfHz = ampspring::asLpfHz(params_.lpf);
  if (lpfHz > 0.0) {
    biquadLowPass(preLp_[0].coef, fs, lpfHz, 0.707);
  } else {
    passthrough(preLp_[0].coef);
  }
  preHp_[1].coef = preHp_[0].coef;
  preLp_[1].coef = preLp_[0].coef;

  // ---- The wash-bed feed high-pass (4th-order Butterworth: the two
  // aligned second-order sections). The bed keeps its mid-band density;
  // only the rumble-band feed is removed, so the bed's comb never notches
  // the tank's low end. ----
  biquadHighPass(washHp_[0][0].coef, fs, kWashFeedHpHz, kWashFeedHpQ1);
  biquadHighPass(washHp_[0][1].coef, fs, kWashFeedHpHz, kWashFeedHpQ2);
  washHp_[1][0].coef = washHp_[0][0].coef;
  washHp_[1][1].coef = washHp_[0][1].coef;

  // ---- The tank cascade (per-model table; the tension scales every
  // section frequency; peak-normalized so the cascade's loudest resonance
  // sits at unity — the loop gain then reads as the Decay knob alone). ----
  const auto sectionMag = [](const Biquad& b, double w) {
    const double c1 = std::cos(w), s1 = std::sin(w);
    const double c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
    const double nRe = b.b0 + b.b1 * c1 + b.b2 * c2;
    const double nIm = -(b.b1 * s1 + b.b2 * s2);
    const double dRe = 1.0 + b.a1 * c1 + b.a2 * c2;
    const double dIm = -(b.a1 * s1 + b.a2 * s2);
    return std::hypot(nRe, nIm) / std::hypot(dRe, dIm);
  };
  cascadeCount_ = row.sectionCount;
  for (int s = 0; s < cascadeCount_; ++s) {
    const double hz = row.hz[s] * row.tuning * resonanceScale_;
    if (row.kind[s] < 0.5) {
      biquadLowPass(cascade_[0][s].coef, fs, hz, row.q[s]);
    } else {
      biquadPeaking(cascade_[0][s].coef, fs, hz, row.peakDb[s], row.q[s]);
    }
  }
  if (cascadeCount_ > 0) {
    // The normalization sweep: 256 log-spaced points, 20 Hz .. 20 kHz.
    double maxMag = 0.0;
    for (int p = 0; p < 256; ++p) {
      const double f = 20.0 * std::pow(1000.0, static_cast<double>(p) / 255.0);
      double mag = 1.0;
      for (int s = 0; s < cascadeCount_; ++s) {
        mag *= sectionMag(cascade_[0][s].coef, 2.0 * kPi * f / fs);
      }
      maxMag = std::max(maxMag, mag);
    }
    const double norm = maxMag > 1e-9 ? 1.0 / maxMag : 1.0;
    // Fold the normalization into the first section's numerator (scaling one
    // section's b coefficients scales the whole cascade response). The
    // isolation seam (peakNormTestOn_) keeps the RAW per-model peak instead:
    // the stability guard below then sets the loop gain against the raw peak
    // (the fixed sensible loop gain, the 0.20 floor) -- the ear-ablation's
    // no-normalization arm, so the per-model cascade shape is never
    // re-anchored to unity before it reaches the recirculation.
    const double appliedNorm = peakNormTestOn_ ? norm : 1.0;
    cascade_[0][0].coef.b0 *= appliedNorm;
    cascade_[0][0].coef.b1 *= appliedNorm;
    cascade_[0][0].coef.b2 *= appliedNorm;
  }

  // ---- The low-frequency resonance pair (house design): two closely
  // spaced peaking sections in the 44..82 Hz region give the tail its slow
  // beating (the pair interferes at the beat rate; tension scales the pair
  // up with everything else, accelerating the beats). They are EXEMPT from
  // the normalization sweep above -- the beat set keeps its designed gain
  // while the character cascade is peak-normalized -- so the loop-gain
  // stability guard below sweeps the FULL cascade (character + LF) and
  // pulls the loop gain down to keep the recirculation below unity at
  // every frequency (no limit cycles at any knob extreme). The 30 Hz post
  // high-pass passes the pair through to the output.
  for (int l = 0; l < row.lfCount; ++l) {
    const double hz = row.lfHz[l] * row.tuning * resonanceScale_;
    biquadPeaking(cascade_[0][cascadeCount_ + l].coef, fs, hz, row.lfDb[l],
                  row.lfQ[l]);
  }
  // ---- The cluster absorbers (the multi-pitch fix, wave 2): multiplicative
  // peaking cuts in the recirculation write that pull the per-pass loop gain
  // down at each model's inharmonic cluster band (the comb modes stop
  // standing out as a pitch-salient stack). The clusters are comb-anchored
  // (measured at the SAME frequencies on the tuning-sharing pair), so the
  // absorbers ride the tension scale only -- never the model tuning. A
  // peaking cut is <= 1 at every frequency: the write can only lose energy. ----
  clusterAbsCount_ = row.absCount;
  for (int k = 0; k < kMaxClusterAbs; ++k) {
    if (k < clusterAbsCount_) {
      biquadPeaking(clusterAbs_[0][k].coef, fs, row.absHz[k] * resonanceScale_,
                    row.absDb[k], row.absQ[k]);
    } else {
      passthrough(clusterAbs_[0][k].coef);
    }
  }
  for (int k = 0; k < kMaxClusterAbs; ++k)
    clusterAbs_[1][k].coef = clusterAbs_[0][k].coef;
  const int tankSections = cascadeCount_ + row.lfCount;
  {
    double fullPeak = 0.0;
    for (int p = 0; p < 256; ++p) {
      const double f = 20.0 * std::pow(1000.0, static_cast<double>(p) / 255.0);
      double mag = 1.0;
      for (int s = 0; s < tankSections; ++s) {
        mag *= sectionMag(cascade_[0][s].coef, 2.0 * kPi * f / fs);
      }
      fullPeak = std::max(fullPeak, mag);
    }
    // Exact peak checks: sweep the FULL cascade product at every section's
    // centre frequency (a narrow LF peak can fall between the log-spaced
    // grid points; the per-section magnitude alone is NOT the loop gain).
    for (int s = 0; s < tankSections; ++s) {
      const double f0 = (s < cascadeCount_)
                            ? row.hz[s] * row.tuning * resonanceScale_
                            : row.lfHz[s - cascadeCount_] * row.tuning *
                                  resonanceScale_;
      if (f0 > 0.0 && f0 < fs * 0.5) {
        double mag = 1.0;
        for (int j = 0; j < tankSections; ++j) {
          mag *= sectionMag(cascade_[0][j].coef, 2.0 * kPi * f0 / fs);
        }
        fullPeak = std::max(fullPeak, mag);
      }
    }
    // Stability guard: (loopGain + spill) * fullPeak <= the stability
    // ceiling, so no knob extreme can push the recirculating loop to (or
    // past) unity.
    fullCascadePeak_ = fullPeak;
    const double guard =
        kLoopStabilityCeil / std::max(fullPeak, 1e-9) - kSpillScale;
    loopGain_ = std::min(loopGain_, std::max(guard, 0.20));
  }
  for (int s = 0; s < 10; ++s) cascade_[1][s].coef = cascade_[0][s].coef;

  // ---- The post-filter targets (5 sections; the Mid bell rides the low
  // mid, Presence the upper-mid peak, the air peak is per-model, the top LP
  // and the DC-thump HP are fixed). ----
  const auto setPostTarget = [](PostSection& ps, const Biquad& b) {
    ps.target = {b.b0, b.b1, b.b2, b.a1, b.a2};
  };
  Biquad t;
  biquadHighPass(t, fs, 30.0, 0.707);
  setPostTarget(post_[0][0], t);
  biquadPeaking(t, fs, ampspring::kASMidCenterHz, midDb_, ampspring::kASMidQ);
  setPostTarget(post_[0][1], t);
  biquadPeaking(t, fs, 2800.0, presenceDb_, 1.0);
  setPostTarget(post_[0][2], t);
  biquadPeaking(t, fs, row.airHz, row.airGainDb, row.airQ);
  setPostTarget(post_[0][3], t);
  biquadLowPass(t, fs, 12000.0, 0.707);
  setPostTarget(post_[0][4], t);
  for (int s = 0; s < kPostSections; ++s) post_[1][s].target = post_[0][s].target;

  // ---- The round-7 per-model LF output shelf (OUTSIDE the loop: it scales
  // the wet output's low band without touching the recirculation stability
  // guard -- the user's "still loud" is a level complaint an output shelf
  // answers directly, and the loop keeps its character internally). shelfDb
  // == 0 -> passthrough (the byte-identical guard for the untouched models).
  // Fixed Q 0.707 (a gentle, musical shelf). Coefficients shared, state per
  // core. ----
  if (row.shelfDb == 0.0) {
    passthrough(shelf_[0].coef);
  } else {
    biquadLowShelf(shelf_[0].coef, fs, row.shelfHz, row.shelfDb, 0.707);
  }
  shelf_[1].coef = shelf_[0].coef;

  // ---- The glide targets (the audio path glides toward these). The decoded
  // width law runs the cores IDENTICAL (stereoDetuneSamp_ = 0): the width
  // never detunes a loop; the legacy law detunes the R core by the Width
  // knob (the isolation seam can force that term to 0). ----
  tankTarget_[0] = loopDelaySamp_;
  tankTarget_[1] = loopDelaySamp_ + stereoDetuneSamp_;
  preTarget_[0] = predelaySamp_;
  preTarget_[1] = predelaySamp_;
}

// ---------------------------------------------------------------------------
// process — the audio thread. No allocation, no locks.
// ---------------------------------------------------------------------------
void AmpSpringDSP::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_) return;
  const int numSamples = buffer.getNumSamples();
  if (numSamples <= 0) return;
  const bool stereo = buffer.getNumChannels() > 1;
  const int numCores = stereo ? 2 : 1;
  float* outL = buffer.getWritePointer(0);
  float* outR = stereo ? buffer.getWritePointer(1) : nullptr;

  const bool preMode = (mixMode_ == 0);
  const bool duckOn = (mixMode_ == 2);
  const TankRow& row = kTankRows[model_];
  const double outScale = volGain_ * outScale_;
  const double bulbCoef = std::exp(-1.0 / (0.05 * sampleRate_));
  double bulb = static_cast<double>(bulbMeter_.load(std::memory_order_relaxed));
  double inPeak = 0.0, outPeak = 0.0;

  // The post-filter coefficient glide (shared coefficients: both sides carry
  // identical targets, so one curve feeds both) -- per SAMPLE (the documented
  // k law: 0.001 at 48 kHz -> a ~21 ms settling time constant).
  const bool glidePost = !preMode;

  for (int i = 0; i < numSamples; ++i) {
    double x[2];
    x[0] = static_cast<double>(outL[i]);
    x[1] = stereo ? static_cast<double>(outR[i]) : 0.0;
    for (int c = 0; c < 2; ++c) {
      if (!std::isfinite(x[c])) x[c] = 0.0;  // the non-finite guard
      inPeak = std::max(inPeak, std::fabs(x[c]));
    }

    if (glidePost) {
      for (int s = 0; s < kPostSections; ++s) {
        auto& ps = post_[0][s];
        for (int j = 0; j < 5; ++j) {
          ps.cur[j] += postGlideCoef_ * (ps.target[j] - ps.cur[j]);
        }
        post_[1][s].cur = ps.cur;
      }
    }

    // ---- Pass 1: the preamp + excitation for every core (the wash bed
    // needs both channels' driven signals at once). ----
    double yArr[2] = {0.0, 0.0};
    double boostArr[2] = {1.0, 1.0};
    for (int c = 0; c < numCores; ++c) {
      // Preamp: Dwell gain -> sag -> tone -> clipper -> HP/LP (the house
      // Dwell rides raw -- no output normalization; unity sits at the 0 dB
      // centre; wet path only, the dry passes the block Mix).
      const double d = x[c] * driveGain_;
      sagFast_[c] += (1.0 - sagFastCoef_) * (std::fabs(d) - sagFast_[c]);
      sagSlow_[c] += (1.0 - sagSlowCoef_) * (std::fabs(d) - sagSlow_[c]);
      double y = d * (1.0 - sagDepth_ * std::min(sagSlow_[c], 1.0));
      for (auto& band : preEq_[c]) y = band.process(y);
      y = clipAsym_ ? preClipAsym(y, clipThresh_, clipThreshNeg_)
                    : preClip(y, clipThresh_);
      y = preHp_[c].process(y);
      y = preLp_[c].process(y);
      yArr[c] = y;

      if (!preMode) {
        // Excitation: the strike into the tank -- the static per-model strike
        // gain designed above (all eight models ride the strike law; the
        // round-9 roster replaced the two envelope-transient rows). The
        // fast-vs-slow envelopes still feed the tank loop's attack gate (the
        // extra LF damping relief while the transient is live).
        excFast_[c] += (1.0 - excFastCoef_) * (std::fabs(y) - excFast_[c]);
        excSlow_[c] += (1.0 - excSlowCoef_) * (std::fabs(y) - excSlow_[c]);
        boostArr[c] = exciteGain_;
      }
    }

    double wet[2] = {0.0, 0.0};
    double bulbAct = 0.0;

    if (preMode) {
      // Pre mode: the wet output IS the preamp path; the reverb core, the
      // wash bed, the pre-delay and the ducking state stay untouched (the
      // CPU saving).
      for (int c = 0; c < numCores; ++c) {
        wet[c] = yArr[c];
        tap_[c] = yArr[c];
      }
    } else {
      // ---- The wash bed (house design): four recirculating lines with an
      // orthogonal Hadamard feedback (the push matrix I - 2vv^T/4 with the
      // all-ones vector is energy-preserving, so any loop gain below 1 is
      // unconditionally stable). Lines 0/2 take the left feed, 1/3 the
      // right; the decode is the complementary pair sum. The analysis is
      // silent on the source's bed density -- this is a house choice. ----
      double washMix[2] = {0.0, 0.0};
      {
        // The bed feed rides above the rumble band (the washHp bank).
        double in0 = washHp_[0][0].process(yArr[0]);
        in0 = washHp_[0][1].process(in0);
        double in1 = in0;
        if (numCores == 2) {
          in1 = washHp_[1][0].process(yArr[1]);
          in1 = washHp_[1][1].process(in1);
        }
        double damp[kNumWashLines];
        for (int l = 0; l < kNumWashLines; ++l) {
          const double rd = readDelayed(washLine_[l].data(),
                                        washLineMask_ + 1, washWrite_[l],
                                        washDelaySamp_[l]);
          washDamp_[l] += washDampCoef_ * (rd - washDamp_[l]);
          damp[l] = washDamp_[l];
        }
        const double halfS = 0.5 * (damp[0] + damp[1] + damp[2] + damp[3]);
        const double g = washLoopGain_;
        washLine_[0][washWrite_[0]] = static_cast<float>(
            in0 * washInGain_ + g * (damp[0] - halfS));
        washLine_[1][washWrite_[1]] = static_cast<float>(
            in1 * washInGain_ + g * (damp[1] - halfS));
        washLine_[2][washWrite_[2]] = static_cast<float>(
            in0 * washInGain_ + g * (damp[2] - halfS));
        washLine_[3][washWrite_[3]] = static_cast<float>(
            in1 * washInGain_ + g * (damp[3] - halfS));
        for (int l = 0; l < kNumWashLines; ++l)
          washWrite_[l] = (washWrite_[l] + 1) & washLineMask_;
        const double washL = washOutTrim_ * 0.5 * (damp[0] + damp[2]);
        const double washR = washOutTrim_ * 0.5 * (damp[1] + damp[3]);
        washMix[0] = washL;
        washMix[1] = (numCores == 2) ? washR : 0.5 * (washL + washR);
      }

      double dampOutArr[2] = {0.0, 0.0};
      // ---- The user MODULATOR (the mod wave): advance the shared drift LFO
      // once per sample (in phase across the cores -- a spring drifts as one
      // body) and glide the depth toward its target (click-free on a live
      // knob drag). At the defaults (off) the phase stays 0 and the depth
      // stays 0, so modOff is exactly 0.0 and the read offset below is
      // bit-identical to the pre-mod path (ModOffIsByteIdentical pins it).
      modPhase_ += modStep_;
      if (modPhase_ >= 2.0 * kPi) modPhase_ -= 2.0 * kPi;
      modDepthSamp_ += delayGlideCoef_ * (modDepthTarget_ - modDepthSamp_);
      const double modOff = modDepthSamp_ * std::sin(modPhase_);
      for (int c = 0; c < numCores; ++c) {
        const double y = yArr[c];
        // ---- The tank core (per channel). ----
        tankRead_[c] += delayGlideCoef_ * (tankTarget_[c] - tankRead_[c]);
        // ---- The flutter modulation (the decoded rate, house depth). ----
        // The deterministic sinusoidal read wobble: the phase advances by
        // the fixed decoded increment and the read offset rides +/-
        // kFlutterDepthSamp samples around the glided loop length -- the
        // spring's "living" texture (see the substitution note in
        // armRateDependent). The wobble rides RELATIVE to the glide, so
        // the tension glide and the wash bed are untouched by it.
        flutterPhase_[c] += flutterStep_;
        if (flutterPhase_[c] >= 2.0 * kPi) flutterPhase_[c] -= 2.0 * kPi;
        // The round-4 front gate: the wobble is phase modulation, and its
        // +-rate sidebands around every component read as the ring-mod
        // character while the tank ring is freshly struck (the front of the
        // wet). The detector envelopes the TANK READ, not the input: the
        // input transient ends when the player stops striking, but the ring
        // -- and the sidebands on it -- live on for hundreds of ms. The
        // 100 ms / 500 ms pair is slow enough that the ring's beat ripple
        // cannot flicker the gate -- a flickering depth is itself a
        // modulation source (measured: it raised the then-coherent revoiced
        // tanks' product bands ~30 dB) -- and holds through the strike rise
        // (~200-400 ms),
        // relaxing to the full sanctioned depth once the ring settles.
        // Round-5 hold law: instant close, exponential release -- the hold
        // extends past the strike rise (the residual front ring-mod rode the
        // gate relaxing too early), and the sanctioned full depth returns
        // once the front ring passes.
        const double gateTarget = flutterFrontGateTestOn_
            ? std::min(48.0 * std::max(0.0, tankFast_[c] - 1.05 * tankSlow_[c]),
                       1.0)
            : 0.0;
        if (gateTarget > frontGate_[c]) {
          frontGate_[c] = gateTarget;
        } else {
          frontGate_[c] += (1.0 - flutterGateReleaseCoef_) *
              (gateTarget - frontGate_[c]);
        }
        const double frontGate = frontGate_[c];
        // The isolation seam (tankTestOn_): false forces the read to 0 and
        // zeroes the loop write below -- the tank line drains to silence and
        // the wet path carries the wash bed alone (the bed-only arm).
        const double sRead = tankTestOn_
            ? readDelayed(tankLine_[c].data(), kTankLineMask + 1, tankWrite_[c],
                          tankRead_[c] +
                              (flutterTestOn_
                                   ? kFlutterDepthSamp * row.flutterDepthScale *
                                         (1.0 - frontGate)
                                   : 0.0) *
                                  std::sin(flutterPhase_[c]) +
                              modOff)
            : 0.0;
        tankFast_[c] += (1.0 - flutterGateFastCoef_) *
            (std::fabs(sRead) - tankFast_[c]);
        tankSlow_[c] += (1.0 - flutterGateSlowCoef_) *
            (std::fabs(sRead) - tankSlow_[c]);
        const double total = sRead + y * boostArr[c] + tap_[c];
        double cas = total;
        // The LF resonance pair (the last row.lfCount sections) can be
        // skipped at the isolation seam; the character cascade always runs.
        const int liveSections =
            cascadeCount_ + (lfPairTestOn_ ? row.lfCount : 0);
        for (int s = 0; s < liveSections; ++s) {
          cas = cascade_[c][s].process(cas);
          // The per-section throb gate (the isolation seam can bypass it).
          if (clampTestOn_) cas = sectionClamp(cas, row.clamp[s]);
        }
        const double sat = tankSat(cas, row.satThresh);
        // Multi-band damping: the two crossover one-poles split the
        // saturated signal; the low band takes the fixed LF loop damping
        // (the multi-pitch fix), the mid and high bands lose energy by the
        // per-model damping amount.
        crossLowMem_[c] += crossLowCoef_ * (sat - crossLowMem_[c]);
        crossMidMem_[c] += crossMidCoef_ * (sat - crossMidMem_[c]);
        const double lowBand = crossLowMem_[c];
        const double midBand = crossMidMem_[c] - crossLowMem_[c];
        const double highBand = sat - crossMidMem_[c];
        // The attack gate (see kAttackLfDamp): extra LF loop damping while
        // the transient is live, relaxing to the fixed LF damping at rest.
        const double attackTransient =
            std::max(0.0, excFast_[c] - 1.2 * excSlow_[c]);
        const double attackLfDamp = (attackGateTestOn_ ? kAttackLfDamp : 0.0) *
            std::min(attackTransient * 24.0, 1.0);
        const double dampOut =
            (dampLowGain_ - attackLfDamp) * lowBand +
            dampMidGain_ * midBand + dampHighGain_ * highBand;
        // The cluster absorbers (the multi-pitch fix, wave 2): multiplicative
        // peaking cuts on the write -- they pull the per-pass loop gain down
        // at the model's inharmonic cluster band so the comb modes stop
        // standing out as a pitch-salient stack. The cut is <= 1 everywhere,
        // so the write can only lose energy, and the spill source carries the
        // absorbed signal (no cluster energy crosses channels).
        double writeVal = dampOut;
        if (clusterAbsTestOn_) {
          for (int k = 0; k < clusterAbsCount_; ++k)
            writeVal = clusterAbs_[c][k].process(writeVal);
        }
        dampOutArr[c] = writeVal;
        // Write-back: the self loop plus a small slice of the OTHER
        // channel's previous-sample damped output (the inter-channel spill
        // -- house design; the stability guard pulls loopGain down so
        // loopGain + spill stays below unity).
        const double spillSrc =
            (numCores == 2) ? lastDamp_[1 - c] : 0.0;
        tankLine_[c][tankWrite_[c]] = static_cast<float>(
            tankTestOn_
                ? (loopGain_ * writeVal +
                   (spillTestOn_ ? kSpillScale * spillSrc : 0.0))
                : 0.0);
        tankWrite_[c] = (tankWrite_[c] + 1) & kTankLineMask;
        tap_[c] = y;  // the deferred dry feed for the next sample
        bulbAct = std::max(bulbAct,
                           std::fabs(cas) > 0.7 * row.satThresh ? 1.0 : 0.0);

        // ---- The pre-delay line (write-then-read: offset 0 = the current
        // sample; the read is causal). The wash decode rides into the line
        // write, so the bed shares the pre-delay, ducking and post path. ----
        preRead_[c] += delayGlideCoef_ * (preTarget_[c] - preRead_[c]);
        preLine_[c][preWrite_[c]] = static_cast<float>(
            sRead + washLevel_ * washBedTestScale_ * washMix[c]);
        wet[c] = readDelayed(preLine_[c].data(), kPreLineMask + 1, preWrite_[c],
                             preRead_[c]);
        preWrite_[c] = (preWrite_[c] + 1) & kPreLineMask;

        // ---- Ducking (Duck mode): the subtractive feedforward stage. The
        // sidechain line carries the dry input (read-then-write at one head
        // = a ~512-sample delay); it advances in every reverb mode so a
        // switch into Duck lands on a live reference. The envelope runs on
        // the sidechain read (the feedforward control) and the duck is
        // SUBTRACTED from the wet: out = wet - duck. ----
        const double sc = duckLine_[c][duckWrite_[c]];
        duckLine_[c][duckWrite_[c]] = x[c];
        duckWrite_[c] = (duckWrite_[c] + 1) & kDuckLineMask;
        if (duckOn) {
          const double ax = std::fabs(sc);
          const double coef = ax > duckEnv_[c] ? duckAttCoef_ : duckRelCoef_;
          duckEnv_[c] = coef * duckEnv_[c] + (1.0 - coef) * ax;
          wet[c] -= duckDepth_ * std::min(duckEnv_[c], 1.0) * wet[c];
        }

        // ---- The round-7 per-model LF output shelf (identity when the row's
        // shelfDb == 0; outside the loop, so the stability guard is moot). ----
        wet[c] = shelf_[c].process(wet[c]);

        // ---- The post-filter bank. ----
        for (auto& ps : post_[c]) wet[c] = ps.process(wet[c]);
      }
      // The spill sources for the NEXT sample (previous-sample symmetric).
      lastDamp_[0] = dampOutArr[0];
      lastDamp_[1] = dampOutArr[1];
    }

    // ---- Width: the M/S stage. The decoded law (msWidthDecodedTestOn_):
    // the cores are identical; the Pre mode renders the mono sum (L' = R'),
    // Verb/Duck scale the pair's side by the knob (Duck adds its width-dependent
    // output trim). The legacy law: the house side gain, with the per-core
    // detune riding in at the tank read. ----
    double oL = wet[0], oR = wet[1];
    if (stereo) {
      if (msWidthDecodedTestOn_ && preMode) {
        oL = oR = 0.5 * (oL + oR);  // the decoded Pre law: the mono sum
      } else {
        const double mid = 0.5 * (oL + oR);
        const double side = 0.5 * (oL - oR);
        oL = (mid + side * sideGain_) * duckWidthTrim_;
        oR = (mid - side * sideGain_) * duckWidthTrim_;
      }
    }
    oL *= outScale;
    oR *= outScale;
    outPeak = std::max(outPeak, std::fabs(oL));
    if (stereo) outPeak = std::max(outPeak, std::fabs(oR));
    outL[i] = static_cast<float>(oL);
    if (stereo) outR[i] = static_cast<float>(oR);

    bulb += (1.0 - bulbCoef) * (bulbAct - bulb);
  }

  inMeterDb_.store(
      static_cast<float>(std::max(kMeterFloorDb, linearToDb(inPeak))),
      std::memory_order_relaxed);
  outMeterDb_.store(
      static_cast<float>(std::max(kMeterFloorDb, linearToDb(outPeak))),
      std::memory_order_relaxed);
  bulbMeter_.store(
      static_cast<float>(std::min(1.0, std::max(0.0, bulb))),
      std::memory_order_relaxed);
}