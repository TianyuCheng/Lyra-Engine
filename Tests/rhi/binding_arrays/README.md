# Binding Arrays

## What This Test Covers
Verifies sized descriptor binding arrays (`count > 1` in `GPUBindGroupLayoutEntry`, indexed `GPUBindGroupEntry` writes, and shader-side array indexing into bound textures) across all RHI backends.

## Test Design
- Allocates a single bind group containing an array of 4 distinct procedural textures bound at one binding slot.
- Renders a full-screen quad whose fragment shader selects one of the 4 texture array elements based on screen-space UV quadrants.
- **Why this design works**: Mapping each array index directly to a dedicated viewport quadrant makes off-by-one descriptor offsets, stride mismatches, or missing array element updates immediately visible.

## Expected Result
- Four distinct textured quadrants rendered cleanly in a 2×2 grid without cross-quadrant bleeding or black missing slots.

## Reference
![Reference](reference.png "Reference")
