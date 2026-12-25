# Clustered Light Culling

## What This Test Covers
Validates `LightCullingPass` froxel-based clustered light assignment, including compact vs fixed index allocation, overflow telemetry, custom froxel tile/slice configurations, spot light cone culling, and end-to-end forward shading using the culled cluster buffers.

## Use Case
Clustered (froxel) light culling partitions the view frustum into a 3D grid of screen-space tiles and depth slices so Forward+ and volumetric shaders only evaluate local lights intersecting each pixel's cluster, enabling hundreds to thousands of dynamic lights in real time.

## Test Design
- **Deterministic readback verification (`verify_all`)**: Tests overlapping light ordering, cluster index capacity/overflow reporting, compact allocation offsets, linear vs exponential depth slicing, and spot-light frustum/cone rejection against CPU expectations.
- **Visual render scene (`320×180`)**: A neutral sphere lit exclusively by two opposing colored point lights—red-orange on the upper-left (`(-1.4, 0.8, 0.6)`) and blue on the lower-right (`(1.4, -0.5, 0.6)`)—with zero ambient light, culled into a `32×32×16` linear-depth compact froxel grid and shaded via `ForwardPass` + `TonemappingPass`.
- **Why this isolates culling bugs**: With zero ambient illumination and two high-contrast colored lights, any missing cluster assignment, off-by-one tile index, or broken depth-slice formula manifests as black square tile cutouts or missing red/blue illumination patches on the sphere.

## Expected Result
- A smooth neutral sphere centered on a dark background, smoothly illuminated in warm red-orange from the upper-left and cool blue from the lower-right, with no blocky tile artifacts or abrupt lighting discontinuities.

## Reference
![Reference](reference.png "Reference")
