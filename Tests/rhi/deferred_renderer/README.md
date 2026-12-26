# Deferred Renderer

## What This Test Covers
Validates the Deferred renderer plugin (`lyra-deferred`) end-to-end: multi-target G-buffer rasterization (Albedo/Metallic, Normal/Roughness, Material Info, Depth), cascaded shadow mapping, atmospheric sky rendering, deferred PBR lighting resolve, and HDR tonemapping.

## Use Case
Deferred shading decouples geometry rasterization from lighting evaluation so complex multi-light scenes evaluate PBR shading once per visible screen pixel rather than per overlapping mesh fragment.

## Test Design
- Renders a clean procedural benchmark scene containing a cube, a sphere, and a ground plane lit by a directional sun light under a physical sky dome.
- **Why this design works**: Mirrors `forward_renderer` with identical geometry and lighting so G-buffer encoding/decoding, world-position reconstruction from depth, shadow evaluation, and PBR shading can be compared directly against Forward shading parity.

## Expected Result
- A sunlit cube and sphere resting on a ground plane under a blue atmospheric sky, casting crisp directional shadows with smooth PBR diffuse/specular response and no G-buffer normal or depth-reconstruction artifacts.

## Reference
![Reference](reference.png "Reference")
