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


bool computeCircuit(const char* id, double bass, double mid,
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
