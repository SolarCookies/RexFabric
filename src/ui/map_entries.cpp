#include "map_entries.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>

#include <imgui.h>

#include "../content/classes.h"
#include "../content/map_edits.h"
#include "../content/types.h"
#include "../content/values.h"
#include "../mods.h"
#include "glass.h"
#include "widgets.h"

namespace rexfabric::ui {

namespace {

using content::MapEditEntry;
using content::Property;

// How far a copied entry is put from the one it copies, along the world's x.
constexpr double kDuplicateOffset = 2.0;

std::string Lower(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower;
}

bool Same(std::string_view a, std::string_view b) { return Lower(a) == Lower(b); }

// The key of an object a name has, ignoring case; empty for none.
std::string KeyOf(const nlohmann::json& object, std::string_view name) {
  for (const auto& [key, value] : object.items()) {
    if (Same(key, name)) return key;
  }
  return {};
}

std::string Capitalised(std::string text) {
  if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
  return text;
}

bool Taken(const std::vector<MapEditEntry>& entries, const std::string& name) {
  return std::any_of(entries.begin(), entries.end(), [&name](const MapEditEntry& entry) { return Same(entry.name, name); });
}

// What an entry is, as the Outliner files it: the class a spawn spawns, or its kind.
std::string WhatOf(const MapEditEntry& entry) { return entry.kind == content::kSpawnEdit ? entry.spawn : entry.kind; }

// The Outliner's folder of a kind or class: its path's last part ("Avatar" for "TiP/Marker/Avatar").
std::string FolderOf(const std::string& what) {
  const size_t slash = what.rfind('/');
  return slash == std::string::npos ? what : what.substr(slash + 1);
}

// The most entries a folder has and still starts open; a template's hundreds of spawn points start closed.
constexpr size_t kOpenFolderSize = 24;

}  // namespace

void MapEntries::Resolve(const ModInfo* mod) {
  choices_ = mod ? host_.Choices(mod->folder) : TypeChoices{};
  spawnable_ = mod ? content::AvatarClassPaths(mod->folder) : std::vector<std::string>{};
}

std::vector<Property> MapEntries::DeclaredFor(const MapEditEntry& entry) const {
  if (entry.kind == content::kSpawnEdit) return entry.spawn.empty() ? std::vector<Property>{} : content::InheritedProperties(host_.model().mods(), entry.spawn);
  const std::shared_ptr<const content::MapEditKind> kind = content::FindMapEditKind(entry.kind);
  return kind ? kind->properties : std::vector<Property>{};
}

std::string MapEntries::Named(const MapEditEntry& entry, size_t index) const {
  return Capitalised(noun_) + " " + (entry.name.empty() ? std::to_string(index + 1) : entry.name);
}

bool MapEntries::Shown(const MapEditEntry& entry) const {
  if (filter_.empty()) return true;
  const std::string wanted = Lower(filter_);
  for (const std::string* text : {&entry.name, &entry.spawn, &entry.kind}) {
    if (Lower(*text).find(wanted) != std::string::npos) return true;
  }
  // A game object by what it is: its tag.
  for (const auto& [key, value] : entry.values.items()) {
    if (value.is_string() && Lower(value.get<std::string>()).find(wanted) != std::string::npos) return true;
  }
  return false;
}

void MapEntries::DrawInWorld(std::vector<MapEditEntry>& entries, const std::string& path, bool focused) {
  const std::string before = selected_;
  const MapEditWorld::Result result = world_.Draw(entries, path, selected_, focused);
  const auto taken = [&entries](const std::string& name) { return Taken(entries, name); };
  if (result.place_at && !place_class_.empty()) {
    // A kind of the game's, or else a class to spawn, with the values set for placing.
    const bool kind = content::FindMapEditKind(place_class_) != nullptr;
    MapEditEntry entry{.name = FreeName(std::string(content::NameOf(place_class_)), taken), .kind = kind ? place_class_ : std::string(content::kSpawnEdit), .spawn = kind ? std::string() : place_class_, .values = place_values_};
    for (int i = 0; i < 3; ++i) entry.transform.position[i] = std::round((*result.place_at)[i] * 10000.0) / 10000.0 + 0.0;
    entries.push_back(std::move(entry));
    selected_ = entries.back().name;
  }
  const auto chosen = std::find_if(entries.begin(), entries.end(), [this](const MapEditEntry& entry) { return entry.name == selected_; });
  if (result.duplicate && chosen != entries.end()) {
    // A copy beside it, a step along the world's x, so it's seen apart.
    MapEditEntry copy = *chosen;
    copy.name = FreeName(chosen->name, taken);
    copy.transform.position[0] += kDuplicateOffset;
    selected_ = copy.name;
    entries.insert(chosen + 1, std::move(copy));
  } else if (result.remove && chosen != entries.end()) {
    entries.erase(chosen);
    selected_.clear();
  }
  // Picked in the world (a marker clicked, an entry placed): its node is shown.
  if (selected_ != before) reveal_ = true;
}

void MapEntries::DrawWorldTools(const std::vector<MapEditEntry>& entries, const std::string& unavailable) {
  const bool has_selected = std::any_of(entries.begin(), entries.end(), [this](const MapEditEntry& entry) { return entry.name == selected_; });
  world_.DrawToolbar(unavailable.empty(), unavailable, has_selected);
  if (!world_.placing()) return;
  // What Place makes: a spawn of one of the classes the mod may use, or one of the game's kinds with a place, at first
  // the selected entry's, with its values.
  std::vector<std::string> placeable = spawnable_;
  for (const std::string& path : content::MapEditKindPaths()) {
    if (const auto kind = content::FindMapEditKind(path); kind && kind->transform) placeable.push_back(path);
  }
  if (place_class_.empty() || std::none_of(placeable.begin(), placeable.end(), [this](const std::string& path) { return Same(path, place_class_); })) {
    const auto chosen = std::find_if(entries.begin(), entries.end(), [this](const MapEditEntry& entry) { return entry.name == selected_; });
    const std::string from_selected = chosen == entries.end() ? std::string() : chosen->kind == content::kSpawnEdit ? chosen->spawn : chosen->kind;
    place_class_ = !from_selected.empty() ? from_selected : placeable.empty() ? std::string() : placeable.front();
    place_values_ = chosen != entries.end() && !from_selected.empty() ? chosen->values : nlohmann::json::object();
  }
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Places");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * kNameColumn * 1.5f);
  const std::string before = place_class_;
  PathCombo("##place_class", place_class_.empty() ? "Pick a class or kind" : place_class_.c_str(), place_class_, placeable, nullptr);
  ImGui::SetItemTooltip("What a click in the world makes: a spawn of an avatar class, or one of the game's kinds");
  if (!Same(before, place_class_)) place_values_ = nlohmann::json::object();
  // The values the next one placed starts with: a game object's tag, a spawn's own values.
  const MapEditEntry kind_of{.kind = content::FindMapEditKind(place_class_) ? place_class_ : std::string(content::kSpawnEdit), .spawn = place_class_};
  DrawSetValues("##place_values", DeclaredFor(kind_of), place_values_, host_, choices_);
}

void MapEntries::DrawList(std::vector<MapEditEntry>& entries, const std::string& path, bool in_world) {
  ImGui::SetNextItemWidth(-FLT_MIN);
  widgets::InputString("##filter", filter_, 0, ("Filter the " + noun_ + "s").c_str());
  size_t acted = 0;
  RowAction action = RowAction::kNone;
  size_t shown = 0;
  for (size_t i = 0; i < entries.size(); ++i) {
    if (!Shown(entries[i]) && entries[i].name != selected_) continue;
    ++shown;
    ImGui::PushID(static_cast<int>(i));
    if (const RowAction pressed = DrawEntry(entries[i], i, entries.size(), path, in_world); pressed != RowAction::kNone) {
      action = pressed;
      acted = i;
    }
    ImGui::PopID();
  }
  ApplyRowAction(action, acted, entries);
  if (entries.empty()) ImGui::TextDisabled("No %ss yet", noun_.c_str());
  else if (shown == 0) ImGui::TextDisabled("No %s matches the filter", noun_.c_str());
  if (glass::Button("Add Spawn", glass::kCreate)) {
    entries.push_back({.name = FreeName("New" + Capitalised(noun_), [&entries](const std::string& name) { return Taken(entries, name); }), .spawn = spawnable_.empty() ? std::string() : spawnable_.front()});
    selected_ = entries.back().name;
  }
  ImGui::SetItemTooltip("An avatar of one of the classes the mod may spawn, placed in the world");
}

RowAction MapEntries::DrawEntry(MapEditEntry& entry, size_t index, size_t count, const std::string& path, bool in_world) {
  const bool spawn = entry.kind == content::kSpawnEdit;
  const std::shared_ptr<const content::MapEditKind> kind = spawn ? nullptr : content::FindMapEditKind(entry.kind);
  const std::string label = spawn ? entry.name + " (spawns " + (entry.spawn.empty() ? std::string("nothing") : entry.spawn) + ")" : entry.name + " (" + entry.kind + ")";
  const bool is_selected = entry.name == selected_;
  if (is_selected && reveal_) ImGui::SetNextItemOpen(true);
  const bool open = ImGui::TreeNodeEx("##entry", ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | (is_selected ? ImGuiTreeNodeFlags_Selected : 0), "%s", label.c_str());
  if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) selected_ = entry.name;
  if (is_selected && reveal_) {
    ImGui::SetScrollHereY();
    reveal_ = false;
  }
  if (kind && !kind->help.empty()) ImGui::SetItemTooltip("%s", kind->help.c_str());
  ImGui::SameLine();
  const RowAction action = RowButtons(index, count);
  if (in_world) DrawWorldProblem(entry, path);
  if (!open) return action;
  DrawFields(entry);
  ImGui::TreePop();
  return action;
}

