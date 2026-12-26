# Voxel GI (Voxel Cone Tracing)

## What This Test Covers
Validates `VoxelGIPass`, including 3D voxel grid clearing, screen-space radiance injection, anisotropic 3D mipmap chain generation (`VoxelAnisoMip` across 6 directional faces), 3D texture cone tracing (`VoxelConeTrace` with `Texture3D` trilinear mip sampling), and indirect GI compositing.

## Use Case
Voxel Cone Tracing (VXGI) approximates real-time diffuse and glossy global illumination and soft ambient occlusion without hardware ray tracing by voxelizing scene radiance into a 3D mipmapped volume and marching wide cones through the hierarchy.

## Test Design
- **Shared two-chamber GI test scene**: Uses the same occluded layout as `ddgi` and `surfel_gi`—a warm point light on the left next to a red-orange `LeftBounceWall`, a central `SeparatingPlane` blocking direct light, and a neutral `Ball` on the right receiving only indirect bounce illumination.
- **Why this isolates Voxel GI**: Directly tests 3D voxel radiance injection from the lit left chamber, directional opacity/radiance filtering across the anisotropic mip hierarchy (preventing light from bleeding through the thin central divider), and multi-cone diffuse gathering on the occluded sphere.

## Expected Result
- Bright warm direct illumination on the left chamber and a sharp shadow across the central divider.
- Smooth, warm indirect GI and subtle red-orange bounce lighting illuminating the shadowed right-side sphere and walls, with minimal light leakage through the divider and no broken 3D mip-level artifacts.

## Reference
![Reference](reference.png "Reference")
