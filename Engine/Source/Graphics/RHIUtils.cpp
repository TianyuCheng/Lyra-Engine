#include <Lyra/Graphics/RHIUtils.h>

using namespace lyra;

bool GPUSupportedFeatures::* lyra::find_feature_member(GPUFeatureName feature)
{
    // clang-format off
    switch (feature) {
        case GPUFeatureName::CORE_FEATURES_AND_LIMITS:           return &GPUSupportedFeatures::core_features_and_limits;
        case GPUFeatureName::DEPTH_CLIP_CONTROL:                 return &GPUSupportedFeatures::depth_clip_control;
        case GPUFeatureName::DEPTH32FLOAT_STENCIL8:              return &GPUSupportedFeatures::depth32float_stencil8;
        case GPUFeatureName::TEXTURE_COMPRESSION_BC:             return &GPUSupportedFeatures::texture_compression_bc;
        case GPUFeatureName::TEXTURE_COMPRESSION_BC_SLICED_3D:   return &GPUSupportedFeatures::texture_compression_bc_sliced_3d;
        case GPUFeatureName::TEXTURE_COMPRESSION_ETC2:           return &GPUSupportedFeatures::texture_compression_etc2;
        case GPUFeatureName::TEXTURE_COMPRESSION_ASTC:           return &GPUSupportedFeatures::texture_compression_astc;
        case GPUFeatureName::TEXTURE_COMPRESSION_ASTC_SLICED_3D: return &GPUSupportedFeatures::texture_compression_astc_sliced_3d;
        case GPUFeatureName::TIMESTAMP_QUERY:                    return &GPUSupportedFeatures::timestamp_query;
        case GPUFeatureName::INDIRECT_FIRST_INSTANCE:            return &GPUSupportedFeatures::indirect_first_instance;
        case GPUFeatureName::SHADER_F16:                         return &GPUSupportedFeatures::shader_f16;
        case GPUFeatureName::RG11B10UFLOAT_PLUGINABLE:           return &GPUSupportedFeatures::rg11b10ufloat_renderable;
        case GPUFeatureName::BGRA8UNORM_STORAGE:                 return &GPUSupportedFeatures::bgra8unorm_storage;
        case GPUFeatureName::FLOAT32_FILTERABLE:                 return &GPUSupportedFeatures::float32_filterable;
        case GPUFeatureName::FLOAT32_BLENDABLE:                  return &GPUSupportedFeatures::float32_blendable;
        case GPUFeatureName::CLIP_DISTANCES:                     return &GPUSupportedFeatures::clip_distances;
        case GPUFeatureName::DUAL_SOURCE_BLENDING:               return &GPUSupportedFeatures::dual_source_blending;
        case GPUFeatureName::SUBGROUPS:                          return &GPUSupportedFeatures::subgroups;
        case GPUFeatureName::TEXTURE_FORMATS_TIER1:              return &GPUSupportedFeatures::texture_formats_tier1;
        case GPUFeatureName::BINDLESS:                           return &GPUSupportedFeatures::bindless;
        case GPUFeatureName::ACCELERATION_STRUCTURE:             return &GPUSupportedFeatures::acceleration_structure;
        case GPUFeatureName::RAY_QUERY:                          return &GPUSupportedFeatures::ray_query;
        case GPUFeatureName::RAYTRACING_PIPELINE:                return &GPUSupportedFeatures::raytracing_pipeline;
        case GPUFeatureName::IMMEDIATES:                         return &GPUSupportedFeatures::immediates;
        case GPUFeatureName::MESH_SHADER:                        return &GPUSupportedFeatures::mesh_shader;
        default:                                                 return nullptr;
    }
    // clang-format on
}
