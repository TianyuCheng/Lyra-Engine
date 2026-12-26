# Volumetric Clouds

## What This Test Covers
Validates real-time physical volumetric cloudscape raymarching (`VolumetricCloudsPass`), combining 3D Perlin-Worley base shape noise, high-frequency Worley edge erosion, Schneider dual-lobe Henyey-Greenstein phase scattering, Beer-Powder crevasse darkening, and multi-scattering energy approximation over a physically based atmospheric sky.

## Use Case
Ray-marched volumetric clouds produce realistic, dynamic 3D cloudscapes with silver-lining forward scattering, soft self-shadowing, and seamless atmospheric aerial perspective for outdoor environments and flight/world vistas.

## Test Design
- Wide outdoor vista over a physical atmospheric scattering skybox (3-LUT model) with a low-elevation sunset sun (`15°`).
- **Why this design works**: A low golden-hour sun angle maximizes contrast between forward-scattered silver linings near the solar disc, warm sunlit cloud tops, and shadowed cloud undersides—strongly exercising 3D texture sampling, ray-march transmittance, and dual-lobe phase math.

## Expected Result
- Billowy multi-octave cumulus clouds spanning the sunset sky with bright warm silver-lining halos around the sun, soft cauliflower eroded edges, natural Beer-Powder shadow depth, and no visible ray-march stepping bands.

## Reference
![Reference](reference.png "Reference")
