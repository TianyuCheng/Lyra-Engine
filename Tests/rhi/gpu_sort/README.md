# GPU Sort & Prefix Sum

## What This Test Covers
Validates Lyra's core GPU compute sorting and scan building blocks (`PrefixSumPass`, `BitonicSortPass`, and `RadixSortPass`, including indirect GPU-count sorting) using both exact CPU readback assertions and a 3-band visual verification image.

## Use Case
Parallel prefix sum (scan) and GPU key-value sorting power stream compaction, indirect draw list generation, transparent/splat depth ordering (such as 3D Gaussian Splatting), and clustered light index allocation without CPU readbacks.

## Test Design
- **Numeric readback assertions**: Verifies multi-block exclusive prefix sum (`5,000` elements), non-power-of-two bitonic sort (`300` padded to `512`), multi-block stable radix sort (`2,000` random 32-bit key-value pairs), and `RadixSortPass::execute_indirect` (`777` active out of `1,500` capacity).
- **3-band visual encoding (512 elements)**: Maps 512 shuffled HSV rainbow keys/colors and unit values into three horizontal bands separated by dark lines:
  - **Top band**: Stable radix-sorted HSV colors.
  - **Middle band**: Bitonic-sorted HSV colors.
  - **Bottom band**: Exclusive prefix sum of `1`s normalized to `[0, 1]`.
- **Why this design works**: Any mis-ordered key, lost payload, broken workgroup barrier, or cross-block scan carry error shows up immediately as color banding/stripes or a broken grayscale ramp.

## Expected Result
- Top and middle bands display identical, seamless horizontal HSV rainbow gradients from left to right.
- Bottom band displays a smooth linear grayscale gradient from black on the left (`0`) to white on the right (`511`), separated from the upper bands by two thin dark horizontal lines.

## Reference
![Reference](reference.png "Reference")
