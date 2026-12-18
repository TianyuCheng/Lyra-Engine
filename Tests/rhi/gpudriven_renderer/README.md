# GPUDriven Renderer Test

This test exercises the Forward renderer plugin (`lyra-forward`) with `use_gpu_driven = true`,
rendering a procedural scene with two-phase frustum/Hi-Z occlusion culling,
indirect ForwardPass shading, Hi-Z pyramid construction, sky atmosphere,
and tonemapping.
