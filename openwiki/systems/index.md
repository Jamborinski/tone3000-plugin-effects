# Files

- [Amp Tremolo — vintage tube-amp tremolo effect](amp-tremolo.md) - The AmpTremolo effect block: three vintage tremolo mechanisms (Optical bulb/LDR, Bias-vary tanh, Harmonic dual-band), the shared asymmetric LFO, parameter/smoothing/crossfade laws, depth-0 pass-through rules, UI surfaces, and the test battery.
- [AmpHead Tone Stack Fidelity Pipeline](amphead-tonestack.md) - How the amphead block's 36 tonestack styles model real amp tone stacks — closed-form circuit polynomials with the degenerate-corner dispatcher guard, the noon-relative ratio fit with exact-only factor stripping, the three stability gates with raw fallback, RAW dry-at-noon transparency, weak-knob boost calibration, pop-safe crossfades, the per-circuit Fitted/Static voicing modes with the asymmetric pot law, and the guard tests that enforce the user-ratified voicing law.
- [AutoWah — 4-mode envelope-filter (auto-wah) effect](autowah.md) - The EffectKind::AutoWah block: a Cytomic-TPT-SVF envelope filter with a SpringReverb-derived detector behind a 150 Hz high-pass, the LOG sensitivity drive law (kAwSensDrive 52 / kAwSensLogGain 0.40) that replaced the dead linear drive, four modes (Vowel/Throat/Quack/Swell) × Up/Down Direction, the Quack-default + Mix-100% audition rulings, the CycleToggle direction control with its preset-bar shift, the 6-row factory table, and the 40-test verification battery from the 2026-12-15 wave.
- [BBD Chorus](bbd-chorus.md)
- [BBD Delay](bbd-delay.md)
- [Cabinet IR Block (IRCabinet)](cabinet.md) - The dual-IR cabinet effect block — slot state, convolution engine threading law, per-slot band/pan/Phase-Time post-chain, A/B blend, Level persistence, and the idempotent autophase auto-align (realign), plus its known open threading item.
- [Cloud services & config](cloud-services.md)
- [Compressor (generic laws) & FetCompressor](compressor.md)
- [Effects DSP invariants](effects-invariants.md)
- [Effects systems map](effects-map.md) - The 32 EffectKinds mapped to families, engine directories, and wiki pages, with the persistence-contract enum and the Timotheos clip permutation.
- [IR convolution & model loading](ir-convolution.md) - The EffectKind::Convolution IR path — ConvolutionReverb and its shared BudgetConvolver spread-OLA tail engine — the cost-budget gates, the crossfade NaN incident, IR ground-truth channel rules, and the 2026-12-16 CPU-optimization series (baseline decomposition, measured nulls, the landed packed r2c route, ranked root causes).
- [June Chorus](june-chorus.md)
- [NAM engine & amp tone](nam-amp-tone.md) - NAM integration and the amp/capture workflow: .nam/.wav/.IR local and catalog loading, baked-latency/polarity compensation, load robustness, the local-load routing guards (species guard, swapTone EFFECT reject, picker filter, species-aware gear gate), and the amphead power-tone law.
- [Ocean Reverb System](ocean-reverb.md) - The EffectKind::OceanReverb block: the SIX-mode axis (kHall..kTankBed frozen; display names Hall/Tape/Gated/Shimmer/Surf/Swell), the 16-line orthonormal Sylvester-Hadamard FDN core and the audit-wave house laws (48 kHz scaling, loop-gain cap, M/S width landmark, bloom decorrelation, NaN recovery, same-rate re-prepare, baseDelay write law, squared damping law), the per-mode character laws measured after the character-fix wave (Tape wow/flutter + drive + HF ceiling, Gated audible tail cut, Shimmer monotonic-granular octave voices, Surf 5-line dispersed spring bed, Swell 4-line dispersed tank bed with slow swell), the digest-isolation discipline with its WAVE-ADDENDUM re-cut protocol, the audible-differentiation matrix, the FINAL wrapper-side trim table, the seven factory presets (leading Default row + six characters), the Deep Blue 40 provenance, and the CPU/test contracts.
- [Phaser — 4-mode allpass-chain modulation effect](phaser.md) - The EffectKind::Phaser block: a serial allpass-chain phaser with four modes (Classic/Deep/Modern/Drift), bipolar feedback with noon=purest notches, exponential log sweep, control-rate coefficient rebuild with a slew-limited per-sample glide (no τ in the loop feed), the corrected stability envelope, the five-carrier wiring, the Default+6 preset table, and the full verification battery (37 tests, golden digests, 5 negative-controlled guards, stability proofs) from the 2026-12-15 wave.
- [Presets & persistence](presets-persistence.md) - How TONE 3000 stores state, ships factory presets, and keeps old preset files loadable: the dual-key rename fallback, the mode-wave save-contract params (rackDelay/tapeEcho/bbdChorus), the per-kind UI preset system (PresetStore), the ampTremolo, uniMod, vibrato, phaser and autowah branches, THE DEFAULT-ROW LAW (2026-12-15: every selector kind's first 'Default' row == exact fresh-insert NSDMI), the preset-bar reveal law, and the parked brand-metadata state.
- [Rack Delay](rack-delay.md)
- [Rack Reverb — 21-mode algorithmic reverb engine](rack-reverb.md) - The EffectKind::RackReverb system: wrapper level law (kModeInputScale/kModeGain/postGainBound), the global Early knob law, the vendored wet-reverb core (comb/tank/early stages, per-channel stereo field), freeze latch, sample-rate paths, CPU guards, the 2026-12-16 bit-identity CPU-optimization series (steady-state caches, pass fusion, RNG hoist, FDN dedup/interleave), and the wetness-restoration invariants for modes 0/2/4/16.
- [Spring, Ocean & Retro reverb families](reverb-families.md) - Load-bearing laws for the SpringReverb, OceanReverb, and RetroReverb families: the XL two-trim level mechanics, and the 2026-12-09 audit-wave rules (island oversampling, saturateWet bound, lazy arming, denormal guard, test contract). OceanReverb now has its own dedicated page.
- [Spring Reverb System](spring-reverb.md) - The EffectKind::SpringReverb block: the 4-mode selector and its save contract, the character-pass laws, the musical modulation retune, the Classic 964db018 bit-identity gate, the Tape real-tank window, the Lush Hadamard FDN tank, the shared SpringTankMath.h law, the TapeEcho spring-return integration, and the CPU/test contracts.
- [Stereo width & lanes](stereo-width-lanes.md)
- [Studio Chorus](studio-chorus.md)
- [Studio Compressor (multi-character)](studio-compressor.md)
- [Studio Delay](studio-delay.md)
- [Studio ReVerb](studio-reverb.md)
- [Tape Echo](tape-echo.md)
- [UniMod](uni-mod.md)
- [Vibrato modulation effect](vibrato.md) - The dedicated Vibrato effect block (EffectKind::Vibrato): a wet-only modulated delay-line vibrato engine with four modes (Classic/Tape/Modern/Random), capped feedback, fixed-seed PRNGs, the full carrier/registration sweep, six brand-free factory presets, and the 34-test verification battery with pinned golden digests.

# Directories

- [ui](ui/)
