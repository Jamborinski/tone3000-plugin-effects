# DSP invariants — TONE3000 (per-mode laws, user A/B-calibrated)

> **Load before:** touching ANY DSP engine (Compressor/Chorus/Tremolo/Delay) —
> these laws are user-eared and pinned by tests; do NOT silently "simplify".
> **The one line that matters:** the per-mode ratio/detent/colouration law +
> every **CONSIDERED & DECLINED** item below is a contract, not a suggestion.
> Delay design/provenance lives deeper at `research/delay-modes.md`.
> **OpenWiki mirror (descriptive):** [`openwiki/systems/effects-invariants.md`](../../openwiki/systems/effects-invariants.md) — the per-mode laws + the
> CONSIDERED & DECLINED ledger as a coherent page of evidence-linked claims; this
> file stays the authoritative RULE set.

## If you're also touching…
- Adding/renaming a knob, scale, or param's plumbing alongside a DSP change →
  also open `docs/agents/ui-wiring.md` (four-place round-trip + storage/display).

## Compressor (six signature modes)
- **Shared law scale:** ratio = DEPTH (higher = deeper GR = lower output),
  soft law `(n-1)*(R-1)/12`, PUNCH light path `(n-1)/24`. **Detent 4:1 is the
  bit-identical keeper anchor.** Do NOT "simplify" the law back to `(n-1)/R`
  (that one treated R as softness = INVERTED). 1:1 fully open, 20 leans
  limiting; 20:1 never brick-wall.
- **FET ("good as shipped" 2026-10-05):** always-parallel 4-amp
  (`kMix=50`); SLOW pair = **POWER/RMS** meter (a real FET circuit's slow channels
  are rectifier+RC averages), FAST pair = **PEAK** clamp; law = true hard-knee
  ratio; detector is **feedback** (input stage always in the loop); the slow
  pair gets ≤ +3 dB program-dependent extra GR — the fast pair stays at the
  selected ratio; PUNCH = slow pair fully open (contrast pin 1.3, NOT 1.5/1.8
  — feedback flattens the feed-forward spread and that is correct).
  **CONSIDERED & DECLINED: ratio↔attack/release detent coupling — A/R are
  absolute time constants; do not implement this without an explicit ask.**
- **Vari-Mu:** feedback detection; ratio = depth rolling into a level
  CEILING (not a hard-knee R law); odd-antisymmetric `fcClip` (colouration
  GROWS with GR); release = the vari-mu time-switch range **0.04 → 25 s as a
  continuous sweep** (chain stores the position; UI speaks true seconds via
  `compReleaseVariMu`; halfway = 1.0 s); above halfway: program-dependent hold
  (tau ≤ 1.5×); below: constant tau. Default: 0.2 ms attack, position ~2.
- **Opto:** GR inside a saturating hot stage (`optoSoftClip`,
  3rd-dominant colour tuned, monotonic, quiet-clean); −3 dB trim; LED→cell
  detector = **POWER (x²) meter**; attack default **40 ms** (user pick);
  release 600 ms single-pole (two-stage release REMOVED — unsupported);
  PUNCH = parallel parallel LED→photocell light stage.
- **VCA:** two-stage RMS (IIR on x² with its OWN fixed 50 ms ballistics, DIALED
  A/R applied to THAT level — **never** apply dialed A/R directly to x² at
  audio rates: it would be tracking instantaneous power = a disguised peak
  detector, which the user measured against the reference and we fixed
  2026-10-05); feedforward (input always through the multiplier); textbook
  C1-continuous soft knee `vcaLawDb(over,A,kneeDb)`; default 6 dB knee is the
  classic bit-exact point; the multiplier is clean (NO added harmonics);
  PUNCH = parallel light path at HALF slope + 3× release.
- **Tube-STA:** rectifier BEHIND the gain stage (detection on the feedback
  tap — gain is always in the loop, STA behaviour); **program-controlled
  release** (brief peaks recover on the dialed release, sustained highs drain
  at 2.5×); ratio = depth in the same soft law (4:1 keeper); mild even-leaning
  warmth (distinct from vari-mu odd crunch / optical 3rd); PUNCH = Retro TRIPLE mode
  (parallel light leg, half depth, 3× release).
- **Signature knobs (the per-mode unique slot):** VCA → **KNEE** (1–11 dB face,
  stored RAW dB, 6 dB = classic bit-exact); FET / Opto / Tube-STA / Vari-Mu
  → **CLIP** (0–200 % face, stored RAW 0..2, **1.0 = bit-identical legacy
  engine**). Engine: `Compressor::clipDepth(clean, normal, amt)` wraps every
  colourizing site; law functions are public for pins.
