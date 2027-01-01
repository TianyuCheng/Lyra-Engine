#include <imgui.h>
#include <imgui_internal.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

using namespace lyra;
using namespace lyra::ui;

struct PropertySheetState
{
    float max_label_width = 0.0f;
};

static ImGuiContext*                        s_sheet_context = nullptr;
static HashMap<ImGuiID, PropertySheetState> s_sheet_states;

static void sync_property_context()
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (ctx != s_sheet_context) {
        s_sheet_context = ctx;
        s_sheet_states.clear();
    }
}

static float s_current_max_label_len = 0.0f;
static bool  s_is_stacked_layout     = false;

static void begin_property_row(CString label)
{
    float text_width = ImGui::CalcTextSize(label).x;
    if (text_width > s_current_max_label_len) {
        s_current_max_label_len = text_width;
    }

    if (s_is_stacked_layout) {
        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SetNextItemWidth(-1.0f);
    } else if (GImGui->CurrentTable != nullptr) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();

        float avail_width = ImGui::GetContentRegionAvail().x;
        bool  is_clipped  = (text_width > avail_width);

        ImGui::TextUnformatted(label);

        // fallback tooltip if label is clipped in wide mode
        if (is_clipped && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("%s", label);
        }

        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-1.0f);
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
    }
}

static bool draw_vec_row_internal(CString label, float* values, int count, const VectorConfig& config)
{
    bool changed = false;
    ImGui::PushID(label);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{0, 0});

    float  line_height = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2.0f;
    ImVec2 button_size = {line_height + 3.0f, line_height};
    float  width       = ImGui::GetContentRegionAvail().x;
    float  item_width  = (width - static_cast<float>(count - 1) * ImGui::GetStyle().ItemSpacing.x) / static_cast<float>(count);

    const char*  axis_names[] = {"X", "Y", "Z", "W"};
    const ImVec4 colors[]     = {
        ImVec4(0.8f, 0.12f, 0.15f, 1.0f),  // Red
        ImVec4(0.18f, 0.65f, 0.18f, 1.0f), // Green
        ImVec4(0.15f, 0.35f, 0.85f, 1.0f), // Blue
        ImVec4(0.5f, 0.5f, 0.5f, 1.0f)     // Gray
    };

    for (int i = 0; i < count; ++i) {
        if (i > 0) {
            ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x);
        }

        ImGui::PushStyleColor(ImGuiCol_Button, colors[i]);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(colors[i].x * 1.15f, colors[i].y * 1.15f, colors[i].z * 1.15f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(colors[i].x * 0.85f, colors[i].y * 0.85f, colors[i].z * 0.85f, 1.0f));

        if (ImGui::Button(axis_names[i], button_size)) {
            values[i] = config.reset;
            changed   = true;
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine();
        ImGui::SetNextItemWidth(item_width - button_size.x);

        char id_buf[16];
        snprintf(id_buf, sizeof(id_buf), "##%s_%d", axis_names[i], i);
        if (ImGui::DragFloat(id_buf, &values[i], config.speed, config.min, config.max, "%.2f")) {
            changed = true;
        }
    }

    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

static ImGuiColorEditFlags to_imgui_color_flags(const ColorConfig& config)
{
    ImGuiColorEditFlags flags = ImGuiColorEditFlags_None;
    if (config.hdr) flags |= ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float;
    if (!config.alpha) flags |= ImGuiColorEditFlags_NoAlpha;
    if (config.wheel)
        flags |= ImGuiColorEditFlags_PickerHueWheel;
    else
        flags |= ImGuiColorEditFlags_PickerHueBar;
    if (!config.inputs) flags |= ImGuiColorEditFlags_NoInputs;
    return flags;
}

