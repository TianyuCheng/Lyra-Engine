#include "MetalUtils.h"
#include <Lyra/Compiler/MetalShaderFormat.h>

using namespace lyra;

MetalShader::MetalShader()
{
    // do nothing
}

MetalShader::MetalShader(const GPUShaderModuleDescriptor& desc)
{
    @autoreleasepool {
        NSError* error = nil;

        auto rhi = get_rhi();

        if (!desc.data || !desc.size) {
            throw GPUCompilationInfo("Empty Metal shader");
        }

        const void* lib_data = desc.data;
        size_t      lib_size = desc.size;
        if (desc.size > sizeof(MetalShaderMetadata)) {
            MetalShaderMetadata meta{};
            std::memcpy(&meta, desc.data + desc.size - sizeof(MetalShaderMetadata), sizeof(MetalShaderMetadata));
            if (meta.magic == METAL_META_MAGIC && meta.code_size == desc.size - sizeof(MetalShaderMetadata)) {
                lib_size                 = meta.code_size;
                compute_threadgroup_size = MTLSizeMake(meta.threadgroup_size[0], meta.threadgroup_size[1], meta.threadgroup_size[2]);
            }
        }

        // load from compiled metallib
        if (lib_size < 4 || std::memcmp(lib_data, "MTLB", 4) != 0) {
            throw GPUCompilationInfo("Expected a compiled Metal library (MTLB)");
        }
        dispatch_data_t data = dispatch_data_create(lib_data, lib_size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        library              = [rhi->device newLibraryWithData:data error:&error];

        if (!library || error) {
            NSString* error_str = error ? [error localizedDescription] : @"unknown error";
            get_logger()->error("Failed to load Metal shader: {}", [error_str UTF8String]);
            throw GPUCompilationInfo([NSString stringWithFormat:@"Failed to load Metal shader: %@", error_str].UTF8String);
        }
    }
}

void MetalShader::destroy()
{
    @autoreleasepool {
        library = nil;
    }
}
