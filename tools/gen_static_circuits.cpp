// Static-voicing reduction + validation tool (spec spc-1796771454993-89799).
//
// The NAM Amp tone stack's FITTED mode runs the exact closed-form circuits
// (noon-relative ratio, bilinear DF-II, stability gates). STATIC mode is the
// user-approved simplification: per circuit, THREE characteristic RBJ bands
// (low / mid / high — each a shelf or a bell with its own centre frequency,
// Q and per-side gains) reduced ONCE from the circuit's closed-form model
// and driven by the existing bass/mid/treble knobs with an ASYMMETRIC
// piecewise pot law: below noon the gain interpolates 0 -> downGainDb,
// above noon 0 -> upGainDb (both through 0 at v=5, so noon transparency
// stays exact by construction). The per-side gains come from SEPARATE
// least-squares fits against each extreme's actual anchored movement — the
// movements are asymmetric (the 1 kHz anchor redistributes level, e.g. fpjr
// treble -19.6/+0.9 dB), and the old symmetric +/-G law was minimax-limited
// against them (worst char error 17.1 dB). Static is intentionally an
// approximation:
// interaction-heavy stacks are approximated with the three knobs, NOT
// exactly reproduced.
//
// This tool:
//   1. reduces each of the 35 dropdown circuits to its three static bands
//      (per active pot: least-squares grid fit of a shelf/bell candidate —
//      centre frequency, Q — against the circuit's actual anchored pot
//      movement at BOTH extremes with SEPARATE per-side gains (downGainDb
//      fitted to the v=0 curve, upGainDb to the v=10 curve; the side errors
//      separate because a soloed pot's band is the only active band),
//      searched inside the pot's characteristic region);
//   2. validates the reduction against the FITTED character — the anchored
//      noon-relative ratio E = H_cur/H_noon evaluated in the digital domain
//      (the same bilinear warp the runtime applies) — at sample pot
//      positions and probe frequencies, reporting worst-case error per
//      circuit and checking that each pot's band-dominance DIRECTION survives
//      the reduction;
//   3. writes the generated table header
//      plugin/src/effects/amphead/AmpHeadStaticCircuits.h.
//
// Build (standalone, no JUCE — the circuit TUs are pure cmath/cstring):
//   g++ -O2 -std=c++17 -I plugin/include tools/gen_static_circuits.cpp \
//       plugin/src/effects/amphead/AmpHeadAmpCircuits*.cpp -o /tmp/gen_static
//
// The RBJ cookbook math below mirrors amphead::makeRbj in
// plugin/include/effects/amphead/AmpHeadBiquad.h (which needs JUCE, so it is
// replicated here for the validation's digital-domain evaluation).

#include "effects/amphead/AmpHeadAmpCircuits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <string>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

constexpr double kSampleRate = 48000.0;

// The 35 dropdown circuit ids, in allToneStacks() order (index 0 "generic"
// excluded — Generic has no static voicing; the UI toggle is hidden there).
// KEEP IN SYNC with AmpHeadToneStack::allToneStacks(); the DspTests static
// suite asserts every dropdown id has a table row.
const char* const kCircuitIds[35] = {
    "ftmb",   "ftb",    "prn",    "fpjr",   "6g7",    "brwn",  "5f6a",
    "5e3b",   "5e3n",   "5e2",    "5f2a",   "eser",   "5d8",   "dmbj",
    "dmbr",   "b45",    "bpex",   "mars",   "bgn",    "mig60", "mig100h",
    "vox",    "dc30",   "hwtt",   "hwcp",   "ad15",   "slo",   "rect",
    "p50",    "aria",   "svt",    "tilt",   "bone",   "bnch",  "neve",
};

// Active-pot masks, mirrored from plugin/src/effects/amphead/AmpHeadCircuitMasks.h
// (bit 0 = bass, bit 1 = mid, bit 2 = treble). Kept local so the tool builds
// without the plugin source tree layout.
const struct {
  const char* id;
  int mask;
} kMasks[] = {
    {"ftmb", 7}, {"ftb", 5},  {"prn", 5},  {"fpjr", 4}, {"6g7", 5},
    {"brwn", 5}, {"5f6a", 7}, {"5e3b", 4}, {"5e3n", 4}, {"5e2", 4},
    {"5f2a", 4}, {"eser", 5}, {"5d8", 5},  {"dmbj", 7}, {"dmbr", 7},
    {"b45", 7},  {"bpex", 7}, {"mars", 7}, {"bgn", 7},  {"mig60", 7},
    {"mig100h", 7}, {"vox", 5}, {"dc30", 5}, {"hwtt", 7}, {"hwcp", 5},
    {"ad15", 7}, {"slo", 7},  {"rect", 7}, {"p50", 7},  {"aria", 7},
    {"svt", 5},  {"tilt", 4}, {"bone", 6}, {"bnch", 7}, {"neve", 5},
};

