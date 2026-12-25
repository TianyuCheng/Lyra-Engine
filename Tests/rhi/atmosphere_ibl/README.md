# Atmosphere & Image-Based Lighting (IBL)

## What This Test Covers
Validates physically based atmospheric scattering combined with Split-Sum Image-Based Lighting (IBL): dynamic skybox LUT evaluation, HDR environment cubemap capture, prefiltered specular reflection mip chain, 9-coefficient Spherical Harmonics (SH9) diffuse irradiance, and BRDF LUT integration.

## Use Case
Atmosphere-driven IBL lets outdoor materials accurately reflect the dynamic sky and receive diffuse sky-hemisphere ambient illumination as time-of-day or sun elevation changes, eliminating flat constant ambient lighting.

## Test Design
- **Floating 4×4 PBR sphere matrix**:
  - **Columns**: Roughness increasing from `0.05` (mirror-like) to `0.95` (matte).
  - **Rows**: Metallic increasing from `0.0` (dielectric) to `1.0` (conductor).
- **Unobstructed 360° surroundings**: Floating spheres receive full upper-sky and lower-horizon environment reflections and SH9 irradiance alongside directional sun lighting.
- **Why this design works**: The roughness/metallic grid exercises every prefiltered cubemap mip level (sharp horizon reflections on smooth spheres, blurred reflections on rough spheres) and contrasts SH9 diffuse irradiance (dielectric row) against metallic Fresnel specular response (conductor row).

## Expected Result
- A 4×4 matrix of spheres suspended against the physically based sky, transitioning smoothly from crisp mirror reflections on the left column to soft diffuse/rough shading on the right, and from dielectric Fresnel reflections at the top to tinted metallic reflections at the bottom.

## Reference
![Reference](reference.png "Reference")
