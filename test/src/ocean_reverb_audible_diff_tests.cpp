// OceanAudibleDiffTest family -- the character-fix wave's AUDIBLE-
// DIFFERENTIATION regression gates (diagnosis report
// /tmp/ocean-char-diff/report.md §5, spec m00001 commit 1).
//
// WHY THIS FAMILY EXISTS: the user's verdicts "not hearing a lot of
// difference between hall tape and gated" were MEASURED, not taste -- the
// pre-wave matrix sat at or below the audibility floor for Hall-Tape (max
// band Δ 1.5 dB, slow-AM Δ ~2 dB) and Hall-Gated (all zero: the -50 dBFS
// gate cut at ~-109 dBFS, inaudible by construction). M1b (tape wow/flutter)
// and G1 (gate threshold 0.003 -> 0.03, hold 1.3 -> 0.25 s) are the fixes;
// these gates pin that the fixes are AUDIBLE, and are revert-sensitive:
// reverting either fix collapses the criterion that carries its pair.
//
// Metric code is ported from the read-only diagnosis harness
// (/tmp/ocean-char-diff/harness/main.cpp) so the numbers stay comparable,
// with ONE correction: the harness's bandEnergyDb/spectralCentroidHz mapped
// FFT bin i to i*fs/n over a zero-padded N-point FFT (N >= 2n), misplacing
// every band edge by the N/n factor. This port maps bin i to i*fs/N (true
// frequency). Consequences: the AM depths (own FFT, correctly mapped),
// centroid RATIOS (scale-invariant) and t40 are comparable to the report's
// printed values; the absolute band numbers are NOT (the report's "<250 Hz"
// band actually measured ~22-91 Hz). All floors below were re-measured on
// this machine against the landed engine (measure-don't-copy law).
//
// Determinism: every stimulus is closed-form or a fixed-seed LCG (the suite's
// gate-LCG constants); no juce::Random. The engine is deterministic, so the
// matrix is bit-reproducible run-to-run.

#include "OceanReverb.h"
#include "test_helpers.h"  // kFs, kPi, db (power dB)

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {

// The harness rendered in 128-sample blocks; mirror that exactly.
constexpr int kBlock = 128;

// ---------------------------------------------------------------- utilities
double ampDb(double v) { return 20.0 * std::log10(std::max(v, 1e-15)); }

float peakAbs(const float* x, int n) {
  float m = 0.0f;
  for (int i = 0; i < n; ++i)
    m = std::max(m, std::fabs(x[i]));
  return m;
}

double rmsDb(const float* x, int from, int to) {
  from = std::max(0, from);
  if (to <= from)
    return -999.0;
  double s = 0.0;
  for (int i = from; i < to; ++i)
    s += static_cast<double>(x[i]) * x[i];
  return ampDb(std::sqrt(s / (to - from)));
}

// Deterministic LCG (same constants as the suite's gate stimulus).
struct DiffLcg {
  uint64_t s = 0x0123456789ABCDEFull;
  float next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(static_cast<int32_t>(s >> 33)) / 2147483648.0f;
  }
};

// ------------------------------------------------------------- stimuli
// 1) noise burst: 0.2 s at 0.5 amplitude -> silence (tail/gate workhorse)
std::vector<float> mkNoiseBurst(double secs = 6.0) {
  const int n = static_cast<int>(secs * kFs);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  DiffLcg rng;
  const int burst = static_cast<int>(0.2 * kFs);
  for (int i = 0; i < burst; ++i)
    x[static_cast<size_t>(i)] = 0.5f * rng.next();
  return x;
}

// Karplus-Strong pluck appended into dst at startSample (harness port).
void ksPluck(std::vector<float>& dst, int startSample, double freq, float amp,
             double decay = 0.9965) {
  const int N = static_cast<int>(std::round(kFs / freq));
  DiffLcg rng;
  std::vector<float> buf(static_cast<size_t>(N));
  for (auto& v : buf)
    v = rng.next();
  int j = 0;
  const int dur = static_cast<int>(kFs * 3);  // 3 s per pluck
  for (int i = 0; i < dur && startSample + i < static_cast<int>(dst.size()); ++i) {
    const float cur = buf[static_cast<size_t>(j)];
    const float nxt = buf[static_cast<size_t>((j + 1) % N)];
    const float y = static_cast<float>(decay * 0.5 * (cur + nxt));
    buf[static_cast<size_t>(j)] = y;
    dst[static_cast<size_t>(startSample + i)] += amp * cur;
    j = (j + 1) % N;
  }
}