int maskOf(const std::string& id) {
  for (const auto& m : kMasks)
    if (id == m.id)
      return m.mask;
  return 7;
}

// ---- s-domain / digital-domain response evaluation ------------------------

// H(s) = N(s)/D(s) at complex s (coefficients ascending powers of s).
std::complex<double> evalH(const CircCoeffs& c, std::complex<double> s) {
  std::complex<double> n(0, 0), d(0, 0), sp(1, 0);
  for (int k = 0; k < c.n; ++k) {
    n += c.num[k] * sp;
    d += c.den[k] * sp;
    sp *= s;
  }
  return n / d;
}

// Digital-domain response of the bilinear-transformed circuit at digital
// frequency fd: the runtime maps s = (2/fs)(z-1)/(z+1), so the digital
// response at fd equals the analog response at that warped s. This is exactly
// the transfer function the FITTED path's DF-II realizes (before the
// stability gates; the reduction targets the intended ratio character).
std::complex<double> evalBilinear(const CircCoeffs& c, double fd) {
  const double w = 2.0 * M_PI * fd / kSampleRate;
  const std::complex<double> z(std::cos(w), std::sin(w));
  // s = (2/T)(z-1)/(z+1) with T = 1/fs  =>  s = 2*fs*(z-1)/(z+1)
  // (on the unit circle (z-1)/(z+1) = i*tan(w/2), so the analog frequency is
  // prewarped onto the digital grid exactly like the runtime's transform).
  const std::complex<double> s = (2.0 * kSampleRate) * (z - 1.0) / (z + 1.0);
  return evalH(c, s);
}

// Anchored noon-relative deviation (dB) of the FITTED character at fd:
// 20log10|E(fd)| - 20log10|E(1k)| with E = H_cur / H_noon. Matches the
// runtime's unity-at-1kHz anchor (the anchor cancels in the pot-movement
// comparison because Static is flat at noon).
double fittedDevDb(const CircCoeffs& cur, const CircCoeffs& noon, double fd) {
  const std::complex<double> e = evalBilinear(cur, fd) / evalBilinear(noon, fd);
  const std::complex<double> e1k = evalBilinear(cur, 1000.0) / evalBilinear(noon, 1000.0);
  return 20.0 * std::log10(std::abs(e) / std::abs(e1k));
}

// ---- RBJ cookbook (mirrors amphead::makeRbj) ------------------------------

enum : int { kLowShelf = 0, kBell = 1, kHighShelf = 2 };

