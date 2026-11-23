#pragma once

// Amp-head tone-stack circuits: the 39 real amp-head transfer-function
// topologies. Each circuit is an LTI filter H(s) = N(s)/D(s) whose
// coefficients depend on the potentiometer positions; the tone-stack block
// bilinear-transforms the s-domain coefficients into a direct-form IIR for
// real-time processing (zero latency, zero allocation).
//
// A 3-pot circuit maps its controls to (bass, mid, treb); a 2-pot circuit
// maps to (bass, treb) and ignores mid. All positions are normalized 0..1.

// H(s) coefficients in ascending powers of s:
//   N(s) = num[0] + num[1]*s + ... ;  D(s) = den[0] + den[1]*s + ...
struct CircCoeffs {
  double num[8];
  double den[8];
  int n;  // coefficient count (order + 1), 2..8
};

// Potentiometer tapers.
// taperLog: true exponential (audio) taper, p(x) = (b^x - 1)/(b - 1) with
// b = ((1-p)/p)^2 so the midpoint sits at percentage p of the pot.
// x = normalized pot position 0..1; p = midpoint percentage (0.05..0.35).
double taperLinear(double x);
double taperLog(double p, double x);
double taperRevLog(double p, double x);

// One coefficient function per circuit.
CircCoeffs computeFtmb(double bass, double mid, double treb);
CircCoeffs computeFtb(double bass, double mid, double treb);
CircCoeffs computeBassman5F6A(double bass, double mid, double treb);
CircCoeffs computeBrownface(double bass, double mid, double treb);
CircCoeffs computeDeluxe5E3Bright(double bass, double mid, double treb);
CircCoeffs computeDeluxe5E3Normal(double bass, double mid, double treb);
CircCoeffs computeTwin5D8(double bass, double mid, double treb);
CircCoeffs computePrinceton5E2(double bass, double mid, double treb);
CircCoeffs computePrinceton5F2A(double bass, double mid, double treb);
CircCoeffs computeProJunior(double bass, double mid, double treb);
CircCoeffs computeBandmaster6G7(double bass, double mid, double treb);
CircCoeffs computeESeries(double bass, double mid, double treb);
CircCoeffs computeMars(double bass, double mid, double treb);
CircCoeffs computeVxChime(double bass, double mid, double treb);
CircCoeffs computeHwtt(double bass, double mid, double treb);
CircCoeffs computeHwcp(double bass, double mid, double treb);
CircCoeffs computeDmbj(double bass, double mid, double treb);
CircCoeffs computeDmbr(double bass, double mid, double treb);
CircCoeffs computeBlackstarHT5(double bass, double mid, double treb);
CircCoeffs computeBoneRay(double bass, double mid, double treb);
CircCoeffs computeCrate(double bass, double mid, double treb);
CircCoeffs computeDrZ(double bass, double mid, double treb);
CircCoeffs computeAria(double bass, double mid, double treb);
CircCoeffs computeBench(double bass, double mid, double treb);
CircCoeffs computeFramusMidControl(double bass, double mid, double treb);
CircCoeffs computeSovtekMIG60(double bass, double mid, double treb);
CircCoeffs computeSovtekMIG100H(double bass, double mid, double treb);
CircCoeffs computeTilt(double bass, double mid, double treb);
CircCoeffs computeConsole73(double bass, double mid, double treb);
CircCoeffs computeB45(double bass, double mid, double treb);
CircCoeffs computeBpex(double bass, double mid, double treb);
CircCoeffs computeSlo(double bass, double mid, double treb);
CircCoeffs computeBgn(double bass, double mid, double treb);
CircCoeffs computeAd15(double bass, double mid, double treb);
CircCoeffs computePrincetonAA1164(double bass, double mid, double treb);
CircCoeffs computeDc30(double bass, double mid, double treb);
CircCoeffs computeP50(double bass, double mid, double treb);
CircCoeffs computeRect(double bass, double mid, double treb);
CircCoeffs computeSvt(double bass, double mid, double treb);

// Dispatcher by table id string ("ftmb", "brwn", ...). Returns false for an
// unknown id (out is left untouched).
bool computeCircuit(const char* id, double bass, double mid, double treb,
                    CircCoeffs& out);