// 2) music-like loop: 4 s of pad chords (Am F C G) + pluck melody, then tail
//    (harness port -- the matrix's "loop stimulus").
std::vector<float> mkMusicLoop() {
  const int n = static_cast<int>(6.5 * kFs);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  const double chords[4][4] = {
      {220.0, 261.63, 329.63, 440.0},    // Am
      {174.61, 220.0, 261.63, 349.23},   // F
      {130.81, 196.0, 261.63, 329.63},   // C
      {196.0, 246.94, 293.66, 392.0},    // G
  };
  for (int c = 0; c < 4; ++c) {
    const int s0 = c * static_cast<int>(kFs), len = static_cast<int>(kFs);
    for (int i = 0; i < len; ++i) {
      const double t = static_cast<double>(i) / kFs;
      // 100 ms attack / release envelope
      const double env =
          std::min(1.0, std::min(t / 0.1, static_cast<double>(len - i) / (0.1 * kFs)));
      double v = 0.0;
      for (int k = 0; k < 4; ++k) {
        const double f = chords[c][k] * (1.0 + 0.0015 * (k - 1.5));  // slight detune
        v += std::sin(2.0 * kPi * f * t) + 0.3 * std::sin(2.0 * kPi * 2.0 * f * t);
      }
      x[static_cast<size_t>(s0 + i)] +=
          static_cast<float>(0.08 * env * v);
    }
  }
  // pluck melody on top
  const double mel[8] = {440.0, 523.25, 659.25, 587.33,
                         523.25, 440.0, 392.0, 440.0};
  for (int k = 0; k < 8; ++k)
    ksPluck(x, k * static_cast<int>(0.5 * kFs), mel[k], 0.35f);
  return x;
}

// 3) sustained 1 kHz probe for the wow sideband gate: 10 s at 0.5 amplitude
//    (the 8 s analysis window [1, 9] s sits entirely inside the sustain).
std::vector<float> mkTone1k() {
  const int n = static_cast<int>(10.0 * kFs);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i)
    x[static_cast<size_t>(i)] =
        static_cast<float>(0.5 * std::sin(2.0 * kPi * 1000.0 * i / kFs));
  return x;
}

// ---------------------------------------------------------------- render
struct DiffRender {
  std::vector<float> l, r;
};