struct Rbj {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

Rbj makeRbj(int type, double freqHz, double gainDb, double q) {
  const double sr = kSampleRate;
  const double maxFreq = sr * 0.49;
  const double f = freqHz < 20.0 ? 20.0 : (freqHz > maxFreq ? maxFreq : freqHz);
  const double A = std::pow(10.0, gainDb / 40.0);
  const double omega = 2.0 * M_PI * f / sr;
  const double sn = std::sin(omega);
  const double cs = std::cos(omega);
  const double qc = q < 0.1 ? 0.1 : (q > 10.0 ? 10.0 : q);
  const double alpha = sn / (2.0 * qc);
  const double sqrtA = std::sqrt(A);
  double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
  switch (type) {
    case kBell:
      b0 = 1.0 + alpha * A;
      b1 = -2.0 * cs;
      b2 = 1.0 - alpha * A;
      a0 = 1.0 + alpha / A;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha / A;
      break;
    case kLowShelf:
      b0 = A * ((A + 1.0) - (A - 1.0) * cs + 2.0 * sqrtA * alpha);
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
      b2 = A * ((A + 1.0) - (A - 1.0) * cs - 2.0 * sqrtA * alpha);
      a0 = (A + 1.0) + (A - 1.0) * cs + 2.0 * sqrtA * alpha;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
      a2 = (A + 1.0) + (A - 1.0) * cs - 2.0 * sqrtA * alpha;
      break;
    default:  // kHighShelf
      b0 = A * ((A + 1.0) + (A - 1.0) * cs + 2.0 * sqrtA * alpha);
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
      b2 = A * ((A + 1.0) + (A - 1.0) * cs - 2.0 * sqrtA * alpha);
      a0 = (A + 1.0) - (A - 1.0) * cs + 2.0 * sqrtA * alpha;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
      a2 = (A + 1.0) - (A - 1.0) * cs - 2.0 * sqrtA * alpha;
      break;
  }
  const double norm = 1.0 / a0;
  return {b0 * norm, b1 * norm, b2 * norm, a1 * norm, a2 * norm};
}

// Magnitude (dB) of one biquad at digital frequency fd.
double rbjDb(const Rbj& r, double fd) {
  const double w = 2.0 * M_PI * fd / kSampleRate;
  const std::complex<double> z1(std::cos(-w), std::sin(-w));  // z^-1
  const std::complex<double> z2 = z1 * z1;
  const std::complex<double> num(r.b0 + r.b1 * z1 + r.b2 * z2);
  const std::complex<double> den(1.0 + r.a1 * z1 + r.a2 * z2);
  return 20.0 * std::log10(std::abs(num / den));
}

// ---- Static band table -----------------------------------------------------

struct StaticBand {
  int type{1};
  double freq{1000.0};
  double q{1.0};
  // Asymmetric pot law: the band gain at v=0 (downGainDb) and at v=10
  // (upGainDb); the runtime interpolates 0 -> down below noon and
  // 0 -> up above noon, so noon (v=5) is exact identity by construction.
  double downGainDb{0.0};
  double upGainDb{0.0};
};

struct CircuitStatic {
  std::string id;
  StaticBand bands[3];
};

// Region per pot: the frequency territory over which that pot's character is
// reduced. The static band always lives in its pot's region (the design's
// low/mid/high band assignment), so the LS fit searches inside these bounds.
const double kRegionLo[3] = {20.0, 250.0, 1500.0};
const double kRegionHi[3] = {400.0, 3500.0, 16000.0};
constexpr int kGridN = 28;

struct BandCandidate {
  int type;
  double freq;
  double q;
};

// Candidate shapes per pot. Bass/treble get shelves (corner candidates) plus
// bells; mid gets bells (the scoop/presence character) plus shelves so
// broadband "rheostat" mids can reduce to something.
std::vector<BandCandidate> candidatesFor(int pot) {
  std::vector<BandCandidate> c;
  if (pot == 0) {
    for (double f : {30.0, 45.0, 70.0, 100.0, 150.0, 220.0, 320.0})
      for (double q : {0.5, 0.7, 1.0})
        c.push_back({kLowShelf, f, q});
    for (double f : {60.0, 100.0, 160.0, 250.0, 380.0})
      for (double q : {0.6, 0.9, 1.4, 2.0})
        c.push_back({kBell, f, q});
  } else if (pot == 1) {
    for (double f : {250.0, 360.0, 500.0, 700.0, 1000.0, 1400.0, 2000.0, 2800.0})
      for (double q : {0.5, 0.7, 1.0, 1.4, 2.0, 3.0})
        c.push_back({kBell, f, q});
    for (double f : {180.0, 300.0})
      c.push_back({kLowShelf, f, 0.7});
    for (double f : {1800.0, 3000.0})
      c.push_back({kHighShelf, f, 0.7});
  } else {
    for (double f : {1600.0, 2200.0, 3200.0, 4500.0, 6500.0, 9500.0, 13000.0})
      for (double q : {0.5, 0.7, 1.0})
        c.push_back({kHighShelf, f, q});
    for (double f : {2000.0, 3000.0, 4500.0, 6500.0, 9500.0, 13500.0})
      for (double q : {0.6, 0.9, 1.4, 2.2})
        c.push_back({kBell, f, q});
  }
  return c;
}

// Reduce one pot's movement to a static band by least-squares fit against the
// circuit's ACTUAL anchored movement at both pot extremes with SEPARATE
// per-side gains (downGainDb fitted to the v=0 curve, upGainDb to the v=10
// curve — the movements are asymmetric because the 1 kHz anchor redistributes
// level). Returns the band; sets ok=false when the pot is effectively dead
// (peak-to-peak movement below 0.5 dB) or neither side finds usable gain.
StaticBand reducePot(const std::string& id, int pot, bool& ok) {
  StaticBand band;
  ok = false;
  CircCoeffs noon{}, lo{}, hi{};
  double pots[3] = {0.5, 0.5, 0.5};
  computeCircuit(id.c_str(), pots[0], pots[1], pots[2], noon);
  pots[pot] = 0.0;
  computeCircuit(id.c_str(), pots[0], pots[1], pots[2], lo);
  pots[pot] = 1.0;
  computeCircuit(id.c_str(), pots[0], pots[1], pots[2], hi);

  // Movement grid over the pot's region.
  double fs[kGridN], dlo[kGridN], dhi[kGridN];
  double peakToPeak = 0.0;
  for (int i = 0; i < kGridN; ++i) {
    const double t = (double)i / (kGridN - 1);
    fs[i] = kRegionLo[pot] * std::pow(kRegionHi[pot] / kRegionLo[pot], t);
    dlo[i] = fittedDevDb(lo, noon, fs[i]);
    dhi[i] = fittedDevDb(hi, noon, fs[i]);
    peakToPeak = std::max(peakToPeak, std::abs(dhi[i] - dlo[i]));
  }
  if (peakToPeak < 0.5)
    return band;  // dead pot: identity band (gain 0)

  // Per-side gain scans: coarse scan, then a fine refinement around the best
  // coarse gain. (The refinement bounds are snapshotted: bestG updates inside
  // the loop and must not drag the bound with it.) The two extremes are fit
  // INDEPENDENTLY — a soloed pot's band is the only active band, so the v=0
  // curve exercises downGainDb alone and the v=10 curve upGainDb alone; a
  // candidate's total error is the sum of the two side errors. The ±30 dB
  // span covers the anchored movements the exact pipeline realizes (brwn
  // treble-0 plunges -28.4 dB); the old ±20 span pinned those bands and was
  // the dominant residual of the asymmetric fits.
  const double coarseG[] = {-30, -26, -23, -20, -16, -12, -9, -6.5, -4.5, -3,
                            -1.5, 0, 1.5, 3, 4.5, 6.5, 9, 12, 16, 20, 23, 26, 30};
  double bestErr = 1e30;
  StaticBand best;
  auto sideErr = [&](const BandCandidate& cand, double g, const double* dev) {
    const Rbj r = makeRbj(cand.type, cand.freq, g, cand.q);
    double e = 0.0;
    for (int i = 0; i < kGridN; ++i) {
      const double d = dev[i] - rbjDb(r, fs[i]);
      e += d * d;
    }
    return e;
  };
  auto fitSide = [&](const BandCandidate& cand, const double* dev, double& outG) {
    double bestG = 0.0, bestE = 1e30;
    for (double g : coarseG) {
      const double e = sideErr(cand, g, dev);
      if (e < bestE) {
        bestE = e;
        bestG = g;
      }
    }
    const double gLo = bestG - 1.25, gHi = bestG + 1.25;
    for (double g = gLo; g <= gHi + 1e-9; g += 0.25) {
      const double e = sideErr(cand, g, dev);
      if (e < bestE) {
        bestE = e;
        bestG = g;
      }
    }
    outG = std::clamp(bestG, -30.0, 30.0);
    return bestE;
  };
  for (const auto& cand : candidatesFor(pot)) {
    double gDn = 0.0, gUp = 0.0;
    const double candErr = fitSide(cand, dlo, gDn) + fitSide(cand, dhi, gUp);
    if (candErr < bestErr) {
      bestErr = candErr;
      best = {cand.type, cand.freq, cand.q, gDn, gUp};
    }
  }
  if (std::abs(best.downGainDb) < 0.3 && std::abs(best.upGainDb) < 0.3)
    return band;  // no usable movement on either side: identity band
  ok = true;
  return best;
}

CircuitStatic reduceCircuit(const std::string& id) {
  CircuitStatic cs;
  cs.id = id;
  const int mask = maskOf(id);
  for (int pot = 0; pot < 3; ++pot) {
    if ((mask & (1 << pot)) == 0)
      continue;  // inactive pot: identity band
    bool ok = false;
    cs.bands[pot] = reducePot(id, pot, ok);
  }
  return cs;
}

// ---- Validation -------------------------------------------------------------

struct ValResult {
  double worstErr{0.0};          // max |static - fitted| dB over probes/positions
  double worstCharErr{0.0};      // max err at each pot's characteristic probe
  int signChecks{0}, signAgree{0};
  std::string worstWhere;
};

// Static realized response (dB) at fd for knob positions v[3] (0..10): the
// cascade of the three reduced RBJ biquads under the asymmetric piecewise
// pot law — mirrors the runtime's updateStatic() exactly.
double staticDb(const CircuitStatic& cs, const double* v, double fd) {
  double db = 0.0;
  for (int k = 0; k < 3; ++k) {
    const StaticBand& b = cs.bands[k];
    if (std::abs(b.downGainDb) < 1e-9 && std::abs(b.upGainDb) < 1e-9)
      continue;
    const double gainDb = (v[k] >= 5.0) ? (v[k] - 5.0) / 5.0 * b.upGainDb
                                        : (5.0 - v[k]) / 5.0 * b.downGainDb;
    if (std::abs(gainDb) < 1e-9)
      continue;
    db += rbjDb(makeRbj(b.type, b.freq, gainDb, b.q), fd);
  }
  return db;
}

// Corner-stack safety valve (bounded). The per-pot fits are independent:
// overlapping bands can each honestly fit their solo curve yet STACK into a
// joint corner far beyond anything the exact pipeline realizes — aria at
// all-max runs a +30 and a +28.8 dB low shelf both fully engaged at 40 Hz
// (+58 dB static vs the circuit's ~+5 dB: a 50 dB mode-switch jump and
// clipping territory). When a corner stack overshoots the cap, scale the
// extreme-side gains of ALL bands at that corner by the factor landing the
// stack at fitted ± cap. Single pass; s clamped to [0.05, 2]; fires only on
// a meaningful stack (|statDev| > 1 dB) with a finite fitted deviation. The
// isfinite guard is a safety net: the generated dispatcher floors the
// degenerate all-min corner (27b697ee), so no dropdown circuit currently
// yields a non-finite corner deviation. Circuits inside the cap are
// untouched.
void trimCornerStack(CircuitStatic& cs) {
  constexpr double kCornerCapDb = 25.0;
  const int mask = maskOf(cs.id);
  CircCoeffs noon{}, cLo{}, cHi{};
  computeCircuit(cs.id.c_str(), 0.5, 0.5, 0.5, noon);
  computeCircuit(cs.id.c_str(), 0.0, 0.0, 0.0, cLo);
  computeCircuit(cs.id.c_str(), 1.0, 1.0, 1.0, cHi);
  const double probes[] = {40.0, 125.0, 500.0, 1000.0, 2500.0, 6300.0, 12500.0};
  for (int side = 0; side < 2; ++side) {
    std::array<double, 3> v{5, 5, 5};
    for (int pot = 0; pot < 3; ++pot)
      if ((mask & (1 << pot)) != 0)
        v[pot] = side == 0 ? 0.0 : 10.0;
    const CircCoeffs& corner = side == 0 ? cLo : cHi;
    double worstErr = 0.0, worstStat = 0.0, worstFit = 0.0;
    for (double fd : probes) {
      const double fitDev = fittedDevDb(corner, noon, fd);
      if (!std::isfinite(fitDev))
        continue;  // degenerate numerator at this corner
      const double statDev = staticDb(cs, v.data(), fd);
      const double err = statDev - fitDev;
      if (std::abs(err) > std::abs(worstErr)) {
        worstErr = err;
        worstStat = statDev;
        worstFit = fitDev;
      }
    }
    if (std::abs(worstErr) <= kCornerCapDb || std::abs(worstStat) <= 1.0)
      continue;  // inside the cap, or no meaningful stack to scale
    const double target =
        worstFit + (worstErr > 0.0 ? kCornerCapDb : -kCornerCapDb);
    if (target * worstStat <= 0.0)
      continue;  // scaling cannot bridge the sign; leave and report
    const double s = std::clamp(target / worstStat, 0.05, 2.0);
    for (int k = 0; k < 3; ++k) {
      // Clamp after scaling: an upward trim (s > 1) must stay inside the
      // runtime envelope guard (|gain| <= 30 dB, amphead_static_table_tests).
      if (side == 0)
        cs.bands[k].downGainDb = std::clamp(cs.bands[k].downGainDb * s, -30.0, 30.0);
      else
        cs.bands[k].upGainDb = std::clamp(cs.bands[k].upGainDb * s, -30.0, 30.0);
    }
    std::printf("  [corner-trim] %s %s corner: %.1f dB stack vs %.1f fitted "
                "(err %.1f > %.0f) -> scale %.2f\n",
                cs.id.c_str(), side == 0 ? "all-min" : "all-max", worstStat,
                worstFit, worstErr, kCornerCapDb, s);
  }
}

// Data-driven characteristic probe per pot: the frequency of the pot's
// anchored Fitted movement peak inside its region — where the pot's
// character lives. Fixed probes are wrong here: 1 kHz is degenerate for mid
// pots (the runtime anchor pins it to 0 dB) and a fixed 12.5 kHz can land on
// the shoulder of an HF peak (svt). Shared by validate() and dumpPot() so
// the dump marks the SAME probe the char-error metric uses.
void charFreqsFor(const CircuitStatic& cs, double out[3]) {
  const int mask = maskOf(cs.id);
  out[0] = 40.0;
  out[1] = 1000.0;
  out[2] = 12500.0;
  CircCoeffs noon{};
  computeCircuit(cs.id.c_str(), 0.5, 0.5, 0.5, noon);
  for (int pot = 0; pot < 3; ++pot) {
    if ((mask & (1 << pot)) == 0)
      continue;
    CircCoeffs lo{}, hi{};
    double pots[3] = {0.5, 0.5, 0.5};
    pots[pot] = 0.0;
    computeCircuit(cs.id.c_str(), pots[0], pots[1], pots[2], lo);
    pots[pot] = 1.0;
    computeCircuit(cs.id.c_str(), pots[0], pots[1], pots[2], hi);
    double bestM = -1.0;
    for (int i = 0; i < kGridN; ++i) {
      const double t = (double)i / (kGridN - 1);
      const double fd = kRegionLo[pot] * std::pow(kRegionHi[pot] / kRegionLo[pot], t);
      const double m = std::abs(0.5 * (fittedDevDb(hi, noon, fd) - fittedDevDb(lo, noon, fd)));
      if (m > bestM) {
        bestM = m;
        out[pot] = fd;
      }
    }
  }
}

ValResult validate(const CircuitStatic& cs) {
  ValResult r;
  const int mask = maskOf(cs.id);
  const double probes[7] = {40.0, 125.0, 500.0, 1000.0, 2500.0, 6300.0, 12500.0};
  // Fitted movement below this at a pot's characteristic probe is dead there;
  // skip the sign check (matches reducePot's dead-pot threshold).
  constexpr double kCharDeadbandDb = 0.5;

  CircCoeffs noon{};
  computeCircuit(cs.id.c_str(), 0.5, 0.5, 0.5, noon);

  double charFreq[3];
  charFreqsFor(cs, charFreq);

  // Sample positions: noon, each active pot solo at both extremes, all-min,
  // all-max, and the two cross-corner extremes.
  std::vector<std::array<double, 3>> positions{{5, 5, 5}};
  for (int pot = 0; pot < 3; ++pot) {
    if ((mask & (1 << pot)) == 0)
      continue;
    positions.push_back({5, 5, 5});
    positions.back()[pot] = 0.0;
    positions.push_back({5, 5, 5});
    positions.back()[pot] = 10.0;
  }
  positions.push_back({0, 0, 0});
  positions.push_back({10, 10, 10});

  // Fidelity (informational): worst |static - fitted| over positions x probes.
  for (const auto& v : positions) {
    // Knob values -> model pot positions (0..1); noon == 0.5.
    double pots[3];
    for (int k = 0; k < 3; ++k)
      pots[k] = v[k] / 10.0;
    CircCoeffs cur{};
    computeCircuit(cs.id.c_str(), pots[0], pots[1], pots[2], cur);
    for (int pi = 0; pi < 7; ++pi) {
      const double fd = probes[pi];
      const double fit = fittedDevDb(cur, noon, fd);
      const double st = staticDb(cs, v.data(), fd);
      const double err = std::abs(st - fit);
      if (err > r.worstErr) {
        r.worstErr = err;
        r.worstWhere = "pos(" + std::to_string((int)v[0]) + "," + std::to_string((int)v[1]) +
                       "," + std::to_string((int)v[2]) + ") @" + std::to_string((int)fd) + "Hz";
      }
    }
  }

  // Direction preservation: once per active pot at its two SOLO extremes (the
  // solo movement IS the per-pot character; corner positions mix pots and are
  // approximation territory). The reduced band must move the same way the
  // circuit does at the pot's characteristic probe. Pots whose reduced band
  // is the identity (dead) carry no direction to preserve: skip.
  for (int pot = 0; pot < 3; ++pot) {
    if ((mask & (1 << pot)) == 0)
      continue;
    if (std::abs(cs.bands[pot].downGainDb) < 1e-9 &&
        std::abs(cs.bands[pot].upGainDb) < 1e-9)
      continue;
    for (double end : {0.0, 10.0}) {
      std::array<double, 3> pv{5, 5, 5};
      pv[pot] = end;
      CircCoeffs cur2{};
      computeCircuit(cs.id.c_str(), pv[0] / 10, pv[1] / 10, pv[2] / 10, cur2);
      const double fitMove = fittedDevDb(cur2, noon, charFreq[pot]);
      if (std::abs(fitMove) < kCharDeadbandDb)
        continue;  // dead at the characteristic probe
      const double stMove = staticDb(cs, pv.data(), charFreq[pot]);
      ++r.signChecks;
      if (fitMove * stMove > 0.0)
        ++r.signAgree;
    }
  }

  // Characteristic-probe error: worst err at each pot's own characteristic
  // probe at that pot's solo extremes.
  for (int pot = 0; pot < 3; ++pot) {
    if ((mask & (1 << pot)) == 0)
      continue;
    if (std::abs(cs.bands[pot].downGainDb) < 1e-9 &&
        std::abs(cs.bands[pot].upGainDb) < 1e-9)
      continue;
    for (double end : {0.0, 10.0}) {
      std::array<double, 3> pv{5, 5, 5};
      pv[pot] = end;
      CircCoeffs cur2{};
      computeCircuit(cs.id.c_str(), pv[0] / 10, pv[1] / 10, pv[2] / 10, cur2);
      const double err =
          std::abs(staticDb(cs, pv.data(), charFreq[pot]) - fittedDevDb(cur2, noon, charFreq[pot]));
      if (err > r.worstCharErr)
        r.worstCharErr = err;
    }
  }
  return r;
}

// ---- Header emission --------------------------------------------------------

void writeHeader(const std::vector<CircuitStatic>& table, const char* path) {
  FILE* f = std::fopen(path, "w");
  if (!f) {
    std::fprintf(stderr, "cannot write %s\n", path);
    std::exit(1);
  }
  std::fprintf(f,
               "// AUTO-GENERATED by tools/gen_static_circuits.cpp — do not edit.\n"
               "//\n"
               "// Per-circuit STATIC voicing for the NAM Amp tone stack (spec\n"
               "// spc-1796771454993-89799): three characteristic RBJ bands (0 bass,\n"
               "// 1 mid, 2 treble) reduced once from each circuit's closed-form\n"
               "// model. The runtime pot law is ASYMMETRIC and piecewise: below noon the\n"
               "// band gain interpolates 0 -> downGainDb, above noon 0 -> upGainDb\n"
               "// (v the knob position 0..10; noon = 5 => both gains contribute 0 =>\n"
               "// identity bands => transparent by construction). The per-side gains\n"
               "// come from separate least-squares fits against each extreme's actual\n"
               "// anchored movement. STATIC is an intentional approximation of the\n"
               "// FITTED exact-ratio character; see openwiki/systems/\n"
               "// amphead-tonestack.md. Inactive pots (2-pot circuits) carry\n"
               "// downGainDb/upGainDb 0 (identity band).\n"
               "#ifndef AMPHEAD_STATIC_CIRCUITS_H\n"
               "#define AMPHEAD_STATIC_CIRCUITS_H\n"
               "\n"
               "#include <cstdint>\n"
               "\n"
               "namespace t3k::amphead {\n"
               "\n"
               "struct StaticBandRow {\n"
               "  const char* id;\n"
               "  uint8_t type[3];      // 0 = LowShelf, 1 = Bell, 2 = HighShelf\n"
               "  float freqHz[3];\n"
               "  float q[3];\n"
               "  float downGainDb[3];  // band gain at v=0 (below-noon extreme)\n"
               "  float upGainDb[3];    // band gain at v=10 (above-noon extreme)\n"
               "};\n"
               "\n"
               "static const StaticBandRow kStaticBands[] = {\n");
  for (const auto& cs : table) {
    std::fprintf(f, "  {\"%s\", {%d,%d,%d}, {%.4ff,%.4ff,%.4ff}, {%.4ff,%.4ff,%.4ff}, "
                    "{%.4ff,%.4ff,%.4ff}, {%.4ff,%.4ff,%.4ff}},  // %s\n",
                 cs.id.c_str(), cs.bands[0].type, cs.bands[1].type, cs.bands[2].type,
                 cs.bands[0].freq, cs.bands[1].freq, cs.bands[2].freq, cs.bands[0].q,
                 cs.bands[1].q, cs.bands[2].q, cs.bands[0].downGainDb, cs.bands[1].downGainDb,
                 cs.bands[2].downGainDb, cs.bands[0].upGainDb, cs.bands[1].upGainDb,
                 cs.bands[2].upGainDb, cs.id.c_str());
  }
  std::fprintf(f, "};\n\n}  // namespace t3k::amphead\n\n#endif  // AMPHEAD_STATIC_CIRCUITS_H\n");
  std::fclose(f);
}

// Per-pot diagnostics for --dump mode: the reduced band plus the fitted vs
// static numbers at the pot's characteristic probe and at three region
// frequencies, so reduction quality can be eyeballed per pot.
void dumpPot(const CircuitStatic& cs, int pot) {
  double charFreq[3];
  charFreqsFor(cs, charFreq);
  CircCoeffs noon{}, lo{}, hi{};
  computeCircuit(cs.id.c_str(), 0.5, 0.5, 0.5, noon);
  double pots[3] = {0.5, 0.5, 0.5};
  pots[pot] = 0.0;
  computeCircuit(cs.id.c_str(), pots[0], pots[1], pots[2], lo);
  pots[pot] = 1.0;
  computeCircuit(cs.id.c_str(), pots[0], pots[1], pots[2], hi);
  const StaticBand& b = cs.bands[pot];
  std::printf("  pot %d band: type=%d f=%.0f q=%.2f down=%+.2f up=%+.2f\n", pot, b.type,
              b.freq, b.q, b.downGainDb, b.upGainDb);
  std::printf("    %8s %9s %9s | %9s %9s\n", "fd", "fit@0", "fit@10", "stat@0", "stat@10");
  // Log grid over the pot's region plus the characteristic probe, sorted.
  std::vector<double> fs;
  for (int i = 0; i < 7; ++i) {
    const double t = (double)i / 6.0;
    fs.push_back(kRegionLo[pot] * std::pow(kRegionHi[pot] / kRegionLo[pot], t));
  }
  fs.push_back(charFreq[pot]);
  std::sort(fs.begin(), fs.end());
  for (double fd : fs) {
    std::array<double, 3> v0{5, 5, 5}, v1{5, 5, 5};
    v0[pot] = 0.0;
    v1[pot] = 10.0;
    std::printf("    %8.0f %+9.2f %+9.2f | %+9.2f %+9.2f%s\n", fd,
                fittedDevDb(lo, noon, fd), fittedDevDb(hi, noon, fd),
                staticDb(cs, v0.data(), fd), staticDb(cs, v1.data(), fd),
                fd == charFreq[pot] ? "  <- char" : "");
  }
}

}  // namespace

