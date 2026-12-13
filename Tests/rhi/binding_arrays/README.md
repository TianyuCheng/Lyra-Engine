# Binding Arrays Test

Verifies rendering using sized binding arrays (`count > 1` in `GPUBindGroupLayoutEntry` and array indexing in `GPUBindGroupEntry` and shaders).
- Binds an array of 4 textures inside a single bind group.
- Samples dynamically based on screen-space UV quadrants in the fragment shader.
