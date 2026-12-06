# Files

- [BBD Chorus effect system](bbd-chorus.md) - The BBD Chorus block — a port of jpcima/ensemble-chorus (BSL-1.0) with a 6-line bucket-brigade engine — covering its signal chain, parameter laws, the 2026-12 audio-defect wave (Clarity liveness, onset blowup, ensemble detune, authenticity noise/rails), and the inherited upstream delay-geometry conventions.
- [BBD Delay block](bbd-delay.md) - The BBD Delay effect block — a reference BBD (bucket-brigade) analog delay engine with an 8-knob parameter set, lane-aware 1-channel stereo width, and its integration into the chain and UI.
- [TONE3000 Cloud and session services](cloud-services.md)
- [Built-in effects: modes, dials, invariants](effects-invariants.md)
- [IR convolution and `BudgetConvolver`](ir-convolution.md)
- [June Chorus](june-chorus.md) - The June Chorus dual-voice chorus block — per-voice circular-delay + triangle-LFO + 1-pole-LP DSP, 13 parameters, a node-strip 7x2 layout with M1/M2 voice toggles, and a Lucide June-60 icon.
- [NAM Amp tone stack](nam-amp-tone.md) - How the NAM Amp block's selectable tone stack realizes per-circuit EQ — the relative-to-noon ratio, the 1 kHz unity anchor, the common-s-factor strip, the dual stability gate, the true-exponential knob tapers, the knob-pop crossfade, the weak-knob deviation boost, and the post tone-stack 5-band graphic EQ with its on/off bypass and LC/HC cut knobs.
- [NAM engine and model loading](nam-engine.md)
- [Parameter system and knob-to-DSP wiring](param-chain-wiring.md)
- [Presets and runtime persistence](presets-persistence.md) - The .t3kpreset on-disk format (v1 T3KB / v2 T3KH), the PresetManager three-tier layout and lazy migration, bounded chain undo history, per-machine UI prefs, and the standalone autosave path.
- [Rack Delay effect](rack-delay.md) - The RackDelay block — a 24 kHz companded multi-tap delay (SDE-3000-inspired) with a 3 s circular line, 8/12/16/24-bit quantization, user-dialled dither Noise (OFF = silent), three toggleable taps, 48k mode, 2x time, triangle-LFO modulation, HP/Dark shelving, M/S Width, and Feedback — and its chain/UI integration.
- [Rack ReVerb effect](rack-reverb.md) - The RackReverb block — a 21-mode algorithmic reverb on a vendored, extended WetReverb 24 kHz/12-bit engine (comb + allpass + early reflections) with a figure-8 HallTank, spring stage, FDN shimmer, LowMidFill, per-mode comb PEQ/taper/HF-shelf/drive spectral levers, user LFO layers on comb/tank/spring, matched dither, a Vint hi-fi/vintage latch, per-mode level normalization, and an 8-family mode menu — and its chain/UI integration.
- [Stereo width/spread lane system](stereo-width-lanes.md) - How the plugin produces real stereo from its one-channel-per-lane chain — the setSpreadLane() lane-desync pattern, which effects use it, and the Haas-lane vs per-lane-flip vs M/S mechanisms.
- [Studio Chorus](studio-chorus.md) - The Studio Chorus effect block — a modulated-delay (LFO) stereo chorus with a Lagrange 5th-order fractional-delay read and 10 genuinely distinct DSP topologies (Standard/Subtle/Deep/Vintage/Wide/Ensemble/Organic/Rotary/Shimmer/Throaty), 12 stored parameters including the Delay and HPF knobs, a reverb-style preset-loader mode interface presented as a 3-column family menu, and a dedicated ce-chorus icon.
- [Studio Compressor](studio-compressor.md)
- [Studio Delay effect system](studio-delay.md) - The Studio Delay block — a 17-mode modelled studio delay (biquad-filter, BBD, tape, pitch and ducking families) with the 2026-12 correctness wave (2pi corner fix, noon transparency, Tone revival, BBD fc/T law, unity tape clip, Q<1 stability rule) and its T1-T4 tap-button UI.
- [Studio Reverb (24-voice modelled reverb block)](studio-reverb.md)
- [Tape Echo effect](tape-echo.md) - The TapeEcho block — a three-head tape delay (1x/1.9x/2.75x read heads, 40-500 ms Time scale, wow & flutter, generation loss, age-driven noise and splice dropouts) with a parallel SpringReverb tank in Standard or Tape mode — and its chain/UI integration.
- [UniMod univibe effect system](uni-mod.md) - The UniMod block — a clean-room grey-box uni-vibe optical-modulation effect (staggered photonic cells, vactrol-modeled LDRs, Chor/Vib modes, drama-tuned character guards, Fat toggle) with its node-strip UI and registration surface.

# Directories

- [ui](ui/)
