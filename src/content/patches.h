// Avatar patches (docs/content_and_classes.md, Avatar patches): the targets the game declares (rexfabric/content.h,
// PatchTargetDecl), the enabled mods' patches as they were loaded, and the game's objects it said are in the world.
//
// On RexFabric's tick, each object not yet adopted is adopted by every loaded patch of its target's kind naming one of
// its keys: an avatar of the target's game class (avatars.h, AdoptAvatar) with the patch's components, one per patch.
// Its backing is the target's: `where` is the target's own, nothing is made, and removing the avatar leaves the object
// be. When the object leaves, its avatars go; when the patches load again, every object is adopted again as they say.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rexfabric/content.h>

#include "../mods.h"

namespace rexfabric::content {

// A target the game declared, for the patch editor: its help, its game class and every key there is. None for a kind
// it didn't declare. Any thread.
struct PatchTargetView {
  std::string kind;
  std::string help;
  std::string for_class;
  std::vector<std::string> keys;
  std::function<AssetViewportScene(const std::vector<std::string>& keys)> preview;  // the patch editor's viewport, unset for none
  std::optional<ViewportFraming> thumbnail;                                      // its patches' thumbnails, unset for the icon
  std::function<AssetViewportScene(const std::vector<std::string>& keys)> thumbnail_preview;
};
std::optional<PatchTargetView> FindPatchTarget(std::string_view kind);

// Reads the patches of the enabled mods, in load order, after their classes are loaded; every object is adopted again
// on the next tick.
void LoadPatches(const std::vector<ModInfo>& mods);

// Adopts the objects that came and releases what went. On the thread RexFabric ticks on, before the avatars tick.
void TickPatches();

}  // namespace rexfabric::content
