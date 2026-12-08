#include "avatar_viewport.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

#include "../content/values.h"
#include "../content/viewport.h"
#include "glass.h"
#include "imguizmo.h"

namespace rexfabric::ui {
namespace {

using Matrix = std::array<float, 16>;

constexpr double kMaxPitch = 89.0;
constexpr double kMinZoom = 0.1;
constexpr double kMaxZoom = 20.0;
constexpr double kDegreesPerPixel = 0.4;
constexpr double kZoomPerNotch = 1.15;

// The viewport's own camera, when the game gives none: perspective, round the middle of the components, far enough off
// to see them all, at least a few units.
constexpr float kOwnFieldOfView = 45.0f;
constexpr float kOwnMinRadius = 2.0f;
constexpr float kOwnDistancePerRadius = 3.0f;
constexpr float kOwnNearPerDistance = 0.01f;
constexpr float kOwnFarPerDistance = 50.0f;
// The ground's grid: lines each side of the avatar's feet, a step apart that's a round number of units (1, 2 or 5
// times a power of ten) near a twentieth of the camera's distance, so it reads the same near and far; the two through
// the feet brighter. Each line is cut where it passes behind the camera.
constexpr int kGridLines = 10;
constexpr float kGridStepsPerDistance = 0.05f;
constexpr float kGridNearPerStep = 0.01f;

constexpr float kGizmoSize = 0.16f;
// A ring on the ground: how many straight pieces go round it, and how thick they are.
constexpr int kRingSegments = 64;
constexpr float kRingThickness = 1.5f;  // of the viewport's height, in clip space (ImGuizmo's default is 0.1)
constexpr float kMarkerRadius = 5.0f;
constexpr float kPickRadius = 9.0f;

// The floor picker's names, by content::ViewportFloor.
constexpr const char* kFloorNames[] = {"No floor", "Grid floor", "Solid floor"};
constexpr const char* kLightingNames[] = {"Game's light", "Dim light", "Dark"};
// What the look pickers chose, the same for every viewport while the program runs: the background's colour (none for
// the look's own), the floor, the lighting, and whether the framing follows what moves.
struct LookChoices {
  std::optional<ImVec4> background;
  content::ViewportFloor floor = content::ViewportFloor::kGrid;
  content::ViewportLighting lighting = content::ViewportLighting::kGame;
  bool auto_focus = false;
};

LookChoices& Choices() {
  static LookChoices choices;
  return choices;
}

// A background colour picked is a gradient down to this much of it; the solid floor is the background toned toward a
// mid grey, so it reads against it in any colour; and it reaches this many grids out, to the horizon.
constexpr float kBackgroundBottomShade = 0.75f;
constexpr float kFloorShade = 0.55f;
constexpr float kFloorGrey = 0.14f;
constexpr float kSolidFloorGrids = 60.0f;
// How long a viewport follows what it shows after it opens, whatever Auto Focus says, so an asset opened is framed as
// it comes in (its model shown a tick late, its animation's first pose, its effect's first particles).
constexpr double kOpeningFocusSeconds = 2.0;
// The pickers' widths, in font sizes.
constexpr float kPickerWidth = 7.5f;

constexpr const char* kNoRenderer = "No viewport renderer: the game has not registered one, so avatars can't be previewed. Components can still be edited by their values.";

bool Same(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

// The rows of `a` times `b`, row vectors.
Matrix Multiply(const Matrix& a, const Matrix& b) {
  Matrix out{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
  }
  return out;
}

// A right handed look from `eye` at `at`, y up: the view of row vectors.
Matrix LookAt(const std::array<float, 3>& eye, const std::array<float, 3>& at) {
  const auto normalised = [](std::array<float, 3> v) {
    const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (float& x : v) x /= length;
    return v;
  };
  const auto cross = [](const std::array<float, 3>& a, const std::array<float, 3>& b) { return std::array<float, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
  const auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  const std::array<float, 3> back = normalised({eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]});
  const std::array<float, 3> right = normalised(cross({0.0f, 1.0f, 0.0f}, back));
  const std::array<float, 3> up = cross(back, right);
  return {right[0], up[0], back[0], 0.0f, right[1], up[1], back[1], 0.0f, right[2], up[2], back[2], 0.0f, -dot(right, eye), -dot(up, eye), -dot(back, eye), 1.0f};
}

Matrix Perspective(float fov_degrees, float aspect, float near_z, float far_z) {
  const float f = 1.0f / std::tan(fov_degrees * std::numbers::pi_v<float> / 360.0f);
  return {f / aspect, 0.0f, 0.0f, 0.0f, 0.0f, f, 0.0f, 0.0f, 0.0f, 0.0f, (far_z + near_z) / (near_z - far_z), -1.0f, 0.0f, 0.0f, 2.0f * far_z * near_z / (near_z - far_z), 0.0f};
}

// The grid's step for a view: from how far its camera is from the avatar's feet.
float GridStep(const Matrix& view) {
  // The eye is where the view puts the origin's opposite: -t times the turn's transpose.
  float eye[3] = {};
  for (int i = 0; i < 3; ++i) eye[i] = -(view[12] * view[i * 4] + view[13] * view[i * 4 + 1] + view[14] * view[i * 4 + 2]);
  const float wanted = std::max(1e-3f, std::sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]) * kGridStepsPerDistance);
  const float power = std::pow(10.0f, std::floor(std::log10(wanted)));
  for (const float multiple : {1.0f, 2.0f, 5.0f}) {
    if (power * multiple >= wanted) return power * multiple;
  }
  return power * 10.0f;
}

// Lines on the ground (y = 0 in the avatar's space) as the camera sees them: each taken into the camera's space, the
// part behind its near plane cut off (the camera looks down its -z), then projected.
class GroundPen {
 public:
  GroundPen(ImDrawList* draw, const Matrix& view, const Matrix& projection, const ImVec2& origin, const ImVec2& size) : draw_(draw), view_(view), projection_(projection), origin_(origin), size_(size), near_z_(-GridStep(view) * kGridNearPerStep) {}

