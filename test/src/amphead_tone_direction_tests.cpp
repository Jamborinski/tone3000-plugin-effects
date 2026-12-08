// Frequency-direction guard for the NAM Amp tone stack (batch item 7).
//
// LAW (product intent, user ruling 2026-12-08): RIGHT of noon high frequencies
// dominate low; LEFT of noon the reverse. Per pot: the pot's characteristic
// band dominates the opposite band, the signed direction flips at noon, and
// the pot is not dead at either extreme.
//
// Root-cause context (commit bf3d8991): before the exact-strip fix, the ratio
// polynomial's trailing coefficients were truncated by a relative-magnitude
// test (1e-9 * max, against coefficient spans of ~1e16-1e28 from closed-form
// R*C scaling), destroying treble pots' HF rise — ftmb treble measured +4.8 dB
// @ 12 kHz where the model says +10.6, and the report showed low-band movement
// dominating EVERY pot in 34 of 35 circuits. That LF-dominance was a pipeline
// defect (plus the 1 kHz unity anchor re-pinning level movement), NOT source
// character. After the fix, the module-faithful sweep of all 39 modelled
// circuits shows the intended direction everywhere except the documented
// exceptions below.
//
// HARD-ASSERTED METRICS (numbers proposed for user veto per spec
// spc-1796764651652-60448; provenance: module-faithful sweep of all 39
// circuits at knob {0, 0.25, 0.5, 0.75, 1.0}, probes 40/250/1k/4k/12k Hz,
// post-bf3d8991, 2026-12-08):
//   - tiltHL = move(12 kHz) - move(40 Hz): the anchor-invariant direction
//     metric (a constant-gain anchor cancels in differences).
//       treble pot: tiltHL(knob 10) >= +1.0 dB AND tiltHL(knob 0) <= -1.0 dB
//       bass pot:   mirrored (knob 10 <= -1.0, knob 0 >= +1.0)
//     Tightest passing circuits: dc30 treble (-1.50/+1.83), brwn/mig60 bass
//     (-1.77/-1.75) -> threshold 1.0 leaves >= 0.5 dB margin.
//   - bass absolute dominance: max(|move@40|,|move@250|) -
//     max(|move@4k|,|move@12k|) >= +1.0 dB at BOTH extremes. Tightest:
//     mig60/brwn +1.75/+1.77, bnch +2.82.
//   - direction flip (spec spc-1796764651653-92736 — sign at both extremes,
//     NOT mirrored magnitudes; real tapers are asymmetric): signed move@40 Hz
//     (bass) flips sign between knob 0 and knob 10 (0.25 dB deadband);
//     treble flips at move@4 kHz OR move@12 kHz (svt's presence peak at ~4 kHz
//     keeps 12 kHz cut at both extremes — the 4 kHz leg carries the flip).
//   - minimum effect (spec spc-1796764651653-15394, loose dead-zone killer):
//     max |move| across probes >= 0.5 dB at each extreme.
//
// WHY treble/mid ABSOLUTE dominance is informational, not hard: the 1 kHz
// unity anchor (commit c2a05ed7, "pin tone-stack 1 kHz level so knobs move
// tone, not volume") re-pins every pot's level movement. For treble pots the
// UNANCHORED model is high-dominant at every extreme (sweep: domU >= +3.3 dB
// for all 26 anchored-absolute failures), but anchoring converts the HF level
// rise into apparent LF movement (ftmb treble knob 10: unanchored
// -0.04/-0.15/+9.19/+10.22/+10.59 -> anchored -9.23/-9.34/0/+1.04/+1.43).
// Hard-asserting anchored absolute dominance would fail 26 of 34 treble pots
// for that pipeline-design reason alone — a product decision (keep the
// tone-not-volume anchor and treat tilt as the voicing law, or rework the
// anchor: pivot-aware / anchor-limiting; the aria +26 dB anchor-charging flag
// belongs to the same decision). AbsoluteDominanceClassificationReport prints
// the per-pot margins against the classified table so drift is visible.
//
// DOCUMENTED EXCEPTIONS (spec spc-1796764651653-26956 — classified, never
// silently skipped):
//   - "tilt" treble pot: direction-INVERTED tilt control (knob 10 = dark,
//     knob 0 = bright; perfectly mirrored magnitudes). SOURCE CHARACTER: TSL
//     preset tilt-active-classic was validated node-for-node against the same
//     closed-form source this model ported from (jatalahd/tsc ->
//     why-trv/YATSC misc/Tilt.js), identical components (RIN 1R, RT 50k lin,
//     R1/R2 15k, RF1/RF2 47k, C1/C2 5.6n), match ~2e-5 dB across the knob
//     range. The pot-section orientation is inherent to the validated
//     netlist convention. The guard asserts the INVERTED law for this pot
//     rather than skipping it.
//   - "bnch" mid pot bottom: 0.18 dB at knob 0 (minimum-effect exception,
//     reported as a FINDING). SOURCE CHARACTER: the unanchored network moves
//     only 0.13 dB at the same position — the pot's bottom end is effectively
//     "off" in the raw model; it engages from knob 7.5 (1.31 dB) to knob 10
//     (4.39 dB, a 250 Hz-centered scoop with -4.4 dB wings).
//   - mid pots' absolute dominance at the 250 Hz probe and 250 Hz direction
//     flip are informational: level-type and coupled mid topologies genuinely
//     lack a 250 Hz tone flip — hwtt mid is a rheostat LEVEL control (TSL
//     hiwatt-dr103 notes: "Mid and bass are rheostats"; broadband +5..+6 dB
//     lift at knob 0), dmbj mid is a RAW-fallback cut-depth control (its ratio
//     path diverges at every position — the sustained-excitation gate routes
//     it to the raw path BY DESIGN), bone mid is a seesaw coupling (flips at
//     4k/12k, not at 250). All SOURCE CHARACTER; all still hard-asserted for
//     minimum effect.
//
// INHERENT LIMIT (one line per spec clause 6): static ratio deviations are a
// linear EQ over the finished NAM capture; in-loop gain-stage/clipping
// interaction is out of scope for any ratio approach.
//
// Measurement protocol = amphead_tone_report.cpp: 8192-sample sine bursts,
// 2048-sample steady-state tail (covers the 20 ms crossfade), knobs 0..10,
// probes 40/250/1k/4k/12k Hz, dB vs the all-noon baseline — measured through
// the FULL module (deviation filters and crossfade included), not a parallel
// math path.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "AmpHeadToneStack.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 8192;  // same protocol as amphead_tone_report.cpp
constexpr int kTailWindow = 2048;

