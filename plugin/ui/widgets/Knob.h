// Hardware-style knob with its label slot (port of KnobControl.tsx +
// KnobInner.tsx + KnobFace.tsx). Values are normalised 0..1; a KnobScale
// maps them to units for the readout and the type-in editor.
//
// Interaction conventions (matching typical plugin UX):
// - Drag vertically to adjust; hold Shift for 8x finer control (mid-drag too).
// - The label swaps to a live value readout while dragging (debounced so a
//   quick tap never flashes it) and lingers briefly after release.
// - Double-click opens inline text entry in real units (Enter commits,
//   Escape cancels, blur commits).
// - Alt/Option-click resets to the default value (when one is declared).
// - Scroll wheel over the face adjusts it; a forward turn raises the value
//   (natural scrolling or not), one click moves what one arrow key moves,
//   Shift for 8x finer; a detented knob steps one detent per click. Inertial
//   (momentum) events are ignored. Inside a scrolling lane the burst belongs
//   to whatever was under the pointer when it began (see
//   DragScroller::claimWheelBurst); what is not the knob's goes on up.
// On a touch screen: double tap resets, tapping the label opens the editor,
// and a touch-and-hold fires onLongPress (the right-click of the platform).
// From the keyboard (Tab to the knob; a click never focuses it): arrows step
// the value (Shift: fine), Home/End go to the ends, Enter opens the type-in
// editor, Delete or Backspace resets to the default. Screen readers see a
// slider named by the label, valued in units; inside a group with an
// advanced panel (Gate, Pitch, Spread) the slider's menu action opens it.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>

#include "core/DelayedCall.h"
#include "core/Help.h"
#include "core/KnobScale.h"
#include "core/Theme.h"
#include "widgets/TextField.h"

namespace t3k::ui {

class DragScroller;  // the scrolling lane, when this knob sits in one

class Knob : public juce::Component {
public:
  // Geometry variants: the artwork is the same, only the value -> angle map
  // and where the value arc grows from differ.
  //  full:     270° sweep, 0..1 = hard-left..hard-right; arc from bottom left.
  //  bipolar:  same sweep, 0.5 = noon means zero; arc grows out of noon.
  //  panLeft:  half track, 0..0.5 = hard left..noon.
  //  panRight: mirrored half track, 0.5..1 = noon..hard right.
  enum class Variant { full, bipolar, panLeft, panRight };
  // Visual tone: primary = a section's headline knob, secondary = its
  // darker, smaller companion trims.
  enum class Thumb { primary, secondary };

  struct Options {
    juce::String label;
    int size = theme::kKnobSizePrimary;
    Thumb thumb = Thumb::primary;
    Variant variant = Variant::full;
    float min = 0.0f, max = 1.0f;
    const KnobScale* scale = &scales::percent();
    // Normalised default; enables Alt/Option-click (touch: double tap) reset.
    std::optional<float> defaultValue;
    // Detented travel: every emitted value snaps to one of `steps` evenly
    // spaced positions across min..max (whole semitones, a 3-way choice),
    // and the arrow keys move one detent at a time.
    std::optional<int> steps;
    std::optional<help::Key> help;
    // Label + readout font in px (default kLabelSize, so every existing knob
    // is unchanged). Tight tiles set this one notch smaller so adjacent
    // 38-px columns' labels (Shape/Width) stop touching.
    float labelSize = 14.0f;  // = kLabelSize; literal: it is declared after Options
    // Idle label in white instead of GRAY (pan rail section titles).
    bool labelBright = false;
    // Label above the knob instead of below (chain block trims).
    bool labelOnTop = false;
    // Armed look: the label stays brand-yellow while this knob's extra
    // settings band is open (the gate's deck, the convolver's curve bands).
    bool labelArmed = false;
  };

  // Every knob label is 14px in a 17px slot; the editor overflows that slot
  // by 2px each way, which the component's bounds include at the bottom.
  static constexpr int kLabelSize = 14;
  static constexpr int kLabelSlot = 17;  // round(14 * 1.2)
  static constexpr int kEditorOverflow = 2;
  static int heightFor(int size) {
    return size + theme::kKnobLabelGap + kLabelSlot + kEditorOverflow;
  }

  // Value members start life with the default Options (empty label,
  // primary size); the owner configures them via setScale/setLabel/setHelp
  // before showing (the effect tile's settings-grid knobs are value
  // members, so a no-arg construction point is needed).
  Knob() : Knob(Options{}) {}
  explicit Knob(Options options);
  ~Knob() override;

  int knobSize() const { return options_.size; }
  const juce::String& knobLabel() const { return options_.label; }
  // The label size the owner declared (Options::labelSize) -- the adaptive
  // row fit in the gallery tile steps DOWN from this and never rewrites it.
  float baseLabelSize() const { return options_.labelSize; }
  // Adaptive label fit (EffectTile::fitRowLabels): a crowded row whose
  // labels would intersect steps its knobs' type down together. 0 = no
  // override (the knob renders at its declared base size, exactly as it
  // always has); the setter only repaints, so an unchanged value is free.
  void setLabelFit(float px) {
    if (labelFitPx_ == px) return;
    labelFitPx_ = px;
    repaint();
  }
  float effectiveLabelSize() const {
    return labelFitPx_ > 0.0f ? labelFitPx_ : options_.labelSize;
  }
  // The knob face's bounds within this component.
  juce::Rectangle<int> faceBounds() const;

