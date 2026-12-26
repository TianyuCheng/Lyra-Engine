# DDGI (Dynamic Diffuse Global Illumination)

## What This Test Covers
Validates `DDGIPass` end-to-end across the full real-time pipeline: acceleration structure construction (BLAS/TLAS), ray-traced probe radiance sampling (`RayQuery`), octahedral irradiance and Chebyshev distance atlas updates (`RG16FLOAT` / `RGBA16FLOAT`), probe relocation and classification, and trilinear indirect irradiance evaluation composited onto the lit scene.

## Use Case
Dynamic Diffuse Global Illumination provides multi-bounce diffuse indirect lighting and color bleeding in dynamic 3D scenes without lightmap baking, using a 3D toroidal grid of irradiance and visibility probes updated incrementally each frame.

## Test Design
- **Occluded two-chamber layout**: A single warm point light sits on the left side (`x = -2.0`) next to a red-orange bounce wall (`LeftBounceWall`), while a central `SeparatingPlane` completely blocks direct light from reaching a neutral sphere (`Ball`) on the right (`x = 1.6`).
- **Why this isolates GI**: Because direct illumination on the sphere and shadowed chamber is zero, any visible warm illumination or red-orange bounce on the sphere and right-hand wall must come purely from indirect GI probes rather than direct light leakage.
- **Visibility & backface stress**: The thin central divider exercises Chebyshev visibility testing (`dist_atlas`) and backface probe relocation/classification so bright probes on the left do not leak through the wall.

## Expected Result
- The left chamber is brightly lit by the warm point light with a sharp shadow cast across the divider onto the back wall and right chamber.
- The sphere and right chamber receive soft, warm indirect bounce light with no light leaking through the divider and no circular probe-grid discontinuity rings.
- Broken Chebyshev distance storage (`RG16FLOAT`), probe backface handling, or octahedral border copying produces dark circular probe rings or severe light bleeding across the divider.

## Reference
![Reference](reference.png "Reference")