void MapEntries::DrawWorldProblem(const MapEditEntry& entry, const std::string& path) {
  if (const std::string problem = content::MapEditProblem(path, entry.name); !problem.empty()) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(widgets::kErrorColor, "In the world: %s", problem.c_str());
    ImGui::PopTextWrapPos();
  }
}

void MapEntries::DrawOutliner(std::vector<MapEditEntry>& entries) {
  ImGui::SetNextItemWidth(-FLT_MIN);
  widgets::InputString("##filter", filter_, 0, ("Filter the " + noun_ + "s").c_str());
  const auto taken = [&entries](const std::string& name) { return Taken(entries, name); };
  std::optional<size_t> remove, copy;
  // The entries shown, in a folder for each kind or class, the folders in the order their first entries come.
  std::vector<std::pair<std::string, std::vector<size_t>>> folders;
  for (size_t i = 0; i < entries.size(); ++i) {
    if (!Shown(entries[i]) && entries[i].name != selected_) continue;
    const std::string folder = FolderOf(WhatOf(entries[i]));
    auto found = std::find_if(folders.begin(), folders.end(), [&folder](const auto& known) { return known.first == folder; });
    if (found == folders.end()) found = folders.insert(folders.end(), {folder, {}});
    found->second.push_back(i);
  }
  ImGui::BeginChild("##rows", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing()));
  for (const auto& [folder, rows] : folders) {
    const bool holds_selected = std::any_of(rows.begin(), rows.end(), [&](size_t i) { return entries[i].name == selected_; });
    // Open to show what's picked or filtered for; else open at first unless it's one of a template's long folders.
    if ((holds_selected && reveal_) || !filter_.empty()) ImGui::SetNextItemOpen(true);
    else ImGui::SetNextItemOpen(rows.size() <= kOpenFolderSize, ImGuiCond_Once);
    const std::string label = (folder.empty() ? std::string("(nothing)") : folder) + " (" + std::to_string(rows.size()) + ")###" + folder;
    if (!ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) continue;
    for (const size_t i : rows) {
      const MapEditEntry& entry = entries[i];
      ImGui::PushID(static_cast<int>(i));
      const bool is_selected = entry.name == selected_;
      if (ImGui::Selectable(entry.name.c_str(), is_selected)) selected_ = entry.name;
      if (is_selected && reveal_) {
        ImGui::SetScrollHereY();
        reveal_ = false;
      }
      ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.5f);
      ImGui::TextDisabled("%s", WhatOf(entry).c_str());
      if (ImGui::BeginPopupContextItem("##row")) {
        selected_ = entry.name;
        if (ImGui::MenuItem("Duplicate", "Ctrl+D")) copy = i;
        if (ImGui::MenuItem("Remove", "Delete")) remove = i;
        ImGui::EndPopup();
      }
      ImGui::PopID();
    }
    ImGui::TreePop();
  }
  if (entries.empty()) ImGui::TextDisabled("No %ss yet: place one in the Viewport", noun_.c_str());
  else if (folders.empty()) ImGui::TextDisabled("No %s matches the filter", noun_.c_str());
  ImGui::EndChild();
  if (copy) {
    MapEditEntry twin = entries[*copy];
    twin.name = FreeName(twin.name, taken);
    twin.transform.position[0] += kDuplicateOffset;
    selected_ = twin.name;
    entries.insert(entries.begin() + static_cast<ptrdiff_t>(*copy) + 1, std::move(twin));
  } else if (remove) {
    entries.erase(entries.begin() + static_cast<ptrdiff_t>(*remove));
    selected_.clear();
  }
  if (glass::Button("Add Spawn", glass::kCreate)) {
    entries.push_back({.name = FreeName("New" + Capitalised(noun_), taken), .spawn = spawnable_.empty() ? std::string() : spawnable_.front()});
    selected_ = entries.back().name;
  }
  ImGui::SetItemTooltip("An avatar of one of the classes the mod may spawn, placed in the world");
}

