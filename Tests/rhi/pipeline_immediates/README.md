# Immediates (Push Constants)

## What This Test Covers
Verifies inline per-draw push constants / root constants (`[[lyra::immediates]]` and `cmd.set_immediates(...)`) across all RHI backends.

## Test Design
- Issues multiple triangle draw calls using the same pipeline, updating only the immediate constant payload (offset/color) between consecutive draws.
- **Why this design works**: Updating immediates back-to-back within a single render pass isolates root-constant / push-constant binding slots, byte-offset updates, and per-draw state latching without involving descriptor sets or dynamic buffers.

## Expected Result
- Multiple distinct triangles rendered at their respective positions and colors; if immediate updates fail to latch per draw, triangles overwrite each other or share the final draw's constants.

## Reference
![Reference](reference.png "Reference")
