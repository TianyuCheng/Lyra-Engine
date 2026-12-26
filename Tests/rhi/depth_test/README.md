# Depth Test

## What This Test Covers
Verifies basic depth buffering (depth clear, depth write, and `LESS` depth comparison) during rasterization across all RHI backends.

## Test Design
- Draws two overlapping triangles in **front-to-back** submission order: a closer magenta triangle is drawn first, followed by a farther cyan triangle drawn second.
- **Why this design works**: Drawing the closer triangle first ensures that painter's order alone would produce the wrong result (cyan covering magenta). Only a functioning depth buffer rejects the farther cyan fragments behind the magenta triangle.

## Expected Result
- The front magenta triangle cleanly occludes the overlapping region of the back cyan triangle, while non-overlapping portions of the cyan triangle remain visible.

## Reference
![Reference](reference.png "Reference")