  void Line(float x0, float z0, float x1, float z1, ImU32 colour, float thickness = 1.0f) const {
    std::array<float, 3> a = ToCamera(x0, z0), b = ToCamera(x1, z1);
    if (a[2] > near_z_ && b[2] > near_z_) return;
    // The part in front of the near plane.
    if (a[2] > near_z_ || b[2] > near_z_) {
      const float t = (near_z_ - a[2]) / (b[2] - a[2]);
      const std::array<float, 3> cut{a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, near_z_};
      (a[2] > near_z_ ? a : b) = cut;
    }
    draw_->AddLine(ToScreen(a), ToScreen(b), colour, thickness);
  }

  // The square of the ground `reach` each side of the feet, filled: the part behind the near plane cut away, so the rest
  // stays one convex shape however the camera looks at it.
  void Fill(float reach, ImU32 colour) const {
    const std::array<std::array<float, 3>, 4> corners = {ToCamera(-reach, -reach), ToCamera(reach, -reach), ToCamera(reach, reach), ToCamera(-reach, reach)};
    std::vector<ImVec2> points;
    for (size_t i = 0; i < corners.size(); ++i) {
      const std::array<float, 3>& a = corners[i];
      const std::array<float, 3>& b = corners[(i + 1) % corners.size()];
      const bool a_in = a[2] <= near_z_, b_in = b[2] <= near_z_;
      if (a_in) points.push_back(ToScreen(a));
      if (a_in != b_in) {
        const float t = (near_z_ - a[2]) / (b[2] - a[2]);
        points.push_back(ToScreen({a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, near_z_}));
      }
    }
    if (points.size() >= 3) draw_->AddConvexPolyFilled(points.data(), static_cast<int>(points.size()), colour);
  }

  // Where a point of the ground lands on the screen; none behind the near plane.
  std::optional<ImVec2> Point(float x, float z) const {
    const std::array<float, 3> c = ToCamera(x, z);
    if (c[2] > near_z_) return std::nullopt;
    return ToScreen(c);
  }

 private:
  std::array<float, 3> ToCamera(float x, float z) const {
    std::array<float, 3> c{};
    for (int k = 0; k < 3; ++k) c[k] = x * view_[k] + z * view_[8 + k] + view_[12 + k];
    return c;
  }