- **Harmonic-measurement rule:** FFT windows MUST be whole cycles of the test
  tone (a rectangular window at non-integer cycles fakes D2/D3). DFT bins must
  be `freq·win/fs` EXACT for tone AND harmonic (or leakage reads as signal).
  All `harm()` windows in `effect_tests.cpp` are period-snapped.

## Modulation (Chorus + Tremolo)
- **Chorus (5 knobs):** Rate 0.05–5 Hz (log), Depth 0–5 ms, **Tone** (stored
  0..1; **noon 0.5 = bit-transparent**; left half low-passes 1.2 kHz → ~48 kHz,
  right half high-shelf +12 dB; shown as dB −18/0/+12), Spread 0–100 %,
  **Shape = 5 LFO detents**: Sine / Triangle / Saw(Up) / **Saw(Down)** /
  Square — Saw(Down) is index 3 (inserted 2026-10-05, Square moved to 4);
  legacy `chorusWave`/`tremoloWave` state where 3 was Square **remaps 3→4 at
  load**; new state persists `…WaveV2`.
- LFO polarity rule: `delay = base + depth·(0.5+0.5·wave)` (saw-up rises,
  saw-down falls); `tremolo gain = 1 − depth·(0.5+0.5·wave)`.
- **Slew rule:** the delay position is rate-limited
  (`kMaxDelaySlew`, 0.25 samples/sample/channel); tremolo's wave is rate-limited
  too (per-channel) and R **re-seeds** to L's wave when spread changes — hard
  LFO edges (saw/square) must never teleport the read position.
- `Chorus::kNumWaves` AND `Tremolo::kNumWaves` **stay 5 together**
  (`setParams` clamps to `kNumWaves−1`; a stale 4 silently turns Square into
  saw-Down).
- **Tremolo (5 knobs):** Rate / Depth / Tone / Shape / **Spread** = R's LFO
  phase offset (0 in phase, 1 = 180° auto-pan; with full spread on a sine
  `aL+aR = 2-depth`). **Spread 0 = bit-identical to the pre-spread
  implementation.** Tone = the Chorus design, symmetric ±18 dB; state stores
  REAL dB, the chain publishes `0.5 + dB/36`. `Tremolo::Params` order:
  `{rateHz, depth, spread, tone, wave}` (tone 0..1, spread 0..1).

## Delay (six modes — see `research/delay-modes.md` for full design)
- Each mode is a DISTINCT DSP engine, not a preset. Scaffold contract:
  **law-free modes (Digital, Mod) must remain bit-identical to the Digital
  engine at neutral**; **tone/law modes (Tape, BBD, Magnetic, MemGuy) CARRY
  a body at every signature** (neutral IS the law floor — pin with
  `EXPECT_NE`).
- Signature knobs: Digital→**PING** (0..1; a *stereo routing* signature — a
  joint L+R branch, inert on mono); Tape→**HEADS** 1..4 comb (1 = bit-exact
  Digital; even intervals); BBD→**CHIP** (0 = the `fc ∝ 1/T` law floor, NOT
  the Digital body); Mod→own RATE + brightness waver; Magnetic→**Rate** +
  capstan tone-coupling (`kMagToneCouple` 0.20, 10 kHz ceiling sways ±20 %,
  **Magnetic ONLY**); MemGuy→**Rate**, BBD line at **chip 0** (the engine
  uses an *effective* chip: raw `sigChip` only on mode 2).
- **Shared Mod knob (delayMod) in every mode** = sined wobble on the read tap
  (L ± opposite phase), depth `kModWobbleMs·sigMod·…`; per-mode law (classic
  5 Hz Digital/Mod, Tape 1 Hz, BBD 0.8 Hz; the three rate modes ride their own
  sig rate). `delayMod` 0 keeps `modOn_` false (bit-exact). Per-mode starting
  values are stashed (`EffectTile::modByMode_[]`): entering a mode restores
  that mode's Mod; the 35 % landing applies only on first entry; alt-click
  resets to that mode's default.
- **Rate knobs (one per rate mode):** `delayRateHz` (Mod) /
  `delayMagRateHz` (Magnetic) / `delayMmRateHz` (MemGuy) — **REAL-Hz storage**
  (0.5–30), shared log face `scales::modRateHz`, **stocks 1.5 / 1.0 / 0.8 Hz**
  (user ears). The engine uses each mode's own sig rate; depth is always the
  shared Mod. Tiles: In / Width / Mod / Rate / Out.