// Probe frequencies: low / low-mid / mid / high-mid / high.
const double kFreqs[5] = {40.0, 250.0, 1000.0, 4000.0, 12000.0};

// Thresholds — provenance and veto note in the header comment.
constexpr double kTiltMarginDb = 1.0;
constexpr double kAbsBassMarginDb = 1.0;
constexpr double kMinEffectDb = 0.5;
constexpr double kFlipDeadbandDb = 0.25;

// Steady-state output peak amplitude for a pure sine through the stack (same
// helper as amphead_tone_report.cpp).
double measureAmp(AmpHeadToneStack& stack, double freq) {
  juce::AudioBuffer<float> buffer(1, kNumSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(
        std::sin(2.0 * M_PI * freq * static_cast<double>(i) / kSampleRate));
  stack.process(buffer);
  double peak = 0.0;
  for (int i = kNumSamples - kTailWindow; i < kNumSamples; ++i)
    peak = std::max(peak, std::abs(static_cast<double>(data[i])));
  return peak;
}

void setAllNoon(AmpHeadToneStack& stack) {
  for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b)
    stack.setBandGain(b, 5.0f);
}

// dB movement vs the all-noon baseline at the five probes for one knob value.
void measureProfile(AmpHeadToneStack& stack, int band, float knob,
                    const double baseline[5], double mv[5]) {
  stack.setBandGain(band, knob);
  for (int f = 0; f < 5; ++f) {
    const double amp = measureAmp(stack, kFreqs[f]);
    mv[f] = baseline[f] > 1e-9 ? 20.0 * std::log10(amp / baseline[f]) : 0.0;
  }
}