int main(int argc, char** argv) {
  const bool dumpMode = argc > 2 && std::string(argv[1]) == "--dump";
  const std::string dumpId = dumpMode ? argv[2] : std::string();
  std::vector<CircuitStatic> table;
  table.reserve(35);
  for (const char* id : kCircuitIds) {
    CircuitStatic cs = reduceCircuit(id);
    trimCornerStack(cs);
    table.push_back(cs);
  }

  if (dumpMode) {
    for (const auto& cs : table) {
      if (cs.id != dumpId)
        continue;
      ValResult r = validate(cs);
      std::printf("== dump %s: worst %.2f dB, char %.2f dB, signs %d/%d ==\n", cs.id.c_str(),
                  r.worstErr, r.worstCharErr, r.signAgree, r.signChecks);
      const int mask = maskOf(cs.id);
      for (int pot = 0; pot < 3; ++pot)
        if (mask & (1 << pot))
          dumpPot(cs, pot);
    }
    return 0;
  }

  // Validation report.
  std::printf("== static voicing reduction + fitted-character validation (fs=%.0f) ==\n",
              kSampleRate);
  std::printf("%-8s %-58s %-34s %6s  %s\n", "circuit", "bands (type/f/q/down/up)",
              "fitted-vs-static", "signs", "worst where");
  double globalWorst = 0.0, globalCharWorst = 0.0;
  int signTotal = 0, signAgreeTotal = 0;
  std::vector<std::string> poorCircuits;
  for (const auto& cs : table) {
    ValResult r = validate(cs);
    char bands[128];
    std::string b;
    for (int k = 0; k < 3; ++k) {
      if (std::abs(cs.bands[k].downGainDb) < 1e-9 &&
          std::abs(cs.bands[k].upGainDb) < 1e-9) {
        b += "--                  ";
        continue;
      }
      const char* tn = cs.bands[k].type == kLowShelf   ? "LS"
                       : cs.bands[k].type == kBell     ? "BL"
                                                        : "HS";
      char tmp[40];
      std::snprintf(tmp, sizeof(tmp), "%s%5.0f/%.1f/%+5.1f/%+5.1f ", tn, cs.bands[k].freq,
                    cs.bands[k].q, cs.bands[k].downGainDb, cs.bands[k].upGainDb);
      b += tmp;
    }
    std::snprintf(bands, sizeof(bands), "%s", b.c_str());
    std::printf("%-8s %-58s worst %5.2f dB char %5.2f dB  %2d/%2d  %s\n", cs.id.c_str(),
                bands, r.worstErr, r.worstCharErr, r.signAgree, r.signChecks,
                r.worstWhere.c_str());
    globalWorst = std::max(globalWorst, r.worstErr);
    globalCharWorst = std::max(globalCharWorst, r.worstCharErr);
    signTotal += r.signChecks;
    signAgreeTotal += r.signAgree;
    if (r.signAgree < r.signChecks || r.worstCharErr > 6.0)
      poorCircuits.push_back(cs.id + " (char " + std::to_string(r.worstCharErr) + " dB, signs " +
                             std::to_string(r.signAgree) + "/" + std::to_string(r.signChecks) + ")");
    (void)bands;
  }
  std::printf("\nglobal worst err %.2f dB; global worst characteristic-probe err %.2f dB; "
              "direction signs %d/%d\n",
              globalWorst, globalCharWorst, signAgreeTotal, signTotal);
  if (!poorCircuits.empty()) {
    std::printf("circuits flagged (direction mismatch or char-probe err > 6 dB):\n");
    for (const auto& p : poorCircuits)
      std::printf("  %s\n", p.c_str());
  }

  writeHeader(table, "plugin/src/effects/amphead/AmpHeadStaticCircuits.h");
  std::printf("\nwrote plugin/src/effects/amphead/AmpHeadStaticCircuits.h\n");
  (void)argc;
  (void)argv;
  return 0;
}