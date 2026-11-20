#include "AmpHeadToneStack.h"
#include <cmath>
#include "AmpHeadAmpCircuits.h"

namespace {
// Bilinear-transform an s-domain transfer function (ascending powers of s)
// into z-domain coefficients for a direct-form-II transposed IIR.
// num/den have n entries (order n-1). Output: b[0..n-1], a[0..n-1] with
// a[0] == 1, in descending powers of z (coefficient of z^0 first).
template <int MaxN>
void bilinearToIir(const double* num, const double* den, int n, double sampleRate,
                   double* b, double* a) {
  const double w = 2.0 * sampleRate;  // s = w (z-1)/(z+1)
  // poly[k] = coefficients of (z-1)^k (z+1)^(n-1-k), ascending powers of z.
  double poly[MaxN][MaxN]{};
  for (int k = 0; k < n; ++k) {
    // Start from (z+1)^(n-1), then replace factors by (z-1) k times.
    // Compute directly: (z-1)^k (z+1)^(n-1-k) via convolution.
    double acc[MaxN]{};
    acc[0] = 1.0;  // polynomial 1
    int deg = 0;
    // Multiply by (z+1) (n-1-k) times.
    for (int i = 0; i < n - 1 - k; ++i) {
      for (int j = deg + 1; j >= 1; --j)
        acc[j] = acc[j - 1] + acc[j];
      acc[0] = acc[0];  // (z+1): c0' = c0, cj' = c_{j-1} + cj
      ++deg;
    }
    // Multiply by (z-1) k times.
    for (int i = 0; i < k; ++i) {
      for (int j = deg + 1; j >= 1; --j)
        acc[j] = acc[j - 1] - acc[j];
      acc[0] = -acc[0];
      ++deg;
    }
    for (int j = 0; j <= deg; ++j)
      poly[k][j] = acc[j];
  }
  // N(z) = sum_k num[k] w^k (z-1)^k (z+1)^(n-1-k), ascending powers of z.
  double nPoly[MaxN]{};
  double dPoly[MaxN]{};
  double wPow = 1.0;
  for (int k = 0; k < n; ++k) {
    for (int j = 0; j < n; ++j) {
      nPoly[j] += num[k] * wPow * poly[k][j];
      dPoly[j] += den[k] * wPow * poly[k][j];
    }
    wPow *= w;
  }
  // Convert to descending powers of z (z^0 first) and normalize by a0.
  const double a0 = dPoly[n - 1];  // coefficient of z^(n-1)
  for (int m = 0; m < n; ++m) {
    b[m] = nPoly[n - 1 - m] / a0;
    a[m] = dPoly[n - 1 - m] / a0;
  }
}

// Multiply two ascending-power polynomials (nA and nB coeffs -> nA+nB-1).
void polyMul(const double* A, int nA, const double* B, int nB, double* out) {
  std::fill(out, out + nA + nB - 1, 0.0);
  for (int i = 0; i < nA; ++i)
    for (int j = 0; j < nB; ++j)
      out[i + j] += A[i] * B[j];
}

// Practical stability test for a DF2 IIR: run an impulse through it; if the
// response stays bounded the filter is (almost certainly) stable. The
// relative-to-noon ratio inherits H_noon's zeros as poles, so a circuit with
// an RHP zero yields an unstable ratio and we fall back to the raw response.
bool impulseStable(const double* b, const double* a, int n, double& peak) {
  double d[16]{};
  peak = 0.0;
  for (int i = 0; i < 400; ++i) {
    const double x = (i == 0) ? 1.0 : 0.0;
    double w = x;
    for (int k = 1; k <= n; ++k)
      w -= a[k] * d[static_cast<size_t>(k - 1)];
    double y = b[0] * w;
    for (int k = 1; k <= n; ++k)
      y += b[k] * d[static_cast<size_t>(k - 1)];
    for (int k = n - 1; k >= 1; --k)
      d[static_cast<size_t>(k)] = d[static_cast<size_t>(k - 1)];
    d[0] = w;
    if (!std::isfinite(y))
      return false;
    peak = std::max(peak, std::abs(y));
  }
  return peak < 1e6;
}
}  // namespace

