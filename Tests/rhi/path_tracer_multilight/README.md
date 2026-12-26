# Path Tracer — Multi-Light ReSTIR DI (Pillar Hall)

## What This Test Covers
Validates `lyra-pathtracer` with ReSTIR DI (`enable_restir_di = true`): initial Weighted Reservoir Sampling (RIS) light candidate generation, temporal reservoir reprojection and reuse, spatial neighbor resampling with visibility validation, and direct+indirect path tracing integration.

## Use Case
ReSTIR DI (Reservoir-based Spatio-Temporal Importance Resampling for Direct Illumination) scales real-time ray-traced direct lighting to hundreds or thousands of emissive area lights at 1 SPP by sharing good light samples across frames and neighboring pixels.

## Test Design
- **Procedural Pillar Hall**: A 3×3 grid of occluding columns, low crates, and 63 multi-height emissive fixtures (`756` emissive triangles) rendered at `samples_per_pixel = 1` over 16 accumulation frames with 4 A-Trous denoiser passes.
- **Why this design works**: Uniformly sampling `756` emissive triangles at 1 SPP would produce extreme noise and missed local lights; the dense occluding pillars specifically stress ReSTIR visibility reuse and geometric similarity checks so occluded neighbor light samples do not leak light around corners.

## Expected Result
- A richly illuminated hall with crisp multi-colored local lighting pools and soft multi-light shadows around the columns and crates, cleanly converged at 1 SPP without bright light-leakage halos behind occluding pillars.

## Reference
![Reference](reference.png "Reference")
