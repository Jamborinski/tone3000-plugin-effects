// A built-in effect slot (Delay / Chorus / Tremolo) as a gallery tile: a dark
// surface with the effect's identity, its knobs (Mix plus the effect's params),
// and power + remove chrome. Delay carries a right-aligned "Sync (BPM)" toggle
// that switches the Time knob between free ms and BPM + subdivision (note)
// mode, greying out whichever knobs don't apply to the current mode. The knobs
// drive the block's params live and resync from the chain the way BlockCard's
// In / Out / Mix do.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "GalleryTile.h"
#include "KernelPlot.h"
#include "core/KnobScale.h"
#include "Delay.h"
#include "model/ChainState.h"
#include "widgets/ChromeIconButton.h"
#include "widgets/ConvCurveBand.h"
#include "widgets/CycleToggle.h"
#include "widgets/GrMeter.h"
#include "widgets/Knob.h"
#include "widgets/Popover.h"
#include "widgets/SecondaryPress.h"
#include "core/Paint.h"

namespace t3k::ui {

// The gallery tile's header title for an effect kind (defined in
// EffectTile.cpp). "Chorus" is the chain's fallback -- the original gallery
// face -- so every registered kind must carry its own entry; the SelfTests
// tile-title pin loops allEffectKinds() and holds that line.
juce::String tileTitleForKind(const juce::String& effectKind);

class EffectTile : public GalleryTile, public SecondaryPressTarget, private juce::Timer {
 public:
  JUCE_DECLARE_WEAK_REFERENCEABLE(EffectTile)
 public:
  EffectTile(Services& services, const ChainItem& block, int size);
  // Out-of-line dtor (key function): under -flto the implicit inline dtor +
  // multiple-inheritance thunks were emitted as strong symbols in every using
  // TU and ld.bfd's LTO plugin failed to comdat-dedup them (multiple-definition
  // on the dtor thunks). Defining it out-of-line emits the vtable/thunks once.
  ~EffectTile() override;

  // A fresh snapshot of the same block (resync).
  void setBlock(const ChainItem& block);
  const ChainItem& block() const { return block_; }

  void paint(juce::Graphics& g) override;
  void resized() override;

 protected:
  void open() override;
  std::vector<ContextMenu::Item> menuItems() override;
  void mouseDown(const juce::MouseEvent&) override;
  void secondaryPress(const juce::MouseEvent&) override;
  void secondaryPressImpl(const juce::MouseEvent&);
  // EffectTile reaches a11y::ContextMenuTarget twice (GalleryTile's path and
  // the SecondaryPressTarget path upstream hangs it from), so the inherited
  // GalleryTile override leaves one pure copy: forward both to the tile's
  // action sheet (Shift+F10 behaves like every other tile's).
  void keyboardContextMenu() override { GalleryTile::keyboardContextMenu(); }
  // Pull the currently-serving kernel's strip data (empty before any load).
  void pullConvPreview();
  void pullCabinetPreview();

