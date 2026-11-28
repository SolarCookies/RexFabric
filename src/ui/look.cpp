#include <rexfabric/look.h>

#include <atomic>
#include <cstdint>

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include "glass.h"

namespace rexfabric {

namespace {

using rex::ui::Color;

// The look set, Plain for none (then glass when RexGlass is installed), and the custom look's graph.
std::atomic<Look> g_look{Look::kPlain};
CustomLook g_custom;
// Unreal's Blueprint graph: GraphLook's defaults are it.
const GraphLook kUnrealGraph{};

// A color from its sRGB hex, as Unreal's style colors are given.
constexpr Color Hex(uint32_t rgb, float alpha = 1.0f) {
  return Color::FromRGBA(float((rgb >> 16) & 0xFF) / 255.0f, float((rgb >> 8) & 0xFF) / 255.0f, float(rgb & 0xFF) / 255.0f, alpha);
}

// Unreal Engine 5's editor colors (its Starship style's StyleColors), by their names there.
namespace ue {
constexpr Color kBlack = Hex(0x000000);
constexpr Color kTitle = Hex(0x0F0F0F);      // title bars, the darkest chrome
constexpr Color kInput = Hex(0x0F0F0F);      // text fields and number boxes
constexpr Color kRecessed = Hex(0x151515);   // wells, the tab well, scrollbar tracks
constexpr Color kPanel = Hex(0x242424);      // window and panel backgrounds
constexpr Color kHeader = Hex(0x2F2F2F);     // category headers in a details panel
constexpr Color kDropdown = Hex(0x383838);   // buttons and combo boxes
constexpr Color kHover = Hex(0x575757);      // a control under the pointer
constexpr Color kHover2 = Hex(0x808080);
constexpr Color kForeground = Hex(0xC0C0C0); // text
constexpr Color kForegroundDim = Hex(0x6E6E6E);
constexpr Color kSelect = Hex(0x0070E0);     // what's selected, the primary button
constexpr Color kSelectHover = Hex(0x0E86FF);
constexpr Color kSelectPress = Hex(0x0050A0);
constexpr Color kWarning = Hex(0xFFB800);
constexpr Color kError = Hex(0xE00000);
constexpr Color kSuccess = Hex(0x1FE44B);
constexpr Color kAccentBlue = Hex(0x26BBFF);
}  // namespace ue

void SetPalette(rex::ui::Palette& p) {
  p.accent = ue::kDropdown;  // the SDK's buttons are its accent: Unreal's are grey, blue only for the primary one
  p.button_alpha = 1.0f;
  p.accent_hovered = ue::kHover;
  p.accent_active = ue::kRecessed;
  p.panel = ue::kPanel;
  p.panel_popup = Hex(0x1A1A1A, 0.98f);
  p.text = ue::kForeground;
  p.text_muted = Hex(0xC0C0C0, 0.6f);
  p.text_disabled = ue::kForegroundDim;
  p.border = ue::kTitle;
  p.success = ue::kSuccess;
  p.warning = ue::kWarning;
  p.error = ue::kError;
  p.info = ue::kAccentBlue;
  p.highlight = ue::kSelectHover;
  p.shadow = Hex(0x000000, 0.0f);
  p.overlay_dim = Hex(0x000000, 0.45f);

  rex::ui::ControlPalette& c = p.controls;
  c.frame = ue::kInput;
  c.frame_hovered = ue::kRecessed;
  c.frame_active = ue::kRecessed;
  c.title = ue::kTitle;
  c.title_collapsed = ue::kTitle;
  c.title_active = ue::kRecessed;
  c.menu_bar = ue::kRecessed;
  c.scrollbar = Hex(0x151515, 0.6f);
  c.scrollbar_grab = ue::kDropdown;
  c.scrollbar_grab_hovered = ue::kHover;
  c.scrollbar_grab_active = ue::kHover2;
  c.check_mark = ue::kSelectHover;
  c.slider_grab = ue::kSelect;
  c.slider_grab_active = ue::kSelectHover;
  // ImGui's one color for a selected row and a section's header: Unreal's selection blue, toned down so a header
  // doesn't shout and a selected row in a tree or list still reads at a glance.
  c.header = Hex(0x0070E0, 0.42f);
  c.header_hovered = ue::kDropdown;
  c.header_active = ue::kSelect;
  c.separator = ue::kRecessed;
  c.separator_hovered = ue::kSelect;
  c.separator_active = ue::kSelectHover;
  c.resize_grip = Hex(0x575757, 0.4f);
  c.resize_grip_hovered = Hex(0x0070E0, 0.7f);
  c.resize_grip_active = ue::kSelectHover;
  c.tab = ue::kRecessed;
  c.tab_hovered = ue::kDropdown;
  c.tab_active = ue::kPanel;
  c.tab_unfocused = ue::kRecessed;
  c.tab_unfocused_active = ue::kPanel;
  c.plot_lines = ue::kForeground;
  c.plot_lines_hovered = ue::kSelectHover;
  c.plot_histogram = ue::kSelect;
  c.plot_histogram_hovered = ue::kSelectHover;
  c.selection = Hex(0x0070E0, 0.55f);
  c.table_header = ue::kHeader;
  c.table_border_strong = ue::kTitle;
  c.table_border_light = ue::kRecessed;
  c.table_row = Hex(0x000000, 0.0f);
  c.table_row_alt = Hex(0xFFFFFF, 0.025f);
  c.text_link = ue::kAccentBlue;
  c.tree_lines = Hex(0x575757, 0.6f);
  c.nav_cursor = ue::kSelect;
  c.nav_windowing_highlight = Hex(0xFFFFFF, 0.7f);
  c.nav_windowing_dim = Hex(0x000000, 0.45f);
}

// Square windows, controls rounded as Unreal rounds them (4 pixels), and its taller inputs.
void SetMetrics(rex::ui::Metrics& m) {
  m.window_rounding = 0.0f;
  m.rounding = 4.0f;
  m.frame_rounding = 4.0f;
  m.child_rounding = 4.0f;
  m.popup_rounding = 4.0f;
  m.grab_rounding = 2.0f;
  m.border = 1.0f;
  m.window_padding = {8.0f, 8.0f};
  m.item_spacing = {8.0f, 5.0f};
  m.frame_padding = {6.0f, 4.0f};
  m.window_alpha.overlay = 1.0f;
  m.window_alpha.panel = 1.0f;
}

// The ImGui colors the UI system's style leaves alone, set once: it never writes them back.
void SetImGuiExtras(ImGuiStyle& style) {
  const auto set = [&style](ImGuiCol slot, Color color) { style.Colors[slot] = rex::ui::ToImVec4(color); };
  set(ImGuiCol_TabSelectedOverline, ue::kSelect);
  set(ImGuiCol_TabDimmedSelectedOverline, Hex(0x0070E0, 0.0f));
  set(ImGuiCol_DragDropTarget, ue::kSelectHover);
  set(ImGuiCol_InputTextCursor, ue::kForeground);
  style.TabBarOverlineSize = 2.0f;
  style.TabBorderSize = 0.0f;
  style.FrameBorderSize = 0.0f;
  style.PopupBorderSize = 1.0f;
  style.ScrollbarSize = 12.0f;
  style.GrabMinSize = 10.0f;
  style.SeparatorTextBorderSize = 1.0f;
}

}  // namespace

Look CurrentLook() {
  const Look look = g_look.load();
  if (look != Look::kPlain) return look;
  return ui::glass::Enabled() ? Look::kGlass : Look::kPlain;
}

const GraphLook* CurrentGraphLook() {
  switch (CurrentLook()) {
    case Look::kUnreal: return &kUnrealGraph;
    case Look::kCustom: return &g_custom.graph;
    default: return nullptr;
  }
}

const ViewportLook& CurrentViewportLook() {
  static const ViewportLook kStage{};
  return CurrentLook() == Look::kCustom ? g_custom.viewport : kStage;
}

void ApplyUnrealLook(rex::ui::IUISystem& ui) {
  rex::ui::Style& style = ui.GetStyle();
  SetPalette(style.palette);
  SetMetrics(style.metrics);
  style.console.completion_highlight = Hex(0x0070E0, 0.6f);
  if (ImGuiContext* context = ui.GetImGuiIO().Ctx) SetImGuiExtras(context->Style);
  g_look = Look::kUnreal;
}

void ApplyCustomLook(const CustomLook& look) {
  g_custom = look;
  g_look = Look::kCustom;
}

}  // namespace rexfabric