// The tone-stack library: "Generic" (the plain 3-band EQ) first, then the 29
// actual amp-head circuits. Order is the dropdown order.
const std::vector<AmpHeadToneStack::ToneStack>&
AmpHeadToneStack::allToneStacks() {
  static const std::vector<ToneStack> list{{
      {"generic", "Generic"},
      // American clean (TMB / TB tone-control layouts)
      {"ftmb", "TMB"},
      {"ftb", "TB"},
      // Vintage tweed / brownface era
      {"5f6a", "5F6-A"},
      {"brwn", "Brownface"},
      {"5e3b", "5E3 (Bright)"},
      {"5e3n", "5E3 (Normal)"},
      {"5d8", "5D8"},
      {"5e2", "5E2"},
      {"5f2a", "5F2-A"},
      {"fpjr", "Pro Junior"},
      {"6g7", "6G7"},
      {"eser", "E-Series"},
      // British heads
      {"mars", "Classic Brit"},
      {"vox", "Chime"},
      {"hwtt", "DR"},
      {"hwcp", "CP"},
      // Boutique
      {"dmbj", "Jazz"},
      {"dmbr", "Rock"},
      {"bone", "Bone Ray"},
      {"crte", "Crate"},
      {"drz", "Z-style"},
      {"aria", "Aria"},
      {"bnch", "Bench"},
      {"fram", "Mid-Control"},
      {"mig60", "MIG-60"},
      {"mig100h", "MIG-100H"},
      {"tilt", "Tilt"},
      {"neve", "1073"},
  }};
  return list;
}

const AmpHeadToneStack::ToneStack& AmpHeadToneStack::toneStack(int index) {
  const auto& list = allToneStacks();
  if (index < 0 || index >= (int)list.size())
    index = 0;
  return list[static_cast<size_t>(index)];
}

void AmpHeadToneStack::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  update();
  resetState();
}

bool AmpHeadToneStack::setBandGain(int band, float value0to10) {
  if (band < 0 || band >= kNumBands)
    return false;
  gains[static_cast<size_t>(band)] = juce::jlimit(0.0f, 10.0f, value0to10);
  update();
  return true;
}

float AmpHeadToneStack::getBandGain(int band) const {
  if (band < 0 || band >= kNumBands)
    return 5.0f;
  return gains[static_cast<size_t>(band)];
}

void AmpHeadToneStack::setStyle(int styleIndexIn) {
  int idx = styleIndexIn < 0 ? 0 : (styleIndexIn >= kNumStyles ? kNumStyles - 1 : styleIndexIn);
  if (idx == styleIndex)
    return;
  styleIndex = idx;
  update();
  resetState();
}

void AmpHeadToneStack::setPre(bool shouldBePre) {
  if (pre != shouldBePre)
    resetState();
  pre = shouldBePre;
}

void AmpHeadToneStack::setEnabled(bool shouldBeEnabled) {
  if (!enabled && shouldBeEnabled)
    resetState();
  enabled = shouldBeEnabled;
}

void AmpHeadToneStack::resetState() {
  for (auto& f : bands)
    f.resetState();
  std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);
}

void AmpHeadToneStack::update() {
  if (isGeneric(styleIndex))
    updateGeneric();
  else
    updateCircuit();
}

void AmpHeadToneStack::updateGeneric() {
  // Neutral 3-band EQ: the plain tone control the regular NAM block loads.
  static const struct {
    amphead::RbjType type;
    double freq, q, gainDb;
  } cfg[kNumBands] = {
      {amphead::RbjType::LowShelf, 100.0, 0.8, 9.0},
      {amphead::RbjType::Bell, 1000.0, 1.0, 10.0},
      {amphead::RbjType::HighShelf, 3500.0, 0.8, 10.0},
  };
  anyBandActive = false;
  for (int i = 0; i < kNumBands; ++i) {
    const float v = gains[static_cast<size_t>(i)];
    const double gainDb = (v - 5.0f) / 5.0f * cfg[i].gainDb;
    amphead::makeRbj(cfg[i].type, cfg[i].freq, gainDb, cfg[i].q, sampleRate,
                     bands[static_cast<size_t>(i)]);
    const bool active = std::abs(static_cast<float>(gainDb)) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyBandActive = anyBandActive || active;
  }
}