 private:
  void syncKnobs();
  // Re-wire the face param knobs (scale pointer, detents, label, help,
  // onChange) from paramsFor(block_). Called at construction AND on every
  // syncKnobs resync: the studioCompressor's Thr/Ratio/Atk/Rel scales are
  // mode-aware, so a mode change must re-point them (stale-scale readout /
  // stale-write-conversion bug) the same way the comp's Vari-Mu release swap does.
  void wireEffectKnobs();
  // Adaptive label fit pass (EffectTile.cpp's fitRowLabels): after layout,
  // group the visible face knobs into rows (same bounds Y) and step each
  // crowded row's label type down until adjacent labels clear. Rows that
  // already fit keep their declared size exactly, so the approved goldens
  // render pixel-identical.
  void fitLabelRows();
  // (Wave 4: syncStudioDelayDuck() is GONE -- Duck is a global knob now;
  // StudioDelay.cpp useDuck_ excludes only Trance Gate 19.)
  void togglePower();
  void applySync();
  void updateSyncLabel();
  // Echo Boost header strips: refresh the screen-reader names ("Tone: Dark",
  // "Style: Vint") from the stored block values.
  void updateEchoBoostA11y();
  // Imperator + Timotheos header strips: refresh the screen-reader names
  // ("Clip: Open", "Supply: 9V") from the stored block values.
  void updateClipSupplyA11y();
  // Amp Spring header button: relabel with the stored voice ("Clean" at the
  // factory default) + the screen-reader name ("Preamp: <value>"), and open
  // the single-column PREAMP menu (display order, per-entry helptext).
  void syncPreAmpBtn();
  void openPreAmpMenu();
  // EP Tape only: the tape-head indicator's animation tick (30 Hz while a
  // full EP Tape tile is visible). Advances tapePhase_ and repaints ONLY the
  // tape-window band (the head marker slides with the DELAY face; the wobble
  // amplitude tracks tape age + varispeed deviation from the factory speed).
  void timerCallback() override;
  // Delay: switch to mode m (combo / compact cycle) and land on
  // that mode's signature starting point (research/delay-modes.md).
  void enterDelayMode(int m);
  // Delay: refresh the mode combo + signature knob (scale/label/steps/value)
  // + help from block_.
  void syncDelayMode();
  // Reverb: switch to character mode m (combo / compact cycle) and land on
  // that mode's dials + signature starting points (docs/reverb-modes.md).
  void enterReverbMode(int m);
  void enterReverbType(int mode, int type);
  void syncReverbTypeButton(int mode);
  // Reverb: refresh the mode combo + sig knobs (scale/label/steps/value) +
  // the Size->Length label from block_.
  void syncReverbMode();
  // Compressor: switch to character mode m (combo selection / tight-tile
  // cycle button); loads that mode's default timing + threshold.
  void enterMode(int m);
  void syncCompSig(int m);  // bind the slot right of SC: KNEE (VCA) / CLIP (1-4)
  void syncCompTypeButton(int m);  // re-sync the per-mode TYPE cycler after a mode change
  void enterCompType(int type);

  // Convolution: the IR load picker (our-own, not copied from a tone tile --
  // a tone swap vs. a kernel install are different acts, so this is a plain
  // FileChooser here). On OK, installs the IR through the chain store and
  // flashes the toast on success/failure.
  void enterConvIrFile();
  void updateConvIrLabel();
  // Cabinet: the two per-slot IR load pickers (slot 0 = A, 1 = B) + the
  // loaded-kernel readout refresh. Same async-guarded FileChooser pattern as
  // the conv IR picker; installs through chain.loadCabinetIr(blockId, slot, f).
  void enterCabinetIrFile(int slot);
  void updateCabinetIrLabels();
  // Cabinet: the Export save-picker (mirrors the conv Export); on OK,
  // chain.exportCabinetIr writes the blended-IR WAV.
  void enterCabinetExport();
  // Convolution: the Export save-picker (same async-guard pattern as the IR
  // load picker); on OK, chain.exportConvIr writes the baked kernel WAV.
  void enterConvExport();
  // Convolution: open the fade-curve band (InCrv above F In, OutCrv above F
  // Out) — the gate-deck pattern; the anchor knob is armed (brand-yellow
  // label) while its band is open.
  void openConvCurveBand(Knob* anchor);
  void closeConvCurveBands();

  ChainItem block_;
  bool enabled_ = true;  // optimistic; native converges via the resync
  // Set at the TOP of resized() (before the setBounds land) so the
  // fitLabelRows() call at the END of that same resized() -- and the wave/volume
  // early-out -- sees it true and measures the now-laid-out columns. A
  // construction-time syncKnobs (before any resized()) is gated out: it would
  // otherwise "fit" a phantom (0,0) row of ctor-default knobs.
  bool laidOut_ = false;
  // Stereo lanes get the small (160-px) tile: a tighter single-header
  // layout, smaller knob faces, abbreviated toggle labels. Mono (224-px)
  // tiles are laid out exactly as before.
  bool compact_ = false;

