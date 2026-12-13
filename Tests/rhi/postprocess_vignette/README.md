# Post-Processing Vignette Test

Validates the optical vignette pass (`VignettePass`):

- Renders a bright gradient/checkerboard test scene into an offscreen color target.
- Applies `VignettePass` with circular aspect-ratio-corrected falloff (`intensity = 0.75`, `radius = 0.75`, `smoothness = 0.65`, `roundness = 1.0`).
- Verifies smooth radial darkening toward viewport edges and corners across RHI backends.
