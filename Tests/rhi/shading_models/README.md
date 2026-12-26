# Unified Shading Models

## What This Test Covers
Validates Lyra's unified PBR shading models (`Standard`, `Clearcoat`, `Subsurface`, and `Unlit`) evaluated under consistent scene lighting across all RHI backends.

## Use Case
A unified material shading pipeline allows artists to author dielectrics, bare metals, car-paint/lacquered clearcoat surfaces, and translucent organic materials (skin, wax, foliage) within a single consistent PBR lighting framework.

## Test Design
Renders a 4×4 matrix of spheres arranged by material model and roughness:
- **Row 0**: Standard PBR dielectric spheres (`metallic = 0.0`, roughness `0.05 → 0.95`).
- **Row 1**: Standard PBR metallic spheres (`metallic = 1.0`, roughness `0.05 → 0.95`).
- **Row 2**: Clearcoat spheres (`clear_coat = 1.0`, base roughness `0.05 → 0.85`).
- **Row 3**: Subsurface scattering spheres with warm organic/translucent wrap diffusion.

**Why this design works**: Presenting all shading models side-by-side under identical lighting isolates per-model BRDF evaluation, energy conservation, dual-lobe clearcoat specular highlights, and subsurface light wrapping.

## Expected Result
- Four clearly differentiated rows of spheres showing crisp-to-broad GGX highlights across columns, colored metallic reflections on Row 1, sharp secondary clearcoat highlights over rough base layers on Row 2, and soft warm subsurface scattering into shadow terminators on Row 3.

## Reference
![Reference](reference.png "Reference")
