# Basic Texture Sampling

## What This Test Covers
Verifies minimal 2D texture creation, CPU-to-GPU upload, `GPUTextureView` and `GPUSampler` binding, UV interpolation, and fragment-shader texture sampling across all RHI backends.

## Test Design
- Uploads a smooth procedural 2D gradient texture and renders a single UV-mapped triangle sampling from it.
- **Why this design works**: Isolates the core texture upload/view/sampler pipeline (row pitch alignment, format swizzle, UV origin convention, and bind group slot mapping) without mipmaps, wrap-mode edge cases, or perspective distortion.

## Expected Result
- A single triangle displaying a smooth, continuous gradient matching the uploaded texture, with consistent UV orientation and color channel ordering across all backends.

## Reference
![Reference](reference.png "Reference")
