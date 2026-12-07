#include "EchoBoost.h"

#include <algorithm>
#include <cmath>

void EchoBoost::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // Re-derive the per-sample coefficients from the stored params on every
  // prepare (same discipline as Imperator/Timotheos/Overdrive/TapeEcho):
  // a freshly-added block lands prepared-and-enabled BEFORE any setBlockParam
  // write, and without this its derived state (trim laws, load selector,
  // curve scale, shelf state, one-pole coefficients) would sit at the header
  // member inits -- bypassed input LPF, wrong load, wrong shelf -- until the
  // first knob write primed it. Re-deriving here also keeps the sample-rate
  // dependent coefficients (aIn_/aLp_/aVol_/aMorph_) correct after a rate
  // change.
  setParams(params_);
  reset();
}

void EchoBoost::reset() {
  for (auto& ch : chans_) ch = ChannelState{};
}

void EchoBoost::setCircuit(const Circuit& c) {
  circuit_ = c;
  setParams(params_);
}

void EchoBoost::setParams(const Params& params) {
  // House clamping law: stored values never escape their clamps, even if a
  // caller hands us something wild.
  params_ = params;
  params_.volume = juce::jlimit(0.0, 1.0, params.volume);
  params_.mode = juce::jlimit(0.0, static_cast<double>(kNumToneModes - 1), params.mode);
  params_.inputTrim = juce::jlimit(0.0, 1.0, params.inputTrim);
  params_.outputTrim = juce::jlimit(0.0, 1.0, params.outputTrim);
  params_.trimLink = params.trimLink >= 0.5 ? 1.0 : 0.0;
  params_.outputLoad =
      juce::jlimit(0.0, static_cast<double>(kNumLoads - 1), params.outputLoad);

  const Circuit& c = circuit_;
  // Trim span: +/-12 dB around the stored midpoint (0.5 = 0 dB).
  inTrimLin_ = static_cast<float>(std::pow(10.0, (params_.inputTrim - 0.5) * 24.0 / 20.0));
  const double outPos = params_.trimLink >= 0.5 ? 1.0 - params_.inputTrim
                                                : params_.outputTrim;
  outTrimLin_ = static_cast<float>(std::pow(10.0, (outPos - 0.5) * 24.0 / 20.0));

  volTarget_ = static_cast<float>(params_.volume);

  // Output-load selector: "none" is a light downstream tap (kept finite so
  // the divider never reaches exactly unity). The divider itself is NOT
  // precomputed here: the pot's source impedance moves with the knob, so the
  // engine combines load and rSrcOut(vol) per sample.
  loadOhm_ = static_cast<float>(params_.outputLoad < 0.5
                                    ? c.load68k
                                    : (params_.outputLoad < 1.5 ? c.load1M : 1.0e7));

  // Degeneration plateau K0 = 1 + gm * rSourceDeg.
  const double k0 = 1.0 + c.gm * c.rSourceDeg;
  kUnbypassed_ = static_cast<float>(k0);

  // Transfer-law scale: the law is id = curveScale * ((1 + v/vBias)^m - 1),
  // whose slope at rest is curveScale * m / vBias = gm BY CONSTRUCTION (the
  // bias point: small signals see constant gm, there is no cusp at v = 0).
  curveScale_ = static_cast<float>(c.gm * c.vBias / c.mExp);

  // Sample-rate dependent one-pole coefficients for the increment forms
  // used below (y += a*(x - y)): a = 1 - exp(-2*pi*hz/sr), i.e. dt/tau with
  // tau = 1/(2*pi*hz).
  const auto pole = [sr = sampleRate_](double hz) {
    return static_cast<float>(1.0 - std::exp(-2.0 * M_PI * hz / sr));
  };

  // Tone-mode shelf targets, TWO-POLE. The real source network is
  // 1/k(s) = (1 + s*tau) / (K0 + s*tau): a zero at the bypass corner and a
  // pole at K0 x the corner (12.2 kHz Bright / 27.4 kHz Mid -- the second is
  // above Nyquist at 48 kHz, which is fine for a one-pole). Closed form
  //   vEff = x/K0 + (1 - 1/K0) * HP(x),  HP = one-pole high-pass at K0*fz
  // is the same thing as the lagged blend below with the lag running at the
  // POLE frequency: x/K0 + (1 - 1/K0)*(x - LP(x)) = x - (1 - 1/K0)*LP(x).
  // NOTE: the house increment-form one-pole places the POLE at the matched-z
  // K0*fz exactly and keeps the DC plateau at 1/K0 exactly; the shelf's ZERO
  // (and the approach to the HF plateau) is correspondingly warped relative
  // to the continuous prototype -- inherent to one-pole idiom at pole
  // frequencies near sr/4, and the reason the mode lift is measured above the
  // corner rather than at it. Bright (mode 0) and Mid (mode 1) both reach the
  // SAME HF plateau (gain 1) and differ only in the lift's onset; Dark
  // (mode 2) leaves the source unbypassed: flat 1/K0, no lift.
  const double invK = 1.0 / k0;
  if (params_.mode < 0.5) {
    shelfHfTarget_ = 1.0f;
    shelfLfTarget_ = static_cast<float>(invK) - 1.0f;  // negative: LF sits at 1/K0
    aShelf_ = pole(k0 * 1860.0);  // pole at K0 * corner (two-pole shelf)
  } else if (params_.mode < 1.5) {
    shelfHfTarget_ = 1.0f;
    shelfLfTarget_ = static_cast<float>(invK) - 1.0f;
    aShelf_ = pole(k0 * 4170.0);
  } else {
    shelfHfTarget_ = static_cast<float>(invK);
    shelfLfTarget_ = 0.0f;
    aShelf_ = 0.0f;  // unused in Dark; keep the state pinned below
  }

  // The coupling HPF uses the DC-blocker form y = a*(yPrev + x - xPrev),
  // whose coefficient is the decay itself: a = exp(-2*pi*hz/sr).
  aIn_ = static_cast<float>(std::exp(-2.0 * M_PI * c.inputHpfHz / sampleRate_));
  aLp_ = pole(c.inputLpfHz);
  // Volume smoothing ~100 ms: the steep CCW end of the bridged law would zip
  // otherwise.
  aVol_ = static_cast<float>(std::exp(-1.0 / (0.1 * sampleRate_)));
  // Mode-change morph ~30 ms (the shelf coefficients glide, no click).
  aMorph_ = static_cast<float>(std::exp(-1.0 / (0.03 * sampleRate_)));

  // Re-derive everything that depends on the constants.
  shelfHf_ = shelfHfTarget_;
  shelfLf_ = shelfLfTarget_;
}