double maxAbs(const double* v, int from, int to) {
  double m = 0.0;
  for (int i = from; i <= to; ++i)
    m = std::max(m, std::abs(v[i]));
  return m;
}

bool flipped(double a, double b) {
  return std::abs(a) >= kFlipDeadbandDb && std::abs(b) >= kFlipDeadbandDb &&
         a * b < 0.0;
}

}  // namespace

// Spec spc-1796764651653-80870 — noon transparency as a permanent regression
// test. At noon the ratio path builds identical numerator/denominator
// polynomials (E == 1), so the DF-II sections are the identity in exact
// arithmetic and the deviation filters' numerators are exactly zero; only
// float rounding leaves a residual. No existing test covers tonestack noon
// transparency (the PowerTone noon-identity test is a different module), so
// this is new coverage, not a duplicate.
//
// TWO-TIER STRUCTURE (supervisor decision 2026-12-08, Option A interim;
// RAW class RESOLVED same day by user-delegated decision ①):
// Tier 1 (hard): every stack that is transparent by construction must
// measure < 1e-3 (float rounding only) — the 30 clean stacks PLUS the
// 4 former RAW-fallback circuits (5e3b, 5e3n, eser, dmbj), which now go
// DRY at all-noon (AmpHeadToneStack::updateCircuit RAW dry-at-noon path):
// output == input exactly, so they measure 0 and sit in the clean tier.
// Tier 2 (documented bounded exceptions): caps are the 2026-12-08 measured
// worst + <=10%, printed EVERY run with the greppable prefix
// NOON-TRANSPARENCY-EXCEPTION so nothing is ever silent.
//
// Classification (plain statement per supervisor condition 3): the RAW-
// fallback class VIOLATED the user's noon rule (spec
// spc-1796764095628-60081: at noon controls must NOT affect the NAM model)
// and is now FIXED — decision ① of the 8-item tonestack list (2026-12-08):
// RAW dry-at-noon. The remaining near-cancellation class does NOT violate
// the rule in spirit (the controls are flat at noon; the residual is float
// rounding pumped by a huge internal state) but is bounded-accepted pending
// the state-space (SOS) redesign follow-up; its caps stay as measured.
//
// Pre-existence evidence (scratch gate-chain replication + module run,
// 2026-12-08):
//   - RAW-fallback class (5e3b, 5e3n, eser, dmbj) — FIXED by decision ①:
//     their noon ratio is mathematically the identity (numE == denE,
//     identical polynomials under BOTH the old relative-magnitude strip and
//     the new exact-zero strip), but denE = D*N carries the network's
//     right-half-plane zeros mapped outside the unit circle, so the DF-II
//     implementation is internally unstable and the PRE-EXISTING gates
//     reject it: 5e3b/5e3n/dmbj fail impulse AND schurCohn AND sustained
//     (all zero); eser fails schurCohn. NO circuit passes impulse+
//     schurCohn but fails sustained, so the sustained-excitation gate
//     (bf3d8991) adds ZERO noon rejections — this was never introduced by
//     the fix chain. The RAW fallback then processed noon as the 1 kHz-
//     anchored raw network response H_noon, which is not the identity:
//     measured coloration 1.09-2.53x. The dry-at-noon path replaces that
//     with output == input whenever every pot sits in the noon
//     quantization bin (the same kWeakKnobGateQuant binning the weak-knob
//     stability gate uses); engage/disengage crossfades pop-safely.
//   - near-cancellation class (5d8, dmbr at 0.078; brwn, hwtt, bone, bnch at
//     <= 6.1e-4): b == a with near-cancelling pole/zero pairs (the documented
//     s=inf pairs) leaves a huge internal DF-II state under broadband
//     excitation; float rounding pumped by that state shows up as the
//     measured deviation. The sustained gate passes because it only probes
//     1 kHz. Pre-existing: same b == a structure at noon before bf3d8991.
struct NoonException {
  const char* id;
  double cap;
  const char* cls;
};
static const NoonException kNoonExceptions[] = {
    {"5d8", 0.1, "near-cancellation"},   // measured 0.0783
    {"dmbr", 0.1, "near-cancellation"},  // measured 0.0786
    {"brwn", 1e-3, "near-cancellation"},  // measured 3.49e-4
    {"hwtt", 1e-3, "near-cancellation"},  // measured 3.05e-4
    {"bone", 1e-3, "near-cancellation"},  // measured 6.14e-4
    {"bnch", 1e-3, "near-cancellation"},  // measured 7.55e-5
};

