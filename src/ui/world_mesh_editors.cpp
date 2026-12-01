#include "world_mesh_editors.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>

#include <imgui.h>
#include <nlohmann/json.hpp>

#include "../content/map_edits.h"
#include "../content/types.h"
#include "../content/world_view.h"
#include "editor_parts.h"
#include "file_picker.h"
#include "glass.h"
#include "full_editor.h"
#include "map_entries.h"
#include "value_widgets.h"
#include "widgets.h"

namespace rexfabric::ui {

namespace {

bool Same(std::string_view a, std::string_view b) { return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); }); }

// What a binary glTF holds, from its JSON chunk alone (the header, then the chunk's length and type).
struct ModelSummary {
  bool read = false;
  size_t nodes = 0;
  size_t meshes = 0;
  size_t parts = 0;  // primitives
  size_t materials = 0;
  size_t images = 0;
  uintmax_t bytes = 0;
};

ModelSummary Summarise(const std::filesystem::path& file) {
  constexpr uint32_t kGlbMagic = 0x46546C67;  // "glTF"
  constexpr uint32_t kJsonChunk = 0x4E4F534A;  // "JSON"
  ModelSummary summary;
  std::error_code error;
  summary.bytes = std::filesystem::file_size(file, error);
  std::ifstream in(file, std::ios::binary);
  uint32_t header[5] = {};
  if (!in.read(reinterpret_cast<char*>(header), sizeof(header)) || header[0] != kGlbMagic || header[4] != kJsonChunk) return summary;
  std::string text(header[3], '\0');
  if (!in.read(text.data(), std::streamsize(text.size()))) return summary;
  const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
  if (!json.is_object()) return summary;
  const auto count = [&json](const char* key) { return json.contains(key) && json[key].is_array() ? json[key].size() : size_t(0); };
  summary.read = true;
  summary.nodes = count("nodes");
  summary.meshes = count("meshes");
  summary.materials = count("materials");
  summary.images = count("images");
  for (const nlohmann::json& mesh : json.value("meshes", nlohmann::json::array())) summary.parts += mesh.value("primitives", nlohmann::json::array()).size();
  return summary;
}

class MeshEditor final : public DocumentEditor<content::MeshAsset> {
 public:
  MeshEditor(EditorHost& host, std::string path, content::MeshAsset asset) : DocumentEditor(host, std::move(path), std::move(asset)) {}

  bool Save() override {
    const std::optional<std::filesystem::path> file = File();
    std::string error;
    if (!file || !content::WriteMeshAsset(*file, document_, &error)) {
      if (file) SetStatus(error, true);
      return false;
    }
    MarkSaved();
    host_.Saved(path_);
    SavedStatus(false);
    return true;
  }

 protected:
  std::string Title() const override { return std::string(content::NameOf(path_)) + " (mesh)"; }

  void DrawContents() override {
    TakePicked();
    DrawToolbar(CanUndo(), CanRedo());
    const std::optional<std::filesystem::path> file = File();
    const std::filesystem::path model = file ? content::MeshModelFile(*file) : std::filesystem::path();
    if (model != summarised_) {
      summarised_ = model;
      summary_ = model.empty() ? ModelSummary{} : Summarise(model);
    }
    if (BeginLabelTable("##mesh")) {
      LabelRow("Help");
      widgets::InputString("##help", document_.help, 0, "What it's for");
      LabelRow("Model");
      ImGui::AlignTextToFramePadding();
      if (model.empty()) ImGui::TextColored(widgets::kErrorColor, "There's no model beside it");
      else if (!summary_.read) ImGui::TextColored(widgets::kErrorColor, "%s isn't a binary glTF RexFabric can read", model.filename().string().c_str());
      else ImGui::Text("%s, %.1f MB", model.filename().string().c_str(), double(summary_.bytes) / (1024.0 * 1024.0));
      ImGui::SameLine();
      ImGui::BeginDisabled(picking_);
      if (glass::SmallButton("Replace...")) {
        picking_ = true;
        file_picker::Choose(file_picker::Files::kMeshes, [picked = picked_](std::optional<std::filesystem::path> chosen, std::string error) {
          std::lock_guard lock(picked->mutex);
          picked->done = true;
          picked->file = std::move(chosen);
          picked->error = std::move(error);
        });
      }
      ImGui::EndDisabled();
      ImGui::SetItemTooltip("Takes another model in its place, at once: whatever shows it shows the new one once it's loaded again");
      if (summary_.read) {
        LabelRow("Holds");
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%zu nodes, %zu meshes of %zu parts, %zu materials, %zu textures", summary_.nodes, summary_.meshes, summary_.parts, summary_.materials, summary_.images);
      }
      ImGui::EndTable();
    }
    Remember();
  }