  ImVec2 ToScreen(const std::array<float, 3>& c) const {
    float clip[4];
    for (int k = 0; k < 4; ++k) clip[k] = c[0] * projection_[k] + c[1] * projection_[4 + k] + c[2] * projection_[8 + k] + projection_[12 + k];
    return ImVec2(origin_.x + (clip[0] / clip[3] * 0.5f + 0.5f) * size_.x, origin_.y + (0.5f - clip[1] / clip[3] * 0.5f) * size_.y);
  }

  ImDrawList* draw_;
  const Matrix& view_;
  const Matrix& projection_;
  ImVec2 origin_, size_;
  float near_z_;
};

// The ground's grid under the camera.
void DrawGround(ImDrawList* draw, const Matrix& view, const Matrix& projection, const ImVec2& origin, const ImVec2& size) {
  const GroundPen pen(draw, view, projection, origin, size);
  const float step = GridStep(view);
  const float reach = step * static_cast<float>(kGridLines);
  for (int i = -kGridLines; i <= kGridLines; ++i) {
    const float at = step * static_cast<float>(i);
    const ImU32 colour = ImGui::ColorConvertFloat4ToU32(i == 0 ? CurrentViewportLook().axis : CurrentViewportLook().grid);
    pen.Line(at, -reach, at, reach, colour);
    pen.Line(-reach, at, reach, at, colour);
  }
}

// The solid floor under the camera, in the background's colour toned toward grey.
void DrawSolidFloor(ImDrawList* draw, const Matrix& view, const Matrix& projection, const ImVec2& origin, const ImVec2& size, const ImVec4& background) {
  const GroundPen pen(draw, view, projection, origin, size);
  const ImVec4 floor(background.x * kFloorShade + kFloorGrey, background.y * kFloorShade + kFloorGrey, background.z * kFloorShade + kFloorGrey, 1.0f);
  pen.Fill(GridStep(view) * static_cast<float>(kGridLines) * kSolidFloorGrids, ImGui::ColorConvertFloat4ToU32(floor));
}

// The class's rings (content.h, ClassDecl::rings) on the ground round the avatar's feet, each labelled where it crosses
// the avatar's +x.
void DrawRings(ImDrawList* draw, const std::vector<content::ViewportRing>& rings, const Matrix& view, const Matrix& projection, const ImVec2& origin, const ImVec2& size) {
  const GroundPen pen(draw, view, projection, origin, size);
  for (const content::ViewportRing& ring : rings) {
    if (ring.radius <= 0.0) continue;
    const ImU32 colour = ImGui::ColorConvertFloat4ToU32(ImVec4(ring.colour[0], ring.colour[1], ring.colour[2], ring.colour[3]));
    const float r = static_cast<float>(ring.radius);
    for (int i = 0; i < kRingSegments; ++i) {
      const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / kRingSegments;
      const float b = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i + 1) / kRingSegments;
      pen.Line(r * std::cos(a), r * std::sin(a), r * std::cos(b), r * std::sin(b), colour, kRingThickness);
    }
    if (const std::optional<ImVec2> at = pen.Point(r, 0.0f); at && !ring.label.empty()) draw->AddText(ImVec2(at->x + 4.0f, at->y - ImGui::GetTextLineHeight()), colour, ring.label.c_str());
  }
}

// The camera the viewport keeps itself: round `at` at the yaw and pitch, as far off as the radius asks, nearer with the
// zoom.
void OwnCamera(double yaw, double pitch, double zoom, const std::array<float, 3>& at, float radius, float aspect, Matrix& view, Matrix& projection) {
  constexpr double kRadians = std::numbers::pi / 180.0;
  const float distance = static_cast<float>(radius * kOwnDistancePerRadius / zoom);
  const float cp = static_cast<float>(std::cos(pitch * kRadians));
  const std::array<float, 3> eye{at[0] + distance * cp * static_cast<float>(std::sin(yaw * kRadians)), at[1] + distance * static_cast<float>(std::sin(pitch * kRadians)), at[2] + distance * cp * static_cast<float>(std::cos(yaw * kRadians))};
  view = LookAt(eye, at);
  projection = Perspective(kOwnFieldOfView, aspect, distance * kOwnNearPerDistance, distance * kOwnFarPerDistance);
}

