# Volumetric Fog

## What This Test Covers
Validates the Forward renderer's froxel-based volumetric fog feature (`[features.Fog]`), including participating medium injection (`VolumeMedium` global height fog), 64-slice 3D froxel light scattering with Henyey-Greenstein phase anisotropy (`g = 0.65`), directional shadow-map visibility in fog, ray-marched transmittance integration, and compositing onto opaque geometry.

## Use Case
Froxel volumetric fog simulates light scattering and extinction through participating media (mist, haze, god-rays, and colored point-light halos) in real time, adding atmospheric depth cues and volumetric lighting shafts to indoor and outdoor scenes.

## Test Design
- **Receding pillar corridor**: Five pairs of tall staggered pillars extending from `z = -1.5` to `z = -26.0` with a foreground sphere for depth contrast.
- **Multi-light contrast**: A subtle cool directional moonlight (`shadows = true`) plus two contrasting colored local point lights—warm orange in the near-midground (`z = -6.0`) and cool cyan deeper in the corridor (`z = -15.0`)—inside a global height fog medium (`density = 0.032`, `height_falloff = 0.18`).
- **Why this isolates volumetric fog**: Staggered pillars at increasing distances make exponential transmittance attenuation, height-based fog density falloff near the floor, colored point-light scattering halos, and shadowed light shafts immediately obvious.

## Expected Result
- A moody corridor of pillars progressively fading into cool mist with distance, denser near the ground plane.
- Distinct warm orange volumetric glow around the near-left light and cool cyan glow around the deeper-right light, with crisp foreground sphere contrast and visible shadow occlusion through the fog.

## Reference
![Reference](reference.png "Reference")