 private:
  // The Open dialog's answer, written on its thread.
  struct Picked {
    std::mutex mutex;
    bool done = false;
    std::optional<std::filesystem::path> file;
    std::string error;
  };

  // A new model is taken in at once: it's a file beside the asset, not part of what Save writes.
  void TakePicked() {
    std::optional<std::filesystem::path> picked;
    std::string error;
    {
      std::lock_guard lock(picked_->mutex);
      if (!picked_->done) return;
      picked_->done = false;
      picked = std::move(picked_->file);
      error = std::move(picked_->error);
    }
    picking_ = false;
    if (!error.empty()) SetStatus(error, true);
    const std::optional<std::filesystem::path> file = picked ? File() : std::nullopt;
    if (!file) return;
    if (!content::SetMeshModel(*file, *picked, &error)) {
      SetStatus(error, true);
      return;
    }
    summarised_.clear();
    host_.Saved(path_);
    SetStatus("Took in " + picked->filename().string());
  }

  std::shared_ptr<Picked> picked_ = std::make_shared<Picked>();
  bool picking_ = false;
  std::filesystem::path summarised_;
  ModelSummary summary_;
};

// A world: built on a base, or made from a template with objects of its own (docs/content_and_classes.md, Worlds). A
// template world's objects are laid out as a map edit's edits are (MapEntries): listed, and placed and moved in the
// game's world while the game is in this world, which Go There asks the game for.
class WorldEditor final : public DocumentEditor<content::WorldAsset> {
 public:
  WorldEditor(EditorHost& host, std::string path, content::WorldAsset asset) : DocumentEditor(host, std::move(path), std::move(asset)), entries_(host, "object") { entries_.Resolve(Mod()); }
  // The world goes back to its objects as they were saved, and a world being edited is left: the game gets its player,
  // its time and its UI back.
  ~WorldEditor() override {
    full_editor::ClearViewportTools(this);
    content::EndPreview(path_);
    if (InWorld() && !playing_ && content::CanEnterWorlds()) content::LeaveWorld();
  }

  bool Save() override {
    const std::optional<std::filesystem::path> file = File();
    std::string error;
    if (!file || !content::WriteWorldAsset(*file, document_, &error)) {
      if (file) SetStatus(error, true);
      return false;
    }
    MarkSaved();
    host_.Saved(path_);
    SavedStatus(!Problems().empty());
    return true;
  }
  void ContentChanged() override { entries_.Resolve(Mod()); }

 protected:
  std::string Title() const override { return std::string(content::NameOf(path_)) + " (world)"; }
  // In full editor mode it's the World Settings, beside its Outliner and Details, with its tools along the Viewport.
  const char* DockedId() const override { return full_editor::kWorldSettings; }
  std::string DockedTitle() const override { return "World Settings: " + std::string(content::NameOf(path_)); }

  void DrawContents() override {
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool full = full_editor::On();
    if (!full) DrawToolbar(CanUndo(), CanRedo());
    DrawProblems(Problems());
    ImGui::BeginChild("##body");
    DrawShape();
    if (Made()) DrawTravel();
    if (Made()) DrawKinds();
    if (Made() && !full) DrawObjects();
    ImGui::EndChild();
  }

