# UI System (ImGui Integration)

## What This Test Covers
Validates Dear ImGui integration across Lyra's RHI backends (`GUIRenderer`), including dynamic vertex/index buffer streaming, font atlas sampling, per-draw scissor rectangle clipping, and alpha-blended 2D UI rendering.

## Use Case
The UI system provides real-time debug overlays, performance profilers, parameter inspectors, and editor panels rendered natively through Lyra's RHI on Vulkan, D3D12, Metal, and SoftGPU.

## Test Design
- Renders a deterministic showcase of standard UI widgets—windows, buttons, sliders, checkboxes, property tables, and hierarchical tree nodes—into the test target.
- **Why this design works**: Combines dense glyph rendering, thin 1-pixel borders, nested scrollable/clipped regions, and translucent window backgrounds to expose scissor-rect coordinate bugs, texture sampling offsets, or vertex buffer offset errors.

## Expected Result
- Clean, legible ImGui windows with crisp text, aligned table columns, properly clipped widget bounds, and accurate alpha blending across all RHI backends.

## Reference
![Reference](reference.png "Reference")