// Where a point of the avatar's space lands in `rect`; none behind the camera.
std::optional<ImVec2> Project(const std::array<double, 3>& point, const Matrix& view_projection, const ImVec2& origin, const ImVec2& size) {
  float clip[4];
  for (int c = 0; c < 4; ++c) clip[c] = static_cast<float>(point[0]) * view_projection[c] + static_cast<float>(point[1]) * view_projection[4 + c] + static_cast<float>(point[2]) * view_projection[8 + c] + view_projection[12 + c];
  if (clip[3] <= 1e-6f) return std::nullopt;
  return ImVec2(origin.x + (clip[0] / clip[3] * 0.5f + 0.5f) * size.x, origin.y + (0.5f - clip[1] / clip[3] * 0.5f) * size.y);
}

// A component where the avatar puts it, for drawing: its place, the place of what it's on, and whether it's the class's
// own (so movable), with the component itself when it is.
struct Placed {
  std::string name;
  content::Transform world;
  content::Transform parent;
  std::string parent_name;  // the component it's under, empty for one on the avatar
  bool has_place = true;
  const content::Component* component = nullptr;
  std::shared_ptr<const content::ComponentType> type;
  content::Component* own = nullptr;
};

void Place(const std::vector<content::Component>& components, const content::Transform& parent, std::vector<content::Component>* own, std::vector<Placed>& out, const std::string& parent_name = {}) {
  for (size_t i = 0; i < components.size(); ++i) {
    const content::Component& component = components[i];
    const std::shared_ptr<const content::ComponentType> type = content::FindComponentType(component.type);
    const bool has_place = !type || type->transform;
    // A component without a place of its own is where the one above it is, as its children are.
    const content::Transform world = has_place ? content::Compose(parent, component.transform) : parent;
    out.push_back({.name = component.name, .world = world, .parent = parent, .parent_name = parent_name, .has_place = has_place, .component = &component, .type = type, .own = own ? &(*own)[i] : nullptr});
    Place(component.children, world, own ? &(*own)[i].children : nullptr, out, component.name);
  }
}

// A value kept to what a file reads well: four decimals.
double Tidy(double value) {
  const double tidy = std::round(value * 10000.0) / 10000.0;
  return tidy == 0.0 ? 0.0 : tidy;
}

// The placed components as the game is given them, each with the one it's under, so a game whose stage places a
// component itself (a socket on a bone) places the ones under it from there.
std::vector<content::ViewportPart> PartsOf(const std::vector<Placed>& placed) {
  std::vector<content::ViewportPart> parts;
  for (const Placed& component : placed) {
    content::ViewportPart part{.name = component.name, .type = component.component->type, .world = component.world, .own = component.own != nullptr, .parent = component.parent_name, .local = component.has_place ? component.component->transform : content::Transform{}};
    if (component.type) {
      part.values = content::ComponentValues(*component.type, *component.component);
    }
    parts.push_back(std::move(part));
  }
  return parts;
}

}  // namespace

content::AvatarValues ClassViewValues(const std::vector<content::Property>& inherited, const content::ClassAsset& asset) {
  content::AvatarValues values;
  for (const content::Property& property : inherited) {
    // The class's value where it sets one (its file may name it in another case), else the inherited one.
    const nlohmann::json* set = nullptr;
    for (const auto& [key, value] : asset.defaults.items()) {
      if (!set && Same(key, property.name)) set = &value;
    }
    content::PutValue(values, property.name, property.type, set ? *set : property.value);
  }
  for (const content::Property& property : asset.properties) content::PutValue(values, property.name, property.type, property.value);
  return values;
}

std::vector<content::ViewportPart> ViewportParts(const std::vector<content::Component>& inherited, const std::vector<content::Component>& own) {
  std::vector<Placed> placed;
  Place(inherited, {}, nullptr, placed);
  // Its own are only read, but placed as the movable ones are, so each part says it's the class's own.
  std::vector<content::Component> own_copy = own;
  Place(own_copy, {}, &own_copy, placed);
  return PartsOf(placed);
}

AvatarViewport::AvatarViewport(ViewportControls controls) : id_(content::NewViewport()), yaw_(kViewportStartYaw), pitch_(kViewportStartPitch), zoom_(1.0), controls_(controls), looping_(controls.looping) {}

AvatarViewport::~AvatarViewport() {
  content::CloseViewport(id_);
}