- **Phase 2 (2026-10-07):** Magnetic/MemGuy ride the DEEP waver
  (`modWobbleMs` → `kDopplerWobbleMs` 10 ms; Digital/Tape/BBD/Mod keep classic
  4 ms). **Bessel-J trap:** at 220 Hz the classic ±4 ms sits on J₀'s FIRST
  ZERO (carrier vanishes; smear peaks dark at f+18 Hz); the ±10 ms law peaks
  at J13 (f+26 Hz) and the carrier REAPPEARS — J₀ is non-monotonic, so
  discriminate on **FAR smear** (k9..k14 bin band, pinned ~180× never the
  carrier). **Mod brightness waver:** while waver-on the read carries an
  8 kHz ceiling (`kModCeilHz`) whose corner the LFO sways ±`kModBrightCouple`
  (10 % at full depth — a FLOAT, pin with `EXPECT_FLOAT_EQ`); Mod = 0 removes
  it entirely (bit-exact read).
- **Spread (5th knob; Damp is PARKED):** `delaySpread` 0..1 splits the tap —
  L = T(1−0.5s), R = T(1+0.5s); a second slewed scalar (never yanks the tail).
  **Spread 0 = bit-identical to the pre-spread engine** (pinned). Damp's
  engine, state, and param handler all STAY — re-adding it is a slot swap.
  `Params.damping` keeps its 3rd position; `spread` appended after it so
  legacy 1..3-arg `setParams({...})` still default to 0. (Compressor's parked
  `compToneDb` same pattern.)
- **Lane-aware spread (Chorus / Tremolo / Delay):** each lane is a 1-ch engine,
  so the lane is stamped by the chain: `ChainBlock::setSpreadLane(lane)` →
  `engine.setLane(lane)`; side formula `side = (lane_ + ch) >= 1` (mono chain
  lane 0 keeps legacy ch0-left / ch1-right bit-exactly).
- **DC blocker** ~80 Hz in the feedback loop (`Params::dcBlock`) — ARMED in
  the production chain via `ChainBlock::delayParams()`, OFF in the standalone
  engine (bit-identity pins).
- **Variable-tap reader trap:** `readAt` must read relative to the LIVE write
  head of the in-flight process loop (the `writePos` argument), not the
  committed `ring.write` (stale mid-call → literal zeros).
- **1-pole high-pass 80 Hz:** zero at z=1, POLE at `1-a` (a = 1−e^(−2πf/fs));
  gain-normalized (1+a)/2: `y = (1-a)·y_prev + (1-a/2)·(x − x_prev)`. The
  tempting pole=`a` variant puts the corner near 7.6 kHz and crushes
  everything below ~10 kHz (looked like a dead block).
- **BBD law:** `fc ∝ 1/T` from the *slewed* base tap (natural decay); 5 kHz at
  the 250 ms reference; clamped 50 Hz..Nyquist; applied to the WET READ.
  `bbdLawNorm_` = dimensionless `2π·fc_ref·refMs·0.001` (norm =
  `bbdLawNorm_/cur` reproduces `2π·fc/sr` exactly — `sr` cancels).
- **FUTURE — performance headroom for the delay redesign (note, NOT a
  current requirement — 2026-10-15):** when we get around to redesigning the
  delay engine, apply the SAME performance framework we used for the reverb's
  shared-Mod chorus in this pass: the hard cap is the cost of
  `BudgetConvolver` convolving a 5–6 s stereo IR (measured 2026-10-15 on the
  9950X3D: avg ~24 µs/block@256, p95 ~335 µs with occasional ~370 µs tail
  spikes from the spread-OLA schedule). Design for QUALITY first, spend CPU
  and RAM freely up to that cap — do not half-optimize for CPU at the cost of
  timbre. This is an open invitation, not a task to start now; the ticket
  for it does not exist yet.
