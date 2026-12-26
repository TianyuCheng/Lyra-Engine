# Path Tracer — ReSTIR PT (Specular/Glossy Cornell Box)

## What This Test Covers
Validates `lyra-pathtracer` with full-path ReSTIR PT (`enable_restir_pt = true`), exercising vertex roughness classification, hybrid shift mapping (RNG replay through specular/mirror prefixes + reconnection shift at rough vertices), Jacobian geometry terms, and pairwise MIS weighting at 1 SPP.

## Use Case
ReSTIR PT generalizes spatio-temporal reservoir resampling to multi-bounce global illumination paths including mirrors, chrome, and glossy floors—situations where simple 1-bounce reconnection (ReSTIR GI) fails or introduces severe bias.

## Test Design
- **Specular/Glossy Cornell Box**: Combines diffuse Cornell walls (`roughness = 0.85`), a mirror-like metallic tall block (`metallic = 1.0`, `roughness = 0.04`), a chrome sphere resting on a diffuse pedestal (`metallic = 1.0`, `roughness = 0.04`), a glossy gold-tinted floor (`roughness = 0.14`), and a soft studio fill panel behind the camera, accumulated over 32 frames at 1 SPP (`max_bounces = 5`).
- **Why this design works**: Exercises all three ReSTIR PT shift cases in one view—direct reconnection on diffuse walls, hybrid RNG-replay + reconnection through the glossy floor, and pure specular RNG replay on the mirror panel and chrome sphere (including mirror-of-sphere double reflections).

## Expected Result
- Sharp reflections of the chrome sphere, pedestal, and ceiling light inside the tall mirror block and chrome sphere, soft glossy reflections on the floor, and warm diffuse indirect lighting across the walls without darkening or shift-mapping artifacts.

## Reference
![Reference](reference.png "Reference")
