# UI Node Editor

## What This Test Covers
Validates the `Lyra/UISystem` node editor widget wrapper rendered through Lyra's RHI UI backend, including custom dark canvas styling, grid rendering, draggable nodes, typed input/output pins, Bezier connection links, and minimap rendering.

## Use Case
The node graph editor powers visual authoring tools in Lyra such as material shader graphs, frame-graph inspectors, and visual scripting interfaces across all RHI backends.

## Test Design
- Renders a deterministic pre-laid-out node graph with styled nodes, multiple input/output pins, curved links, and a minimap overlay into the offscreen target.
- **Why this design works**: Exercises complex 2D vector clipping, anti-aliased Bezier curve tessellation, scissor rects, font atlas texture sampling, and alpha blending in a realistic editor layout.

## Expected Result
- Crisp dark node-graph canvas with readable text labels, clean rounded node headers, colored pins, smooth anti-aliased Bezier links, and a properly clipped minimap overlay.

## Reference
![Reference](reference.png "Reference")
