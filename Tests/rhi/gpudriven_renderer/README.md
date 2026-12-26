# GPU-Driven Renderer

## What This Test Covers
Validates the Forward renderer plugin (`lyra-forward`) running in GPU-driven indirect mode (`use_gpu_driven = true`), including two-phase GPU frustum and Hi-Z occlusion culling, Hi-Z depth pyramid generation, indirect draw command generation (`draw_indexed_indirect`), visibility/indirect Forward shading, sky atmosphere, and tonemapping.

## Use Case
GPU-driven rendering moves frustum culling, occlusion culling, and draw-call compaction onto the GPU so scenes with tens of thousands of instances render with minimal CPU overhead and a small fixed number of indirect draw calls.

## Test Design
- Renders the procedural benchmark scene through the full two-phase Hi-Z occlusion culling and indirect draw pipeline (`draw_indexed_indirect` with GPU-populated argument buffers and instance indirection tables).
- **Why this design works**: Comparing the rendered output against the standard forward scene immediately exposes false occlusion culling (missing meshes), broken Hi-Z mip construction, wrong `SV_InstanceID` indirection, or broken indirect draw offsets.

## Expected Result
- All visible procedural geometry (cube, sphere, ground plane) rendered identically to standard forward shading under the physical sky with accurate shadows and no popped or missing objects.

## Reference
![Reference](reference.png "Reference")