## Reverb (PLT face, per-mode laws -- full text in `docs/agents/ir-reverb-training.md`)
- **Plate (mode 0) is now the DAT (Dattorro) engine** (T-DAT-001, 2026-10-17):
  a modified port of the Dattorro plate algorithm (see
  `plugin/include/effects/reverb/Reverb.h` (engine in `effects/reverb/plate/plate_engine.h`, type wrapper in `plate/types/Reverb_DAT.h`), `processDat`). DEFAULT + ONLY engine for Plate; the old
  comb-plate law survives bit-identical at the Digital PLT subtype (mode 5,
  type[5]==2) with the legacy pin tests on its arm. The Decay knob drives the
  six decay-site loop gain with a **uniform 0.82 cap** (stability boundary
  measured 0.88 — see the allpass-loop-stability section below); Size = rs
  loop-scale (0.25+1.5*size); LoCut = the only new param (45 Hz one-pole
  HPF, 0 = bit-pass, four state places — see `ui-wiring.md`). Guards:
  `test/src/dat_probe_tests.cpp` suite **DatGuards** (8/8 green at the wave-3
  closeout: stability grid, T60 tracking, tail, LoCut band-drop, Air, Width,
  + ModZeroIsBitPass / ModOneAudiblyChanges pinning `sharedMod`; band meter
  is a per-bin DFT one-pole, NOT a unit-circle resonator — that overflows on
  plate low-band content and produced the LoCut/Air/Width 'failures' mid-hunt).
  **Wave 3 lessons (user A/B, 2026-10-17):** (1) **Tone direction was wired
  backwards** — shipped law inverts: `tinv = 1.0 − tone;` d0/d2 pop damplings
  = `tinv·(1−exp(−2π·(800·16^tinv)/sr))`, so **tone 1 = exact 0 damping =
  undamped all-pass bank (full bright), tone 0 = 12.8 kHz damplings
  (darkest)**; guard `ReverbTest.FullToneKeepsTheSustainedTail`. The first A/B
  (m03344) called it "wired backwards" — a knob's *direction* is a ship
  decision like any level law. (2) **Mod = the R2 shared post-wet chorus
  layer, not an in-loop LFO.** The face's Mod re-binds to
  `reverbSharedMod` (→ `Reverb::Params::sharedMod` → `sharedOn_` →
  `processSharedModSmear`, the wet-unity added 6-voice chorus, kSharedModDepthMs
  18 ms, tau-80 ms write-smooth, 12 dB/voice darkening — constants at
  Reverb.h:1365-1415). The DAT engine's own in-loop LFO (±24·mod samples on
  the apm offsets) was removed: the user's A/B wanted more Mod AND the wet
  had to survive it, and the shipped old-engine law does both (wet = wet + amt·chorus,
  cannot die). **STANDING RULE: one-pole (τ) smoothing belongs on an ADDED
  wet path only, never inside a feedback-loop feed** — the in-loop τ attempt
  low-passed the loop itself and the A/B came back with "all wet disappears /
  only get dry" (exe v5, do not ship). (3) **When an added-layer law already
  exists in the same engine, REUSE it for a new subtype's Mod** — the user
  directed it ("the other reverb engine may have a modulation engine you can
  (mostly) copy"): the layer's parameters and law travel with the layer.
- **LEGACY comb-plate** (the mode-0 engine before T-DAT-001, 2026-10-13; now
the Digital PLT arm only) is tuned against the 2.0 s plate IR reference
(house convolver, peak-normalised): 50 % NEUTRAL start dials
tone/size/width 0.50, decay 2000 ms = the reference's own length); air law
= 2x 1st-order OUT-stage LPF stages, 4900 Hz at short decay -> 3600 Hz at
long (LONGER = DARKER, the direction the reference family itself measures:
0.5 s len -62.5 vs 2.0 s len -73.0 -- the ticket's "shorter = darker"
phrasing is INVERTED against that measurement); pins level law 93.95
rawAbs @2000 ms / comb cap 21.98 @2500 ms on the `plateLegacyP()` arm.
- **CONSIDERED & DECLINED (2026-10-13):** in-loop darkening / body (comb +4.7 to
  +10 dB, fb-capped gain, one unstable); 2nd-order biquad out-stages at low fc
  (unstable pole 1.13 / DC-dead "lowpass" gain 0.035 / wrong-shape 240 Hz
  peaking) -- 1st-order stages only; body ADD out-stage (worked, +4 dB, but the
  50 % rebalance already reproduces the plate body, so it only cost comb + level --
  REMOVED); denser onset pings (L1 42.7 -> 29.5; Hadamard 42.7 -> 25.1 -- they
  thin the ping).
- **CONSIDERED & DECLINED (2026-10-14/15, the shared Mod knob / R2):** driving the
  shared user-facing Mod knob by SCALING the existing in-loop LFO constants
  (`kSmearAmt` 0.12 / `kFbDriftAmt` 0.03, the per-mode signature swirl in
  `washApSc`/`processSpring`/`processPlate`) -- that would change the
  always-on mode CHARACTER at the knob's 0 default (breaking the bit-exact
  anchor AND the mandate that the swirl is each mode's signature, independent
  of the knob) instead of ADDING an optional swell on top. A lowpass-breathe
  on the wet sum shipped first (2026-10-14) and was DECLINED by the ear
  (2026-10-15, "mostly just darkens the signal"): a filter sweep masks under
  each mode's own air/tone law and reads as static coloration. A symmetric
  [1-k, 1+k] level swell shipped second and was DECLINED by the ear
  (2026-10-15, "subtle + periodic clicking"): the +k side tripped outboard
  saturation on the tail peaks (eating the upward motion) and the phase wrap
  compared against 2*pi but subtracted only 2.0 (a hard gain discontinuity
  every pass -- the click). A DOWNWARD-ONLY [1-k, 1] level swell shipped
  third and was DECLINED by the ear (2026-10-15, "mostly just cuts the
  beginning attack of the wet reverb, almost sounding like a delayed reverb"):
  amplituding the tail down-and-back is still amplitude chopping, not chorus.
  SHIPPED (2026-10-15 final, after the user set QUALITY-FIRST within a
  hard budget): a MULTI-VOICE CHORUS on the wet tail
  (`Reverb::processSharedModSmear`): out = 0.5*wet (undelayed voice, fresh
  attack preserved) + three delayed voices whose taps D(t) =
  (0.5+0.5*sin(base+O_v)) * maxDepth * D_v waver with incommensurate rate
  factors (1.37x/0.79x/1.71x the 1.2 Hz base SINE, advanced PER SAMPLE,
  wrap full 2*pi -- the partial-subtract was the old click bug) and distinct
  depths (0.62/0.40/0.24 x 6 ms max at sharedMod 1) + phase offsets, so the
  beatings smear into a liquid swell (a SINGLE voice read as "crispy
  static" -- rejected 2026-10-15). The 3-voice crossfade mix (0.5*undelayed
  + 0.5*sum-of-delayed, taps sweeping to ZERO delay) was ALSO DECLINED by
  the ear (2026-10-15, "periodic clicking is back and it needs more body
  and warbly/exaggerated ... it reduces the volume at the beginning of the
  reverb. This tail approach isn't really what I'm looking for, rather a
  more full lush modulation ADDED TO the reverb"): the root cause is the
  LAW, not the constants -- a crossfade between undelayed and delayed
  voices whose taps sweep through zero delay pumps the summed level at
  every LFO pass (the "click"), loudest on the dense in-phase early
  reflections (the early-volume dip), and a modulation that TRADES against
  the signal is choppy by construction. A CROSSFADE CHORD-LAW (out =
  0.5*wet + sum(v1..4)/4, taps floored at 30% of voice depth) shipped next
  and was ALSO declined by the ear (2026-10-15, "still some clicking ...
  turning on the mod gives a big volume drop in the wet vs it being off"):
  the 50/50 undelayed-vs-delayed split REPLACES half the fresh wet with the
  biquad-darkened, coherent delayed copies -- the level+brightness drop IS
  the crossfade, and the anti-phase dips on the dense early reflections are
  the residual clicks. MEASURED RETUNE (2026-10-15, eighth cut): the 0.45 cut's chorus LAYER
  measured -23 dB under the wet (new test R2_ModSonicProbe -- the whole
  "subtle" problem was a level problem, not a character problem: L/R
  correlation was already 0.015, sharpness flat). R2_ModSonicSweep sweeps
  the stage through the REAL engine: layer level tracks AMOUNT alone (tap
  depth 1x..3x < 0.1 dB -- decorrelated long-delay taps wash out), so
  amt 1.8 = layer -15.1 dB, out +0.85 dB, sharpness x1.053 (no added
  click energy). Test hooks (smTestAmtScale_/smTestDepthScale_, friend
  ReverbChorusSweep) exist for exactly this measure-before-committing
  workflow. SHIPPED FINAL (eighth cut): WET-UNITY + ADDED CHORUS LAYER --
  out = wet + amt*chorus,
  amt = kModChorusAmt(1.8) * m * taper, taper = 2m for m<=0.5 else 1
  (the user's "gradual first 50% of the sweep" request: 0->0.5 ramps the
  modulation in, 0.5->1 identical). The wet stays at FULL level on every
  sample -> no volume drop and no anti-phase dip -> the click class is gone
  by construction. Four delayed voices (the chorus layer): 12 dB/oct
  Butterworth biquad @6 kHz each, taps floored at kModVoiceFloor 0.30 of
  their depth (no ~zero-delay in-phase alignment), incommensurate
  1.31/0.77/1.64x the 0.5 Hz base sine, depths 1.0/0.72/0.50/0.34 x
  18 ms max at sharedMod 1 (deeper + slower + exaggerated per the ear;
  amount is set by MEASUREMENT (eighth cut, above), depth 12 -> 18 ms
  kept from the seventh).
  TENTH CUT (2026-10-15, measured, the clicks were NOT a brightness problem):
  the spike metric (layer jump-RMS / layer RMS + worst single jump, the
  real "click" measure -- derivative-RMS undercounts discrete spikes)
  showed the ninth cut was chasing the wrong lever: DARKENING did not
  reduce spikes (4 kHz = x1.00 vs 6 kHz on the spike metric while costing
  body; 2.5 kHz got WORSE) and LFO rate / tap floor were flat. ROOT CAUSE:
  the click energy is PEAK COMB-SUMMATION of the incoherent delayed voices,
  and the one structural lever that cuts peaks at constant RMS is
  AVERAGING MORE VOICES (sum of N decorrelated lines: peaks ~1/sqrt(N)).
  R2_ModVoicesSpikeSweep (same config, amt fixed): 4 voices = spike x1.0 /
  worst x1.0; 6 voices = spike x0.78 / worst x0.78; 8 voices = spike x0.56 /
  worst x0.57 -- the ~1/sqrt(N) law, body loss = pure averaging (linear dB,
  recoverable via amt which does not re-sharpen peaks). SHIPPED: 6 delay
  voices (kModVoices = 7 incl. undelayed; D/R/O incompressible-rate spread
  {1.31,0.77,1.64,1.93,0.58}) + kModChorusAmt 1.8 -> 3.0 restoring the
  body (probe: layer -9.2 dB vs wet, sharp x1.047; the 8th-cut reference
  was -11.1 dB x1.068 at 1/1.63 the amount) + kModVoiceLpfHz back to 6 kHz.
  Ceilings: worst-coherent 1.0 + 3.0 = 4.0x; test pin uses the 3.3x
  structural ceiling (coherent stays ~1.05x). Two
  orders of magnitude under the convolver-class cap (+~4.5 us/block@128
  over the 3.3 us plate baseline). Budget (2026-10-15 user directive,
  9950X3D): quality first; the hard cap is `BudgetConvolver` on a 5-6 s
  stereo IR = avg ~24 us/block@256 (p95 ~335 us). Gated fully at
  `sharedMod==0` so the bit-exact anchor holds by construction; `wave`
  shapes ONLY Digital's Sig-B read-tap waver (wave 0 = `std::sin`
  bit-exact). Pinned by
  `ReverbTest.R2_SharedModChorusesTheTailNotTheAttack`:
  (a) level law -- on/off RMS ratio in (0.15, 3.3) = the 1+amt structural
  ceiling, MUST be > 1.0 (wet-unity: engaging Mod can never DROP the wet
  -- ratio <= 1 is the crossfade regression this guards against),
  on peak < 3.3x off peak (measured coherent ~1.05x)
  (no saturator feed); (b) a 440 Hz tone's block RMS sweeps peak > 1.2x
  trough (a per-block-constant delay or flat gain gives a flat envelope --
  a dead modulation).

  ELEVENTH CUT (2026-10-15, measured: the clicks were WET-TRANSIENT
  RE-EMISSION -- finally the right mechanism): the tenth-cut averaging cut
  peak *density* but the user's ears (loud sustained chords at varying
  volume, MAX Mod) still heard clicks: R2_ModTransientHunt (white noise;
  ear-click index = LAYER jump-RMS relative to the WET'S OWN jump-RMS)
  measured the 8th cut 5.5x and the 10th cut 6.75x WORSE -- the layer
  re-emits the wet's transients because the DELAY TAP IS A RAW COPY OF THE
  TAIL (averaging only divides peak density ~1/sqrtN; amt re-amplifies the
  spikes with the body). ELEVENTH FIX (structural REMOVAL, not reduction):
  write the SMOOTHED wet into the delay ring -- per-channel one-pole
  smWriteCoef_ = exp(-1/(fs * kModWriteTauMs)), state smWritePrev_[c],
  tau 80.0 ms ship (kModWriteTauMs; hook 0 = off -> bit-exact anchor; 4 ms = 0.132; 12 = 0.048; 40 = 0.0145; 80 = 0.0073 click index @ body x0.99999; sonic sweep: 80 vs 12 ms costs ~2.2 dB tap body (-26.2 vs -24.0 dB vs wet) + 6.6x less layer sharpness -- user A/B picked 80: "killed the clicks completely"). R2_ModChordClickHunt
  (THE USER'S OWN METHODOLOGY: sustained 5-partial guitar chord, 30 ms
  attack, amplitudes 0.25/0.5/0.75/1.0, max Mod, layer = on-minus-off in
  the steady window): tenth-cut reference index 0.218 @ body x0.956 vs
  eleventh ship 0.132 @ body x0.982 @ tau 4 ms vs twelfth ship
  0.048 @ body x0.998 @ tau 12 ms -- amp-invariant at every level (louder chords
  click harder; body never starved). All other levers (darkening,
  voice count, rate, tap floor) measured and declined: none removed the
  re-emitted wet spikes. 
- **CPU budget law (reverb, pinned 2026-10-16, `reverb-budget-quality-uplift.md`):
  per-mode average ≤ **23 us/block @128** (48 kHz, mono drive, 600-block OLA
  warm, 256 timed blocks — the house `BudgetConvolver` convolving a 5.95 s
  *and* a 4.80 s stereo IR both measure avg 22.9 us/block, p95 ~19 us,
  max ~390 us, 0 over 1 ms; the engine's segment padding makes cost
  length-insensitive at these lengths). **Spring gets 2x: 46 us/block**
  (user decision D2). Max per-call cap ~410 us (measured convolver spike).
  This REPLACES the old "30 us/block@128 (convolver-class budget)" line in
  `AGENTS.md`; the convolver's own 256-sample block cap (`kMaxCall`) is
  UNAFFECTED — we raised what a MODE may cost, not what the convolver may
  cost. Zero-latency law unchanged (no OLA-style latency, no oversampling).
  Guards: `test/src/reverb_ceiling_p0_tests.cpp` (ReverbCeiling.ModeCpuGuard).

## Feedback / allpass loop stability (2026-10-17, the DAT plate rebuild, T-DAT-001)
- **The per-traversal decay constant is part of the STABILITY budget, not
  just the reverb length.** The DAT (Dattorro) fig-8 loop was stable
  at the reference design's fixed `decayTime = 0.35` but marginal the moment the
  Decay knob could push the per-site gain past ~0.84-0.88 (measured by the
  per-second energy-GROWTH slope on the 6-16 s tail of a long render at
  sizes 0.0 / 0.5 / 1.0 — a `|s|>50`/nonfinite test is render-length
dependent and LIES for marginal poles). Shipped law: a **uniform 0.82
cap** on the Decay-knob-mapped loop gain (`datDec_`, applied at all six
decay sites), below the measured 0.88 boundary with margin — the knob is
live, the loop is stable, both across every size/decay dial.
- **The "runaway at some sizes" bug class was a PROBE HARNESS bug, not the
  engine.** An unzeroed `juce::AudioBuffer<float>` fed ~15 s of heap
garbage into the feedback loop and amplified it to 1e37, flipping
apparent stability by render length. Standing rule (also in
`docs/agents/audio-testing.md`): every probe buffer is `clear()`ed right
after allocation; "stable" claims require the energy-growth-slope
harness, not a short-render peak cap.
- **A g = 1.0 Schroeder-I allpass parks a pole at z = −1 (a leaky
  integrator) that long drive bursts pump to runaway** — small delays + full
  gain = the divergence path. Cap allpass gains below 1 (shipped 0.98 on the
  DAT input APs, gIn1/gIn2 = {0.98, 0.98, 0.83, 0.83} with the "why" at the
  port site in `plugin/include/effects/reverb/Reverb.h`); never ship a 1.0 feedforward tap.
- **Always sweep the knob ladder INCLUDING the edges (0 and max).** Mid-range
  green is not proof of stability: every DAT probe at size 0.5 passed while
  size 0.0 (and the legacy size-0 pins) diverged. `DspTests
  AllModesBounded`-class tests exist exactly for this — extend the sweep set
  to the parameter's bounds whenever a loop gain or delay base changes.
- **Bisection pattern for runaway attribution (one build + one run):** add
  one `inline static thread_local int` bit flag (header-only, keep it in a
  probe-guard region so it never ships) + a per-stage `if (!(flag & bit))`
  skip, then a probe test that runs the full flag matrix (dbg 0..7) at the
  failing config and reports `peak/idx` per bit-combination. On the DAT
  rebuild this localized the divergence to the fig-8 crossfeeds (disabling their carries
  collapsed size-0 runaway peak 13.5 → 0.75; the other stage bits changed almost
  nothing) — 2× faster than
  commenting stages in and out of a 400-line function.

## StudioDelay (20-mode modelled delay) — invariants
- **Per-mode laws are contracts.** Each of the 20 modes (`StudioDelay::modeName`) has a
  signature stage set (LCG noise-LFO trio / 4-pt wobble / BBD `fc ∝ 1/T` / 13-pole LP
  cascade / Schroeder allpass diffusion / exp-quant soft-clip LUT / 3-band ducking /
  8.24 fixed-point LFO / polyphase resampler / phaser ladder / triangle AM gate / opto detector / rate-locked side-chain gate). `DspTests
  StudioDelayTest.AllModesAreBoundedAndFinite` sweeps every mode with full
  mod+density+ducking and asserts the output stays bounded + finite — extend it if a
  mode's loop gain or delay base changes.
- **The 13-pole tone cascade multiplies `alpha^13` on a transient.** A dirac's peak
  through 13 cascaded 1-poles is `alpha^13` *regardless of the per-pole cutoff* — so an
  aggressive `toneAlpha` (0.475 at tone=0.5) brick-walls the repeats to ~5e-7 (the
  `ModKnobWaversTheTap` failure that shipped as a silent-echo bug). The Tone knob maps
  `toneAlpha = 1.0 - 0.1*tone` (alpha 1.0→0.9, gentle) so the cascade darkens without
  killing; a dirac peak stays 1.0→0.25 across the knob. Rule: any N-pole cascade used as
  a *tone* (not a hard brick wall) must keep per-pole alpha high, or the transient peak
  collapses as `alpha^N`.
- **Feedback loop gain < 1.** The repeat loop is `data[w] = dry + fb*y` with `fb ≤
  kMaxFeedback (0.9)`; the diffusion allpass gains cap below 1 (0.98) and the exp-quant
  soft-clip LUT keeps the tape path bounded. `StudioDelayTest.OutputStaysBoundedAndFinite`
  (Tape mode, high fb + mod + density) is the guard.
- **`Params` is a positional aggregate.** `ChainBlock::studioDelayParams()` mirrors the
  field order `{timeMs, feedback, tone, spread, mod, modRate, mode, density, ducking,
  dcBlock}` *exactly*; `modRate` is stored **0..1** (→ Hz via `modRateHz()`), `density`
  is **0..4** (the sub-variant axis), `mode` is the 7th (int). A field-order mismatch
  here is a silent narrowing-conversion warning that lands the wrong value in the engine
  (this was the first build failure) — keep the mirror and the test `setParams({...})`
  calls in lockstep.
- **The test `render()` helper returns channel 0 in order.** A channel-interleaved
  output makes `out[tap]` miss the tap sample (a dirac echo reads as 0 even when the
  engine is correct) — the `DelayedEchoIsAudible`/`FeedbackDecays` failures that were a
  harness bug, not the engine. Same class as the AudioBuffer `clear()` rule above.
- **A shared filter with mode-independent constants makes its modes identical.** The 7
  "biquad" modes originally all called `resonantBiquadLp(y, y, 1000*(1-0.8*tone), 1.0, biq)`
  — one 600 Hz/Q1 LP — so they were tonally identical by construction (the sonic probe's
  closest-pair distance was 0.031). Fix: give each mode its OWN cutoff + Q (`biqFreq_`/
  `biqQ_`, set in `setParams`, spanning ~450→1125 Hz) and each cascade mode its OWN 1-pole
  alpha (`cascadeAlpha_`); ChromeTape adds a +9 dB 2.5 kHz peaking EQ (`metallicPeak`, loop-
  stable because the LP has already cut 2.5 kHz). Verify separation with the probe
  (`test/src/studio_delay_sonic_probe.cpp`, `--gtest_filter=*SonicProbe*`): after the spread
  the closest biquad pair rose to ~0.10 and each mode has a distinct spectral peak.
  Rule: any per-mode "personality" must come from a per-mode constant, not a shared one.

