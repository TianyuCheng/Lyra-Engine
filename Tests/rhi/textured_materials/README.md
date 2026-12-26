# Textured PBR Materials (Bindless)

## What This Test Covers
Validates end-to-end bindless material texture sampling (`MaterialTextureTable`, `TextureHandle` packing, and `MaterialShaderCompiler::pack_params`) through `ForwardPass` across Vulkan, D3D12, Metal, and SoftGPU.

## Use Case
Bindless material texture tables allow hundreds of distinct PBR materials to sample albedo and metallic-roughness maps in a single uber-shader draw stream without per-material descriptor set rebinding.

## Test Design
Renders four side-by-side lit spheres exercising distinct material texture combinations:
- **Sphere 0**: Procedural checkerboard `base_color_tex`.
- **Sphere 1**: Smooth UV gradient `base_color_tex`.
- **Sphere 2**: Gold scalar albedo combined with a striped `metallic_roughness_tex`.
- **Sphere 3**: Combined checkerboard `base_color_tex` and striped `metallic_roughness_tex`.

**Why this design works**: Testing scalar-only, albedo-only, metallic-roughness-only, and dual-textured spheres together catches wrong texture handle indices, broken channel packing (G = roughness, B = metallic), or fallback default texture bugs.

## Expected Result
- Four lit spheres clearly showing a crisp checkerboard (Sphere 0), smooth UV gradient (Sphere 1), alternating glossy/rough metallic gold stripes (Sphere 2), and combined checkerboard albedo with varying specular stripe roughness (Sphere 3).

## Reference
![Reference](reference.png "Reference")
