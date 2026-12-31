#include <Lyra/UISystem/Widgets/UI.h>
#include <Lyra/UISystem/Widgets/UIInternals.h>

using namespace lyra;
using namespace lyra::ui;

// =============================================================================
// 1. Panels & Viewport
// =============================================================================

static ImGuiMouseButton to_imgui_mouse_button(MouseButton button)
{
    // clang-format off
    switch (button) {
        case MouseButton::LEFT:   return ImGuiMouseButton_Left;
        case MouseButton::RIGHT:  return ImGuiMouseButton_Right;
        case MouseButton::MIDDLE: return ImGuiMouseButton_Middle;
        default:                  return ImGuiMouseButton_Left;
    }
    // clang-format on
}

static ImGuiKey to_imgui_key_button(KeyButton button)
{
    // clang-format off
    switch (button) {
        case KeyButton::TAB:           return ImGuiKey_Tab;
        case KeyButton::ESC:           return ImGuiKey_Escape;
        case KeyButton::SPACE:         return ImGuiKey_Space;
        case KeyButton::BACKSPACE:     return ImGuiKey_Backspace;
        case KeyButton::DEL:           return ImGuiKey_Delete;
        case KeyButton::ENTER:         return ImGuiKey_Enter;
        case KeyButton::PAGE_UP:       return ImGuiKey_PageUp;
        case KeyButton::PAGE_DOWN:     return ImGuiKey_PageDown;
        case KeyButton::HOME:          return ImGuiKey_Home;
        case KeyButton::END:           return ImGuiKey_End;
        case KeyButton::PAUSE:         return ImGuiKey_Pause;
        case KeyButton::NUM_LOCK:      return ImGuiKey_NumLock;
        case KeyButton::CAPS_LOCK:     return ImGuiKey_CapsLock;
        case KeyButton::SCROLL_LOCK:   return ImGuiKey_ScrollLock;

        case KeyButton::ALT:           return ImGuiKey_ModAlt;
        case KeyButton::CTRL:          return ImGuiKey_ModCtrl;
        case KeyButton::SHIFT:         return ImGuiKey_ModShift;
        case KeyButton::SUPER:         return ImGuiKey_ModSuper;

        case KeyButton::A:             return ImGuiKey_A;
        case KeyButton::B:             return ImGuiKey_B;
        case KeyButton::C:             return ImGuiKey_C;
        case KeyButton::D:             return ImGuiKey_D;
        case KeyButton::E:             return ImGuiKey_E;
        case KeyButton::F:             return ImGuiKey_F;
        case KeyButton::G:             return ImGuiKey_G;
        case KeyButton::H:             return ImGuiKey_H;
        case KeyButton::I:             return ImGuiKey_I;
        case KeyButton::J:             return ImGuiKey_J;
        case KeyButton::K:             return ImGuiKey_K;
        case KeyButton::L:             return ImGuiKey_L;
        case KeyButton::M:             return ImGuiKey_M;
        case KeyButton::N:             return ImGuiKey_N;
        case KeyButton::O:             return ImGuiKey_O;
        case KeyButton::P:             return ImGuiKey_P;
        case KeyButton::Q:             return ImGuiKey_Q;
        case KeyButton::R:             return ImGuiKey_R;
        case KeyButton::S:             return ImGuiKey_S;
        case KeyButton::T:             return ImGuiKey_T;
        case KeyButton::U:             return ImGuiKey_U;
        case KeyButton::V:             return ImGuiKey_V;
        case KeyButton::W:             return ImGuiKey_W;
        case KeyButton::X:             return ImGuiKey_X;
        case KeyButton::Y:             return ImGuiKey_Y;
        case KeyButton::Z:             return ImGuiKey_Z;

        case KeyButton::UP:            return ImGuiKey_UpArrow;
        case KeyButton::DOWN:          return ImGuiKey_DownArrow;
        case KeyButton::LEFT:          return ImGuiKey_LeftArrow;
        case KeyButton::RIGHT:         return ImGuiKey_RightArrow;

        case KeyButton::D0:            return ImGuiKey_0;
        case KeyButton::D1:            return ImGuiKey_1;
        case KeyButton::D2:            return ImGuiKey_2;
        case KeyButton::D3:            return ImGuiKey_3;
        case KeyButton::D4:            return ImGuiKey_4;
        case KeyButton::D5:            return ImGuiKey_5;
        case KeyButton::D6:            return ImGuiKey_6;
        case KeyButton::D7:            return ImGuiKey_7;
        case KeyButton::D8:            return ImGuiKey_8;
        case KeyButton::D9:            return ImGuiKey_9;

        case KeyButton::F1:            return ImGuiKey_F1;
        case KeyButton::F2:            return ImGuiKey_F2;
        case KeyButton::F3:            return ImGuiKey_F3;
        case KeyButton::F4:            return ImGuiKey_F4;
        case KeyButton::F5:            return ImGuiKey_F5;
        case KeyButton::F6:            return ImGuiKey_F6;
        case KeyButton::F7:            return ImGuiKey_F7;
        case KeyButton::F8:            return ImGuiKey_F8;
        case KeyButton::F9:            return ImGuiKey_F9;
        case KeyButton::F10:           return ImGuiKey_F10;
        case KeyButton::F11:           return ImGuiKey_F11;
        case KeyButton::F12:           return ImGuiKey_F12;

        case KeyButton::APOSTROPHE:    return ImGuiKey_Apostrophe;
        case KeyButton::COMMA:         return ImGuiKey_Comma;
        case KeyButton::MINUS:         return ImGuiKey_Minus;
        case KeyButton::PERIOD:        return ImGuiKey_Period;
        case KeyButton::SLASH:         return ImGuiKey_Slash;
        case KeyButton::BACKSLASH:     return ImGuiKey_Backslash;
        case KeyButton::SEMICOLON:     return ImGuiKey_Semicolon;
        case KeyButton::EQUAL:         return ImGuiKey_Equal;
        case KeyButton::LEFT_BRACKET:  return ImGuiKey_LeftBracket;
        case KeyButton::RIGHT_BRACKET: return ImGuiKey_RightBracket;
        case KeyButton::GRAVE_ACCENT:  return ImGuiKey_GraveAccent;

        default:                       return ImGuiKey_None;
    }
    // clang-format on
}

