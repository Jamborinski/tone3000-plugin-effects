// Generic per-effect-kind preset persistence. A preset is a name + a param
// map (param name -> value), so the same store works for any effect kind;
// each kind supplies its own capture list + factory table (see NodeView).
#pragma once

#include <juce_core/juce_core.h>
#include <vector>

namespace t3k::presets {

// One captured control: a block param name + its value (0..1 for knobs, the
// integer mode index for the <kind>Mode param).
struct PresetValue {
  juce::String param;
  double value = 0.0;
};

// A named set of captured controls.
struct Preset {
  juce::String name;
  std::vector<PresetValue> values;
};

// Persists user presets to one JSON file per kind in the app-data root.
class Store {
public:
  static juce::File fileFor(const juce::String& kind);
  static std::vector<Preset> load(const juce::String& kind);
  static void save(const juce::String& kind, const std::vector<Preset>& presets);
};

}  // namespace t3k::presets