void AvatarViewport::Restart() {
  ++replays_;
  time_ = 0.0;
}

void AvatarViewport::DrawToolbar(std::optional<content::ThumbnailView>* thumbnail) {
  const bool playback = controls_.playback;
  if (glass::SmallButton(playing_ ? "Pause" : "Play")) playing_ = !playing_;
  ImGui::SetItemTooltip(playback ? "Whether its time runs: what it shows plays, or holds still where it is" : "Whether its time runs: what its components do (an emitter playing) and how the avatar moves");
  ImGui::SameLine();
  if (glass::SmallButton(playback ? "Restart" : "Replay")) Restart();
  ImGui::SetItemTooltip(playback ? "Everything from the start" : "Everything from the start, as when an avatar of the class is spawned");
  ImGui::SameLine();
  if (playback) {
    if (glass::SmallButton("Loop", looping_ ? glass::kAccent : glass::kNeutral)) looping_ = !looping_;
    ImGui::SetItemTooltip("Whether what it shows starts again once it's done, or plays once and stays done");
    ImGui::SameLine();
  }
  if (controls_.gizmos) {
    const auto tool = [this](const char* label, Tool which, const char* tip) {
      if (glass::SmallButton(label, tool_ == which ? glass::kAccent : glass::kNeutral)) tool_ = which;
      ImGui::SetItemTooltip("%s", tip);
      ImGui::SameLine();
    };
    tool("Move", Tool::kMove, "Move the selected component (W)");
    tool("Turn", Tool::kTurn, "Turn the selected component (E)");
    tool("Scale", Tool::kScale, "Scale the selected component (R)");
    if (glass::SmallButton(local_ ? "Its axes" : "Avatar's axes")) local_ = !local_;
    ImGui::SetItemTooltip("Whether the gizmo follows the component's own axes or the avatar's");
    ImGui::SameLine();
  }
  if (glass::SmallButton("Reset View")) {
    yaw_ = kViewportStartYaw;
    pitch_ = kViewportStartPitch;
    zoom_ = 1.0;
    pan_ = {0.0, 0.0, 0.0};
    ++refocus_;
  }
  ImGui::SetItemTooltip("Back to the camera it started with. Drag to go round it, drag with the middle button to move it, the wheel to come nearer");
  if (thumbnail) {
    ImGui::SameLine();
    if (glass::SmallButton("Capture Thumbnail", thumbnail->has_value() ? glass::kAccent : glass::kNeutral)) *thumbnail = content::ThumbnailView{.yaw = yaw_, .pitch = pitch_, .zoom = zoom_, .time = playback ? std::optional<double>(time_) : std::nullopt};
    ImGui::SetItemTooltip(playback ? "Its thumbnail in the content browser framed as the camera is now, played as far as it has: kept in the asset, so it looks the same for everyone" : "Its thumbnail in the content browser framed as the camera is now: kept in the asset, so it looks the same for everyone");
    ImGui::SameLine();
    ImGui::BeginDisabled(!thumbnail->has_value());
    if (glass::SmallButton("Clear##thumbnail")) thumbnail->reset();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Its thumbnail framed the default way again");
  }
  if (playback) {
    ImGui::SameLine();
    ImGui::TextDisabled("%.2f s", time_);
    ImGui::SetItemTooltip("How long it's played since it last started");
  }
}