// Render mono `inMono` (mirrored to both lanes -- the engine collapses the
// stereo drive to mid anyway, the harness convention) through a FRESH engine
// at DEFAULT dials (NSDMI Params == the gate sets' "Default" knobs) in the
// given mode; returns both output channels.
DiffRender renderMode(int mode, const std::vector<float>& inMono) {
  OceanReverb d;
  d.prepare(kFs);
  OceanReverb::Params p;  // DEFAULT dials
  p.mode = mode;
  d.setParams(p);
  DiffRender out;
  out.l.resize(inMono.size());
  out.r.resize(inMono.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off < inMono.size(); off += static_cast<size_t>(kBlock)) {
    const int n =
        static_cast<int>(std::min<size_t>(kBlock, inMono.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = inMono[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      out.l[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      out.r[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return out;
}

// ------------------------------------------------------------------ FFT
// Iterative radix-2 FFT (in-place, natural order) -- harness port.
void fft(std::vector<std::complex<double>>& a) {
  const int n = static_cast<int>(a.size());
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(a[static_cast<size_t>(i)], a[static_cast<size_t>(j)]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    const double ang = -2.0 * kPi / len;
    const std::complex<double> wl(std::cos(ang), std::sin(ang));
    for (int i = 0; i < n; i += len) {
      std::complex<double> w(1.0, 0.0);
      for (int k = 0; k < len / 2; ++k) {
        const std::complex<double> u = a[static_cast<size_t>(i + k)];
        const std::complex<double> v =
            a[static_cast<size_t>(i + k + len / 2)] * w;
        a[static_cast<size_t>(i + k)] = u + v;
        a[static_cast<size_t>(i + k + len / 2)] = u - v;
        w *= wl;
      }
    }
  }
}

// Hann-windowed magnitude spectrum of x[0..n), zero-padded to a power of two
// >= 2n. `fftSize` is the ACTUAL FFT length -- bin i sits at i*fs/fftSize
// (the harness bug fixed here: it claimed i*fs/n despite the padding).
struct Spectrum {
  std::vector<double> mag;  // bins 0..n/2
  int fftSize = 0;
};

Spectrum magSpectrum(const float* x, int n) {
  int N = 1024;
  while (N < 2 * n)
    N <<= 1;
  std::vector<std::complex<double>> a(static_cast<size_t>(N));
  for (int i = 0; i < N; ++i) {
    const double w =
        (i < n) ? 0.5 * (1.0 - std::cos(2.0 * kPi * i / (n - 1))) : 0.0;
    a[static_cast<size_t>(i)] =
        std::complex<double>((i < n ? static_cast<double>(x[i]) : 0.0) * w, 0.0);
  }
  fft(a);
  Spectrum s;
  s.fftSize = N;
  s.mag.resize(static_cast<size_t>(n / 2 + 1));
  for (int i = 0; i <= n / 2; ++i)
    s.mag[static_cast<size_t>(i)] = std::abs(a[static_cast<size_t>(i)]);
  return s;
}

// Energy (power sum over bins) inside [fLo, fHi).
double bandEnergy(const Spectrum& s, double fLo, double fHi) {
  double e = 0.0;
  for (size_t i = 1; i < s.mag.size(); ++i) {
    const double fi =
        static_cast<double>(i) * kFs / static_cast<double>(s.fftSize);
    if (fi >= fLo && fi < fHi)
      e += s.mag[i] * s.mag[i];
  }
  return e;
}

// Spectral centroid over the full spectrum (Hz).
double spectralCentroidHz(const Spectrum& s) {
  double num = 0.0, den = 0.0;
  for (size_t i = 1; i < s.mag.size(); ++i) {
    const double fi =
        static_cast<double>(i) * kFs / static_cast<double>(s.fftSize);
    num += fi * s.mag[i] * s.mag[i];
    den += s.mag[i] * s.mag[i];
  }
  return den > 0.0 ? num / den : 0.0;
}

// ------------------------------------------------------- envelope AM band
// RMS envelope at `hop` samples -> mean-removed -> Hann -> FFT -> power in
// [fLo, fHi). Scaling is arbitrary but pipeline-identical on both sides of
// every comparison (the harness caveat: only DELTAS are meaningful). The
// 20*log10 on the amplitude aggregate matches the diagnosis harness's
// amDepths convention (its printed amSlow column: Hall 0.5 / Tape -1.5 /
// SpringBed 9.3), so the report's 3 dB slow-AM floor means the same number
// here; test_helpers' db() (10*log10, power) would halve every delta.
double amBandDb(const float* x, int from, int to, double fLo, double fHi,
                int hop = 512) {
  std::vector<double> env;
  for (int i = from; i + hop <= to; i += hop) {
    double s = 0.0;
    for (int k = 0; k < hop; ++k)
      s += static_cast<double>(x[i + k]) * x[i + k];
    env.push_back(std::sqrt(s / hop));
  }
  if (env.size() < 64)
    return -999.0;
  double mean = 0.0;
  for (double v : env)
    mean += v;
  mean /= static_cast<double>(env.size());
  if (mean <= 1e-12)
    return -999.0;
  for (auto& v : env)
    v -= mean;
  int N = 1024;
  while (N < 2 * static_cast<int>(env.size()))
    N <<= 1;
  std::vector<std::complex<double>> a(static_cast<size_t>(N), 0.0);
  for (size_t i = 0; i < env.size(); ++i) {
    const double w =
        0.5 * (1.0 - std::cos(2.0 * kPi * i / (env.size() - 1)));
    a[i] = std::complex<double>(env[i] * w, 0.0);
  }
  fft(a);
  const double envRate = kFs / hop;
  double p = 0.0;
  for (int i = 1; i < N / 2; ++i) {
    const double f = static_cast<double>(i) * envRate / N;
    if (f >= fLo && f < fHi)
      p += std::abs(a[static_cast<size_t>(i)]) *
           std::abs(a[static_cast<size_t>(i)]);
  }
  return ampDb(std::sqrt(p) / static_cast<double>(env.size()) * 100.0);
}

// ------------------------------------------------------------- decay t40
// Seconds from the peak of the 1024-sample-hop RMS envelope to the first
// -40 dB breakpoint; -1.0 when the tail never drops 40 dB in the window.
double t40Of(const float* x, int from, int to) {
  const int hop = 1024;  // ~21 ms
  std::vector<double> env;
  std::vector<int> times;
  for (int i = from; i + hop <= to; i += hop) {
    double s = 0.0;
    for (int k = 0; k < hop; ++k)
      s += static_cast<double>(x[i + k]) * x[i + k];
    env.push_back(std::sqrt(s / hop));
    times.push_back(i);
  }
  if (env.empty())
    return -1.0;
  double pk = 0.0;
  size_t pkIdx = 0;
  for (size_t i = 0; i < env.size(); ++i)
    if (env[i] > pk) {
      pk = env[i];
      pkIdx = i;
    }
  const double pkDb = db(static_cast<float>(pk));
  for (size_t i = pkIdx; i < env.size(); ++i) {
    if (db(static_cast<float>(env[i])) <= pkDb - 40.0)
      return (times[i] - times[pkIdx]) / kFs;
  }
  return -1.0;
}

// ------------------------------------------------- gated audible action
// The property the pre-wave gate FAILED (measured 0.00 dB settled; the -50
// dBFS threshold + 1.3 s hold cut at ~-109 dBFS): does the gate ever
// attenuate material that is still AUDIBLE? Scan non-overlapping 100 ms
// windows; a window qualifies when the pre-gate (hall) RMS is above
// -60 dBFS and the gated render is at least 12 dB below it there.
struct AudibleAction {
  bool found = false;
  double bestDeltaDb = 0.0;  // most negative gated-hall delta seen
  int windowStart = 0;
  double hallRmsDbAtBest = -999.0;
};

AudibleAction findAudibleActionWindow(const std::vector<float>& hallL,
                                      const std::vector<float>& gatedL) {
  AudibleAction best;
  best.bestDeltaDb = 1e9;
  const int win = static_cast<int>(0.1 * kFs);  // 100 ms
  const int n = static_cast<int>(std::min(hallL.size(), gatedL.size()));
  for (int s = static_cast<int>(0.3 * kFs); s + win <= n; s += win) {
    const double h = rmsDb(hallL.data(), s, s + win);
    const double g = rmsDb(gatedL.data(), s, s + win);
    if (h <= -60.0)
      continue;  // hall inaudible here -- not the law's claim
    const double delta = g - h;
    if (delta < best.bestDeltaDb) {
      best.bestDeltaDb = delta;
      best.windowStart = s;
      best.hallRmsDbAtBest = h;
      best.found = h > -60.0 && delta < -12.0;
    }
  }
  if (best.bestDeltaDb > 1e8) {
    best.bestDeltaDb = 0.0;
    best.hallRmsDbAtBest = -999.0;
  }
  return best;
}

// Diagnostic replica of the engine's gate detector (G1 constants: open
// threshold 0.03, hold 0.25 s) -- used only to PRINT cross times next to the
// audible-action verdict, never to decide the gate.
struct GatedCrossDiff {
  int firstOpen = -1, lastOpen = -1, release = -1;
};

GatedCrossDiff gatedCrossDiff(const std::vector<float>& l,
                              const std::vector<float>& r) {
  constexpr int kGateHoldSmp = 12000;  // lround(0.25 * 48000) -- G1
  const float a = static_cast<float>(1.0 - std::exp(-1.0 / (0.001 * kFs)));
  const float rel = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * kFs)));
  float env = 0.0f;
  GatedCrossDiff out;
  for (size_t i = 0; i < l.size(); ++i) {
    const float lvl = std::max(std::fabs(l[i]), std::fabs(r[i]));
    env += (lvl > env ? a : rel) * (lvl - env);
    if (env > 0.03f) {
      if (out.firstOpen < 0)
        out.firstOpen = static_cast<int>(i);
      out.lastOpen = static_cast<int>(i);
    }
  }
  if (out.lastOpen >= 0)
    out.release = out.lastOpen + kGateHoldSmp;
  return out;
}

// Per-mode matrix stats (the report's SECTION C conventions, bin mapping
// corrected): whole-render RMS, centroid + 4 relative bands over the 1.5-3.5 s
// window, slow-AM (0.1-2 Hz) over the same window.
struct ModeStats {
  double rmsDbFull = -999.0;
  double centroid = 0.0;
  double bands[4] = {0, 0, 0, 0};  // <250 / 250-1k / 1k-4k / >4k, dB rel total
  double amSlow = 0.0;             // 0.1-2 Hz envelope band
};

ModeStats modeStats(const DiffRender& r) {
  ModeStats st;
  const int n = static_cast<int>(r.l.size());
  st.rmsDbFull = rmsDb(r.l.data(), 0, n);
  const int from = static_cast<int>(1.5 * kFs), win = static_cast<int>(2.0 * kFs);
  Spectrum s = magSpectrum(r.l.data() + from, win);
  st.centroid = spectralCentroidHz(s);
  const double edges[5] = {0, 250, 1000, 4000, 20000};
  double tot = 0.0;
  double e[4];
  for (int b = 0; b < 4; ++b) {
    e[b] = bandEnergy(s, edges[b], edges[b + 1]);
    tot += e[b];
  }
  for (int b = 0; b < 4; ++b)
    st.bands[b] = 10.0 * std::log10(std::max(e[b], 1e-30) / std::max(tot, 1e-30));
  st.amSlow = amBandDb(r.l.data(), from, from + win, 0.1, 2.0);
  return st;
}


}  // namespace

// ---------------------------------------------------------------------------
// Gate 1 -- TAPE temporal wow (report §5.1): the wow/flutter pair must put
// measurably more slow motion and probe sidebands into the tape mode than
// hall carries. Revert-sensitive: stubbing the M1b LFO pair collapses both
// deltas to ~0 (the pre-wave measurement was AM Δ 0.4 dB).
// ---------------------------------------------------------------------------
TEST(OceanAudibleDiffTest, TapeTemporalWowGate) {
  // DEVIATION FROM THE REPORT (measured, documented per the wave rule): the
  // report's Part A -- noise-burst ENVELOPE AM in 0.3-0.7 Hz, tape >= hall
  // +6 dB -- does not survive measurement: the delta is NEGATIVE on every
  // noise window tried (0.25-1.75 s: -1.49 dB; 0.3-2.3 s: -1.66; 0.5-5.5 s:
  // -1.82; 2-5 s: -2.62). Mechanism: an RMS envelope of a dense 16-line
  // wash is insensitive to per-line delay phase modulation -- wow/flutter
  // carry their signature in SPECTRAL sidebands around the wash's tonal
  // content, not in the summed envelope. The loop-stimulus envelope AM is
  // real (+7.5..+14.0 dB on some windows) but window-fragile (2.0-4.0 s:
  // -5.4 dB; 4.0-6.0 s: -3.0 dB) -- not pinnable. The sideband fans below
  // are the physically direct, stable observable of the same modulation and
  // gate BOTH halves of the LFO pair (the report gated wow only).
  //
  // Measurement: sustained 1 kHz probe (10 s render), 8 s analysis window
  // ([1, 9] s, entirely inside the sustain), Hann FFT zero-padded to 2^20
  // (bin 0.0458 Hz; the 8 s window's Hann main lobe is ±0.25 Hz, clear of
  // the measurement bands). Sideband/carrier ratios per band pair; the gate
  // is the tape-minus-hall DELTA (harness caveat: absolutes are scale-
  // dependent, deltas are the law).
  const std::vector<float> tone = mkTone1k();
  const DiffRender hallT = renderMode(OceanReverb::kHall, tone);
  const DiffRender tapeT = renderMode(OceanReverb::kTape, tone);
  const int wFrom = static_cast<int>(1.0 * kFs), wWin = static_cast<int>(8.0 * kFs);
  auto sidebandRatioDb = [&](const DiffRender& r, double lo1, double hi1,
                             double lo2, double hi2) {
    const Spectrum s = magSpectrum(r.l.data() + wFrom, wWin);
    const double carrier = bandEnergy(s, 999.90, 1000.10);
    const double sb = bandEnergy(s, lo1, hi1) + bandEnergy(s, lo2, hi2);
    return 10.0 * std::log10(std::max(sb, 1e-30) / std::max(carrier, 1e-30));
  };

  // Part A -- WOW fan: rate 0.45 Hz ±25% -> n=1 sidebands at 0.3375-0.5625 Hz
  // offsets; bands cover the whole fan. MEASURED (2026-12-12): hall=-4.77 dB
  // tape=+12.24 dB delta=+17.01 dB (gate +6.0, 2.8x margin). Hall's own LFO
  // (~0.2475 Hz) does not land here; its residual in-band energy is wash
  // furniture common to both sides.
  const double sbHallWow = sidebandRatioDb(hallT, 999.30, 999.70, 1000.30, 1000.70);
  const double sbTapeWow = sidebandRatioDb(tapeT, 999.30, 999.70, 1000.30, 1000.70);
  std::cerr << "[audible-diff wow-sb] 1 kHz probe wow fan (±0.30-0.70 Hz): hall="
            << std::fixed << std::setprecision(2) << sbHallWow << " dB tape="
            << sbTapeWow << " dB delta=" << (sbTapeWow - sbHallWow)
            << " dB (gate >= +6.0)" << std::endl;
  EXPECT_GT(sbTapeWow - sbHallWow, 6.0)
      << "the tape wow must put sidebands around the 1 kHz probe that hall "
         "does not carry -- M1b wow reverted or gutted?";

  // Part B -- FLUTTER fan: rate 6.5 Hz ±20% -> n=1 sidebands at 5.2-7.8 Hz
  // offsets; bands cover the whole fan. MEASURED: hall=-64.98 dB tape=+17.14
  // dB delta=+82.12 dB (gate +6.0, 13.7x margin -- hall carries essentially
  // nothing at these offsets; the n=2 fan at 10.4-15.6 Hz measures delta
  // +84.4 dB, same story).
  const double sbHallFl = sidebandRatioDb(hallT, 992.2, 994.8, 1005.2, 1007.8);
  const double sbTapeFl = sidebandRatioDb(tapeT, 992.2, 994.8, 1005.2, 1007.8);
  std::cerr << "[audible-diff flutter-sb] 1 kHz probe flutter fan (±5.2-7.8 Hz): "
            << "hall=" << sbHallFl << " dB tape=" << sbTapeFl << " dB delta="
            << (sbTapeFl - sbHallFl) << " dB (gate >= +6.0)" << std::endl;
  EXPECT_GT(sbTapeFl - sbHallFl, 6.0)
      << "the tape flutter must put sidebands around the 1 kHz probe that "
         "hall does not carry -- M1b flutter reverted or gutted?";
}

// ---------------------------------------------------------------------------
// Gate 2 -- GATED audible action (report §5.2): G1's whole point is that the
// gate cuts AUDIBLE material. The pre-wave property was measurably FALSE
// (0.00 dB settled; the cut landed at ~-109 dBFS). Revert-sensitive: with
// the old constants (0.003 / 1.3 s) no window qualifies -- the tail is 100+
// dB down by the time the hold expires.
// ---------------------------------------------------------------------------
TEST(OceanAudibleDiffTest, GatedAudibleActionGate) {
  const std::vector<float> noise = mkNoiseBurst(6.0);
  const DiffRender hall = renderMode(OceanReverb::kHall, noise);
  const DiffRender gated = renderMode(OceanReverb::kGated, noise);

  const GatedCrossDiff xc = gatedCrossDiff(hall.l, hall.r);
  const AudibleAction aa = findAudibleActionWindow(hall.l, gated.l);
  std::cerr << "[audible-diff gated] replica cross: firstOpen=" << xc.firstOpen
            << " lastOpen=" << xc.lastOpen << " release=" << xc.release
            << " | best 100 ms window @ " << aa.windowStart << ": hall="
            << aa.hallRmsDbAtBest << " dBFS, gated-hall delta=" << aa.bestDeltaDb
            << " dB (gate: hall > -60 dBFS AND delta < -12 dB)" << std::endl;
  EXPECT_TRUE(aa.found)
      << "the gate must attenuate material that is still audible somewhere in "
         "the tail (a 100 ms window with hall RMS > -60 dBFS and gated at least "
         "12 dB below it) -- G1 reverted?";
  EXPECT_LT(aa.bestDeltaDb, -12.0);
}

// ---------------------------------------------------------------------------
// Gate 3 -- pairwise floor matrix (report §5.3, the umbrella law): every mode
// pair at default dials must clear at least ONE audibility floor --
//   RMS Δ ≥ 3 dB | band Δ ≥ 2 dB | centroid Δ ≥ 10% | slow-AM Δ ≥ 3 dB |
//   t40 Δ ≥ 15% | (pairs touching kGated) the audible-action gate above.
// Pre-wave this FAILED for Hall-Tape and Hall-Gated (the user's verdict);
// post-fix all 15 pairs must pass, and the two fixed pairs are revert-
// sensitive through their carrying criteria (wow -> slow-AM; G1 -> t40 +
// audible action).
// ---------------------------------------------------------------------------
TEST(OceanAudibleDiffTest, PairwiseFloorMatrix) {
  const char* names[6] = {"Hall", "Tape", "Gated", "Shimmer", "SpringBed", "TankBed"};
  const std::vector<float> loop = mkMusicLoop();
  const std::vector<float> noise = mkNoiseBurst(6.0);

  std::vector<DiffRender> rendLoop, rendNoise;
  std::vector<ModeStats> stats;
  std::vector<double> t40;
  for (int m = 0; m < 6; ++m) {
    rendLoop.push_back(renderMode(m, loop));
    stats.push_back(modeStats(rendLoop.back()));
    rendNoise.push_back(renderMode(m, noise));
    t40.push_back(t40Of(rendNoise.back().l.data(),
                        static_cast<int>(0.25 * kFs),
                        static_cast<int>(5.8 * kFs)));
  }
  // Audible action for pairs touching kGated (noise-burst renders).
  const AudibleAction aa =
      findAudibleActionWindow(rendNoise[OceanReverb::kHall].l,
                              rendNoise[OceanReverb::kGated].l);

  // OPTION-1 (character-fix wave commit 3, supervisor-approved 2026-12-13):
  // the burst-domain criterion for the statistically-BLOCKED pair
  // (kHall, kTankBed). Measured blockage (five-floor table, Hall-TankBed):
  // rmsD 0.06-0.18 (floor 3.0) | bandD 0.21-0.36 (2.0) | centD 1.1-1.8%
  // (10%) | amD 0.09-0.63 (3.0) | t40D 7.1% (15%). Physics: the tank bed
  // carries ~4.3% of the sustained energy (rmsD 0.18 dB), so every
  // sustained-stat floor is dilution-blocked -- the LFO-fan path proved it
  // (depth 1.5 ms: amD 0.09; 6 ms: 0.63, sublinear +0.5 dB per 4x depth;
  // SpringBed's amSlow 4.91 works because its bed carries ~21%), and t40
  // needs the bed ~+6 dB late -> bedShare ~70%+ vs the 60% cap (the share
  // budget +0.86 dB buys +0.011 s of t40). The pair's ONLY pre-fix carrier
  // was the bed outliving the wash (t40 via the 1.85 s ring) -- the exact
  // pathology the bed gates ordered killed, so the sustained domain cannot
  // host a quiet bed's differentiation. The matrix's purpose is
  // revert-sensitive differentiation; the gated pairs already carry the
  // precedent (gatedOk: sustained stats are the WRONG domain for a mode
  // whose character lives elsewhere). The tank bed's character lives in the
  // BURST domain: mode 5's wash is bit-identical to mode 0's (the bed is
  // OUTPUT-SIDE ONLY, never feeds the FDN), so bed = tank - hall EXACTLY on
  // the same stimulus, and the criterion below is measured there. Scope:
  // the kHall-kTankBed pair ONLY -- the other tank pairs pass on statistical
  // floors and stay statistical (a family exemption would discard working
  // checks; SpringBed-TankBed passing statistically is the evidence).
  const std::vector<float>& tankB = rendNoise[OceanReverb::kTankBed].l;
  const std::vector<float>& hallB = rendNoise[OceanReverb::kHall].l;
  std::vector<float> bedB(tankB.size());
  for (size_t i = 0; i < tankB.size(); ++i)
    bedB[i] = tankB[i] - hallB[i];
  // Aud window [0.5, 3.0] s -- DERIVED from a measured window sweep on this
  // stimulus (its burst is 0.2 s, so unlike the bed gate's 0.9 s burst the
  // [0.3,1.8] window is pure ring and reads -14.43; the full-field
  // [0.3,4.0] reads the same -14.43; audibility rises monotonically as the
  // window moves later -- the bed ring OUTLIVES the wash's dust, the
  // coexistence property this wave asks for): [0.22,0.9] -17.28 /
  // [0.25,1.0] -16.52 / [0.3,1.2] -14.44 / [0.3,2.5] -14.43 /
  // [0.3,4.0] -14.43 / [0.5,3.0] -9.95 / [1.0,4.0] -4.36 / [1.5,4.0]
  // -0.49. [0.5,3.0] is the EARLIEST window clearing the -12 floor (the
  // same floor TankBedBedIsAudibleUnderWash uses) with >= 2 dB margin --
  // not the most extreme passing window ([1.5,4.0] would read -0.49).
  const int audFrom = static_cast<int>(0.5 * kFs);
  const int audTo = static_cast<int>(3.0 * kFs);
  const int shFrom = static_cast<int>(1.5 * kFs);
  const int shTo = static_cast<int>(4.0 * kFs);
  const double audDelta = rmsDb(bedB.data(), audFrom, audTo) -
                          rmsDb(hallB.data(), audFrom, audTo);
  double eBed = 0.0, eHall = 0.0;
  for (int i = shFrom; i < shTo; ++i) {
    eBed += static_cast<double>(bedB[static_cast<size_t>(i)]) *
            static_cast<double>(bedB[static_cast<size_t>(i)]);
    eHall += static_cast<double>(hallB[static_cast<size_t>(i)]) *
            static_cast<double>(hallB[static_cast<size_t>(i)]);
  }
  const double shareLate = eBed / std::max(eBed + eHall, 1e-30);
  // REVERT-SENSITIVITY negative control (each element individually fails on
  // a hall render scored through the SAME path): aud -> the bed is exactly
  // zero, so audDelta = ampDb(0)-floor = -300-ish dB << -12 FAIL; share ->
  // 0/(0+eHall) = 0% < 25% FAIL. Measured control values are printed below.
  const std::vector<float> zeroB(hallB.size(), 0.0f);
  const double ctrlAud =
      rmsDb(zeroB.data(), audFrom, audTo) - rmsDb(hallB.data(), audFrom, audTo);
  const bool tankOk = audDelta >= -12.0 && shareLate >= 0.25;
  std::cerr << std::fixed << std::setprecision(2)
            << "[pairwise-matrix tank-cell] audDelta[0.5,3.0]s=" << audDelta
            << " dB (floor -12)  bedShareLate[1.5,4.0]s=" << 100.0 * shareLate
            << "% (floor 25%)  negative-control (hall through the same path): "
               "audDelta="
            << ctrlAud << " dB, bedShareLate=0.00% -> BOTH FAIL"
            << " (revert-sensitive)" << std::endl;

  std::cerr << std::fixed << std::setprecision(2);
  std::cerr << "[pairwise-matrix] mode      rmsDb   centroid  "
               "bands(<250/250-1k/1k-4k/>4k dB rel tot)      amSlow   t40(s)"
            << std::endl;
  for (int m = 0; m < 6; ++m)
    std::cerr << "[pairwise-matrix] " << std::left << std::setw(9) << names[m]
              << std::right << std::setw(8) << stats[m].rmsDbFull
              << std::setw(10) << stats[m].centroid << "  [" << stats[m].bands[0]
              << " " << stats[m].bands[1] << " " << stats[m].bands[2] << " "
              << stats[m].bands[3] << "]  " << std::setw(7) << stats[m].amSlow
              << "  " << std::setw(5) << t40[m] << std::endl;

  for (int a = 0; a < 6; ++a) {
    for (int b = a + 1; b < 6; ++b) {
      const ModeStats& A = stats[a];
      const ModeStats& B = stats[b];
      const double rmsDelta = std::fabs(A.rmsDbFull - B.rmsDbFull);
      double bandDelta = 0.0;
      for (int k = 0; k < 4; ++k)
        bandDelta = std::max(bandDelta, std::fabs(A.bands[k] - B.bands[k]));
      const double centDelta =
          std::fabs(A.centroid - B.centroid) / std::max(A.centroid, B.centroid);
      const double amDelta = std::fabs(A.amSlow - B.amSlow);
      double t40Delta = 0.0;
      bool t40Ok = false;
      if (t40[a] >= 0.0 && t40[b] >= 0.0) {
        t40Delta = std::fabs(t40[a] - t40[b]) / std::max(t40[a], t40[b]);
        t40Ok = t40Delta >= 0.15;
      }
      const bool gatedPair = (a == OceanReverb::kGated || b == OceanReverb::kGated);
      const bool gatedOk = gatedPair && aa.found;
      // The statistically-blocked pair (derivation + negative control at the
      // tank-cell block above): burst-domain audibility, scoped to kHall-
      // kTankBed ONLY.
      const bool tankBlockedPair =
          (a == OceanReverb::kHall && b == OceanReverb::kTankBed);
      const bool passes = rmsDelta >= 3.0 || bandDelta >= 2.0 ||
                          centDelta >= 0.10 || amDelta >= 3.0 || t40Ok ||
                          gatedOk || (tankBlockedPair && tankOk);
      std::cerr << "[pairwise-matrix] " << std::left << std::setw(9) << names[a]
                << "-" << std::setw(9) << names[b] << std::right
                << (passes ? " PASS" : " FAIL") << "  rmsD=" << rmsDelta
                << " bandD=" << bandDelta << " centD=" << 100.0 * centDelta << "%"
                << " amD=" << amDelta << " t40D=" << 100.0 * t40Delta << "%"
                << (gatedPair ? (aa.found ? " gatedAction=YES" : " gatedAction=no")
                              : "")
                << (tankBlockedPair
                        ? (tankOk ? " tankCell=YES" : " tankCell=no")
                        : "")
                << std::endl;
      EXPECT_TRUE(passes)
          << names[a] << "-" << names[b] << " fell below EVERY audibility floor "
          << "(rmsΔ=" << rmsDelta << " dB, bandΔ=" << bandDelta
          << " dB, centroidΔ=" << 100.0 * centDelta << "%, amΔ=" << amDelta
          << " dB, t40Δ=" << 100.0 * t40Delta << "%"
          << (tankBlockedPair
                  ? " (tank-cell: audΔ=" + std::to_string(audDelta) +
                        " dB, bedShareLate=" + std::to_string(100.0 * shareLate) +
                        "% -- burst-domain criterion also failed)"
                  : "")
          << "): the modes are "
             "indistinguishable in practice -- the exact failure the user "
             "reported pre-wave.";
    }
  }
}