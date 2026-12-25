# Post-Process FXAA (Anti-Aliasing)

## What This Test Covers
Validates `FXAAPass` Fast Approximate Anti-Aliasing: Rec.709 luminance edge detection, local contrast thresholding, horizontal/vertical edge orientation detection, end-of-edge search, and sub-pixel anti-aliasing blending.

## Use Case
FXAA smooths jagged stair-stepping (aliasing) along high-contrast geometric silhouettes and thin lines in a single lightweight post-processing pass without requiring MSAA render targets or temporal motion vectors.

## Test Design
- Renders crisp, high-contrast diagonal geometric edges and fine shapes directly into an un-antialiased target before running `FXAAPass`.
- **Why this design works**: Shallow-angle diagonal edges produce prominent stair-step patterns that clearly show whether edge orientation search and sub-pixel blending are functioning without over-blurring flat interior regions.

## Expected Result
- Smooth, anti-aliased diagonal edges with dramatically reduced stair-stepping while sharp flat regions and corners retain crisp contrast.

## Reference
![Reference](reference.png "Reference")
