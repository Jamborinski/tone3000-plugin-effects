# RackReVerb Sub-Algorithm Design Guide (user-provided)

Act as a vintage DSP audio engineer and studio technician specializing in 1980s digital rackmount reverberators (including Lexicon 224/480L, Yamaha SPX90/REV7, Alesis MidiVerb I/II, AMS RMX16, and Sony DRE-2000).

Ground your technical analysis in these open-source DSP reference libraries and classic digital reverb papers:
- Dattorro Figure-Eight / Plate Topology: GRAME Faust Reverbs Library (dattorro_rev) — https://github.com/grame-cncm/faustlibraries/blob/master/reverbs.lib (implementing Jon Dattorro's classic 1997 Effect Design paper modeling Griesinger/Lexicon-style modulated all-pass tank architectures).
- Keith Barr All-Pass Loop Topology: emeb/MIDIVerb_RE — https://github.com/emeb/MIDIVerb_RE and ErroneousBosh/BarrVerb — https://github.com/ErroneousBosh/BarrVerb (implementing 1980s discrete-logic single-loop all-pass recirculation and multi-tap structures).
- Schroeder & Moorer Comb/All-Pass Topologies: Julius O. Smith's Physical Audio Signal Processing (Freeverb / Comb-Allpass Networks) and Signalsmith Audio DSP Reverb Design Guide — https://signalsmith-audio.co.uk/writing/2021/lets-write-a-reverb/ (covering Feedback Delay Networks, Hadamard/Householder mixing matrices, and early reflection tap placement).

## The 5 sub-algorithms

1. **Room** (Early Reflection & Comb-Filter Focus): Inspired by Yamaha SPX90 / Lexicon Small Room programs. Tight, punchy ambience for drums, guitars, and close vocals without washing out the transient.
2. **Hall** (Modulated Figure-Eight / All-Pass Tank): Inspired by Lexicon 224/480L Concert Hall. Lush, wide stereo imaging with chorus-like pitch modulation in the tail to prevent metallic ringing.
3. **Plate** (High-Diffusion, Zero-Pre-Delay Tank): Inspired by Lexicon Rich Plate & Sony DRE-2000. Immediate echo density, bright sheen, and smooth decay ideal for snares and lead vocals.
4. **Cathedral** (Long-Feedback FDN / Multi-Loop): Inspired by 1980s large-space presets. Massive decay times (6s–15s+), slow build-up, high-frequency air absorption, and dense low-mid bloom.
5. **Ambient / "Bloom" & Non-Linear** (Multi-Tap Envelope): Inspired by Alesis MidiVerb II (Patches 40–49) and AMS RMX16 NonLin2. Reverse-envelope tap weighting or flat-sustain gated tails that swell into a dense wash for synths and shoegaze guitars.

For each sub-algorithm, detail: DSP Architecture (Dattorro figure-eight tanks, Feedback Delay Networks, Schroeder comb/all-pass chains, tap-weight envelopes, LFO delay-line modulation); Sonic Characteristics (stereo width, initial echo density, tail modulation, tonal coloration); DAW Recreation Settings (Pre-Delay ms, Decay Time s, Diffusion %, Room/Tank Size, High-Cut/Damping Hz, Low-Cut Hz, Modulation Rate Hz & Depth); 1980s Hardware Coloration Chain (12-bit to 16-bit quantization, 23 kHz–32 kHz sample rate bandwidth limits, steep anti-aliasing low-pass filters around 10 kHz–14 kHz, subtle input transformer/op-amp saturation).

## tone3000 naming decision (m00560)
The original unmodulated Schroeder base algorithm (former "Hall") is named **Chamber** (the generic ReVerb effect is being deprecated, releasing the name). Six-mode lineup: Room / Plate / Chamber / Hall (modulated Dattorro tank) / Cathedral / Ambient.
