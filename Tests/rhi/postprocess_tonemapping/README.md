# Post-Process HDR Tonemapping

## What This Test Covers
Validates `TonemappingPass` HDR-to-LDR tone reproduction and color grading: exposure scaling, highlight roll-off across supported tone-mapping operators (AgX, ACES, Reinhard, Uncharted2), chroma/hue preservation, and linear-to-display output encoding.

## Use Case
Real-time PBR and path-traced scenes compute linear radiance spanning orders of magnitude; tonemapping compresses high-dynamic-range highlights into the `[0, 1]` display gamut smoothly while preserving natural contrast and avoiding clipped hue shifts.

## Test Design
- Renders a calibrated set of HDR color ramps and high-intensity swatches spanning from dark shadows through midtones to bright over-exposed highlights (`>> 1.0`).
- **Why this design works**: High-intensity colored HDR bars make differences in shoulder roll-off, desaturation toward white, exposure math, and sRGB transfer encoding immediately visible and sensitive to per-backend precision regressions.

## Expected Result
- Smooth, continuous tonal transitions across dark, midtone, and over-exposed HDR regions with natural highlight roll-off, preserved hue fidelity, and no hard clamping bands.

## Reference
![Reference](reference.png "Reference")