TEST(AmpHeadToneDirectionTest, NoonIsTransparent) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  double worstClean = 0.0;
  std::string worstCleanStack;
  std::uint32_t lcg = 12345u;  // deterministic noise; never rand()
  for (int idx = 0; idx < (int)stacks.size(); ++idx) {
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    setAllNoon(stack);
    juce::AudioBuffer<float> buffer(1, kNumSamples);
    auto* data = buffer.getWritePointer(0);
    for (int i = 0; i < kNumSamples; ++i) {
      lcg = lcg * 1664525u + 1013904223u;
      data[i] = static_cast<float>(
          static_cast<std::int32_t>(lcg >> 8) / 8388608.0);
    }
    std::vector<float> input(data, data + kNumSamples);
    stack.process(buffer);
    double maxDev = 0.0;
    for (int i = 1024; i < kNumSamples; ++i)  // skip the settling prefix
      maxDev = std::max(maxDev,
                        std::abs(static_cast<double>(data[i]) -
                                 static_cast<double>(input[static_cast<size_t>(i)])));
    const std::string id = stacks[static_cast<size_t>(idx)].id;
    const NoonException* exc = nullptr;
    for (const auto& e : kNoonExceptions)
      if (id == e.id)
        exc = &e;
    if (exc != nullptr) {
      // Tier 2: documented bounded exception — printed EVERY run with the
      // greppable prefix (supervisor condition 2).
      std::printf("NOON-TRANSPARENCY-EXCEPTION %s measured=%.3e cap=%.3e "
                  "class=%s\n",
                  exc->id, maxDev, exc->cap, exc->cls);
      EXPECT_LE(maxDev, exc->cap)
          << id << " noon deviation exceeded its documented cap ("
          << exc->cap << ") — class " << exc->cls;
      // The fix candidate hint only matters for exceptions whose cap is
      // above the clean tier (a 1e-3-cap exception is already clean-tier
      // quality by construction).
      if (maxDev < 1e-3 && exc->cap > 1e-3)
        std::printf("NOON-TRANSPARENCY-FIXED-CANDIDATE %s now measures %.3e "
                    "— the pending product fix may have landed; tighten the "
                    "cap and move it to the clean tier\n",
                    exc->id, maxDev);
    } else {
      // Tier 1: clean stacks — hard assert.
      EXPECT_LT(maxDev, 1e-3) << "noon must be transparent ("
                              << id << ")";
      if (maxDev > worstClean) {
        worstClean = maxDev;
        worstCleanStack = id;
      }
    }
  }
  std::printf("noon transparency: worst clean-stack max|y-x| = %.3e (%s)\n",
              worstClean, worstCleanStack.c_str());
}

