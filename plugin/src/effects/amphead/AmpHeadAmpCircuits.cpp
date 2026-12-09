#include "effects/amphead/AmpHeadAmpCircuits.h"
#include <cmath>
#include <cstring>


// Potentiometer tapers.
//
// taperLog: true exponential (audio) taper — the wiper position of a log pot:
// p(x) = (b^x - 1) / (b - 1), with base b chosen so the midpoint (x = 0.5)
// sits at percentage `p` of the pot: b = ((1-p)/p)^2.  x = normalized pot
// position 0..1.
double taperLinear(double x) { return x; }

double taperLog(double p, double x) {
  const double r = (1.0 - p) / p;
  const double b = r * r;
  return (std::pow(b, x) - 1.0) / (b - 1.0);
}

double taperRevLog(double p, double x) {
  // Mirror of the A taper.
  return 1.0 - taperLog(p, 1.0 - x);
}

// Degenerate-corner guard (see computeCircuit below). In the all-pots-min
// corner the log tapers collapse the wiper-to-rail pot sections to exactly
// zero, which makes the ENTIRE numerator polynomial identically zero in some
// model topologies (a mapping artifact of the model equations: every
// numerator monomial carries a wiper section; sibling circuits stay finite
// but attenuated there, -14..-38 dB). computeCircuit detects the all-zero
// numerator and re-evaluates once with each near-zero pot position floored at
// kDegeneratePotFloor. The guard fires ONLY at the enumerated degenerate
// sets (5^3 census x 39 ids), so off-corner results are byte-identical to
// the raw closed forms.

// Floor for the degenerate-corner guard. A numerics choice, NOT a voicing
// choice: the anchored corner shape is epsilon-invariant over [1e-6, 0.05]
// (it converges to the dark-limit shape), and 1e-3 keeps the re-evaluated
// coefficients well-conditioned.
constexpr double kDegeneratePotFloor = 1e-3;


namespace {

bool dispatchCircuit(const char* id, double bass, double mid,
                     double treb, CircCoeffs& out) {

  if (!std::strcmp(id, "ftmb")) { out = computeFtmb(bass, mid, treb); return true; }
  if (!std::strcmp(id, "ftb")) { out = computeFtb(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5f6a")) { out = computeBassman5F6A(bass, mid, treb); return true; }
  if (!std::strcmp(id, "brwn")) { out = computeBrownface(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5e3b")) { out = computeDeluxe5E3Bright(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5e3n")) { out = computeDeluxe5E3Normal(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5d8")) { out = computeTwin5D8(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5e2")) { out = computePrinceton5E2(bass, mid, treb); return true; }
  if (!std::strcmp(id, "5f2a")) { out = computePrinceton5F2A(bass, mid, treb); return true; }
  if (!std::strcmp(id, "fpjr")) { out = computeProJunior(bass, mid, treb); return true; }
  if (!std::strcmp(id, "6g7")) { out = computeBandmaster6G7(bass, mid, treb); return true; }
  if (!std::strcmp(id, "eser")) { out = computeESeries(bass, mid, treb); return true; }
  if (!std::strcmp(id, "mars")) { out = computeMars(bass, mid, treb); return true; }
  if (!std::strcmp(id, "b45")) { out = computeB45(bass, mid, treb); return true; }
  if (!std::strcmp(id, "bpex")) { out = computeBpex(bass, mid, treb); return true; }
  if (!std::strcmp(id, "slo")) { out = computeSlo(bass, mid, treb); return true; }
  if (!std::strcmp(id, "bgn")) { out = computeBgn(bass, mid, treb); return true; }
  if (!std::strcmp(id, "ad15")) { out = computeAd15(bass, mid, treb); return true; }
  if (!std::strcmp(id, "prn")) { out = computePrincetonAA1164(bass, mid, treb); return true; }
  if (!std::strcmp(id, "dc30")) { out = computeDc30(bass, mid, treb); return true; }
  if (!std::strcmp(id, "p50")) { out = computeP50(bass, mid, treb); return true; }
  if (!std::strcmp(id, "rect")) { out = computeRect(bass, mid, treb); return true; }
  if (!std::strcmp(id, "svt")) { out = computeSvt(bass, mid, treb); return true; }
  if (!std::strcmp(id, "vox")) { out = computeVxChime(bass, mid, treb); return true; }
  if (!std::strcmp(id, "hwtt")) { out = computeHwtt(bass, mid, treb); return true; }
  if (!std::strcmp(id, "hwcp")) { out = computeHwcp(bass, mid, treb); return true; }
  if (!std::strcmp(id, "dmbj")) { out = computeDmbj(bass, mid, treb); return true; }
  if (!std::strcmp(id, "dmbr")) { out = computeDmbr(bass, mid, treb); return true; }
  if (!std::strcmp(id, "bht5")) { out = computeBlackstarHT5(bass, mid, treb); return true; }
  if (!std::strcmp(id, "bone")) { out = computeBoneRay(bass, mid, treb); return true; }
  if (!std::strcmp(id, "crte")) { out = computeCrate(bass, mid, treb); return true; }
  if (!std::strcmp(id, "drz")) { out = computeDrZ(bass, mid, treb); return true; }
  if (!std::strcmp(id, "aria")) { out = computeAria(bass, mid, treb); return true; }
  if (!std::strcmp(id, "bnch")) { out = computeBench(bass, mid, treb); return true; }
  if (!std::strcmp(id, "fram")) { out = computeFramusMidControl(bass, mid, treb); return true; }
  if (!std::strcmp(id, "mig60")) { out = computeSovtekMIG60(bass, mid, treb); return true; }
  if (!std::strcmp(id, "mig100h")) { out = computeSovtekMIG100H(bass, mid, treb); return true; }
  if (!std::strcmp(id, "tilt")) { out = computeTilt(bass, mid, treb); return true; }
  if (!std::strcmp(id, "neve")) { out = computeConsole73(bass, mid, treb); return true; }
  return false;
}

}  // namespace


bool computeCircuit(const char* id, double bass, double mid,
                    double treb, CircCoeffs& out) {
  if (!dispatchCircuit(id, bass, mid, treb, out))
    return false;
  // Degenerate-corner guard (rationale in the header comment above):
  // if the numerator collapsed to all-exactly-zero, floor every pot
  // position below the floor and re-evaluate ONCE. The `< floor` form
  // (not `== 0`) also covers a nonzero-but-tiny pot whose taper still
  // collapses to exactly 0 in floating point. If the re-evaluation is
  // still all-zero (census-proven: no current circuit does), leave it.
  bool numAllZero = true;
  for (int i = 0; i < out.n; ++i) {
    if (out.num[i] != 0.0) {
      numAllZero = false;
      break;
    }
  }
  if (!numAllZero)
    return true;
  if (bass < kDegeneratePotFloor)
    bass = kDegeneratePotFloor;
  if (mid < kDegeneratePotFloor)
    mid = kDegeneratePotFloor;
  if (treb < kDegeneratePotFloor)
    treb = kDegeneratePotFloor;
  dispatchCircuit(id, bass, mid, treb, out);
  return true;
}
