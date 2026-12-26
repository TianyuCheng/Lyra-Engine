# UI System & Editor

The **UI Subsystem** (`Lyra/UISystem/`) provides a plugin-backed immediate-mode GUI renderer (`GUIAPI`) and a theme-aware C++ widget library (`lyra::ui` under `Lyra/UISystem/Widgets/`), powering applications such as `Modules/Toolkit/Editor` and `Modules/Toolkit/Player`.

> **SDK Boundary**: The installed `Lyra-Engine` SDK intentionally does **not** ship Dear ImGui headers or expose raw ImGui context accessors. All editor panels, feature inspectors, and user project overlays must be authored using `lyra::ui` widgets and let `UILayer` manage the UI context lifecycle.

---

## 1. UI Renderer (`GUIAPI` & `GUIRenderer`)

`GUIAPI` (`Lyra/UISystem/Renderer/GUIAPI.h`) abstracts the UI rendering backend, implemented by `Modules/UISystem/ImGui`:

- **Lifecycle**: `create_gui(GUIDescriptor)` (supporting `docking`, `viewports`, `font_size`, `width`, `height`, `format`, and `layout_path` for layout persistence—leave empty to disable saving), `delete_gui()`, `update_gui()`, `resize_gui()`.
- **Frame & Viewport Rendering**: `new_frame()`, `end_frame()`, `has_draw_data()` (used after `end_frame()` to decide whether to composite an overlay pass), `render_main_viewport(gui, cmdbuffer, backbuffer, load_op)`, and `render_side_viewports(gui)`.
- **Texture Registration**: `create_texture()` / `delete_texture()` bridge RHI `GPUTextureHandle` / `GPUTextureViewHandle` into `GUITextureHandle` for displaying render targets and asset thumbnails in UI panels.

`UILayer` (`Lyra/Runtime/UILayer.h`) wraps `OwnedResource<GUIRenderer>`, registers `GUIRenderer*` into `AppContext::services`, and drives `new_frame()` / `end_frame()` / `resize()` automatically across `AppEvent::UI_PRE`, `AppEvent::UI`, and `AppEvent::UI_POST`.

---

## 2. Widget Library (`Lyra/UISystem/Widgets/`)

Engine-level UI widgets live in `namespace lyra::ui` and accept zero-allocation `FunctionRef` callbacks (`ActionRef`, `ChangeRef<T>`):

- **Core, Layout & Docking**: `UI.h` (`panel`, `menubar`, `menu`, `modal`, `canvas`, `image`, drag-and-drop, 2D draw primitives), `UILayout.h`, `UIDock.h`, `UIIcons.h`, `UIEnums.h`.
- **Controls & Property Inspectors**: `UIControls.h` (`button`, `icon_button`, `toggle_switch`, `checkbox`, `search_bar`, `slider`, `badge`, `card`, `breadcrumb`, `segmented_control`), `UIProperty.h` (`section`, `properties`, `number`, `integer`, `vec2`, `vec3`, `color`, `toggle`, `dropdown`, `enumeration`), `UITree.h`, `UIDialog.h`, `UICommand.h`.
- **Viewport & Graph Tools**: `UIGizmo.h` (3D transform manipulation gizmos) and `UINodeEditor.h` / `UINodeEnums.h` (node-graph authoring).

---

## 3. Editor Application (`Modules/Toolkit/Editor`)

`Modules/Toolkit/Editor` is an `AppAPI` plugin (`lyra-editor`) loaded by `lyra edit`, combining `UILayer` with docked workspace panels:
- **Panels (`Modules/Toolkit/Editor/Panels/`)**: `SceneView`, `HierarchyView`, `InspectorView`, `AssetBrowserView`, and `ConsoleView`.
- **Editor Rendering (`Modules/Toolkit/Editor/Renderer.h`)**: Integrates `RenderWorld` multi-view rendering (`RenderViewID`) with `SceneView` viewports, selection/picking targets, and `UIGizmo` overlays.

---

## 4. Practical Example: Building a Custom Panel with `lyra::ui` & `UILayer`

The following example initializes `UILayer` with persistent layout storage and draws a custom settings panel during `AppEvent::UI`:

```cpp
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

using namespace lyra;

struct DebugOverlay
{
    bool    show_grid = true;
    float   exposure  = 1.0f;
    Vector3 tint      = Vector3(1.0f);

    void draw(AppContext&)
    {
        ui::panel("Scene Controls", [&]() {
            ui::section("Environment", LYRA_ICON_SETTINGS, [&]() {
                ui::properties([&]() {
                    ui::toggle("Show Grid", show_grid);
                    ui::number("Exposure", exposure, {.speed = 0.05f, .min = 0.1f, .max = 10.0f});
                    ui::color("Ambient Tint", tint);
                });
            });

            ui::button("Reset Defaults", [&]() {
                show_grid = true;
                exposure  = 1.0f;
                tint      = Vector3(1.0f);
            });
        });
    }
};

void attach_ui(Application& app, UILayer& ui_layer, DebugOverlay& overlay)
{
    // UILayer manages GUIRenderer lifecycle (configured with GUIDescriptor::layout_path)
    app.bind(ui_layer);

    // Draw widgets during AppEvent::UI (between UI_PRE new_frame and UI_POST end_frame)
    app.bind<AppEvent::UI, &DebugOverlay::draw>(overlay);
}
```

When compositing UI into a render pass (such as a standalone player HUD), check `gui->has_draw_data()` after `end_frame()` so empty frames skip the overlay pass completely.
