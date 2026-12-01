#include "full_editor.h"

#include <array>
#include <set>
#include <string>

#include <imgui_internal.h>

#include "../content/world_view.h"
#include "glass.h"

namespace rexfabric::ui::full_editor {

namespace {

// The default layout's shares: the right column of the screen, the Outliner's part of it, and the content browser's of
// the left.
constexpr float kRightColumn = 0.24f;
constexpr float kOutlinerShare = 0.42f;
constexpr float kBrowserShare = 0.3f;
constexpr const char* kDockSpace = "rexfabric_full_editor";

struct State {
  bool on = false;
  bool laid_out = false;     // the default layout was built this session
  bool placed = false;       // the game was told where to draw its picture
  std::optional<Picture> picture;
  const void* tools_owner = nullptr;
  std::function<void()> tools;
  std::set<std::string> drawn;  // the side windows an editor drew this frame
};

State& Get() {
  static State state;
  return state;
}

std::string Titled(const char* label, const char* id) { return std::string(label) + "###" + id; }

// The dock nodes of the default layout, built once: the content browser below the middle, the Outliner top right and
// the Details and World Settings bottom right. The middle (the central node) stays empty: it's the Viewport, where the
// dockspace leaves a hole for the game's picture, which a window docked there would cover.
void LayOut(ImGuiID dock) {
  ImGui::DockBuilderRemoveNode(dock);
  ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);
  ImGuiID left = 0;
  const ImGuiID right = ImGui::DockBuilderSplitNode(dock, ImGuiDir_Right, kRightColumn, nullptr, &left);
  ImGuiID details = 0;
  const ImGuiID outliner = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, kOutlinerShare, nullptr, &details);
  const ImGuiID browser = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, kBrowserShare, nullptr, nullptr);
  const auto dock_window = [](const char* label, const char* id, ImGuiID node) { ImGui::DockBuilderDockWindow(Titled(label, id).c_str(), node); };
  dock_window("Content Browser", kContentBrowser, browser);
  dock_window("Outliner", kOutliner, outliner);
  dock_window("Details", kDetails, details);
  dock_window("World Settings", kWorldSettings, details);
  ImGui::DockBuilderFinish(dock);
}

// The picture fitted inside the Viewport's area as the game fits it: the camera's shape, centred.
std::optional<Picture> Fit(const ImVec2& origin, const ImVec2& size) {
  const std::optional<content::WorldCamera> camera = content::WorldCameraNow();
  if (!camera || size.x < 1.0f || size.y < 1.0f || camera->projection[0] == 0.0f) return std::nullopt;
  const float aspect = camera->projection[5] / camera->projection[0];
  ImVec2 fitted = size;
  if (size.x / size.y > aspect) fitted.x = size.y * aspect;
  else fitted.y = size.x / aspect;
  return Picture{.origin = ImVec2(origin.x + (size.x - fitted.x) * 0.5f, origin.y + (size.y - fitted.y) * 0.5f), .size = fitted};
}

// The Viewport: the dockspace's central node, given to the game's picture, with the toolbar along its top in a window
// of its own. The game gets no mouse or keys there; the editor's world tools have them.
void DrawViewport(ImGuiID dock) {
  State& state = Get();
  state.picture.reset();
  const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dock);
  if (central == nullptr || central->Size.x < 1.0f || central->Size.y < 1.0f) return;
  const ImVec2 origin = central->Pos, size = central->Size;
  const ImVec2 display = ImGui::GetIO().DisplaySize;
  if (display.x > 0.0f && display.y > 0.0f) {
    // At the Viewport's own shape, so the picture fills it however it's resized.
    content::PlaceWorldPicture(content::WorldPicturePlace{.region = {origin.x / display.x, origin.y / display.y, (origin.x + size.x) / display.x, (origin.y + size.y) / display.y}, .aspect = size.x / size.y});
    state.placed = true;
  }
  if (state.tools) {
    const ImVec2 padding = ImGui::GetStyle().WindowPadding;
    ImGui::SetNextWindowPos(ImVec2(origin.x + padding.x, origin.y + padding.y));
    ImGui::SetNextWindowBgAlpha(0.85f);
    if (ImGui::Begin(Titled("Viewport", kViewport).c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) state.tools();
    ImGui::End();
  }
  const bool over = ImGui::IsMouseHoveringRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), false) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
  if (over) {
    ImGui::SetNextFrameWantCaptureMouse(true);
    ImGui::SetNextFrameWantCaptureKeyboard(true);
  }
  if (std::optional<Picture> picture = Fit(origin, size)) {
    picture->hovered = over;
    state.picture = picture;
  }
}

// A side window no editor drew this frame: empty, saying what goes there.
void DrawEmpty(const char* label, const char* id, const char* what) {
  if (ImGui::Begin(Titled(label, id).c_str())) ImGui::TextDisabled("%s", what);
  ImGui::End();
}

}  // namespace

bool On() { return Get().on; }

void SetOn(bool on) {
  State& state = Get();
  if (state.on == on) return;
  state.on = on;
  // Each time it comes on, the windows are laid out afresh.
  state.laid_out = false;
  if (!on) {
    // Its windows float where they were, and the game draws over the whole window again.
    if (ImGuiContext* context = ImGui::GetCurrentContext(); context != nullptr) {
      if (const ImGuiID dock = ImGui::GetID(kDockSpace); ImGui::DockBuilderGetNode(dock) != nullptr) ImGui::DockBuilderRemoveNodeDockedWindows(dock, false);
    }
    state.picture.reset();
    content::PlaceWorldPicture(std::nullopt);
    state.placed = false;
  }
}

void BeginFrame() {
  State& state = Get();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  // Outside full editor mode a window only docks with Shift held, so dragging one doesn't dock it by accident.
  io.ConfigDockingWithShift = !state.on;
  state.drawn.clear();
  if (!state.on) {
    if (state.placed) {
      content::PlaceWorldPicture(std::nullopt);
      state.placed = false;
    }
    return;
  }
  const ImGuiID dock = ImGui::GetID(kDockSpace);
  if (!state.laid_out || ImGui::DockBuilderGetNode(dock) == nullptr) {
    LayOut(dock);
    state.laid_out = true;
  }
  // The middle (the Viewport's node) lets the game's picture show through.
  ImGui::DockSpaceOverViewport(dock, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
  DrawViewport(dock);
}

std::optional<Picture> ViewportPicture() {
  const State& state = Get();
  return state.on ? state.picture : std::nullopt;
}

void SetViewportTools(const void* owner, std::function<void()> draw) {
  State& state = Get();
  state.tools_owner = owner;
  state.tools = std::move(draw);
}

void ClearViewportTools(const void* owner) {
  State& state = Get();
  if (state.tools_owner != owner) return;
  state.tools_owner = nullptr;
  state.tools = nullptr;
}

void Drew(const char* id) { Get().drawn.insert(id); }

void EndFrame() {
  const State& state = Get();
  if (!state.on) return;
  if (!state.drawn.contains(kOutliner)) DrawEmpty("Outliner", kOutliner, "Open a world to list its objects here.");
  if (!state.drawn.contains(kDetails)) DrawEmpty("Details", kDetails, "Select an object to edit it here.");
  if (!state.drawn.contains(kWorldSettings)) DrawEmpty("World Settings", kWorldSettings, "Open a world to set it up here.");
}

}  // namespace rexfabric::ui::full_editor
