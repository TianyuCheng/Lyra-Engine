#include <imgui.h>
#include <imgui_internal.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/UISystem/Widgets/UIDock.h>

using namespace lyra;
using namespace lyra::ui;
using namespace lyra::ui::workspace;

struct WorkspaceNodes
{
    ImGuiID main   = 0;
    ImGuiID left   = 0;
    ImGuiID right  = 0;
    ImGuiID top    = 0;
    ImGuiID bottom = 0;
};

static WorkspaceNodes        g_nodes;
static ImGuiContext*         s_dock_context               = nullptr;
static bool                  s_is_building_default_layout = false;
static bool                  s_has_default_layout         = false;
static bool                  s_pending_reset              = false;
static HashMap<String, Area> s_dock_registrations;

static void sync_dock_context()
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (ctx != s_dock_context) {
        s_dock_context               = ctx;
        g_nodes                      = {};
        s_is_building_default_layout = false;
        s_has_default_layout         = false;
        s_pending_reset              = false;
        s_dock_registrations.clear();
    }
}

static ImGuiID get_area_node(Area area)
{
    // clang-format off
    switch (area) {
        case Area::Main:   return g_nodes.main;
        case Area::Left:   return g_nodes.left ? g_nodes.left : g_nodes.main;
        case Area::Right:  return g_nodes.right ? g_nodes.right : g_nodes.main;
        case Area::Top:    return g_nodes.top ? g_nodes.top : g_nodes.main;
        case Area::Bottom: return g_nodes.bottom ? g_nodes.bottom : g_nodes.main;
    }
    // clang-format on
    return g_nodes.main;
}

void lyra::ui::workspace::dockspace(DockSpaceFlags flags, const WorkspaceLayout& default_layout)
{
    sync_dock_context();
    ImGuiDockNodeFlags im_flags = ImGuiDockNodeFlags_None;
    if (flags.contains(DockSpaceFlag::PassthruCentralNode)) {
        im_flags |= ImGuiDockNodeFlags_PassthruCentralNode;
    }
    if (flags.contains(DockSpaceFlag::NoDockingInCentralNode)) {
        im_flags |= ImGuiDockNodeFlags_NoDockingInCentralNode;
    }
    if (flags.contains(DockSpaceFlag::NoSplit)) {
        im_flags |= ImGuiDockNodeFlags_NoSplit;
    }
    if (flags.contains(DockSpaceFlag::NoResize)) {
        im_flags |= ImGuiDockNodeFlags_NoResize;
    }
    if (flags.contains(DockSpaceFlag::AutoHideTabBar)) {
        im_flags |= ImGuiDockNodeFlags_AutoHideTabBar;
    }

    ImGuiID dockspace_id = ImGui::GetMainViewport()->ID;
    ImGui::DockSpaceOverViewport(dockspace_id, ImGui::GetMainViewport(), im_flags);

    auto node        = ImGui::DockBuilderGetNode(dockspace_id);
    bool needs_build = s_pending_reset || node == nullptr || (node->ChildNodes[0] == nullptr && node->ChildNodes[1] == nullptr);

    if (needs_build) {
        s_is_building_default_layout = true;

        ImGui::DockBuilderRemoveNode(dockspace_id);
        ImGui::DockBuilderAddNode(dockspace_id, im_flags | ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspace_id, ImGui::GetMainViewport()->Size);

        ImGuiID center_id = dockspace_id;
        ImGuiID left_id   = 0;
        ImGuiID right_id  = 0;
        ImGuiID top_id    = 0;
        ImGuiID bottom_id = 0;

        if (default_layout.top > 0.0f) {
            top_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Up, default_layout.top, nullptr, &center_id);
        }

        if (default_layout.left_full_height) {
            if (default_layout.left > 0.0f) {
                left_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Left, default_layout.left, nullptr, &center_id);
            }
            if (default_layout.bottom > 0.0f) {
                bottom_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Down, default_layout.bottom, nullptr, &center_id);
            }
            if (default_layout.right > 0.0f) {
                right_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Right, default_layout.right, nullptr, &center_id);
            }
        } else {
            if (default_layout.bottom > 0.0f) {
                bottom_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Down, default_layout.bottom, nullptr, &center_id);
            }
            if (default_layout.left > 0.0f) {
                left_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Left, default_layout.left, nullptr, &center_id);
            }
            if (default_layout.right > 0.0f) {
                right_id = ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Right, default_layout.right, nullptr, &center_id);
            }
        }

        g_nodes.main   = center_id;
        g_nodes.left   = left_id;
        g_nodes.right  = right_id;
        g_nodes.top    = top_id;
        g_nodes.bottom = bottom_id;

        // dock previously registered panels into their default areas
        for (const auto& [title, area] : s_dock_registrations) {
            ImGuiID target = get_area_node(area);
            if (target != 0) {
                ImGui::DockBuilderDockWindow(title.c_str(), target);
            }
        }

        ImGui::DockBuilderFinish(dockspace_id);
        s_is_building_default_layout = false;
        s_has_default_layout         = true;
        s_pending_reset              = false;
    }
}

void lyra::ui::workspace::dock_default(CString panel_title, Area area)
{
    sync_dock_context();
    if (!panel_title || *panel_title == '\0') {
        return;
    }

    bool is_new = (s_dock_registrations.find(panel_title) == s_dock_registrations.end());

    // store association for reset_layout()
    s_dock_registrations[panel_title] = area;

    // dock immediately during default layout build, or on a panel's first frame
    // right after a default layout was built before panels were registered
    if (s_is_building_default_layout || (s_has_default_layout && is_new)) {
        ImGuiID target = get_area_node(area);
        if (target != 0) {
            ImGui::DockBuilderDockWindow(panel_title, target);
            ImGui::SetNextWindowDockID(target, ImGuiCond_FirstUseEver);
        }
    }
}

void lyra::ui::workspace::reset_layout()
{
    sync_dock_context();
    s_pending_reset = true;
}

bool lyra::ui::workspace::is_dockspace_ready()
{
    ImGuiID dockspace_id = ImGui::GetMainViewport()->ID;
    return ImGui::DockBuilderGetNode(dockspace_id) != nullptr;
}
