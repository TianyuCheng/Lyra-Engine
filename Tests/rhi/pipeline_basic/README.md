# Basic Graphics Pipeline

## What This Test Covers
Verifies the most primitive end-to-end graphics pipeline across all RHI backends: shader compilation, pipeline layout and `GPURenderPipeline` creation, vertex/index/attribute setup, render pass clear, and basic triangle rasterization (no culling, multisampling, or depth/stencil testing).

## Test Design
- Draws a single vertex-colored triangle centered in the viewport with minimal fixed-function state.
- **Why this design works**: Serves as the foundational smoke test for any RHI backend; if shaders, viewport Y-flip conventions, vertex attribute interpolation, or color target readback are broken, this test fails first with zero complicating subsystems.

## Expected Result
- A single smoothly RGB-interpolated triangle centered against the cleared background, with consistent vertex winding and vertical orientation across all backends.

## Reference
![Reference](reference.png "Reference")
