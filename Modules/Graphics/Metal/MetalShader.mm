#include "MetalUtils.h"
#include <Lyra/Compiler/SLCUtils.h>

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

        // Both cooked libraries and runtime MSL may have a compute metadata trailer.
        if (lib_size >= 4 && std::memcmp(lib_data, "MTLB", 4) == 0) {
            dispatch_data_t data = dispatch_data_create(lib_data, lib_size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            library              = [rhi->device newLibraryWithData:data error:&error];
        } else {
            NSString* source = [[NSString alloc] initWithBytes:lib_data length:lib_size encoding:NSUTF8StringEncoding];
            if (!source) {
                throw GPUCompilationInfo("Expected a metallib or UTF-8 Metal shader source");
            }
            library = [rhi->device newLibraryWithSource:source options:nil error:&error];
        }

        // A successful source compilation can also return diagnostics for warnings.
        if (!library) {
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