static FORCE_INLINE ImU32 to_imgui_color(Vector4 color)
{
    return ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, color.w));
}

static ImGuiWindowFlags to_imgui_window_flags(PanelFlags flags)
{
    ImGuiWindowFlags imgui_flags = ImGuiWindowFlags_None;
    if (flags.contains(PanelFlag::NoScrollbar)) {
        imgui_flags |= ImGuiWindowFlags_NoScrollbar;
    }
    if (flags.contains(PanelFlag::NoScrollWithMouse)) {
        imgui_flags |= ImGuiWindowFlags_NoScrollWithMouse;
    }
    if (flags.contains(PanelFlag::MenuBar)) {
        imgui_flags |= ImGuiWindowFlags_MenuBar;
    }
    return imgui_flags;
}

void lyra::ui::set_next_panel_bounds(Vector2 position, Vector2 size)
{
    ImGui::SetNextWindowPos({position.x, position.y});
    ImGui::SetNextWindowSize({size.x, size.y});
}

void lyra::ui::apply_compact_theme()
{
    ImGuiStyle& style  = ImGui::GetStyle();
    ImVec4*     colors = style.Colors;

    // ui config
    style.WindowPadding        = ImVec2(10.0f, 10.0f);
    style.FramePadding         = ImVec2(8.0f, 6.0f);
    style.ItemSpacing          = ImVec2(8.0f, 6.0f);
    style.ItemInnerSpacing     = ImVec2(6.0f, 6.0f);
    style.GrabMinSize          = 10.0f;
    style.DockingSeparatorSize = 6.0f;
    style.IndentSpacing        = 20.0f;

    // corners
    style.WindowRounding    = 6.0f;
    style.ChildRounding     = 6.0f;
    style.FrameRounding     = 4.0f;
    style.PopupRounding     = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.GrabRounding      = 4.0f;
    style.TabRounding       = 4.0f;

    // colors
    colors[ImGuiCol_Text]                 = ImVec4(0.92f, 0.93f, 0.94f, 1.00f);
    colors[ImGuiCol_TextDisabled]         = ImVec4(0.50f, 0.52f, 0.54f, 1.00f);
    colors[ImGuiCol_WindowBg]             = ImVec4(0.14f, 0.14f, 0.16f, 1.00f);
    colors[ImGuiCol_ChildBg]              = ImVec4(0.16f, 0.16f, 0.18f, 1.00f);
    colors[ImGuiCol_PopupBg]              = ImVec4(0.18f, 0.18f, 0.20f, 1.00f);
    colors[ImGuiCol_Border]               = ImVec4(0.28f, 0.29f, 0.30f, 0.60f);
    colors[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]              = ImVec4(0.20f, 0.22f, 0.24f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]       = ImVec4(0.22f, 0.24f, 0.26f, 1.00f);
    colors[ImGuiCol_FrameBgActive]        = ImVec4(0.24f, 0.26f, 0.28f, 1.00f);
    colors[ImGuiCol_TitleBg]              = ImVec4(0.14f, 0.14f, 0.16f, 1.00f);
    colors[ImGuiCol_TitleBgActive]        = ImVec4(0.16f, 0.16f, 0.18f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.14f, 0.14f, 0.16f, 1.00f);
    colors[ImGuiCol_MenuBarBg]            = ImVec4(0.20f, 0.20f, 0.22f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]          = ImVec4(0.16f, 0.16f, 0.18f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab]        = ImVec4(0.24f, 0.26f, 0.28f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.28f, 0.30f, 0.32f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.32f, 0.34f, 0.36f, 1.00f);
    colors[ImGuiCol_CheckMark]            = ImVec4(0.46f, 0.56f, 0.66f, 1.00f);
    colors[ImGuiCol_SliderGrab]           = ImVec4(0.36f, 0.46f, 0.56f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]     = ImVec4(0.40f, 0.50f, 0.60f, 1.00f);
    colors[ImGuiCol_Button]               = ImVec4(0.24f, 0.34f, 0.44f, 1.00f);
    colors[ImGuiCol_ButtonHovered]        = ImVec4(0.28f, 0.38f, 0.48f, 1.00f);
    colors[ImGuiCol_ButtonActive]         = ImVec4(0.32f, 0.42f, 0.52f, 1.00f);
    colors[ImGuiCol_Header]               = ImVec4(0.24f, 0.34f, 0.44f, 1.00f);
    colors[ImGuiCol_HeaderHovered]        = ImVec4(0.28f, 0.38f, 0.48f, 1.00f);
    colors[ImGuiCol_HeaderActive]         = ImVec4(0.32f, 0.42f, 0.52f, 1.00f);
    colors[ImGuiCol_Separator]            = ImVec4(0.28f, 0.29f, 0.30f, 1.00f);
    colors[ImGuiCol_SeparatorHovered]     = ImVec4(0.46f, 0.56f, 0.66f, 1.00f);
    colors[ImGuiCol_SeparatorActive]      = ImVec4(0.46f, 0.56f, 0.66f, 1.00f);
}

