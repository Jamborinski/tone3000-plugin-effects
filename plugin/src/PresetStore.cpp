#include "PresetStore.h"

#include "AppData.h"

namespace t3k::presets {

juce::File Store::fileFor(const juce::String& kind) {
  return t3k::appdata::root().getChildFile(kind + "Presets.json");
}

std::vector<Preset> Store::load(const juce::String& kind) {
  std::vector<Preset> out;
  auto f = fileFor(kind);
  if (!f.existsAsFile()) return out;
  auto json = juce::JSON::parse(f.loadFileAsString());
  auto arr = json.getArray();
  if (arr == nullptr) return out;
  for (const auto& el : *arr) {
    auto* obj = el.getDynamicObject();
    if (obj == nullptr) continue;
    Preset p;
    p.name = obj->getProperty("name");
    auto vals = obj->getProperty("values").getArray();
    if (vals != nullptr) {
      for (const auto& v : *vals) {
        auto* vo = v.getDynamicObject();
        if (vo == nullptr) continue;
        PresetValue pv;
        pv.param = vo->getProperty("p");
        pv.value = static_cast<double>(vo->getProperty("v"));
        p.values.push_back(pv);
      }
    }
    out.push_back(std::move(p));
  }
  return out;
}

void Store::save(const juce::String& kind, const std::vector<Preset>& presets) {
  juce::Array<juce::var> arr;
  for (const auto& p : presets) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("name", p.name);
    juce::Array<juce::var> vals;
    for (const auto& v : p.values) {
      auto* vo = new juce::DynamicObject();
      vo->setProperty("p", v.param);
      vo->setProperty("v", v.value);
      vals.add(vo);
    }
    obj->setProperty("values", juce::var(vals));
    arr.add(obj);
  }
  auto f = fileFor(kind);
  f.getParentDirectory().createDirectory();
  f.replaceWithText(juce::JSON::toString(juce::var(arr)));
}

}  // namespace t3k::presets
