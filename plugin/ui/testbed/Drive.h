// Interaction helpers for scenario drives. Controls are located by their
// help text (the hint-bar copy every control carries), so a drive reads as
// what the user sees: click("Undo"), hover("Input level").
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "views/PluginRoot.h"

namespace t3k::ui::testbed::drive {

// Depth-first search for the first descendant matching `pred`.
juce::Component* find(juce::Component& root,
                      const std::function<bool(juce::Component&)>& pred);

// The first shown component whose help text starts with `prefix`.
juce::Component* byHelpPrefix(juce::Component& root, const juce::String& prefix);
// The first shown button with that name.
juce::Button* buttonNamed(juce::Component& root, const juce::String& name);
// The first shown text field with that placeholder.
juce::TextEditor* inputWithPlaceholder(juce::Component& root, const juce::String& placeholder);
// A field with no placeholder, by its accessible name.
juce::TextEditor* inputTitled(juce::Component& root, const juce::String& title);

// A real click moves the pointer onto the target first, so the hint bar
// shows the control's help in the shot; hover() reproduces that half.
void hover(PluginRoot& root, juce::Component& target);
// Move the pointer to a point inside the component first, for controls whose
// hint depends on where the pointer is (a meter's clip LED).
void hoverAt(PluginRoot& root, juce::Component& target, juce::Point<int> local);
// Point at whatever is under a root-space position.
void hoverPoint(PluginRoot& root, juce::Point<int> rootPos);
// The pointer is no longer over any hinted control (a modal came up under it).
void unhover(PluginRoot& root);
// Scroll an off-screen target the shortest distance into view through every
// enclosing juce::Viewport before pointing at it, as a user would have to.
void scrollIntoView(juce::Component& target);
// Synthetic press + release at the component's centre (right = context click),
// after scrollIntoView() and a pointer move onto the target; if the target
// disappears, whatever is now under the pointer gets the hover.
void click(PluginRoot& root, juce::Component& target, bool right = false);
void clickByHelp(PluginRoot& root, const juce::String& helpPrefix, bool right = false);
// A real drag: press at `source`'s centre, travel through a few intermediate
// points (so the target component's mouseDrag sees pointer movement), release
// at `dest`'s centre. Components must share a coordinate ancestor deep enough
// that the travel crosses the drag threshold (the node grid's cell drag);
// `source` receives the press AND the drag stream — its mouseDrag drives the
// ghost (see NodeCell::mouseDrag / NodeView::cellDragMove).
void dragTo(PluginRoot& root, juce::Component& source, juce::Component& dest);
// The first half of dragTo WITHOUT the release (m01463): press + travel to
// `dest`'s centre, pointer held. The grid's mid-drag indicators (clone ghost
// + drop/cascade preview) are live while the button is down; the caller
// screenshots, then releases by calling dragTo on the same source+dest (the
// press is a no-op restart, the release lands the drop).
void dragToPending(PluginRoot& root, juce::Component& source, juce::Component& dest);
// The release half of dragToPending: mouseUp at `dest`'s centre on `source`
// (lands the drop).
void releaseDrag(PluginRoot& root, juce::Component& source, juce::Component& dest);
// Type into a field (replaces its contents, fires change callbacks).
void fill(PluginRoot& root, const juce::String& placeholder, const juce::String& text);
// fill() then Return.
void submit(PluginRoot& root, const juce::String& placeholder, const juce::String& text);

// Pump the message loop.
void wait(int ms);

// Every shown, enabled control that Tab can reach (popover rows included)
// must have a screen-reader name; returns a line locating each that has
// none (class, root position, parent class). Empty = the screen passes.
juce::StringArray unnamedFocusables(juce::Component& root);

// The Settings takeover via the account menu, and its System tab.
void openSettings(PluginRoot& root);
void openSystemSettings(PluginRoot& root);
// Scroll the Settings page so the section headed `label` sits at the top.
void scrollSettingsTo(PluginRoot& root, const juce::String& label);

}  // namespace t3k::ui::testbed::drive
