# Physically Based Atmosphere

## What This Test Covers
Validates physically based atmospheric sky rendering (`AtmospherePass`), including transmittance, multi-scattering, and sky-view LUT generation, Rayleigh and Mie scattering, Chappuis ozone absorption, and solar disc limb darkening.

## Use Case
Physically based sky simulation generates realistic outdoor lighting and sky domes for arbitrary sun elevation angles and altitudes without static HDR skybox textures, serving as both background sky and source lighting for IBL and volumetric effects.

## Test Design
- Renders an unobstructed wide-angle sky dome looking toward the horizon and solar disc at a low elevation angle where Rayleigh blue scattering, Mie forward-scattering halo, and ozone horizon absorption transition strongly across the viewport.
- **Why this design works**: Focusing purely on the sky dome without scene geometry isolates atmospheric LUT evaluation, ray-sphere planet intersection, and phase-function accuracy across backends.

## Expected Result
- A smooth, continuous atmospheric sky gradient from deep zenith blue through warm horizon scattering, with a crisp limb-darkened solar disc and soft Mie forward-scattering halo around the sun without banding or LUT seams.

## Reference
![Reference](reference.png "Reference")