  float value() const { return value_; }
  // External update (parameter echo); ignored mid-drag.
  void setValue(float normalised);
  // Detents on or off at runtime (the pitch deck's STEP toggle). Applies to the
  // next emitted value; the owner snaps the current one if it wants to.
  void setSteps(std::optional<int> steps) { options_.steps = steps; }
  // Swap the value scale at runtime (the effect tile's Time knob switches
  // between static ms and the seven note values when sync is toggled).
  void setScale(const KnobScale* scale) { options_.scale = scale; }
  // Runtime relabel / help swap (the effect tile's Time knob switches
  // role between static ms, a note value, and the BPM/tempo readout).
  void setLabel(const juce::String& label) { options_.label = label; setTitle(label); repaint(); }
  void setHelp(std::optional<help::Key> key) {
    options_.help = key;
    setHelpText(key ? help::text(*key) : juce::String());
  }
  // Change the Alt/Option-click (double-tap) reset target at runtime (the
  // compressor's In knob adopts the current mode's default threshold).
  void setDefaultValue(std::optional<float> normalised) { options_.defaultValue = std::move(normalised); }
  // Armed (yellow label) while this knob's extra-settings band is open.
  void setArmed(bool on) {
    if (options_.labelArmed == on) return;
    options_.labelArmed = on;
    repaint();
  }
  // Switch the face theme at runtime (F In / F Out knobs + their band
  // knobs get black faces to flag the right-click/popover affordance;
  // every other knob stays the default face — m05141).
  void setThumb(Thumb t) {
    if (options_.thumb == t) return;
    options_.thumb = t;
    repaint();
  }

  // Every emitted value: drag steps, typed entries, resets.
  std::function<void(float)> onChange;
  // true on grab / false on release (the owner brackets a host gesture).
  std::function<void(bool)> onDragStateChange;
  // Extra work on reset (after writing defaultValue).
  std::function<void()> onReset;
  // Touch-and-hold on the face (500 ms, 8px slop).
  std::function<void()> onLongPress;

  // One host gesture written from outside the drag (keys, screen reader,
  // the testbed drives): emits through the same path a drag step does.
  void driveEmit(float normalised) { emit(normalised); }

  void paint(juce::Graphics& g) override;
  void resized() override;
  void parentHierarchyChanged() override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  void mouseDoubleClick(const juce::MouseEvent& e) override;
  void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
  bool keyPressed(const juce::KeyPress& key) override;
  void visibilityChanged() override;
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
  // Set from outside the drag (keys, screen reader) as one host gesture,
  // with the readout shown for a moment.
  void nudgeTo(float normalised);
  bool resetToDefault();
  // Delete / Backspace: the reset as one host gesture, announced.
  bool keyboardReset();
  void applyLive(float raw, bool fine);
  // The value applyLive would emit for `raw`; pure, so the wheel can test
  // whether an event would change anything before opening a gesture.
  float effectiveValue(float raw, bool fine) const;
  // The nearest scrolling lane, resolved in parentHierarchyChanged.
  DragScroller* scrollingScroller() const;
  void emit(float v);
  void openEditor();
  void commitEdit();
  void closeEditor();
  bool editorReturnsFocus_ = false;
  void endDrag();
  // One wheel burst is one host gesture: begin on the first event, end after
  // kWheelBurstMs of quiet (the same gap DragScroller calls a new burst).
  void beginWheelBurst();
  void endWheelBurst();
  // The nearest detent when Options::steps is set; otherwise `v` itself.
  float snapToStep(float v) const;
  void setReadoutVisible(bool show);
  void syncReadout();
  juce::Rectangle<int> labelBounds() const;

  // A label (or readout) may run this far past each side of the column.
  static constexpr int kLabelOverflow = 60;

  Options options_;
  // Runtime label-size override from the owner's adaptive row fit; 0 = off.
  float labelFitPx_ = 0.0f;
  float value_ = 0.0f;    // shown value
  float live_ = 0.0f;     // un-snapped drag accumulator
  float emitted_ = 0.0f;  // last value emitted (detent-snapped)
  bool dragging_ = false;
  // A wheel burst is a gesture too: echoes are ignored until it ends, and the
  // owner brackets one host gesture around the whole run of events.
  bool wheelActive_ = false;
  // Detented knobs: fractional notches carried between events. Double, so a
  // real notch lands exactly on a detent.
  double wheelNotch_ = 0.0;
  bool readoutVisible_ = false;
  float lastY_ = 0.0f;
  juce::Point<float> pressOrigin_;
  bool pressTravelled_ = false;
  // Touch double-tap recogniser: time and position of the previous tap.
  juce::int64 lastTapMs_ = 0;
  juce::Point<float> lastTapPos_;
  bool touchPress_ = false;
  // Whether the current accessibility handler was built with the group's
  // menu action; a reparent that changes it rebuilds the handler.
  bool handlerHasMenu_ = false;

  DelayedCall readoutTimer_, holdTimer_, wheelTimer_;
  // Only set while this knob sits inside a scrolling lane (see the wheel
  // handler). Kept as a Component pointer so Knob.h need not know
  // DragScroller; scrollingScroller() is the typed view.
  juce::Component::SafePointer<juce::Component> scrollingAncestor_;
  std::unique_ptr<TextField> editor_;
  // The readout floats in the overlay layer (see syncReadout); present while
  // it shows there, in which case the label slot here stays blank.
  class Readout;
  std::unique_ptr<Readout> readout_;
};

}  // namespace t3k::ui
