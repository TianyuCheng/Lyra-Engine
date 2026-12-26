# Depth & Stencil Test

## What This Test Covers
Verifies stencil buffer writes, stencil reference/mask comparisons, and stencil-gated color rendering across all RHI backends.

## Test Design
- **Pass 1 (Mask draw)**: Draws a single triangle that writes a non-zero reference value into the stencil buffer without altering the final expected color regions outside the mask.
- **Pass 2 (Clipped draw)**: Draws overlapping two-color geometry with the stencil compare function configured to pass only where the stencil buffer matches the Pass 1 mask.
- **Why this design works**: Using a crisp triangular stencil mask over a larger two-color overlay immediately exposes broken stencil clear ops, wrong `stencil_reference` state, inverted compare ops, or write-mask bugs.

## Expected Result
- Only the triangular region stamped into the stencil buffer in Pass 1 displays the overlapping two-color geometry; pixels outside the stencil mask remain masked off.

## Reference
![Reference](reference.png "Reference")
