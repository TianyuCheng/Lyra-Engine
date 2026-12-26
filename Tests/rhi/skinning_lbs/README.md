# GPU Skinning — Linear Blend Skinning (LBS)

## What This Test Covers
Validates `SkinningPass` in Linear Blend Skinning (`SkinningMode::LBS`) mode, testing skeletal animation evaluation, per-vertex joint index (`UINT16x4`) and bone weight (`FLOAT32x4`) buffers, compute-based vertex position/normal/tangent deformation, and downstream Forward rendering with shadows.

## Use Case
Linear Blend Skinning is the standard real-time character and skeletal mesh deformation method, blending up to 4 bone transform matrices per vertex in a compute pass so deformed meshes feed seamlessly into shadow maps, G-buffers, and forward shading.

## Test Design
- **2-bone bent procedural cylinder**: A 16-ring vertical cylinder (`height = 4.0`, `radius = 0.45`) with smoothstep joint weights blending smoothly between `root` and `upper` across the middle rings (`v in [0.35, 0.65]`), bent by `-65°` around the Z axis.
- **Lit against a ground plane**: Illuminated by a strong directional sun light with shadows enabled and a terracotta-orange PBR material (`roughness = 0.35`) over a neutral floor.
- **Why this isolates LBS**: A clean cylindrical tube bent at a single joint makes vertex deformation, smooth normal/tangent re-orientation (visible via specular highlights), shadow-map consistency, and characteristic LBS volume pinching at the inner bend easy to verify visually.

## Expected Result
- A smooth terracotta-orange cylinder standing on a gray floor, bent cleanly to the right by `65°` at its midpoint, casting a matching bent shadow onto the floor with smooth specular highlights along the curved surface and no exploded or un-skinned vertices.

## Reference
![Reference](reference.png "Reference")