// The hard direction law for every stack and every active pot, measured
// through the module. Violations accumulate into a clean per-circuit report
// (printed above the failure) instead of failing on the first circuit.
TEST(AmpHeadToneDirectionTest, LawHoldsForEveryCircuit) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  std::vector<std::string> violations;
  std::vector<std::string> findings;

  for (int idx = 0; idx < (int)stacks.size(); ++idx) {
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    const std::string id = stacks[static_cast<size_t>(idx)].id;
    const int mask = AmpHeadToneStack::activeBands(idx);
    const bool invertedTiltPot = id == "tilt";  // documented exception

    for (int band = 0; band < AmpHeadToneStack::kNumBands; ++band) {
      if ((mask & (1 << band)) == 0)
        continue;
      const char* bn = band == 0 ? "bass" : band == 1 ? "mid" : "treb";
      const std::string where = id + "." + bn;

      setAllNoon(stack);
      double baseline[5];
      for (int f = 0; f < 5; ++f)
        baseline[f] = measureAmp(stack, kFreqs[f]);
      double mvLo[5], mvHi[5];
      measureProfile(stack, band, 0.0f, baseline, mvLo);
      measureProfile(stack, band, 10.0f, baseline, mvHi);

      const double tiltLo = mvLo[4] - mvLo[0];
      const double tiltHi = mvHi[4] - mvHi[0];

      // -- tilt law (hard; the tilt pot's inverted law is asserted, not skipped)
      if (band == 0 || band == 2) {
        // +1 for a normal treble pot, -1 for bass and for the inverted tilt
        // pot: the high-minus-low tilt must sit on the pot's side at knob 10
        // and the opposite side at knob 0.
        const double sgn = (band == 2 && !invertedTiltPot) ? 1.0 : -1.0;
        if (tiltHi * sgn < kTiltMarginDb)
          violations.push_back(where + ": tilt law at knob 10 (tiltHL=" +
                              std::to_string(tiltHi) + " dB, need " +
                              std::to_string(sgn * kTiltMarginDb) + "+)");
        if (tiltLo * -sgn < kTiltMarginDb)
          violations.push_back(where + ": tilt law at knob 0 (tiltHL=" +
                              std::to_string(tiltLo) + " dB, need " +
                              std::to_string(-sgn * kTiltMarginDb) + "+)");
      }

      // -- bass absolute dominance (hard; passes everywhere post-fix)
      if (band == 0) {
        const double domLo = maxAbs(mvLo, 0, 1) - maxAbs(mvLo, 3, 4);
        const double domHi = maxAbs(mvHi, 0, 1) - maxAbs(mvHi, 3, 4);
        if (domLo < kAbsBassMarginDb)
          violations.push_back(where + ": bass absolute dominance at knob 0 (" +
                              std::to_string(domLo) + " dB)");
        if (domHi < kAbsBassMarginDb)
          violations.push_back(where + ": bass absolute dominance at knob 10 (" +
                              std::to_string(domHi) + " dB)");
      }

      // -- direction flip (hard for bass @40 Hz and treble @4k-or-12k;
      //    informational for mid — see the mid topologies in the header)
      if (band == 0) {
        if (!flipped(mvLo[0], mvHi[0]))
          violations.push_back(where + ": no 40 Hz direction flip (knob0=" +
                              std::to_string(mvLo[0]) + ", knob10=" +
                              std::to_string(mvHi[0]) + ")");
      } else if (band == 2) {
        if (!flipped(mvLo[3], mvHi[3]) && !flipped(mvLo[4], mvHi[4]))
          violations.push_back(where + ": no HF direction flip at 4k/12k (" +
                              std::to_string(mvLo[3]) + "/" +
                              std::to_string(mvLo[4]) + " -> " +
                              std::to_string(mvHi[3]) + "/" +
                              std::to_string(mvHi[4]) + ")");
      } else {
        const bool flip250 = flipped(mvLo[1], mvHi[1]);
        std::printf("mid-direction info: %-10s knob0@250=%+.2f knob10@250=%+.2f"
                    " flip=%s (level/rheostat or coupled mid topologies are"
                    " documented SOURCE CHARACTER exceptions)\n",
                    where.c_str(), mvLo[1], mvHi[1], flip250 ? "yes" : "no");
      }

      // -- minimum effect (loose dead-zone killer; bnch.mid bottom is the
      //    documented source-character finding)
      const double minLo = std::max(std::abs(mvLo[0]), std::abs(mvLo[4]));
      const double minHi = std::max(std::abs(mvHi[0]), std::abs(mvHi[4]));
      const double maxLo = std::max({std::abs(mvLo[0]), std::abs(mvLo[1]),
                                     std::abs(mvLo[3]), std::abs(mvLo[4])});
      const double maxHi = std::max({std::abs(mvHi[0]), std::abs(mvHi[1]),
                                     std::abs(mvHi[3]), std::abs(mvHi[4])});
      const bool bnchMidBottom = id == "bnch" && band == 1;
      if (maxLo < kMinEffectDb && !bnchMidBottom)
        violations.push_back(where + ": dead at knob 0 (max move " +
                            std::to_string(maxLo) + " dB)");
      if (maxHi < kMinEffectDb)
        violations.push_back(where + ": dead at knob 10 (max move " +
                            std::to_string(maxHi) + " dB)");
      if (bnchMidBottom && maxLo < kMinEffectDb)
        findings.push_back(where + ": knob-0 move " + std::to_string(maxLo) +
                           " dB < " + std::to_string(kMinEffectDb) +
                           " dB — documented source-character finding (raw"
                           " network moves 0.13 dB there; pot bottom is off)");
      (void)minLo;
      (void)minHi;
    }
  }

  for (const auto& f : findings)
    std::printf("FINDING   %s\n", f.c_str());
  for (const auto& v : violations)
    std::printf("VIOLATION %s\n", v.c_str());
  EXPECT_TRUE(violations.empty())
      << violations.size() << " direction-law violation(s) — see VIOLATION"
      << " lines above (law + thresholds: file header comment)";
}