void lyra::ui::section(CString title, CString icon, ActionRef content)
{
    ImGui::PushID(title);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen |
                               ImGuiTreeNodeFlags_Framed |
                               ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_AllowOverlap |
                               ImGuiTreeNodeFlags_FramePadding;
    ImGui::Spacing();
    char header_buf[128];
    snprintf(header_buf, sizeof(header_buf), "%s %s", icon, title);
    if (ImGui::TreeNodeEx((void*)title, flags, "%s", header_buf)) {
        content();
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void lyra::ui::section(CString title, CString icon, ActionRef header_menu, ActionRef content)
{
    ImGui::PushID(title);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen |
                               ImGuiTreeNodeFlags_Framed |
                               ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_AllowOverlap |
                               ImGuiTreeNodeFlags_FramePadding;
    ImGui::Spacing();
    char header_buf[128];
    snprintf(header_buf, sizeof(header_buf), "%s %s", icon, title);
    bool open = ImGui::TreeNodeEx((void*)title, flags, "%s", header_buf);

    if (ImGui::BeginPopupContextItem("##section_header_menu")) {
        header_menu();
        ImGui::EndPopup();
    }

    float line_height = ImGui::GetFrameHeight();
    float avail_right = ImGui::GetWindowContentRegionMax().x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), avail_right - line_height));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    if (ImGui::SmallButton("...##section_menu_btn")) {
        ImGui::OpenPopup("##section_header_menu");
    }
    ImGui::PopStyleColor();

    if (open) {
        content();
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void lyra::ui::section(CString title, CString icon, bool enabled, ChangeRef<bool> on_toggle, ActionRef header_menu, ActionRef content)
{
    ImGui::PushID(title);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen |
                               ImGuiTreeNodeFlags_Framed |
                               ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_AllowOverlap |
                               ImGuiTreeNodeFlags_FramePadding;
    ImGui::Spacing();
    char header_buf[128];
    snprintf(header_buf, sizeof(header_buf), "%s %s", icon, title);
    bool open = ImGui::TreeNodeEx((void*)title, flags, "%s", header_buf);

    if (ImGui::BeginPopupContextItem("##section_header_menu")) {
        header_menu();
        ImGui::EndPopup();
    }

    float line_height = ImGui::GetFrameHeight();
    float avail_right = ImGui::GetWindowContentRegionMax().x;
    float controls_w  = line_height * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), avail_right - controls_w));

    bool checked = enabled;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 2.0f));
    if (ImGui::Checkbox("##section_enabled", &checked)) {
        on_toggle(checked);
    }
    ImGui::PopStyleVar();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    if (ImGui::SmallButton("...##section_menu_btn")) {
        ImGui::OpenPopup("##section_header_menu");
    }
    ImGui::PopStyleColor();

    if (open) {
        ImGui::BeginDisabled(!enabled);
        content();
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void lyra::ui::properties(ActionRef content, float min_widget_width)
{
    sync_property_context();
    ImGuiID table_id = ImGui::GetID("##LyraProperties");
    auto&   state    = s_sheet_states[table_id];

    // calculate label column width from measured content plus cell padding
    constexpr float default_label_width = 120.0f;

    float label_col_width = (state.max_label_width > 0.0f)
                                ? (state.max_label_width + ImGui::GetStyle().CellPadding.x * 2.0f + 2.0f)
                                : default_label_width;

    float avail_width    = ImGui::GetContentRegionAvail().x;
    float required_width = label_col_width + min_widget_width;

    bool  was_stacked        = s_is_stacked_layout;
    float prev_max_label_len = s_current_max_label_len;

    s_is_stacked_layout     = (avail_width < required_width);
    s_current_max_label_len = 0.0f;

    if (s_is_stacked_layout) {
        ImGui::PushID("##LyraPropertiesStacked");
        content();
        ImGui::PopID();
    } else {
        ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit;
        if (ImGui::BeginTable("##LyraProperties", 2, flags)) {
            ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, label_col_width);
            ImGui::TableSetupColumn("Values", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoResize);
            content();
            ImGui::EndTable();
        }
    }

    // update state with the maximum width observed during this frame
    if (s_current_max_label_len > 0.0f) {
        state.max_label_width = s_current_max_label_len;
    }

    s_current_max_label_len = prev_max_label_len;
    s_is_stacked_layout     = was_stacked;
}

void lyra::ui::vec4(CString label, Vector4& value, const VecConfig& config)
{
    begin_property_row(label);
    draw_vec_row_internal(label, &value.x, 4, config);
}

void lyra::ui::vec4(CString label, Vector4& value, ActionRef on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 4, config)) {
        on_change();
    }
}

void lyra::ui::vec4(CString label, Vector4& value, ChangeRef<Vector4> on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 4, config)) {
        on_change(value);
    }
}

void lyra::ui::vec3(CString label, Vector3& value, const VecConfig& config)
{
    begin_property_row(label);
    draw_vec_row_internal(label, &value.x, 3, config);
}

void lyra::ui::vec3(CString label, Vector3& value, ActionRef on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 3, config)) {
        on_change();
    }
}

void lyra::ui::vec3(CString label, Vector3& value, ChangeRef<Vector3> on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 3, config)) {
        on_change(value);
    }
}

void lyra::ui::vec2(CString label, Vector2& value, const VecConfig& config)
{
    begin_property_row(label);
    draw_vec_row_internal(label, &value.x, 2, config);
}

void lyra::ui::vec2(CString label, Vector2& value, ActionRef on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 2, config)) {
        on_change();
    }
}

void lyra::ui::vec2(CString label, Vector2& value, ChangeRef<Vector2> on_change, const VecConfig& config)
{
    begin_property_row(label);
    if (draw_vec_row_internal(label, &value.x, 2, config)) {
        on_change(value);
    }
}

