# 1. Pipeline & Geometry Drawing
add_subdirectory(pipeline_basic)
add_subdirectory(pipeline_immediates)
add_subdirectory(pipeline_dynamic_uniform)
add_subdirectory(pipeline_primitive_topologies)
add_subdirectory(pipeline_index_formats_offsets)
add_subdirectory(pipeline_instanced_drawing)
add_subdirectory(pipeline_indirect_drawing)
add_subdirectory(pipeline_meshlets)

# 2. Rasterizer & Fixed-Function State
add_subdirectory(raster_culling_winding)
add_subdirectory(raster_scissor_viewport)
add_subdirectory(raster_fragment_discard)
add_subdirectory(raster_color_write_mask)
add_subdirectory(raster_blend_modes)

# 3. Depth & Stencil Operations
add_subdirectory(depth_test)
add_subdirectory(depth_compare_ops)
add_subdirectory(depth_bias)
add_subdirectory(depth_stencil_test)

# 4. Textures & Samplers
add_subdirectory(texture_sampling)
add_subdirectory(texture_sampler_modes)
add_subdirectory(texture_perspective_correction)
add_subdirectory(texture_lod)
add_subdirectory(texture_anisotropic_filtering)
add_subdirectory(texture_cube)
add_subdirectory(binding_arrays)

# 5. Render Targets & Framebuffer
add_subdirectory(render_target_mrt)

# 6. Compute Pipeline & Storage
add_subdirectory(compute_storage_buffer)
add_subdirectory(compute_storage_image)
add_subdirectory(compute_shared_memory)
add_subdirectory(compute_indirect_dispatch)

# 7. Advanced RHI Subsystems
add_subdirectory(ray_tracing)
add_subdirectory(ray_tracing_pipeline)
add_subdirectory(frame_graph)
add_subdirectory(resource_table)

# 8. UI System
add_subdirectory(ui_system)
add_subdirectory(ui_node_editor)

# 9. Materials & Environment
add_subdirectory(shading_models)
add_subdirectory(textured_materials)
add_subdirectory(atmosphere)
add_subdirectory(atmosphere_ibl)

# 10. Scene Renderers
add_subdirectory(forward_renderer)
add_subdirectory(forward_renderer_multilight)
add_subdirectory(deferred_renderer)
add_subdirectory(deferred_renderer_multilight)
add_subdirectory(gpudriven_renderer)
add_subdirectory(path_tracer)
add_subdirectory(path_tracer_glass)
add_subdirectory(path_tracer_multilight)
add_subdirectory(path_tracer_radiance_cache)
add_subdirectory(path_tracer_restir_pt)

# 11. Post Processing
add_subdirectory(postprocess_bloom)
add_subdirectory(postprocess_dof)
add_subdirectory(postprocess_tonemapping)
add_subdirectory(postprocess_fxaa)
add_subdirectory(postprocess_vignette)

# 12. Specialized Surface Renderers
add_subdirectory(ocean)
add_subdirectory(volumetric_clouds)
add_subdirectory(volumetric_fog)
add_subdirectory(voxel_gi)
add_subdirectory(surfel_gi)
add_subdirectory(ddgi)
add_subdirectory(ssgi)
add_subdirectory(skinning_lbs)
add_subdirectory(skinning_dqs)
add_subdirectory(gpu_sort)
add_subdirectory(gaussian_splat)
add_subdirectory(light_culling)
