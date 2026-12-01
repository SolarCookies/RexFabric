// Full editor mode (docs/content_and_classes.md, Full editor mode): RexFabric's windows laid out as a game editor's,
// docked round the game's picture the way Unreal's are:
//
//   +---------------------------------+-------------------+
//   |                                 | Outliner          |
//   | Viewport (the game's picture)   |                   |
//   |                                 +-------------------+
//   |                                 | Details           |
//   +---------------------------------+ World Settings    |
//   | Content Browser                 |                   |
//   +---------------------------------+-------------------+
//
// The Full Editor button at the top of the content browser turns it on and off at any time, and opening a world turns it
// on. While it's on, every RexFabric window docks (dragged by its title onto another), the game draws its picture inside
// the Viewport rather than over the whole window (WorldViewDecl::place), and the world tools draw and pick there. The
// Outliner, Details and World Settings show what the editor of the world being edited puts in them, and the Viewport's
// toolbar is that editor's too.

#pragma once

#include <functional>
#include <optional>

#include <imgui.h>

namespace rexfabric::ui::full_editor {

// The docked windows' ids, as their titles end ("Outliner###rexfabric_outliner").
inline constexpr const char* kContentBrowser = "rexfabric_content";
inline constexpr const char* kViewport = "rexfabric_viewport";
inline constexpr const char* kOutliner = "rexfabric_outliner";
inline constexpr const char* kDetails = "rexfabric_details";
inline constexpr const char* kWorldSettings = "rexfabric_world_settings";

bool On();
// On lays the windows out afresh; off gives the game the whole window back. The content browser closing turns it off.
void SetOn(bool on);

// Once a frame, from the content browser before its window: the dockspace over the screen with the default layout the
// first time, the Viewport window and the game's picture placed in it. Off, the picture is given back the whole window.
void BeginFrame();

// The game's picture inside the Viewport, as the world tools draw and pick over it: where it is on the screen, fitted to
// the camera's shape as the game fits it, and whether the pointer is over it, not over a window. None while full editor
// mode is off or there's no picture.
struct Picture {
  ImVec2 origin;
  ImVec2 size;
  bool hovered = false;
};
std::optional<Picture> ViewportPicture();

// The Viewport's toolbar (Save, the world tools), given by the editor of the world being edited, drawn along the
// Viewport's top each frame until that editor clears it. `owner` names who gave it.
void SetViewportTools(const void* owner, std::function<void()> draw);
void ClearViewportTools(const void* owner);

// Draws an empty Outliner, Details and World Settings when no editor drew them this frame, so the layout keeps its
// shape. From the content browser after its editors.
void EndFrame();
// An editor drew one of them this frame.
void Drew(const char* id);

}  // namespace rexfabric::ui::full_editor