  // The effect's param knobs. Delay: Time/BPM/Div/Fb/Damp (5). Chorus/Tremolo:
  // Rate/Depth/Spread-or-LFO (3). Each knob's scale maps its normalised value
  // to the stored real units; the readout is the scale's format().
  Knob mix_, input_, output_;
  Knob knobA_, knobB_, knobC_, knobD_, knobE_;
  // Extra grid slots (the convolver's 9-knob surface needs F/G; the full
  // reverb's 7-knob surface (R2: +Mod +Dry) needs F/G/H; the June Chorus
  // 11-param 7x2 face needs F/G/H/I; the Amp Spring full 14-param 8x2 face
  // needs J/K/L -- row 2 is full with no empty slot).
  Knob knobF_, knobG_, knobH_, knobI_, knobJ_, knobK_, knobL_;
  // Waveform strip (Phase C): edited-kernel envelope + fade curves.
  // Full tile only.
  KernelPlot convPlot_;
  // Two-IR cabinet: one preview strip per slot (A/B), fed by cabinetPreview.
  KernelPlot cabPlotA_, cabPlotB_;
  const KnobScale* scaleA_ = nullptr;
  const KnobScale* scaleB_ = nullptr;
  const KnobScale* scaleC_ = nullptr;
  const KnobScale* scaleD_ = nullptr;
  const KnobScale* scaleE_ = nullptr;
  juce::String paramA_, paramB_, paramC_, paramD_, paramE_;

  // The shared Mod knob is block-wide (one per delay), but the FIRST entry
  // into Mod mode lands it on its 35% starting point -- and that landing must
  // not clobber the Mod value the user dialed in while in the OTHER modes.
  // So: per mode, remember the Mod value live when that mode last was, and
  // restore it on reentry (35% only the very first time Mod mode is entered).
  std::array<double, Delay::kNumModes> modByMode_{};
  std::array<bool, Delay::kNumModes> modByModeHas_{};
  int numParams_ = 3;

  // Delay only: the right-aligned "Sync (BPM)" toggle + grey-out state.
  bool delaySynced_ = false;
  juce::TextButton syncToggle_;

  ChromeIconButton power_, remove_;

  // Compressor only: discrete character mode (VCA / Tube-STA / Opto / FET / Vari-Mu).
  juce::ComboBox modeCombo_;

  // Studio Compressor only: the gain-reduction meter riding the y=44 header
  // band left of the mode selector (full tiles only; created in the ctor).
  std::unique_ptr<GrMeter> grMeter_;

  // Stress-8 only: the DYNAMICS-axis popup selector beside the COLOR combo
  // (the header's second mode axis; Feed / FET / Program / Lift / AtMod).
  // Full tiles only; the node strip's mode menu carries the same axis.
  juce::TextButton dynPopup_;

  // EP Tape only: the ERASE momentary (y=44 header band, full tiles; rides
  // the fire-and-forget "epTapeErase" ACTION param -- no state, no undo --
  // ProcessorChain's action arm zero-fills the tape rings) + the tape-head
  // position indicator's animation phase (the 30 Hz timer below; started in
  // the ctor for full EP Tape tiles only).
  juce::TextButton epEraseBtn_;
  double tapePhase_ = 0.0;

  // Compressor only: PUNCH parallel-blend toggle (sits right of the power button).
  juce::TextButton mbcToggle_;

  // Studio ReVerb only: the Normal/Ambient space-size toggle beside the
  // mode selector (0 = Normal guitar-sized, 1 = Ambient full space).
  juce::TextButton spaceToggle_;

  // TapeEcho only: the five H1/H2/H3/REV/Sync toggle buttons (head read +
  // spring return + tempo sync on/off), replacing the 12-position mode
  // selector (same 0/1 toggle pattern as syncToggle_/mbcToggle_). (Rec/Hum
  // are pinned to fixed defaults and have no UI; the spring tank is pinned
  // to Tape and has no UI.)
  juce::TextButton tapeTogH1_, tapeTogH2_, tapeTogH3_, tapeTogRev_,
      tapeTogSync_;

