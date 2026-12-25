# Reference Path Tracer (Cornell Box)

## What This Test Covers
Validates the Monte Carlo path tracer plugin (`lyra-pathtracer`) end-to-end: BLAS/TLAS acceleration structure builds, inline `RayQuery` multi-bounce tracing (`max_bounces = 4`), BSDF importance sampling, Next-Event Estimation (NEE) with MIS, multi-frame temporal accumulation (16 frames), A-Trous wavelet denoising, and HDR tonemapping.

## Use Case
A physically based Monte Carlo path tracer provides ground-truth global illumination, soft area-light shadows, and color bleeding for offline/interactive reference rendering and validating real-time GI approximations.

## Test Design
- **Classic Cornell Box**: Diffuse white floor/ceiling/back wall, red left wall, green right wall, short and tall interior blocks, and a single emissive ceiling quad.
- **Why this design works**: The Cornell Box is the standard benchmark for global illumination—every pixel's brightness depends on accurate ray-triangle intersection, soft area-light NEE shadow rays, multi-bounce diffuse color bleeding onto the white blocks, and unbiased accumulation/denoising.

## Expected Result
- A cleanly converged, smoothly denoised Cornell Box with bright ceiling area light, soft shadows under both blocks, distinct red and green color bleeding onto the facing sides of the white blocks, and zero black self-intersection acne.

## Reference
![Reference](reference.png "Reference")