void lyra::ui::panel(CString title, ActionRef content)
{
    panel(title, PanelFlag::None, content);
}

void lyra::ui::panel(CString title, PanelFlags flags, ActionRef content)
{
    internal::reset_layout_counters();
    if (ImGui::Begin(title, nullptr, to_imgui_window_flags(flags))) {
        content();
    }
    ImGui::End();
}

void lyra::ui::panel(CString title, bool* p_open, ActionRef content)
{
    panel(title, p_open, PanelFlag::None, content);
}

void lyra::ui::panel(CString title, bool* p_open, PanelFlags flags, ActionRef content)
{
    internal::reset_layout_counters();
    if (ImGui::Begin(title, p_open, to_imgui_window_flags(flags))) {
        content();
    }
    ImGui::End();
}

Vector2 lyra::ui::get_available_space()
{
    ImVec2 s = ImGui::GetContentRegionAvail();
    return Vector2{s.x, s.y};
}

Vector2 lyra::ui::get_mouse_pos()
{
    ImVec2 pos = ImGui::GetMousePos();
    return Vector2{pos.x, pos.y};
}

bool lyra::ui::is_panel_appearing()
{
    return ImGui::IsWindowAppearing();
}

bool lyra::ui::is_panel_hovered()
{
    constexpr uint hovered_flags = ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
                                   ImGuiHoveredFlags_ChildWindows |
                                   ImGuiHoveredFlags_AllowWhenBlockedByPopup;
    return ImGui::IsWindowHovered(hovered_flags);
}

