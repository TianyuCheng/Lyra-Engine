# Surfel GI (World-Space Surfel Global Illumination)

## What This Test Covers
Validates `SurfelGIPass` end-to-end: screen-space surfel spawning and coverage gaps, spatial hash table clearing and insertion (`SurfelClearHash`, `SurfelHashInsert`), ray-traced hemisphere radiance integration and `6×6` guided octahedral occlusion atlas updates (`SurfelUpdate` via `RayQuery`), and screen-space surfel irradiance evaluation/compositing.

## Use Case
World-Space Surfel GI caches diffuse indirect lighting onto persistent surface elements (surfels) placed directly on scene geometry, providing detailed multi-bounce global illumination with fine spatial adaptivity and no fixed-resolution 3D probe grid leakage.

## Test Design
- **Shared two-chamber GI test scene**: Uses the same occluded layout as `ddgi` and `voxel_gi`—a warm point light on the left illuminating a red-orange `LeftBounceWall`, a central `SeparatingPlane` blocking all direct light, and a neutral `Ball` on the right receiving only indirect GI.
- **Why this isolates Surfel GI**: Because the right chamber has zero direct light, the test verifies surfel allocation across shadowed geometry, spatial hash lookup stability, ray-traced bounce gathering from the bright left wall, and occlusion-guided filtering across the divider.

## Expected Result
- Bright warm direct illumination in the left chamber with a crisp shadow cast by the central divider.
- Soft, warm indirect bounce light on the right-side sphere and shadowed walls, cleanly separated across the divider with no severe surfel popping, missing black patches, or light bleeding through the wall.

## Reference
![Reference](reference.png "Reference")
