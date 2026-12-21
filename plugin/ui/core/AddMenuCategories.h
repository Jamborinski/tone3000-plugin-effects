// The 7-category effect add menu — the SINGLE table both add menus build
// from: the gallery's AddTile "+" menu (views/gallery/AddTile.cpp) and the
// node view's empty-slot menu (views/nodeview/NodeView.cpp). Each category
// is a submenu; its kinds are in menu order. Adding an effect = add its kind
// to one of these categories (Utility, Delays, Reverb, Modulation,
// Dynamics, Drive, Amp); a kind missing from every category is not addable
// from either menu. Row icons are NOT here: both menus render a leaf through
// nodeKindIcon() (core/AudioIcon.h), the same artwork the node square shows
// for the kind it creates.
#pragma once

#include <juce_core/juce_core.h>

#include <vector>

#include "Help.h"

namespace t3k::ui {

struct EffectKindMenuEntry {
  const char* kind;
  help::Key help;
};

struct EffectMenuCategory {
  const char* label;
  help::Key help;
  std::vector<EffectKindMenuEntry> kinds;
};

inline const std::vector<EffectMenuCategory>& effectMenuCategories() {
  static const std::vector<EffectMenuCategory> categories{
      {"Utility", help::Key::addEffectsCatUtility,
       {{"wave", help::Key::addEffectWaveGen},
        {"volume", help::Key::addEffectVolume}}},
      {"Delays", help::Key::addEffectsCatDelays,
       {{"delay", help::Key::addEffectDelay},
        // Studio Delay reuses the delay copy (a delay block with a
        // 17-mode modelled engine; no dedicated hint line).
        {"studioDelay", help::Key::addEffectDelay},
        {"bbdDelay", help::Key::addEffectBbdDelay},
        {"tapeEcho", help::Key::addEffectTapeEcho},
        {"rackDelay", help::Key::addEffectRackDelay},
        {"eptape", help::Key::addEffectEpTape}}},
      {"Reverb", help::Key::addEffectsCatReverb,
       {{"reverb", help::Key::addEffectReverb},
        {"springReverb", help::Key::addEffectSpringReverb},
        {"ampspring", help::Key::addEffectAmpSpring},
        {"oceanReverb", help::Key::addEffectOceanReverb},
        {"convolution", help::Key::addEffectConvolution},
        {"retroreverb", help::Key::addEffectRetroReverb},
        {"rackreverb", help::Key::addEffectRackReverb},
        {"studioreverb", help::Key::addEffectStudioReverb}}},
      {"Modulation", help::Key::addEffectsCatModulation,
       {{"chorus", help::Key::addEffectChorus},
        {"tremolo", help::Key::addEffectTremolo},
        {"ampTremolo", help::Key::addEffectTremolo},  // reuses the Tremolo add-help (no dedicated copy yet)
        {"juneChorus", help::Key::addEffectJuneChorus},
        {"bbdChorus", help::Key::addEffectBbdChorus},
        {"c1Chorus", help::Key::addEffectC1Chorus},
        {"studioChorus", help::Key::addEffectStudioChorus},
        {"uniMod", help::Key::addEffectUniMod},
        {"vibrato", help::Key::addEffectVibrato},
        {"phaser", help::Key::addEffectPhaser},
        {"autowah", help::Key::addEffectAutoWah}}},
      {"Dynamics", help::Key::addEffectsCatDynamics,
       {{"compressor", help::Key::addEffectCompressor},
        {"fetCompressor", help::Key::addEffectFetCompressor},
        {"studioCompressor", help::Key::addEffectStudioCompressor},
        {"stress8", help::Key::addEffectStress8}}},
      {"Drive", help::Key::addEffectsCatDrive,
       {{"overdrive", help::Key::addEffectOverdrive}, {"imperator", help::Key::addEffectImperator}, {"timotheos", help::Key::addEffectTimotheos}, {"echoBoost", help::Key::addEffectEchoBoost}}},
      {"Amp", help::Key::addEffectsCatAmp,
       {{"namamp", help::Key::addEffectNamAmp},
        {"cabinet", help::Key::addEffectCabinet}}},
  };
  return categories;
}

// The flattened palette in category order — the node view model's palette
// (one list, so the model and both menus can never drift apart).
inline std::vector<juce::String> allEffectKinds() {
  std::vector<juce::String> out;
  for (const auto& cat : effectMenuCategories())
    for (const auto& k : cat.kinds) out.push_back(k.kind);
  return out;
}

}  // namespace t3k::ui
