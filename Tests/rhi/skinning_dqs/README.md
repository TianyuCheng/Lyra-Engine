# GPU Skinning — Dual Quaternion Skinning (DQS)

## What This Test Covers
Validates `SkinningPass` in Dual Quaternion Skinning (`SkinningMode::DQS`) mode, testing conversion of bone matrices to dual quaternions, antipodal neighborhood sign alignment, dual quaternion blending for vertex positions/normals/tangents, and downstream Forward rendering with shadows.

## Use Case
Dual Quaternion Skinning deforms skeletal meshes using blended rigid transformations instead of linear matrix interpolation, preserving volume around joints and eliminating the "candy-wrapper" collapse and pinching artifacts of Linear Blend Skinning under large rotations or twists.

## Test Design
- **Identical fixture to `skinning_lbs`**: Uses the exact same 2-bone procedural cylinder (`16` height rings, smoothstep weights across `v in [0.35, 0.65]`), `-65°` bend animation, lighting, and PBR materials, switching only `SkinningMode::DQS`.
- **Why this isolates DQS**: Matching every parameter with `skinning_lbs` directly isolates dual quaternion math, hemisphere sign correction, and normal/tangent rotation—producing visibly fuller, volume-preserving curvature at the elbow joint compared to LBS.

## Expected Result
- A smooth terracotta-orange cylinder bent `65°` to the right over a gray floor with a matching bent shadow and smooth specular shading, exhibiting preserved cross-sectional volume around the bend with no twisting collapse or inverted normals.

## Reference
![Reference](reference.png "Reference")
