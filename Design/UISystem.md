# UI System & Editor

The **UI Subsystem** (`Lyra/UISystem/`) provides a plugin-backed immediate-mode GUI renderer (`GUIAPI`) and reusable engine/editor widgets (`Lyra/UISystem/Widgets/`), powering applications such as `Modules/Toolkit/Editor`.

---

## 1. UI Renderer (`GUIAPI`)

`GUIAPI` (`Lyra/UISystem/Renderer/GUIAPI.h`) abstracts the UI rendering backend, implemented by `Modules/UISystem/ImGui`:

- **Lifecycle**: `create_gui(GUIDescriptor)` (supporting `docking`, `viewports`, `font_size`, `width`, `height`, `format`), `delete_gui()`, `update_gui()`, `resize_gui()`.
- **Frame & Viewport Rendering**: `new_frame()`, `end_frame()`, `render_main_viewport(gui, cmdbuffer, backbuffer)`, and `render_side_viewports(gui)` for multi-viewport OS windows.
- **Texture Registration**: `create_texture()` / `delete_texture()` bridge RHI `GPUTextureHandle` / `GPUTextureViewHandle` into `GUITextureHandle` for displaying render targets and asset thumbnails in UI panels.

---

## 2. Widget Library (`Lyra/UISystem/Widgets/`)

Engine-level UI utilities and widgets wrap raw Dear ImGui calls into consistent, theme-aware components:
- **Core & Layout**: `UI.h`, `UILayout.h`, `UIDock.h`, `UIIcons.h`, `UIEnums.h`.
- **Controls & Property Inspectors**: `UIControls.h`, `UIProperty.h`, `UITree.h`, `UIDialog.h`, `UICommand.h`.
- **Viewport & Graph Tools**: `UIGizmo.h` (3D transform manipulation gizmos) and `UINodeEditor.h` / `UINodeEnums.h` (node-graph authoring).

---

## 3. Editor Application (`Modules/Toolkit/Editor`)

`Modules/Toolkit/Editor` builds on `Application`, `UILayer`, `RenderLayer`, and `SceneLayer` to provide a docked scene authoring environment:
- **Panels (`Modules/Toolkit/Editor/Panels/`)**: `SceneView`, `HierarchyView`, `InspectorView`, `AssetBrowserView`, and `ConsoleView`.
- **Editor Rendering (`Modules/Toolkit/Editor/Renderer.h`)**: Integrates `RenderWorld` multi-view rendering (`RenderViewID`) with `SceneView` viewports, selection/picking targets (`RenderFrameOutputs::picking`), and `UIGizmo` overlays.