bool lyra::ui::is_panel_focused()
{
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
}

bool lyra::ui::is_any_item_hovered()
{
    return ImGui::IsAnyItemHovered();
}

bool lyra::ui::is_any_item_active()
{
    return ImGui::IsAnyItemActive();
}

// =============================================================================
// 2. Input Queries
// =============================================================================

bool lyra::ui::is_mouse_down(MouseButton button)
{
    return ImGui::IsMouseDown(to_imgui_mouse_button(button));
}

bool lyra::ui::is_mouse_clicked(MouseButton button)
{
    return ImGui::IsMouseClicked(to_imgui_mouse_button(button));
}

bool lyra::ui::is_mouse_released(MouseButton button)
{
    return ImGui::IsMouseReleased(to_imgui_mouse_button(button));
}

bool lyra::ui::is_mouse_double_clicked(MouseButton button)
{
    return ImGui::IsMouseDoubleClicked(to_imgui_mouse_button(button));
}

bool lyra::ui::is_key_down(KeyButton key)
{
    if (key == KeyButton::CTRL) {
        return ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper;
    }
    if (key == KeyButton::SHIFT) {
        return ImGui::GetIO().KeyShift;
    }
    if (key == KeyButton::ALT) {
        return ImGui::GetIO().KeyAlt;
    }
    if (key == KeyButton::SUPER) {
        return ImGui::GetIO().KeySuper;
    }
    return ImGui::IsKeyDown(to_imgui_key_button(key));
}

bool lyra::ui::is_key_pressed(KeyButton key)
{
    if (key == KeyButton::CTRL) {
        return ImGui::IsKeyPressed(ImGuiKey_LeftCtrl, false) || ImGui::IsKeyPressed(ImGuiKey_RightCtrl, false) ||
               ImGui::IsKeyPressed(ImGuiKey_LeftSuper, false) || ImGui::IsKeyPressed(ImGuiKey_RightSuper, false);
    }
    if (key == KeyButton::SHIFT) {
        return ImGui::IsKeyPressed(ImGuiKey_LeftShift, false) || ImGui::IsKeyPressed(ImGuiKey_RightShift, false);
    }
    if (key == KeyButton::ALT) {
        return ImGui::IsKeyPressed(ImGuiKey_LeftAlt, false) || ImGui::IsKeyPressed(ImGuiKey_RightAlt, false);
    }
    if (key == KeyButton::SUPER) {
        return ImGui::IsKeyPressed(ImGuiKey_LeftSuper, false) || ImGui::IsKeyPressed(ImGuiKey_RightSuper, false);
    }
    return ImGui::IsKeyPressed(to_imgui_key_button(key), false);
}

bool lyra::ui::is_key_released(KeyButton key)
{
    if (key == KeyButton::CTRL) {
        return ImGui::IsKeyReleased(ImGuiKey_LeftCtrl) || ImGui::IsKeyReleased(ImGuiKey_RightCtrl) ||
               ImGui::IsKeyReleased(ImGuiKey_LeftSuper) || ImGui::IsKeyReleased(ImGuiKey_RightSuper);
    }
    if (key == KeyButton::SHIFT) {
        return ImGui::IsKeyReleased(ImGuiKey_LeftShift) || ImGui::IsKeyReleased(ImGuiKey_RightShift);
    }
    if (key == KeyButton::ALT) {
        return ImGui::IsKeyReleased(ImGuiKey_LeftAlt) || ImGui::IsKeyReleased(ImGuiKey_RightAlt);
    }
    if (key == KeyButton::SUPER) {
        return ImGui::IsKeyReleased(ImGuiKey_LeftSuper) || ImGui::IsKeyReleased(ImGuiKey_RightSuper);
    }
    return ImGui::IsKeyReleased(to_imgui_key_button(key));
}

bool lyra::ui::is_text_input_active()
{
    return ImGui::GetIO().WantTextInput;
}

bool lyra::ui::is_mouse_captured()
{
    return ImGui::GetIO().WantCaptureMouse;
}

bool lyra::ui::is_keyboard_captured()
{
    return ImGui::GetIO().WantCaptureKeyboard;
}