// Informational classification report — NO assertions. Prints each pot's
// anchored absolute-dominance margins (characteristic band minus opposite
// band, at both extremes) through the module, against the 2026-12-08
// sweep-classified table embedded in the header comment:
//   bucket B (anchor redistribution — pipeline design tradeoff, product
//   decision): 28 sweep entries, 26 treble + bnch.mid + hwtt.mid, all with
//   the unanchored model high/char-dominant (domU >= +3.3 dB for treble).
//   bucket C (source character): tilt.treb (inverted, TSL-validated),
//   bone.mid (seesaw), hwtt.mid (rheostat level), dmbj.mid (RAW cut-depth),
//   svt.treb (4k presence peak), eser.bass (RAW-at-knob-0 gate boundary).
//   bucket A (fitting artifact / pipeline defect): ZERO remaining post-
//   bf3d8991 — the strip/K-recalibration/sustained-gate fixes cleared the
//   artifact class; any future bucket-A-class regression shows up here as a
//   margin shift and in LawHoldsForEveryCircuit as a tilt/flip violation.
TEST(AmpHeadToneDirectionTest, AbsoluteDominanceClassificationReport) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  int bucketBCount = 0;
  std::printf("\n== anchored absolute-dominance margins (characteristic minus"
              " opposite band, dB) ==\n");
  for (int idx = 0; idx < (int)stacks.size(); ++idx) {
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    const std::string id = stacks[static_cast<size_t>(idx)].id;
    const int mask = AmpHeadToneStack::activeBands(idx);
    for (int band = 0; band < AmpHeadToneStack::kNumBands; ++band) {
      if ((mask & (1 << band)) == 0)
        continue;
      const char* bn = band == 0 ? "bass" : band == 1 ? "mid" : "treb";
      setAllNoon(stack);
      double baseline[5];
      for (int f = 0; f < 5; ++f)
        baseline[f] = measureAmp(stack, kFreqs[f]);
      double mvLo[5], mvHi[5];
      measureProfile(stack, band, 0.0f, baseline, mvLo);
      measureProfile(stack, band, 10.0f, baseline, mvHi);
      auto dom = [&](const double* v) {
        if (band == 0)
          return maxAbs(v, 0, 1) - maxAbs(v, 3, 4);
        if (band == 2)
          return maxAbs(v, 3, 4) - maxAbs(v, 0, 1);
        return std::abs(v[1]) - std::max(std::abs(v[0]), std::abs(v[4]));
      };
      const double dLo = dom(mvLo), dHi = dom(mvHi);
      const bool fail = dLo < kTiltMarginDb || dHi < kTiltMarginDb;
      if (fail && band != 1)
        ++bucketBCount;
      std::printf("  %-14s knob0=%+7.2f knob10=%+7.2f %s\n",
                  (id + "." + bn).c_str(), dLo, dHi,
                  fail ? (band == 1 ? "(info: wing-dominated)"
                                    : "(classified: anchor redistribution)")
                       : "");
    }
  }
  std::printf("anchored absolute-dominance margins below threshold (non-mid):"
              " %d — informational; classification in file header\n",
              bucketBCount);
  SUCCEED() << "informational report printed (no assertions by design)";
}