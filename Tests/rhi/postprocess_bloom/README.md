# Post-Process Bloom

## What This Test Covers
Validates `BloomPass` dual-filtering HDR bloom: soft-knee quadratic luminance threshold extraction, 5-level downsampling pyramid with a Karis-weighted 13-tap anti-flicker filter, 5-level upsampling pyramid with a 9-tap tent filter, and additive bloom compositing.

## Use Case
Physically inspired bloom simulates lens scattering around bright emissive and high-dynamic-range (`> 1.0`) light sources, conveying intensity beyond the `[0, 1]` display range without harsh clipping.

## Test Design
- Renders high-contrast emissive emblems with HDR radiance values exceeding `1.0` alongside sub-threshold reference regions.
- **Why this design works**: Pairing bright HDR shapes with sub-threshold areas isolates threshold cutoff accuracy, multi-mip downsample/upsample energy conservation, and symmetric radial halo filtering without firefly artifacts or boxy mip seams.

## Expected Result
- Smooth, symmetric glowing halos radiating softly from bright HDR (`> 1.0`) emblems while darker sub-threshold areas remain sharp and un-bloomed.

## Reference
![Reference](reference.png "Reference")
