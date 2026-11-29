# Resource Table Test

Verifies rendering with dedicated `GPUResourceTable` binding on the command encoder (`command.set_resource_table(slot, table)`).
- Allocates and updates a dedicated resource table with texture and sampler entries.
- Binds the table during command buffer encoding.
- Verifies image generation across all RHI backends.