void lyra::ui::number(CString label, float& value, const ScalarConfig& config)
{
    begin_property_row(label);
    ImGui::DragFloat((String("##") + label).c_str(), &value, config.speed, config.min, config.max, "%.2f");
}

void lyra::ui::number(CString label, float& value, ActionRef on_change, const ScalarConfig& config)
{
    begin_property_row(label);
    if (ImGui::DragFloat((String("##") + label).c_str(), &value, config.speed, config.min, config.max, "%.2f")) {
        on_change();
    }
}

void lyra::ui::integer(CString label, int& value, int speed, int min, int max)
{
    begin_property_row(label);
    ImGui::DragInt((String("##") + label).c_str(), &value, static_cast<float>(speed), min, max);
}

void lyra::ui::integer(CString label, int& value, ActionRef on_change, int speed, int min, int max)
{
    begin_property_row(label);
    if (ImGui::DragInt((String("##") + label).c_str(), &value, static_cast<float>(speed), min, max)) {
        on_change();
    }
}

void lyra::ui::color(CString label, Vector3& rgb, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config) | ImGuiColorEditFlags_NoAlpha;
    ImGui::ColorEdit3((String("##") + label).c_str(), &rgb.x, flags);
}

void lyra::ui::color(CString label, Vector3& rgb, ActionRef on_change, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config) | ImGuiColorEditFlags_NoAlpha;
    if (ImGui::ColorEdit3((String("##") + label).c_str(), &rgb.x, flags)) {
        on_change();
    }
}

void lyra::ui::color(CString label, Vector4& rgba, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config);
    ImGui::ColorEdit4((String("##") + label).c_str(), &rgba.x, flags);
}

void lyra::ui::color(CString label, Vector4& rgba, ActionRef on_change, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config);
    if (ImGui::ColorEdit4((String("##") + label).c_str(), &rgba.x, flags)) {
        on_change();
    }
}

void lyra::ui::color_picker(CString label, Vector3& rgb, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config) | ImGuiColorEditFlags_NoAlpha;
    ImGui::ColorPicker3((String("##") + label).c_str(), &rgb.x, flags);
}

void lyra::ui::color_picker(CString label, Vector3& rgb, ActionRef on_change, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config) | ImGuiColorEditFlags_NoAlpha;
    if (ImGui::ColorPicker3((String("##") + label).c_str(), &rgb.x, flags)) {
        on_change();
    }
}

void lyra::ui::color_picker(CString label, Vector4& rgba, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config);
    ImGui::ColorPicker4((String("##") + label).c_str(), &rgba.x, flags);
}

void lyra::ui::color_picker(CString label, Vector4& rgba, ActionRef on_change, const ColorConfig& config)
{
    begin_property_row(label);
    ImGuiColorEditFlags flags = to_imgui_color_flags(config);
    if (ImGui::ColorPicker4((String("##") + label).c_str(), &rgba.x, flags)) {
        on_change();
    }
}

void lyra::ui::toggle(CString label, bool& value)
{
    begin_property_row(label);
    ImGui::Checkbox((String("##") + label).c_str(), &value);
}

void lyra::ui::toggle(CString label, bool& value, ChangeRef<bool> on_toggle)
{
    begin_property_row(label);
    if (ImGui::Checkbox((String("##") + label).c_str(), &value)) {
        on_toggle(value);
    }
}

void lyra::ui::text(CString label, char* buffer, usize buffer_size)
{
    begin_property_row(label);
    ImGui::InputText((String("##") + label).c_str(), buffer, buffer_size);
}

void lyra::ui::text(CString label, char* buffer, usize buffer_size, ActionRef on_commit)
{
    begin_property_row(label);
    if (ImGui::InputText((String("##") + label).c_str(), buffer, buffer_size, ImGuiInputTextFlags_EnterReturnsTrue)) {
        on_commit();
    }
}

void lyra::ui::dropdown(CString label, CString current_item, const CString* items, usize count, ChangeRef<usize> on_select)
{
    begin_property_row(label);
    String label_id = String("##") + label;
    if (ImGui::BeginCombo(label_id.c_str(), current_item ? current_item : "")) {
        for (usize i = 0; i < count; ++i) {
            bool is_selected = (current_item && items[i] && std::strcmp(current_item, items[i]) == 0);
            if (ImGui::Selectable(items[i], is_selected)) {
                on_select(i);
            }
            if (is_selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
}

void lyra::ui::field(CString label, ActionRef content)
{
    begin_property_row(label);
    ImGui::PushID(label);
    content();
    ImGui::PopID();
}
