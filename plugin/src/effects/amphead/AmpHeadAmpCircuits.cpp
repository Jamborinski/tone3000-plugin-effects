#include "effects/amphead/AmpHeadAmpCircuits.h"
#include <cstring>


namespace {
constexpr double kDzLo = 0.08;
constexpr double kDzHi = 0.06;
constexpr double kBreak = 0.60;

double taperLogP(double p, double x, double dzLo, double dzHi) {
  const double ar = 1.0 - dzLo - dzHi;
  if (x <= dzLo) return 0.0;
  if (x >= 1.0 - dzHi) return 1.0;
  const double im = (0.5 - dzLo) / ar;
  const double yb = p * kBreak / im;
  const double s1 = yb / kBreak;
  const double s2 = (1.0 - yb) / (1.0 - kBreak);
  const double t = (x - dzLo) / ar;
  return t < kBreak ? t * s1 : (t - kBreak) * s2 + yb;
}

}  // namespace

double taperLinear(double x) {
  if (x <= kDzLo) return 0.0;
  if (x >= 1.0 - kDzHi) return 1.0;
  return (x - kDzLo) / (1.0 - kDzLo - kDzHi);
}

double taperLog(double p, double x) { return taperLogP(p, x, kDzLo, kDzHi); }

double taperRevLog(double p, double x) {
  // Mirror of the A taper with the dead zones swapped.
  return 1.0 - taperLogP(p, 1.0 - x, kDzHi, kDzLo);
}


bool computeCircuit(const char* id, double bass, double mid,
                    double treb, CircCoeffs& out) {
  bool ok = false;
  if (!std::strcmp(id, "ftmb")) { out = computeFtmb(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "ftb")) { out = computeFtb(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5f6a")) { out = computeBassman5F6A(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "brwn")) { out = computeBrownface(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5e3b")) { out = computeDeluxe5E3Bright(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5e3n")) { out = computeDeluxe5E3Normal(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5d8")) { out = computeTwin5D8(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5e2")) { out = computePrinceton5E2(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "5f2a")) { out = computePrinceton5F2A(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "fpjr")) { out = computeProJunior(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "6g7")) { out = computeBandmaster6G7(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "eser")) { out = computeESeries(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "mars")) { out = computeMars(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "vox")) { out = computeVxChime(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "hwtt")) { out = computeHwtt(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "hwcp")) { out = computeHwcp(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "dmbj")) { out = computeDmbj(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "dmbr")) { out = computeDmbr(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "bht5")) { out = computeBlackstarHT5(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "bone")) { out = computeBoneRay(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "crte")) { out = computeCrate(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "drz")) { out = computeDrZ(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "aria")) { out = computeAria(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "bnch")) { out = computeBench(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "fram")) { out = computeFramusMidControl(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "mig60")) { out = computeSovtekMIG60(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "mig100h")) { out = computeSovtekMIG100H(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "tilt")) { out = computeTilt(bass, mid, treb); ok = true; }
  else if (!std::strcmp(id, "neve")) { out = computeConsole73(bass, mid, treb); ok = true; }
  if (!ok) return false;
  return true;
}
