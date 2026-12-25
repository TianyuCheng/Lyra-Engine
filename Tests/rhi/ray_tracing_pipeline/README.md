# Ray Tracing Pipeline

## What This Test Covers
Validates dedicated hardware ray tracing pipelines (`GPURayTracingPipeline`), including BLAS/TLAS acceleration structure builds, separate `[shader("raygeneration")]`, `[shader("miss")]`, and `[shader("closesthit")]` stages, Shader Binding Table (SBT) handle retrieval and alignment, `TraceRay()`, and `cmd.trace_rays()`.

## Test Design
- **Single-cube scene**: Builds one triangle BLAS for a unit cube and one identity-transform TLAS instance, viewed by a perspective camera at `(3, 3, 3)`.
- **Minimal 3-group SBT**: Populates a single SBT buffer with aligned raygen, miss, and closest-hit group handles (`max_recursion_depth = 1`).
- **Barycentric shading**: `closesthit_main` writes triangle barycentric coordinates `(1 - u - v, u, v)` directly as RGB, while `miss_main` writes transparent black.
- **Why this design works**: Using a minimal single-bounce pipeline without lighting or materials isolates SBT stride/alignment calculations, shader group handle dispatch, and ray-triangle intersection across Vulkan and D3D12 (Metal is intentionally omitted as it does not expose DXR/Vulkan-style ray tracing pipelines).

## Expected Result
- A 3D cube centered in the viewport over a black background, with each visible triangle face shaded in smooth red-green-blue barycentric gradients matching the `ray_tracing` compute `RayQuery` reference.
- Misaligned SBT offsets or broken hit/miss dispatch results in a completely black frame, corrupted triangles, or validation/device errors.

## Reference
![Reference](reference.png "Reference")
