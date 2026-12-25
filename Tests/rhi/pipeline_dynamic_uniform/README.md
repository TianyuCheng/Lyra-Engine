# Dynamic Uniform Buffers

## What This Test Covers
Verifies uniform buffer binding with dynamic offsets (`has_dynamic_offset = true` and `cmd.set_bind_group(..., dynamic_offsets)`), allowing multiple draw calls to read distinct uniform slices from a single shared buffer without re-creating bind groups.

## Test Design
- Packs per-draw transform/color uniform blocks at aligned offsets inside a single uniform buffer (`min_uniform_buffer_alignment`) and issues multiple triangle draws that reuse the same bind group with different dynamic byte offsets.
- **Why this design works**: Reusing one bind group across multiple draws isolates dynamic offset application and alignment handling; if dynamic offsets are ignored or misaligned, all triangles collapse onto the same position/color or sample corrupted uniform bytes.

## Expected Result
- Multiple distinct triangles rendered at separate positions with their respective per-draw colors, matching across all RHI backends.

## Reference
![Reference](reference.png "Reference")
