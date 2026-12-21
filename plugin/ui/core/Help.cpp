#include "Help.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>

#include "Design.h"

namespace t3k::ui::help {
namespace {

using juce::String;

constexpr bool kTouch = design::kCoarsePointer;

// The copy is full of typographic characters; juce::String(const char*)
// asserts on non-ASCII, so every literal goes through here.
String U(const char* utf8) { return String::fromUTF8(utf8); }

// OS-correct modifier chords: glyphs + hyphen on Apple platforms, spelled
// out + plus elsewhere.
String chord(const char* macGlyph, const char* name, const char* gesture) {
  return design::kAppleModifierGlyphs ? U(macGlyph) + "-" + gesture : String(name) + "+" + gesture;
}
String shift(const char* gesture) { return chord("\u21e7", "Shift", gesture); }
String alt(const char* gesture) { return chord("\u2325", "Alt", gesture); }

// Shared legend for every knob (touch has no modifiers or second button).
const String& knobKeys() {
  static const String keys =
      kTouch ? U("drag up or down: adjust - double tap: reset - tap the name: type")
             : shift("drag") + U(": fine - double-click: type - ") + alt("click") + ": reset";
  return keys;
}

String knobDesktop(const char* name, const char* desc) {
  return U(name) + ": " + U(desc) + " " + knobKeys();
}

// Desktop pointer vocabulary rewritten for touch. `Right-click` first, since
// it contains `click`; everything a right-click reaches answers a touch and
// hold on a touch screen.
String touchify(String s) {
  if (!kTouch) return s;
  return s.replace("Right-click", "Touch and hold")
      .replace("right-click", "touch and hold")
      .replace("Click", "Tap")
      .replace("click", "tap");
}

std::map<Key, String> buildTable() {
  std::map<Key, String> t;

  // Faceplate: gains
  t[Key::inputLevel] = knobDesktop("Input", "chain input level, +/-24 dB.");
  t[Key::inputMode] = U("Input Mode: how the stereo source feeds the chain. Click: choose.");
  // Menu rows. The first two are the same routing (the natural one for the
  // chain mode), worded for what it does there: a mono chain sums, stereo
  // chains take one channel each.
  t[Key::inputModeSum] = U("Stereo SUM (L+R): both channels folded to mono into the chain.");
  t[Key::inputModeStereo] = U("Stereo: channel 1 feeds the Left chain, channel 2 the Right.");
  t[Key::inputModeDualMono] =
      U("Dual Mono (L&R): L and R each run the chain separately, identical stereo chains. "
        "2x CPU (spread across cores with Multi-core). Spread off.");
  t[Key::inputModeLeft] = U("Left: channel 1 on both sides.");
  t[Key::inputModeRight] = U("Right: channel 2 on both sides.");
  t[Key::outputLevel] = knobDesktop("Output", "master output level, +/-24 dB.");
  t[Key::outputBalance] = knobDesktop("Balance", "level trim between chains, +/-12 dB (pre-pan). Center: off.");
  t[Key::autoBalance] = U("Auto Balance: click, play ~2 s to match chain levels. Click again: cancel.");

  // Faceplate: gate, tone stack, stereo image
  t[Key::gate] = knobDesktop("Gate", "noise gate threshold, -100 to 0 dB. Right-click: advanced.");
  // Same touch caveat as the spread power below: the deck answers a hold on
  // the Gate knob only.
  t[Key::gatePower] = kTouch ? U("Gate Power: noise gate on/off.")
                             : U("Gate Power: noise gate on/off. Right-click: advanced.");
  t[Key::gateRelease] =
      knobDesktop("Release", "how fast the gate closes, 5-500 ms. Short: tight - long: natural tails.");
  t[Key::gateHold] = knobDesktop("Hold", "time the gate stays open after the signal drops, 0-200 ms.");
  t[Key::gateRange] = knobDesktop("Range", "how deep the gate closes, 20-80 dB. 80: mute - 20: tame.");
  t[Key::pitch] = knobDesktop("Pitch Shift",
                              "transpose the input +/-24 semitones. STEP off: whammy sweep. Right-click: advanced.");
  t[Key::pitchPower] = kTouch ? U("Pitch Power: pitch shift on/off. On adds latency.")
                              : U("Pitch Power: pitch shift on/off. On adds latency. Right-click: advanced.");
  t[Key::pitchStep] = U("STEP: snap the shift to whole semitones (transpose). Off: smooth sweep, like a whammy.");
  t[Key::pitchTonality] =
      knobDesktop("Tonality", "highs above this stay put, 1-20 kHz. Keeps pick attack bright; Off: pure shift.");
  t[Key::pitchWindow] = knobDesktop(
      "Buffer", "shifter delay buffer, 20-60 ms. Short: less latency - long: cleaner, more latency.");
  t[Key::pitchMix] =
      knobDesktop("Mix", "dry/shifted blend. 100%: pure shift - lower: mix the dry back in.");
  t[Key::toneBass] = knobDesktop("Bass", "tone stack lows, 0-10: +/-20 dB shelf at 150 Hz.");
  t[Key::toneMiddle] = knobDesktop("Middle", "tone stack mids, 0-10: +/-15 dB bell at 425 Hz.");
  t[Key::toneTreble] = knobDesktop("Treble", "tone stack highs, 0-10: +/-10 dB shelf at 1.8 kHz.");
  t[Key::tonePower] = U("Tone Stack Power: Bass/Middle/Treble on/off.");
  t[Key::spreadOffset] =
      knobDesktop("Offset", "double-track lag, up to 24 ms toward L or R. Center: off. Right-click: advanced.");
  t[Key::spreadWobble] = knobDesktop("Wobble", "humanizing delay drift, up to +/-1.2 ms.");
  t[Key::spreadWobblePower] =
      U("Wobble Power: delay drift on/off. Off: a static, more comb-like double.");
  t[Key::spreadCrossover] = knobDesktop("Crossover", "lows below the cutoff stay dual-mono, 33-520 Hz.");
  t[Key::spreadCrossoverPower] =
      U("Crossover Power: off doubles the full band (lows lose mono safety).");
  t[Key::spreadDiffuse] = U("Diffuse Power: phase-decorrelates the lagged side. Off: a pure delay.");
  t[Key::spreadPre] =
      U("PRE: Spread before the chain, each side plays the amp on its own (2x amp CPU). Off: after the chain.");
  t[Key::spreadAdvert] = U("Spread: mono-to-stereo double via a wobbling short lag. Click: enable.");
  // On touch the advanced deck answers a hold on the Offset knob only, so the
  // power rows drop the tail touchify would turn into a false promise.
  t[Key::spreadPower] = kTouch ? U("Spread Power: spread off; collapses its controls.")
                               : U("Spread Power: spread off; collapses its controls. Right-click: advanced.");
  t[Key::imageCorrelation] =
      U("Mono safety: dim: safe - yellow: caution - red: cancellation on mono sum.");
  t[Key::spreadMonoOutput] =
      U("Spread: unavailable, the output is mono (mono track or one-channel output device).");
  t[Key::spreadDualMono] =
      U("Spread off in Dual Mono: the chain already outputs two real channels.");
  t[Key::alignOffset] = knobDesktop(
      "Offset", "corrective chain alignment, up to 24 ms toward L or R. Center: off. Right-click: advanced.");
  t[Key::alignWobble] = knobDesktop("Wobble", "humanizing drift of the align delay, up to +/-1.2 ms.");
  t[Key::alignWobblePower] = U("Wobble Power: drifts the delayed chain like an ADT double-track.");
  t[Key::alignCrossover] = knobDesktop("Crossover", "lows below the cutoff skip the deck, 33-520 Hz.");
  t[Key::alignCrossoverPower] = U("Crossover Power: on keeps lows out of the delay and diffusion.");
  t[Key::alignDiffuse] = U("Diffuse Power: phase-decorrelates the delayed chain for width.");
  t[Key::alignAdvert] = U("Align: corrective chain time alignment. Click: enable.");
  t[Key::alignPower] = kTouch ? U("Align Power: align off; collapses its controls.")
                              : U("Align Power: align off; collapses its controls. Right-click: advanced.");
  t[Key::autoAlign] =
      U("Auto Align: a 0.5 s internal sweep time-aligns the chains and fixes inverted polarity. Click again: cancel.");

  // Top bar
  t[Key::tuner] = U("Tuner: chromatic tuner. Click again: back.");
  t[Key::undo] = U("Undo: revert last chain edit.");
  t[Key::redo] = U("Redo: re-apply undone edit.");
  t[Key::settings] = U("Settings: plugin and audio options.");
  t[Key::account] = U("Account: settings and TONE3000 sign-out.");
  t[Key::monoMode] = U("Mono: one chain, both outputs.");
  t[Key::stereoMode] = U("Stereo: Left and Right chains, side by side.");

  // Presets
  t[Key::presetPrev] = U("Previous Preset: step back through the list.");
  t[Key::presetNext] = U("Next Preset: step forward through the list.");
  t[Key::presetBrowse] = U("Presets: browse factory and user presets.");
  t[Key::presetSave] = U("Save Preset: store the current chain. Same name: overwrite.");
  t[Key::presetNew] = U("New: clear the chain and reset every control to its default.");
  t[Key::presetRename] = U("Rename: edit name. Enter: commit - Esc: cancel.");
  t[Key::presetDelete] = U("Delete: remove this preset.");
  t[Key::presetReorder] = U("Reorder: drag presets into a custom order. Prev/Next and MIDI follow it.");
  t[Key::presetDrag] = U("Drag: move this preset within its section.");
  t[Key::presetPcToggle] =
      U("MIDI PC: show each preset's program change number. Prev/Next and PC follow the list order.");
  t[Key::presetPc] = U("PC: the MIDI program change number that loads this preset.");

  // Tone browser
  t[Key::browserSearch] = U("Search: find tones on TONE3000 by title, gear, tags or creator.");
  t[Key::browserSearchProfile] = U("Search: find tones in this list by title.");
  t[Key::browserMoreFilters] = U("Filters: sort, and narrow by format, tags, makes, creators or calibration.");
  t[Key::browserFewerFilters] = U("Fewer filters: fold these away. They stay applied.");
  t[Key::browserVerified] = U("Verified: only tones from verified creators.");
  t[Key::browserProfile] = U("Profile: your recently used, favorited or created tones.");
  t[Key::browserGear] = U("Gear: only tones of this type. Click again: all types.");
  t[Key::browserSort] = U("Sort: order the results.");
  t[Key::browserFormat] = U("Format: only NAM captures or impulse responses.");
  t[Key::browserTags] = U("Tags: only tones carrying any of the chosen tags.");
  t[Key::browserMakes] = U("Makes: only tones of the chosen makes and models.");
  t[Key::browserCreators] = U("Creators: only tones by the chosen creators.");
  t[Key::browserCalibrated] = U("Calibrated: only tones with a calibrated model.");
  t[Key::browserAudio] = U("Audio: find the captures that sound closest to a recording.");
  t[Key::browserAudioRemove] = U("Remove: leave the search by audio.");
  t[Key::browserAudioRetry] = U("Try again: run the search by audio again.");
  t[Key::browserAudioChoose] = U("Choose a recording: a 2 to 30 second audio file. Or drop one here.");
  t[Key::browserClearFilter] = U("Click the name: change this filter - x: clear it.");
  t[Key::browserProfileLocked] =
      U("Unavailable while a profile filter is set: your own tones list by title and gear only. Clear the profile to use it.");
  t[Key::browserCalibratedIr] = U("Not for impulse responses: cabinets and spaces carry no calibration data.");
  t[Key::browserBackToTrending] = U("Back: to the trending tones.");
  t[Key::browserAudition] = U("Audition: hear this tone in your chain before you choose it.");
  t[Key::browserAuditionStop] = U("Stop: your chain goes back to how it was. Click the card to keep the tone.");

  // Sign-in screen
  t[Key::signInBack] = U("Back: stop signing in and return.");
  t[Key::signInCopyLink] = U("Copy Link: copy the sign-in link to paste into any browser on this machine.");
  t[Key::signInPhone] =
      U("Sign in on a different device: scan a QR code or type a code on your phone, no browser needed here.");
  t[Key::signInNewCode] = U("New code: get a fresh code for your phone.");
  t[Key::signInRetry] = U("Try again: start the sign-in over.");
  t[Key::signInDismiss] = U("Dismiss: drop the error and return.");

  // Chain gallery
  t[Key::addTile] =
      U("Add Tone: browse TONE3000 for this slot, or drop a .nam or IR .wav file (or a folder of them). Right-click: paste / load file - drag: move.");
  t[Key::closeToneBrowser] = U("Close: back to the chain.");
  t[Key::copyBlock] = U("Copy: copy this block (tone, model and all settings).");
  t[Key::pasteBlock] = U("Paste: add a copy of the copied block in this slot.");
  t[Key::addEffectDelay] =
      U("Add Delay: insert a built-in delay in this slot. Right-click it to tune time and feedback.");
  t[Key::addEffectChorus] =
      U("Add Chorus: insert a built-in chorus in this slot. Right-click it to tune rate and depth.");
  t[Key::addEffectTremolo] =
      U("Add Tremolo: insert a built-in tremolo in this slot. Right-click it to tune rate, depth and LFO shape.");
  t[Key::addEffectWaveGen] =
      U("Add Wave: insert a test-tone generator in this slot -- a fixed 440 Hz tone of a selectable shape, for testing.");
  t[Key::addEffectVolume] =
      U("Add Volume: insert an output-volume block in this slot -- a single -24..+24 dB knob.");
  t[Key::addEffectCompressor] =
      U("Add Compressor: insert a built-in multi-mode compressor in this slot. Right-click to tune ratio, attack, release, tone and mode.");
  t[Key::addEffectReverb] =
      U("Add Reverb: insert a digital comb-bank reverb in this slot. Right-click to tune decay, pre-delay, tone, size and modulation.");
  t[Key::addEffectSpringReverb] =
      U("Add Spring Reverb: insert a multi-coil mechanical spring reverb in this slot. Right-click to tune size, resonance, damping, coupling, pitch, coils, dispersion and modulation.");
  t[Key::addEffectOceanReverb] =
      U("Add Ocean Reverb: insert an FDN wash reverb in this slot. Right-click to tune size, feedback, damping, pre-diffusion, modulation and spread.");
  t[Key::addEffectConvolution] =
      U("Add Convolver: insert a true convolution reverb block. Load an IR (mono/stereo/quad wav) to tune trim, length scale, width and gain.");
  t[Key::addEffectNamAmp] =
      U("Add NAM Amp: insert an amp-modeling block. Load a .nam file into it, then tune the tone stack, presence/depth and graphic EQ from its strip.");

  // Node view
  t[Key::nodeViewToggle] =
      U("View: switch the chain screen between the tile gallery and the node grid (the small block signal path + parameter strip).");
  t[Key::nodeView] =
      U("Node grid: the left lane as a signal path in one or two left-to-right rows (row 2 enters under the In label after row 1's out arrow). An empty slot is a pass-through; drag a block to move it, or drop one from the palette to place it.");
  t[Key::nodeEmptySlot] =
      U("Empty slot: the signal passes straight through. Drop a block from the palette (or drag an existing one in) to populate it.");
  t[Key::node] =
      U("Node: a chain block in the grid. Click to select it and load its settings into the parameter strip below; drag to move it to another slot.");
  t[Key::nodePower] =
      U("Power: enable or disable this block (the same toggle as the tile\u2019s power switch; a disabled block passes signal through).");
  t[Key::nodeRemove] =
      U("Remove: delete this block from the chain (its slot becomes an empty pass-through).");
  t[Key::nodeMode] =
      U("Mode/type: the block\u2019s operating mode (the same selector as the tile\u2019s right-click mode menu).");
  t[Key::effectConvolution] = U("Convolution setting: adjust the value for this block.");
  t[Key::convGain] = knobDesktop("Gain", "convolver output level, -24..+24 dB (0.5 = unity). The IR is energy-normalised on load.");
  t[Key::convDry] = knobDesktop("Dry", "level of the DRY (un-processed) path that blends in under the Mix, -24..+24 dB (0.5 = unity). Does not touch the wet/IR; Mix and Dwell keep their usual roles.");
  t[Key::convWidth] = knobDesktop("Width", "stereo width of the reverb: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain). Mono IR: widens with a Haas spread.");
  t[Key::convStartS] = knobDesktop("Start", "trim window start, in seconds of the raw IR (0 = from the top). Rebuilds the kernel.");
  t[Key::convEndS] = knobDesktop("End", "trim window end, in seconds of the raw IR (0 = to the end). Rebuilds the kernel.");
  t[Key::convPitch] = knobDesktop("Time", "time-scale of the IR, 0.25x..4x log (1.0x = the IR's native length). Pitched down = longer, darker tail.");
  t[Key::convPre] = knobDesktop("Pre", "wet pre-delay, 0..100 ms: the dry signal passes first this long before the reverb starts.");
  t[Key::convFadeIn] = knobDesktop("F In", "ramp the kernel's attack over % of its length (0..100).");
  t[Key::convFadeOut] = knobDesktop("F Out", "ramp the kernel's tail over % of its length (0..100).");
  t[Key::convInCurve] = knobDesktop("InCrv", "steepness of the F In ramp (0 = linear, 100 = strongest curve).");
  t[Key::convOutCurve] = knobDesktop("OutCrv", "steepness of the F Out ramp (0 = linear, 100 = strongest curve).");
  t[Key::convMod] = knobDesktop("Mod", "live wet-tail modulation (0 = off): incoherent wobble added to the reverb tail, dry untouched.");
  t[Key::convIrLoad] = knobDesktop("Load IR", "pick a wav/aiff impulse response (mono, stereo or quad). The quad law folds L=(c0+c2)/sqrt(2), R=(c1+c3)/sqrt(2).");
  t[Key::addEffectCabinet] = U("Add a Cabinet block: two IR slots you load from files and blend between.");
  t[Key::effectCabinet] = U("Cabinet setting: adjust the value for this block.");
  t[Key::cabBlend] = knobDesktop("Blend", "crossfade between the two cabinet IRs: 0 = slot A only, 1 = slot B only.");
  t[Key::cabLevelA] = knobDesktop("Level A", "level of cabinet IR slot A, -24..+24 dB (0.5 = unity).");
  t[Key::cabLevelB] = knobDesktop("Level B", "level of cabinet IR slot B, -24..+24 dB (0.5 = unity).");
  t[Key::cabPanA] = knobDesktop("Pan A", "constant-power pan of cabinet IR slot A: 0 = hard left, 0.5 = centre, 1 = hard right.");
  t[Key::cabPanB] = knobDesktop("Pan B", "constant-power pan of cabinet IR slot B: 0 = hard left, 0.5 = centre, 1 = hard right.");
  t[Key::cabSmoothA] = knobDesktop("Smooth A", "anti-alias smoothing lowpass on cabinet IR slot A: full-open (1) = none, lower = darker/cleaner.");
  t[Key::cabSmoothB] = knobDesktop("Smooth B", "anti-alias smoothing lowpass on cabinet IR slot B: full-open (1) = none, lower = darker/cleaner.");
  t[Key::cabLpA] = knobDesktop("LP A", "low-pass on cabinet IR slot A: full-open (1) = none, lower = cuts the highs.");
  t[Key::cabLpB] = knobDesktop("LP B", "low-pass on cabinet IR slot B: full-open (1) = none, lower = cuts the highs.");
  t[Key::cabHpA] = knobDesktop("HP A", "high-pass on cabinet IR slot A: full-open (0) = none, higher = cuts the lows.");
  t[Key::cabHpB] = knobDesktop("HP B", "high-pass on cabinet IR slot B: full-open (0) = none, higher = cuts the lows.");
  t[Key::cabLowA] = knobDesktop("Low A", "low shelf on cabinet IR slot A: 0.5 = flat (0 dB), lower = cuts the lows, higher = boosts them.");
  t[Key::cabLowB] = knobDesktop("Low B", "low shelf on cabinet IR slot B: 0.5 = flat (0 dB), lower = cuts the lows, higher = boosts them.");
  t[Key::cabMidA] = knobDesktop("Mid A", "mid peak on cabinet IR slot A: 0.5 = flat (0 dB), lower = cuts the mids, higher = boosts them.");
  t[Key::cabMidB] = knobDesktop("Mid B", "mid peak on cabinet IR slot B: 0.5 = flat (0 dB), lower = cuts the mids, higher = boosts them.");
  t[Key::cabHighA] = knobDesktop("High A", "high shelf on cabinet IR slot A: 0.5 = flat (0 dB), lower = cuts the highs, higher = boosts them.");
  t[Key::cabHighB] = knobDesktop("High B", "high shelf on cabinet IR slot B: 0.5 = flat (0 dB), lower = cuts the highs, higher = boosts them.");
  t[Key::cabPunchA] = knobDesktop("Punch A", "blend of the close-mic reference (Punch) IR into cabinet slot A: 0 = off, more = more aggressive mic character.");
  t[Key::cabPunchB] = knobDesktop("Punch B", "blend of the close-mic reference (Punch) IR into cabinet slot B: 0 = off, more = more aggressive mic character.");
  t[Key::cabPhaseTimeA] = knobDesktop("PhTm A", "phase time of cabinet IR slot A: 0-3 ms delay (the reference's 'Phase Time'). 0 = no delay (true bypass), 3 ms = 144 samples at 48k. A user-approved latency exception (m04652) - it adds up to 3 ms to the slot's wet.");
  t[Key::cabPhaseTimeB] = knobDesktop("PhTm B", "phase time of cabinet IR slot B: 0-3 ms delay (the reference's 'Phase Time'). 0 = no delay (true bypass), 3 ms = 144 samples at 48k. A user-approved latency exception (m04652) - it adds up to 3 ms to the slot's wet.");
  t[Key::cabAutoAlign] = knobDesktop("Align", "auto phase-align the two cabinet IRs when the second loads: trims the later one's pre-onset samples and flips its polarity if it's inverted. Off to keep both IRs exactly as loaded.");
  t[Key::effectReverb] = U("Reverb setting: adjust the value for this block.");
  t[Key::reverbDecay] = knobDesktop("Decay", "reverb tail length, 50-5000 ms (each mode caps the dial: Room 2 s, Plate / Spring 2.5 s, Digital 2.75 s, Chamber 3 s, Hall 3.5 s). Above the cap the wash's HF darkens so the long tail stays smooth.");
  t[Key::reverbPre] = knobDesktop("Pre", "reverb pre-delay, 0-60 ms (echoes the dry before the tail).");
  t[Key::reverbTone] = knobDesktop("Tone", "reverb brightness, 0 bright to 100% dark.");
  t[Key::reverbSize] = knobDesktop("Size", "reverb size, scales all delay times for a bigger or smaller space.");
  t[Key::reverbWidth] = knobDesktop("Width", "reverb stereo width - 0 = mono (L == R), 1 = wide (decorrelated channels).");
  t[Key::reverbDry] = knobDesktop("Dry", "level of the DRY (un-processed) path that blends in under the Mix, -24..+24 dB (0.5 = unity). Does not touch the wet reverb tail; Mix and Dwell keep their usual roles.");
  t[Key::reverbSharedMod] = knobDesktop("Mod", "lush, warbly chorus ADDED TO the reverb (0 = off, today's static behaviour). Six slow, interweaving delay taps, each darkened (6 kHz) and smoothed on the write path (an 80 ms one-pole) so no transient can be re-emitted -- clicks are removed at the source, not reduced in a post-mix. Layered on top of the FULL reverb level, so turning it on never drops the wet or cuts the front; the sweep ramps in naturally all the way 0 -> 100 %. Body is set by measurement (R2_ModSonicSweep / R2_ModChordClickHunt): at full the chorus layer sits ~10 dB under wet, and the sustained-chord click index is 0.007 (vs 0.351 unsmoothed) with body x0.99999 -- measured to the floor and A/B-picked.");
  t[Key::reverbLoCut] = knobDesktop("LoCut", "high-pass blend under the plate (0 = off, bit-identical to no cut). Rises toward the 45 Hz reference as the knob opens, shaving the low-end body out of the tail without touching the dry signal or the Mod layer.");
  t[Key::reverbShape] = knobDesktop("Shape", "Digital: the LFO shape of the tap waver: Sine, Triangle, Saw, Saw (Down) or Square. Sine = today's default.");
  t[Key::reverbDwell] = knobDesktop("Dwell", "the wet input level of this reverb block, -24..+24 dB (0 dB = unity) -- push it to drive the reverb harder so the tail blooms. On convolution tiles the dial is a -18..+18 dB window.");
  t[Key::reverbMode] = knobDesktop("Mode", "reverb type: Plate (dense 2D wash), Spring (1D metallic), Room (short early set), Chamber (diffuse + LF tail), Hall (long, wide, spatial), Digital (clean 8-comb, the fallback). Select to apply that mode's starting dials; the two signature knobs follow the mode.");
  t[Key::reverbType] = knobDesktop("Type", "a TYPE within the mode: a distinct character BUILT on that mode's engine (a sub-model -- its own laws and structure, not a knob preset). The choice is remembered per mode.");
  t[Key::reverbDensity] = knobDesktop("Density", "Digital: how thick the tail sounds -- low is a crisp dry echo, high blends into a big dense wash.");
  t[Key::reverbMod] = knobDesktop("Mod", "Digital: a slow waver on the taps (subtle motion on the tail).");
  t[Key::reverbSprings] = knobDesktop("Springs", "Spring: how many spring lines blend -- more = smoother, less metallic (1-6).");
  t[Key::reverbSag] = knobDesktop("Sag", "Spring: the low-end sag + the transducer-attack drip (low tones lag and creep longer).");
  t[Key::reverbBright] = knobDesktop("Bright", "Plate: the dense bright onset of the mode wash.");
  t[Key::reverbBloom] = knobDesktop("Bloom", "Plate: the dispersive bright-to-bloom (highs arrive first, low blooms later).");
  t[Key::reverbEarly] = knobDesktop("Early", "Room: the short sharp early-reflection set.");
  t[Key::reverbAir] = knobDesktop("Air", "Room: per-tap air-absorption darkening (the tail darkens over time).");
  t[Key::reverbVolley] = knobDesktop("Volley", "Chamber: the short diffuse early cluster (a dense volley of reflections).");
  t[Key::reverbBass] = knobDesktop("Bass", "Chamber: the extended low-frequency tail (bass outlasts the high end).");
  t[Key::reverbBuild] = knobDesktop("Build", "Hall: the long early build-up -- the energy of the 10-150 ms reflection cluster; more = a longer, denser build.");
  t[Key::reverbSpace] = knobDesktop("Space", "Hall: the lateral width of the early field (more energy on L, less on R) -- the spatial impression.");
  // Ocean Reverb (the 16-line FDN wash) - dedicated copy; the generic effect*/plate keys
  // misdescribed these controls (chorus tone, chorus depth, plate bloom, ...).
  t[Key::oceanSize] = knobDesktop("Size", "scales every FDN line's base delay (0.1x-4x) -- bigger = a longer, more spacious wash.");
  t[Key::oceanFeedback] = knobDesktop("Feedback", "how hard the diffusion network feeds back into itself -- more = a longer, denser tail (0.58 ~ the reference setting).");
  t[Key::oceanDamping] = knobDesktop("Damp", "high-frequency loss on the wash -- 0 = bright, 1 = dark (the tail low-passes as it rises).");
  t[Key::oceanLoCut] = knobDesktop("LoCut", "low-frequency cut under the wash -- 0 = no cut, rising to ~2 kHz. Shaves the low-end body out of the tail without touching the dry signal.");
  t[Key::oceanPreDiffuse] = knobDesktop("PreDiff", "input diffusion density -- smears the incoming signal through an allpass before it enters the network; more = a blurrier, softer onset.");
  t[Key::oceanTankDiffuse] = knobDesktop("TankDiff", "per-line tank diffusion density -- more = denser, more smeared individual lines (a thicker, less comb-like body).");
  t[Key::oceanModRate] = knobDesktop("ModRate", "speed of the LFO that wobbles the FDN delays (log, ~0.01-8 Hz) -- more = faster movement.");
  t[Key::oceanModDepth] = knobDesktop("ModDepth", "how much that LFO wobbles the delays (0-50 samples) -- more = deeper, more 'underwater' motion on the tail.");
  t[Key::oceanSpread] = knobDesktop("Width", "M/S width of the wash -- 0 = mono (L == R), 0.5 = untouched, 1 = extended (1.5x the side).");
  t[Key::oceanBloom] = knobDesktop("Bloom", "decorrelation between the FDN lines' outputs -- 0 = the wash collapses to mono, more = the even/odd lines pan apart for a wider, more enveloping body.");
  t[Key::springSize] = knobDesktop("Size", "the base delay of the spring tank (50-4000 samples @48k; Tape mode maps it live onto the 31-83 ms real-tank window) -- how big the spring sounds.");
  t[Key::springResonance] = knobDesktop("Resonance", "the coil feedback -- higher = a longer, more ringing tail; near the top edge the spring self-oscillates.");
  t[Key::springDamping] = knobDesktop("Damp", "the spring's high-frequency loss -- more = a darker, duller tail (a real spring's damping).");
  t[Key::springCoupling] = knobDesktop("Couple", "the coil cross-coupling -- more = the L/R springs smear into each other.");
  t[Key::springSpread] = knobDesktop("Spread", "the per-coil length spread -- more = the multi-coil tail dephases into a denser wash.");
  t[Key::springPitch] = knobDesktop("Pitch", "the spring delay is pitched by -32..+32 semitones (0.5 = 0) -- detunes the metallic ring to fit the mix.");
  t[Key::springCoils] = knobDesktop("Coils", "how many spring coils blend (1-7) -- more = a smoother, thicker tail.");
  t[Key::springStages] = knobDesktop("Stages", "allpass dispersion stages per coil (1-256) -- more = a smoother, less resonant ring.");
  t[Key::springModRate] = knobDesktop("ModRate", "wobble speed on the spring delay -- Standard/Lush: 0-8 Hz musical drift (quadratic dial); Classic keeps its vintage 0-100 Hz dial. 0 = no movement.");
  t[Key::springModDepth] = knobDesktop("ModDepth", "wobble depth on the spring delay -- Standard/Lush cap the travel at a gentle ~2 ms; Classic keeps the legacy up-to-50%-of-base law. More = a deeper, looser waver.");
  t[Key::springWidth] = knobDesktop("Width", "the wet stereo image width (M/S): 0 = mono, 50% = natural, 100% = extended.");
  // FET Compressor (FET feedback comp; see FetCompressor.h).
  t[Key::fetRatio] = knobDesktop("Ratio", "the compression ratio, detented to the classic FET set: 4:1, 8:1, 12:1, 20:1, or All. Changing the ratio re-sets the Threshold to the button's internal value (4:1 = -24 dB, 8:1 = -18 dB, 12:1 = -12 dB, 20:1 = -6 dB); your fine-tune on top then persists until the next ratio change. All = flat response + the added FET drive.");
  t[Key::fetBody] = knobDesktop("Body", "post-compression low shelf at 180 Hz, -8 to +8 dB: adds warmth and cabinet thump, or cleans up muddy low-mids without boosting sub-rumble. 0 dB = transparent (the shelf pair is a true bypass at 0 dB).");
  t[Key::fetMid] = knobDesktop("Mid", "broad peaking bell at 850 Hz (wide, amp-like Q), -8 to +8 dB: boosts guitar punch, bark and solo definition in a mix, or scoops the mids so a rhythm guitar sits under the vocals. 0 dB = transparent (true bypass).");
  t[Key::fetPresence] = knobDesktop("Pres", "post-compression high shelf at 3.2 kHz, -8 to +8 dB: enhances pick attack and string articulation, or tames overdrive fizz without harsh 10 kHz hiss. 0 dB = transparent.");
  t[Key::fetSat] = knobDesktop("Sat", "headroom / saturation trim: pushes the FET drive stage harder for extra harmonics without slamming the gain-reduction. -12 to +12 dB; noon is the normal value.");
  t[Key::fetThreshold] = knobDesktop("Thresh", "the detector's soft-knee threshold (6 dB knee), -48 to +6 dB. It auto-follows the Ratio button (higher ratio = higher threshold), and you can fine-tune it after the ratio is set -- the value holds until you change the ratio again. In All mode the threshold is inactive.");
  t[Key::fetAttack] = knobDesktop("Attack", "detector attack, 7 positions (default 5) -- lower = snappier, closer clamping on transients.");
  t[Key::fetRelease] = knobDesktop("Release", "detector release, 7 positions (default 4) -- lower = tighter recovery between notes.");
  t[Key::fetSag] = knobDesktop("Sag", "the detector 'sag' delay (transient escape), 0-10 ms: the gain reduction lags behind the signal for a looser, more program-dependent feel. 0 = direct. (No output latency.)");
  t[Key::fetScHp] = knobDesktop("SC HP", "side-chain high-pass, 20-1200 Hz (log) -- what the detector ignores below this; keep low-end out of the detection.");
  t[Key::fetScLp] = knobDesktop("SC LP", "side-chain low-pass, 3-20 kHz -- what the detector ignores above this.");
  t[Key::fetDetect] = knobDesktop("Detect", "the detector wiring (the FET's five detect modes): Lnk (Linked) -- the classic summed detector, L+R drive one gain cell; Dual -- independent per-channel detectors, each side compresses itself; Rev (Reversed) -- cross-driven detectors, each channel's gain follows the other; Mid -- sum-detect only (0.5(L+R)), mono-accurate; Side -- side-detect only (L-R), a width control. A user-owned axis: presets never touch it, and picking a circuit mode never changes it.");
  t[Key::fetMode] = knobDesktop("Mode", "the circuit variation: Classic -- the shipped feedback circuit with the FET saturation stage; Feed -- feedforward detection (the detector reads the input only), program-independent and cleaner; RMS -- averaged (RMS) detection, thicker and more program-dependent; Hard -- hard knee (zero knee width), GR = over x (1 - 1/R) above the threshold; Auto -- program-dependent release, deeper gain reduction stretches the release; Pre-Sat -- the saturation stage moved BEFORE the gain cell; Clean -- transparent hi-fi, feedforward + soft knee with the saturation stage bypassed (Sat is inert here); Smooth -- gentle glue, feedforward + program-dependent release, saturation bypassed. The mode is an INDEPENDENT axis: picking one never changes the preset, the Detect knob, or the eleven knobs.");
  t[Key::fetPreset] = knobDesktop("Preset", "the six factory presets (a preset LOADER): Studio -- the classic 4:1 glue; Vocal -- 8:1 with lifted presence and a touch of drive; Fat Bass -- slow attack/release with a low-shelf boost; SnareSnap -- fastest attack, 20:1 clamp, mid bump; Pump -- slow attack, fastest release, deep threshold; AllFET -- flat response plus the FET saturator. Picking a preset loads its ratio, threshold, times, sag, SC EQ and tone into the knobs; the detect mode is untouched.");
  t[Key::effectFetCompressor] = U("FET Compressor setting: FET feedback compressor (eight circuit variations, ratio-tied threshold, 7-position attack/release, side-chain EQ, five detect modes, six factory presets). Zero host latency.");
  t[Key::addEffectFetCompressor] = U("Add a FET Compressor block to the chain.");
  t[Key::effectDelay] = U("Delay setting: adjust the value for this block.");
  t[Key::effectChorus] = U("Chorus setting: adjust the value for this block.");
  t[Key::effectTremolo] = U("Tremolo setting: adjust the value for this block.");
  t[Key::effectWaveGen] = U("Wave setting: adjust the value for this block.");
  t[Key::effectVolume] = U("Volume setting: adjust the value for this block.");
  t[Key::volume] = knobDesktop("Volume", "Output volume, -24..+24 dB (0 dB = unity).");
  t[Key::waveLevel] = knobDesktop("Output", "Tone output level: 0 silent, 100 full-scale (tone is 440 Hz).");
  t[Key::waveShape] = knobDesktop("Shape", "Tone waveform: Sine, Triangle, Saw, Saw (Down) or Square.");
  t[Key::waveMode] = knobDesktop("Mode", "Constant: a continuous tone. Burst: periodic hits (a better guitar-like testbed).");
  t[Key::waveBurstRate] = knobDesktop("Rate", "How often a burst fires (0.5..10 Hz).");
  t[Key::waveBurstMs] = knobDesktop("Len", "How long each burst lasts (50..1000 ms).");
  t[Key::effectCompressor] = U("Compressor setting: adjust the value for this block.");
  t[Key::effectMix] = knobDesktop("Mix", "dry/wet blend of the effect.");
  t[Key::effectTime] = knobDesktop("Time", "delay time, 5-1000 ms. Toggle: sync to a note value.");
  t[Key::effectFeedback] = knobDesktop("Feedback", "echo repeats (longer tail), 0-90%.");
  t[Key::effectRate] = knobDesktop("Rate", "chorus LFO speed, 0.05-5 Hz.");
  t[Key::effectDepth] = knobDesktop("Depth", "chorus depth, 0-5 ms.");
  t[Key::effectInput] = knobDesktop("Input", "pre-effect input level.");
  t[Key::effectOutput] = knobDesktop("Output", "post-effect output level.");
  t[Key::effectDamping] = knobDesktop("Damping", "low-pass on the delay feedback, 0-100%. (parked: not on the face)");
  t[Key::delaySpread] = knobDesktop("Width", "Offset between the left and right echoes: 0% = same time on both (centred), 100% = left half the time, right 1.5x -- a wide stereo delay.");
  t[Key::effectSpread] = knobDesktop("Width", "stereo spread of the chorus: shifts the L and R LFO up to 90 degrees out of phase for a wider stereo image. 0 = in-phase (narrow), 1 = maximum phase separation.");
  t[Key::effectTone] = knobDesktop("Tone", "chorus tone, neutral at noon: LEFT warms/darkens the chorus copy (up to ~-18 dB at full left), RIGHT brightens it (up to +18 dB high shelf at full right).");
  t[Key::studioDelayTone] = knobDesktop("LP EQ", "the low-pass on the repeats: 0 = airy (the top end is kept), 1 = dark/warm (the highs roll off). The corner is not one frequency -- each mode colours it its own way: the BBD lines get darker as the time lengthens, the biquad lines (FET, Drifter, Analog, Shiny Tape) darken through their own filter, the cascade lines add poles above noon.");
  t[Key::studioDelayMod] = knobDesktop("Mod Depth", "modulation depth on the repeat path: the echoes waver in pitch around the dialed time while the dry note stays put. 0 = the straight tap (no waver), 1 = maximum waver. Each mode wavers its own way -- the tape lines a slow wow/flutter drift, the rest a noise-driven wobble; Tremolo instead scales the depth of its amplitude gate (the wet pulses between a gentle throb and a full on/off chop).");
  t[Key::studioDelayModRate] = knobDesktop("Mod Rate", "wobble SPEED for the Mod Depth knob: how fast the repeats waver in pitch around the dialed time. 0 = a super-slow drift, 1 = fast flutter. The DEPTH of the waver is the Mod Depth knob beside it. In Tremolo and Trance Gate the rate is the GATE rate -- how fast the wet pulses / chops.");
  t[Key::studioDelayDensity] = knobDesktop("Diffusion", "how much allpass diffusion is blended into the tail: 0% = the clean tap, 100% = a smeared, thick, double-wide wash. Higher density also deepens the Mod waver.");
  t[Key::studioDelayEqLow] = knobDesktop("HP EQ", "a 100 Hz high-pass blended onto the repeats: 0 = the full low end is kept, 1 = the low end is scooped out (tighter, less muddy tail). The corner is fixed at 100 Hz -- the knob is the blend amount. Applied after the per-mode tone stage.");
  t[Key::studioDelayDiffSize] = knobDesktop("Smear", "the allpass diffusion SIZE: 0 = a short 4-stage smear (tight), 1 = a long 13-stage smear (wide, smeared). The AMOUNT of smear is the Diffusion knob beside it; the mode decides the family, this picks short vs long.");
  t[Key::studioDelayColorDrive] = knobDesktop("Comp", "a soft-clip drive on the repeats: 0 = clean, 1 = a heavy saturation that thickens and compresses the tail. A general colour stage on top of the per-mode character.");
  t[Key::studioDelayColorAge] = knobDesktop("Soft", "a delay-dependent darkening: the older (quieter) a repeat gets, the darker it turns. 0 = the tail stays bright, 1 = the repeats lose their top end as they fade -- the tape-worn, age-in effect.");
  t[Key::studioDelayStyle] = knobDesktop("Style", "the L/R routing: Single = one shared tap (mono, both speakers get the same echo) with a small Offset; Dual = independent L/R echoes (double the Offset); Ratio = R is 0.618x the L time (golden-ratio pseudo-reverb); PingPong = the echo bounces L to R with a cross feedback; Quad = the multi-head tape (the T1-T4 taps are mixed 2x harder for the widest image).");
  t[Key::studioDelayTapA] = knobDesktop("T1", "the first extra delay tap (on/off): a second echo at half the base time. The 4 taps (T1-T4) layer extra echoes at related times -- T1 = 0.5x, T2 = 0.33x, T3 = 1.5x, T4 = 2.0x the base time -- for a denser, multi-tap tail.");
  t[Key::studioDelayTapB] = knobDesktop("T2", "the second extra delay tap (on/off): an echo at a third of the base time. Part of the 4-tap multi-tap (T1-T4) that layers extra echoes for a denser tail.");
  t[Key::studioDelayTapC] = knobDesktop("T3", "the third extra delay tap (on/off): an echo at 1.5x the base time (a longer, trailing echo). Part of the 4-tap multi-tap (T1-T4).");
  t[Key::studioDelayTapD] = knobDesktop("T4", "the fourth extra delay tap (on/off): an echo at 2x the base time (the longest trailing echo). Part of the 4-tap multi-tap (T1-T4).");
  t[Key::studioDelaySpread] = knobDesktop("Offset", "the L/R delay offset between the two echo taps: 0% = the same time on both channels (centred image), 100% = the left echo at half the base time and the right at 1.5x -- a wide stereo delay. This is the tap-TIME offset; the Width knob beside it folds/expands the image.");
  t[Key::studioDelayWidth] = knobDesktop("Width", "stereo width of the wet: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain).");
  t[Key::studioDelayAir] = knobDesktop("Air", "High-shelf sparkle on the repeats -- airy top end (shelf ~8 kHz, up to +6 dB). 0 = off. Wet-side: the feedback loop is untouched, so the tail stays stable at any setting.");
  // BBD Delay (the analog bucket-brigade delay)
  t[Key::addEffectBbdDelay] =
      U("Add BBD Delay: insert an analog bucket-brigade delay in this slot. Right-click to tune time, feedback, tone, warble rate/depth, width, grain and dirt.");
  t[Key::effectBbdDelay] = U("BBD Delay setting: adjust the value for this analog bucket-brigade delay block.");
  t[Key::bbdDelayTone] = knobDesktop("Tone", "the brightness of the repeats: 0 = dark, damped paper-tape tone; 1 = bright, full-bandwidth echoes.");
  t[Key::bbdDelayModRate] = knobDesktop("ModRate", "the BBD warble SPEED: how fast the bucket-brigade stage clock wobbles (a slow 0.5-8 Hz wow plus fast clock flutter).");
  t[Key::bbdDelayModDepth] = knobDesktop("Mod", "the BBD warble DEPTH: how hard the stage clock wobbles (the thickness of the analog smear).");
  t[Key::bbdDelayWidth] = knobDesktop("Spread", "stereo spread of the delay: a Haas time-offset between L and R. 0 = centre (no offset), 1 = widest.");
  t[Key::bbdDelayGrain] = knobDesktop("Grain", "analog BBD grain: 0 = clean (digital-timed, no stage artifacts), 1 = full bucket-brigade grain (stage smear, sample-and-hold staircasing and accumulating chip noise). Chip and Warm modes keep an always-on internal grain floor; Grain deepens it.");
  t[Key::bbdDelayDirt] = knobDesktop("Dirt", "analog saturation on the BBD loop: 0 = clean, 1 = grungy. In Grit mode the Dirt knob scales the extra feedback drive on top of the mode's internal drive floor (the fold stays engaged at 0).");
  t[Key::bbdDelayMode] = knobDesktop("Mode", "the 9-voice BBD mode wave. Picking a mode re-seeds its entry set to that mode's default on a live switch (loading a saved project never re-seeds). Grain and Dirt are never re-seeded -- they stay where you put them, and every mode keeps its character with them at 0. Standard: Standard (the original BBD law, bit-identical). Character: Chip (slower virtual clock -- an 8 kHz hold -- plus clock feed-through noise, always-on at Grain 0 via a mode-internal floor that Grain deepens; entering re-seeds Mod), Splice (deep dropout notches ~2/s plus print-through: a faint ghost of the previous write pre-echoes; entering re-seeds Feedback), LoFi (dark vintage floor: a 24 kHz zero-order hold plus ~8-bit quantisation on the wet read; entering re-seeds Tone), Warm (a gentle grain floor, a lazy dialed-back warble and an always-on warm stage -- a gentle warmth filter plus soft asymmetric saturation that Dirt deepens; entering re-seeds Mod). Motion: Warped (an organic random-walk warble wanders over the wow sine, decorrelated L/R; entering re-seeds Mod), Doubler (two detuned ensemble voices locked to the main time at ±0.7%). Drive: Pump (a compandor-style slow pump ~0.8 Hz modulates the feedback gain, downward-only so it is click-free; entering re-seeds Feedback), Grit (extra drive plus a wavefold on the feedback write, always-on at Dirt 0 via a mode-internal drive floor that Dirt deepens; entering re-seeds Feedback). The T1/T2/T3 tap toggles and the Time2/Time3/Lvl2/Lvl3 knobs stay live in every mode.");
  t[Key::bbdDelayTime2] = knobDesktop("Time2", "the delay time of tap 2 (the T2 header toggle gates it on/off). Same 0-2 s law as Time; the tap shares the main read's modulation and never feeds back.");
  t[Key::bbdDelayTime3] = knobDesktop("Time3", "the delay time of tap 3 (the T3 header toggle gates it on/off). Same 0-2 s law as Time; the tap shares the main read's modulation and never feeds back.");
  t[Key::bbdDelayLevel2] = knobDesktop("Lvl2", "the level of tap 2 in the wet sum (gated by the T2 header toggle). The gain glides, so toggling is click-free.");
  t[Key::bbdDelayLevel3] = knobDesktop("Lvl3", "the level of tap 3 in the wet sum (gated by the T3 header toggle). The gain glides, so toggling is click-free.");
  t[Key::bbdDelayTap2] = knobDesktop("T2", "tap 2 on/off: adds a second gated read at Time2 into the wet sum (through the same grain/sample-and-hold blend as the main read). The feedback loop stays on the main read only.");
  t[Key::bbdDelayTap3] = knobDesktop("T3", "tap 3 on/off: adds a third gated read at Time3 into the wet sum (through the same grain/sample-and-hold blend as the main read). The feedback loop stays on the main read only.");
  t[Key::bbdDelayTap1] = knobDesktop("T1", "main tap on/off: gates the MAIN read into the wet sum (default on). Toggling it off mutes only the main tap's wet contribution -- the loop keeps recirculating (Feedback still builds the tail) and T2/T3 stay audible. The gate glides, so toggling is click-free.");
  // Tape Echo (the three-head tape delay + spring reverb)
  t[Key::addEffectTapeEcho] =
      U("Add Tape Echo: insert a three-head tape delay with a spring tank in this slot. Right-click to tune speed, regeneration, tone, wow, aging, noise and the echo/spring levels.");
  t[Key::effectTapeEcho] = U("Tape Echo setting: adjust the value for this tape delay + spring reverb block.");
  t[Key::tapeEchoHead1] = knobDesktop("H1", "read head 1 (1x the base time) into the playback sum: on = this head is heard, off = muted. The first active head is the sync leading head.");
  t[Key::tapeEchoHead2] = knobDesktop("H2", "read head 2 (1.9x the base time) into the playback sum: on = this head is heard, off = muted.");
  t[Key::tapeEchoHead3] = knobDesktop("H3", "read head 3 (2.75x the base time) into the playback sum: on = this head is heard, off = muted.");
  t[Key::tapeEchoRev] = knobDesktop("REV", "the spring tank return (on/off): on = the spring is heard in the output, off = muted. The spring is always fed, only the return is gated.");
  t[Key::tapeEchoRate] = knobDesktop("Time", "the tape speed: 0 = slow (500 ms base time), 1 = fast (40 ms). In Sync mode it becomes the note detent (1/4 down to d1/32, plus the +- variants).");
  t[Key::tapeEchoIntensity] = knobDesktop("Intensity", "the regeneration into the tape loop: the repeats feed back with generation loss and saturation; the top end may self-oscillate (that is intended). 0 = no repeats.");
  t[Key::tapeEchoInput] = knobDesktop("Drive", "the tape record drive: how hard the signal is driven through the tape record section's soft clip before it is written (saturation drive + record level). 0 = clean, 1 = hard-saturated recording. The spring is unaffected; see Dwell.");
  t[Key::tapeEchoAge] = knobDesktop("Age", "the tape condition: New (0), Used (1) or Old (2). Aging darkens the generation loss, raises the noise bed, and makes the splice dropouts more frequent.");
  t[Key::tapeEchoNoise] = knobDesktop("Noise", "the machine noise bed (0..+60 dB over a quiet floor): the hum, the low rumble and the hiss of the tape transport.");
  t[Key::tapeEchoWow] = knobDesktop("Wow", "the wow & flutter depth: how much the tape speed wobbles (0.05 Hz wow + 0.7/4.3 Hz flutter), warbling the echo pitch and timing.");
  t[Key::tapeEchoBass] = knobDesktop("Bass", "the echo return's low end: 0 = full bass, 1 = the repeats lose their lows. Only the echo path is affected, not the spring.");
  t[Key::tapeEchoTreble] = knobDesktop("Treble", "the echo return's top end: 0 = dark repeats, 1 = full highs. Only the echo path is affected, not the spring.");
  t[Key::tapeEchoEchoLevel] = knobDesktop("Echo", "the echo return level: the loudness of the tape heads' combined output.");
  t[Key::tapeEchoReverbLevel] = knobDesktop("Rev", "the spring return level: the loudness of the spring tank (active in the Rev modes).");
  t[Key::tapeEchoSpring] = knobDesktop("Spring", "the spring tank character: Standard or Tape; both run the 31-83 ms spring tank (Tape adds darker, faster-decaying clamps). The spring is fed from the pre-saturation signal and stays live even when Record is off.");
  t[Key::tapeEchoSync] = knobDesktop("Sync", "tempo sync (on/off): the leading head follows the Time detent at the host tempo (held at its maximum time, never transposed); the other heads keep their 1.9x/2.75x ratios.");
  t[Key::tapeEchoEchoPan] = knobDesktop("Echo Pan", "the balance of the echo return: 0 = left, 0.5 = centre, 1 = right.");
  t[Key::tapeEchoReverbPan] = knobDesktop("Rev Pan", "the balance of the spring return: 0 = left, 0.5 = centre, 1 = right.");
  t[Key::tapeEchoDwell] = knobDesktop("Dwell", "Spring/reverb drive — feeds only the spring return, not the tape. 0 = no spring feed, 1 = the spring is driven hard.");
  t[Key::tapeEchoSpringSize] = knobDesktop("Size", "Spring tank size — delay length and character of the reverb return.");
  t[Key::tapeEchoSpringDecay] = knobDesktop("Decay", "Spring decay — how long the reverb return rings.");
  t[Key::tapeEchoSpringDark] = knobDesktop("Dark", "Spring tone — how dark the reverb return is.");
  t[Key::tapeEchoSpringDiffuse] = knobDesktop("Diffuse", "Spring diffusion — low is metallic/springy, high is smoother/mellower.");
  t[Key::tapeEchoWidth] = knobDesktop("Width", "stereo width of the echo: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain).");
  t[Key::tapeEchoDetune] = knobDesktop("Detune", "Tape speed offset for the repeats: center is true speed, left is fast/sharp, right is slow/flat; with Feedback on the detune accumulates over generations like a real machine.");
  t[Key::tapeEchoMode] = knobDesktop("Mode", "the 9-voice tape mode wave. Picking a mode re-seeds its entry set to that mode's default on a live switch (loading a saved project never re-seeds). Standard family: Standard (the original tape law, bit-identical -- three heads, tanh saturation, wear, dropouts, noise bed), Clean (cleaner, crisper, less-modulated tape: 0.35x wow depth, halved noise bed, a quarter of the dropout rate), Warm (warmed-up nostalgic tape: a gentle ~6 kHz warmth filter on the record path plus a subtle grain texture, under heavy wear). Transport: Warped (a random-walk wow drift wanders over the 3-LFO sum; entering re-seeds Wow/Age/Input), Doubler (wow phase offsets + ratio detune make the heads ensemble instead of triple-copying -- your head routing is kept; entering re-seeds Rate/Wow), Dirty (driven record path: the record stage saturates early like a pushed tape machine while the feedback law stays standard; entering re-seeds Input/Age). Character: Chrome (chrome-knee saturation on record + feedback, halved noise bed: new-tape gloss, tight transport), Spliced (4x dropout rate, deeper notches, and print-through: a faint ghost of the previous generation pre-echoes), Pump (a classic compandor-style comp cell ~0.8 Hz modulates the feedback gain; the loop breathes). The head/Rev/Sync toggles and the wear/noise/tone knobs stay live in every mode.");
  t[Key::tapeEchoPingPong] = knobDesktop("PP", "Ping-pong toggle for the echo component: on, the repeats bounce alternately hard-left / hard-right, one side per repeat period (the period tracks the longest active head), with a click-free glide between sides; the echo ignores the Echo Pan knob while PP is on -- the bounce IS the pan. The reverb return and noise bed keep their pans. On mono buffers the bounce alternates the polarity of the feedback instead (same loop gain, no level jump). Works in every mode; off is the default pan law.");
  // Studio Chorus (the 10-knob studio chorus engine)
  t[Key::addEffectStudioChorus] =
      U("Add Studio Chorus: insert a studio chorus in this slot. Right-click to tune rate, depth, offset, width, color, tone, input and output.");
  t[Key::effectStudioChorus] = U("Studio Chorus setting: adjust the value for this studio chorus block.");
  t[Key::studioChorusMode] = knobDesktop("Mode", "Studio Chorus character preset: Standard, Subtle, Deep, Vintage, Wide, Ensemble, Flutter, Rotary, Shimmer, Throaty. Selecting one sets all the parameters (Rate/Depth/Offset/Width/Color/Tone/Input/Output/Delay/HPF/Pan).");
  t[Key::studioChorusRate] = knobDesktop("Rate", "the chorus LFO rate on a 0.01-20 Hz log sweep: slow = wide detuning wobble, fast = tight vibrato shimmer.");
  t[Key::studioChorusDepth] = knobDesktop("Depth", "the modulation depth: how hard the LFO wobbles the chorus delay. 0 = fixed 8 ms delay (no wobble), 1 = maximum modulation.");
  t[Key::studioChorusOffset] = knobDesktop("Offset", "the phase rotation between the L and R chorus voices: 0..180 degrees. The wider the rotation, the more the two voices separate -- more stereo chorus spacing.");
  t[Key::studioChorusWidth] = knobDesktop("Width", "stereo width of the chorus: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain).");
  t[Key::studioChorusColor] = knobDesktop("Color", "the dark low-pass coloration on the wet chorus return: 0 = clean (18 kHz), 1 = fully dark (2.6 kHz cutoff).");
  t[Key::studioChorusTone] = knobDesktop("Tone", "the chorus input high-pass on an 80-8000 Hz log sweep: 0 = full lows (80 Hz), 1 = the most high-passed (8 kHz). Tames low-end buildup as the chorus deepens.");
  t[Key::studioChorusInput] = knobDesktop("Input", "the chorus input level: how hard the signal is driven into the chorus. 0.5 = unity.");
  t[Key::studioChorusOutput] = knobDesktop("Output", "the chorus output level: the gain on the chorus output. 0.5 = unity.");
  t[Key::studioChorusDelay] = knobDesktop("Delay", "base/pre-delay time of the chorus, 2-35 ms. Low = tight flanging, high = lush slapback doubler.");
  t[Key::studioChorusHpf] = knobDesktop("HPF", "low-cut on the modulated wet: keeps sub-bass dry and phase-locked. 0 = off, up to 500 Hz.");
  t[Key::studioChorusPan] = knobDesktop("Pan", "the balance of the chorus output: 0 = left, 0.5 = centre, 1 = right.");
  // Uni-Mod (the optical phase-modulation swirl)
  t[Key::addEffectUniMod] =
      U("Add Uni-Mod: insert an optical phase-modulation swirl in this slot. Right-click to pick one of eight modes (the classic Chorus/Vibrato laws plus six character modes), halve the lamp rate, and tune speed, intensity, swirl, drive, match, tone, feedback, spread and width.");
  t[Key::effectUniMod] = U("Uni-Mod setting: adjust the value for this opto phase modulation block.");
  t[Key::uniModMode] = knobDesktop("Mode", "The mode family menu: Chorus and Vibrato are the original optical laws; Swirl, Ensemble, Deep, Throb, Grit and Dark layer engine-internal floors and character over the Chorus base -- no knob moves when you switch.");
  t[Key::uniModSpeedDiv2] = knobDesktop("Div 2", "halves the lamp LFO rate (sub-octave): the slow, deep optical swell instead of the fast shimmer.");
  t[Key::uniModBig] = knobDesktop("Fat", "greatly strengthens the effect in every mode: the lamp drive rides much harder toward the cells' bright and dark calibration (deeper notch sweeps and throb, deeper pitch vibrato).");
  t[Key::uniModSpeed] = knobDesktop("Speed", "the lamp LFO rate on a 0.05-7.6 Hz log law (noon = about 1 Hz): slow = wide swelling sweeps, fast = tight vibrato.");
  t[Key::uniModIntensity] = knobDesktop("Intensity", "how hard the LFO drives the lamp: 0 = the phase stack stands still, 1 = the full sweeping throb. Rises with Speed like the original's Speed x Intensity coupling.");
  t[Key::uniModSwirl] = knobDesktop("Swirl", "a STATIC bias on the lamp drive (the original's trim pot): pushes the cells toward dark, slowing the sweep and deepening the phase shift.");
  t[Key::uniModDrive] = knobDesktop("Drive", "the input clipper: 0 = bit-transparent, noon = mild asymmetric soft saturation, 1 = the full fuzzy edge before the phase stack.");
  t[Key::uniModMatch] = knobDesktop("Match", "trims the internal dry leg of the Chorus base against the modulated wet (the notch-depth control): low = deep sweeping notches, 1 = the dry leg at full (static colouring dominates). Vibrato folds the dry leg away.");
  t[Key::uniModTone] = knobDesktop("Tone", "the output tone: noon = bit-transparent, left = darker (down to a 1.2 kHz low-pass), right = brighter (up to an 18 dB shelf at 2.5 kHz).");
  t[Key::uniModFeedback] = knobDesktop("Feedback", "recirculates the phase-stack output back into the stack input: 0 = off, up to a hard-capped resonance that tightens and intensifies the sweep.");
  t[Key::uniModSpread] = knobDesktop("Spread", "the L/R cell mismatch: 0 = both channels run bit-identical (mono), 1 = unmatched-cell width with a slight thermal detune between the sides.");
  t[Key::uniModWidth] = knobDesktop("Width", "M/S side gain on the output: 0 = mono, 0.5 = noon (transparent), 1 = extended stereo image.");
  // Vibrato (the dedicated pitch-vibrato block). Positioned as THE standalone
  // vibrato effect -- distinct from the Uni-Mod's internal Vibrato mode (no
  // brand names anywhere; Law 9).
  t[Key::addEffectVibrato] =
      U("Add Vibrato: insert the dedicated pitch-vibrato block in this slot. Right-click to pick one of four modes (Classic, Tape, Modern, Random) and tune rate, depth, time, spread, tone and feedback.");
  t[Key::effectVibrato] = U("Vibrato setting: adjust the value for this pitch vibrato block.");
  t[Key::vibratoMode] = knobDesktop("Mode", "The vibrato mode wave: Classic (a smooth sine wobble with a gentle high-frequency damping coloration), Tape (a triangle walker under a slow wow plus a fast flutter plus a random drift -- a warped tape-style wobble with a dark tone floor), Modern (a clean, fast, undamped sine with a quadrature spread floor), Random (a stepped sample-and-hold warble with a smoothed hold). Picking a mode NEVER moves any knob -- every mode keeps its character with your dials exactly where you put them, via always-on internal floors the knobs overlay.");
  t[Key::vibratoRate] = knobDesktop("Rate", "The LFO rate on a two-segment log law (0.1 to 1.6 to 10 Hz; noon = about 1.6 Hz): slow = wide cinematic drift, fast = tight vocal-style vibrato.");
  t[Key::vibratoDepth] = knobDesktop("Depth", "How far the modulated delay swings around the base time: 0 = static read, 1 = the full +/-1.2 ms excursion at 48 kHz. Each mode keeps an always-on depth floor so the vibrato never fully dies.");
  t[Key::vibratoTime] = knobDesktop("Time", "The base delay time of the modulated line, 2-14 ms: low = tight vocal vibrato, high = a looser, chorale-like wobble.");
  t[Key::vibratoSpread] = knobDesktop("Spread", "The left/right LFO phase offset: 0 = both sides move together (dual-mono), 1 = fully opposite (180 degrees) for a wide ping-pong drift. The Modern mode keeps a 90-degree quadrature floor.");
  t[Key::vibratoTone] = knobDesktop("Tone", "The wet low-pass, 2-20 kHz on a log law. NOTE: high = BRIGHTER (the opposite direction of the chorus block's tone knob): 0 = dark and mellow, 1 = fully open.");
  t[Key::vibratoFeedback] = knobDesktop("Feedback", "Recirculates the modulated wet back into the delay line input: 0 = off, 1 = a hard-capped resonance (loop gain below unity, so it can never run away). Adds ring and bloom to the vibrato.");
  // Phaser (the dedicated phase-shifter block; no brand names anywhere, Law 9).
  t[Key::addEffectPhaser] =
      U("Add Phaser: insert the dedicated phase-shifter block in this slot. Right-click to pick one of four modes (Classic, Deep, Modern, Drift) and tune rate, depth, feedback and tone.");
  t[Key::effectPhaser] = U("Phaser setting: adjust the value for this phase-shifter block.");
  t[Key::phaserMode] = knobDesktop("Mode", "The phaser mode wave: Classic (a smooth four-stage sweep under a gentle ceiling), Deep (a denser six-stage sweep with a deep lower floor and a darker ceiling), Modern (a fast, wide four-stage sweep with an extended bright ceiling), Drift (a six-stage sweep under a sample-and-hold random wander). Picking a mode NEVER moves any knob -- every mode keeps its character with your dials exactly where you put them, via always-on internal floors the knobs overlay.");
  t[Key::phaserRate] = knobDesktop("Rate", "The LFO rate on a two-segment log law (0.05 to 0.5 to 5.0 Hz; noon = about 0.5 Hz, scaled per mode): slow = a wide cinematic sweep, fast = a tight whooshing phase.");
  t[Key::phaserDepth] = knobDesktop("Depth", "How far each allpass stage sweeps around its centre frequency: 0 = a static notch, 1 = the full octave excursion. Each mode keeps an always-on depth floor so the phaser never fully dies.");
  t[Key::phaserFeedback] = knobDesktop("Feedback", "Recirculates the modulated wet with a BIPOLAR gain: noon = the purest notches, up = resonance (the notches deepen and ring), down = peak/inversion (the notches flip to peaks). Hard-capped at +/-90%, so it can never run away.");
  t[Key::phaserTone] = knobDesktop("Tone", "The sweep ceiling on a geometric law from 800 Hz: low = the notches stay in the low-mids, high = BRIGHTER (the sweep reaches higher). 0 = dark, 1 = fully open.");
  // Auto Wah (the dedicated envelope filter; no brand names anywhere, Law 9).
  t[Key::addEffectAutoWah] =
      U("Add Auto Wah: insert the dedicated envelope-filter block in this slot. A resonant filter whose cutoff rides the input envelope -- play dynamics become the sweep. Right-click to pick one of four modes (Vowel, Throat, Quack, Swell) and the Up/Down direction, then tune sensitivity, attack, release, frequency range and resonance.");
  t[Key::effectAutoWah] = U("Auto Wah setting: adjust the value for this envelope-filter block.");
  t[Key::autowahMode] = knobDesktop("Mode", "The auto-wah mode wave: Vowel (a pure bandpass with a resonance floor -- the classic vowel-ish cry), Throat (a pure lowpass with a capped resonance -- a darker, vocal-cord feel), Quack (a bandpass + lowpass parallel blend over a resting-cutoff floor -- a static funky cluck that lives at a fixed vowel position), Swell (a lowpass with an always-on slow-release floor -- every note blooms in automatically). Picking a mode NEVER moves any knob -- every mode keeps its character with your dials exactly where you put them, via whole-term internal floors and ceilings.");
  t[Key::autowahDirection] = knobDesktop("Direction", "Which way the envelope pushes the cutoff: Up (louder = brighter, the classic wah swell) or Down (louder = darker, the reverse suck-down). Clicking the Up/Down cycle glides the polarity -- no click, and no knob moves.");
  t[Key::autowahSensitivity] = knobDesktop("Sensitivity", "How hard the envelope drives the cutoff across the frequency range: the sweep responds at normal playing levels -- a quiet pluck still travels a good part of the range -- low = a gentle wash, high = every nuance slams the cutoff to the top or bottom of the range.");
  t[Key::autowahAttack] = knobDesktop("Attack", "How fast the envelope opens as the input gets louder, 1 to 100 ms on a log law: fast = a percussive snap to the top of the range, slow = a lazy glide up.");
  t[Key::autowahRelease] = knobDesktop("Release", "How fast the envelope closes as the input decays, 20 to 800 ms on a log law: short = a tight cluck, long = a slow return (and the Swell mode floors this at 400 ms so every note blooms).");
  t[Key::autowahMinFreq] = knobDesktop("Min Freq", "The bottom of the cutoff range, 120 to 1200 Hz on a log law: where the filter rests when the envelope is low. The Quack mode floors this at 400 Hz so its static vowel position is always audible.");
  t[Key::autowahMaxFreq] = knobDesktop("Max Freq", "The top of the cutoff range, 800 to 5000 Hz on a log law: where the filter goes when the envelope is high. Always kept at or above Min Freq (an inverted pair clamps itself at runtime).");
  t[Key::autowahResonance] = knobDesktop("Resonance", "The filter Q, 0.7 to 12 on a log law: low = a smooth filter sweep, high = a whistling, formant-y peak at the cutoff. The Vowel mode floors this at 2 (the vowel body needs the peak), the Throat mode caps it at 6 (kept vocal, never squealing).");
  // June Chorus (the dual-voice studio chorus)
  t[Key::addEffectJuneChorus] =
      U("Add June Chorus: insert a dual-voice studio chorus in this slot. Right-click to switch each voice on/off and set its LFO rate.");
  t[Key::effectJuneChorus] = U("June Chorus setting: adjust the value for this dual-voice chorus block.");
  t[Key::juneChorusMode] = knobDesktop("Mode", "the 9-mode chorus mode wave. Picking a mode NEVER moves any knob -- every mode keeps its character with your dials exactly where you put them, via always-on internal floors the knobs overlay. Standard: Standard (the original dual-voice chorus law, bit-identical). Ensemble: Ensemble (voice 2 is forced on and its LFO is phase-offset and rate-detuned off voice 1, so the pair swells instead of cancelling; the depth rides an always-on floor). Wide: Wide (the stereo side gain law is boosted and voice 2's base delay is offset a few samples for an inter-voice time spread; the Width knob still overlays). Motion: Warped (a deterministic two-rhythm pitch wander -- an irrational-ratio beat that never repeats -- decorrelated left/right; the depth rides a floor), Doubler (a static double-track: voice 2 is forced on with a small static spread against voice 1 and runs slightly quieter for the doubling imbalance -- the rate knobs stay exactly where they are), Sub (the LFO rates run at half speed under an always-on depth floor -- a slow cinematic swell). Character: Throb (an always-on 2.75 Hz amplitude pump breathes the wet level downward), Warm (the feedback write saturates at unit small-signal gain, the feedback rides an always-on floor, and a gentle ~6 kHz warmth filter blends onto the wet -- the Feedback knob overlays), Dark (both tone knobs ride an always-on dark floor so the voices stay dark whatever you put Tone at, and the feedback recirculation rides a gentle damping one-pole so every repeat darkens a touch more -- the Tone knob overlays). The M1/M2 voice toggles stay live in every mode -- except in Ensemble, where voice 2 is forced on.");
  t[Key::juneChorusC1Enable] = knobDesktop("M1", "Voice 1 on/off.");
  t[Key::juneChorusC2Enable] = knobDesktop("M2", "Voice 2 on/off.");
  t[Key::juneChorusC1Rate] = knobDesktop("M1 Rate", "LFO rate for the first chorus voice, in hertz.");
  t[Key::juneChorusC2Rate] = knobDesktop("M2 Rate", "LFO rate for the second chorus voice, in hertz.");
  t[Key::juneChorusC1Level] = knobDesktop("M1 lvl", "Level of the M1 (first) chorus voice.");
  t[Key::juneChorusC2Level] = knobDesktop("M2 lvl", "Level of the M2 (second) chorus voice.");
  t[Key::juneChorusDepth] = knobDesktop("Depth", "How deeply the LFO modulates the delay time.");
  t[Key::juneChorusC1Time] = knobDesktop("M1 Time", "Base delay time of the M1 voice in milliseconds.");
  t[Key::juneChorusC2Time] = knobDesktop("M2 Time", "Base delay time of the M2 voice in milliseconds.");
  t[Key::juneChorusC1Tone] = knobDesktop("M1 Tone", "Low-pass filtering on the M1 voice output. Higher is brighter.");
  t[Key::juneChorusC2Tone] = knobDesktop("M2 Tone", "Low-pass filtering on the M2 voice output. Higher is brighter.");
  t[Key::juneChorusFeedback] = knobDesktop("Fb", "Amount of the chorus signal fed back into the delay. 0 is off.");
  t[Key::juneChorusWidth] = knobDesktop("Width", "Wet stereo width. 0 is mono (left = right), 0.5 is the stock spread, 1 is extended. The 2-channel input is averaged (a mono input is never split); width decorrelates two anti-phase chorus voices on the wet side -- the dry is untouched.");
  // BBD Chorus (the bucket-brigade DAFX-2010 ensemble chorus)
  t[Key::addEffectBbdChorus] =
      U("Add BBD Chorus: insert a bucket-brigade chorus in this slot. It is a 3-line DAFX-2010 ensemble model of a classic BBD analog chorus -- a capacitor-shift delay line clocked by slow and fast LFOs, with line feedback, anti-aliasing, and an output filter.");
  t[Key::effectBbdChorus] = U("BBD Chorus setting: adjust the value for this bucket-brigade chorus block.");
  t[Key::bbdChorusMix] = knobDesktop("Mix", "the wet level of the chorus return: the block replaces the input with the BBD return, and this knob is a sqrt-law wet gain (0.5 = 0.707, the reference level). The dry copy is what gets blended out.");
  t[Key::bbdChorusDelay] = knobDesktop("Delay", "the BBD delay-line length: the design delay of the bucket-brigade line -- the audible delay is roughly twice this and the range scales with the Stages detent (about 23-200 ms across the line). This is the capacitor charge time: low is a tight, glassy shimmer, high is a wide, smeared ensemble wash.");
  t[Key::bbdChorusRegen] = knobDesktop("Regen", "the regeneration (feedback) of the BBD line: 0-0.2 of the line's own output re-injected (engine-capped for stability). 0 = a single pass, higher = self-sustaining resonant ringing that thickens the wash.");
  t[Key::bbdChorusStages] = knobDesktop("Stages", "the number of capacitor stages in the BBD line: 5 detents of 512/1024/2048/4096/8192 stages. More stages = more genuine BBD distortion and smear (the classic bucket-brigade character); fewer = cleaner.");
  t[Key::bbdChorusWave] = knobDesktop("Wave", "the clock-LFO waveform for both the slow and fast modulators: 5 detents of Sine/Square/Saw/Ramp/Triangle. Sine is the smooth classic chorus; the others add their own clocking character.");
  t[Key::bbdChorusSlowRate] = knobDesktop("Slow", "the rate of the slow 'chorus' clock LFO: 0.01-2 Hz. This is the wide, swelly ensemble movement the classic BBD chorus is known for.");
  t[Key::bbdChorusFastRate] = knobDesktop("Fast", "the rate of the fast 'vibrato' clock LFO: 2-10 Hz. Layered on top of the slow LFO it adds the fine wobble of a fast chorus / vibrato mode.");
  t[Key::bbdChorusDepth] = knobDesktop("Depth", "how deeply the LFOs modulate the line's clock: scales the modulation range of the delay time. 0 = static (a plain BBD delay), higher = wider pitch movement.");
  t[Key::bbdChorusDetune] = knobDesktop("Detune", "random per-line detuning of the LFOs: each line gets a small, slowly-shifting frequency offset, so the ensemble widens and de-tunes organically instead of moving in unison.");
  t[Key::bbdChorusAA] = knobDesktop("AA", "the anti-aliasing filter cutoff ahead of the BBD line: 5-22 kHz. Lower = the line chews the highs more (darker, grittier); 22 kHz = clean.");
  t[Key::bbdChorusLpfFreq] = knobDesktop("LPF", "the output low-pass filter frequency: 500 Hz-20 kHz. Rounds off the top the way the original BBD circuits did -- the single biggest dial for that warm, dark analog character.");
  t[Key::bbdChorusLpfQ] = knobDesktop("LPF Q", "the resonance of the output low-pass: 0.05-1.0. Higher Q boosts the frequencies near the cutoff for a boomy, ringing filter tone.");
  t[Key::bbdChorusWidth] = knobDesktop("Width", "the stereo width of the chorus return: an M/S side-gain on the wet. 0 is a mono fold (left = right), 0.5 is the stock width, 1 extends the side signal past unity for a wider image. The dry is untouched.");
  t[Key::bbdChorusClarity] = knobDesktop("Clarity", "the grain-cleanup filter on the chorus return: a 24 dB/oct low-pass that closes from 24 kHz (full BBD grain) down to 6 kHz (clean). The BBD's sample-and-hold hiss lives up high, so this tames the static without touching the delay or the modulation. 0 = the raw lo-fi BBD, 1 = smoothed.");
  t[Key::bbdChorusClean] = knobDesktop("Clean", "a gain-stage toggle for a cleaner BBD: it pulls the level down into the grain stage (the sample-and-hold + the cubic shaper, both level-dependent) so they produce less grit, then makes the gain back up after, so the output level is preserved. The BBD character (the delay, the modulation, the tone) stays; only the grit drops. Off = the full lo-fi BBD, On = cleaner at the same level.");
  // C-1 Chorus (the classic 512-stage BBD chorus ensemble)
  t[Key::addEffectC1Chorus] =
      U("Add C-1 Chorus: insert a classic BBD chorus ensemble in this slot. It models a 512-stage bucket-brigade chorus -- a modulated delay ensemble with analog preamp saturation, a two-family mode menu (Chorus / Vibrato, eight modes in total), and an L/R stereo-spread control.");
  t[Key::effectC1Chorus] = U("C-1 Chorus setting: adjust the value for this classic BBD chorus block.");
  t[Key::c1ChorusLevel] = knobDesktop("Gain", "the gain of the chorus return that the block blends against the dry signal (the block Mix owns the overall blend; this trims the ensemble itself). 0.5 is the reference setting.");
  t[Key::c1ChorusIntensity] = knobDesktop("Intensity", "how deeply the ensemble modulates: 0 = a barely-there shimmer, higher = the wide, swelly pitch movement the classic BBD chorus is known for.");
  t[Key::c1ChorusVibDepth] = knobDesktop("Vib Depth", "the depth of the Vibrato family's pitch modulation: 0 = no wobble, higher = a stronger pitch swing. Vibrato-family-only -- inert while a Chorus-family mode is selected.");
  t[Key::c1ChorusVibRate] = knobDesktop("Vib Rate", "the rate of the Vibrato family's pitch modulation: a continuous 0.5-8 Hz. Slow settings read as a gentle vibrato; fast settings as a fast, dedicated wobble. Vibrato-family-only -- inert while a Chorus-family mode is selected.");
  t[Key::c1ChorusStereoSpread] = knobDesktop("Spread", "the stereo placement of the chorus return: a continuous 0-100% sweep. 0 folds the ensemble to the centre (mono-safe); higher decorrelates it left/right for a wider image; 100% is the hard dry-left / wet-right render. In the Vibrato-family modes the dry is muted, so the spread is inert there.");
  // Stress-8 (the stereo compressor)
  t[Key::addEffectStress8] =
      U("Add Stress-8: insert a stereo compressor in this slot. It is a stereo compressor with a driven input stage, a soft-knee gain law with its own threshold, eight detector shapes, five dynamics laws (Feed / FET / Program / Lift / AtMod), a tunable output high-pass, a three-band post EQ and six color characters (including four oversampled saturation voices). The header carries two mode axes: COLOR (the saturation character) and DYNAMICS (the gain-computer law). The stereo detector is linked by default, so the image stays stable under compression. Run it inline or as a bus compressor; the block Mix owns the dry/wet blend.");
  t[Key::effectStress8] = U("Stress-8 setting: adjust the value for this stereo compressor block.");
  t[Key::stress8InputTrim] = knobDesktop("In", "input trim applied BEFORE the drive stage: -24 to +24 dB, with the centre face at unity (0 dB). Turn it down to feed the gain stage a quieter signal, or up to drive it harder ahead of the Gain control.");
  t[Key::stress8InputGain] = knobDesktop("Gain", "drive gain pushed into the compressor ahead of the detector: 0 to +30 dB, with the factory default at +14 dB. Higher drive hits the gain stage harder, so more of the signal lands above the threshold and gets compressed (and saturated in the shaped colors).");
  t[Key::stress8Threshold] = knobDesktop("Thr", "the level the compressor clamps above: -40 to 0 dBFS, with the default at -18 dBFS. Lower thresholds catch more of the signal (and pump harder on hot material); higher thresholds let more through untouched.");
  t[Key::stress8Attack] = knobDesktop("Atk", "how fast the compressor clamps down once the signal crosses the threshold: 0.05 to 30 ms on a log taper. Short attacks catch transients flat; long attacks let them through for a slower, more open feel.");
  t[Key::stress8Release] = knobDesktop("Rel", "how fast the gain recovers after the signal falls back below the threshold: 50 to 3500 ms on a log taper. Fast releases pump and breathe; slow releases glide back smoothly. The 10:1 ratio (and the Program dynamics law) uses a program-dependent dual-stage release for a longer, optical-style recovery.");
  t[Key::stress8OutputGain] = knobDesktop("Makeup", "makeup gain applied after compression and the post EQ: -24 to +24 dB. Noon (the centre) is unity; turn it up to recover the level the compression took away.");
  t[Key::stress8Ratio] = knobDesktop("Ratio", "how hard the compressor clamps above the threshold: 1:1 (bypassed), 2:1, 3:1, 4:1, 6:1, 10:1, 20:1, up to NUKE (100:1, effectively a brickwall limiter). Higher ratios squash peaks harder.");
  t[Key::stress8Hpf] = knobDesktop("HPF", "a high-pass on the audio path after the gain stage: Off at the bottom face, then 20 to 500 Hz. Lift it to tighten a muddy bottom or to keep rumble out of the saturation voices; the change is smoothed, so sweeps and on/off moves stay click-free.");
  t[Key::stress8DetectorMode] = knobDesktop("Detector", "what the level detector listens to, in eight detents: the sidechain filters Clean (full band) / SC HPF 100Hz (heavy lows trigger less) / Band Emph 6kHz (presence-weighted) / Both, plus the detector topologies SC LPF (a 250 Hz low-pass: bass-heavy triggers, bright material passes), RMS (the envelope follows the level's energy, not its peaks — smoother metering), M/S (detection on the mid/side matrix with a gain per side, so a side transient does not duck the mid), and Feedback (the detector taps the post-gain output — an auto-leveling law that settles gentler than the feedforward path).");
  t[Key::stress8EqLowGain] = knobDesktop("Low EQ", "the post-EQ low shelf: -12 to +12 dB around the centre (flat) face, shelving at the Lo Freq control. Applied after the audio character, before Makeup; a fully flat EQ is true-bypassed (the filters do not run).");
  t[Key::stress8EqLowFreq] = knobDesktop("Lo Freq", "the low shelf's corner: 30 to 400 Hz on a log taper (the default sits near 100 Hz). Below the corner the shelf gain applies in full; above it the signal passes untouched.");
  t[Key::stress8EqMidGain] = knobDesktop("Med EQ", "the post-EQ mid peak: -12 to +12 dB around the centre (flat) face, centred on the Mid Freq control with the Mid Q width. Applied after the audio character, before Makeup; a fully flat EQ is true-bypassed.");
  t[Key::stress8EqMidFreq] = knobDesktop("Mid Freq", "the mid peak's centre: 200 Hz to 5 kHz on a log taper (the default is 1 kHz). Pair it with Mid Q to place the boost/cut -- wide for a gentle tonal shift, narrow for a surgical one.");
  t[Key::stress8EqMidQ] = knobDesktop("Mid Q", "the mid peak's width: Q 0.5 to 4 (the default ~1.0). Low Q is a broad, musical swell; high Q is a tight, surgical band.");
  t[Key::stress8EqHighGain] = knobDesktop("Hi EQ", "the post-EQ high shelf: -12 to +12 dB around the centre (flat) face, shelving at the Hi Freq control. Applied after the audio character, before Makeup; a fully flat EQ is true-bypassed.");
  t[Key::stress8EqHighFreq] = knobDesktop("Hi Freq", "the high shelf's corner: 2 to 16 kHz on a log taper (the default sits near 8 kHz). Above the corner the shelf gain applies in full; below it the signal passes untouched.");
  // Amp Spring (the stereo spring reverb)
  t[Key::addEffectAmpSpring] =
      U("Add Vintage Spring: insert a stereo spring reverb in this slot. It drives a preamp stage into a spring-tank reverb: eight tank characters (Zing / Drone / Clank / Bark / Glint / Tick / Tink / Surf) on the TANK axis, five preamp voices (Clean / Tube / FET / Germ / HiFi) on the PREAMP axis, three mix modes on the MIX axis (Pre = the preamp distortion only, Verb = the spring-tank reverb, Duck = the tank ducked by the dry signal), plus pre-delay, tension, decay, intensity, width, ducking, midrange, presence, volume, a user drift/warble modulator (ModRate / ModDepth, off at the factory) and a high/low-pass pair. Run it inline or on a send; the block Mix owns the dry/wet blend.");
  t[Key::effectAmpSpring] = U("Vintage Spring setting: adjust the value for this stereo spring reverb block.");
  t[Key::ampSpringDrive] = knobDesktop("Dwell", "the wet input level of this spring reverb: -24 to +24 dB, with the centre face at the clean 0 dB reference. Boost pushes the preamp into the spring tank for more level, grit and spring drive; cut attenuates the REVERB only -- the dry signal passes the block Mix untouched.");
  t[Key::ampSpringHpf] = knobDesktop("HPF", "a high-pass ahead of the spring tank: Off at the bottom face, then 20 to 800 Hz on a log taper. Lift it to keep low-end mud (and the Dwell gain's rumble) out of the tank; the spring tail stays clear of the bass.");
  t[Key::ampSpringLpf] = knobDesktop("LPF", "a low-pass ahead of the spring tank: Off at the top face, then down to 300 Hz. Close it to darken the excitation -- a duller, more distant spring -- or open it for a bright, fizzy excitation.");
  t[Key::ampSpringPreampType] = knobDesktop("Preamp", "the preamp stage feeding the tank, in five voices: Clean (the default voice: light, warm saturation that stays out of the way until driven hot), Tube (soft, compressing overdrive with even-order grit: the warm legacy voice), FET (tight, sharp asymmetric edges with a compressed, hard-ish bite and a tighter low end), Germ (tighter and more aggressive than Tube, with a quicker attack: the other legacy voice) and HiFi (the transparent voice: near-linear gain staging with the least coloration of the five). It colours everything the tank receives.");
  t[Key::ampSpringPredelay] = knobDesktop("Pre", "the delay before the spring tank engages: 0 to 40 ms. A short pre-delay keeps the reverb glued to the source; longer settings let the dry signal speak first, so the spring bloom lands behind it.");
  t[Key::ampSpringTension] = knobDesktop("Tension", "the spring tension: 0 to 10. Higher tension tightens the spring -- a faster, more metallic, less wobbly decay; lower tension loosens it for a darker, sloshier, more seasick tail.");
  t[Key::ampSpringDecay] = knobDesktop("Decay", "how long the spring tank rings: 0 to 10. Short settings give a tight, live-room shimmer; long settings let the spring bloom into a wash that never quite settles.");
  t[Key::ampSpringExcitation] = knobDesktop("Intensity", "how hard the input strikes the spring: 0 to 10. More intensity throws more energy (and more of the drive's grit and the spring's chatter) into the tail; less keeps the reverb subtle behind the dry signal.");
  t[Key::ampSpringWidth] = knobDesktop("Width", "the stereo spread of the spring tail: 0 to 10. The two tank channels run slightly detuned; higher width widens the decorrelation for a bigger, more diffuse image, 0 folds the tail to the centre.");
  t[Key::ampSpringDucking] = knobDesktop("Duck", "how hard the dry signal ducks the spring tail when the Duck mix mode is selected: 0 to 100%. The wet stays audible in the gaps between notes and drops under sustained playing, so the reverb never masks the lead. Inert in the Pre and Verb mix modes.");
  t[Key::ampSpringMid] = knobDesktop("Mid", "the midrange of the spring tail: -12 to +12 dB around an 800 Hz bell. Pull it down to scoop the tail out of the mix, lift it to push the spring's body forward; the centre face is flat, so the factory sound is untouched.");
  t[Key::ampSpringPresence] = knobDesktop("Pres", "a presence lift on the reverb return: 0 to 6 dB. Lifts the upper midrange of the spring tail so it cuts through a mix; 0 dB leaves the tank's natural (darker) voicing.");
  t[Key::ampSpringVolume] = knobDesktop("Vol", "the reverb output level: -12 to +12 dB, with the centre face at unity. Trim the spring tail against the dry signal independently of the block Mix.");
  t[Key::ampSpringModRate] = knobDesktop("ModRate", "the spring drift rate: a slow 0 to 8 Hz wander of the tank's read time -- the tape-spring 'warble' that makes a long tail breathe. The dial is skewed fine at the slow end (0.5 = 2 Hz); Off freezes the drift. On top of the spring's fixed flutter, never a tremolo.");
  t[Key::ampSpringModDepth] = knobDesktop("ModDepth", "how far the drift wanders: 0 to 2 ms of read-time travel. Deeper settings give a seasick, detuning wobble; the spring stays stable at every depth. 0 removes the modulator entirely (the factory sound).");

  // EP Tape (the stereo tape echo): dedicated copy -- the generic
  // effect*/delay* keys read as the digital delay / the BBD and misdescribe
  // the tape topology, the record/erase transport and the sound-on-sound
  // loop. ASCII-only copy (the house UTF-8 law still decodes through
  // CharPointer_UTF8 at the blurb tables; this file's U() covers it).
  t[Key::addEffectEpTape] =
      U("Add EP Tape: insert a stereo tape echo in this slot. A record stage drives a tape delay line (10 to 1500 ms) with 0 to 100 % feedback, an echo tone bank, varispeed, a noise/hum bed, ducking and tape age. Two modes (Echo / Preamp) and two preamp characters (Early / Late) on the mode axes. Run it inline or on a send; the block Mix owns the dry/wet blend.");
  t[Key::effectEpTape] = U("EP Tape setting: adjust the value for this stereo tape echo block.");
  t[Key::epTapeInGain] = knobDesktop("In", "the input trim into the record stage: -48 to +48 dB, centre face at 0 dB. Boost drives the tape harder (more saturation); cut feeds it cleaner.");
  t[Key::epTapeDelay] = knobDesktop("Time", "the echo delay: 10 to 1500 ms. Short settings slap against the source; mid settings give the classic tape-echo space; long settings space the repeats far apart. The tape-head window on the tile tracks it.");
  t[Key::epTapeSustain] = knobDesktop("Feedback", "how many repeats the tape keeps: 0 to 100 %. Higher feedback feeds more of the returned echo back to the record side; near 50 % the loop self-oscillates into an echo wall. The factory 30 % gives gentle repeats. Not operative in SoundOnSound mode (the loop runs at its own ring gain).");
  t[Key::epTapeRecord] = knobDesktop("Rec", "the record level written to the tape: 0 to 100 %, 100 % = unity record gain. Lower settings darken the repeats with every pass; the factory -3 dB point balances level against saturation.");
  t[Key::epTapeVolume] = knobDesktop("Vol", "the echo return volume: 0 to 100 %. Trim the repeats against the dry signal independently of the block Mix.");
  t[Key::epTapeBass] = knobDesktop("Bass", "the echo tone's low shelf: -15 to +15 dB, centre face at 0 dB. Lift for a warm, dub-like repeat; cut for a thin, vintage one.");
  t[Key::epTapeMid] = knobDesktop("Mid", "the echo tone's midrange bell: -12 to +12 dB, centre face at 0 dB = flat. Lift for a vocal, honking repeat; cut for a smooth, vintage blend. The centre never colours the tone.");
  t[Key::epTapeWow] = knobDesktop("Wow", "the depth of the tape's slow speed wobble: 0 to 100 %. Scales the transport's wow law -- 100 % is the full machine character, 0 % a steady transport. Worn tape (low Age) wobbles more.");
  t[Key::epTapeFlutter] = knobDesktop("Flutter", "fast tape flutter on the echo read: 0 to 100 %. Adds an irregular pitch shimmer to the repeats -- 0 % is a pure steady read, the factory 25 % a subtle shimmer.");
  t[Key::epTapeTreble] = knobDesktop("Treb", "the echo tone's high shelf: -15 to +15 dB, centre face at 0 dB. Lift for bright, gritty repeats; cut for dark, fading tails.");
  t[Key::epTapeVarispeed] = knobDesktop("Speed", "the tape speed: 3 to 15 IPS, the factory reference at 6.2. Away from the reference the read length stretches or shrinks -- slow settings drag the repeats dark and detuned, fast settings make them thin and bright.");
  t[Key::epTapeNoise] = knobDesktop("Noise", "the tape noise and hum bed: 0 to 100 %. Adds hiss and a 60 Hz hum floor under the echoes -- the price of a well-used machine.");
  t[Key::epTapeDucking] = knobDesktop("Duck", "how hard the dry input pulls the wet down: 0 to 100 %. The repeats duck under hot playing and bloom in the gaps, so the echo never masks the lead.");
  t[Key::epTapeAge] = knobDesktop("Age", "the tape's condition: 0 to 100 %, 100 % = freshly aligned (clean, tight, no jitter). Worn settings darken the repeats and add wobble.");
  t[Key::epTapeOutGain] = knobDesktop("Out Trim", "the engine's output trim: -48 to +48 dB, centre face at 0 dB. Trims the whole tape stage; the strip's generic Out is the block-level trim.");
  t[Key::epTapeMix] = knobDesktop("Int Mix", "the engine's internal wet/dry balance: 0 to 100 %. Blends the tape stage's dry path against its wet repeats before the block Mix -- separate machinery; the two never replace each other.");
  t[Key::epTapeMode] = U("EP Tape mode: Echo = the classic single-echo tape delay with feedback; Preamp = the delay out of the circuit (preamp + tape colour only). Legacy projects may still hold the hidden SoundOnSound looping-recorder topology; it keeps loading and rendering.");
  t[Key::epTapePreampType] = U("EP Tape preamp character: Early = the brighter front end (pre-emphasis into an asymmetric soft clip); Late = the darker, softer stage (gentler symmetric saturation, warmer low-mid bend).");
  t[Key::epTapeErase] = U("Erase: zero the tape rings and the sound-on-sound loop -- the repeats vanish and a fresh clean pass starts. Momentary: nothing is stored.");
  t[Key::epTapeHead1] = knobDesktop("H1", "playback head 1 (1x the Time): on = the base echo is heard, off = muted. With every head off the echo return is silent (the tape keeps running).");
  t[Key::epTapeHead2] = knobDesktop("H2", "playback head 2 (1.9x the Time) summed with head 1: an ensemble copy spaced well behind the base echo. Pure routing -- no extra level trim, and the heads share the tape's wobble at offset phases so they ensemble instead of copying each other.");
  t[Key::epTapeHead3] = knobDesktop("H3", "playback head 3 (2.75x the Time) summed with the other heads: the far ensemble layer. Heads are routing only -- each adds its read to the one playback path, unchanged tone and feedback.");
  // Rack Delay (the 80s studio rack delay)
  t[Key::addEffectRackDelay] =
      U("Add Rack Delay: insert an 80s studio rack delay in this slot. It is a 100% wet single echo with a continuous 20-400 ms time and no feedback -- run it as a send or parallel, not inline.");
  t[Key::effectRackDelay] = U("Rack Delay setting: adjust the value for this 80s studio rack delay block.");
  t[Key::rackDelayTime] = knobDesktop("Time 1", "the delay time: a continuous 10-1500 ms range (higher = longer echo). The echo is 100% wet with no dry path, built on a 24 kHz (or 48 kHz in 48k mode) / dithered line with a high-pass, a low-pass, and a 1% L<->R crosstalk bleed for that analog rack character.");
  t[Key::rackDelayFeedback] = knobDesktop("Feedback", "the repeats fed back through the 24 kHz / bit-quantized line: 0 = a single repeat (the original single-shot echo), higher = longer decaying tails that pick up the same high-pass, low-pass, and bit-crush as the first repeat. Capped just below full to stay stable.");
  t[Key::rackDelayDrive] = knobDesktop("Drive", "+0 to +12 dB of gain pushed into the line before the anti-alias stage: 0 = clean, higher pushes the 2x compander and the bit quantization harder for grit. The hotter the input, the more the quantizer chews.");
  t[Key::rackDelayHigh] = knobDesktop("HP", "the hardware high-pass on the rack line: 20-200 Hz. Low (20 Hz) keeps the low end thump in the repeats; high (200 Hz) tins them for a tighter, more distant echo.");
  t[Key::rackDelayDark] = knobDesktop("Dark", "the hardware low-pass on the rack line: 2-12 kHz. High (12 kHz) keeps the repeats bright and crisp; low (2 kHz) rounds and darkens them the way an old transformer does.");
  t[Key::rackDelayBits] = knobDesktop("Bits", "the A/D bit depth of the line: 8, 12, 16, or 24 bit (with TPDF dither). 24 = transparent (the engine is float32), 16 = cleanest, 12 = the authentic rack-style floor, 8 = the heaviest, most crushed character.");
  t[Key::rackDelayWidth] = knobDesktop("Width", "stereo width of the delay: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain).");
  t[Key::rackDelayTime2] = knobDesktop("Time 2", "Second tap delay time.");
  t[Key::rackDelayLevel1] = knobDesktop("Level 1", "First tap level.");
  t[Key::rackDelayLevel2] = knobDesktop("Level 2", "Second tap level. 0 mutes the tap.");
  t[Key::rackDelayTap1] = knobDesktop("T1", "Enables or disables tap 1.");
  t[Key::rackDelayTap2] = knobDesktop("T2", "Enables or disables tap 2.");
  t[Key::rackDelayTime3] = knobDesktop("Time 3", "Third tap delay time.");
  t[Key::rackDelayLevel3] = knobDesktop("Level 3", "Third tap level. 0 mutes the tap.");
  t[Key::rackDelayTap3] = knobDesktop("T3", "Enables or disables tap 3.");
  t[Key::rackDelayTime2x] = knobDesktop("2x", "Doubles the delay time (10-1500 ms becomes 20-3000 ms). The time knob keeps showing the base time.");
  t[Key::rackDelayRate48] = knobDesktop("24k", "Runs the internal line at 24 kHz (the 80s vintage rate) when ON; 48 kHz (transparent) when OFF. ON = vintage, OFF = hi-fi.");
  t[Key::rackDelayModRate] = knobDesktop("Mod Rate", "LFO wobble speed of the tap delay time (0.01-1.0 Hz).");
  t[Key::rackDelayModDepth] = knobDesktop("Mod Depth", "LFO wobble depth (0-100%, up to +/-10% of the tap time). 0 = off.");
  t[Key::rackDelayVint] = knobDesktop("Vint", "a one-shot fidelity latch: ON = 24 kHz / 12-bit / 80 Hz high-pass (the vintage rack floor, the boot default); OFF = 48 kHz / 24-bit / 20 Hz high-pass (transparent hi-fi) -- clicking Vint OFF runs the hi-fi set. After the latch the knobs stay free -- turn one and it moves independently. The dither Noise knob is not part of either mode: it is solely a user control.");
  t[Key::rackDelayNoise] = knobDesktop("Noise", "dither floor: 0% = OFF -- the dither generates nothing at all; 100% = the full 12-bit TPDF floor; in between blends toward the shaped, out-of-band dither.");
  t[Key::rackDelayMode] = knobDesktop("Mode", "the 9-voice mode wave. Picking a mode re-seeds the fidelity set to that mode's default on a live switch: Standard, Tape, BBD and Grit enter on the vintage floor (24k / 12-bit / 80 Hz); Smooth, Drift, Doubler, FET and Opto enter on the hi-fi set (48k / 24-bit / 20 Hz) -- the Vint latch stays manual after that, and loading a saved project never re-seeds. Normal: Standard (the original law, bit-identical) and Smooth (cubic-interpolated silky repeats). Modulated: Drift (organic random-walk motion + inter-tap detune fan, wide crosstalk, warm feedback), Tape (chrome-knee feedback saturation + deep 3-LFO wow/flutter transport + hiss bed on the Noise knob), BBD (sample-and-hold grain + clock feedthrough + NE570-style pump in the feedback -- the pump is floored and makeup-tracked so the repeats stay audible), Doubler (always-on two-voice ensemble locked to T1 -- it keeps moving at Mod Depth 0). Comp: FET (fast, punchy JFET compressor inside the feedback loop), Opto (slow optical breathing in the loop), Grit (sample-and-hold ZOH + extra drive + wavefold grit chain: asymmetric pre-emphasis + two-stage clipper + foldback + glue compressor -- coarse 7-bit feedback grid, 10-bit cap; gritty, aliases by design, stays bounded). PP works in every mode.");
  t[Key::rackDelayPingPong] = knobDesktop("PP", "ping-pong: the repeats bounce alternately hard left / hard right, one bounce per delay period, through an equal-power glide (no level pump at the bounce, click-free). The bounce routes the summed repeats, so it works in every mode and any input content; while PP is on it REPLACES the static crosstalk law. On a mono lane PP instead runs the classic mono ping-pong law: every other repeat flips polarity through the feedback.");
  t[Key::studioDelayDucking] = knobDesktop("Ducking", "side-chain ducking on the repeats -- live in EVERY mode: when the dry note hits, the echo tail dips out of the way and swells back. 0 = off (the repeats pass untouched), 1 = full dip. In Trance Gate the knob instead sets the DEPTH of the rhythmic gate -- how hard the side-chain slams the 8-step chop shut.");
  t[Key::addEffectOverdrive] = knobDesktop("Overdrive", "the 9-pedal overdrive / fuzz / boost multimeter: pick a pedal (Screamer 808, Screamer 9, Nashville Drive, Overseer BD, Overseer DS, Rodent, Mixer Distortion, Big Fuzz, Germanium Boost) and drive it with the three knobs.");
  t[Key::effectOverdrive] = knobDesktop("Overdrive", "a 9-pedal drive multimeter. The mode combo picks the pedal; Drive/Tone/Level shape its overdrive, its tone, and its output level.");
  t[Key::overdriveDrive] = knobDesktop("Drive", "how hard the pedal overdrives: 0 = clean (no drive), 1 = deep into the master clip (heavy). The amount follows the pedal's own drive curve, so the same knob position hits differently on a fuzz than on a transparent drive.");
  t[Key::overdriveTone] = knobDesktop("Tone", "the pedal's tone: 0 = bright/airy, 1 = dark/warm. Each pedal colours it its own way -- the Rodent is a resonant filter, the fuzzes a soft-clip then LP. Mixer Distortion has no tone control and ignores this knob.");
  t[Key::overdriveLevel] = knobDesktop("Level", "the pedal's output level: 0 = silent, 0.5 = unity, 1 = +6 dB. Germanium Boost's gain rides on this knob alone.");
  // Imperator (the single-channel dual-stage overdrive)
  t[Key::addEffectImperator] =
      U("Add Imperator: insert one overdrive channel in this slot. Right-click to tune drive, tone, presence and volume; the Clip (Open|Soft|Hard) and Supply (9V|12V|18V) cycle strips ride the tile's header. Chain two of them for a dual-channel stack.");
  t[Key::effectImperator] = U("Imperator setting: adjust the value for this single-channel overdrive block.");
  t[Key::imperatorDrive] = knobDesktop("Drive", "how hard the first gain stage is driven: 0 = clean, 1 = deep into the asymmetric soft-rail saturation (with extra makeup gain past the middle). More drive = more compression and more harmonics.");
  t[Key::imperatorTone] = knobDesktop("Tone", "the passive tone network: 0 = dark (heavy treble cut), 1 = full treble. It works as a cut, so brighter settings only come down from the top.");
  t[Key::imperatorPresence] = knobDesktop("Presence", "a treble hi-cut release after the tone stack: 0 (CCW, the default) = the dark stock voicing with the cut cap fully in circuit, 1 = the cut isolated for maximum air. It only removes cut -- it never boosts.");
  t[Key::imperatorVolume] = knobDesktop("Volume", "the output level, on an audio taper: 0 = silent, 5 = around -18 dB (a typical make-up position), 10 = full stored gain. Use it to set the block's output against the rest of the chain.");
  t[Key::imperatorClipMode] = knobDesktop("Clip", "the second stage's feedback clipper: click the strip to cycle Open (the clipper is off and only the output rails limit, a transparent boost), Soft (soft diode-style knee, the default) or Hard (hard shunt clip, tighter and more aggressive).");
  t[Key::imperatorSupply] = knobDesktop("Supply", "the supply voltage for the rail saturation: 9V, 12V or 18V on the strip. Higher voltage = more headroom before the output stage saturates, so the same drive stays cleaner and louder.");
  // Timotheos (the transparent overdrive with the coupled bass/gain network)
  t[Key::addEffectTimotheos] =
      U("Add Timotheos: insert one transparent overdrive in this slot. Right-click to tune drive, bass, tone and level; the Clip (Open|Soft|Hard) and Supply (9V|12V|18V) cycle strips ride the tile's header. Drive and bass share one gain network, so they interact the way a real coupled circuit does.");
  t[Key::effectTimotheos] = U("Timotheos setting: adjust the value for this transparent overdrive block.");
  t[Key::timotheosDrive] = knobDesktop("Drive", "how hard the gain stage is driven: 0 = clean, 1 = deep into the diode clipper. Because the bass control shares the same gain network, the same drive setting gains differently at different bass positions.");
  t[Key::timotheosBass] = knobDesktop("Bass", "a bass CUT control: 0 = full band, 1 = maximum low/mid cut. It is not a boost -- turning it up trims the lows and, through the shared gain network, also trims overall gain.");
  t[Key::timotheosTone] = knobDesktop("Tone", "a treble CUT control: 0 = full treble, 1 = dark. Like the bass knob it only ever takes away, so the brightest setting is the fully-CCW one.");
  t[Key::timotheosLevel] = knobDesktop("Level", "the output level on an audio taper: around 1 o'clock sits at unity, clockwise boosts, counter-clockwise trims. Use it to set the block's output against the rest of the chain.");
  t[Key::timotheosClip] = knobDesktop("Clip", "the diode clipper character: click the strip to cycle Open (higher threshold, the default), Soft (gentle, near-symmetric knee) or Hard (mismatched pair, asymmetric clipping with even-harmonic bite).");
  t[Key::timotheosSupply] = knobDesktop("Supply", "the supply voltage for the output rails: 9V, 12V or 18V on the strip. Higher voltage = more headroom before the output stage clips, so the same drive stays cleaner and louder.");
  // Echo Boost (the single-JFET clean boost)
  t[Key::addEffectEchoBoost] =
      U("Add Echo Boost: insert one high-headroom clean boost in this slot. Right-click to tune the volume and the input/output trims; the Tone (Dark|Mid|Brt) and Style (Vint|Mod|Hifi) cycle strips and the trim Link toggle ride the tile's header. Pairs well ahead of a tape-echo block: this is what you feed into the record path.");
  t[Key::effectEchoBoost] = U("Echo Boost setting: adjust the value for this clean boost block.");
  t[Key::echoBoostVolume] = knobDesktop("Volume", "the output level on a bridged vintage wiring: silence at full CCW, peak around 2 o'clock, then a few dB of fallback toward CW -- deliberately non-monotonic, just like the original. Set it by ear, not by the dial.");
  t[Key::echoBoostMode] = knobDesktop("Tone", "the 3-pos source-degeneration switch: click the strip to cycle Dark > Mid > Brt. Dark leaves the stage unbypassed -- flat and low-gain with no lift; Mid starts the HF lift later; Bright starts it early (same HF plateau, different onset).");
  t[Key::echoBoostInputTrim] = knobDesktop("In Trim", "the input trim: -12..+12 dB around unity. Push it to taste the single-device transfer curve -- more level means more of its gentle sub-square-law character.");
  t[Key::echoBoostOutputTrim] = knobDesktop("Out Trim", "the output trim: -12..+12 dB around unity. When the trim link is on, this knob mirrors the input trim instead (one at -x while the other goes +x).");
  t[Key::echoBoostTrimLink] = knobDesktop("Link", "the trim link: Off lets the two trims move independently; Link mirrors the output trim around the input trim, so the pair always sums to unity.");
  t[Key::echoBoostOutputLoad] = knobDesktop("Style", "the output-load Style: click the strip to cycle Vint > Mod > Hifi. Vint is the pedal's own 68k loading, Mod a light 1M downstream tap, Hifi no load (open). It moves the end-to-end level by several dB, so match it to what follows the block.");
  t[Key::addEffectRetroReverb] = knobDesktop("Retro Reverb", "a 28-program modelled retro reverb: 6 vintage programs (Small Hall B, Vocal Plate, Large Hall B, Acoustic Chamber, Percussion Plate A, Small Hall A) plus 22 extended character programs (Concert Hall, Dark Chamber, CD Plate A/B, Chorus & Echo, Multiband Delay, ...). Pick a program and shape it with the two rows of controls.");
  t[Key::effectRetroReverb] = knobDesktop("Retro Reverb", "a 28-program modelled retro reverb (6 vintage core + 22 extended). The mode combo (header-left, like the other effects) picks the program; the two rows of knobs shape the decay, tone bands, and modulation.");
  t[Key::retroReverbMode] = knobDesktop("Mode", "the reverb program: 6 vintage core programs (Small Hall B, Vocal Plate, Large Hall B, Acoustic Chamber, Percussion Plate A, Small Hall A) plus 22 extended characters (Concert Hall, Bright/Dark Hall, Plate, Rich Chamber, Inverse Room, CD Plate A/B, Chorus & Echo, Resonant Chords, Multiband Delay, Rich Split, ...). Each program carries its own network and control response.");
  t[Key::addEffectRackReverb] = knobDesktop("Rack Reverb", "an 80s studio-rack reverb: 15 algorithmic modes (Room/Plate/Chamber/Hall/Cathedral/Ambient/Spring/Modal Plate/Warm Plate/Rich Chamber/Concert Hall/Lush Plate/140 Plate/Cathedral Space/Deep Ambience/B15 Spring) as presets, built on a 24 kHz internal-rate engine with 12-bit quantisation, TPDF dither, and a dedicated early-reflection stage. Pick a mode with the mode selector; the Mix knob sets the wet level.");
  t[Key::effectRackReverb] = knobDesktop("Rack Reverb", "an 80s studio-rack reverb (15 algorithmic modes). The mode selector (header-left, like the other effects) picks the mode; the engine runs at a 24 kHz internal rate with 12-bit quantisation and an early-reflection stage for that grainy rack character.");
  t[Key::rackReverbMode] = knobDesktop("Mode", "the reverb mode (preset loader): Room -- small dry room, 4 combs, discrete early reflections (image taps), tight tail; Plate -- dense metallic plate, 12 short flat-damped combs, heavy diffusion, no early gap; Chamber -- medium stone room, 10 comb lines, 2 allpass lines, the classic '80s base algorithm; Hall -- concert hall, 10 comb lines, lush wide tail (modulated tank pending); Cathedral -- huge stone space, 10 combs + 64-line FDN diffusion, smooth massive tail; Ambient -- non-linear space wash, 12 combs, modulated taps + detuning shimmer tail; Modal Plate -- a pure figure-eight tank body, thin '80s plate; Lush Plate -- the lush figure-eight tank null-tuned to a real 140 plate; 140 Plate -- the classic 140-plate hybrid: a 12-comb metallic body + figure-eight tank colour, 3k comb PEQ + 6k sparkle shelf, long metallic tail; Cathedral Space -- vast long stone space, 10 combs + 64-line FDN, long diffuse tail; Deep Ambience -- a short dark ambient wash, 12 combs + detuning shimmer, low-mid filled; B15 Spring -- a measured real spring-coil IR, long metallic boing tail, low-mid filled; Small Room -- a short tight dressing room, image-tap early field + 10 combs. Picking a mode LOADS its decay, damping, pre-delay, diffusion, early/late levels, and size into the knobs below -- the knobs then adjust the loaded values, so a mode is a starting point, not a lock.");
  t[Key::rackReverbDecay] = knobDesktop("Decay", "the comb feedback, read as 0-100%: the knob shows its 0-100% setting and maps that to a comb feedback of 0.25-0.95 (0% = 0.25 short slap tail, 100% = 0.95, capped below full feedback for stability). Higher = a longer, denser tail (100% runs toward the cathedral territory and needs the headroom to decay); the preset loads its own value, this adjusts it.");
  t[Key::rackReverbDamp] = knobDesktop("Damp", "the high-frequency damping of the comb feedback: 5-10 kHz. Low (5 kHz) darkens the tail the way an old transformer does; high (10 kHz) keeps the shimmer bright and present.");
  t[Key::rackReverbPre] = knobDesktop("Pre", "the pre-delay: the dry gap before the reverb body starts, 0-80 ms. 0 = the room swallows the note immediately; higher = you hear the source, then the space opens.");
  t[Key::rackReverbDiffuse] = knobDesktop("Diffuse", "the allpass diffusion density: 0.50-0.90. Low = a focused, metallic body (you can pick out the combs); high = a smooth, smeared wash with no visible structure.");
  t[Key::rackReverbEarly] = knobDesktop("Early", "the early-reflection stage level: the discrete slaps and bounces that arrive before the tail. 0 = a pure diffuse wash, 1 = a busy, present room.");
  t[Key::rackReverbLate] = knobDesktop("Late", "the late (diffused) tail level, relative to the early stage. Higher = a fatter, longer body; lower = the reverb reads as an echo field that dries out fast.");
  t[Key::rackReverbSize] = knobDesktop("Size", "the comb base delay: 5-40 ms, and it scales the comb count 4-12 with it. Small (5 ms) = a tight, bright room; large (40 ms) = a big, slow space. The preset loads its own value; this resizes it.");
  t[Key::rackReverbBits] = knobDesktop("Bits", "the A/D bit depth of the line: 8, 12, 16, or 24 bit (with TPDF dither). 24 = transparent, 12 = the authentic rack floor, 8 = the heaviest crush.");
  t[Key::rackReverbNoise] = knobDesktop("Noise", "dither floor: 0% = OFF -- the dither generates nothing at all; 100% = the full 12-bit TPDF floor; in between blends toward the shaped, out-of-band dither. The rack character lives in that floor -- 100% is the honest machine, 0% is the same engine with the floor switched off.");
  t[Key::rackReverbDark] = knobDesktop("Dark", "the output low-pass: 6-12 kHz. High (12 kHz) keeps the tail bright and crisp; low (6 kHz) rounds and darkens it the way an old transformer does.");
  t[Key::rackReverbHp] = knobDesktop("HP", "the output high-pass: 20-500 Hz. Low (20 Hz) keeps the low-end bloom in the tail; high (500 Hz) tins it for a smaller, more distant room.");
  t[Key::rackReverbDrive] = knobDesktop("Drive", "+0 to +12 dB of gain pushed into the line before the anti-alias stage: 0 = clean, higher pushes the bit quantization harder for grit. The hotter the input, the more the quantizer chews.");
  t[Key::rackReverbWidth] = knobDesktop("Width", "stereo width of the reverb: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain). The M/S fold narrows/widens the wet exactly like the convolution reverb's Width.");
  t[Key::rackReverbRate48] = knobDesktop("24k", "Runs the internal line at 24 kHz (the 80s vintage rate) when ON; 48 kHz (transparent) when OFF. ON = vintage, OFF = hi-fi.");
  t[Key::rackReverbModRate] = knobDesktop("Mod Rate", "LFO wobble speed of the comb delays (0.01-1.0 Hz).");
  t[Key::rackReverbModDepth] = knobDesktop("Mod Depth", "LFO wobble depth (0-100%, up to +/-10% of the comb delay). 0 = off.");
  t[Key::rackReverbVint] = knobDesktop("Vint", "a one-shot fidelity latch: it re-seeds the engine's character in one tap. On = 24 kHz / 12-bit / 80 Hz high-pass (the vintage rack floor); off = 48 kHz / 24-bit / clean dither / 20 Hz high-pass (transparent). After the latch the knobs stay free -- turn one and it moves independently.");
  t[Key::retroReverbDecay] = knobDesktop("Decay", "the reverb tail length: 0 = very short (small), 1 = long (cathedral). The program sets the base; this scales it.");
  t[Key::retroReverbPre] = knobDesktop("Pre", "the pre-delay: the dry gap before the reverb starts, in the program's own pre-delay range. 0 = the program's minimum gap, 1 = its widest.");
  t[Key::retroReverbDiffusion] = knobDesktop("Diffuse", "the diffusion density: how spread out the reverb field is. 0 = focused, 1 = fully diffused.");
  t[Key::retroReverbCrossover] = knobDesktop("XOver", "the low-end control. Base programs: the bass/mid/treble crossover point, where the three tone bands split. Extended characters: a 20-100 Hz high-pass that trims low-end rumble (0.5 and up = neutral).");
  t[Key::retroReverbTreble] = knobDesktop("Treble", "the high end of the reverb tone. Base programs: the high-band level, 0 = none, 1 = full. Extended characters: a post-filter that only cuts highs - 0.5 and up is neutral, below it the top rolls off toward 3 kHz.");
  t[Key::retroReverbMid] = knobDesktop("Mid", "the mid-band level of the reverb tone, 0 = none, 1 = full.");
  t[Key::retroReverbBass] = knobDesktop("Bass", "the low-band level of the reverb tone, 0 = none, 1 = full.");
  t[Key::retroReverbModRate] = knobDesktop("ModRate", "the modulation period: how fast the reverb slowly warms and shifts. 0 = fastest, 1 = slowest.");
  t[Key::retroReverbModDepth] = knobDesktop("ModDepth", "the modulation step depth: how much the reverb warms and shifts. 0 = static, 1 = heavily modulated.");
  t[Key::retroReverbDirt] = knobDesktop("Dirt", "the converter's analog/digital character: 0 = clean digital boundary, 1 = full analog dirt (gritty). Base programs: dirt blended at the ADC boundary. Extended characters: the modelled converter's filter coloration.");
  t[Key::retroReverbWidth] = knobDesktop("Width", "stereo width of the reverb: 0 = mono (L == R), 0.5 = native stereo (image unchanged), 1 = extended (2x side gain).");
  t[Key::retroReverbAlt] = knobDesktop("Alt", "the alternate voicing of an extended character: a curated re-tuning of the program's own network (decay reach, diffusion, modulation, level trims -- each program's Alt has its own character, named in the mode line when lit). Extended characters (the 22 programs past the six vintage core) only; the base programs ignore it until their Alt wave lands.");
  t[Key::addEffectStudioCompressor] = knobDesktop("Studio Compressor", "an 8-character studio compressor: OPTO, FET BLUE, VCA, BUS, FET BLACK, STUDIO VCA, DIGITAL, PARALLEL. Pick a character in the mode menu and shape it with the two rows of controls.");
  t[Key::effectStudioCompressor] = knobDesktop("Studio Compressor", "an 8-character studio compressor. Modes: OPTO (optical leveler), FET BLUE (aggressive, 5 ratio detents), VCA (classic, ratio to INF), BUS (console; Drive sets the headroom), FET BLACK (gentle 2:1, SLO attack), STUDIO VCA (slow; Release modulates the auto-release), DIGITAL (soft knee 0-20 dB), PARALLEL (4-band, shared controls). Pick a character in the mode menu; the knobs show that mode's native units.");
  t[Key::studioCompressorThreshold] = knobDesktop("Thr", "the detector level in the current mode: OPTO = peak reduction 0-100%. FET BLUE/BLACK = -60..0 dB. VCA = -55..0 dB. BUS = -30..+15 dB. STUDIO VCA = -50..+20 dB. DIGITAL/PARALLEL = -60..0 dB (PARALLEL writes it to all 4 bands). Live in every mode.");
  t[Key::studioCompressorRatio] = knobDesktop("Ratio", "the compression ratio in the current mode: OPTO = the leveler depth, 1-20 (right end 20:1 = full leveler, left end 1:1 = off). FET BLUE = 5 detents (4:1/8:1/12:1/20:1/All). FET BLACK = 11 gentle ratio positions (None/2:1/4:1/8:1/20:1 and the two-button pairs) with the SLO attack. VCA = 1:1..INF. BUS = 3 detents (2:1/4:1/10:1). STUDIO VCA = 1-50 log. DIGITAL = 1-100 log. PARALLEL = 1-20 log, written to all 4 bands.");
  t[Key::studioCompressorAttack] = knobDesktop("Atk", "the detector attack in the current mode: OPTO = 0.01-500 ms log, the envelope smoothing of the gain reduction (right end = fastest). FET BLUE/BLACK = 0.02-80 ms log (FET BLACK = the SLO attack). VCA = 0.1-50 ms, scales the detector. BUS = 6 detents. STUDIO VCA = 0.18-75 ms. DIGITAL = 0.01-500 ms. PARALLEL = 0.1-100 ms, written to all 4 bands. Short = punchy, long = transparent.");
  t[Key::studioCompressorRelease] = knobDesktop("Rel", "the release in the current mode: OPTO = 1-5000 ms log, the envelope smoothing of the gain reduction. FET BLUE/BLACK = 50-1100 legacy units (the slow stop is 50). VCA = 10-5000 ms log, scales the detector. BUS = 5 detents incl. Auto. STUDIO VCA = not an absolute time: it modulates the auto-release speed (higher = slower), the auto-release stays on. DIGITAL = 1-5000 ms. PARALLEL = 10-1000 ms, written to all 4 bands. Long = smoother, short = tighter.");
  t[Key::studioCompressorMakeup] = knobDesktop("Makeup", "the output/makeup gain after compression: makes up the level the compressor took out.");
  t[Key::studioCompressorMix] = knobDesktop("Mix", "the block-level dry/wet blend: 1 = fully compressed, 0 = dry.");
  t[Key::studioCompressorKnee] = knobDesktop("Knee", "the shared soft knee, 0-20 dB (0 = hard). Live in all 8 modes: OPTO = soft-onset of the leveler, FET BLUE/BLACK = detector drive, VCA/BUS/STUDIO VCA/PARALLEL = the over-threshold law; DIGITAL is also driven by its own built-in knee from the same knob. A wider knee transitions more gently into compression.");
  t[Key::studioCompressorDrive] = knobDesktop("Drive", "(no longer on the face: Sag replaced Drive. The stored value still feeds: FET BLUE/BLACK input gain 0-20 dB, STUDIO VCA input gain -18..+18 dB, and BUS headroom (4 dB steps).)");
  t[Key::studioCompressorSag] = knobDesktop("Sag", "program-dependent gain droop (FET-style), 0-100%: the deeper the compression, the more the output sags -- up to 3 dB at full sag, reached at 12 dB of gain reduction, with a one-pole recovery. 0% = off (bit-identical). Applied after compression, before the post-EQ.");
  t[Key::studioCompressorZeroLatency] = knobDesktop("ZL", "Zero-latency: off by default removes the 73-sample engine pad. Toggle to restore it (~1.5 ms).");
  t[Key::studioCompressorScHp] = knobDesktop("SC HP", "High-pass on the compression detector only (never the audio). 20-500 Hz; Off at minimum. Live in all 8 modes (in FET BLUE/BLACK it shapes the internal detector). Raise it so rumble stops driving the gain reduction.");
  t[Key::studioCompressorEqLowFreq] = knobDesktop("Lo Freq", "the low-shelf centre frequency of the post-EQ: 30-400 Hz log. Noon = 100 Hz. (Node strip only.)");
  t[Key::studioCompressorEqLowGain] = knobDesktop("Low EQ", "the low-shelf gain of the post-EQ: -12..+12 dB. Noon (0 dB) = bypass.");
  t[Key::studioCompressorEqMidFreq] = knobDesktop("Mid Freq", "the peaking-band centre frequency of the post-EQ: 200-5000 Hz log. Noon = 1 kHz. (Node strip only.)");
  t[Key::studioCompressorEqMidGain] = knobDesktop("Med EQ", "the peaking-band gain of the post-EQ: -12..+12 dB. Noon (0 dB) = bypass.");
  t[Key::studioCompressorEqMidQ] = knobDesktop("Mid Q", "the peaking-band width of the post-EQ: Q 0.5-4.0. Lower = broad, higher = surgical. (Node strip only.)");
  t[Key::studioCompressorEqHighFreq] = knobDesktop("Hi Freq", "the high-shelf centre frequency of the post-EQ: 2-16 kHz log. Noon = 8 kHz. (Node strip only.)");
  t[Key::studioCompressorEqHighGain] = knobDesktop("Hi EQ", "the high-shelf gain of the post-EQ: -12..+12 dB. Noon (0 dB) = bypass.");
  t[Key::studioCompressorHighQuality] = knobDesktop("HQ", "LEGACY (superseded by the None/Stan/HQ latency cycle): the old high-quality toggle.");
  t[Key::studioCompressorLatencyMode] = knobDesktop("Latency", "the engine's latency mode: None = the zero-latency path -- the output adds no samples, at the cost of running the gain-modulation stages at the host rate; Stan (default) = near-zero anti-alias -- the Opto output stage runs its curve oversampled and the distortion runs through its local 2x stage, for a few samples per mode (11 on Opto, +7 with the distortion on); HQ = the classic oversampled path, whose true latency (73 samples Opto, 67 elsewhere at 48 kHz) is reported to the host for plug-in delay compensation. Switching rides the block switch duck (click-free).");
  t[Key::addEffectStudioReverb] = knobDesktop("Studio Reverb", "a 25-voice modelled studio reverb: pick a voice in the mode combo and shape it with the two rows of controls (decay, pre-delay, size, diffusion, the low/high cut, tone, width, modulation, ducking).");
  t[Key::effectStudioReverb] = knobDesktop("Studio Reverb", "a 25-voice modelled studio reverb. The mode combo (header-left, like the other effects) picks the voice; the two rows of knobs shape the decay, tone, and modulation.");
  t[Key::studioReverbMode] = knobDesktop("Mode", "the reverb voice: one of 25 modelled studio characters. Each voice carries its own network and control response.");
  t[Key::studioReverbDecay] = knobDesktop("Decay", "the reverb tail length: 0 = very short (small), 1 = long. The voice sets the base; this scales it.");
  t[Key::studioReverbPre] = knobDesktop("Pre", "the pre-delay: the dry gap before the reverb starts. 0 = none, 1 = the widest.");
  t[Key::studioReverbSize] = knobDesktop("Size", "the room size: 0 = small/close, 1 = large. It colours the early field and the body of the tail.");
  t[Key::studioReverbDiffusion] = knobDesktop("Diffuse", "the diffusion density: how spread out the reverb field is. 0 = focused, 1 = fully diffused.");
  t[Key::studioReverbLoCut] = knobDesktop("LoCut", "the low-frequency cut: 0 = full low end, 1 = the lows are rolled off (tightens the tail, frees up headroom). Only takes effect in voices that expose it.");
  t[Key::studioReverbHiCut] = knobDesktop("HiCut", "the high-frequency cut: 1 = full high end, 0 = the highs are rolled off (darkens the tail). Only takes effect in voices that expose it.");
  t[Key::studioReverbTone] = knobDesktop("Tone", "the overall tone / air of the reverb: 0 = dark/warm, 1 = bright/airy.");
  t[Key::studioReverbWidth] = knobDesktop("Spread", "stereo spread of the reverb tail: applies a Haas time-offset (and rotates the FDN tail image). 0 = narrow/centre, 1 = wide.");
  t[Key::studioReverbModRate] = knobDesktop("ModRate", "the modulation period: how fast the reverb slowly warms and shifts. 0 = fastest, 1 = slowest.");
  t[Key::studioReverbModDepth] = knobDesktop("ModDepth", "the modulation depth: how much the reverb warms and shifts. 0 = static, 1 = heavily modulated.");
  t[Key::studioReverbDuck] = knobDesktop("Duck", "side-chain ducking on the reverb tail: when the dry signal hits, the tail dips out of the way and swells back. 0 = off, 1 = full dip. Only active in voices that expose it.");
  t[Key::studioReverbSpace] = knobDesktop("Space", "the space size: 'Tight' is the small guitar room (shortest tail, tightest pre-delay, driest blend), 'Normal' is the guitar-sized room for tracking, 'Lush' is the full-size space for big washes. Click to cycle Tight > Normal > Lush.");
  t[Key::effectWave] = knobDesktop("Shape", "chorus LFO shape: Sine, Triangle, Saw, Saw (Down) or Square.");
  t[Key::effectBpm] = knobDesktop("BPM", "tempo for synced notes, 60-240 BPM.");
  t[Key::tremoloRate] = knobDesktop("Rate", "Tremolo LFO rate in Hz; higher = faster.");
  t[Key::tremoloDepth] = knobDesktop("Depth", "How hard the tremolo modulates; 0 steady, 100 full gate.");
  t[Key::tremoloLfo] = knobDesktop("Shape", "Tremolo LFO shape: Sine, Triangle, Saw, Saw (Down) or Square.");
  t[Key::tremoloTone] = knobDesktop("Tone", "Tremolo tone (works like the Chorus tone): neutral at 0 dB. LEFT warms/darkens by up to -18 dB (low-pass), RIGHT brightens by up to +18 dB (high shelf).");
  t[Key::tremoloSpread] = knobDesktop("Width", "Phase offset between the left and right LFOs: 0% = both channels pulse together (tight, centred), 100% = 180 deg out of phase, left up while right is down -- auto-pan swish.");
  t[Key::compRatio] = knobDesktop("Ratio", "compression ratio, 1:1 to 20:1.");
  t[Key::compAttack] = knobDesktop("Atk", "time before gain reduction starts, 0.1-500 ms.");
  t[Key::compRelease] = knobDesktop("Rel", "time to stop gain reduction, 20-2000 ms. In Vari-Mu the dial is the unit\u2019s release POSITION: full travel maps to a 0.04\u201325 s ladder (halfway = 1 s; the readout shows the true seconds), and in the upper half a sustained high level keeps it pinned longer while it lasts (program-dependent release).");
  t[Key::compTone] = knobDesktop("Tone", "treble: + adds highs, - cuts them, 0 = flat.");
  t[Key::compScHp] = knobDesktop("SC", "side-chain high-pass, 20-8000 Hz.");
  t[Key::compMode] = knobDesktop("Mode", "the detector/character circuit. Each option is a genuinely different detector algorithm, not just a different set of defaults: VCA (classic soft-knee, level-driven RMS, clean and transparent), Tube (vintage tube variable-mu: warm, smooth and musical; evens a program without pumping), Opto (the optical cell: warm, slow, classic optical colour), FET (four parallel amplifier stages -- a fast pair clamps the transients even at slow dial settings, a slow pair runs your timing -- feedback-detected, punchy and aggressive, with the JFET's soft quadratic rolloff), Vari-Mu (tube-based: the release dial is the unit\u2019s release POSITION (0.04\u201325 s), feedback detection, smooth slow even-up, odd-only gain-reduction crunch). Selecting a mode also sets that detector's default attack/release/threshold as a starting point.");
  t[Key::compThreshold] = knobDesktop("Thresh", "the level (dBFS) above which the detector engages and gain reduction starts; turn it down to pull compression in earlier, or up so only the loudest peaks are reduced. All modes default to -18 dBFS; double-tap or Alt-click snaps back to that default.");
  t[Key::compMakeup] = knobDesktop("Makeup", "post-compression gain to bring the level back up after the compressor has reduced it; the block's output gain (make-up gain).");
  t[Key::compIn] = knobDesktop("In", "input drive into the compressor; set it higher to increase the amount of compression, or lower to decrease it.");
  t[Key::delayMode] = knobDesktop("Mode", "the delay character. Each mode is a genuinely different engine, not a preset: Digital (the clean reference comb), Tape (idealised tape delay: mechanical wow/flutter, multi-head even-interval repeats, soft saturation -- Cosmic Echo character), BBD (chip delay: tone and loss fall as time goes up -- you cannot get a long BBD echo clean), Mod (vibrato/duo: the repeats waver, the dry note stays put), Magnetic (warbly tape: the tone is the tape head+core law and the repeats WAVE on the mode's wobble-rate face, the shared Mod knob is the wobble depth), MemGuy (the BBD-line memory: the repeats run the time-buys-loss tone law plus a slow=chorus / fast=vibrato waver on the shared rate face). Selecting a mode also lands you on its signature starting point.");
  t[Key::delayPing] = knobDesktop("Ping", "stereo motion of the echo train: 0% = both ears hear the same echo time (centred), 100% = strict left/right alternation -- first echo left, second right, and so on. A continuous 0..100% dial.");
  t[Key::delayHeads] = knobDesktop("Heads", "how many heads the multi-head tape echo plays with, at even intervals -- 1 = the plain single echo, more = the wider Cosmic Echo style repeat cluster (half the time is the slowest head, so a synced subdivision always lands on the beat).");
  t[Key::delayChip] = knobDesktop("Chip", "how vintage the bucket-brigade runs: drive + per-pass loss + darkening, all scaled together. 0% = the cleanest BBD (still darkening with time -- that is the chip), 100% = maximum drive and muddiness.");
  t[Key::delayMod] = knobDesktop("Mod", "modulation depth on the repeat path, in EVERY delay mode: the echoes waver in pitch around the dialed time while the dry note stays put. Each mode moves it its own way -- Digital and Mod the classic 5 Hz vibrato (left and right out of phase, the wide duo motion), Tape a slow flutter drift, BBD a deep spacey wobble, Magnetic a tape-style warble, MemGuy a mid-sweep chorus/vibrato waver. 0 = the straight tap (no waver), 1 = maximum waver.");
  t[Key::delayRate] = knobDesktop("Rate", "wobble SPEED for the Mod, Magnetic and MemGuy delays (each mode's UNIQUE rate control): how fast the repeats waver in pitch around the dialed time. 0.5 Hz = a super-slow drift, 30 Hz = fast flutter; Mod lands around 2 Hz and MemGuy around 4 Hz mid-sweep on the dial; Magnetic starts on the slow 1 Hz wow -- sweep is chorus-slow down to fast-vibrato either way. The wobble's DEPTH is the shared Mod knob beside it (0 = straight taps).");
  t[Key::compClip] = knobDesktop("CLIP", "CLIP (harmonic coloration depth, every compressor mode except VCA): how strongly the mode's stage colours the tone once compression takes hold. Noon (100%) is that mode's normal breakup -- the unedited sound. Turn down toward 0% and the colouring fades out: the compression still moves the body, only the added harmonics are removed. Turn up past 100% to drive the stage hotter than stock -- more breakup, more ceiling. VCA is clean by design; that mode shows KNEE instead.");
  t[Key::compKnee] = knobDesktop("KNEE", "KNEE (VCA soft-knee width): how abruptly gain reduction engages. Low is hard -- close to ratio control, with a sharper grab on transients; noon 6 dB is the classic VCA transition (the unedited sound); high is very soft -- the compressor glides in over a wider input range before it fully takes hold. The other four modes use CLIP, not KNEE.");
  t[Key::compType] = knobDesktop("Type", "a TYPE within the mode: a distinct voice BUILT on that mode's engine (a sub-model -- its own laws and structure, not a knob preset). Today each mode owns its single self-type (VCA/OPT/TUB/VMU/FET); the choice is remembered per mode, and a mode's other voices will appear here as they are built.");
  t[Key::compMbc] = knobDesktop("PUNCH", "PUNCH (parallel-blend comp): runs a second, lighter parallel path (3x the release, about half the gain reduction) alongside the main detector, blended 50/50 -- the classic parallel-comp punch: the body opens back up while the fast path still grabs peaks. In FET mode the fast and slow amp pairs are always active (as in the real FET unit's four parallel channels); there PUNCH opens the slow pair fully (1:1) -- peak clamp stays, the body runs clean, steady compression halves. In Opto mode it is a parallel LIGHT stage on the optical unit's hot gain path: lighter gain reduction drives it harder still (the real optical unit is a gain stage that saturates into its own ceiling), so the body OPENS -- louder and more colored, while the lagging optical cell lets the transient punch through. Works in every mode.");
  // Spring Reverb (the mechanical spring-tank reverb).
  t[Key::ampVoice] = knobDesktop("Voice", "input voicing filter ahead of the model: NEUTRAL is flat (no coloration), WARM darkens (low shelf up, highs rolled off), BRIGHT brightens (highs up, lows pulled back).");
  t[Key::ampModel] = knobDesktop("Amp", "the tone stack's amp model: the BASS/MID/TREBLE laws and mid punch change per model (Cali clean .. 13x gain). The knob position is the model, not a preset of one engine.");
  t[Key::ampPre] = knobDesktop("Pre/Post", "where the tone stack sits: PRE shapes the signal BEFORE it drives the model (drives it harder as you boost), POST EQs the model's OUTPUT (coloration without changing the drive).");
  t[Key::ampEq100] = knobDesktop("100", "post-model graphic EQ @ 100 Hz, +/-10 dB: body and low-end weight. 0 dB = flat.");
  t[Key::ampEq300] = knobDesktop("300", "post-model graphic EQ @ 300 Hz, +/-10 dB: low-mid girth (mud lives here). 0 dB = flat.");
  t[Key::ampEq1k] = knobDesktop("1k", "post-model graphic EQ @ 1 kHz, +/-10 dB: mid presence. 0 dB = flat.");
  t[Key::ampLC] = knobDesktop("Low Cut", "log-tapered high-pass, 20-300 Hz (~107 Hz at noon); 0-2% = Off (bypassed).");
  t[Key::ampHC] = knobDesktop("High Cut", "log-tapered low-pass, 2-20 kHz (~6.5 kHz at noon); 98-100% = Off (bypassed).");
  t[Key::ampDepth] = knobDesktop("Depth", "power-amp Density tone (0-10, 5 = flat, left = less, right = more): below noon trims the lows, above noon adds a resonant low-mid bell (~75-105 Hz, up to +6..+8.5 dB per circuit) plus a low shelf whose shoulder sweeps ~93-123 -> ~160-220 Hz with the knob, and the gentle ~45 Hz sub-bass roll-off belongs to Density alone above noon (Presence never touches the lows; cuts get no roll-off); the curve is per-circuit.");
  t[Key::ampPres] = knobDesktop("Pres", "power-amp Presence tone (0-10, 5 = flat, left = less, right = more): a high shelf cutting below noon and boosting up to +7..+8.5 dB above it, whose corner sweeps down ~3.6-5 -> ~1.6-2.5 kHz with the knob; always post-NFB.");
  t[Key::ampToneBass] = knobDesktop("Bass", "the amp circuit's tone-stack lows pot (0-10, 5 = noon). The Generic circuit is a +/-9 dB 100 Hz low shelf; modelled circuits use their own pot wiring; unused bands are greyed.");
  t[Key::ampToneMid] = knobDesktop("Mid", "the amp circuit's tone-stack mids pot (0-10, 5 = noon). The Generic circuit is a +/-10 dB 1 kHz bell; modelled circuits use their own pot wiring; unused bands are greyed.");
  t[Key::ampToneTreb] = knobDesktop("Treb", "the amp circuit's tone-stack treble pot (0-10, 5 = noon). The Generic circuit is a +/-10 dB 3.5 kHz high shelf; modelled circuits use their own pot wiring; unused bands are greyed.");
  t[Key::effectSubdivision] =
      knobDesktop("Time", "synced note length: 1/16T, 1/16, 1/8T, D8, 1/8, 1/4T, 1/4, 1/2, 1/1.");
  t[Key::loadFileTile] =
      U("Load File: pick a local .nam or IR .wav file to load here. No account needed.");
  t[Key::loadFolderTile] =
      U("Load Folder: pick a folder of .nam or .wav files; loads as one multi-model block.");
  t[Key::blockPower] = U("Power: bypass this block.");
  t[Key::retryLoad] = U("Retry: re-download this model.");
  t[Key::swapTone] = U("Swap: replace this tone, keeping its slot.");
  t[Key::removeBlock] = U("Remove: delete this block.");
  t[Key::panLeft] = knobDesktop("Pan L", "Left chain, hard left  <->  center.");
  t[Key::panRight] = knobDesktop("Pan R", "Right chain, center  <->  hard right.");
  t[Key::panLink] = U("Link Pans: mirror both pan knobs.");
  t[Key::monoSum] =
      U("Mono output: both chains summed to one channel. Bal/S/O still shape the blend; pans are off.");
  t[Key::panMonoSum] =
      U("Pan: unavailable, the output is mono. The chains are summed instead (see MONO).");
  t[Key::soloLeft] = U("Solo L: hear the Left chain alone.");
  t[Key::soloRight] = U("Solo R: hear the Right chain alone.");
  t[Key::invertLeft] =
      U("Invert L: flip the Left chain polarity. Fixes chains that hollow out or cancel.");
  t[Key::invertRight] =
      U("Invert R: flip the Right chain polarity. Fixes chains that hollow out or cancel.");
  t[Key::swapChains] = U("Swap Chains: exchange Left/Right chains.");
  t[Key::routingGap] = U("Routing: split the chain into two here, or join the two chains into one here.");
  t[Key::branchJunction] = U("Branch Point: the blocks before it feed both chains. Click: remove the branch.");
  t[Key::mergeJunction] = U("Merge Point: both chains join here and share the blocks after it. Click: remove the merge.");
  t[Key::branchHere] = U("Branch: split here. The blocks up to this point become shared and feed both chains.");
  t[Key::mergeHere] =
      U("Merge: join both chains here. The blocks after this point become shared; an amp among them sums the chains to mono.");
  t[Key::mergedSum] =
      U("Merged: an amp follows the merge, so the chains are summed to mono for it. Bal/S/Ø still shape the blend; pans are off.");
  t[Key::alignDeckMerged] =
      U("Wobble, Crossover, Diffuse: off while the chains are merged. Only the Align delay acts at the merge.");
  t[Key::panMerged] =
      U("Pan: unavailable, the amp after the merge sums the chains to mono (see MONO).");

  // Block card
  t[Key::blockIn] = knobDesktop("In", "block input gain, +/-24 dB.");
  t[Key::blockOut] = knobDesktop("Out", "block output gain, +/-24 dB.");
  t[Key::blockOutIr] = knobDesktop("Out", "block output gain, +/-24 dB (IR pre-trimmed -18 dB).");
  t[Key::blockMix] = knobDesktop("Mix", "dry/wet blend.");
  t[Key::blockNormalize] = U("Normalize: level this block's loudness. Off: raw capture level.");
  t[Key::blockNormalizeOverridden] =
      U("Normalize: overridden. Calibration hands this model's true output level to the next NAM block.");
  t[Key::irStereo] = U("Stereo IR: left and right use their own channels. Click: mono.");
  t[Key::irMonoUser] = U("Stereo IR in mono: the left channel on both sides. Click: stereo.");
  t[Key::irMonoFile] = U("Mono IR.");
  t[Key::irMonoNamAfter] = U("Stereo IR in mono: a NAM after it makes the signal mono.");
  t[Key::irMonoStereoChains] = U("Stereo IR in mono: each chain is mono in Stereo mode.");
  t[Key::irMonoDualMono] = U("Stereo IR in mono: Dual Mono runs each side on its own.");
  t[Key::irMonoOutput] = U("Stereo IR in mono: the output is mono.");
  t[Key::irMonoSpread] = U("Stereo IR in mono: Spread builds its image from the left channel.");
  t[Key::blockSize] = U("NAM Size: LITE saves CPU - FULL is highest quality. Sets this block only.");
  t[Key::blockSizeChip] =
      U("NAM Size: this block's size differs from your default. To choose per block, enable it in Settings.");
  t[Key::blockCalibrated] =
      U("Calibration: active. Levels set from this model's calibration data.");
  t[Key::blockUncalibrated] = U("Calibration: inactive. This model has no calibration data.");
  t[Key::eqToggle] = U("EQ: 6-band EQ editor. Outline: EQ shaping the sound.");
  t[Key::toneInfo] = U("Info: tone description, makes, and tags from TONE3000.");
  t[Key::toneInfoLogin] = U("Log In: sign in to TONE3000 to see tone details.");
  t[Key::viewOnT3k] = U("View on TONE3000: open this tone in your browser.");
  t[Key::favoriteTone] = U("Favorite: save this tone to your TONE3000 favorites.");
  t[Key::unfavoriteTone] = U("Favorited: click to remove from your TONE3000 favorites.");
  t[Key::eqSlidersView] = U("Sliders: gain-only fader view.");
  t[Key::eqCurveView] = U("Curve: parametric freq/gain/Q editor.");
  t[Key::eqReset] = U("Reset EQ: all bands flat, position post.");
  t[Key::eqPre] = U("PRE: EQ before the model. Off: after the model (wet only).");
  t[Key::eqPower] = U("EQ Power: bypass EQ, keep settings.");
  t[Key::shareTone] = U("Share: copy TONE3000 link.");
  t[Key::modelSelectSignedOut] = U("Models: sign in to TONE3000 to switch models.");
  t[Key::backToChain] = U("Back: chain overview.");

  // EQ editor
  t[Key::eqFader] = kTouch ? U("Band Fader: gain, +/-15 dB. drag: adjust - double tap: reset.")
                           : U("Band Fader: gain, +/-15 dB. ") + shift("drag") +
                                 U(": fine - double-click / ") + alt("click") + ": reset.";
  t[Key::eqFaderPass] = U("Pass Band: no gain. Shape it in Curve view.");
  t[Key::eqDot] = kTouch ? U("Band Dot: drag: freq + gain - double tap: reset. Q: two fingers, spread to widen the band, pinch to narrow it.")
                         : U("Band Dot: drag: freq + gain - scroll: Q - ") + shift("drag") +
                               U(": fine - ") + alt("click") + ": reset.";
  t[Key::eqFreqChip] = U("Freq: click to type (800, 1.2k). Enter: commit - Esc: cancel.");
  t[Key::eqGainChip] = U("Gain: click to type, +/-15 dB. Enter: commit - Esc: cancel.");
  t[Key::eqQChip] = kTouch ? U("Q: tap to type. Enter: commit - Esc: cancel.")
                           : "Q: scroll the graph (" + shift("scroll") + ": fine) or click to type.";

  // Meters
  t[Key::clipDot] = U("Clip: latches on clipping. Click: clear.");

  // The hint bar itself
  t[Key::cpuLoad] = U("CPU: audio engine load.");
  t[Key::hideHints] = U("Hide Info Bar: hide this bar. Re-enable in Settings.");

  // Add-tile menu category headers (the submenus that group the 19 effect
  // kinds). New effects land in one of these categories (AddTile.cpp).
  t[Key::addEffectsCatUtility] = U("Utility: source-shaping blocks -- the Wave generator and the Volume stage.");
  t[Key::addEffectsCatDelays] = U("Delays: the classic multi-tap Delay, the 17-mode modelled Studio Delay, and the analog BBD Delay.");
  t[Key::addEffectsCatReverb] = U("Reverb: the mode-based Rev, Spring Reverb, Ocean Reverb, the IR Conv Rev, the 6-program Retro Reverb, and the 25-voice Studio Reverb.");
  t[Key::addEffectsCatModulation] = U("Modulation: Chorus and Tremolo.");
  t[Key::addEffectsCatDynamics] = U("Dynamics: the stock Comp, the FET Comp, and the 8-mode Studio Comp.");
  t[Key::addEffectsCatDrive] = U("Drive: the 12-pedal modelled Overdrive.");
  t[Key::addEffectsCatAmp] = U("Amp: the NAM Amp (loaded capture) and the Cabinet.");

  for (auto& [key, value] : t) value = touchify(value);
  return t;
}

const std::map<Key, String>& table() {
  static const auto t = buildTable();
  return t;
}

}  // namespace

const String& text(Key key) {
  auto& t = table();
  auto it = t.find(key);
  jassert(it != t.end());
  static const String empty;
  return it == t.end() ? empty : it->second;
}

String toneTile(const String& title) {
  return kTouch ? title + U(". Tap: open - drag: reorder - touch and hold: menu.")
                : title + U(". Click: open - drag: reorder - ") + alt("drag") +
                      ": duplicate - right-click: copy / load file.";
}

String bandType(const String& label) { return label + ": band curve shape."; }

String lead(const String& hint) {
  const int colon = hint.indexOf(": ");
  return (colon > 0 ? hint.substring(0, colon) : hint).trim();
}

namespace {
std::function<void(const String&)>& announcementObserver() {
  static std::function<void(const String&)> observer;
  return observer;
}
}  // namespace

String spokenHelp(const String& name, const String& hint) {
  auto text = hint.trim();
  const auto n = name.trim();
  // Spoken only: the keyboard way to the same advanced panel.
  if (!kTouch) text = text.replace("Right-click: advanced.", "Right-click or Shift+F10: advanced.");
  if (n.isEmpty() || !text.startsWithIgnoreCase(n)) return text;
  const auto rest = text.substring(n.length());
  if (rest.isEmpty()) return {};
  if (rest[0] != ':' && rest[0] != '.') return text;  // the name runs on ("Undo all")
  text = rest.substring(1).trim();
  return text.isEmpty() ? text : text.substring(0, 1).toUpperCase() + text.substring(1);
}

void announce(const String& text) {
  if (text.isEmpty()) return;
  if (auto& observer = announcementObserver()) observer(text);
  juce::AccessibilityHandler::postAnnouncement(text, juce::AccessibilityHandler::AnnouncementPriority::medium);
}

void observeAnnouncements(std::function<void(const String&)> observer) { announcementObserver() = std::move(observer); }

}  // namespace t3k::ui::help
