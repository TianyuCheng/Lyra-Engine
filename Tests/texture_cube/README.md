# Texture Cube Primitive Test

Tests `TextureCube<float4>` (`GPUTextureViewDimension::CUBE`, `array_layers = 6`) creation, 6-face upload, view binding, and 3D direction sampling across all backends (Metal, Vulkan, D3D12, SoftGPU) using a color-coded checkerboard cubemap projected equirectangularly.
