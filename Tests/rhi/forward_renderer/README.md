# Forward / Forward+ Renderer

## What This Test Covers
Validates the Forward / Forward+ renderer plugin (`lyra-forward`) end-to-end: depth prepass, cascaded shadow mapping, clustered light culling, direct PBR shading, atmospheric skybox, and HDR tonemapping.

## Use Case
Forward+ rendering combines single-pass PBR shading with clustered light culling, supporting arbitrary per-material shading models, MSAA, and transparent geometry cleanly within a unified pass structure.

## Test Design
- Renders a procedural benchmark scene containing a cube, a sphere, and a ground plane illuminated by a directional sun light under a physical sky.
- **Why this design works**: Provides the baseline integration test for the `lyra-forward` plugin, verifying frame-graph orchestration, depth prepass equality (`EQUAL`/`LESS_EQUAL`), shadow map sampling, and PBR shading parity with `deferred_renderer`.

## Expected Result
- A sunlit cube and sphere resting on a ground plane against a physical atmospheric sky, casting clean shadows with smooth PBR shading and no Z-fighting or shadow acne.

## Reference
![Reference](reference.png "Reference")
