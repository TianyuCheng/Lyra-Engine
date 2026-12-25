# Meshlet & MikkTSpace Tangent Pipeline

## What This Test Covers
Validates meshlet cluster partitioning (`meshoptimizer`), quantized normal cone bounding calculation, MikkTSpace tangent-space generation, and flattened micro-index vertex fetching on the GPU.

## Use Case
Meshlet partitioning breaks large meshes into small localized triangle clusters (typically ≤ 64 vertices / ≤ 124 triangles) with per-cluster bounding spheres and normal cones, enabling GPU-driven frustum, Hi-Z, and backface cone culling as well as mesh-shader pipelines.

## Test Design
The test renders 4 diagnostic quadrants over dark slate cards:
- **Quadrant 0 (Top-Left)**: Meshlet cluster partition visualization—each cluster from `meshopt_buildMeshlets` is shaded with a distinct high-contrast palette color to verify spatial cluster locality without cracks.
- **Quadrant 1 (Top-Right)**: MikkTSpace tangent field visualization (`tangent * 0.5 + 0.5` mapped to RGB), verifying continuous tangent frames across shared UV seams.
- **Quadrant 2 (Bottom-Left)**: Quantized cluster normal cone axis (`cone_axis_s8` mapped to RGB), validating cluster cone bounds for GPU backface cone culling.
- **Quadrant 3 (Bottom-Right)**: Lit shaded surface reconstructed from flattened meshlet micro-indices and vertex lookup tables.

**Why this design works**: Visualizing each intermediate meshlet data product side-by-side isolates partitioning, tangent generation, cone packing, and micro-index reconstruction independently.

## Expected Result
- Four clean diagnostic quadrants displaying distinct colorful meshlet patches (top-left), smooth RGB tangent gradients (top-right), smoothly varying per-cluster cone directions (bottom-left), and a seamlessly lit mesh surface with no missing triangles or seam artifacts (bottom-right).

## Reference
![Reference](reference.png "Reference")
