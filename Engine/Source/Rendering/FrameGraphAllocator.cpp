#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/ResourceRetire.h>

using namespace lyra;

FrameGraphAllocator::FrameGraphAllocator(ResourceRetire* in_retire, GPUDevice in_device)
    : owner_device(in_device), retire(in_retire)
{
}

bool FrameGraphAllocator::is_entry_reusable(const ulong (&queue_targets)[3], GPUQueueType queue) const
{
    const usize target_idx = queue_index(queue);
    for (usize i = 0; i < GPU_QUEUE_COUNT; ++i) {
        if (i == target_idx) continue;
        if (queue_targets[i] > 0 && !timeline.is_completed(static_cast<GPUQueueType>(i), queue_targets[i])) {
            return false;
        }
    }
    return true;
}

void FrameGraphAllocator::release_texture_entry(FGTextureEntry& entry, bool immediate)
{
    if (!immediate && retire != nullptr) {
        if (entry.data.view.valid()) {
            retire->retire(GPUTextureView(entry.data.view));
        }
        if (entry.data.texture.valid()) {
            GPUTexture tex{};
            tex.handle = entry.data.texture;
            retire->retire(tex);
        }
        return;
    }

    if (entry.data.view.valid()) {
        auto api = RHI::api(owner_device.valid() ? owner_device.rhi : entry.data.view.rhi());
        if (api) {
            api->delete_texture_view(entry.data.view.raw());
        }
    }
    if (entry.data.texture.valid()) {
        auto api = RHI::api(owner_device.valid() ? owner_device.rhi : entry.data.texture.rhi());
        if (api) {
            api->delete_texture(entry.data.texture.raw());
        }
    }
}

void FrameGraphAllocator::release_buffer_entry(FGBufferEntry& entry, bool immediate)
{
    if (!immediate && retire != nullptr) {
        if (entry.data.valid()) {
            GPUBuffer buf{};
            buf.handle = entry.data;
            retire->retire(buf);
        }
        return;
    }

    if (entry.data.valid()) {
        auto api = RHI::api(owner_device.valid() ? owner_device.rhi : entry.data.rhi());
        if (api) {
            api->delete_buffer(entry.data.raw());
        }
    }
}

FGBufferObject FrameGraphAllocator::allocate(const GPUBufferDescriptor& descriptor, GPUQueueType queue)
{
    buffers.try_emplace(descriptor, FGBufferVector{});
    auto it = buffers.find(descriptor);

    // allocate from existing reusable objects
    auto& objects = it->second;
    for (auto& object : objects) {
        if (!object.used && is_entry_reusable(object.queue_targets, queue)) {
            object.used          = true;
            object.unused_frames = 0;
            return object.data;
        }
    }

    // allocate new object
    auto device = owner_device.valid() ? owner_device : RHI::get_current_device();
    auto buffer = device.create_buffer(descriptor);
    objects.push_back({buffer.handle, true, 0, {0, 0, 0}});
    return buffer.handle;
}

void FrameGraphAllocator::recycle(const GPUBufferDescriptor& descriptor, FGBufferObject buffer, GPUQueueType queue, ulong timeline_value)
{
    buffers.try_emplace(descriptor, FGBufferVector{});
    auto it = buffers.find(descriptor);

    // find from existing allocated objects
    auto& objects = it->second;
    for (auto& object : objects) {
        if (object.data == buffer) {
            object.used          = false;
            object.unused_frames = 0;
            const usize idx      = queue_index(queue);
            if (timeline_value > object.queue_targets[idx]) {
                object.queue_targets[idx] = timeline_value;
            }
            break;
        }
    }
}

FGTextureObject FrameGraphAllocator::allocate(const GPUTextureDescriptor& descriptor, GPUQueueType queue)
{
    textures.try_emplace(descriptor, FGTextureVector{});
    auto it = textures.find(descriptor);

    // allocate from existing reusable objects
    auto& objects = it->second;
    for (auto& object : objects) {
        if (!object.used && is_entry_reusable(object.queue_targets, queue)) {
            object.used          = true;
            object.unused_frames = 0;
            return object.data;
        }
    }

    // allocate new object
    auto device  = owner_device.valid() ? owner_device : RHI::get_current_device();
    auto texture = device.create_texture(descriptor);
    auto view    = texture.create_view();
    auto handle  = FGTextureObject{texture.handle, view.handle};
    objects.push_back({handle, true, 0, {0, 0, 0}});
    return handle;
}