void lyra::ui::clear_input_keys()
{
    ImGui::GetIO().ClearInputKeys();
}

// =============================================================================
// 3. Texture & Image Display
// =============================================================================

void lyra::ui::image(GUITextureHandle texture, Vector2 size)
{
    ImGui::Image(as_type<ImTextureID>(texture), ImVec2(size.x, size.y));
}

// =============================================================================
// 4. Application Menus
// =============================================================================

void lyra::ui::menubar(ActionRef content)
{
    if (ImGui::BeginMainMenuBar()) {
        content();
        ImGui::EndMainMenuBar();
    }
}

void lyra::ui::menu(CString title, ActionRef content, bool enabled)
{
    if (ImGui::BeginMenu(title, enabled)) {
        content();
        ImGui::EndMenu();
    }
}

void lyra::ui::menu_item(CString title, CString shortcut, ActionRef on_select, bool enabled)
{
    if (ImGui::MenuItem(title, shortcut, false, enabled)) {
        on_select();
    }
}

void lyra::ui::menu_item(CString title, ActionRef on_select, bool enabled)
{
    if (ImGui::MenuItem(title, nullptr, false, enabled)) {
        on_select();
    }
}

void lyra::ui::menu_check_item(CString title, bool is_checked, ChangeRef<bool> on_toggle)
{
    if (ImGui::MenuItem(title, nullptr, &is_checked)) {
        on_toggle(is_checked);
    }
}

// =============================================================================
// 5. Context Menus
// =============================================================================

void lyra::ui::item_context_menu(ActionRef content)
{
    if (GImGui->LastItemData.ID == 0) return;
    if (ImGui::BeginPopupContextItem()) {
        content();
        ImGui::EndPopup();
    }
}

void lyra::ui::panel_context_menu(ActionRef content)
{
    if (ImGui::BeginPopupContextWindow(nullptr, ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        content();
        ImGui::EndPopup();
    }
}

// =============================================================================
// 6. Modals
// =============================================================================

void lyra::ui::open_modal(CString id)
{
    ImGui::OpenPopup(id);
}

void lyra::ui::modal(CString id, bool* p_open, ActionRef content)
{
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(300.0f, 0.0f), ImVec2(FLT_MAX, FLT_MAX));

    if (ImGui::BeginPopupModal(id, p_open, ImGuiWindowFlags_AlwaysAutoResize)) {
        content();
        ImGui::EndPopup();
    }
}

void lyra::ui::close_modal()
{
    ImGui::CloseCurrentPopup();
}

bool lyra::ui::is_modal_active()
{
    return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
}

// =============================================================================
// 7. Geometry & Item Metrics
// =============================================================================

Vector2 lyra::ui::get_cursor_screen_pos()
{
    ImVec2 pos = ImGui::GetCursorScreenPos();
    return {pos.x, pos.y};
}

void lyra::ui::set_cursor_screen_pos(Vector2 pos)
{
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y));
}

Vector2 lyra::ui::get_cursor_pos()
{
    ImVec2 pos = ImGui::GetCursorPos();
    return {pos.x, pos.y};
}

void lyra::ui::set_cursor_pos(Vector2 pos)
{
    ImGui::SetCursorPos(ImVec2(pos.x, pos.y));
}

float lyra::ui::get_font_size()
{
    return ImGui::GetFontSize();
}

float lyra::ui::get_char_width()
{
    ImVec2 sz = ImGui::CalcTextSize("M");
    if (sz.x > 0.0f) {
        return sz.x;
    }
    return ImGui::GetFontSize() * 0.5f;
}

Vector2 lyra::ui::calc_text_size(CString text)
{
    if (!text || *text == '\0') return Vector2(0.0f, 0.0f);
    ImVec2 sz = ImGui::CalcTextSize(text);
    return Vector2(sz.x, sz.y);
}

float lyra::ui::calc_text_width(usize num_chars)
{
    return static_cast<float>(num_chars) * get_char_width();
}

Rect lyra::ui::get_item_rect()
{
    ImVec2 min = ImGui::GetItemRectMin();
    ImVec2 max = ImGui::GetItemRectMax();
    return Rect(Vector2(min.x, min.y), Vector2(max.x, max.y));
}

