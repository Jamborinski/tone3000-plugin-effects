#include "RackReverb.h"

#include <cmath>

// The 21 mode presets (8 families: Room/Plate/Modal Plate/Chamber/Hall/
// Cathedral/Ambience/Spring). Values: preDelayMs, hfDampHz, numCombs,
// feedback, allpassFeedback, earlyPattern, earlyLevel, lateLevel, baseDelayMs,
// baseDelayScale (tone3000: per-mode base-delay multiplier, internal),
// dark, hp (the last two are 0..1 per-mode targets for the dark/hp curves),
// fdnLevel (tone3000: 64-line FDN diffusion mix; Cathedral 0.70, rest 0),
// shimmerLevel (tone3000: detuning shimmer-tail mix; Ambient 0.50, rest 0).
// The last four are internal per-mode values, NOT knobs.
static const RackReverb::Mode MODES[RackReverb::kNumModes] = {
    // 0 Room (tone3000: pre 5 ms so the image taps land 6.2-11.3 ms after the
    // dry hit; earlyPattern is ignored -- earlyStyle 1 routes to image taps)
    {5.0f, 7500.0f, 4, 0.479f, 0.64f, 0, 0.26f, 0.2f, 7.0f, 1.0f, 0.01667f, 0.05f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 1 Plate (tone3000: dense metallic -- size 1.0 = 12 combs at
    // 40 ms * 0.15 = 6 ms base, flat 9.5 kHz damping, heavy diffusion,
    // no discrete early)
    {0.0f, 9500.0f, 12, 0.6625f, 0.82f, 1, 0.05f, 0.325f, 6.0f, 0.15f, 0.01667f, 0.03f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 2 Chamber (renamed from Hall: the generic ReVerb effect is being
    // deprecated, releasing the "Hall" name for the new modulated-tank mode)
    // batch 3d: dark 0.16667->0.01667 (7.0k->6.1k, to the 6 kHz hiss floor) --
    // 3c showed the tail bright above ~4 kHz vs all 4 beds (8k up to +13.3 dB,
    // 4k +4..+9 dB); more output-LPF damping closes the upper-mid/treble gap.
    {25.0f, 7500.0f, 10, 0.65f, 0.72f, 5, 0.22f, 0.2f, 18.0f, 1.0f, 0.01667f, 0.15f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 3 Cathedral (tone3000: 64-line FDN diffusion stage at 0.70)
    // batch 3d: dark 0.25->0.16667 (7.5k->7.0k) -- proxy beds read us bright
    // 4-8 kHz (8k +14.1 dB / 4k +5.6 dB vs Old 33); one step of extra damping.
    // (the 250-500 Hz low-mid dip is a comb-structure feature, not LPF-addressable)
    {36.5f, 7000.0f, 10, 0.88f, 0.75f, 4, 0.30f, 0.33f, 25.0f, 1.0f, 0.08f, 0.25f, 0.70f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    // 4 Ambient (tone3000: detuning shimmer tail at 0.50)
    // batch 3d: dark 0.33333->0.25 (8.0k->7.5k) -- 3c's 16 kHz deficit is a
    // 24 kHz-engine artifact (excluded); the real residual is a hot 4-8 kHz
    // shelf (4k +3.3 dB avg), so a little more damping trims the upper-mid.
    {65.0f, 9500.0f, 12, 0.86f, 0.78f, 4, 0.25f, 0.30f, 32.0f, 1.0f, 0.10f, 0.30f, 0.35f, 0.50f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.3f},
    // 5 Hall (tone3000: the modulated Dattorro figure-eight tank at 0.70,
    // blended with the comb body -- Hall = combs + tank)
    {25.0f, 7500.0f, 10, 0.78f, 0.72f, 6, 0.22f, 0.2f, 18.0f, 1.0f, 0.16667f, 0.15f, 0.0f, 0.0f, 0.70f, 0.0f, 0.0f, 0.55f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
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
    {30.0f, 7500.0f, 5, 0.78f, 0.85f, 5, 0.42f, 0.30f, 20.0f, 1.0f, 0.42f, 0.15f, 0.88f, 0.0f, 0.60f, 0.0f, 0.6f, 0.30f, 1.0f, 0.0f, 0.0f, 0.5f, 1.2f},
    // 10 — Concert Hall: M7-tuned vs 224XL Concert Hall beds (28-bed set,
    //      T60 median 1.82 s). Hall base (mode 5) + hallTankLevel 0.70 kept
    //      (the Dattorro figure-eight tank IS the character) + fillLevel 0.4
    //      (LowMidFill closes the 250 Hz dip) + feedback 0.82->0.88 (T60 ~1.8 s
    //      to match the beds) + dark 0.16667->0.25 (7.0k->7.5 kHz output LPF).
    //      M7-tuned tier; 48 kHz/24-bit at hi-fi. See research/ir-refs/
    //      residuals-concerthall.md.
    {38.0f, 7500.0f, 10, 0.72f, 0.72f, 6, 0.45f, 0.2f, 12.0f, 1.0f, 0.10f, 0.05f, 0.0f, 0.0f, 0.30f, 0.0f, 0.2f, 0.50f, 1.0f, 0.3f, 0.08f, 0.0f, 1.0f},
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
    {5.0f, 10000.0f, 10, 0.45f, 0.64f, 0, 0.26f, 0.33f, 7.0f, 1.0f, 0.83f, 0.05f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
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
    {8.0f, 10000.0f, 10, 0.62f, 0.75f, 2, 0.40f, 0.25f, 8.0f, 0.15f, 0.85f, 0.08f, 0.30f, 0.0f, 0.40f, 0.0f, 0.55f, 0.35f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 3000.0f, 1.0f, 1.5f, 0.6f, 0.0f, 0.0f, 0.10f},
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
    {22.0f, 8500.0f, 10, 0.80f, 0.72f, 6, 0.30f, 0.2f, 13.0f, 1.0f, 0.15f, 0.08f, 0.55f, 0.0f, 0.45f, 0.0f, 0.40f, 0.30f, 1.0f, 0.0f, 0.0f, 0.0f, 0.7f},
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

bool RackReverb::modeChanged(const Params& a, const Params& b) {
  return a.mode != b.mode;
}

// The ReverbBuffer core sizes its host-rate temp buffers to a fixed
// maxHost = 8192 (reverbbuffer.cpp) and clamps every processStereo() call to
// that. We must never feed it more than this many frames in one call, so
// process() chunks the block into pieces of this size.
static constexpr int kMaxEngineBlock = 8192;

// tone3000 (2026-12-01 level-normalization pass): STATIC per-mode output
// trim -- a constant gain per mode, NOT a dynamic leveler/gate/AGC. The
// 17 modes' measured RMS spread was ~7.29 dB at the hi-fi default fidelity
// state (Concert Hall loudest at -28.37 dBFS, Plate quietest at -36.82,
// probe = 1.5 s pink-noise burst + 3.5 s tail, 0.2–3.5 s post-burst window,
// see RackReverb.ModeRmsWithin2Db); these gains flatten all 21 to the
// measured mean (-34.26 dBFS). Mode 20 (140 Plate hybrid) was added 2026-12-02
// and flattened to the same mean (BATCH-REPORT-hybrid140.md). Mode 10 (Concert Hall) is clamped at -4 dB
// (pre-trim was -5.89 dB below mean). User perceptual nudges (100 % mix A/B,
// 2026-12-02) add +5.0 dB on Plate (mode 1) and Warm Plate (mode 8), +2.5 dB
// on 140 Plate (mode 20), and subtract 5.0 dB on Modal Plate (mode 7), which
// read quiet/loud at equal RMS. Audit B1 (2026-12-09, Wave A follow-up):
// TWO corrections moved the levels. (1) Wave A's A2 tank/spring geometry
// fix changed 10 modes' RMS (+0.54 to +2.61 dB). (2) ModeRmsWithin2Db's
// renderModeRms harness was extended to push the nine re-seed fields the way
// the UI does (previously it pushed ONLY the mode, calibrating on a hybrid
// remap state the UI never produces -- the auditor flag); on the true
// default-state contract the per-mode levels move much further (the exact
// presets' tails decay differently in the 1.7-5.0 s measurement window).
// The table was re-flattened to the same mean law (-34.2566 dBFS + the
// perceptual nudges) on the corrected engine AND the corrected harness; the
// per-mode before/after is in the ModeRmsWithin2Db audit note and the commit
// message. Applied in
// process() post M/S
// width fold, pre return -- the engine is untouched, the gain is constant
// per mode and deterministic, so the bit-identity A/B renders stay
// sample-identical. The IR dumper (DumpModeIrs) writes the NORMALIZED IRs
// (expected after this pass). Derived: 20*log10(mean_linear / mode_linear).
// Re-flattened for audit C2 (per-comb damping darkened the tails; levels
// moved -0.2..-1.2 dB on 17 of 21 modes -- springs 6/14 are C2 no-ops,
// delta 0.000). See the C2 commit message for the measured deltas.
static constexpr float kModeGain[21] = {
    8.361419f, // 0 Room           +18.4456 dB (B1)
    5.976130f, // 1 Plate          +15.5284 dB (+5.0 nudge, B1)
    5.643325f, // 2 Chamber        +15.0307 dB (B1)
    1.773802f, // 3 Cathedral      +4.9781 dB (B1)
    1.675978f, // 4 Ambient        +4.4854 dB (B1; C1 shimmer trim; C2 re-flatten)
    1.875988f, // 5 Hall           +5.4646 dB (B1)
    1.525738f, // 6 Spring         +3.6696 dB (B1)
    0.593971f, // 7 Modal Plate    -4.5247 dB (-5.0 nudge, B1)
    4.107712f, // 8 Warm Plate     +12.2720 dB (+5.0 nudge, B1)
    1.181422f, // 9 Rich Chamber   +1.4481 dB (B1)
    3.040745f, // 10 Concert Hall  +9.6596 dB (B1)
    0.942465f, // 11 Lush Plate    -0.5147 dB (B1)
    0.564417f, // 12 Cathedral Space -4.9680 dB (B1)
    1.912789f, // 13 Deep Ambience +5.6333 dB (B1; C1 shimmer trim; C2 re-flatten)
    1.391474f, // 14 B15 Spring    +2.8695 dB (B1)
    3.974843f, // 15 Small Room    +11.9864 dB (B1)
    2.610808f, // 16 Rich Plate    +8.3355 dB (B1)
    1.488607f, // 17 Ocean Hall    +3.4556 dB (B1)
    1.037099f, // 18 Large Hall    +0.3164 dB (B1)
    2.306588f, // 19 Medium Hall   +7.2594 dB (B1)
    2.958864f, // 20 140 Plate     +9.4225 dB (+2.5 nudge, B1)
};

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
  prepared_ = true;
  setParams(params_);
}

void RackReverb::reset() {
  if (prepared_)
    reverb_.reset();
  modeGainArmed_ = false;  // audit B4: the tail is gone; re-snap the mode gain
}

void RackReverb::remapFromFields(const Params& p) {
  feedback_ = static_cast<float>(
      kMinDecayFb + (kMaxDecayFb - kMinDecayFb) * p.decay);
  hfDampHz_ = static_cast<float>(
      kMinDampHz + (kMaxDampHz - kMinDampHz) * p.damp);
  preDelayMs_ = static_cast<float>(kMaxPreMs * p.pre);
  allpassFeedback_ = static_cast<float>(
      kMinDiffuseFb + (kMaxDiffuseFb - kMinDiffuseFb) * p.diffuse);
  earlyLevel_ = static_cast<float>(p.early);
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
  earlyLevel_ = m.earlyLevel;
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

  float* inLBase = buffer.getWritePointer(0);
  float* inRBase = (numChannels > 1) ? buffer.getWritePointer(1) : inLBase;
  float* outL = wetScratch_.getWritePointer(0);
  float* outR = wetScratch_.getWritePointer(1);

  for (int offset = 0; offset < numSamples; offset += kMaxEngineBlock) {
    const int n = juce::jmin(kMaxEngineBlock, numSamples - offset);
    // Mono duplication is per chunk: a mono buffer feeds L into both inputs.
    reverb_.processStereo(
        inLBase + offset, outL,
        (numChannels > 1) ? inRBase + offset : inLBase + offset, outR, n,
        preDelayMs_, hfDampHz_, numCombs_, feedback_, allpassFeedback_,
        earlyPattern_, earlyStyle_, earlyLevel_, lateLevel_, baseDelayMs_,
        inLoopHpA_, wetTrim_, fdnLevel_, shimmerLevel_, hallTankLevel_,
        springLevel_, fillLevel_);
    // Stereo WIDTH of the wet (M/S fold, mirrors RackDelay.cpp), extended
    // mono->stereo->extended scheme: width 0..1 maps to side gain 0..2, with
    // noon (width=0.5) = native stereo (w==1.0 -- the guard skips the fold
    // there, keeping the default bit-identical), width=0 collapses to the
    // mono mid on both channels, width=1 extends to 2x side gain.
    const float w = static_cast<float>(2.0 * params_.width);
    if (w != 1.0f) {
      for (int i = 0; i < n; ++i) {
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
      }
    }
    // tone3000 (2026-12-01): static per-mode output trim (kModeGain) -- post
    // width fold, pre return (the level-normalization pass; see the table
    // comment). Audit B4: applied through a per-sample glide (modeGain_) toward
    // the active mode's table value instead of a per-chunk constant -- after
    // the B1 re-flatten the table spans 14.9x (23.4 dB, Cathedral Space 12 to
    // Room 0), and a constant-per-chunk apply stepped the wet level on every
    // mode switch over a continuous tail. The glide (~75 ms time constant)
    // removes the step; once settled it snaps to the table value EXACTLY, so
    // the steady state stays bit-identical to kModeGain and the level-
    // normalization / bit-identity renders are unchanged. A fresh engine
    // (prepare/reset) has no tail to protect and snaps immediately.
    const float mgTarget =
        kModeGain[static_cast<size_t>(lastMode_)] * kWetScale;
    if (!modeGainArmed_) {
      modeGain_ = mgTarget;
      modeGainArmed_ = true;
    }
    const float glideA = static_cast<float>(
        1.0 - std::exp(-1.0 / (kModeGainGlideSeconds * hostSampleRate_)));
    for (int i = 0; i < n; ++i) {
      modeGain_ += (mgTarget - modeGain_) * glideA;
      if (std::fabs(mgTarget - modeGain_) <= 1e-7f * mgTarget)
        modeGain_ = mgTarget;  // settled: the table value, bit-exact
      outL[i] *= modeGain_;
      outR[i] *= modeGain_;
    }
    // Wet-replace this chunk in place (mirrors RetroReverb); the chain's Mix
    // handles the dry/wet blend.
    buffer.copyFrom(0, offset, wetScratch_, 0, 0, n);
    if (numChannels > 1)
      buffer.copyFrom(1, offset, wetScratch_, 1, 0, n);
  }
}

int RackReverb::latencySamples() const { return 0; }
