#pragma once
#include <array>
#include <cstdint>

namespace retroreverb::xl {
// CONTROL-SIDE ONLY curated alternate voicings for the 22 extended programs
// (modes 6..27; table index = mode - 6). No bank data, no topology: every
// field is a delta XLEngineSet::setControlsImpl applies to the raw fader
// cells / diffusion index / modulation copy BEFORE apply_static +
// set_native_controls, plus two wrapper-side post-filter shifts
// (shelf_db_shift, lpf_floor_alt) applied in RetroReverb::process().
// The OFF path (Params.alt == 0) never reads this table for the 21
// single-state rows - whole-term hard-skip law: zero new float ops when Alt
// is inactive. The sanctioned exception (owner FINAL ruling 2026-12-17):
// m19 Rich Plate is a DUAL-STATE row - its base fields voice the Alt-OFF
// (default) state and its on_* fields voice the Alt-lit state, so the table
// is read on both sides of the toggle for that one row. The pre-Alt classic
// 0.88 render is discontinued; see the m19 row comment.
//
// Conventions:
//  - decay remap: the decay fader maps onto [decay_lo, decay_hi] raw instead
//    of [0, 254] (defaults 0/254 = identity). The approved "decay remap"
//    is decay_lo=127 / decay_hi=254.
//  - diffusion floor: the set_diffusion index becomes
//    max(current index, diffusion_floor); 0 = keep. Approved floor = 24.
//  - cap_alt / wet_gain_alt: 0 = keep the program's constexpr base value
//    (concert48.hpp). Nonzero ONLY for the measured programs (mode 19 cap,
//    mode 21 wet) - every measured value + fallback is documented in the Alt
//    commit body and the campaign evidence dir. (Mode 8's measured cap_alt
//    0.99 was REVERTED to 0 after the owner's first audition - see the m8
//    row comment and the audition-fix commit.)
//  - mod deltas ride the existing scaled ModulationProfile copy:
//    rate x mod_rate_x16/16 (16 = identity), step + mod_step_add clamped to
//    the existing 32 cap. borrow_mod overrides the modFallback entry
//    (0xFF = keep); the existing flags&15 > 0 gate still decides whether a
//    modulator is wired at all - the Alt never wires one where the design
//    has none.
struct AltVoicing {
    bool present=false;
    const char* name="";
    uint8_t decay_lo=0, decay_hi=254;
    uint8_t diffusion_floor=0;
    float cap_alt=0.0f;
    float wet_gain_alt=0.0f;
    uint8_t mod_rate_x16=16, mod_step_add=0;
    uint8_t borrow_mod=0xFF;
    bool dynamics_force=false;  // reserved in the approved design; no stage-1 row sets it
    int8_t shelf_db_shift=0;
    uint16_t lpf_floor_alt=0;
    // Stage-1 extensions beyond the scout sketch (both documented in the
    // commit body): the approved row set needs a both-sides decay remap and
    // a Multiband Delay feedback-cell push, which the sketch's fields cannot
    // express per-row.
    bool decay_dual=false;      // also remap the second-side decay cells 6/7 (modes 23/24/27)
    uint8_t fb_cell_push=0;     // mode 22: raw pushed into the feedback filter cells 36/37
                                // (exist in the bank, the wrapper never drives them);
                                // 0 = keep factory
    // m19 Rich Plate dual-state voicing (owner FINAL ruling 2026-12-17).
    // A dual_state row's BASE fields are the Alt-OFF (default) voicing -
    // applied even when Alt is inactive (the sanctioned hard-skip exception)
    // - and the on_* fields are the Alt-lit voicing, used VERBATIM (no
    // keep-the-base fallback: the row sets both). The other 21 rows keep
    // dual_state=false: off = pre-Alt code verbatim, lit = base fields.
    bool dual_state=false;
    float on_cap_alt=0.0f;        // Alt-lit loop-cap trim (0 = no trim)
    uint8_t on_diffusion_floor=0; // Alt-lit diffusion floor
};

// The owner-approved 22-row set, verbatim (mode 6 -> idx 0 ... 27 -> idx 21).
// All rows present=true. Measured fields (cap_alt, wet_gain_alt,
// fb_cell_push) carry the campaign-measured values; 0.0f/0 means "keep the
// program's base" - the documented fallback for every measured row.
inline constexpr std::array<AltVoicing, 22> alt_voicings {{
    // 6 Concert Hall "Grand": decay remap + diffusion floor.
    {true, "Grand", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 7 Bright Hall "Warm": brighter shelf, darker LPF floor, more diffusion.
    {true, "Warm", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 3, 2000, false, 0},
    // 8 Dark Hall "Deeper": decay remap (NARROWED band) + diffusion floor.
    // Owner 2nd-audition ruling 2026-12-17: "dark hall still oscillates at
    // high decay levels (about 95% and higher)" - "for dark halls alt mode
    // only that is". The first audition reverted cap_alt 0.99->0 (bounded but
    // NOT musical); this wave found the REAL mechanism and the musical metric.
    // MECHANISM: at high decay the dark-hall loop is marginally stable; the
    // approved floor-24 diffusion index tips it over unity into a SUSTAINED
    // ~500 Hz limit cycle (the tail plateaus instead of decaying). The bounded
    // /finite/soak tests passed it because bounded != musical - the ear rules.
    // RE-CURATION: the 127/254 remap drove the decay raw to 241-254 (the
    // marginal region, floor-24 limit-cycle onset ~raw 230). Narrowing the band
    // to 127/225 caps the raw at 225 (< onset) so the floor-24 diffusion never
    // rings the loop, at ANY knob >=0.90. Campaign-locked (evidence
    // zz_retroreverb_alt SUMMARY M8-RECURATION): oscillation-free (late-tail
    // envelope plateau 0.021-0.023 vs the old row's 0.27-0.65), Deeper intent
    // preserved EXACTLY (tail 1.2406x off at decay 0.5 - the old raw 190 and
    // the new raw 176 land in the same flat decay-curve region, bit-identical
    // tail; rising 1.13x@0.75, 1.03x@0.95), stable (corners/decay-0/soak green,
    // sats 167@decay1.0 vs the old 218). The permanent guard is
    // AltHighDecayDoesNotLimitCycle in retro_reverb_tests.cpp. Row stays
    // present + musical; the present=false fallback did NOT trigger.
    {true, "Deeper", 127, 225, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 9 Plate "Lush".
    {true, "Lush", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 10 Room "Bigger".
    {true, "Bigger", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 11 Rich Chamber "Huge".
    {true, "Huge", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 12 Small Room "Larger" (size axis off - decay only).
    {true, "Larger", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 13 Chamber "Airy": slower mod wobble.
    {true, "Airy", 127, 254, 24, 0.0f, 0.0f, 12, 0, 0xFF, false, 0, 0, false, 0},
    // 14 Dark Chamber "Deep": +2 dB shelf.
    {true, "Deep", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 2, 0, false, 0},
    // 15 Inverse Room "Inverted Lush": diffusion-floor-only row (owner
    // decision 2026-12-17). The approved "more mod step" delta
    // (mod_step_add=4) + the 127..254 decay remap are MEASURED-UNSTABLE on
    // this program: step+4 drove the heaviest-corner soak beating to 1.61x
    // the running max (contract 1.25x), and raw-127 x floor-24 rang the
    // all-0 decay corner (late 0.077 vs first 0.0029). The floor-24-only
    // config passes both contracts (all-0 late=2.1e-37; bounded soak) —
    // floor 24 also STABILIZES the pre-existing m15 mod-LFO x loop beating
    // (the floor-0 config is a value-no-op vs off-state at the soak corner
    // and fails it: pre-existing engine behavior, recorded as a follow-up
    // finding in the campaign evidence, not fixed in this wave). Row stays
    // audition-amendable — the owner can re-curate m15's character without
    // engine rework. Full matrix: evidence run logs + commit body.
    {true, "Inverted Lush", 0, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 16 Small Plate "Grand Plate".
    {true, "Grand Plate", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 17 CD Plate A "Motion+": faster + wider mod, longer decay.
    {true, "Motion+", 127, 254, 0, 0.0f, 0.0f, 12, 8, 0xFF, false, 0, 0, false, 0},
    // 18 CD Plate B "Wide": wider + faster mod, more diffusion (decay untouched).
    {true, "Wide", 0, 254, 24, 0.0f, 0.0f, 14, 4, 0xFF, false, 0, 0, false, 0},
    // 19 Rich Plate - DUAL-STATE (owner FINAL ruling 2026-12-17: "replace
    // the current rich plate default with the current lush" + "make an even
    // lusher mode for its alt Lush mode"). OFF (default) = the former Alt
    // lush voicing verbatim: cap 0.93 + decay remap 127/254 + floor 24
    // (wet 2.0 = the constexpr base, restated). ON ("Lush") = the even-lush
    // campaign voicing: cap 0.98 + floor 48 (decay/wet unchanged). Campaign
    // evidence + margin rationale (~/.pi/agent/campaign-evidence/
    // zz_retroreverb_alt/ SUMMARY M19-REWORK): the cap grid is stable to
    // 0.999 with sats=0 throughout; the soak-decay cliff (sustained limit
    // cycle) sits at 1.02; 0.98 holds >=0.04 below the cliff and >=0.02
    // below the degenerate trim-off point 1.0. The floor is stability-
    // identical 24..63, so 48 is the denser-field intent with the Diffuse
    // knob still live above ~0.76. peak@decay0.5 0.1908 is inside the 22-
    // program natural spread -> no wet re-trim (two-trim law held). The
    // pre-Alt classic 0.88 render is DISCONTINUED (sanctioned owner state
    // change). Audition-amendable, table-only (m8 lesson: bounded !=
    // musical - the owner ear rules over the stability grid).
    {true, "Lush", 127, 254, 24, 0.93f, 2.0f, 16, 0, 0xFF, false, 0, 0, false, 0, true, 0.98f, 48},
    // 20 Chorus & Echo "Echo+": slower + wider mod, more diffusion.
    {true, "Echo+", 0, 254, 24, 0.0f, 0.0f, 10, 4, 0xFF, false, 0, 0, false, 0},
    // 21 Resonant Chords "Ring+": measured wet-gain lift (campaign), borrowed
    // Chorus & Echo mod with an extra step.
    {true, "Ring+", 0, 254, 0, 0.0f, 0.35f, 16, 4, 14, false, 0, 0, false, 0},
    // 22 Multiband Delay "Dub": feedback-cell push (campaign-measured raw),
    // borrowed Chorus & Echo mod, decay remap.
    {true, "Dub", 127, 254, 0, 0.0f, 0.0f, 16, 0, 14, false, 0, 0, false, 128},
    // 23 Hall / Hall "Lush Dual": both-side decay remap + floor.
    {true, "Lush Dual", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, true, 0},
    // 24 Plate / Plate "Grand Dual": both-side decay remap + floor.
    {true, "Grand Dual", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, true, 0},
    // 25 Plate / Hall "Wet Hall": one-side decay remap + floor (the approved
    // row scopes this program to side A even though its bank also has 6/7
    // decay cells - owner curation as given).
    {true, "Wet Hall", 127, 254, 24, 0.0f, 0.0f, 16, 0, 0xFF, false, 0, 0, false, 0},
    // 26 Plate / Chorus "Chorus+": slower + wider mod, longer decay.
    {true, "Chorus+", 127, 254, 0, 0.0f, 0.0f, 12, 4, 0xFF, false, 0, 0, false, 0},
    // 27 Rich Split "Split Wide": both-side decay remap + floor, explicit
    // borrow of the Plate / Chorus modulator (the existing fallback target).
    {true, "Split Wide", 127, 254, 24, 0.0f, 0.0f, 16, 0, 20, false, 0, 0, true, 0},
}};
static_assert(alt_voicings.size() == 22, "the Alt table covers exactly the 22 extended programs");
}  // namespace retroreverb::xl