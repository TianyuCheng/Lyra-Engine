# Post-Process Vignette

## What This Test Covers
Validates `VignettePass` optical lens vignetting: aspect-ratio-corrected radial distance evaluation, configurable falloff parameters (`intensity = 0.75`, `radius = 0.75`, `smoothness = 0.65`, `roundness = 1.0`), and multiplicative edge attenuation.

## Use Case
Optical vignetting subtly darkens viewport corners to replicate physical camera lens falloff and naturally draw viewer focus toward the center of the frame.

## Test Design
- Renders a bright, uniform gradient/checkerboard test pattern into an offscreen color target before applying `VignettePass`.
- **Why this design works**: A bright uniform pattern makes radial falloff symmetry, aspect-ratio correction, and smooth corner attenuation trivial to verify and immediately exposes stretched elliptical distortion or abrupt banding.

## Expected Result
- The bright center of the viewport remains unaffected while luminance smoothly and symmetrically darkens toward the edges and corners of the frame.

## Reference
![Reference](reference.png "Reference")