void MapEntries::DrawDetails(std::vector<MapEditEntry>& entries, const std::string& path, bool in_world) {
  const auto chosen = std::find_if(entries.begin(), entries.end(), [this](const MapEditEntry& entry) { return entry.name == selected_; });
  if (chosen == entries.end()) {
    ImGui::TextDisabled("Select a %s in the Outliner or the Viewport.", noun_.c_str());
    return;
  }
  if (in_world) DrawWorldProblem(*chosen, path);
  DrawFields(*chosen);
}

void MapEntries::DrawFields(MapEditEntry& entry) {
  const bool spawn = entry.kind == content::kSpawnEdit;
  const std::shared_ptr<const content::MapEditKind> kind = spawn ? nullptr : content::FindMapEditKind(entry.kind);
  if (BeginLabelTable("##fields")) {
    LabelRow("Name");
    widgets::InputString("##name", entry.name);
    LabelRow("Kind");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##kind", entry.kind.c_str())) {
      std::vector<std::string> kinds{std::string(content::kSpawnEdit)};
      for (const std::string& kind_path : content::MapEditKindPaths()) kinds.push_back(kind_path);
      for (const std::string& kind_path : kinds) {
        if (ImGui::Selectable(kind_path.c_str(), Same(kind_path, entry.kind)) && !Same(kind_path, entry.kind)) {
          // Another kind's values would only be problems.
          entry.kind = kind_path;
          entry.values = nlohmann::json::object();
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Spawn places an avatar of a class; the game's own kinds place or change what the game has");
    if (spawn) {
      LabelRow("Class");
      PathCombo("##class", entry.spawn.empty() ? "Pick a class" : entry.spawn.c_str(), entry.spawn, spawnable_, nullptr);
      ImGui::SetItemTooltip("The avatar class it spawns: one the mod may use, with a backing");
    }
    if (spawn || (kind && kind->transform)) {
      LabelRow("Position");
      ImGui::DragScalarN("##position", ImGuiDataType_Double, entry.transform.position.data(), 3, kTransformDragSpeed);
      ImGui::SetItemTooltip("Where it is in the world, in the game's units and axes, y up");
      LabelRow("Rotation");
      ImGui::DragScalarN("##rotation", ImGuiDataType_Double, entry.transform.rotation.data(), 3, 1.0f);
      ImGui::SetItemTooltip("Pitch, yaw and roll, in degrees");
      LabelRow("Scale");
      ImGui::DragScalarN("##scale", ImGuiDataType_Double, entry.transform.scale.data(), 3, kTransformDragSpeed);
    }
    ImGui::EndTable();
  }
  DrawValues(entry, DeclaredFor(entry));
}

// Each property with the value this entry gives it, in blue with a reset when it sets one: a spawn's set on its avatar
// alone, over its class's; a kind's over the kind's default.
void MapEntries::DrawValues(MapEditEntry& entry, const std::vector<Property>& declared) {
  if (declared.empty() || !ImGui::BeginTable("##values", 3, ImGuiTableFlags_SizingFixedFit)) return;
  ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * kNameColumn);
  ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed);
  for (const Property& property : declared) {
    ImGui::PushID(property.name.c_str());
    const std::string key = KeyOf(entry.values, property.name);
    nlohmann::json value = key.empty() ? property.value : entry.values[key];
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (key.empty()) ImGui::TextUnformatted(property.name.c_str());
    else ImGui::TextColored(kOverriddenColor, "%s", property.name.c_str());
    ImGui::SetItemTooltip("%s%s%s, %s", property.help.c_str(), property.help.empty() ? "" : "\n", content::Describe(property.type).c_str(), key.empty() ? (entry.kind == content::kSpawnEdit ? "as its class has it" : "the default") : "set here");
    ImGui::TableNextColumn();
    if (ValueField("##value", property.type, value, host_.Types(), choices_)) entry.values[key.empty() ? property.name : key] = value;
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(key.empty());
    if (glass::SmallButton("Reset")) entry.values.erase(key);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(entry.kind == content::kSpawnEdit ? "Back to its class's value" : "Back to the default");
    ImGui::PopID();
  }
  ImGui::EndTable();
}

