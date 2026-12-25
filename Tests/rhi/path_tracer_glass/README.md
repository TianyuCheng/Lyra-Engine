# Path Tracer — Dielectric Glass (Cornell Box)

## What This Test Covers
Validates dielectric refraction, Fresnel reflection, total internal reflection (TIR), Beer-style tinted transmission, and transmissive shadow attenuation (`MaterialFlag::TRANSMISSIVE`) in `lyra-pathtracer` using unified `MaterialParams`.

## Use Case
Physically accurate dielectric glass transport enables realistic rendering of windows, lenses, crystals, and translucent architectural elements with accurate internal reflections, refraction bending, and tinted shadows.

## Test Design
- **Glass Cornell Box**: Replaces the two classic interior blocks with cool cyan dielectric glass (`IOR = 1.5`, `roughness = 0.04`) and warm amber dielectric glass (`IOR = 1.52`, `roughness = 0.04`), traced with `max_bounces = 8`, `samples_per_pixel = 2`, and 16 accumulation frames.
- **Why this design works**: Deep bounce budgets (`8` bounces) and two differently tinted IORs stress multi-step shadow transmittance rays (`trace_shadow_transmittance`), front-face vs back-face normal orientation (`eta_i / eta_t`), ray-origin offsetting on both reflection and refraction sides, and TIR energy conservation.

## Expected Result
- Transparent cyan and amber glass blocks bending the background walls and floor through Snell refraction, displaying bright Fresnel edge reflections and colored translucent shadows rather than opaque black shadows.

## Reference
![Reference](reference.png "Reference")
