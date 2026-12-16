#include "RackReverb.h"

#include <algorithm>
#include <cmath>

// The 21 mode presets (8 families: Room/Plate/Modal Plate/Chamber/Hall/
// Cathedral/Ambience/Spring). Values: preDelayMs, hfDampHz, numCombs,
// feedback, allpassFeedback, earlyPattern, earlyLevel, lateLevel, baseDelayMs,
// baseDelayScale (tone3000: per-mode base-delay multiplier, internal),
// dark, hp (the last two are 0..1 per-mode targets for the dark/hp curves),
// fdnLevel (tone3000: 64-line FDN diffusion mix; Cathedral 0.70, rest 0),
// shimmerLevel (tone3000: detuning shimmer-tail mix; Ambient 0.50, rest 0).
// The last four are internal per-mode values, NOT knobs.
//
// PRESET EARLY CAP (2026-12-11, user directives "yes do 15% and also audio
// modes ones to make sure they arent too high" then "given the new shrinkage
// the preset early cap can probably be moved to 20 percent"): every row's
// earlyLevel is capped at 0.20. The rows above 0.20 before the cap: Room 0
// (0.26), Chamber 2 (0.22), Cathedral 3 (0.30), Ambient 4 (0.25), Hall 5
// (0.22), Rich Chamber 9 (0.42), Concert Hall 10 (0.45), Small Room 15
// (0.26), Rich Plate 16 (0.40), Medium Hall 19 (0.30). Two of those values
// were earlier user-requested characters and are capped by this NEWER
// directive anyway (veto window: retest after this wave): Rich Chamber 9's
// 0.42 (2026-12-02 "denser earlier field" A/B pass) and Rich Plate 16's 0.40
// (2026-12-02 EARLIER / ROOM-LIKE pass). Rows at 0.20 (Deep Ambience 13,
// Ocean Hall 17) sit AT the cap and are unchanged. Pinned by
// RackReverb.PresetEarlyLevelsCapped.
static const RackReverb::Mode MODES[RackReverb::kNumModes] = {
    // 0 Room (tone3000: pre 5 ms so the image taps land 6.2-11.3 ms after the
    // dry hit; earlyPattern is ignored -- earlyStyle 1 routes to image taps)
    {5.0f, 7500.0f, 4, 0.479f, 0.64f, 0, 0.20f, 0.2f, 7.0f, 1.0f, 0.01667f, 0.05f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 1 Plate (tone3000: dense metallic -- size 1.0 = 12 combs at
    // 40 ms * 0.15 = 6 ms base, flat 9.5 kHz damping, heavy diffusion,
    // no discrete early)
    {0.0f, 9500.0f, 12, 0.6625f, 0.82f, 1, 0.05f, 0.325f, 6.0f, 0.15f, 0.01667f, 0.03f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 2 Chamber (renamed from Hall: the generic ReVerb effect is being
    // deprecated, releasing the "Hall" name for the new modulated-tank mode)
    // batch 3d: dark 0.16667->0.01667 (7.0k->6.1k, to the 6 kHz hiss floor) --
    // 3c showed the tail bright above ~4 kHz vs all 4 beds (8k up to +13.3 dB,
    // 4k +4..+9 dB); more output-LPF damping closes the upper-mid/treble gap.
    // earlyFeedMono extension (2026-12-10, user authorization "ok do it"):
    //      measured dryness gain at 9a604dbe -- uncorrelated crest 14.77 ->
    //      12.27, body -3.28 -> +3.86 dB at the preset Early position (the
    //      mode-16 wetness-restore mechanism). Paid cost: uncorrelated peak
    //      3.75 -> 6.41 FS (standalone clip 14.5 % -> 50.8 % at the user
    //      level; correlated renders bit-identical) + the hard-pan early
    //      image no longer tracks (HardPanEarlyFieldFollowsImage exclusion).
    //      Pinned by RackReverb.EarlyFeedMonoExtensionStaysGlued.
    {25.0f, 7500.0f, 10, 0.65f, 0.72f, 5, 0.20f, 0.2f, 18.0f, 1.0f, 0.01667f, 0.15f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.05f, true},
    // 3 Cathedral (tone3000: 64-line FDN diffusion stage at 0.70)
    // batch 3d: dark 0.25->0.16667 (7.5k->7.0k) -- proxy beds read us bright
    // 4-8 kHz (8k +14.1 dB / 4k +5.6 dB vs Old 33); one step of extra damping.
    // (the 250-500 Hz low-mid dip is a comb-structure feature, not LPF-addressable)
    {36.5f, 7000.0f, 10, 0.88f, 0.75f, 4, 0.20f, 0.33f, 25.0f, 1.0f, 0.08f, 0.25f, 0.70f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 4 Ambient (tone3000: detuning shimmer tail at 0.50)
    // batch 3d: dark 0.33333->0.25 (8.0k->7.5k) -- 3c's 16 kHz deficit is a
    // 24 kHz-engine artifact (excluded); the real residual is a hot 4-8 kHz
    // shelf (4k +3.3 dB avg), so a little more damping trims the upper-mid.
    // earlyFeedMono extension (2026-12-10, user authorization "ok do it"):
    //      measured dryness gain at 9a604dbe -- uncorrelated body -14.32 ->
    //      -9.84 dB at the preset Early position (crest 14.03 -> 13.57; the
    //      mode-16 wetness-restore mechanism). Paid cost: the hard-pan early
    //      image no longer tracks (HardPanEarlyFieldFollowsImage exclusion);
    //      standalone clip 0 % -> 0.3 % at the user level (peak 0.97 ->
    //      1.54 FS, momentary). Pinned by
    //      RackReverb.EarlyFeedMonoExtensionStaysGlued.
    {65.0f, 9500.0f, 12, 0.86f, 0.78f, 4, 0.20f, 0.30f, 32.0f, 1.0f, 0.10f, 0.30f, 0.35f, 0.50f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.3f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.05f, true},
    // 5 Hall (tone3000: the modulated Dattorro figure-eight tank at 0.70,
    // blended with the comb body -- Hall = combs + tank)
    {25.0f, 7500.0f, 10, 0.78f, 0.72f, 6, 0.20f, 0.2f, 18.0f, 1.0f, 0.16667f, 0.15f, 0.0f, 0.0f, 0.70f, 0.0f, 0.0f, 0.55f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 6 Spring (tone3000: 80s digital-spring reverb stage at 1.0; the comb
    // body is off via numCombs=0, no early reflections -- the spring is the
    // entire body. The spring stage takes monoIn and adds its output to the
    // late sum at springLevel, like the Hall tank.)
    {0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0.0f, 0.5f, 5.0f, 1.0f, 0.01667f, 0.05f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 7 Modal Plate (tone3000: BASE TIER -- the short / bright / dead-tail
    // pole of the Modal-vs-140 pair. TABLE ROW IS THE TUNED TRUTH (audit B9):
    // a 12-comb body at the 6 ms base (size re-seed 0.0286) blended with the
    // Dattorro figure-eight tank at 0.85 -- NOT the numCombs=0 pure-tank
    // topology the original null-tuning note (research/ir-refs/
    // residuals-modal-140plate.md) describes; the row carries numCombs=12 +
    // tankDelayScale 0.08, and the note's "pure tank / scale 0.25" figures are
    // stale against it (flagged for the tuning archive). tankLoopGain 0.075
    // keeps the tank tail dead; dark 0.25 (7.5 kHz, BRIGHT); earlyLevel 0.02,
    // pre 2 ms, no low-mid fill -- the thin, modal character. See
    // research/ir-refs/residuals-modal-140plate.md + BATCH-REPORT-modal140.md.)
    {2.0f, 7500.0f, 12, 0.70f, 0.72f, 0, 0.02f, 1.0f, 6.0f, 1.0f, 0.25f, 0.05f, 0.0f, 0.0f, 0.85f, 0.0f, 0.0f, 0.075f, 0.08f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 8 Warm Plate (tone3000: TUNED-TIER mode -- M7 null-tuned against the
    // 224XL CD Plate B reference beds, beds 3 + 5 primary, bed 2 T60 anchor).
    // Starts from the Plate body (mode 1): 12 short flat-damped combs at the 6
    // ms base, dense diffusion. Tuned knobs vs Plate: dark 0.01667->0.38
    // (output LPF 6100->8280 Hz, lifts the 8k Plate runs -5 to -9 dB dark),
    // diffuse(allpassFeedback) 0.82->0.85 (engine clamp ceiling, smooths the 2k
    // comb null), and the new low-mid fill stage (fillLevel 0.39 = +2.3 dB
    // @250 Hz) which closes the systematic 125-500 Hz tail dip Plate carried vs
    // the CD Plate B beds (250 notch -3.8 dB -> flat within ~1 dB of 125/500;
    // 0.39 keeps the mode-RMS spread at 3.999 dB <= 4.0). Result: no band off by
    // >~6.5 dB vs beds 3/5 on 31.5-8k (63 Hz @bed5 +2k @bed3 are the Plate
    // comb-structure outliers, out of the fill's 250 Hz band). Designed to be
    // run at hi-fi (48 kHz / 24-bit, Vint off). See research/ir-refs/
    // residuals-cdplate.md.
    {0.0f, 9500.0f, 12, 0.71f, 0.85f, 1, 0.05f, 0.325f, 6.0f, 0.15f, 0.38f, 0.03f, 0.0f, 0.0f, 0.0f, 0.0f, 0.39f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 9 — Rich Chamber: null-tuned vs 224XL Rich Chamber beds (32-bed set).
    //     CHAMBER / NOT COMB-Y pass (2026-12-02, user A/B, on top of the earlier
    //     "bigger / more reverb-y" pass): the comb bank read metallic, so
    //     de-emphasize the combs and let the smooth diffusion carry the decay --
    //     numCombs 10->5 + fb 0.88->0.78 (short comb tail) + apFb 0.80->0.85,
    //     FDN 0.70->0.88 (dominant smooth chamber diffusion), hallTank 0.50->0.60
    //     (figure-eight body), earlyLevel 0.30->0.42 (denser earlier field),
    //     lateLevel 0.35->0.30, base 26->20, fill 0.5->0.6 (warm low end),
    //     dark 0.45->0.42 (reads darker, closer to the 224XL ~-35 8k/125
    //     balance), fdnLfo 0.5 + stereoSpread 1.2 kept. kModeGain re-flattened
    //     (-0.85 dB). See research/ir-refs/
    //     residuals-richchamber.md.
    {30.0f, 7500.0f, 5, 0.78f, 0.85f, 5, 0.20f, 0.30f, 20.0f, 1.0f, 0.42f, 0.15f, 0.88f, 0.0f, 0.60f, 0.0f, 0.6f, 0.30f, 1.0f, 0.0f, 0.0f, 0.5f, 1.2f},
    // 10 — Concert Hall: M7-tuned vs 224XL Concert Hall beds (28-bed set,
    //      T60 median 1.82 s). Hall base (mode 5) + hallTankLevel 0.70 kept
    //      (the Dattorro figure-eight tank IS the character) + fillLevel 0.4
    //      (LowMidFill closes the 250 Hz dip) + feedback 0.82->0.88 (T60 ~1.8 s
    //      to match the beds) + dark 0.16667->0.25 (7.0k->7.5 kHz output LPF).
    //      M7-tuned tier; 48 kHz/24-bit at hi-fi. See research/ir-refs/
    //      residuals-concerthall.md.
    {38.0f, 7500.0f, 10, 0.72f, 0.72f, 6, 0.20f, 0.2f, 12.0f, 1.0f, 0.10f, 0.05f, 0.0f, 0.0f, 0.30f, 0.0f, 0.2f, 0.50f, 1.0f, 0.3f, 0.08f, 0.0f, 1.0f},
    // 11 — Lush Plate (renamed from "140 Plate" 2026-12-02; the new hybrid
    //      "140 Plate" is mode 20). TUNED TIER -- the classic 140 plate.
    //      Same
    //      pure-tank topology as Modal Plate (mode 7): numCombs=0, hall tank is
    //      the body (hallTankLevel 0.87), TUNED against the real 140 plate
    //      reference beds (research/ir-refs/EMT140/EMT 140 - Plate/): pre 1.5 ms,
    //      hp 0.50 (260 Hz output HP), fill 0.0 (the tank's low-mid is already
    //      strong -- a 250 Hz fill would over-fill the bed's 250 Hz dip).
    //      CONTRAST PUSH (2026-12-02): the LUSH pole of the Modal-vs-140 pair --
    //      long, dark, living 140-plate tail. dark 0.60->0.50 (9.6k->9.0 kHz output LPF,
    //      darker top to match the pack's 4-8k rolloff). TABLE ROW IS THE TUNED
    //      TRUTH (audit B9): tankLoopGain 0.182 on the row; the CONTRAST PUSH
    //      note's "0.30 (T60 3.208 s, swell 1.537 dB)" figure predates the final
    //      tune and is stale against the row (flagged for the tuning archive --
    //      if 0.30 was the tuned intent, the ROW is the stale side).
    //      `feedback` 0.93 is INERT here (numCombs=0; the T60 is set by
    //      tankLoopGain only) -- a comb-body placeholder. The tank's sub-bass
    //      (31.5-63 Hz) is an inherent spectral characteristic the single 1-pole
    //      HP cannot reach (research/ir-refs/residuals-modal-140plate.md);
    //      125-8k is within ~6 dB (research/ir-refs/residuals-140lush.md).
    //      The row also carries the old 140's 6 kHz HF sparkle shelf +2.0 dB and
    //      drive 0.10 (row 20's recipe kept them).
    {1.5f, 7500.0f, 0, 0.93f, 0.0f, 0, 0.02f, 0.5f, 5.0f, 1.0f, 0.50f, 0.50f, 0.0f, 0.0f, 0.87f, 0.0f, 0.0f, 0.182f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 6000.0f, 2.0f, 0.10f},
    // 12 — Cathedral Space (tone3000: TUNED TIER -- a vast long stone space).
    //      Based on the Cathedral body (mode 3: 10 combs + 64-line FDN at 0.70):
    //      longer decay (fb 0.91->0.93, T60 ~3-5 s to match the 2.5-4 s reference
    //      beds), longer pre (36.5->42 ms), the new low-mid fill stage
    //      (fillLevel 0.4 = +2.4 dB @250 Hz) closes the 125-500 Hz tail dip the
    //      comb body carries vs the halls/space beds, and dark lifted 0.16667->0.25
    //      (7.0k->7.5 kHz output LPF). fdnLevel 0.75 keeps the smooth FDN tail.
    //      M7-tuned tier; 48 kHz/24-bit at hi-fi. See research/ir-refs/
    //      residuals-cathedralspace.md.
    {50.0f, 6500.0f, 10, 0.94f, 0.75f, 3, 0.10f, 0.33f, 30.0f, 1.0f, 0.55f, 0.03f, 0.85f, 0.0f, 0.0f, 0.0f, 0.6f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.3f},
    // 13 — Deep Ambience (tone3000: TUNED TIER -- a short dark ambient wash).
    //      Based on the Ambient body (mode 4: 12 combs, modulated taps, detuning
    //      shimmer tail at 0.50): decay shortened to T60 ~0.5-1.2 s to match the
    //      short ambience beds (fb 0.91->0.84), dark lifted 0.25->0.33 (7.5k->8.0
    //      kHz output LPF) for the dark wash, and the new low-mid fill stage
    //      (fillLevel 0.4 = +2.4 dB @250 Hz) closes the 125-500 Hz tail dip the
    //      comb body carries vs the beds (fillLevel 0.5 pushed the mode-RMS
    //      spread to 4.05 dB > 4.0, so 0.4 is the level-safe value). The 125 Hz
    //      comb null of the 12-comb/32 ms body is a structural feature the 250 Hz
    //      fill cannot reach (residuals-deepambience.md). shimmerLevel 0.50 kept
    //      (the detuning tail IS the character). fdnLevel/hallTankLevel/springLevel 0.
    //      M7-tuned tier; 48 kHz/24-bit at hi-fi. See research/ir-refs/
    //      residuals-deepambience.md.
    {55.0f, 7000.0f, 12, 0.78f, 0.78f, 4, 0.20f, 0.30f, 28.0f, 1.0f, 0.55f, 0.40f, 0.55f, 0.50f, 0.0f, 0.0f, 0.55f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.2f},
    // 14 — B15 Spring (tone3000: TUNED TIER -- a real spring-coil IR). Same
    //      pure-spring topology as the Spring base (mode 6): numCombs=0 turns the
    //      comb body off so the SpringStage (2 cross-coupled coils, 1 AP stage,
    //      250 Hz HP + 4.5 kHz LP + 4 dB peaking @1.7 kHz) IS the body,
    //      springLevel 1.0. Tuned against the MEASURED NEVO / AKG BX15 spring
    //      reference beds (research/ir-refs/Springs/NEVO - AKG BX15/, 23 beds,
    //      T60 median ~4.8 s): dark 0.01667->0.33 (6.1k->8.0 kHz output LPF
    //      trims the 8 kHz the stage runs bright vs the beds) and the new
    //      low-mid fill (fillLevel 0.4 = +2.4 dB @250 Hz) closes the 125-500 Hz
    //      tail dip. The spring's realized T60 is set by its ENGINE-FIXED loop
    //      (baseDelay * pitch, internal resonance 0.69) -- the mode's `feedback`
    //      field is the (off) comb body's and does NOT drive the spring, so the
    //      tail length cannot be stretched to the beds' 4-5 s from the mode
    //      table; it is the spring's inherent loop time (documented in
    //      research/ir-refs/residuals-nevospring.md). fdnLevel/shimmerLevel/
    //      hallTankLevel 0. M7-tuned tier; 48 kHz/24-bit at hi-fi. See
    //      research/ir-refs/residuals-nevospring.md.
    {0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0.0f, 0.5f, 5.0f, 1.0f, 0.33f, 0.30f, 0.0f, 0.0f, 0.0f, 1.0f, 0.4f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 15 — Small Room (tone3000: TUNED TIER -- a short, tight "dressing room").
    //      Based on the Room base row (mode 0): the image-tap early field
    //      (earlyStyle 1, the same discrete 5-tap reflections Room runs) plus a
    //      10-comb body (up from Room's 4). Null-tuned against the 224XL Room
    //      beds (T60 ~0.5-0.7 s): feedback dropped well below Room's 0.62 so the
    //      tail decays fast; hfDamp 7500->10000 + dark 0.83 (11 kHz output LPF)
    //      lift the 1-8 kHz the comb body runs dark vs the bright beds; the
    //      low-mid fill (fillLevel 0.4 = +2.4 dB @250 Hz) closes the 125-500 Hz
    //      dip. The 63 Hz / 8 kHz residuals are 7 ms-comb nulls (structural,
    //      outside the LPF/fill reach). fdnLevel/shimmerLevel/hallTankLevel/
    //      springLevel 0. M7-tuned tier; 48 kHz/24-bit at hi-fi. See
    //      research/ir-refs/residuals-smallroom.md.
    {5.0f, 10000.0f, 10, 0.45f, 0.64f, 0, 0.20f, 0.33f, 7.0f, 1.0f, 0.83f, 0.05f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 16 — Rich Plate (tone3000: TUNED TIER -- the rich, warm plate).
    //      EARLIER / ROOM-LIKE pass (2026-12-02, user A/B; anchored to the 224XL
    //      Rich Plate pack's strong early field, EARLY ~9-11 dB): earlyLevel
    //      0.05->0.40 + earlyPat 1->2 (a real early reflection field, the
    //      "earlier" ask), fb 0.71->0.62 (shorter room-like decay), apFb 0.85->0.75
    //      + numCombs 12->10 (less plate-like diffusion), hallTank 0.80->0.40
    //      (less modal-plate body, more room), FDN 0->0.30 (room diffusion),
    //      base 6->8, dark 1.0->0.85 (less metallic), hp 0.03->0.08, fill
    //      0.45->0.55 (rich low-mid kept). PEQ/taper/drive/spectral NSDMI kept.
    //      kModeGain on target (no change). See research/ir-refs/
    //      residuals-richplate2.md.
    {8.0f, 10000.0f, 10, 0.62f, 0.75f, 2, 0.20f, 0.25f, 8.0f, 0.15f, 0.85f, 0.08f, 0.30f, 0.0f, 0.40f, 0.0f, 0.55f, 0.35f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 3000.0f, 1.0f, 1.5f, 0.6f, 0.0f, 0.0f, 0.10f, 0.05f, true},
    // 17 -- Ocean Hall (tone3000: TUNED TIER -- a deep, dark hall). The 10-comb
    //      hall body (mode 5) blended with a 64-line FDN diffusion (fdnLevel) and
    //      a modulated figure-eight tank (hallTankLevel) for the smooth massive
    //      deep tail; long decay (feedback 0.90, T60 ~2.1 s = the 9-bed median);
    //      the low-mid fill (fillLevel) carries the strong 31.5-500 Hz body and
    //      dark 0.15 (6.5 kHz output LPF) darkens the top end to match the beds'
    //      dark 8 kHz. Null-tuned against the user's "0.0 Deep Blue" reference
    //      beds (9-bed set, 48 kHz, T60 0.12-5.50 s, median 2.12 s). M7-tuned
    //      tier; 48 kHz/24-bit at hi-fi. See research/ir-refs/ir_mean_residual.py
    //      + BATCH-REPORT-oceanhall.md.
    {28.0f, 7500.0f, 10, 0.84f, 0.82f, 6, 0.20f, 0.2f, 14.0f, 1.0f, 0.55f, 0.05f, 0.75f, 0.0f, 0.70f, 0.0f, 0.45f, 0.40f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f},
    // 18 -- Large Hall (tone3000: TUNED TIER -- a big, bright-ish, expansive
    //      hall; the "60" in the pack name marks the longest-decay variant).
    //      The 10-comb hall body (mode 5) blended with a 64-line FDN diffusion
    //      (fdnLevel) and a modulated figure-eight tank (hallTankLevel) for the
    //      smooth massive tail; long decay (feedback 0.91, T60 ~2.8 s = the 7-bed
    //      median). BRIGHTER than Ocean Hall (dark 0.20 -> 0.45, ~8.7 kHz output
    //      LPF) to match the beds' top-end rolloff (8k -12.9 dB rel to peak); the
    //      low-mid fill (fillLevel 0.60) carries the strong 31.5-500 Hz body.
    //      Null-tuned against the user's "0.1 Large Hall" reference beds
    //      (7-bed set, 48 kHz, T60 0.80-7.43 s, median 2.79 s). M7-tuned tier;
    //      48 kHz/24-bit at hi-fi. See research/ir-refs/residuals-largehall.md.
    {40.0f, 8500.0f, 10, 0.92f, 0.88f, 6, 0.12f, 0.2f, 26.0f, 1.0f, 0.42f, 0.08f, 0.75f, 0.0f, 0.70f, 0.0f, 0.60f, 0.40f, 1.0f, 0.0f, 0.0f, 0.0f, 1.5f},
    // 19 -- Medium Hall (tone3000: TUNED TIER -- a mid-size hall; sits between
    //      Hall (mode 5) and Large Hall (mode 18) in size). The 10-comb hall body
    //      (mode 5) blended with a 64-line FDN diffusion (fdnLevel) and a
    //      modulated figure-eight tank (hallTankLevel) for the smooth body; the
    //      decay is shorter than Large Hall (feedback 0.91 -> 0.88, T60 ~1.8 s =
    //      the 7-bed median) and the top-end rolloff is gentler (the beds run
    //      flatter 2k-8k than Large Hall's). Null-tuned against the user's
    //      "0.2 Medium Hall" reference beds (7-bed set, 48 kHz, T60 0.76-5.80 s,
    //      median 1.78 s). M7-tuned tier; 48 kHz/24-bit at hi-fi. See
    //      research/ir-refs/residuals-mediumhall.md.
    {22.0f, 8500.0f, 10, 0.80f, 0.72f, 6, 0.20f, 0.2f, 13.0f, 1.0f, 0.15f, 0.08f, 0.55f, 0.0f, 0.45f, 0.0f, 0.40f, 0.30f, 1.0f, 0.0f, 0.0f, 0.0f, 0.7f},
    // 20 — 140 Plate (HYBRID; the split-out 140 plate). The old pure-tank "140
    //      Plate" (mode 11) was renamed Lush Plate (DSP unchanged); this row is
    //      the RICH-PLATE hybrid recipe (row 16 is the template) rebuilt with
    //      the old 140's character: pre 1.5 ms, hfDamp 7500, dark 0.50 (9.0 kHz),
    //      hp 0.50 (260 Hz), 140-plate body. A REAL 12-comb bank (baseDelay 6 ms, the
    //      Plate/Rich Plate base) with feedback 0.705 so the COMB T60 lands
    //      ~2.2-2.8 s (the user's hand-tuned balanced default, 2026-12-02:
    //      Decay 65 % -> fb 0.705, Diffuse 66 % -> allpassFb 0.764, Late 25 %
    //      -> lateLevel 0.25 -- matches a ~2.5 s NEVO 140 plate IR; the prior
    //      fb 0.986 / ~3.5 s default read lush). The figure-eight tank is
    //      a COLOR LAYER, not the body: hallTankLevel 0.40 + tankLoopGain 0.30
    //      add liveness/ripple underneath the comb, not replace it.
    //      Spectral levers (the row-16 recipe): 3 kHz comb-feedback PEQ +2.0 dB
    //      (Q 1.0), comb taper 1.0->0.6, drive 0.10, and the 140 HF sparkle
    //      shelf +2.0 dB @ 6 kHz (the old row 11 carried it). fillLevel 0 (the
    //      comb body + 260 Hz HP already set the low-mid; the 125-500 Hz dip is
    //      comb-structure, outside the fill band). Target: a SOLID, LONG,
    //      metallic-lush 140-plate hybrid -- comb body up front, tank ripple
    //      underneath, sparkly top; the 6 ms combs mask the tank loop so it must
    //      NOT read as a discrete >100 ms delay (see TailAutocorrelation).
    //      Null-tuned vs research/ir-refs/EMT140/EMT 140 - Plate/ (see
    //      research/ir-refs/BATCH-REPORT-hybrid140.md).
    {1.5f, 7500.0f, 12, 0.705f, 0.764f, 1, 0.05f, 0.25f, 6.0f, 0.15f, 0.50f, 0.50f, 0.0f, 0.0f, 0.40f, 0.0f, 0.75f, 0.30f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 3000.0f, 1.0f, 2.0f, 0.6f, 6000.0f, 2.0f, 0.10f},
};

const RackReverb::Mode& RackReverb::presetTable(int mode) {
  return MODES[juce::jlimit(0, kNumModes - 1, mode)];
}

// The 0..1 re-seed values a mode's preset inverts to on the nine continuous
// fields (exact inverses of the setParams() mappings; the size field encodes
// baseDelayMs -- the comb count follows 4..12 from the same 0..1 value).
// dark/hp are simple linear maps, so the preset's stored 0..1 values are
// used directly (no inverse needed).
RackReverb::Preset9 RackReverb::presetForMode(int mode) {
  const Mode& m = presetTable(mode);
  Preset9 p;
  p.decay = (m.feedback - kMinDecayFb) / (kMaxDecayFb - kMinDecayFb);
  p.damp = (m.hfDampHz - kMinDampHz) / (kMaxDampHz - kMinDampHz);
  p.pre = m.preDelayMs / kMaxPreMs;
  p.diffuse = (m.allpassFeedback - kMinDiffuseFb) / (kMaxDiffuseFb - kMinDiffuseFb);
  p.early = m.earlyLevel;
  p.late = m.lateLevel;
  // tone3000: the knob's size maps to (5 + 35*size) * baseDelayScale, so the
  // inverse divides the preset's base delay by the mode's scale first.
  p.size = (m.baseDelayMs / m.baseDelayScale - kMinBaseDelayMs)
      / (kMaxBaseDelayMs - kMinBaseDelayMs);
  p.dark = m.dark;
  p.hp = m.hp;
  // Audit B3: clamp every re-seed into the UI knob domain [0,1] BEFORE it is
  // returned/stored, so the UI push (ProcessorChain clamps 0..1) and the
  // re-seed table agree bit-for-bit and fieldsAtPreset() can succeed. The
  // out-of-domain rows: modes 6/14 (feedback 0 -> decay -0.357; allpassFeedback
  // 0 -> diffuse -1.25), mode 11 (allpassFeedback 0 -> diffuse -1.25), and
  // mode 16 (baseDelayMs 8 at baseDelayScale 0.15 -> size 1.381). The clamped
  // value only moves the KNOB POSITION: loadPreset() keeps the EXACT preset
  // DSP values in force while the fields sit there, so e.g. Rich Plate keeps
  // 10 combs at 8 ms (its size knob reads 1.0) instead of being silently
  // remapped to 12 combs at 6 ms.
  const auto clamp01 = [](double v) { return juce::jlimit(0.0, 1.0, v); };
  p.decay = clamp01(p.decay);
  p.damp = clamp01(p.damp);
  p.pre = clamp01(p.pre);
  p.diffuse = clamp01(p.diffuse);
  p.early = clamp01(p.early);
  p.late = clamp01(p.late);
  p.size = clamp01(p.size);
  p.dark = clamp01(p.dark);
  p.hp = clamp01(p.hp);
  return p;
}

// The Early knob law floor (see earlyKnobLaw): the maximum-gain floor for the
// modes designed WITHOUT an early field (Spring 6 / B15 Spring 14 carry
// earlyLevel 0 and the pattern-0 early stage). 2x the smallest non-zero design
// early in the table (Plate 1 / Warm Plate 8 / 140 Plate 20: 0.05), so full
// Early still lands a bounded ER presence on those rows instead of nothing.
// Kept as-is by the 2026-12-11 ceiling shrink ("just shrink it now, I want
// early to be a more finetuning control anyway"); under the 1.5x law it also
// binds the d <= 0.066 rows (1.5 * 0.05 = 0.075 < 0.10).
constexpr double kEarlyLawFloor = 0.10;

// The Early knob law (2026-12-10 user directive: "its the early knob that is
// the problem"; ceiling shrunk 2026-12-11, user addendum "just shrink it now,
// I want early to be a more finetuning control anyway"). Pre-law, the knob
// position WAS the early blend gain
// (finalL = curEarly*erL + curLate*lateL), so on the low-design modes max
// Early put the early term +20..26 dB above the design early/late ratio and
// the ERs became the whole sound ("sounds like the dry", any mode). The law:
//   position <= design        -> gain = position (identity: the preset
//                                positions and the whole low/mid knob feel
//                                are bit-exactly unchanged)
//   position >  design        -> gain = design + (gMax - design) * u^2,
//                                u = (position - design) / (1 - design),
//                                gMax = min(1, max(1.5*design, floor))
// i.e. above the design point the gain compresses quadratically and lands at
// 1.5x the design early (+3.5 dB) at full scale -- the top of the knob now
// approaches, rather than blows, the mode's designed early/late balance.
// The ceiling was 2x design (+6 dB) from the 2026-12-10 introduction until
// the 2026-12-11 addendum shrank it: Early is a fine-tuning control, not a
// wide sweep. Combined with the same-day preset cap below (every table row's
// earlyLevel <= 0.20), full-scale on a capped row lands at 1.5 * 0.20 = 0.30
// -- the gain the old 2x law gave the 0.15 design the cap was first set to.
// design is the mode's earlyLevel (== presetForMode(m).early, pre-clamp the
// two are the same number for every table row), so law(design, design) ==
// design exactly: every preset keeps its intended design ratio through the
// new law.
double RackReverb::earlyKnobLaw(double position, double designEarly) {
  position = juce::jlimit(0.0, 1.0, position);
  designEarly = juce::jlimit(0.0, 1.0, designEarly);
  if (position <= designEarly || designEarly >= 1.0)
    return position;
  const double gMax =
      juce::jmin(1.0, juce::jmax(1.5 * designEarly, kEarlyLawFloor));
  const double u = (position - designEarly) / (1.0 - designEarly);
  return designEarly + (gMax - designEarly) * u * u;
}

bool RackReverb::modeChanged(const Params& a, const Params& b) {
  return a.mode != b.mode;
}

// The ReverbBuffer core sizes its host-rate temp buffers to a fixed
// maxHost = 8192 (reverbbuffer.cpp) and clamps every processStereo() call to
// that. We must never feed it more than this many frames in one call, so
// process() chunks the block into pieces of this size.
static constexpr int kMaxEngineBlock = 8192;

// tone3000 (2026-12-01 level-normalization pass): STATIC per-mode output
// trim -- a constant gain per mode, NOT a dynamic leveler/gate/AGC. History:
// the 2026-12-02 perceptual nudges (+5.0 dB Plate (1) / Warm Plate (8),
// +2.5 dB 140 Plate (20), -5.0 dB Modal Plate (7); 100 % mix A/B reads),
// audit B1's re-flatten to the -34.2566 dBFS mean law on the corrected
// engine + harness, and audit C2's re-flatten (per-comb damping darkened 17
// of 21 tails; springs 6/14 no-ops). All of that history is preserved in
// the CURRENT split: the mean law and the nudges live in the product
// kModeInputScale x kModeGain below.
//
// Audit C4 (2026-12-10): kModeGain is now the RESIDUAL trim of a split
// level match. The old single-table design (up to x8.36, Room) was applied
// AFTER the engine's saturateWet with no post-gain bound -- the C0 headroom
// finding: 8/21 modes exceeded the +-1.5 wet-ceiling convention at 100 % wet
// hot input (Room 8.46 at -6 dBFS RMS sustained; even the house -12 dBFS
// probe hit 3.87; springs 6/14 also exceed 1.5 at >=-6 dBFS; evidence and
// measurement history: research/rack-reverb-c4/). C4 moves the level match
// UPSTREAM: kModeInputScale pre-scales each mode's INPUT before the engine,
// so the engine's own saturateWet bound (audit A4: +-2.0 knee, +-2.5
// asymptote) acts on the level-matched signal, this table keeps only a
// small residual (max x3 since fix S2; x2 at C4 introduction), and
// postGainBound (below) is the wrapper-level safety knee for whatever still
// exceeds the ceiling.
//
// Split algebra: in the engine's linear regime -- the tail-window RMS pin
// lives ~34 dB below the A4 knee -- scale x residual reproduces the old
// single gain (kModeInputScale x kModeGain == the pre-C4 kModeGain to
// <1e-6 relative), so ModeRmsWithin2Db's mean law (-34.2566 dBFS + nudges)
// holds BY CONSTRUCTION. Two groups:
//   - G_old <= 2 (12 modes: 3,4,5,6,7,9,11,12,13,14,17,18): s = 1.0,
//     g = G_old -- the old gain already fits the x2-maximum residual
//     target, so the engine level is UNTOUCHED and these modes' renders
//     stay BIT-IDENTICAL to pre-C4 (RMS law exact; and the spring stage's
//     tanh metallic drive is LEVEL-DEPENDENT, so a pre-scale on springs
//     would shift both character and RMS off the law -- measured
//     +0.34/+0.42 dB under a uniform s=G/2 split before this refinement).
//   - G_old > 2 (9 modes: 0,1,2,8,10,15,16,19,20): s = G_old/3, g = 3.0
//     (EXCEPTION since the wetness directive 2026-12-10: mode 0 Room left
//     the s-group for the dae95ae4 anchor restore -- s = 1.0, g = 1.185482;
//     see the kModeGain[0] comment. The other 8 keep the rule.)
//     -- fix S2 (2026-12-10) COOLED this split from C4's s = G_old/2,
//     g = 2.0. Measured culprit: at g = 2 the input pre-scale still drove
//     the comb feedback path into its +-4 zeroing clamp (CombFilter in
//     reverbbuffer.h) at normal input levels -- Plate at -6 dBFS RMS: 4293
//     clamp events per 2 s render, 3rd harmonic -14.9 dB, 1 kHz fundamental
//     compressed 8.9 dB (f1 0.066 vs the linear-regime 0.182); Rich Plate
//     at 0 dBFS: H3 -27.4 dB. That is the user-heard "weighty dry sound"
//     core. At g = 3 (s = G_old/3): Plate -6 dBFS clamp events 4293 -> 8,
//     H3 -28.5 dB (+13.6), f1 recovers to 0.173 (~linear), crest +0.7 dB;
//     Rich Plate 0 dBFS H3 +20 dB; 140 Plate 0 dBFS H3 -18.5 -> -91 (fully
//     clean); Room 0 dBFS spectral centroid 690 -> 1803 Hz (the clamp
//     darkening removed). The split algebra is unchanged -- s x g == G_old
//     to <1e-6 relative -- so the RMS law holds BY CONSTRUCTION and the
//     linear-regime renders (the house-probe tests) stay bit-identical;
//     only the hot-input nonlinearity moves. Bound engagement DROPS with
//     the cooling (cleaner engine -> fewer post-trim knee touches: Plate
//     at 0 dBFS 55034 -> 39765 samples). The 24-bit quantizer grid is
//     absolute, so these modes' hot renders shift by ~1 ulp; on the vint
//     12-bit path the quantization floor moves with the (cooler) engine
//     level -- deliberate, documented retune, C1 precedent. The remaining
//     crest/level squash at hot inputs was postGainBound's +-1.5 ceiling
//     convention -- a PRODUCT decision, resolved in the per-mode bound
//     follow-up (kModePeakCeiling below): ceil = clamp(2 x the measured
//     bound-off natural peak at 0 dBFS, floor 1.5, cap 10).
//
// Applied in process() post M/S width fold, pre return, per-sample through
// the B4 glide (see there). The bit-identity A/B engine renders are direct
// processStereo calls -- untouched by the wrapper split.
static constexpr float kModeGain[21] = {
    // 0 Room: dae95ae4 ANCHOR RESTORE (wetness directive 2026-12-10 "do what
    // makes it more wet and less dry"): net 1.185482 = the trusted build's
    // kModeGain[0] (no pre-scale; kModeInputScale[0] = 1.0). HEAD's s-group
    // net 8.361419 ran the uncorrelated peak at 7.34 FS at the user level
    // (-6 dBFS) -- the standalone device hard-clipped it (+17 dB of crunch
    // reading dry). The law exemption + spread re-pin are in
    // ModeRmsWithin2Db with the authorization quote.
    1.185482f, // 0  Room            (dae95ae4 anchor; s-group rule lifted)
    3.0f,      // 1  Plate           (+5.0 nudge; G_old 5.976130 = 1.9920433 x 3)
    3.0f,      // 2  Chamber         (G_old 5.643325 = 1.8811083 x 3, s-group)
    1.773802f, // 3  Cathedral       (s = 1.0 group: residual == G_old)
    1.675978f, // 4  Ambient         (s = 1.0 group)
    1.875988f, // 5  Hall            (s = 1.0 group)
    1.525738f, // 6  Spring          (s = 1.0 group -- tanh drive preserved)
    0.593971f, // 7  Modal Plate     (-5.0 nudge; s = 1.0 group)
    3.0f,      // 8  Warm Plate      (+5.0 nudge; G_old 4.107712 = 1.3692373 x 3)
    1.181422f, // 9  Rich Chamber    (s = 1.0 group)
    3.0f,      // 10 Concert Hall    (G_old 3.040745 = 1.0135817 x 3, s-group)
    0.942465f, // 11 Lush Plate      (s = 1.0 group)
    0.564417f, // 12 Cathedral Space (s = 1.0 group)
    1.912789f, // 13 Deep Ambience   (s = 1.0 group)
    1.391474f, // 14 B15 Spring      (s = 1.0 group -- tanh drive preserved)
    3.0f,      // 15 Small Room      (G_old 3.974843 = 1.3249477 x 3, s-group)
    3.0f,      // 16 Rich Plate      (G_old 2.610808 = 0.8702693 x 3, s-group)
    1.488607f, // 17 Ocean Hall      (s = 1.0 group)
    1.037099f, // 18 Large Hall      (s = 1.0 group)
    3.0f,      // 19 Medium Hall     (G_old 2.306588 = 0.7688627 x 3, s-group)
    3.0f,      // 20 140 Plate       (+2.5 nudge; G_old 2.958864 = 0.9862880 x 3)
};

// Audit C4: the per-mode INPUT pre-scale -- the level-match half that moved
// out of kModeGain (see the two-group split above). Applied per-sample in
// process() into inScratch_ BEFORE the engine, through the same B4 glide and
// arm-snap as the residual trim, so the two halves always land together.
// The 7-decimal literals reproduce the exact G_old/g float split to <1e-6
// relative (g = 3 on the s-group since fix S2, g = 1 elsewhere); the
// s = 1.0 entries are the untouched-engine group.
static constexpr float kModeInputScale[21] = {
    // 0 Room: 1.0 = the dae95ae4 anchor restore (wetness directive
    // 2026-12-10) -- the trusted build had NO pre-scale; Room re-joins the
    // untouched-engine group (see the kModeGain[0] comment for the paid cost).
    1.0f,       // 0  Room
    1.9920433f, // 1  Plate
    1.8811083f, // 2  Chamber
    1.0f,       // 3  Cathedral
    1.0f,       // 4  Ambient
    1.0f,       // 5  Hall
    1.0f,       // 6  Spring
    1.0f,       // 7  Modal Plate
    1.3692373f, // 8  Warm Plate
    1.0f,       // 9  Rich Chamber
    1.0135817f, // 10 Concert Hall
    1.0f,       // 11 Lush Plate
    1.0f,       // 12 Cathedral Space
    1.0f,       // 13 Deep Ambience
    1.0f,       // 14 B15 Spring
    1.3249477f, // 15 Small Room
    0.8702693f, // 16 Rich Plate
    1.0f,       // 17 Ocean Hall
    1.0f,       // 18 Large Hall
    0.7688627f, // 19 Medium Hall
    0.9862880f, // 20 140 Plate
};

// tone3000 (fix S2 follow-up -- per-mode bound, approved 2026-12-10): the
// per-mode post-gain CEILING replacing the single +-1.5 wet-ceiling
// convention. The old convention parked hot-mode peaks on its asymptote from
// -6 dBFS RMS up (Room lost ~8.4 dB of crest and -4.0/-7.2 dB of wet RMS at
// hot inputs -- the user-heard "weighty... not well blended" squash).
// Derivation: the measured bound-off NATURAL post-gain peak at the 0 dBFS
// RMS calibration stimulus on the committed-state engine (S1+S2); table in
// research/rack-reverb-c4/per-mode-bound-table.txt. Rule:
// ceil = clamp(2 x natural, floor 1.5, global cap 10). The C1 law is kept
// per mode: knee = 0.8 x ceil (the old 1.2/1.5 ratio), span = ceil - knee.
// By construction the knee sits above every mode's natural peak at every
// calibration level: uncapped modes get knee = 1.6 x natural(0 dBFS); the
// capped hot modes (Room/Chamber/Concert Hall/Small Room/Rich Plate) get
// knee 8.0, above Room's 7.50 saturateWet asymptote (the hottest). Real
// FS-peak program material peaks near the -12 dBFS RMS column (Room 4.23),
// far below every knee. The 1.5 floor never binds (min natural 0.92 ->
// 1.84). Global cap 10 = "high enough that nothing real ever reaches it,
// low enough that a true runaway still gets bounded": the engine is
// internally bounded (split gain g <= 3, saturateWet ~+-2.5, +-4 clamps),
// so this is the second net for unknown-unknowns. Proof property kept: the
// pre-C4 unbounded state peaked Room at 16.9 on the 0 dBFS leg (> 10), so
// PostGainPeakWithinBound still fails on a regression to unbounded gains.
static constexpr float kModePeakCeiling[21] = {
    10.0f,     // 0  Room            (natural 7.500, capped; knee 8.000)
    9.1606f,   // 1  Plate           (natural 4.580; knee 7.328)
    10.0f,     // 2  Chamber         (natural 5.949, capped; knee 8.000)
    4.5188f,   // 3  Cathedral       (natural 2.259; knee 3.615)
    3.694f,    // 4  Ambient         (natural 1.847; knee 2.955)
    4.4722f,   // 5  Hall            (natural 2.236; knee 3.578)
    4.2552f,   // 6  Spring          (natural 2.128; knee 3.404)
    2.9382f,   // 7  Modal Plate     (natural 1.469; knee 2.351)
    5.8433f,   // 8  Warm Plate      (natural 2.922; knee 4.675)
    5.8439f,   // 9  Rich Chamber    (natural 2.922; knee 4.675)
    10.0f,     // 10 Concert Hall    (natural 6.742, capped; knee 8.000)
    3.6423f,   // 11 Lush Plate      (natural 1.821; knee 2.914)
    1.8429f,   // 12 Cathedral Space (natural 0.921; knee 1.474)
    4.0025f,   // 13 Deep Ambience   (natural 2.001; knee 3.202)
    4.8074f,   // 14 B15 Spring      (natural 2.404; knee 3.846)
    10.0f,     // 15 Small Room      (natural 6.970, capped; knee 8.000)
    10.0f,     // 16 Rich Plate      (natural 6.196, capped; knee 8.000)
    3.9283f,   // 17 Ocean Hall      (natural 1.964; knee 3.143)
    2.6589f,   // 18 Large Hall      (natural 1.329; knee 2.127)
    7.6076f,   // 19 Medium Hall     (natural 3.804; knee 6.086)
    5.2531f,   // 20 140 Plate       (natural 2.627; knee 4.202)
};

// Audit C4: the wrapper-level post-gain SAFETY bound -- the house saturateWet
// law CLASS (audit A4: C1-continuous knee, identity within the bound, never
// a hard corner; the span-to-knee ratio matches the engine's 0.5/2.0 law) --
// scaled PER MODE by kModePeakCeiling (fix S2 follow-up): identity to
// +-0.8*ceil, soft C1 knee asymptoting to ceil (span = 0.2*ceil, the old
// 0.3/1.2 ratio). The C4-era single +-1.5 convention squashed hot-mode
// dynamics (Room crest -8.4 dB, wet RMS -4.0/-7.2 dB at hot inputs); the
// per-mode ceilings keep every knee above its mode's natural peak at every
// calibration level (derivation: kModePeakCeiling). Applied post-trim,
// post-width-fold, pre-return: it is the safety knee for extreme input (hot
// source + max drive) and the second net for true runaways, NOT a limiter --
// normal renders stay inside the identity region (RackReverb.
// BurstRendersStayInIdentityRegion guards that), and the tail-window RMS law
// sits ~34 dB below every knee, so bounding transients never trades against
// level matching (ModeRmsWithin2Db). The knee uses the rational C1 form
// K + S*u/(u+S) rather than the engine's literal tanh: slope 1 at the join
// (S^2/S^2), same asymptote, strictly below it (the tanh ceiling is never
// reached), and ~5x cheaper per sample -- the CPU guard's sustained-DC
// stimulus parks several modes deep in the knee for 256+ blocks, where
// std::tanh cost +3..+6 us/block (Chamber +47%, Plate +26%); the rational
// form holds CPU at ~parity (see the C4 commit message).
// PostGainPeakWithinBound asserts the ceiling.
static inline float postGainBound(float x, float knee, float span) {
  const float ax = std::fabs(x);
  if (ax <= knee) return x;
  const float u = ax - knee;
  return std::copysign(knee + span * (u / (u + span)), x);
}

// Global wet scale: brings the engine's wet output level in line with the
// other reverb blocks (Studio/Retro/Conv) so the chain's shared mix taper
// (m = mix^2) produces the same perceived wet/dry balance at the same knob
// position. Tuned by the ReverbMixParity test (4-engine 4×3 table).
static constexpr float kWetScale = 1.0f;

// Audit B4: the mode-gain glide time constant (seconds). 50-100 ms was the
// mandated window; 75 ms is inaudible as a level move on a mode switch yet
// fast enough that the gain is table-exact (within the snap epsilon) well
// inside the ~200 ms a switched mode's new body takes to arrive.
static constexpr double kModeGainGlideSeconds = 0.075;

// Audit Wave D: the freeze hold geometry. The snapshot window is 2 s of wet
// audio (long enough that the loop period is not a pitch/beat artifact on a
// tail); the seam morph crossfades the loop wrap over 200 ms with an
// equal-power pair that reads the window tail BACKWARD -- time-reversal of
// noise-like tail content is spectrally transparent, so the wrap reads as a
// continuation, not an edit. The fade-in/out (live<->held crossfade) and the
// input-gate ramp are per-sample linear steps resolved at prepare()'s rate.
// Known limitation, documented: a static window replays its own level
// envelope periodically -- steady when frozen during a sustained signal (the
// pad use-case), a gentle pulse if the freeze captures an already-fast-
// decaying tail.
static constexpr double kFreezeLoopSeconds = 2.0;
static constexpr double kFreezeFadeInMs = 60.0;
static constexpr double kFreezeFadeOutMs = 120.0;
static constexpr double kFreezeGateMs = 8.0;
static constexpr double kFreezeMorphMs = 200.0;

const char* RackReverb::modeName(int mode) {
  switch (mode) {
    case 1:
      return "Plate";
    case 2:
      return "Chamber";
    case 3:
      return "Cathedral";
    case 4:
      return "Ambient";
    case 5:
      return "Hall";
    case 6:
      return "Spring";
    case 7:
      return "Modal Plate";
    case 8:
      return "Warm Plate";
    case 9:
      return "Rich Chamber";
    case 10:
      return "Concert Hall";
    case 11:
      return "Lush Plate";
    case 12:
      return "Cathedral Space";
    case 13:
      return "Deep Ambience";
    case 14:
      return "B15 Spring";
    case 15:
      return "Small Room";
    case 16:
      return "Rich Plate";
    case 17:
      return "Ocean Hall";
    case 18:
      return "Large Hall";
    case 19:
      return "Medium Hall";
    case 20:
      return "140 Plate";
    default:
      return "Room";
  }
}

// Audit Wave D: the freeze hold lifecycle helpers. releaseHold() clears the
// hold state + the snapshot window (the armed recorder latch persists -- it
// is a capability flag, and the window re-warms); ensureLoopBuffers()
// lazily allocates the window on the first freeze request, so a never-frozen
// block does zero freeze work (the default-off bit-identity law).
void RackReverb::releaseHold() {
  freezeTarget_ = false;
  freezeAlpha_ = 0.0f;
  freezeGateF_ = 1.0f;
  freezeRead_ = 0;
  loopWrite_ = 0;
  recordedSamples_ = 0;
  if (!loopL_.empty()) {
    std::fill(loopL_.begin(), loopL_.end(), 0.0f);
    std::fill(loopR_.begin(), loopR_.end(), 0.0f);
  }
}

void RackReverb::ensureLoopBuffers() {
  const int len =
      static_cast<int>(kFreezeLoopSeconds * hostSampleRate_ + 0.5);
  loopLen_ = len;
  if (static_cast<int>(loopL_.size()) != len) {
    loopL_.assign(static_cast<size_t>(len), 0.0f);
    loopR_.assign(static_cast<size_t>(len), 0.0f);
    loopWrite_ = 0;
    recordedSamples_ = 0;
    freezeRead_ = 0;
  }
}

void RackReverb::prepare(double sampleRate) {
  prepared_ = false;
  // The DSP resamples internally to its 24 kHz core (48 kHz in rate48 mode),
  // so it accepts the host (chain) rate directly; the 48 kHz chain domain
  // sits well inside the 22.05–192 kHz window the engine supports.
  const double sr = juce::jlimit(22050.0, 192000.0, sampleRate);
  hostSampleRate_ = sr;  // audit B4: the mode-gain glide rate
  // maxDecaySeconds = 10 matches the original VST3: the longest programs
  // (Cathedral / Ambient, feedback 0.91) need a generous tail.
  reverb_.prepare(sr, 10.0f);
  reverb_.reset();
  modeGainArmed_ = false;  // audit B4: snap the mode gain on the first render
  // Audit Wave D: the freeze step coefficients (host-rate dependent) + the
  // seam-morph equal-power table, and the hold release -- a fresh prepare
  // has no tail to hold. The armed recorder latch persists; the window
  // re-warms on the next request. The trailing setParams() below sees the
  // edge consumed (lastFrozenParam_ = params_.frozen) and lands live.
  alphaInStep_ = 1.0f / static_cast<float>(kFreezeFadeInMs * 0.001 * sr);
  alphaOutStep_ = 1.0f / static_cast<float>(kFreezeFadeOutMs * 0.001 * sr);
  gateStep_ = 1.0f / static_cast<float>(kFreezeGateMs * 0.001 * sr);
  morphX_ = juce::jmax(2, static_cast<int>(kFreezeMorphMs * 0.001 * sr + 0.5));
  morphW0_.assign(static_cast<size_t>(morphX_), 0.0f);
  morphW1_.assign(static_cast<size_t>(morphX_), 0.0f);
  for (int i = 0; i < morphX_; ++i) {
    const double v = static_cast<double>(i) / static_cast<double>(morphX_ - 1);
    morphW0_[static_cast<size_t>(i)] =
        static_cast<float>(std::cos(v * 0.5 * 3.14159265358979323846));
    morphW1_[static_cast<size_t>(i)] =
        static_cast<float>(std::sin(v * 0.5 * 3.14159265358979323846));
  }
  releaseHold();
  lastFrozenParam_ = params_.frozen;  // consume: prepare lands live
  // Audit W2-3: a freeze REQUESTED BEFORE this prepare used to be silently
  // dropped by the releaseHold + edge-consume pair above. Honour the latched
  // request (a host that set frozen=1 before the first prepare gets the hold
  // after the documented cold window), so the request is not lost.
  if (freezeRequestPending_ && params_.frozen >= 0.5) {
    freezeTarget_ = true;
    freezeArmed_ = true;
    ensureLoopBuffers();
  }
  prepared_ = true;
  setParams(params_);
}

void RackReverb::reset() {
  if (prepared_)
    reverb_.reset();
  modeGainArmed_ = false;  // audit B4: the tail is gone; re-snap the mode gain
  // Audit Wave D: an engine reset destroys the held tail -- release the hold
  // (the armed recorder latch persists; the window re-warms) and consume the
  // edge so a reset never re-freezes spontaneously.
  releaseHold();
  lastFrozenParam_ = params_.frozen;
  freezeRequestPending_ = false;  // Audit W2-3: a reset never re-freezes
                                  // spontaneously (the prepare latch law)
}

void RackReverb::remapFromFields(const Params& p) {
  feedback_ = static_cast<float>(
      kMinDecayFb + (kMaxDecayFb - kMinDecayFb) * p.decay);
  hfDampHz_ = static_cast<float>(
      kMinDampHz + (kMaxDampHz - kMinDampHz) * p.damp);
  preDelayMs_ = static_cast<float>(kMaxPreMs * p.pre);
  allpassFeedback_ = static_cast<float>(
      kMinDiffuseFb + (kMaxDiffuseFb - kMinDiffuseFb) * p.diffuse);
  // The Early knob law is the single shared position->gain mapping: the
  // design reference is the mode's earlyLevel (the preset position the law
  // fixes), so a preset-position push lands the exact design gain and any
  // knob excursion above it compresses toward 1.5x design (see earlyKnobLaw).
  earlyLevel_ = static_cast<float>(
      earlyKnobLaw(p.early, static_cast<double>(presetTable(lastMode_).earlyLevel)));
  lateLevel_ = static_cast<float>(p.late);
  // tone3000: the mode's baseDelayScale multiplies the size-mapped base delay
  // (Plate: 0.15 -- 12 combs at 6 ms; every other mode: 1.0).
  baseDelayMs_ = static_cast<float>(
      (kMinBaseDelayMs + (kMaxBaseDelayMs - kMinBaseDelayMs) * p.size)
      * presetTable(lastMode_).baseDelayScale);
  dark_ = static_cast<float>(p.dark);
  hp_ = static_cast<float>(p.hp);
  // tone3000: modRate/modDepth are free character controls applied
  // unconditionally in setParams() (see there) -- NOT remapped here, so the
  // 9-field tone-preset gate no longer leaves the mod knobs dead in the
  // pure-preset state.
  numCombs_ = juce::jlimit(kMinCombs, kMaxCombs,
      kMinCombs + static_cast<int>(std::lround((kMaxCombs - kMinCombs) * p.size)));
}

void RackReverb::loadPreset(int mode) {
  const Mode& m = presetTable(mode);
  preDelayMs_ = m.preDelayMs;
  hfDampHz_ = m.hfDampHz;
  numCombs_ = m.numCombs;
  feedback_ = m.feedback;
  allpassFeedback_ = m.allpassFeedback;
  earlyPattern_ = m.earlyPattern;
  // tone3000: Room runs the discrete image-source taps; every other mode
  // keeps the legacy earlyPattern burst (earlyStyle 0 = bit-identical path).
  earlyStyle_ = (mode == 0 || mode == 15) ? 1 : 0;  // Room + Small Room run the image taps
  // Routed through the same law as remapFromFields(): the law's fixed point
  // law(design, design) == design keeps the EXACT preset early gain in force
  // while the fields sit at the preset position (preset intent survives the
  // knob-law reshape by construction).
  earlyLevel_ = static_cast<float>(
      earlyKnobLaw(static_cast<double>(m.earlyLevel),
                   static_cast<double>(m.earlyLevel)));
  lateLevel_ = m.lateLevel;
  baseDelayMs_ = m.baseDelayMs;
  dark_ = m.dark;
  hp_ = m.hp;
  // tone3000: per-mode stage levels (internal, not knobs; 0 = off).
  fdnLevel_ = m.fdnLevel;
  shimmerLevel_ = m.shimmerLevel;
  hallTankLevel_ = m.hallTankLevel;
  springLevel_ = m.springLevel;
  fillLevel_ = m.fillLevel;
  tankLoopGain_ = m.tankLoopGain;  // tone3000: tank decay (per-mode T60)
  tankDelayScale_ = m.tankDelayScale;  // tone3000 (modal-plate fix): tank delay scale
  // tone3000 (Hall family uniqueness pass A): per-mode temporal/stereo identity.
  // (The per-mode combModRate/combModDepth are no longer seeded here -- the
  // mod knobs are free character controls applied unconditionally in
  // setParams(); see the Mode.combModRate LEGACY note.)
  fdnLfoLevel_ = m.fdnLfoLevel;
  stereoSpread_ = m.stereoSpread;
  // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers.
  combPeakHz_ = m.combPeakHz;
  combPeakQ_ = m.combPeakQ;
  combPeakDb_ = m.combPeakDb;
  combTaper_ = m.combTaper;
  tankHfShelfHz_ = m.tankHfShelfHz;
  tankHfShelfDb_ = m.tankHfShelfDb;
  earlyTapSlope_ = m.earlyTapSlope;  // tone3000 (audit C3): per-tap early LPF slope
  earlyFeedMono_ = m.earlyFeedMono;  // tone3000 (wetness restore 2026-12-10): mono-sourced early feed
  presetFields_ = presetForMode(mode);
  presetActive_ = true;
}

bool RackReverb::fieldsAtPreset(const Params& p) const {
  const Preset9& f = presetFields_;
  constexpr double kEps = 1e-6;
  return std::fabs(p.decay - f.decay) <= kEps &&
         std::fabs(p.damp - f.damp) <= kEps &&
         std::fabs(p.pre - f.pre) <= kEps &&
         std::fabs(p.diffuse - f.diffuse) <= kEps &&
         std::fabs(p.early - f.early) <= kEps &&
         std::fabs(p.late - f.late) <= kEps &&
         std::fabs(p.size - f.size) <= kEps &&
         std::fabs(p.dark - f.dark) <= kEps &&
         std::fabs(p.hp - f.hp) <= kEps;
}

// Audit B3: the knob-domain clamp setParams()/setParamsFromState() apply to an
// incoming Params (the UI push path clamps per field in ProcessorChain.cpp's
// setBlockParam; this mirrors it so a direct engine caller lands the same
// state the UI push produces).
static RackReverb::Params clampForEngine(RackReverb::Params p) {
  p.mode = juce::jlimit(0, RackReverb::kNumModes - 1, p.mode);
  p.decay = juce::jlimit(0.0, 1.0, p.decay);
  p.damp = juce::jlimit(0.0, 1.0, p.damp);
  p.pre = juce::jlimit(0.0, 1.0, p.pre);
  p.diffuse = juce::jlimit(0.0, 1.0, p.diffuse);
  p.early = juce::jlimit(0.0, 1.0, p.early);
  p.late = juce::jlimit(0.0, 1.0, p.late);
  p.size = juce::jlimit(0.0, 1.0, p.size);
  p.bits = juce::jlimit(0.0, 3.0, p.bits);
  p.noise = juce::jlimit(0.0, 1.0, p.noise);
  p.dark = juce::jlimit(0.0, 1.0, p.dark);
  p.hp = juce::jlimit(0.0, 1.0, p.hp);
  p.drive = juce::jlimit(0.0, 1.0, p.drive);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.rate48 = juce::jlimit(0.0, 1.0, p.rate48);
  p.modRate = juce::jlimit(0.01, 1.0, p.modRate);
  p.modDepth = juce::jlimit(0.0, 1.0, p.modDepth);
  p.vint = (p.vint >= 0.5) ? 1.0 : 0.0;
  // Audit Wave D: the freeze latch snaps to a clean 0/1 (same discipline).
  p.frozen = (p.frozen >= 0.5) ? 1.0 : 0.0;
  return p;
}

void RackReverb::setParams(const Params& in) {
  Params p = clampForEngine(in);
  // The Vint latch: on an actual 0<->1 flip, re-seed the four fidelity params
  // (rate48/bits/noise/hp). 1 = 24 kHz / 12-bit / 80 Hz vintage floor; 0 =
  // 48 kHz / 24-bit / clean / 20 Hz hi-fi. After the latch the knobs stay
  // free: a no-op toggle (vint unchanged) leaves them alone, and a later
  // manual knob move (vint unchanged) is not overridden. The reseed writes
  // into the local p so params_ and the engine both see the latched values
  // (the UI mirrors this on the block fields, mirroring openModeMenu's mode
  // re-seed push).
  if (p.vint != lastVint_) {
    if (p.vint >= 0.5) {
      p.rate48 = 0.0;  // 24 kHz internal
      p.bits = 1.0;    // 12-bit detent
      p.noise = 0.0;   // dither OFF (noise 0 generates nothing)
      p.hp = 0.125;    // 80 Hz vintage floor
    } else {
      p.rate48 = 1.0;  // 48 kHz internal
      p.bits = 3.0;    // 24-bit detent
      p.noise = 0.0;   // dither OFF (noise 0 generates nothing)
      p.hp = 0.0;      // 20 Hz
    }
    lastVint_ = p.vint;
  }
  // Audit Wave D: the freeze request edge (the lastVint_ pattern). A request
  // arms the snapshot recorder (lazy: the window buffers allocate on the
  // first request, so a never-frozen block does zero freeze work); a release
  // lets the hold fade out in process(). The rate-flip release inside
  // applyToEngine consumes this edge, so a 24k/48k or Vint flip lands live
  // without a spontaneous re-freeze.
  if (p.frozen != lastFrozenParam_) {
    if (p.frozen >= 0.5) {
      freezeTarget_ = true;
      freezeArmed_ = true;
      ensureLoopBuffers();
      freezeRequestPending_ = true;  // Audit W2-3: honoured by the NEXT
                                     // prepare too (request-before-prepare)
    } else {
      freezeTarget_ = false;
      freezeRequestPending_ = false;
    }
    lastFrozenParam_ = p.frozen;
  }
  // tone3000 (Hall/Plate uniqueness pass B): mode-preset drive reseed (latch
  // pattern). On an actual mode change, the mode's preset writes its drive
  // into the 0..1 drive field; the user's Drive knob stays free afterward (a
  // later move is not overridden). 0 for the 18 modes without drive.
  // Audit B5: the same latch re-seeds the free modRate/modDepth knobs from the
  // mode's combModRate/combModDepth re-seed source -- but ONLY for a row that
  // carries modulation (combModDepth > 0). One current row does: Concert Hall
  // (10) at 0.3 Hz / 0.08, so switching to it arms the comb LFO; the other 20
  // rows carry 0 (the hall family's motion otherwise lives in
  // fdnLfoLevel/stereoSpread) and the latch is a no-op for them. State-
  // compatible: only a fresh mode switch is affected; after it the knobs stay
  // free (a later move is not overridden), the drive-latch contract.
  if (p.mode != lastMode_) {
    p.drive = presetTable(p.mode).drive;
    const Mode& mm = presetTable(p.mode);
    if (mm.combModDepth > 0.0f) {
      p.modRate = juce::jlimit(0.01, 1.0, static_cast<double>(mm.combModRate));
      p.modDepth = juce::jlimit(0.0, 1.0, static_cast<double>(mm.combModDepth));
    }
  }
  params_ = p;
  // Mode-as-preset-loader: a mode change re-seeds the nine mapped DSP
  // values with the EXACT preset table numbers. While the fields sit at the
  // preset's re-seed positions the exact values stay in force; the first
  // knob move switches to field-driven values. The engine glides the
  // continuous values toward their targets (processStereo's morph) AND the
  // per-mode output trim glides (process()'s kModeGain glide, audit B4), so
  // a mode change morphs instead of clicking -- including across the table's
  // full 23.4 dB gain span.
  if (p.mode != lastMode_) {
    lastMode_ = p.mode;
    loadPreset(p.mode);
  }
  // Audit B3 (push-path completion): the UI pushes the re-seed fields one
  // setBlockParam at a time (EffectTile pushPreset), so the INTERMEDIATE
  // pushes sit off-preset and remap -- clearing presetActive_. The completing
  // push (all nine fields at the preset positions) must then RESTORE the exact
  // preset via loadPreset, not remap the fields: for a mode whose re-seed is
  // clamped into the knob domain (6/11/14/16) the remap of the clamped fields
  // does NOT invert back to the row values (mode 16: size 1.0 remaps to 12
  // combs @ 6 ms instead of the tuned 10 @ 8 ms). loadPreset is idempotent
  // while already at the preset, so the steady state is unchanged; dragging a
  // knob back to its preset position likewise restores the exact preset, per
  // the contract above.
  if (fieldsAtPreset(p)) {
    if (!presetActive_) {
      loadPreset(p.mode);
      presetActive_ = true;
    }
  } else {
    remapFromFields(p);
    presetActive_ = false;
  }
  applyToEngine(p);
}

void RackReverb::setParamsFromState(const Params& in) {
  Params p = clampForEngine(in);
  // Audit Wave D: a state restore always lands LIVE -- freeze is transient
  // (never persisted; the four state places do not carry it), and any hold
  // in flight is released here.
  p.frozen = 0.0;
  releaseHold();
  lastFrozenParam_ = 0.0;
  freezeRequestPending_ = false;  // Audit W2-3: the state's live landing law
                                  // also clears a pending pre-prepare request
  params_ = p;
  // Sync the latches WITHOUT re-seeding (audit B6): the saved state is legal
  // as-is -- a saved vint = 1 with post-latch free knobs (bits moved to 2.0)
  // must not re-latch, and a saved mode != 5 with user drive must not have the
  // drive forced to the mode preset. lastMode_/lastVint_ adopt the saved
  // values so the NEXT live toggle/mode-change still latches on its real edge.
  lastMode_ = p.mode;
  lastVint_ = p.vint;
  // loadPreset establishes the mode's exact mapped state + presetFields_ (the
  // re-seed table); the saved fields then decide: at the preset positions the
  // exact preset values stay in force, anywhere else the fields remap exactly
  // as the live path would.
  loadPreset(p.mode);
  if (!fieldsAtPreset(p)) {
    remapFromFields(p);
    presetActive_ = false;
  }
  applyToEngine(p);
}

void RackReverb::applyToEngine(const Params& p) {
  const int bitIndex = static_cast<int>(std::lround(p.bits));  // 0/1/2/3 -> 8/12/16/24
  reverb_.setBitDepth(bitIndex);
  reverb_.setNoise(p.noise);
  // The 48k button switches the internal line rate. On an actual 24k<->48k
  // flip, setInternalRate re-arms the anti-alias filters at the new rate's
  // cutoff AND clears the comb/allpass/pre-delay state; a no-op switch leaves
  // the engine untouched.
  const double newRate = (p.rate48 >= 0.5) ? 48000.0 : 24000.0;
  if (newRate != internalRate_) {
    internalRate_ = newRate;
    reverb_.setInternalRate(newRate);
    // Audit Wave D: setInternalRate clears the comb/allpass/pre-delay state
    // -- a held tail cannot survive the flip, so the freeze releases here
    // (both the 24k/48k button and the Vint latch route through this path).
    // The edge is consumed (lastFrozenParam_ = p.frozen): no spontaneous
    // re-freeze; a fresh 0->1 toggle re-arms (cold window -> gate+drain ->
    // the hold engages once the window is warm).
    releaseHold();
    lastFrozenParam_ = p.frozen;
  }
  // Output filters + in-loop low-end damping (6..12 kHz LP / 20..500 Hz HP;
  // the effective dark_/hp_ are mode re-seedable, defaults land on the
  // stock 7.0 kHz / 80 Hz). The in-loop 1-pole HP runs at the SAME cutoff as
  // the post HP; the engine carries the ~20 Hz DC floor itself.
  const double lpHz = kMinDarkHz + (kMaxDarkHz - kMinDarkHz) * dark_;
  const double hpHz = kMinHpHz + (kMaxHpHz - kMinHpHz) * hp_;
  reverb_.setOutputFilters(hpHz, lpHz);
  // tone3000: per-mode tank decay (the figure-8 loop gain < 1 gives the tank
  // modes their T60; 0 for the non-tank modes whose tank is gated off).
  reverb_.setTankLoopGain(tankLoopGain_);
  reverb_.setTankDelayScale(tankDelayScale_);  // tone3000 (modal-plate fix)
  // tone3000 (Hall family uniqueness pass A): per-mode temporal/stereo identity.
  reverb_.setStereoSpread(stereoSpread_);
  reverb_.setFdnLfoLevel(fdnLfoLevel_);
  // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers (the
  // comb PEQ + gain taper and the post-tank HF shelf; all bit-identical at the
  // stock defaults). Drive is applied below from the latched p.drive.
  reverb_.setCombPeak(combPeakHz_, combPeakQ_, combPeakDb_);
  reverb_.setCombTaper(combTaper_);
  reverb_.setTankHfShelf(tankHfShelfHz_, tankHfShelfDb_);
  reverb_.setEarlyTapSlope(earlyTapSlope_);  // tone3000 (audit C3)
  reverb_.setEarlyFeedMono(earlyFeedMono_);  // tone3000 (wetness restore 2026-12-10)
  inLoopHpA_ = static_cast<float>(
      1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / internalRate_));
  // tone3000: per-comb-count wet trim (8-comb reference level) so the
  // output level stays roughly constant across the 4..12 comb range.
  wetTrim_ = (numCombs_ > 0)
      ? static_cast<float>(std::sqrt(8.0 / static_cast<double>(numCombs_)))
      : 1.0f;
  // Drive: +0..+12 dB (0 dB at 0), applied before the anti-alias stage.
  reverb_.setDrive(static_cast<float>(std::pow(10.0, 0.6 * p.drive)));
  // Sine-LFO read-tap wobble, driven DIRECTLY by the user's modRate/modDepth
  // knobs -- a free character control (like bits/noise/drive/width), applied
  // unconditionally and NOT gated behind the 9-field tone-preset check. (Fix:
  // mod was previously read only in remapFromFields(), which the 9-field
  // fieldsAtPreset() gate skipped in the pure-preset state -- so the mod
  // knobs were dead until a tone knob moved. Now they're always live.)
  // modDepth = 0 keeps the engine bit-identical (the modulation term is
  // skipped entirely). The same pair also drives the tank read taps (Lush
  // Plate / hybrid modes) and the spring loop (Spring / B15 Spring); both are
  // bit-identical at modDepth 0 and inert in modes without that stage.
  combModRate_ = static_cast<float>(p.modRate);
  combModDepth_ = static_cast<float>(p.modDepth);
  reverb_.setCombModulation(combModRate_, combModDepth_);
  reverb_.setTankModulation(combModRate_, combModDepth_);
  reverb_.setSpringModulation(combModRate_, combModDepth_);
}

void RackReverb::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numSamples <= 0)
    return;

  // The engine clamps each processStereo() call to its maxHost = 8192
  // (reverbbuffer.cpp sizes tempDownL/R to 8192 and std::min's numSamples
  // against it), so a single call on a longer buffer would leave the tail
  // unwet (silence). The chain can hand us blocks up to 65536 frames (base
  // 8192 x oversample 8), so we chunk into <= kMaxEngineBlock-frame pieces and
  // process each one. The engine is stateful (delay lines / combs persist
  // across calls), so chunking is sample-identical to one long call and keeps
  // the core engine files untouched.
  if (wetScratch_.getNumChannels() < 2 || wetScratch_.getNumSamples() < kMaxEngineBlock)
    wetScratch_.setSize(2, kMaxEngineBlock, false, false, true);
  // Audit C4: the input copy the per-mode pre-scale is applied into -- the
  // engine must never see the caller buffer scaled (the same buffer the
  // wet-replace writes back into at the end of the chunk).
  if (inScratch_.getNumChannels() < 2 || inScratch_.getNumSamples() < kMaxEngineBlock)
    inScratch_.setSize(2, kMaxEngineBlock, false, false, true);

  float* inLBase = buffer.getWritePointer(0);
  float* inRBase = (numChannels > 1) ? buffer.getWritePointer(1) : inLBase;
  float* outL = wetScratch_.getWritePointer(0);
  float* outR = wetScratch_.getWritePointer(1);
  float* inScratchL = inScratch_.getWritePointer(0);
  float* inScratchR = inScratch_.getWritePointer(1);

  // Audit C4: the split level match's two halves + the shared B4 glide
  // coefficient, resolved once per call (lastMode_ is stable across the call;
  // setParams runs between blocks). The arm-snap lands both halves together
  // on the first render after prepare()/reset().
  const float mgTarget = kModeGain[static_cast<size_t>(lastMode_)] * kWetScale;
  const float scTarget = kModeInputScale[static_cast<size_t>(lastMode_)];
  // tone3000 (fix S2 follow-up): the per-mode ceiling's knee/span, resolved
  // once per call with mgTarget (lastMode_ is stable across the call). The
  // ceiling is a compression THRESHOLD, not a level, so it switches with the
  // mode -- no glide (a glide would sweep the threshold through material
  // mid-switch, and by construction nothing real lives above any knee).
  const float peakCeil = kModePeakCeiling[static_cast<size_t>(lastMode_)];
  const float peakKnee = 0.8f * peakCeil;
  const float peakSpan = peakCeil - peakKnee;
  const float glideA = static_cast<float>(
      1.0 - std::exp(-1.0 / (kModeGainGlideSeconds * hostSampleRate_)));
  if (!modeGainArmed_) {
    modeGain_ = mgTarget;
    modeScale_ = scTarget;
    modeGainArmed_ = true;
  }

  // Audit Wave D: the freeze mechanism, resolved once per call (setParams
  // runs between blocks; the members are stable across the call). freezeArmed_
  // latches on the first request -- a never-frozen block runs the EXACT
  // pre-freeze input loop and skips every freeze branch below (the
  // default-off bit-identity law, pinned by FreezeDefaultOffBitIdentity).
  const bool freezeMech = freezeArmed_;

  for (int offset = 0; offset < numSamples; offset += kMaxEngineBlock) {
    const int n = juce::jmin(kMaxEngineBlock, numSamples - offset);
    // Audit C4: the per-mode input pre-scale, per-sample through the same
    // glide and settle-snap as the residual trim (both halves land together).
    // Mono duplication is per chunk: a mono buffer feeds L into both inputs.
    const float* srcR = (numChannels > 1) ? inRBase + offset : inLBase + offset;
    // Audit Wave D: the hold bookkeeping (chunk level). engineHeld = the
    // engine is paused (steady hold: alpha 1 + the request live); freezeMixes
    // = the live<->held crossfade owns this chunk (engage, fade-in, hold
    // fill, or release). The engage captures the read start at the window's
    // oldest slot; the release-from-hold steps alpha below 1.0 FIRST so the
    // engine resumes on this very chunk (the held tail continues from its
    // frozen state -- no tail jump, no re-seed).
    bool engineHeld = false;
    bool freezeMixes = false;
    if (freezeMech) {
      if (freezeTarget_) {
        if (freezeAlpha_ >= 1.0f) {
          engineHeld = true;
          freezeMixes = true;
        } else if (freezeAlpha_ > 0.0f) {
          freezeMixes = true;  // fade-in in flight
        } else if (recordedSamples_ >= loopLen_) {
          freezeRead_ = static_cast<int>(loopWrite_ % loopLen_);  // engage
          freezeMixes = true;
        }
        // else: cold request -- gate + drain while the window captures (the
        // documented first-freeze behaviour); no hold this chunk.
      } else if (freezeAlpha_ > 0.0f) {
        if (freezeAlpha_ >= 1.0f)
          freezeAlpha_ = 1.0f - alphaOutStep_;  // release: engine resumes now
        freezeMixes = true;
      }
    }
    // Audit Wave D: the input copy. The pre-freeze loop runs whenever the
    // mechanism is idle (never armed, or armed with the gate settled at
    // exactly 1.0 and no request in flight) -- bit-identical, zero added
    // per-sample work. The gated variant ramps the input gate per sample
    // (the request mutes over kFreezeGateMs, the release unmutes);
    // inL/inR x 1.0f is bit-exact while the gate settles high.
    const bool gateLoop =
        freezeMech && (freezeGateF_ != 1.0f || freezeTarget_);
    if (!gateLoop) {
      for (int i = 0; i < n; ++i) {
        // tone3000 (CPU): settled-glide skip. Once modeScale_ == scTarget
        // BITWISE the one-pole update is the identity -- (scTarget -
        // modeScale_) == +0.0f, * glideA (positive) = +0.0f, += +0.0f is a
        // no-op for any modeScale_ != -0.0f (x + +0.0f == x under RNE except
        // -0.0f), and the snap re-assigns the same value. -0.0f is
        // unreachable: every kModeInputScale entry is a positive gain (smallest
        // 0.7688627; Room = 1.0) and the one-pole stays inside the convex
        // hull of two positive values, so modeScale_ is always positive.
        // scTarget only moves between blocks (setParams / mode switch); the
        // per-sample equality check is the simplest exact guard -- during a
        // glide the one-pole keeps evolving exactly as before.
        if (modeScale_ != scTarget) {
          modeScale_ += (scTarget - modeScale_) * glideA;
          if (std::fabs(scTarget - modeScale_) <= 1e-7f * scTarget)
            modeScale_ = scTarget;  // settled: the table value, bit-exact
        }
        inScratchL[i] = inLBase[offset + i] * modeScale_;
        inScratchR[i] = srcR[i] * modeScale_;
      }
    } else {
      for (int i = 0; i < n; ++i) {
        if (modeScale_ != scTarget) {  // settled: identity (see above)
          modeScale_ += (scTarget - modeScale_) * glideA;
          if (std::fabs(scTarget - modeScale_) <= 1e-7f * scTarget)
            modeScale_ = scTarget;
        }
        const float gT = freezeTarget_ ? 0.0f : 1.0f;
        float d = gT - freezeGateF_;
        if (d > gateStep_)
          d = gateStep_;
        else if (d < -gateStep_)
          d = -gateStep_;
        freezeGateF_ += d;
        inScratchL[i] = inLBase[offset + i] * modeScale_ * freezeGateF_;
        inScratchR[i] = srcR[i] * modeScale_ * freezeGateF_;
      }
    }
    if (!engineHeld) {
      reverb_.processStereo(
          inScratchL, outL,
          inScratchR, outR, n,
          preDelayMs_, hfDampHz_, numCombs_, feedback_, allpassFeedback_,
          earlyPattern_, earlyStyle_, earlyLevel_, lateLevel_, baseDelayMs_,
          inLoopHpA_, wetTrim_, fdnLevel_, shimmerLevel_, hallTankLevel_,
          springLevel_, fillLevel_);
      // Audit Wave D: record the live wet into the snapshot window --
      // side-channel only (reads the engine output, writes the private loop
      // buffers; no render state is touched). Runs only while armed, fully
      // live, and not crossfading: the window freezes when playback starts
      // (freezeMixes), so a hold never reads a slot being written.
      if (freezeMech && freezeAlpha_ == 0.0f && !freezeMixes) {
        int wpos = static_cast<int>(loopWrite_ % loopLen_);
        float* wL = loopL_.data();
        float* wR = loopR_.data();
        for (int i = 0; i < n; ++i) {
          wL[wpos] = outL[i];
          wR[wpos] = outR[i];
          if (++wpos == loopLen_)
            wpos = 0;
        }
        loopWrite_ += n;
        recordedSamples_ += n;
      }
    }
    // Audit Wave D: the live<->held crossfade. Output = (1-a)*live + a*held
    // with a ramping toward the request (in) or away from it (out); at a ==
    // 1 the engine was skipped and the stale scratch reads multiply by
    // exactly 0.0 (the held sample passes through exact). At a == 0 the
    // blend is skipped (the live output stands -- no +/-0.0 sign flip on a
    // silent live sample). The held read morphs the loop wrap over the
    // first morphX_ positions (equal-power, tail read BACKWARD); the width
    // fold, mode-gain glide and postGainBound below then treat the held
    // signal exactly like live wet (the C4 bound law covers it).
    // Stereo WIDTH of the wet (M/S fold, mirrors RackDelay.cpp), extended
    // mono->stereo->extended scheme: width 0..1 maps to side gain 0..2, with
    // noon (width=0.5) = native stereo (w==1.0 -- the guard skips the fold
    // there, keeping the default bit-identical), width=0 collapses to the
    // mono mid on both channels, width=1 extends to 2x side gain.
    const float w = static_cast<float>(2.0 * params_.width);
    // tone3000 (CPU): NON-DEFAULT-path pass fusion. The crossfade, the width
    // fold and the mode-gain+postGainBound pass are consecutive per-sample
    // passes over outL/outR with no cross-sample reads (each sample's ops
    // touch only same-index values; the one-pole states -- freezeAlpha_ /
    // freezeRead_ / modeGain_ -- evolve in sample order WITHIN each pass),
    // so a fused loop preserving the per-sample order crossfade(i) ->
    // fold(i) -> gain(i) -> bound(i) is bit-identical by construction:
    // fusion changes memory traffic only. The DEFAULT digest path (w ==
    // 1.0f) keeps today's standalone loops -- zero digest risk comes from
    // only fusing when the fold is armed. The freeze-record loop and the
    // pre-scale loops are NOT fused (different buffers / order law); the
    // engineHeld chunks still run these passes outside any engine guard.
    if (w != 1.0f && freezeMixes) {
      for (int i = 0; i < n; ++i) {
        // Crossfade body -- mirrors the standalone loop below exactly.
        if (freezeTarget_) {
          freezeAlpha_ += alphaInStep_;
          if (freezeAlpha_ >= 1.0f)
            freezeAlpha_ = 1.0f;
        } else {
          freezeAlpha_ -= alphaOutStep_;
          if (freezeAlpha_ <= 0.0f)
            freezeAlpha_ = 0.0f;
        }
        const int p = freezeRead_;
        float heldL, heldR;
        if (p < morphX_) {
          const float w0 = morphW0_[static_cast<size_t>(p)];
          const float w1 = morphW1_[static_cast<size_t>(p)];
          const int q = loopLen_ - 1 - p;
          heldL = w0 * loopL_[static_cast<size_t>(q)] +
                  w1 * loopL_[static_cast<size_t>(p)];
          heldR = w0 * loopR_[static_cast<size_t>(q)] +
                  w1 * loopR_[static_cast<size_t>(p)];
        } else {
          heldL = loopL_[static_cast<size_t>(p)];
          heldR = loopR_[static_cast<size_t>(p)];
        }
        if (++freezeRead_ == loopLen_)
          freezeRead_ = 0;
        // Audit W2-3: finite-gate the held read (same law as standalone).
        if (!std::isfinite(heldL))
          heldL = 0.0f;
        if (!std::isfinite(heldR))
          heldR = 0.0f;
        const float a = freezeAlpha_;
        if (a != 0.0f) {
          if (a >= 1.0f) {
            // Steady hold: assign the held sample directly (bit-identical
            // for finite stale scratch: 0*x + 1*y == y; same law as below).
            outL[i] = heldL;
            outR[i] = heldR;
          } else {
            outL[i] = (1.0f - a) * outL[i] + a * heldL;
            outR[i] = (1.0f - a) * outR[i] + a * heldR;
          }
        }
        // Width fold (w != 1.0f branch guard, hoisted out of the loop).
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
        // Mode-gain glide (settled skip: fixed-point identity, see the
        // standalone loop) + data-dependent postGainBound, per sample.
        if (modeGain_ != mgTarget) {
          modeGain_ += (mgTarget - modeGain_) * glideA;
          if (std::fabs(mgTarget - modeGain_) <= 1e-7f * mgTarget)
            modeGain_ = mgTarget;
        }
        outL[i] = postGainBound(outL[i] * modeGain_, peakKnee, peakSpan);
        outR[i] = postGainBound(outR[i] * modeGain_, peakKnee, peakSpan);
      }
    } else if (w != 1.0f) {
      for (int i = 0; i < n; ++i) {
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
        if (modeGain_ != mgTarget) {
          modeGain_ += (mgTarget - modeGain_) * glideA;
          if (std::fabs(mgTarget - modeGain_) <= 1e-7f * mgTarget)
            modeGain_ = mgTarget;
        }
        outL[i] = postGainBound(outL[i] * modeGain_, peakKnee, peakSpan);
        outR[i] = postGainBound(outR[i] * modeGain_, peakKnee, peakSpan);
      }
    } else {
      if (freezeMixes) {
        for (int i = 0; i < n; ++i) {
          if (freezeTarget_) {
            freezeAlpha_ += alphaInStep_;
            if (freezeAlpha_ >= 1.0f)
              freezeAlpha_ = 1.0f;
          } else {
            freezeAlpha_ -= alphaOutStep_;
            if (freezeAlpha_ <= 0.0f)
              freezeAlpha_ = 0.0f;
          }
          const int p = freezeRead_;
          float heldL, heldR;
          if (p < morphX_) {
            const float w0 = morphW0_[static_cast<size_t>(p)];
            const float w1 = morphW1_[static_cast<size_t>(p)];
            const int q = loopLen_ - 1 - p;
            heldL = w0 * loopL_[static_cast<size_t>(q)] +
                    w1 * loopL_[static_cast<size_t>(p)];
            heldR = w0 * loopR_[static_cast<size_t>(q)] +
                    w1 * loopR_[static_cast<size_t>(p)];
          } else {
            heldL = loopL_[static_cast<size_t>(p)];
            heldR = loopR_[static_cast<size_t>(p)];
          }
          if (++freezeRead_ == loopLen_)
            freezeRead_ = 0;
          // Audit W2-3: finite-gate the held read. The window records gated
          // input, but a non-finite input sample inside the capture window
          // would otherwise ride the hold out forever (the engine is paused;
          // nothing downstream refreshes it).
          if (!std::isfinite(heldL))
            heldL = 0.0f;
          if (!std::isfinite(heldR))
            heldR = 0.0f;
          const float a = freezeAlpha_;
          if (a != 0.0f) {
            if (a >= 1.0f) {
              // Steady hold: the engine was SKIPPED this chunk, so outL/outR
              // hold stale scratch -- the old blend multiplied it by exactly
              // 0.0, which is NaN for a non-finite stale value (0 * inf = NaN)
              // and the a==1 hold is precisely where the engine never runs to
              // refresh the scratch. Assign the held sample directly (bit-
              // identical for finite scratch: 0*x + 1*y == y).
              outL[i] = heldL;
              outR[i] = heldR;
            } else {
              outL[i] = (1.0f - a) * outL[i] + a * heldL;
              outR[i] = (1.0f - a) * outR[i] + a * heldR;
            }
          }
        }
      }
      // tone3000 (2026-12-01): static per-mode output trim (kModeGain) -- post
      // width fold, pre return (the level-normalization pass; see the table
      // comment). Audit B4: applied through a per-sample glide (modeGain_) toward
      // the active mode's table value instead of a per-chunk constant -- the
      // per-mode level span stepped the wet level on every mode switch over a
      // continuous tail. The glide (~75 ms time constant) removes the step; once
      // settled it snaps to the table value EXACTLY, so the steady state stays
      // bit-identical to kModeGain and the level-normalization / bit-identity
      // renders are unchanged. A fresh engine (prepare/reset) has no tail to
      // protect and snaps immediately. Audit C4: mgTarget/scTarget/glideA and
      // the arm-snap hoisted above the chunk loop (the input pre-scale needs
      // them before the engine call); the residual trim is the small x2 half of
      // the split level match, and postGainBound -- the wrapper-level safety
      // knee for the wet-ceiling convention -- is fused into the same per-sample
      // pass (post-trim, post-fold: it bounds the actual output, width fold
      // included).
      for (int i = 0; i < n; ++i) {
        // tone3000 (CPU): settled-glide skip, same fixed-point argument as the
        // pre-scale loop above -- every kModeGain entry is positive (smallest
        // 0.564417), so modeGain_ is never -0.0f and the settled update is the
        // identity. postGainBound is DATA-dependent and stays per-sample below.
        if (modeGain_ != mgTarget) {
          modeGain_ += (mgTarget - modeGain_) * glideA;
          if (std::fabs(mgTarget - modeGain_) <= 1e-7f * mgTarget)
            modeGain_ = mgTarget;  // settled: the table value, bit-exact
        }
        outL[i] = postGainBound(outL[i] * modeGain_, peakKnee, peakSpan);
        outR[i] = postGainBound(outR[i] * modeGain_, peakKnee, peakSpan);
      }
    }
    // Wet-replace this chunk in place (mirrors RetroReverb); the chain's Mix
    // handles the dry/wet blend.
    buffer.copyFrom(0, offset, wetScratch_, 0, 0, n);
    if (numChannels > 1)
      buffer.copyFrom(1, offset, wetScratch_, 1, 0, n);
  }
}

int RackReverb::latencySamples() const { return 0; }