// Each frame, over every entry: a world can hold thousands (a level's markers and its backdrop's pieces), so names are
// looked up in a set and each kind's properties are found once.
void MapEntries::Problems(std::vector<MapEditEntry>& entries, const ModInfo& mod, std::vector<EditorProblem>& problems) {
  std::set<std::string> names;
  std::map<std::string, std::vector<Property>> declared_of;  // by kind, or by class for a spawn
  for (size_t i = 0; i < entries.size(); ++i) {
    MapEditEntry& entry = entries[i];
    const std::string what = Named(entry, i);
    if (std::string why; !content::ValidName(entry.name, &why)) problems.push_back({what + ": " + why});
    if (!names.insert(Lower(entry.name)).second) problems.push_back({what + ": the name is taken by one above it"});
    if (entry.kind == content::kSpawnEdit) {
      if (entry.spawn.empty()) {
        problems.push_back({what + ": it spawns no class"});
        continue;
      }
      if (!content::FindClass(entry.spawn) && content::ClassChain(host_.model().mods(), entry.spawn).empty()) problems.push_back({what + ": there's no class " + entry.spawn});
      else if (std::none_of(spawnable_.begin(), spawnable_.end(), [&entry](const std::string& path) { return Same(path, entry.spawn); })) problems.push_back({what + ": " + entry.spawn + " isn't an avatar class (nothing gives it a backing), or it's a mod's this one doesn't depend on"});
      if (auto problem = DependencyProblem(host_, mod, entry.spawn, what + "'s class")) problems.push_back(std::move(*problem));
    }
    const std::string declares = entry.kind == content::kSpawnEdit ? "spawns " + Lower(entry.spawn) : Lower(entry.kind);
    auto known = declared_of.find(declares);
    if (known == declared_of.end()) {
      if (entry.kind != content::kSpawnEdit && !content::FindMapEditKind(entry.kind)) {
        problems.push_back({what + ": the game has no kind " + entry.kind});
        continue;
      }
      known = declared_of.emplace(declares, DeclaredFor(entry)).first;
    }
    // Values for properties it has, each of their types.
    const std::vector<Property>& declared = known->second;
    for (const auto& [name, value] : entry.values.items()) {
      const auto found = std::find_if(declared.begin(), declared.end(), [&name](const Property& property) { return Same(property.name, name); });
      if (found == declared.end()) {
        problems.push_back({what + " sets " + name + ", which it has no property of", "Remove it", [&entry, key = name] { entry.values.erase(key); }});
        continue;
      }
      nlohmann::json kept;
      if (std::string why; !content::FitValue(host_.Types(), found->type, value, &kept, &why)) problems.push_back({what + ", " + name + ": " + why});
    }
  }
}

}  // namespace rexfabric::ui