  // Each frame, whichever of its windows shows: the world tools over the picture, the Outliner and Details in full
  // editor mode, the world showing its objects as they are here, saved or not, and the history.
  void DrawBeside() override {
    const bool full = full_editor::On();
    if (full) {
      full_editor::SetViewportTools(this, [this] { DrawViewportTools(); });
      if (Made()) entries_.EditInWorld();
    } else {
      full_editor::ClearViewportTools(this);
    }
    if (Made()) entries_.DrawInWorld(document_.objects, path_, focused_ || (full && ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)));
    if (full) DrawSideWindows();
    if (Made()) content::PreviewMapEdit(path_, content::MapEditAsset{.world = path_, .edits = document_.objects, .owns = document_.owns});
    if (!entries_.held()) Remember();
  }

 private:
  bool Made() const { return !document_.template_world.empty() || made_; }
  bool InWorld() const { return Same(content::CurrentWorld(), path_); }

  // Built on a world or made from a template, which, and what it's for.
  void DrawShape() {
    if (!BeginLabelTable("##world")) return;
    LabelRow("Kind");
    if (ImGui::RadioButton("Built on a world", !Made())) {
      made_ = false;
      document_.template_world.clear();
    }
    ImGui::SetItemTooltip("A world as it is, with this world's map edits made besides its own");
    ImGui::SameLine();
    if (ImGui::RadioButton("Made from a template", Made())) {
      made_ = true;
      document_.base.clear();
    }
    ImGui::SetItemTooltip("A level of its own: the template's ground, sky and light, with this world's objects in place of the template's");
    if (Made()) {
      LabelRow("Template");
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::BeginCombo("##template", document_.template_world.empty() ? "Pick a template" : document_.template_world.c_str())) {
        for (const content::WorldDecl& world : content::Worlds()) {
          if (!Same(content::GameWorldOf(world.path), world.path)) continue;
          if (ImGui::Selectable(world.path.c_str(), Same(world.path, document_.template_world))) document_.template_world = world.path;
          if (!world.help.empty()) ImGui::SetItemTooltip("%s", world.help.c_str());
        }
        ImGui::EndCombo();
      }
      ImGui::SetItemTooltip("The game's world whose level this one starts from");
    } else {
      LabelRow("Built on");
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::BeginCombo("##base", document_.base.empty() ? "Pick a world" : document_.base.c_str())) {
        for (const content::WorldDecl& world : content::Worlds()) {
          if (Same(world.path, path_)) continue;
          if (ImGui::Selectable(world.path.c_str(), Same(world.path, document_.base))) document_.base = world.path;
          if (!world.help.empty()) ImGui::SetItemTooltip("%s", world.help.c_str());
        }
        ImGui::EndCombo();
      }
      ImGui::SetItemTooltip("The world it's built on: entered as it, with this world's map edits made besides its own");
    }
    LabelRow("Help");
    widgets::InputString("##help", document_.help, 0, "What it's for");
    ImGui::EndTable();
    if (!Made()) ImGui::TextDisabled("A map edit of this world changes it alone; the game enters it where something asks for it, as a signpost going there does.");
  }

  // Going there and back.
  void DrawTravel() {
    ImGui::SeparatorText("In the game");
    const ModInfo* mod = Mod();
    if (InWorld()) {
      ImGui::TextDisabled("The game is in this world: what you change shows there as you change it.");
      if (content::CanEnterWorlds()) {
        if (glass::Button("Leave")) content::LeaveWorld();
        ImGui::SetItemTooltip("Back to where the player was");
      }
    } else if (content::CanEnterWorlds()) {
      ImGui::BeginDisabled(dirty() || !mod || !mod->enabled);
      if (glass::Button("Go There", glass::kCreate)) content::EnterWorld(path_, full_editor::On());
      ImGui::EndDisabled();
      ImGui::SetItemTooltip(dirty() ? "Save it first: the game enters the world as it was loaded" : !mod || !mod->enabled ? "The mod is off, so the game has no such world" : full_editor::On() ? "Asks the game to take the player into this world to edit it: fresh, its time and game logic stopped" : "Asks the game to take the player into this world; the log says why when it can't");
    } else {
      ImGui::TextDisabled("Its objects are made when the game enters it.");
    }
    DrawCopyTemplate();
  }

  // The template's own objects taken as the world's, all of them or those of one kind: each one the world doesn't have
  // yet (the same kind, place and values), so copying again only brings back what was removed. The kinds copied are
  // the world's own from then on.
  void CopyTemplate(const std::string* only_kind) {
    const auto taken = [this](const std::string& name) { return std::any_of(document_.objects.begin(), document_.objects.end(), [&name](const content::MapEditEntry& entry) { return Same(entry.name, name); }); };
    for (const content::WorldObject& object : template_objects_) {
      if (only_kind && !Same(object.kind, *only_kind)) continue;
      nlohmann::json values = nlohmann::json::parse(object.values.empty() ? std::string("{}") : object.values, nullptr, false);
      if (!values.is_object()) values = nlohmann::json::object();
      content::MapEditEntry entry{.name = object.name, .kind = object.kind, .transform = object.transform, .spawn = object.spawn, .values = std::move(values)};
      if (entry.kind != content::kSpawnEdit) Own(entry.kind);
      const auto same = [&entry](const content::MapEditEntry& known) { return Same(known.kind, entry.kind) && known.transform == entry.transform && known.values == entry.values; };
      if (std::any_of(document_.objects.begin(), document_.objects.end(), same)) continue;
      entry.name = FreeName(entry.name, taken);
      document_.objects.push_back(std::move(entry));
    }
  }

  void DrawCopyTemplate() {
    template_objects_.clear();
    if (document_.template_world.empty()) return;
    template_objects_ = content::TemplateObjects(document_.template_world);
    ImGui::BeginDisabled(template_objects_.empty());
    if (glass::Button("Copy Template Objects")) CopyTemplate(nullptr);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", template_objects_.empty() ? "The game can't list this template's objects" : "Adds the template's own objects (every marker of its level: props, spawn points, effects, sounds) to this world's, so all of the level is the world's to move and remove");
  }

  bool Owns(const std::string& kind) const {
    return std::any_of(document_.owns.begin(), document_.owns.end(), [&kind](const std::string& owned) { return Same(owned, kind); });
  }
  void Own(const std::string& kind) {
    if (!Owns(kind)) document_.owns.push_back(kind);
  }

  // The world's objects by kind (by class for spawns), each with Remove All: a kind of the template's taken whole, so
  // with none left the world shows none of it (a backdrop cleared for a model of its own). A kind owned with none left
  // can be given back, the template's own showing again. A kind of the template's the world hasn't taken yet can be
  // copied on its own, or cleared without copying.
  void DrawKinds() {
    std::vector<std::pair<std::string, size_t>> kinds;  // what, how many; in the order first met
    const auto count = [&kinds](const std::string& what) -> size_t& {
      auto found = std::find_if(kinds.begin(), kinds.end(), [&what](const auto& known) { return Same(known.first, what); });
      if (found == kinds.end()) found = kinds.insert(kinds.end(), {what, 0});
      return found->second;
    };
    for (const content::MapEditEntry& entry : document_.objects) ++count(entry.kind == content::kSpawnEdit ? entry.spawn : entry.kind);
    for (const std::string& kind : document_.owns) count(kind);
    // The template's kinds the world neither owns nor has objects of, with how many the template has.
    std::vector<std::pair<std::string, size_t>> unowned;
    for (const content::WorldObject& object : template_objects_) {
      if (object.kind == content::kSpawnEdit || std::any_of(kinds.begin(), kinds.end(), [&object](const auto& known) { return Same(known.first, object.kind); })) continue;
      auto found = std::find_if(unowned.begin(), unowned.end(), [&object](const auto& known) { return Same(known.first, object.kind); });
      if (found == unowned.end()) found = unowned.insert(unowned.end(), {object.kind, 0});
      ++found->second;
    }
    if (kinds.empty() && unowned.empty()) return;
    ImGui::SeparatorText("Objects by kind");
    if (!ImGui::BeginTable("##kinds", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
    std::optional<std::string> removed, given_back;
    for (const auto& [what, how_many] : kinds) {
      ImGui::PushID(what.c_str());
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(what.c_str());
      ImGui::TableNextColumn();
      if (how_many > 0) ImGui::Text("%zu", how_many);
      else ImGui::TextDisabled("none");
      ImGui::TableNextColumn();
      if (how_many > 0) {
        if (glass::SmallButton("Remove All")) removed = what;
        ImGui::SetItemTooltip("Removes every object of it from this world; the template's own stay away too, so a kind of the template's is cleared from the map");
      } else {
        if (glass::SmallButton("Give Back")) given_back = what;
        ImGui::SetItemTooltip("The world no longer owns it: the template's own show again, as they did before it was copied");
      }
      ImGui::PopID();
    }
    std::optional<std::string> copied, cleared;
    for (const auto& [kind, how_many] : unowned) {
      ImGui::PushID(kind.c_str());
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextDisabled("%s", kind.c_str());
      ImGui::TableNextColumn();
      ImGui::TextDisabled("the template's %zu", how_many);
      ImGui::TableNextColumn();
      if (glass::SmallButton("Copy")) copied = kind;
      ImGui::SetItemTooltip("Adds the template's objects of this kind alone to this world's, to move and remove");
      ImGui::SameLine();
      if (glass::SmallButton("Remove All")) cleared = kind;
      ImGui::SetItemTooltip("The world takes this kind as its own with none of it: the template's are cleared from the map");
      ImGui::PopID();
    }
    ImGui::EndTable();
    if (copied) CopyTemplate(&*copied);
    if (cleared) Own(*cleared);
    if (removed) {
      const auto spawn = std::any_of(document_.objects.begin(), document_.objects.end(), [&removed](const content::MapEditEntry& entry) { return entry.kind == content::kSpawnEdit && Same(entry.spawn, *removed); });
      std::erase_if(document_.objects, [&removed, spawn](const content::MapEditEntry& entry) { return spawn ? entry.kind == content::kSpawnEdit && Same(entry.spawn, *removed) : Same(entry.kind, *removed); });
      if (!spawn) Own(*removed);
    }
    if (given_back) std::erase_if(document_.owns, [&given_back](const std::string& kind) { return Same(kind, *given_back); });
  }

  // Why the world tools can't be used now, empty when they can.
  std::string Unavailable() const {
    const ModInfo* mod = Mod();
    std::string unavailable;
    if (!content::HasWorldView()) unavailable = "The game gives no view of its world to edit in";
    else if (!InWorld()) unavailable = "The game isn't in this world now";
    else if (!mod || !mod->enabled) unavailable = "The mod is off, so its objects aren't in the world";
    return unavailable;
  }

  // Outside full editor mode: the world tools and the objects, in the editor's window.
  void DrawObjects() {
    entries_.DrawWorldTools(document_.objects, Unavailable());
    ImGui::SeparatorText("Objects");
    entries_.DrawList(document_.objects, path_, InWorld());
  }

  // Along the Viewport's top: Save, Undo and Redo, Play or Stop while the game is in the world (or on its way back to
  // it), then the world tools.
  void DrawViewportTools() {
    DrawToolbar(CanUndo(), CanRedo());
    if ((InWorld() || playing_) && content::CanSimulateWorlds()) {
      ImGui::SameLine();
      if (glass::Button(playing_ ? "Stop" : "Play", playing_ ? glass::kDanger : glass::kAccent)) {
        // Played as it's saved: a new level with a player, its pinatas, time and UI.
        if (!playing_ && dirty() && !Save()) return;
        playing_ = !playing_;
        content::SimulateWorld(playing_);
      }
      ImGui::SetItemTooltip("%s", playing_ ? "Back to editing: the world entered again as a level, fresh, still and without the game's UI" : "Saves the world and plays it as a level: entered again with a player, its pinatas, time and the game's UI");
    }
    if (Made()) entries_.DrawWorldTools(document_.objects, Unavailable());
  }

  // Full editor mode's Outliner and Details, of a world made from a template.
  void DrawSideWindows() {
    if (!Made()) return;
    if (ImGui::Begin((std::string("Outliner###") + full_editor::kOutliner).c_str())) entries_.DrawOutliner(document_.objects);
    ImGui::End();
    full_editor::Drew(full_editor::kOutliner);
    if (ImGui::Begin((std::string("Details###") + full_editor::kDetails).c_str())) entries_.DrawDetails(document_.objects, path_, InWorld());
    ImGui::End();
    full_editor::Drew(full_editor::kDetails);
  }

  std::vector<EditorProblem> Problems() {
    std::vector<EditorProblem> problems;
    if (Made()) {
      if (document_.template_world.empty()) problems.push_back({"Pick the template it's made from"});
      else if (!content::HasWorld(document_.template_world)) problems.push_back({"There's no world " + document_.template_world});
      if (const ModInfo* mod = Mod()) entries_.Problems(document_.objects, *mod, problems);
      return problems;
    }
    if (document_.base.empty()) problems.push_back({"Pick the world it's built on"});
    else if (!content::HasWorld(document_.base)) problems.push_back({"There's no world " + document_.base + " (its mod may be off)"});
    return problems;
  }

  MapEntries entries_;
  std::vector<content::WorldObject> template_objects_;  // the template's objects this frame (DrawCopyTemplate)
  bool made_ = false;     // made from a template chosen before a template is picked
  bool focused_ = false;     // its window had the keyboard this frame
  bool playing_ = false;     // Play asked the game to play the world, until Stop
};

}  // namespace

std::unique_ptr<AssetEditor> OpenMeshEditor(EditorHost& host, const std::string& path) {
  const ModInfo* mod = host.model().mods().Find(content::ModOf(path));
  std::optional<content::MeshAsset> asset = mod ? content::ReadMeshAsset(content::AssetFile(*mod, path), nullptr) : std::nullopt;
  return asset ? std::make_unique<MeshEditor>(host, path, std::move(*asset)) : nullptr;
}

std::unique_ptr<AssetEditor> OpenWorldEditor(EditorHost& host, const std::string& path) {
  const ModInfo* mod = host.model().mods().Find(content::ModOf(path));
  std::optional<content::WorldAsset> asset = mod ? content::ReadWorldAsset(content::AssetFile(*mod, path), nullptr) : std::nullopt;
  return asset ? std::make_unique<WorldEditor>(host, path, std::move(*asset)) : nullptr;
}

}  // namespace rexfabric::ui
