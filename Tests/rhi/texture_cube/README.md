# Texture Cube Sampling

## What This Test Covers
Verifies `TextureCube<float4>` (`GPUTextureViewDimension::CUBE`, `array_layers = 6`) creation, 6-face image upload, cube view binding, and 3D direction vector sampling across all RHI backends.

## Test Design
- Uploads a distinct color-coded checkerboard pattern to each of the 6 cubemap faces (`+X`, `-X`, `+Y`, `-Y`, `+Z`, `-Z`).
- Renders a full-screen equirectangular projection that converts each pixel's `(longitude, latitude)` into a 3D unit direction and samples the cubemap.
- **Why this design works**: An equirectangular unwrap shows all 6 faces simultaneously in a single frame, immediately revealing swapped faces, flipped face UV orientations, seam discontinuities, or wrong layer stride uploads.

## Expected Result
- A continuous equirectangular map displaying all 6 color-coded checkerboard faces aligned cleanly across every cube edge and pole with no swapped or inverted faces.

## Reference
![Reference](reference.png "Reference")
