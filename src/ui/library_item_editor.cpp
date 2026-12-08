#include "library_item_editor.h"

#include <algorithm>
#include <exception>
#include <optional>

#include <imgui.h>

#include "../content/game_library.h"
#include "avatar_viewport.h"
#include "game_asset_editor.h"
#include "glass.h"
#include "widgets.h"

namespace rexfabric::ui {
namespace {

// An item with a viewport opens this much wider than most, the viewport taking this share of it, at least so many
// font sizes across.
constexpr float kViewportWidthFactor = 2.0f;
constexpr float kViewportShare = 0.6f;
constexpr float kViewportMinWidth = 24.0f;

class LibraryItemEditor final : public AssetEditor {
 public:
  LibraryItemEditor(EditorHost& host, std::string id) : AssetEditor(host, std::move(id)), tree_(content::CurrentLibrary()) {
    const content::LibraryItem* item = tree_->ItemById(path_);
    kind_ = item ? content::FindLibraryKind(item->kind) : nullptr;
  }
  ~LibraryItemEditor() override { content::ForgetLibraryViewportValue(path_); }

  bool dirty() const override { return false; }
  bool Save() override { return true; }

 protected:
  std::string Title() const override;
  float WidthFactor() const override { return kind_ && kind_->viewport ? kViewportWidthFactor : 1.3f; }
  void DrawContents() override;

 private:
  void DrawHeader(const content::LibraryItem& item);
  void DrawView();
  void DrawViewport();

  std::shared_ptr<const content::LibraryTree> tree_;
  const content::LibraryKindDecl* kind_ = nullptr;
  // What the view draws with, for EditorImage: no mod's types or choices, as nothing is edited.
  TypeChoices choices_;
  // The viewport, made when it's first drawn, and the scene its kind built of the item, with the value it was built from
  // (content::SetLibraryViewportValue) and what it couldn't show.
  std::unique_ptr<AvatarViewport> viewport_;
  std::optional<content::AssetViewportScene> scene_;
  std::string scene_value_;
  std::string scene_problem_;
  std::vector<content::Component> no_components_;
  std::string selected_;
};

std::string LibraryItemEditor::Title() const {
  const content::LibraryItem* item = tree_ ? tree_->ItemById(path_) : nullptr;
  return (item ? content::LibraryLabel(*item) : path_) + " (the game's)";
}

void LibraryItemEditor::DrawContents() {
  tree_ = content::CurrentLibrary();
  const content::LibraryItem* item = tree_->ItemById(path_);
  if (item == nullptr) {
    ImGui::TextDisabled("%s isn't in the game's library now.", path_.c_str());
    return;
  }
  if (!kind_ || !kind_->viewport) {
    DrawHeader(*item);
    DrawView();
    return;
  }
  // The viewport on the left, the header and the view beside it, as a game asset with a viewport is laid out.
  if (!ImGui::BeginTable("##library_item", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, ImGui::GetContentRegionAvail())) return;
  const float width = ImGui::GetContentRegionAvail().x;
  ImGui::TableSetupColumn("##viewport", ImGuiTableColumnFlags_WidthFixed, std::max(width * kViewportShare, ImGui::GetFontSize() * kViewportMinWidth));
  ImGui::TableSetupColumn("##body", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  DrawViewport();
  ImGui::TableNextColumn();
  ImGui::BeginChild("##body");
  DrawHeader(*item);
  DrawView();
  ImGui::EndChild();
  ImGui::EndTable();
}

void LibraryItemEditor::DrawHeader(const content::LibraryItem& item) {
  ImGui::TextUnformatted(path_.c_str());
  ImGui::SameLine();
  if (glass::Button("Copy Path")) ImGui::SetClipboardText(path_.c_str());
  ImGui::SetItemTooltip("Copies the game's name for it, which mods name it by");
  ImGui::TextDisabled("%s, in %s/%s", kind_ ? kind_->label.c_str() : item.kind.c_str(), content::LibraryFolderName().c_str(), item.path.c_str());
  if (kind_ && !kind_->help.empty()) ImGui::TextWrapped("%s", kind_->help.c_str());
  ImGui::TextDisabled("The game's own, so it can't be changed here.");
  ImGui::Separator();
}

void LibraryItemEditor::DrawView() {
  if (!kind_ || !kind_->view) return;
  const EditorDrawing drawing(host_.model(), host_.Types(), choices_);
  kind_->view(path_);
}

void LibraryItemEditor::DrawViewport() {
  const content::AssetViewportDecl& decl = *kind_->viewport;
  if (!viewport_) viewport_ = std::make_unique<AvatarViewport>(ViewportControls{.gizmos = false, .playback = true, .looping = decl.looping});
  // Built as it opens, and again whenever its view gives the viewport another value.
  const std::string value = content::LibraryViewportValue(path_);
  if (!scene_ || value != scene_value_) {
    scene_.emplace();
    scene_value_ = value;
    scene_problem_.clear();
    if (decl.build) {
      try {
        *scene_ = decl.build(path_, value);
      } catch (const std::exception& error) {
        scene_problem_ = error.what();
      }
    }
  }
  if (!scene_problem_.empty()) ImGui::TextColored(widgets::kWarningColor, "%s", scene_problem_.c_str());
  content::ViewportView view{.backing = decl.backing, .values = scene_->values, .parts = scene_->parts, .asset = path_};
  viewport_->Draw(ImGui::GetContentRegionAvail(), std::move(view), no_components_, no_components_, selected_);
}

}  // namespace

std::unique_ptr<AssetEditor> OpenLibraryItemEditor(EditorHost& host, const std::string& id) { return std::make_unique<LibraryItemEditor>(host, id); }

}  // namespace rexfabric::ui
