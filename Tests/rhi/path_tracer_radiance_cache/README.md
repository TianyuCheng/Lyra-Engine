# Path Tracer World-Space Radiance Cache

## What This Test Covers
Validates the path tracer (`lyra-pathtracer`) with the world-space spatial hash radiance cache enabled (`enable_radiance_cache = true`), testing `RadianceCache.slang` atomic accumulation (`InterlockedCompareExchange` / `InterlockedAdd`), cache resolution/eviction, and multi-bounce suffix lookup and insertion during Monte Carlo path tracing.

## Use Case
A world-space radiance cache stores and reuses converged multi-bounce indirect lighting in a spatial hash grid (keyed by quantized world position, normal, and distance LOD), allowing deeper diffuse bounces to terminate early with drastically lower variance and fewer ray bounces.

## Test Design
- **Indirect-dominant Cornell Box**: Classic diffuse Cornell Box with red/green walls, two interior boxes, and a warm ceiling area light, configured with `max_bounces = 4`, `samples_per_pixel = 2`, 16 accumulation frames, `radiance_cache_cell_size = 15.0`, `capacity = 262144`, `min_samples = 4`, and 4 A-Trous denoiser iterations.
- **Why this isolates cache correctness**: Multi-bounce indirect illumination (especially color bleeding on the ceiling, shadowed box faces, and corners) exercises both cache insertion on bounce 1 and early-out cache queries on bounces `>= 1`. Broken hashing, race conditions in atomic fixed-point accumulation, or stale cell eviction immediately produce blocky spatial artifacts, fireflies, or darkened indirect bounces.

## Expected Result
- A clean, smoothly denoised Cornell Box matching reference global illumination, with warm ceiling light, green/red indirect color bleeding onto the white interior boxes and walls, and no visible spatial hash cell grid artifacts.

## Reference
![Reference](reference.png "Reference")