  // JuneChorus only: the two voice-1/voice-2 enable toggles (same 0/1 toggle
  // pattern as tapeTogH1_ & co.; the two rate knobs ride the face via
  // paramsFor).
  juce::TextButton juneTogC1_, juneTogC2_;

  // BbdChorus only: the Clean gain-stage toggle (same 0/1 pattern) ->
  // attenuate into the grain stage + make up after (cleaner BBD, same level).
  juce::TextButton bbdTogClean_;

  // Echo Boost only: the header controls that ride the tile's y=44 band
  // instead of the knob face (tapeTog*/spaceToggle_ pattern). toneToggle_ and
  // styleToggle_ are CycleToggle 3-way cycle strips (one hit target; a tap
  // advances to the next mode, the selected label is highlighted white) --
  // Tone = Dark|Mid|Brt (source degeneration; UI-side swap over the engine's
  // Bright=0/Mid=1/Dark=2 storage), Style = Vint|Mod|Hifi (output load; direct
  // 0/1/2). linkTog_ is a 0/1 TextButton toggle (Off/Link trim link) --
  // HIDDEN for now (kEchoBoostShowLink in EffectTile.cpp); the wiring stays.
  // Stored values are unchanged, so saved projects sound identical.
  CycleToggle toneToggle_, styleToggle_;
  juce::TextButton linkTog_;

  // Imperator + Timotheos only: the Clip (Open|Soft|Hard) and Supply
  // (9V|12V|18V) CycleToggle strips that ride the tile's y=44 band instead of
  // the knob face (the echoBoost header-strip pattern; both selects are
  // excluded from paramsFor, so no dual control). The two blocks share the
  // members -- the labels are identical and a tile serves exactly one block
  // kind. The Timotheos Clip strip's display order swaps over the engine's
  // Hard=0/Open=1/Soft=2 storage UI-side (kTimotheosClipStored in
  // EffectTile.cpp); the imperator Clip and both Supply strips are identity
  // (cell == stored). Full tile only -- the compact tile hides the strips
  // (the echoBoost precedent); the node-view strip carries the selects there.
  CycleToggle clipToggle_, supplyToggle_;

  // Amp Spring only: the PREAMP voice button (Clean / Tube / FET / Germ /
  // HiFi in display order) riding the tile's y=44 band left of the MIX popup
  // (the stress8 dynPopup_ precedent -- a compact button labelled with the
  // CURRENT voice that opens a single-column ContextMenu, the gallery
  // action-sheet pattern). The param is excluded from paramsFor, so this
  // button + the node strip's Preamp column are its only controls; the
  // display order swaps over the engine's stored ints (kASPreampDisplayOrder
  // in AmpSpringRanges.h). Full tile only -- the compact tile hides it (the
  // dynPopup_ precedent); the node-view strip carries the axis there.
  juce::TextButton preAmpBtn_;
  std::unique_ptr<ContextMenu> preAmpMenu_;

  // UniMod only: the lamp-rate sub-octave toggle (0/1, same pattern) ->
  // halves the Speed knob's LFO rate.
  juce::TextButton uniDiv2Tog_;

  // UniMod only: the Fat toggle (0/1, same pattern) -> greatly strengthens
  // the effect in both modes (UniMod kBigAmpMul drive scale + kBigDryMax).
  juce::TextButton uniBigTog_;

  // Compressor only, TIGHT tiles: the character-mode cycle button that
  // replaces the mode combo (compact header has no room for the combo row);
  // clicks step to the next mode with that mode's defaults.
  juce::TextButton modeCycle_;

  // Reverb + compressor, TIGHT tiles: the per-mode TYPE cycler (a sub-model
  // within the mode -- a distinct character/law set, not a preset;
  // Reverb::numTypes / Compressor::numTypes). Sits right of the mode cycler;
  // each mode remembers its own type (block_.reverbType0..5 / block_.compType,
  // the sig-family precedent). reverb-modes.md.
  juce::TextButton typeCycle_;

