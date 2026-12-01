// The entries a map edit makes, or the objects of a world made from a template (docs/content_and_classes.md, Map edits
// and Worlds), as both their editors lay them out: a list of the entries, each a tree node of its fields and values,
// and the entries in the game's world over its picture (MapEditWorld), where they're selected, moved, placed, copied
// and removed. The list is the world's outliner and each open node its details; the world view is its viewport.
//
//   Filter      the list shows only the entries whose name, class or kind holds the text
//   Place       what a click in the world makes: a class to spawn or one of the game's kinds, with the values the new
//               entry starts with (a game object's tag), set beside it before placing
//
// The editor owning it keeps the entries in its document, so its undo covers them, and says whether the world tools
// can be used (the game in the right world with a view of it).

#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "../content/assets.h"
#include "asset_editors.h"
#include "editor_parts.h"
#include "map_edit_world.h"
#include "value_widgets.h"

namespace rexfabric::ui {

class MapEntries {
 public:
  // What the entries are called in the editor: "edit" for a map edit's, "object" for a world's.
  MapEntries(EditorHost& host, std::string noun) : host_(host), noun_(std::move(noun)) {}
  ~MapEntries() { world_.Stop(); }

  MapEntries(const MapEntries&) = delete;
  MapEntries& operator=(const MapEntries&) = delete;

  // What the mod may use: the avatar classes it may spawn, the types it may pick. Again when the content changed.
  void Resolve(const ModInfo* mod);

  // The overlay over the game's picture, once a frame before the rest of the editor: entries placed, copied and
  // removed there, and the one clicked selected (its point, or its shape). `path` is the asset the entries are of;
  // `focused` says the editor's window has the keyboard.
  void DrawInWorld(std::vector<content::MapEditEntry>& entries, const std::string& path, bool focused);
  // The world tools, with `unavailable` saying why they can't be used (empty when they can), and what Place makes.
  void DrawWorldTools(const std::vector<content::MapEditEntry>& entries, const std::string& unavailable);
  // The filter and the entries, each a tree node of its fields and values, then Add Spawn. `path` is the asset the
  // world knows them by, for what it made of each while `in_world`.
  void DrawList(std::vector<content::MapEditEntry>& entries, const std::string& path, bool in_world);
  // Full editor mode's split of the list: the Outliner's filter and a row per entry to select (with a menu to copy or
  // remove it), then Add Spawn; and the Details of the one selected.
  void DrawOutliner(std::vector<content::MapEditEntry>& entries);
  void DrawDetails(std::vector<content::MapEditEntry>& entries, const std::string& path, bool in_world);
  // The world tools on, as they always are in full editor mode.
  void EditInWorld() { world_.TurnOn(); }
  // The entries' problems as the loader would find them.
  void Problems(std::vector<content::MapEditEntry>& entries, const ModInfo& mod, std::vector<EditorProblem>& problems);

  // A gizmo is being dragged: the editor keeps its history still until it's let go.
  bool held() const { return world_.held(); }
  const std::string& selected() const { return selected_; }

 private:
  RowAction DrawEntry(content::MapEditEntry& entry, size_t index, size_t count, const std::string& path, bool in_world);
  // An entry's name, kind, class and place, then its values.
  void DrawFields(content::MapEditEntry& entry);
  // What the world made of it, while the game is in it.
  void DrawWorldProblem(const content::MapEditEntry& entry, const std::string& path);
  // The properties an entry's values are of: its class's for a spawn, its kind's for a game kind.
  std::vector<content::Property> DeclaredFor(const content::MapEditEntry& entry) const;
  void DrawValues(content::MapEditEntry& entry, const std::vector<content::Property>& declared);
  bool Shown(const content::MapEditEntry& entry) const;
  std::string Named(const content::MapEditEntry& entry, size_t index) const;

  EditorHost& host_;
  std::string noun_;
  TypeChoices choices_;
  std::vector<std::string> spawnable_;  // the avatar classes the mod may spawn
  MapEditWorld world_;
  std::string selected_;  // the entry selected, by name, in the list and the world
  bool reveal_ = false;   // the selected entry was picked in the world: its node is opened and scrolled to
  std::string filter_;
  std::string place_class_;  // the class or kind Place makes
  nlohmann::json place_values_ = nlohmann::json::object();  // the values a placed entry starts with
};

}  // namespace rexfabric::ui
