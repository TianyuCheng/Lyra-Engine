# Resource Table

## What This Test Covers
Verifies bindless-style dedicated `GPUResourceTable` creation, dynamic entry updates (`table.update(...)`), and command-encoder binding (`cmd.set_resource_table(slot, table)`) across all RHI backends.

## Use Case
Resource tables decouple descriptor storage from per-draw bind groups, enabling bindless material texture arrays and large dynamic scene resource heaps without hitting per-stage descriptor limits.

## Test Design
- Allocates a dedicated `GPUResourceTable`, updates it with texture and sampler descriptors at explicit indices, and binds it to the pipeline during command recording.
- **Why this design works**: Exercising `GPUResourceTable` in a minimal draw pass isolates descriptor heap indexing, shader table parameter reflection, and cross-backend bindless routing (Vulkan descriptor indexing, D3D12 descriptor tables, Metal argument buffers, SoftGPU pointer tables).

## Expected Result
- The geometry renders cleanly using the textures and sampler bound through the resource table, producing identical output across all backends.

## Reference
![Reference](reference.png "Reference")
