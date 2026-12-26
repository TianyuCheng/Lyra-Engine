#include "helper.h"

#include <Lyra/UISystem/Widgets/UI.h>
#include <Lyra/UISystem/Widgets/UITree.h>
#include <Lyra/UISystem/Renderer/GUITypes.h>
#include <Lyra/UISystem/Widgets/UIControls.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

using namespace lyra;

struct UISystemApp : public TestApp
{
    OwnedResource<GUIRenderer> gui;

    explicit UISystemApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        GUIDescriptor gui_desc{};
        gui_desc.compiler  = *compiler;
        gui_desc.width     = desc.width;
        gui_desc.height    = desc.height;
        gui_desc.font_size = 14.0f;
        gui_desc.docking   = false;
        gui_desc.viewports = false;
        gui                = GUIRenderer::init(gui_desc);
    }

    ~UISystemApp()
    {
        RHI::get_current_device().wait();
        gui.reset();
    }

    void render_ui()
    {
        gui->new_frame();
        ui::apply_compact_theme();

        // panel 1: UI Controls
        ui::set_next_panel_bounds({10.0f, 10.0f}, {460.0f, 520.0f});
        ui::panel("UI Controls", [&]() {
            ui::button("Standard Button", []() {
            },
                ui::ButtonRole::Standard);
            ui::button("Primary Action", []() {
            },
                ui::ButtonRole::Primary);
            ui::button("Delete Item", []() {
            },
                ui::ButtonRole::Danger);

            ui::checkbox("Enable Lighting", true);
            ui::checkbox("Wireframe Mode", false);

            static bool toggle_val = true;
            ui::toggle_switch("hdr_toggle", &toggle_val, "Toggle HDR");

            static float slider_val = 45.0f;
            ui::slider("FOV", &slider_val, 10.0f, 120.0f);

            ui::label("Engine State: Running", ui::StatusRole::Success);
            ui::label("Performance: 60 FPS", ui::StatusRole::Info);
            ui::label("Warning: Test Mode", ui::StatusRole::Warning);
        });

        // panel 2: Properties & Scene Hierarchy
        ui::set_next_panel_bounds({480.0f, 10.0f}, {470.0f, 520.0f});
        ui::panel("Properties & Hierarchy", [&]() {
            ui::section("Transform", "", [&]() {
                ui::properties([&]() {
                    Vector3 pos(1.0f, 2.5f, -3.0f);
                    Vector3 rot(0.0f, 45.0f, 90.0f);
                    Vector3 scale(1.0f, 1.0f, 1.0f);
                    float   roughness = 0.35f;
                    ui::vec3("Position", pos);
                    ui::vec3("Rotation", rot);
                    ui::vec3("Scale", scale);
                    ui::number("Roughness", roughness);
                });
            });

            ui::section("Scene Graph", "", [&]() {
                ui::TreeItemDescriptor root_desc{};
                root_desc.id    = 1;
                root_desc.label = "Scene Root";
                root_desc.flags = ui::TreeNodeFlag::DefaultOpen | ui::TreeNodeFlag::SpanFullWidth;
                ui::tree_node(root_desc, [&]() {
                    ui::tree_node(2, "Main Camera", nullptr, true, true);
                    ui::tree_node(3, "Directional Light", nullptr, false, true);

                    ui::TreeItemDescriptor group_desc{};
                    group_desc.id    = 4;
                    group_desc.label = "Geometry Group";
                    group_desc.flags = ui::TreeNodeFlag::DefaultOpen | ui::TreeNodeFlag::SpanFullWidth;
                    ui::tree_node(group_desc, [&]() {
                        ui::tree_node(5, "Submesh_0", nullptr, false, true);
                        ui::tree_node(6, "Submesh_1", nullptr, false, true);
                    });
                });
            });
        });

        gui->end_frame();
    }

    void update(const WindowInput&) override
    {
        // warm-up frame so auto-fit measurements (such as ui::properties column width) settle into steady state
        render_ui();
        // snapshot frame
        render_ui();
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        auto& device = RHI::get_current_device();

        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmd       = device.create_command_buffer(cmd_desc);

        cmd.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), color_attachment_texture_state()));
        gui->render_main_viewport(cmd, backbuffer.view);
        postprocessing(cmd, backbuffer.texture);
        cmd.submit();
    }
};

TEST_CASE("rhi::vulkan::ui_system" * doctest::description("Rendering ImGui UI controls, properties, and tree nodes."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 960;
    desc.height        = 540;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    UISystemApp(desc).run();
}

#ifdef WIN32
TEST_CASE("rhi::d3d12::ui_system" * doctest::description("Rendering ImGui UI controls, properties, and tree nodes."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 960;
    desc.height        = 540;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    UISystemApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::ui_system" * doctest::description("Rendering ImGui UI controls, properties, and tree nodes."))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 960;
    desc.height        = 540;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    UISystemApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::ui_system" * doctest::description("Rendering ImGui UI controls, properties, and tree nodes."))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 960;
    desc.height        = 540;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    UISystemApp(desc).run();
}
