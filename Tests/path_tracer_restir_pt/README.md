# Path Tracer ReSTIR PT Test

Cornell Box showcase for **ReSTIR PT** (`enable_restir_pt = true`) over traditional ReSTIR DI/GI:
- Contains a mirror/low-roughness metallic reflector panel (`roughness = 0.04`), a glossy chrome sphere (`roughness = 0.10`), and diffuse Cornell walls (`roughness = 0.85`).
- Demonstrates hybrid shift mapping (RNG replay through specular/mirror prefixes + reconnection shift at rough vertices) with pairwise MIS at 1 SPP.