void FrameGraphAllocator::recycle(const GPUTextureDescriptor& descriptor, FGTextureObject texture, GPUQueueType queue, ulong timeline_value)
{
    textures.try_emplace(descriptor, FGTextureVector{});
    auto it = textures.find(descriptor);

    // find from existing allocated objects
    auto& objects = it->second;
    for (auto& object : objects) {
        if (object.data == texture) {
            object.used          = false;
            object.unused_frames = 0;
            const usize idx      = queue_index(queue);
            if (timeline_value > object.queue_targets[idx]) {
                object.queue_targets[idx] = timeline_value;
            }
            break;
        }
    }
}

void FrameGraphAllocator::reclaim_unused()
{
    for (auto& [desc, vec] : textures) {
        std::erase_if(vec, [this](FGTextureEntry& entry) {
            if (!entry.used) {
                release_texture_entry(entry, false);
                return true;
            }
            return false;
        });
    }
    absl::erase_if(textures, [](const auto& item) {
        return item.second.empty();
    });

    for (auto& [desc, vec] : buffers) {
        std::erase_if(vec, [this](FGBufferEntry& entry) {
            if (!entry.used) {
                release_buffer_entry(entry, false);
                return true;
            }
            return false;
        });
    }
    absl::erase_if(buffers, [](const auto& item) {
        return item.second.empty();
    });
}

void FrameGraphAllocator::reclaim_unused_if(FunctionRef<bool(const GPUTextureDescriptor&)> texture_pred)
{
    for (auto& [desc, vec] : textures) {
        if (texture_pred(desc)) {
            std::erase_if(vec, [this](FGTextureEntry& entry) {
                if (!entry.used) {
                    release_texture_entry(entry, false);
                    return true;
                }
                return false;
            });
        }
    }
    absl::erase_if(textures, [](const auto& item) {
        return item.second.empty();
    });
}

void FrameGraphAllocator::reclaim_unused_if(FunctionRef<bool(const GPUBufferDescriptor&)> buffer_pred)
{
    for (auto& [desc, vec] : buffers) {
        if (buffer_pred(desc)) {
            std::erase_if(vec, [this](FGBufferEntry& entry) {
                if (!entry.used) {
                    release_buffer_entry(entry, false);
                    return true;
                }
                return false;
            });
        }
    }
    absl::erase_if(buffers, [](const auto& item) {
        return item.second.empty();
    });
}

void FrameGraphAllocator::reclaim_unused_if(FunctionRef<bool(const GPUTextureDescriptor&)> texture_pred,
    FunctionRef<bool(const GPUBufferDescriptor&)>                                          buffer_pred)
{
    reclaim_unused_if(texture_pred);
    reclaim_unused_if(buffer_pred);
}

void FrameGraphAllocator::tick(uint max_unused_frames)
{
    timeline.poll();

    for (auto& [desc, vec] : textures) {
        std::erase_if(vec, [this, max_unused_frames](FGTextureEntry& entry) {
            if (!entry.used) {
                entry.unused_frames++;
                if (entry.unused_frames >= max_unused_frames) {
                    release_texture_entry(entry, false);
                    return true;
                }
            }
            return false;
        });
    }
    absl::erase_if(textures, [](const auto& item) {
        return item.second.empty();
    });

    for (auto& [desc, vec] : buffers) {
        std::erase_if(vec, [this, max_unused_frames](FGBufferEntry& entry) {
            if (!entry.used) {
                entry.unused_frames++;
                if (entry.unused_frames >= max_unused_frames) {
                    release_buffer_entry(entry, false);
                    return true;
                }
            }
            return false;
        });
    }
    absl::erase_if(buffers, [](const auto& item) {
        return item.second.empty();
    });
}

uint FrameGraphAllocator::allocated_texture_count() const
{
    uint count = 0;
    for (const auto& [desc, vec] : textures) {
        count += static_cast<uint>(vec.size());
    }
    return count;
}

uint FrameGraphAllocator::allocated_buffer_count() const
{
    uint count = 0;
    for (const auto& [desc, vec] : buffers) {
        count += static_cast<uint>(vec.size());
    }
    return count;
}

FrameGraphAllocator::~FrameGraphAllocator()
{
    clear();
}

void FrameGraphAllocator::clear()
{
    timeline.wait_all();

    for (auto& [desc, vec] : buffers) {
        for (auto& entry : vec) {
            release_buffer_entry(entry, true);
        }
    }
    buffers.clear();

    for (auto& [desc, vec] : textures) {
        for (auto& entry : vec) {
            release_texture_entry(entry, true);
        }
    }
    textures.clear();
}