void AmpHeadToneStack::updateCircuit() {
  const ToneStack& ts = toneStack(styleIndex);
  const double pos[kNumBands] = {
      gains[0] / 10.0, gains[1] / 10.0, gains[2] / 10.0};
  CircCoeffs cur, noon;
  if (!computeCircuit(ts.id, pos[0], pos[1], pos[2], cur) ||
      !computeCircuit(ts.id, 0.5, 0.5, 0.5, noon)) {
    iirOrder = 0;
    return;
  }
  // Relative-to-noon EQ: E(s) = H_cur(s)/H_noon(s) = [N_cur·D_noon]/[D_cur·N_noon].
  // At noon E == 1 (flat, no EQ); moving a knob applies the deviation from the
  // amp's noon voice. No peak normalization — the raw deviation IS the EQ.
  double numE[2 * kMaxOrder]{};
  double denE[2 * kMaxOrder]{};
  polyMul(cur.num, cur.n, noon.den, noon.n, numE);
  polyMul(cur.den, cur.n, noon.num, noon.n, denE);
  const int nE = 2 * cur.n - 1;  // order 2(n-1) + 1 coeffs
  bilinearToIir<kMaxOrder>(numE, denE, nE, sampleRate, bCoeffs, aCoeffs);
  // Stability guard: if the ratio is unstable (H_noon has an RHP zero), fall
  // back to the raw circuit response — the amp's voice, not flat-centered.
  double peak = 0.0;
  if (!impulseStable(bCoeffs, aCoeffs, nE, peak)) {
    bilinearToIir<kMaxOrder>(cur.num, cur.den, cur.n, sampleRate, bCoeffs, aCoeffs);
    iirOrder = cur.n;
    return;
  }
  iirOrder = nE;
}

void AmpHeadToneStack::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);

  if (isGeneric(styleIndex)) {
    for (int b = 0; b < kNumBands; ++b) {
      if (!bandActive[static_cast<size_t>(b)])
        continue;
      auto& f = bands[static_cast<size_t>(b)];
      for (int ch = 0; ch < numChannels; ++ch) {
        auto* data = buffer.getWritePointer(ch);
        for (int i = 0; i < numSamples; ++i)
          data[i] = f.processSample(data[i], ch);
      }
    }
    return;
  }

  // Circuit IIR: direct-form-II delay line.
  //   w[n] = x[n] - sum_{k} a[k] w[n-k]
  //   y[n] = sum_{k} b[k] w[n-k]
  // y[n] contains b[0]*x[n] directly, so the path is zero-latency.
  const int order = iirOrder;
  if (order <= 0)
    return;
  const double* b = bCoeffs;
  const double* a = aCoeffs;
  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = buffer.getWritePointer(ch);
    double* d = wd[static_cast<size_t>(ch)];
    for (int i = 0; i < numSamples; ++i) {
      double wNow = data[i];
      for (int k = 1; k <= order; ++k)
        wNow -= a[k] * d[static_cast<size_t>(k - 1)];
      // Feedforward from the OLD delay line: d[k-1] still holds w[n-k].
      double y = b[0] * wNow;
      for (int k = 1; k <= order; ++k)
        y += b[k] * d[static_cast<size_t>(k - 1)];
      // Then commit w[n] into the line.
      for (int k = order - 1; k >= 1; --k)
        d[static_cast<size_t>(k)] = d[static_cast<size_t>(k - 1)];
      d[0] = wNow;
      data[i] = static_cast<float>(y);
    }
  }
}

juce::ValueTree AmpHeadToneStack::toValueTree() const {
  juce::ValueTree tree("AmpHeadToneStack");
  tree.setProperty("style", styleIndex, nullptr);
  tree.setProperty("pre", pre, nullptr);
  tree.setProperty("enabled", enabled, nullptr);
  for (int i = 0; i < kNumBands; ++i)
    tree.setProperty("gain" + juce::String(i), static_cast<double>(gains[static_cast<size_t>(i)]), nullptr);
  return tree;
}

void AmpHeadToneStack::restoreFromValueTree(const juce::ValueTree& tree) {
  styleIndex = 0;
  pre = false;
  enabled = true;
  for (int i = 0; i < kNumBands; ++i)
    gains[static_cast<size_t>(i)] = 5.0f;
  if (tree.isValid()) {
    styleIndex = static_cast<int>(tree.getProperty("style", 0));
    pre = static_cast<bool>(tree.getProperty("pre", false));
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    for (int i = 0; i < kNumBands; ++i)
      gains[static_cast<size_t>(i)] =
          static_cast<float>(tree.getProperty("gain" + juce::String(i), 5.0));
  }
  update();
  resetState();
}