void EchoBoost::setLane(int lane) { lane_ = lane; }

void EchoBoost::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  if (numSamples <= 0) return;

  const Circuit& c = circuit_;
  const float gm = static_cast<float>(c.gm);
  const float rd = static_cast<float>(c.rDrain);
  const float mk = static_cast<float>(c.makeup);
  const float mExp = static_cast<float>(c.mExp);
  const float vBias = static_cast<float>(c.vBias);
  const float curveScale = curveScale_;
  const float volPk = static_cast<float>(c.volPeakPos);
  const float taper = static_cast<float>(c.volTaperExp);
  const float rSccw = static_cast<float>(c.rSrcOutCcw);
  const float rSpk = static_cast<float>(c.rSrcOutPk);
  const float rScw = static_cast<float>(c.rSrcOutCw);
  const float ldCouple = static_cast<float>(c.drainLoadCouple);
  const float drainCeil = static_cast<float>(c.drainSwingCeil);
  const float hpCcw = static_cast<float>(c.outputHpCcwHz);
  const float hpCw = static_cast<float>(c.outputHpCwHz);
  const float loadOhm = loadOhm_;
  const float inTrim = inTrimLin_;
  const float outTrim = outTrimLin_;
  const float aIn = aIn_, aLp = aLp_, aShelf = aShelf_, aVol = aVol_, aMorph = aMorph_;
  const float shelfHfT = shelfHfTarget_, shelfLfT = shelfLfTarget_;
  const float invOneMinusVolPk = 1.0f / (1.0f - volPk);

  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  for (int ch = 0; ch < numChannels; ++ch) {
    float* x = buffer.getWritePointer(ch);
    ChannelState& st = chans_[static_cast<size_t>(ch)];

    // Volume-coupled output HP corner: the coefficient is precomputed once
    // per 16-sample chunk from the smoothed knob position (audio thread, zero
    // allocation -- the corner glides with the knob instead of tracking it
    // per-sample, like the volume smoothing cadence).
    float aOutHp = 1.0f;
    const auto refreshOutHp = [&]() {
      const float hpHz = hpCw + (hpCcw - hpCw) *
                                    (1.0f - juce::jlimit(0.0f, 1.0f, st.volSm));
      aOutHp = std::exp(-2.0f * M_PI * hpHz / static_cast<float>(sampleRate_));
    };
    refreshOutHp();

    for (int i = 0; i < numSamples; ++i) {
      if ((i & 15) == 0)
        refreshOutHp();

      // Input trim, then the coupling HPF (one-pole DC blocker form).
      float v = x[i] * inTrim;
      const float hpfY = aIn * (st.hpfPrevY + v - st.hpfPrevIn);
      st.hpfPrevIn = v;
      st.hpfPrevY = hpfY;
      v = hpfY;

      // Input HF corner (the main tonal ingredient of the front end).
      st.lpfY += aLp * (v - st.lpfY);
      const float vg = st.lpfY;

      // Degeneration shelf, TWO-POLE: the lag runs at the shelf's POLE
      // (K0 x corner), and the blend vEff = vg - (1 - 1/K0)*lag is the
      // closed form x/K0 + (1 - 1/K0)*HP(x) with HP the high-pass counterpart
      // of that lag. This is the gate voltage the DEVICE sees.
      st.shelfY += aShelf * (vg - st.shelfY);
      // Mode morph: glide the shelf coefficients (click-free mode switch).
      shelfHf_ += aMorph * (shelfHfT - shelfHf_);
      shelfLf_ += aMorph * (shelfLfT - shelfLf_);
      const float vEff = shelfHf_ * vg + shelfLf_ * st.shelfY;

      // The JFET transfer law -- the ONLY nonlinearity -- evaluated around a
      // BIAS point: id = curveScale * ((1 + v/vBias)^m - 1). At rest u = 1,
      // so the slope is curveScale*m/vBias = gm exactly (constant-gm
      // small-signal, no cusp); u is clamped at 0 (cutoff) and the "-1" makes
      // the curve AC-zero at rest. curveScale is precomputed in setParams.
      const float u = 1.0f + vEff / vBias;
      float curve;
      if (u <= 0.0f) {
        curve = -curveScale;  // cutoff: the device passes nothing
      } else {
        curve = curveScale * (std::pow(u, mExp) - 1.0f);
      }

      // Degeneration suppresses the GENERATED distortion a SECOND time: the
      // excess over the small-signal slope (curve - gm*v) is low-passed by
      // the SAME source network (the shelf's lag) before it is re-added. The
      // linear path is left untouched. (Single-application degeneration is
      // structurally ~20*log10(K0) too rich in harmonics.)
      const float dist = curve - gm * vEff;
      st.distY += aShelf * (dist - st.distY);
      const float idOut = gm * vEff + shelfHf_ * dist + shelfLf_ * st.distY;

      // Volume smoothing, then the bridged pot's NON-monotonic law on a
      // TAPERED normalized position: p = (volSm/volPk)^taper (taper > 1 makes
      // the mid-rotation fall-off steeper, like a real pot's control law),
      // then quartic gamma peaking exactly at p = 1 -- silence at p = 0,
      // gentle fallback toward CW. volSm is exponentially smoothed toward a
      // clamped target, so it cannot go negative; the max() only guards pow's
      // domain.
      st.volSm += aVol * (volTarget_ - st.volSm);
      const float p = std::pow(std::max(0.0f, st.volSm / volPk), taper);
      const float p2 = p * p;
      const float volLaw = p2 * p2 * std::exp(4.0f * (1.0f - p));

      // Volume/load coupling: the pot's source impedance moves with the knob
      // (piecewise-linear CCW -> peak -> CW envelope), and a heavy load pulls
      // the EFFECTIVE drain impedance down with it -- so both the delivered
      // level and the clipping onset move with volume position + load
      // selection, like the real output network.
      const float volSmClamped = juce::jlimit(0.0f, 1.0f, st.volSm);
      const float rSrcOut = volSmClamped <= volPk
                                ? rSccw + (rSpk - rSccw) * (volSmClamped / volPk)
                                : rSpk + (rScw - rSpk) * ((volSmClamped - volPk) * invOneMinusVolPk);
      const float loadDiv = loadOhm / (loadOhm + rSrcOut);
      const float rdEff = rd * (1.0f - ldCouple * (1.0f - loadDiv));

      // Drain: common-source inversion into the (volume/load-coupled) drain
      // impedance, then the SOFT headroom ceiling -- beyond drainSwingCeil the
      // swing compresses as ceil + (|y| - ceil)/(1 + (|y| - ceil)/span)
      // (C1 at the knee, slope -> 0), giving the real stage's top-of-range
      // compression instead of a float hard clip. The knee span is half the
      // ceiling (own derivation).
      float y = -idOut * rdEff;
      const float ay = std::fabs(y);
      if (ay > drainCeil) {
        const float over = ay - drainCeil;
        const float span = 0.5f * drainCeil;
        const float compressed = drainCeil + over / (1.0f + over / span);
        y = y < 0.0f ? -compressed : compressed;
      }
      y *= volLaw;

      // Output coupling HP (corner tracks the smoothed volume; coefficient
      // precomputed per chunk above), then trim, load divider, makeup.
      const float hpOutY = aOutHp * (st.hpfOutY + y - st.hpfOutPrevIn);
      st.hpfOutPrevIn = y;
      st.hpfOutY = hpOutY;

      x[i] = hpOutY * outTrim * loadDiv * mk;
    }
  }
}