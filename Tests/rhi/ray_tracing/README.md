# Inline Ray Tracing (`RayQuery`)

## What This Test Covers
Verifies primitive inline ray tracing (`RayQuery<RAY_FLAG_NONE>`) inside a compute shader, including triangle BLAS and TLAS acceleration structure builds, `RaytracingAccelerationStructure` binding, `TraceRayInline()`, `Proceed()`, `CommittedStatus()`, and `CommittedTriangleBarycentrics()`.

## Test Design
- Builds a single unit-cube triangle BLAS and an identity-transform TLAS instance viewed by a perspective camera at `(3, 3, 3)`.
- Dispatches an `8×8` compute grid that traces one primary ray per pixel against the TLAS and writes `(1 - u - v, u, v)` triangle barycentrics directly to an `RWTexture2D<float4>` output target (transparent black on miss).
- **Why this design works**: Eliminating lighting, materials, and secondary bounces isolates acceleration structure geometry layout, ray-triangle intersection, barycentric coordinate ordering, and cross-backend parity (Vulkan, D3D12, Metal, SoftGPU).

## Expected Result
- A 3D cube centered in the viewport over a black background, with each visible face composed of two triangles shaded in smooth red-green-blue barycentric gradients.

## Reference
![Reference](reference.png "Reference")
