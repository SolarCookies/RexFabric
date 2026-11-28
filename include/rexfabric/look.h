// How RexFabric's windows look (docs/setup.md, Looks): the game picks one once, as it sets the UI up.
//
//   Glass    RexGlass's frosted panels, when the game installed RexGlass (rexglass::Install)
//   Unreal   the look of Unreal Engine 5's editor: dark grey panels, darker inputs, square windows with lightly
//            rounded controls, blue for what's selected, and a Blueprint style node graph
//   Custom   a look of the game's own: the game styles the UI system itself and says how node graphs are drawn
//   Plain    the UI system's own theme, untouched
//
//   rexfabric::ApplyUnrealLook(GetUI());   // instead of rexglass::Install
//   rexfabric::ApplyCustomLook(look);      // after setting GetUI().GetStyle() to the game's own
//
// Unreal sets the UI system's style (rex::ui::Style: its palette and metrics, which the system keeps applied to every
// ImGui window and overlay), so the game's own windows and the SDK's overlays take it too.

#pragma once

#include <imgui.h>

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace rexfabric {

enum class Look { kGlass, kUnreal, kCustom, kPlain };

// How a node graph is drawn outside glass: a flat canvas with its grid, each node a rounded body with a header in the
// node's color that darkens toward its right, and an edge that shows hover, selection and problems.
struct GraphLook {
  // What's behind an editor that has a graph, its panes and canvas included (clear for the window's own background, as
  // a game drawing its own window frames wants); and the canvas the graph is drawn on.
  ImVec4 backdrop{0.149f, 0.149f, 0.149f, 1.0f};
  ImVec4 canvas{0.149f, 0.149f, 0.149f, 1.0f};
  ImVec4 grid{0.0f, 0.0f, 0.0f, 0.32f};
  ImVec4 body{0.06f, 0.06f, 0.06f, 0.86f};
  ImVec4 edge{0.0f, 0.0f, 0.0f, 0.9f};
  ImVec4 hovered{0.5f, 0.5f, 0.5f, 1.0f};
  ImVec4 selected{1.0f, 0.64f, 0.1f, 1.0f};
  ImVec4 problem{1.0f, 0.3f, 0.25f, 1.0f};
  // The exec pins and the wires between them (white on a dark canvas).
  ImVec4 exec{0.94f, 0.94f, 0.94f, 1.0f};
  // The darkness a header fades to at its right, the body's color with this alpha; 0 for a header of one color.
  ImVec4 header_fade{0.06f, 0.06f, 0.06f, 0.75f};
  // The header's color: the node's, times this.
  float header_brightness = 0.72f;
  float rounding = 6.0f;
  float edge_width = 1.0f;
  // The selection rectangle dragged over the canvas.
  ImVec4 select_rect{0.0f, 0.44f, 0.88f, 0.12f};
  ImVec4 select_rect_edge{0.0f, 0.44f, 0.88f, 0.7f};
};

// How an asset's 3D viewport is drawn: a background from top to bottom, the ground's grid with its two lines through
// the origin brighter, the components' markers and their names, and the message saying why there's nothing to see.
// The defaults are the dark stage every look but a game's own has.
struct ViewportLook {
  ImVec4 background_top{0.110f, 0.122f, 0.149f, 1.0f};
  ImVec4 background_bottom{0.110f, 0.122f, 0.149f, 1.0f};
  ImVec4 grid{0.784f, 0.804f, 0.843f, 0.353f};
  ImVec4 axis{0.882f, 0.894f, 0.922f, 0.667f};
  // A component the asset inherits, one of its own, and the selected one; each marker is ringed in the outline.
  ImVec4 marker_inherited{0.588f, 0.612f, 0.667f, 0.863f};
  ImVec4 marker_own{1.0f, 0.667f, 0.235f, 0.922f};
  ImVec4 marker_selected{1.0f, 0.922f, 0.471f, 1.0f};
  ImVec4 marker_outline{0.0f, 0.0f, 0.0f, 0.784f};
  ImVec4 message{0.92f, 0.78f, 0.45f, 1.0f};
};

// A look of the game's own: how its node graphs and viewports are drawn (its colors everywhere else are the UI
// system's style, which the game sets itself).
struct CustomLook {
  GraphLook graph;
  ViewportLook viewport;
};

// The look RexFabric's windows are drawn in. Glass only while RexGlass is installed; Plain otherwise, until set.
Look CurrentLook();

// How node graphs are drawn in the look now: Unreal's Blueprint graph, or the game's own. None for glass and plain,
// which draw their own.
const GraphLook* CurrentGraphLook();

// How viewports are drawn in the look now: the game's own in its look, the dark stage in any other.
const ViewportLook& CurrentViewportLook();

// Gives the UI system the Unreal look (its style's palette and metrics, and the ImGui colors the style leaves alone)
// and draws RexFabric's windows in it. Once, on the UI thread, as the UI is set up (with CreateMenus), instead of
// installing RexGlass.
void ApplyUnrealLook(rex::ui::IUISystem& ui);

// Draws RexFabric's windows in a look of the game's own: the game has set the UI system's style (GetStyle) to its
// colors itself, and `look` says how node graphs and viewports are drawn. Colored buttons are solid fills of their
// color, as in Unreal's. Once, on the UI thread, as the UI is set up.
void ApplyCustomLook(const CustomLook& look);

}  // namespace rexfabric
