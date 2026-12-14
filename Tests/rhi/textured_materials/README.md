# Textured Materials RHI Test

Verifies end-to-end bindless material texture sampling (`MaterialTextureTable` + `TextureHandle` + `MaterialShaderCompiler::pack_params`) through `ForwardPass` across Vulkan, Metal, and SoftGPU:

- **Sphere 0:** Checkerboard `base_color_tex`
- **Sphere 1:** UV gradient `base_color_tex`
- **Sphere 2:** Gold scalar albedo + metallic/roughness stripe `metallic_roughness_tex`
- **Sphere 3:** Combined checkerboard `base_color_tex` + metallic/roughness stripe `metallic_roughness_tex`