  // Convolution only: the IR load control + the loaded kernel's readout
  // (name + seconds). Not a KnobScale (there's no param to write); it just
  // surfaces the session IR and offers the picker.
  juce::TextButton convIrButton_;
  juce::Label convIrLabel_;
  juce::Label convIrSeconds_;  // E-2: the engine's real length, its own line under the name
  // The picker lives between the open and its async callback (launchAsync
  // is the only launch in this JUCE build -- no showOKDialog), so it is a
  // member, guarded exactly like LocalFiles' chooser.
  std::unique_ptr<juce::FileChooser> convIrChooser_;

  // Cabinet only: the two per-slot IR load controls + readouts (name +
  // missing state). Not a KnobScale; they surface the session IRs and offer
  // the picker, exactly like the conv IR control but doubled for A/B.
  juce::TextButton cabIrButtonA_, cabIrButtonB_;
  juce::Label cabIrLabelA_, cabIrLabelB_;
  std::unique_ptr<juce::FileChooser> cabIrChooserA_, cabIrChooserB_;
  // Cabinet only, FULL tile: the Export button (blended IR -> 16-bit/48 kHz
  // WAV) sits in the face next to the two IR load buttons.
  juce::TextButton cabExportButton_;
  std::unique_ptr<juce::FileChooser> cabExportChooser_;

  // Convolution only, FULL tile: the Export button (baked kernel ->
  // bare-RIFF WAV, default 24-bit/48 kHz) sits in the header row, right
  // of the Load/Change IR button (both right of the CONVOLUTION title).
  // Compact tiles (160 px) keep the face only; Export reaches them via
  // the strip.
  juce::TextButton convExportButton_;
  bool convExporting_ = false;
  std::unique_ptr<juce::FileChooser> convExportChooser_;
  // Conv curve bands (right-click F In / F Out on the full tile): one-knob
  // popovers for convInCurve / convOutCurve (convFade scale), anchored
  // above the trigger knob (the gate-deck pattern).
  std::unique_ptr<ConvCurveBand> curveInBand_, curveOutBand_;

  // Delay only: the mode-set signature KNOB -- the mode's UNIQUE control.
  // PING/CHIP are continuous 0..100% (scales::fraction01), HEADS steps 1/2/3/4
  // and a real-Hz RATE face (scales::delayHeads / scales::modRateHz). In
  // MOD mode it carries the mode's unique RATE -- delayRateHz, stored REAL Hz
  // (0.5..30, scales::modRateHz; the classic 5 Hz = Delay::kRateDefaultHz is
  // exactly the pre-Rate law, so the stock sound is bit-identical) -- while
  // the shared Mod knob below carries the wobble's DEPTH; Mod is the only
  // mode with two signature dials (both on the full tile; the compact Mod
  // tile parks Rate behind the shared Mod, which keeps its slot rule). The
  // scale is swapped per mode in syncDelayMode; onChange resolves the
  // CURRENT mode's param + scale (sigScale_).
  Knob sigKnob_;
  const KnobScale* sigScale_ = nullptr;
  // Delay only: the SHARED Mod knob (delayMod) -- a modulation on the repeat
  // path live in EVERY mode (each mode's own law: classic vibrato on Digital/
  // Mod, a slow flutter drift on Tape, a deep spacey wobble on BBD, a mid
  // waver on MemGuy; Delay::modWobbleHz/Ms). 0 = a straight tap (bit-
  // identical to the pre-wobble read). On the full tile it sits at
  // In/Width/Mod/[unique]/Out; on the compact (4x2) tile it takes the
  // unique's slot only in Mod mode (depth is that mode's master -- 0 turns
  // the wobble off -- and the unique Rate parks behind it), else the unique
  // does and it hides.
  Knob modKnob_;
};

}  // namespace t3k::ui