void AvatarViewport::DrawLookControls(const ImVec2& origin) {
  LookChoices& choices = Choices();
  const ImGuiStyle& style = ImGui::GetStyle();
  ImGui::SetCursorScreenPos(ImVec2(origin.x + style.WindowPadding.x, origin.y + style.WindowPadding.y));
  ImVec4 colour = choices.background.value_or(CurrentViewportLook().background_top);
  if (ImGui::ColorEdit3("##background", &colour.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) choices.background = colour;
  ImGui::SetItemTooltip("The background's colour. Right click it for more ways to pick one");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * kPickerWidth);
  if (ImGui::BeginCombo("##floor", kFloorNames[static_cast<size_t>(choices.floor)])) {
    for (size_t i = 0; i < std::size(kFloorNames); ++i) {
      if (ImGui::Selectable(kFloorNames[i], static_cast<size_t>(choices.floor) == i)) choices.floor = static_cast<content::ViewportFloor>(i);
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("What it stands on: nothing, the grid, or a solid floor");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * kPickerWidth);
  if (ImGui::BeginCombo("##lighting", kLightingNames[static_cast<size_t>(choices.lighting)])) {
    for (size_t i = 0; i < std::size(kLightingNames); ++i) {
      if (ImGui::Selectable(kLightingNames[i], static_cast<size_t>(choices.lighting) == i)) choices.lighting = static_cast<content::ViewportLighting>(i);
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("How it's lit: as the game lights it, dimmer, or dark, to see what glows");
  ImGui::SameLine();
  ImGui::Checkbox("Auto Focus", &choices.auto_focus);
  ImGui::SetItemTooltip("Whether the camera follows what it shows as it moves (a running pinata, an effect's particles). Off, it's framed once and stays: Reset View frames it again");
}

void AvatarViewport::Pan(const ImVec2& delta, const std::array<float, 16>& view, const std::array<float, 16>& projection, float distance, float height) {
  if (distance <= 0.0f || height <= 0.0f || projection[5] == 0.0f) return;
  // The view's rows hold the camera's right and up (row vectors); a pixel is this much of the avatar's space at that
  // distance, the projection's focal length across half the height.
  const double per_pixel = 2.0 * distance / (projection[5] * height);
  for (int i = 0; i < 3; ++i) pan_[i] += (-delta.x * view[i * 4] + delta.y * view[i * 4 + 1]) * per_pixel;
}

void AvatarViewport::TakeCamera(bool hovered, bool dragging) {
  const ImGuiIO& io = ImGui::GetIO();
  if (dragging) {
    yaw_ -= io.MouseDelta.x * kDegreesPerPixel;
    pitch_ = std::clamp(pitch_ + io.MouseDelta.y * kDegreesPerPixel, -kMaxPitch, kMaxPitch);
    yaw_ = std::remainder(yaw_, 360.0);
  }
  if (hovered && io.MouseWheel != 0.0f) zoom_ = std::clamp(zoom_ * std::pow(kZoomPerNotch, io.MouseWheel), kMinZoom, kMaxZoom);
  if (hovered && !io.WantTextInput) {
    if (ImGui::IsKeyPressed(ImGuiKey_W, false)) tool_ = Tool::kMove;
    if (ImGui::IsKeyPressed(ImGuiKey_E, false)) tool_ = Tool::kTurn;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) tool_ = Tool::kScale;
  }
}

bool AvatarViewport::Draw(const ImVec2& size, content::ViewportView view, const std::vector<content::Component>& inherited, std::vector<content::Component>& own, std::string& selected, std::optional<content::ThumbnailView>* thumbnail) {
  BeginGizmoFrame();

  DrawToolbar(thumbnail);
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const ImVec2 canvas(std::max(size.x, 1.0f), std::max(std::min(size.y, room.y), 1.0f));
  // A window of its own that doesn't move or scroll: a drag in it is the camera's, and the wheel the zoom.
  ImGui::BeginChild("##viewport", canvas, ImGuiChildFlags_None, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 end(origin.x + canvas.x, origin.y + canvas.y);

  // Every component where the avatar puts it, the inherited ones first.
  std::vector<Placed> placed;
  Place(inherited, {}, nullptr, placed);
  Place(own, {}, &own, placed);

  view.yaw = yaw_;
  view.pitch = pitch_;
  view.zoom = zoom_;
  view.width = static_cast<uint32_t>(canvas.x);
  view.height = static_cast<uint32_t>(canvas.y);
  view.playing = playing_;
  view.looping = looping_;
  view.replays = replays_;
  view.hold_framing = held_;
  view.pan = pan_;
  view.lighting = Choices().lighting;
  view.floor = Choices().floor;
  if (!opened_) opened_ = ImGui::GetTime();
  view.auto_focus = Choices().auto_focus || ImGui::GetTime() - *opened_ < kOpeningFocusSeconds;
  view.refocus = refocus_;
  for (content::ViewportPart& part : PartsOf(placed)) view.parts.push_back(std::move(part));
  const std::optional<content::ViewportImage> image = content::ShowViewport(id_, view);
  if (image && image->time) time_ = *image->time;
  else if (playing_) time_ += ImGui::GetIO().DeltaTime;

  Matrix camera_view;
  Matrix projection;
  const bool game_camera = image && image->camera;
  if (game_camera) {
    camera_view = image->view;
    projection = image->projection;
  } else {
    // Round the middle of the avatar's place and its components; kept while a component is dragged, so the camera
    // doesn't move under the gizmo.
    if (!held_) {
      std::array<double, 3> low{0.0, 0.0, 0.0}, high{0.0, 0.0, 0.0};
      for (const Placed& component : placed) {
        for (int i = 0; i < 3; ++i) {
          low[i] = std::min(low[i], component.world.position[i]);
          high[i] = std::max(high[i], component.world.position[i]);
        }
      }
      for (int i = 0; i < 3; ++i) own_centre_[i] = static_cast<float>((low[i] + high[i]) / 2);
      const double dx = high[0] - low[0], dy = high[1] - low[1], dz = high[2] - low[2];
      own_radius_ = std::max(kOwnMinRadius, static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz) / 2));
    }
    const std::array<float, 3> at{own_centre_[0] + static_cast<float>(pan_[0]), own_centre_[1] + static_cast<float>(pan_[1]), own_centre_[2] + static_cast<float>(pan_[2])};
    OwnCamera(yaw_, pitch_, zoom_, at, own_radius_, canvas.x / canvas.y, camera_view, projection);
  }
  // How far the camera is from what it goes round, for a pan: as the game says, or as the own camera is set.
  const float focus = game_camera ? image->focus_distance : static_cast<float>(own_radius_ * kOwnDistancePerRadius / zoom_);
  // The background, the ground's grid on it, then the game's image over both: what the game draws covers the grid,
  // and its own background is clear, so the grid shows round it.
  ImDrawList* draw = ImGui::GetWindowDrawList();
  draw->PushClipRect(origin, end, true);
  const LookChoices& choices = Choices();
  const ImVec4 top_colour = choices.background.value_or(CurrentViewportLook().background_top);
  const ImVec4 bottom_colour = choices.background ? ImVec4(top_colour.x * kBackgroundBottomShade, top_colour.y * kBackgroundBottomShade, top_colour.z * kBackgroundBottomShade, 1.0f) : CurrentViewportLook().background_bottom;
  const ImU32 top = ImGui::ColorConvertFloat4ToU32(top_colour);
  const ImU32 bottom = ImGui::ColorConvertFloat4ToU32(bottom_colour);
  draw->AddRectFilledMultiColor(origin, end, top, top, bottom, bottom);
  ImGuizmo::SetDrawlist(draw);
  ImGuizmo::SetGizmoSizeClipSpace(kGizmoSize);
  ImGuizmo::SetRect(origin.x, origin.y, canvas.x, canvas.y);
  ImGuizmo::SetOrthographic(game_camera && image->orthographic);
  ImGuizmo::PushID(static_cast<int>(id_));
  if (choices.floor == content::ViewportFloor::kGrid) DrawGround(draw, camera_view, projection, origin, canvas);
  else if (choices.floor == content::ViewportFloor::kSolid) DrawSolidFloor(draw, camera_view, projection, origin, canvas, top_colour);
  if (image && image->texture != 0) draw->AddImage(ImTextureRef(static_cast<ImTextureID>(image->texture)), origin, end, ImVec2(0.0f, 0.0f), ImVec2(image->uv_max[0], image->uv_max[1]));
  // Over the game's image, as wireframes are drawn over what they measure.
  if (!view.class_path.empty()) DrawRings(draw, content::RingsOf(view.class_path, view.values), camera_view, projection, origin, canvas);

  // The markers: every component with a place, the class's own over the inherited ones.
  const Matrix view_projection = Multiply(camera_view, projection);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const Placed* under_mouse = nullptr;
  for (const Placed& component : placed) {
    if (!component.has_place) continue;
    const std::optional<ImVec2> at = Project(component.world.position, view_projection, origin, canvas);
    if (!at) continue;
    const bool is_selected = component.own && component.name == selected;
    const ViewportLook& look = CurrentViewportLook();
    const ImU32 color = ImGui::ColorConvertFloat4ToU32(is_selected ? look.marker_selected : component.own ? look.marker_own : look.marker_inherited);
    draw->AddCircleFilled(*at, kMarkerRadius, color);
    draw->AddCircle(*at, kMarkerRadius, ImGui::ColorConvertFloat4ToU32(look.marker_outline), 0, 1.5f);
    draw->AddText(ImVec2(at->x + kMarkerRadius * 2.0f, at->y - ImGui::GetTextLineHeight() * 0.5f), color, component.name.c_str());
    const float dx = mouse.x - at->x, dy = mouse.y - at->y;
    if (component.own && dx * dx + dy * dy <= kPickRadius * kPickRadius) under_mouse = &component;
  }

  // The gizmo on the selected component, when it's the class's own and has a place.
  bool changed = false;
  const auto chosen = std::find_if(placed.begin(), placed.end(), [&selected](const Placed& component) { return component.own && component.has_place && component.name == selected; });
  if (chosen != placed.end()) {
    Matrix matrix = content::MatrixOf(chosen->world);
    const ImGuizmo::OPERATION operation = tool_ == Tool::kMove ? ImGuizmo::TRANSLATE : tool_ == Tool::kTurn ? ImGuizmo::ROTATE : ImGuizmo::SCALE;
    // Scaling only goes along the component's own axes.
    const ImGuizmo::MODE mode = local_ || tool_ == Tool::kScale ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
    if (ImGuizmo::Manipulate(camera_view.data(), projection.data(), operation, mode, matrix.data())) {
      content::Transform local = content::Relative(chosen->parent, content::TransformOf(matrix));
      for (int i = 0; i < 3; ++i) {
        // Only what the tool changes: the rest stays as written, rather than as read back through a matrix.
        if (tool_ != Tool::kMove) local.position[i] = chosen->own->transform.position[i];
        if (tool_ != Tool::kTurn) local.rotation[i] = chosen->own->transform.rotation[i];
        if (tool_ != Tool::kScale) local.scale[i] = chosen->own->transform.scale[i];
        local.position[i] = Tidy(local.position[i]);
        local.rotation[i] = Tidy(local.rotation[i]);
        local.scale[i] = Tidy(local.scale[i]);
      }
      if (!(local == chosen->own->transform)) {
        chosen->own->transform = local;
        changed = true;
      }
    }
  }
  held_ = chosen != placed.end() && ImGuizmo::IsUsing();
  ImGuizmo::PopID();

  // The canvas takes the clicks the gizmo doesn't: a marker selects, a drag goes round. It isn't there while the
  // pointer is on the gizmo, as ImGuizmo only takes a click when no item was hovered the frame before.
  const bool over_gizmo = chosen != placed.end() && (ImGuizmo::IsOver() || ImGuizmo::IsUsingAny());
  bool hovered = ImGui::IsWindowHovered();
  if (!over_gizmo || dragging_ || panning_) {
    ImGui::SetCursorScreenPos(origin);
    // The look pickers drawn after it go over it.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##canvas", canvas, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated()) {
      // The middle button pans; the others select a marker or go round.
      panning_ = ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right);
      if (!panning_ && under_mouse) selected = under_mouse->name;
      dragging_ = !panning_ && !under_mouse;
    }
    if (!ImGui::IsItemActive()) dragging_ = panning_ = false;
  }
  TakeCamera(hovered, dragging_);
  if (panning_) Pan(ImGui::GetIO().MouseDelta, camera_view, projection, focus, canvas.y);
  DrawLookControls(origin);

  // Why there's nothing to see, over the background.
  const char* message = !image ? kNoRenderer : !image->message.empty() ? image->message.c_str() : nullptr;
  if (message) {
    const float wrap = canvas.x - ImGui::GetStyle().WindowPadding.x * 2.0f;
    // Below the look pickers.
    ImGui::SetCursorScreenPos(ImVec2(origin.x + ImGui::GetStyle().WindowPadding.x, origin.y + ImGui::GetStyle().WindowPadding.y * 2.0f + ImGui::GetFrameHeight()));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::TextColored(CurrentViewportLook().message, "%s", message);
    ImGui::PopTextWrapPos();
  }
  draw->PopClipRect();
  ImGui::EndChild();
  return changed;
}

}  // namespace rexfabric::ui
