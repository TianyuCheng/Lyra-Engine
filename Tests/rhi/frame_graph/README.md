# Frame Graph

## What This Test Covers
Verifies multi-pass `FrameGraph` compilation, transient texture allocation, automatic resource state transitions / barriers between passes, and pass execution ordering.

## Test Design
- Builds a minimal two-pass frame graph:
  1. **Pass 1**: Renders a single colored triangle into an offscreen transient color texture.
  2. **Pass 2**: Samples the Pass 1 texture and renders a mirrored copy to the output target.
- **Why this design works**: Chaining a render-target write directly into a shader-read pass validates graph dependency sorting, transient texture lifetime management, and automatic `RENDER_ATTACHMENT → SHADER_READ` barrier insertion without extra rendering complexity.

## Expected Result
- A crisp mirrored copy of the Pass 1 triangle rendered to the output target, with no synchronization corruption, uninitialized garbage, or validation barrier errors.

## Reference
![Reference](reference.png "Reference")
