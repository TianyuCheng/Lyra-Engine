# Post-Process Depth of Field (DoF)

## What This Test Covers
Validates `DepthOfFieldPass` physical thin-lens Depth of Field: depth-to-Circle-of-Confusion (CoC) computation from sensor height, focal length, aperture f-number, and focal plane distance, plus a 32-sample golden-spiral circular bokeh disc filter with bilateral depth-aware weighting.

## Use Case
Physical Depth of Field guides viewer attention and adds photographic realism by keeping objects at the focal plane crisp while progressively blurring near foreground and far background elements into circular bokeh discs.

## Test Design
- Arranges distinct geometric subjects across near foreground, in-focus midground, and distant background depth planes.
- **Why this design works**: Separating objects across three depth zones verifies CoC sign and magnitude on both sides of the focal plane and exposes depth-bleeding errors (background leaking onto sharp foreground edges or vice versa).

## Expected Result
- Midground focal-plane geometry remains razor sharp while near foreground and far background geometry exhibit smooth, circular bokeh blur with clean depth-aware silhouette boundaries.

## Reference
![Reference](reference.png "Reference")
