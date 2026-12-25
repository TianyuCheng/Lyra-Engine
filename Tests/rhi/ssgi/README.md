# SSGI (GTAO + Screen-Space Global Illumination)

## What This Test Covers
Validates `SSGIPass`: horizon-based Ground-Truth Ambient Occlusion (GTAO), screen-space 1-bounce indirect diffuse color bleeding, temporal reprojection accumulation, and joint bilateral spatial denoising.

## Use Case
Screen-Space Global Illumination provides fast, ray-tracing-free contact shadowing (ambient occlusion) and local bounce color bleeding using only the existing depth, normal, and lit color G-buffers.

## Test Design
- Renders a scene with strongly lit colored bounce surfaces adjacent to neutral shadowed geometry and tight geometric crevices, evaluating GTAO horizon marching and screen-space ray marching across depth/normal buffers.
- **Why this design works**: Tight corners verify GTAO crevice darkening while nearby brightly lit colored walls make 1-bounce screen-space color bleeding and edge-preserving bilateral filtering easy to inspect.

## Expected Result
- Soft, grounded contact ambient occlusion in corners and under objects alongside subtle indirect color bleeding onto adjacent neutral surfaces, free from noisy dithering patterns or haloing across depth discontinuities.

## Reference
![Reference](reference.png "Reference")
