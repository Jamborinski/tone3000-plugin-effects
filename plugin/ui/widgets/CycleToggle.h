// A touch-friendly CYCLE strip (the Echo Boost Tone / Style selects): N labels
// stay visible on one shared segmented track, the selected label rides a
// brand-yellow highlight fill with the dark toggle foreground (the toggle
// on-state chrome) and the rest stay MUTED (the SegmentedText::selection()
// language), and the WHOLE strip is a SINGLE hit target -- a tap anywhere advances the selection to the
// next label (cycle semantics), so there are no tiny per-cell targets. The
// owner lays it out with preferredWidth(); a click is the only thing that
// moves the highlight, and every external resync goes through setSelected().
// Reusable for any N-way cycling select whose stored param is a 0..N-1 detent.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

#include "widgets/Clickable.h"

namespace t3k::ui {

class CycleToggle : public Clickable {
 public:
  // `labels` are the cells, left to right. `fontPx` / `cellPadX` size the
  // track: the house chip defaults are 12 px mono / 4 px side padding (the
  // SegmentedText metrics); a dense header band passes smaller values (the
  // Echo Boost row uses 10 / 2 so three controls fit the 224 px tile).
  CycleToggle(std::vector<juce::String> labels, float fontPx = 12, int cellPadX = 4);

  // Resync the highlight from the block WITHOUT firing onCycle (the tile's
  // setBlock path). Out-of-range indices are ignored.
  void setSelected(int index);
  int selected() const { return selected_; }
  int cellCount() const { return static_cast<int>(labels_.size()); }
  // The cell labels, left to right (the owner reads these back for its
  // screen-reader names instead of repeating the strings).
  const std::vector<juce::String>& labels() const { return labels_; }

  // Fired after a click advances the selection; carries the NEW cell index.
  std::function<void(int index)> onCycle;

  // Content width for the owner's layout (track + N uniform-width cells).
  int preferredWidth() const;

  // The uniform cell width every cell renders at (the WIDEST label's
  // rendered mono width + both side paddings): the highlight box is the
  // same size on every detent, so cycling never makes the track jump.
  float cellWidth() const { return cellW_; }

  void paintButton(juce::Graphics& g, bool shouldDrawAsHighlighted,
                   bool shouldDrawAsDown) override;

 private:
  std::vector<juce::String> labels_;
  const float fontPx_;
  const int cellPadX_;
  const float cellW_;  // uniform: widest label + 2 * cellPadX_
  int selected_ = 0;
};

}  // namespace t3k::ui