Vector2 lyra::ui::get_item_rect_min()
{
    ImVec2 min = ImGui::GetItemRectMin();
    return {min.x, min.y};
}

Vector2 lyra::ui::get_item_rect_max()
{
    ImVec2 max = ImGui::GetItemRectMax();
    return {max.x, max.y};
}

Vector2 lyra::ui::get_item_rect_size()
{
    ImVec2 size = ImGui::GetItemRectSize();
    return {size.x, size.y};
}

bool lyra::ui::is_item_hovered()
{
    return ImGui::IsItemHovered();
}

bool lyra::ui::is_item_clicked(MouseButton button)
{
    return ImGui::IsItemClicked(to_imgui_mouse_button(button));
}

bool lyra::ui::is_item_active()
{
    return ImGui::IsItemActive();
}

bool lyra::ui::is_item_visible()
{
    return ImGui::IsItemVisible();
}

// =============================================================================
// 8. Drag and Drop
// =============================================================================

bool lyra::ui::drag_drop_source(CString type, const void* data, usize size)
{
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload(type, data, size);
        if (data) {
            ImGui::TextUnformatted(static_cast<const char*>(data));
        }
        ImGui::EndDragDropSource();
        return true;
    }
    return false;
}

bool lyra::ui::drag_drop_source(CString type, const void* data, usize size, ActionRef preview)
{
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload(type, data, size);
        preview();
        ImGui::EndDragDropSource();
        return true;
    }
    return false;
}

bool lyra::ui::drag_drop_target(CString type, FunctionRef<void(const void* data, usize size)> on_drop)
{
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) {
            on_drop(payload->Data, static_cast<usize>(payload->DataSize));
            ImGui::EndDragDropTarget();
            return true;
        }
        ImGui::EndDragDropTarget();
    }
    return false;
}

// =============================================================================
// 9. Canvas & 2D Custom Drawing
// =============================================================================

void lyra::ui::draw_line(Vector2 p1, Vector2 p2, Vector4 color, float thickness)
{
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->AddLine(ImVec2(p1.x, p1.y), ImVec2(p2.x, p2.y), to_imgui_color(color), thickness);
}

void lyra::ui::draw_rect(Vector2 min, Vector2 max, Vector4 color, bool filled, float rounding, float thickness)
{
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    if (filled) {
        draw_list->AddRectFilled(ImVec2(min.x, min.y), ImVec2(max.x, max.y), to_imgui_color(color), rounding);
    } else {
        draw_list->AddRect(ImVec2(min.x, min.y), ImVec2(max.x, max.y), to_imgui_color(color), rounding, 0, thickness);
    }
}

void lyra::ui::draw_circle(Vector2 center, float radius, Vector4 color, bool filled, float thickness)
{
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    if (filled) {
        draw_list->AddCircleFilled(ImVec2(center.x, center.y), radius, to_imgui_color(color));
    } else {
        draw_list->AddCircle(ImVec2(center.x, center.y), radius, to_imgui_color(color), 0, thickness);
    }
}

void lyra::ui::draw_selection_rect(Vector2 p1, Vector2 p2)
{
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2      min(std::min(p1.x, p2.x), std::min(p1.y, p2.y));
    ImVec2      max(std::max(p1.x, p2.x), std::max(p1.y, p2.y));
    draw_list->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Header, 0.3f));
    draw_list->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Header, 1.0f));
}

void lyra::ui::canvas(CString id, Vector2 size, FunctionRef<void(Vector2 origin, Vector2 canvas_size)> content)
{
    ImGui::PushID(id);
    ImVec2 screen_pos = ImGui::GetCursorScreenPos();
    ImVec2 avail      = ImGui::GetContentRegionAvail();
    ImVec2 canvas_sz(size.x <= 0.0f ? avail.x : size.x, size.y <= 0.0f ? avail.y : size.y);

    ImGui::InvisibleButton("##canvas", canvas_sz);
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->PushClipRect(screen_pos, ImVec2(screen_pos.x + canvas_sz.x, screen_pos.y + canvas_sz.y), true);

    content(Vector2(screen_pos.x, screen_pos.y), Vector2(canvas_sz.x, canvas_sz.y));

    draw_list->PopClipRect();
    ImGui::PopID();
}
