#pragma once

#ifndef LYRA_ENGINE_RENDERING_FRAME_GRAPH_H
#define LYRA_ENGINE_RENDERING_FRAME_GRAPH_H

#include <Lyra/Rendering/FrameArena.h>
#include <Lyra/Rendering/GPUTimeline.h>

#include <Lyra/Graphics/RHIHash.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Assert.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    // -------------------------------------------------------------------------
    // enums
    // -------------------------------------------------------------------------

    enum struct FrameGraphResourceType
    {
        TRANSIENT,
        IMPORTED,
    };

    enum struct FrameGraphReadOp
    {
        NOP, // no specific action required
        READ,
        SAMPLE,
        PRESENT,
    };

    enum struct FrameGraphWriteOp
    {
        NOP, // no specific action required
        WRITE,
        RENDER,
    };

    // -------------------------------------------------------------------------
    // type identification & traits
    // -------------------------------------------------------------------------

    using ResourceTypeID = std::type_index;

    template <typename T>
    inline ResourceTypeID get_resource_type_id()
    {
        return std::type_index(typeid(T));
    }

    struct FrameGraphPass;
    struct FrameGraphContext;
    struct FrameGraphAllocator;
    struct FrameGraphBarrierBatch;
    struct FrameArena;
    struct ViewUniforms;
    struct SceneLighting;
    struct ResourceRetire;

    template <typename T, typename = void>
    struct has_pre_read : std::false_type
    {
    };

    template <typename T>
    struct has_pre_read<T, std::void_t<decltype(&T::pre_read)>> : std::true_type
    {
    };

    template <typename T>
    constexpr bool has_pre_read_v = has_pre_read<T>::value;

    template <typename T, typename = void>
    struct has_pre_write : std::false_type
    {
    };

    template <typename T>
    struct has_pre_write<T, std::void_t<decltype(&T::pre_write)>> : std::true_type
    {
    };

    template <typename T>
    constexpr bool has_pre_write_v = has_pre_write<T>::value;

    template <typename T, typename = void>
    struct has_batched_pre_read : std::false_type
    {
    };

    template <typename T>
    struct has_batched_pre_read<T, std::void_t<decltype(std::declval<T>().pre_read(
                                       std::declval<FrameGraphContext*>(),
                                       std::declval<FrameGraphPass*>(),
                                       std::declval<FrameGraphReadOp>(),
                                       std::declval<FrameGraphBarrierBatch*>()))>> : std::true_type
    {
    };

    template <typename T>
    constexpr bool has_batched_pre_read_v = has_batched_pre_read<T>::value;

    template <typename T, typename = void>
    struct has_batched_pre_write : std::false_type
    {
    };

    template <typename T>
    struct has_batched_pre_write<T, std::void_t<decltype(std::declval<T>().pre_write(
                                        std::declval<FrameGraphContext*>(),
                                        std::declval<FrameGraphPass*>(),
                                        std::declval<FrameGraphWriteOp>(),
                                        std::declval<FrameGraphBarrierBatch*>()))>> : std::true_type
    {
    };

    template <typename T>
    constexpr bool has_batched_pre_write_v = has_batched_pre_write<T>::value;

    // -------------------------------------------------------------------------
    // strongly-typed resource handle (supports SSA versioning)
    // -------------------------------------------------------------------------

    /**
     * @brief Strongly-typed handle referencing a specific SSA version of a logical FrameGraph resource.
     *
     * @tparam T Resource payload type (or void for an untyped FrameGraphResource).
     *
     * A handle pairs a logical resource ID (`id` / `rsid()`) with an SSA `version`
     * incremented on each `write()` or `duplicate()`. Compile-time dependency analysis
     * uses `(id, version)` to order passes, and runtime `FrameGraphResources::get()`
     * resolves `(id, version)` to the backing physical resource.
     */
    template <typename T = void>
    struct FrameGraphHandle
    {
        uint id      = ~0u; ///< Logical resource ID (`rsid`) in FrameGraph::resources.
        uint version = 0;   ///< SSA version of the logical resource.

        constexpr FrameGraphHandle() = default;
        constexpr explicit FrameGraphHandle(uint id, uint version = 0) : id(id), version(version) {}

        // allow implicit conversion to untyped handle, or from same-type
        template <typename U, typename = std::enable_if_t<std::is_void_v<T> || std::is_same_v<T, U>>>
        constexpr FrameGraphHandle(const FrameGraphHandle<U>& other)
            : id(other.id), version(other.version) {}

        template <typename U>
        [[nodiscard]] constexpr FrameGraphHandle<U> cast() const noexcept
        {
            return FrameGraphHandle<U>{id, version};
        }

        constexpr uint rsid() const noexcept { return id; }       ///< Logical resource ID.
        constexpr uint logical_id() const noexcept { return id; } ///< Alias for rsid().
        constexpr bool valid() const noexcept { return id != ~0u; }

        constexpr void reset() noexcept
        {
            id      = ~0u;
            version = 0;
        }

        constexpr bool operator==(const FrameGraphHandle& other) const noexcept
        {
            return id == other.id && version == other.version;
        }

        constexpr bool operator!=(const FrameGraphHandle& other) const noexcept
        {
            return !(*this == other);
        }
    };

    using FrameGraphResource = FrameGraphHandle<void>;

    // -------------------------------------------------------------------------
    // barrier batching
    // -------------------------------------------------------------------------

    struct FrameGraphBarrierBatch
    {
        Vector<GPUTextureBarrier> texture_barriers;
        Vector<GPUBufferBarrier>  buffer_barriers;

        void add_barrier(const GPUTextureBarrier& barrier)
        {
            texture_barriers.push_back(barrier);
        }

        void add_barrier(const GPUBufferBarrier& barrier)
        {
            buffer_barriers.push_back(barrier);
        }

        void submit(const GPUCommandBuffer& cmdlist)
        {
            if (!cmdlist.handle.valid()) {
                texture_barriers.clear();
                buffer_barriers.clear();
                return;
            }
            if (!texture_barriers.empty()) {
                cmdlist.resource_barrier(texture_barriers);
                texture_barriers.clear();
            }
            if (!buffer_barriers.empty()) {
                cmdlist.resource_barrier(buffer_barriers);
                buffer_barriers.clear();
            }
        }
    };

    // -------------------------------------------------------------------------
    // resource model & entries
    // -------------------------------------------------------------------------

    struct FrameGraphResourceModel
    {
        FrameGraphResourceType type = FrameGraphResourceType::TRANSIENT;

        virtual ~FrameGraphResourceModel() = default;

        virtual auto get_type_id() const -> ResourceTypeID = 0;

        virtual void create(FrameGraphAllocator* allocator, GPUQueueType queue = GPUQueueType::DEFAULT) = 0;

        virtual void destroy(FrameGraphAllocator* allocator, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0) = 0;

        virtual void pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers) = 0;

        virtual void pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers) = 0;

        virtual void set_memory_hint(GPUMemoryHint hint) {}

        virtual auto get_memory_hint() const -> GPUMemoryHint { return GPUMemoryHint::dedicated(); }
    };

    template <typename T>
    struct FrameGraphResourceEntry : public FrameGraphResourceModel
    {
        typename T::Descriptor desc;
        T                      value;

        ResourceTypeID get_type_id() const override
        {
            return get_resource_type_id<T>();
        }

        void create(FrameGraphAllocator* allocator, GPUQueueType queue = GPUQueueType::DEFAULT) override
        {
            assert(allocator && "FrameGraphResourceEntry::create requires a valid allocator");
            if (type == FrameGraphResourceType::TRANSIENT) {
                if constexpr (requires { value.create(allocator, desc, queue); })
                    value.create(allocator, desc, queue);
                else if constexpr (requires { value.create(allocator, desc); })
                    value.create(allocator, desc);
            }
        }

        void destroy(FrameGraphAllocator* allocator, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0) override
        {
            assert(allocator && "FrameGraphResourceEntry::destroy requires a valid allocator");
            if (type == FrameGraphResourceType::TRANSIENT) {
                if constexpr (requires { value.destroy(allocator, desc, queue, timeline_value); })
                    value.destroy(allocator, desc, queue, timeline_value);
                else if constexpr (requires { value.destroy(allocator, desc); })
                    value.destroy(allocator, desc);
            }
        }

        void pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers) override
        {
            if constexpr (has_batched_pre_read_v<T>)
                value.pre_read(context, pass, op, barriers);
            else if constexpr (has_pre_read_v<T>)
                value.pre_read(context, pass, op);
        }

        void pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers) override
        {
            if constexpr (has_batched_pre_write_v<T>)
                value.pre_write(context, pass, op, barriers);
            else if constexpr (has_pre_write_v<T>)
                value.pre_write(context, pass, op);
        }

        void set_memory_hint(GPUMemoryHint hint) override
        {
            if constexpr (requires { desc.memory_hint; }) {
                desc.memory_hint = hint;
            }
        }

        GPUMemoryHint get_memory_hint() const override
        {
            if constexpr (requires { desc.memory_hint; }) {
                return desc.memory_hint;
            }
            return GPUMemoryHint::dedicated();
        }
    };

    /**
     * @brief Graph node representing a logical resource timeline.
     *
     * Separates logical resource identity (`rsid`) and SSA version tracking
     * (`version_producers` / `version_consumers`) from the backing physical
     * allocation (`physical_id` / `entry` in `FrameGraph::physical_resources`).
     * Multiple logical nodes (via `duplicate()`) and all versions of a logical
     * resource currently share a single physical resource.
     */
    struct FrameGraphResourceNode
    {
        FrameGraphResourceModel* entry        = nullptr; ///< Cached pointer to physical_resources[physical_id].
        uint                     rsid         = 0;       ///< Logical resource ID (index in FrameGraph::resources).
        uint                     physical_id  = 0;       ///< Physical resource ID (index in FrameGraph::physical_resources).
        uint                     creator_pass = 0;
        uint                     refcnt       = 0;
        uint                     last_pass    = ~0u;
        bool                     duplicate    = false;
        Vector<uint>             consumers    = {};
        Vector<uint>             producers    = {};

        HashMap<uint, uint>         version_producers = {}; ///< SSA version -> producer pass ID.
        HashMap<uint, Vector<uint>> version_consumers = {}; ///< SSA version -> consumer pass IDs.
    };

    /**
     * @brief Runtime resource registry passed to FrameGraph pass callbacks.
     *
     * Resolves a logical resource handle `(id, version)` to its backing physical
     * resource (`FrameGraphResourceModel`). Currently all versions of a logical
     * resource resolve to the same physical allocation, while per-version tracking
     * ensures runtime lookups validate SSA version semantics consistently with
     * compile-time dependency analysis.
     */
    struct FrameGraphResources
    {
    public:
        friend struct FrameGraph;

        /**
         * @brief Bind a physical resource to a logical resource ID.
         */
        void put(uint rsid, FrameGraphResourceModel* resource)
        {
            if (rsid >= entries.size())
                entries.resize(rsid + 1);
            entries[rsid].physical = resource;
        }

        /**
         * @brief Bind a physical resource to a specific `(logical_id, version)` pair.
         */
        void put_version(uint rsid, uint version, FrameGraphResourceModel* resource)
        {
            if (rsid >= entries.size())
                entries.resize(rsid + 1);
            auto& versions = entries[rsid].versions;
            if (version >= versions.size())
                versions.resize(version + 1, nullptr);
            versions[version] = resource;
        }

        /**
         * @brief Resolve a typed handle `(logical_id, version)` to its physical resource.
         */
        template <typename T>
        const T* get(FrameGraphHandle<T> handle) const
        {
            return get_typed<T>(resolve(handle.id, handle.version));
        }

        template <typename T>
        T* get_mut(FrameGraphHandle<T> handle)
        {
            return get_typed_mut<T>(resolve(handle.id, handle.version));
        }

        /**
         * @brief Resolve an untyped handle `(logical_id, version)` to a typed physical resource.
         */
        template <typename T>
        const T* get(FrameGraphResource handle) const
        {
            return get_typed<T>(resolve(handle.id, handle.version));
        }

        template <typename T>
        T* get_mut(FrameGraphResource handle)
        {
            return get_typed_mut<T>(resolve(handle.id, handle.version));
        }

        /**
         * @brief Raw logical-ID lookup (bypasses SSA version resolution).
         */
        template <typename T>
        const T* get(uint rsid) const
        {
            if (rsid >= entries.size())
                return nullptr;
            return get_typed<T>(entries[rsid].physical);
        }

        template <typename T>
        T* get_mut(uint rsid)
        {
            if (rsid >= entries.size())
                return nullptr;
            return get_typed_mut<T>(entries[rsid].physical);
        }

        void reset(usize size)
        {
            entries.clear();
            entries.resize(size);
        }

    private:
        struct ResourceEntry
        {
            FrameGraphResourceModel*         physical = nullptr;
            Vector<FrameGraphResourceModel*> versions = {};
        };

        FrameGraphResourceModel* resolve(uint rsid, uint version) const
        {
            if (rsid >= entries.size())
                return nullptr;

            const auto& entry = entries[rsid];
            if (version < entry.versions.size() && entry.versions[version] != nullptr)
                return entry.versions[version];

            assert(false && "FrameGraphResources::get: requested resource version was never produced!");
            return entry.physical;
        }

        template <typename T>
        static const T* get_typed(const FrameGraphResourceModel* model)
        {
            if (!model)
                return nullptr;

            assert(model->get_type_id() == get_resource_type_id<T>() && "FrameGraphResources::get<T>: resource type mismatch!");
            auto resource = static_cast<const FrameGraphResourceEntry<T>*>(model);
            return resource ? &resource->value : nullptr;
        }

        template <typename T>
        static T* get_typed_mut(FrameGraphResourceModel* model)
        {
            if (!model)
                return nullptr;

            assert(model->get_type_id() == get_resource_type_id<T>() && "FrameGraphResources::get_mut<T>: resource type mismatch!");
            auto resource = static_cast<FrameGraphResourceEntry<T>*>(model);
            return resource ? &resource->value : nullptr;
        }

        Vector<ResourceEntry> entries = {};
    };

    // -------------------------------------------------------------------------
    // pass
    // -------------------------------------------------------------------------

    struct FrameGraphReadResource
    {
        FrameGraphResource resource;
        FrameGraphReadOp   read_op;
    };

    struct FrameGraphWriteResource
    {
        FrameGraphResource resource;
        FrameGraphWriteOp  write_op;
    };

    struct FrameGraphPass
    {
    public:
        friend struct FrameGraph;
        friend struct FrameGraphBuilder;
        friend struct FrameGraphPassNode;
        friend struct FrameGraphPassBuilder;

        FrameGraphPass(StringView name) : name(name) {}
        FrameGraphPass(FrameGraphPass&&)                 = delete;
        FrameGraphPass(const FrameGraphPass&)            = delete;
        FrameGraphPass& operator=(const FrameGraphPass&) = delete;
        FrameGraphPass& operator=(FrameGraphPass&&)      = delete;

        template <typename T = void, typename F>
        T compile(F&& f)
        {
            if constexpr (std::is_void_v<T>) {
                f(*this);
            } else {
                return f(*this);
            }
        }

        using ExecuteCallback = Function<void(FrameGraphResources&, FrameGraphContext* ctx)>;
        void execute(ExecuteCallback&& f) { this->callback = std::move(f); }

        // prevent from being culled
        void preserve() { is_preserved = true; }
        bool preserved() const { return is_preserved; }

        void         set_queue(GPUQueueType queue) { queue_type = queue; }
        GPUQueueType get_queue() const { return queue_type; }

        StringView get_name() const { return name; }

    private:
        String          name         = "";
        bool            is_preserved = false;
        GPUQueueType    queue_type   = GPUQueueType::DEFAULT;
        ExecuteCallback callback;
    };

    struct FrameGraphPassNode
    {
        Own<FrameGraphPass>             entry   = nullptr;
        uint                            psid    = 0;
        uint                            refcnt  = 0;
        Vector<FrameGraphReadResource>  reads   = {};
        Vector<FrameGraphWriteResource> writes  = {};
        Vector<uint>                    creates = {};
        Vector<uint>                    deletes = {};

        bool         active() const { return refcnt != 0 || (entry && entry->preserved()); }
        GPUQueueType get_queue() const { return entry ? entry->get_queue() : GPUQueueType::DEFAULT; }
    };

    // -------------------------------------------------------------------------
    // context
    // -------------------------------------------------------------------------

    /**
     * @brief External fence wait dependency attached to a FrameGraph execution.
     *
     * When `resource` is valid, the wait is emitted on the first batch/pass
     * that accesses that resource's backing physical allocation; otherwise it
     * is emitted on the first executed batch/pass.
     */
    struct FrameGraphExternalWait
    {
        GPUFence           fence{};
        GPUBarrierSync     sync = GPUBarrierSync::ALL;
        FrameGraphResource resource{};
    };

    /**
     * @brief External fence signal dependency attached to a FrameGraph execution.
     *
     * When `resource` is valid, the signal is emitted after the last batch/pass
     * that writes or presents that resource's backing physical allocation;
     * otherwise it is emitted after the final executed batch/pass.
     */
    struct FrameGraphExternalSignal
    {
        GPUFence           fence{};
        GPUBarrierSync     sync = GPUBarrierSync::ALL;
        FrameGraphResource resource{};
    };

    struct FrameGraphContext
    {
        GPUDevice                        device;
        GPUSurface                       surface;
        GPUCommandBuffer                 cmdlist;
        FrameArena*                      arena          = nullptr;
        ViewUniforms*                    view_uniforms  = nullptr;
        SceneLighting*                   scene_lighting = nullptr;
        Vector<FrameGraphExternalWait>   external_waits;
        Vector<FrameGraphExternalSignal> external_signals;

        auto allocate(const GPUBindGroupDescriptor& descriptor) const -> GPUBindGroup;
        auto allocate_uniform(usize size, usize alignment = 256) const -> GPUBufferSlice;

        template <typename T>
        GPUBufferSlice create_uniform(const T& data, usize alignment = 256) const
        {
            DEBUG_ASSERT(arena != nullptr, "FrameGraphContext::create_uniform requires a valid FrameArena");
            if (!arena) {
                spdlog::error("FrameGraphContext::create_uniform called without an active FrameArena");
                return {};
            }
            return arena->create_uniform(data, alignment, device);
        }

        auto create_uniform(const void* data, usize size, usize alignment = 256) const -> GPUBufferSlice;
    };

    // -------------------------------------------------------------------------
    // allocator
    // -------------------------------------------------------------------------

    template <typename T>
    struct FrameGraphAllocatorEntry
    {
        T     data;
        bool  used             = false;
        uint  unused_frames    = 0;
        ulong queue_targets[3] = {0, 0, 0};
    };

    using FGBufferObject = GPUBufferHandle;
    using FGBufferEntry  = FrameGraphAllocatorEntry<FGBufferObject>;
    using FGBufferVector = Vector<FGBufferEntry>;

    struct FGTextureObject
    {
        GPUTextureHandle     texture;
        GPUTextureViewHandle view;

        bool operator==(const FGTextureObject& other) const
        {
            return texture == other.texture && view == other.view;
        }

        bool operator!=(const FGTextureObject& other) const
        {
            return !(*this == other);
        }
    };

    using FGTextureEntry  = FrameGraphAllocatorEntry<FGTextureObject>;
    using FGTextureVector = Vector<FGTextureEntry>;

    struct FrameGraphAllocator
    {
    public:
        explicit FrameGraphAllocator(ResourceRetire* retire = nullptr, GPUDevice device = {});
        virtual ~FrameGraphAllocator();

        void      set_device(GPUDevice in_device) { owner_device = in_device; }
        GPUDevice get_device() const { return owner_device; }

        void            set_retire(ResourceRetire* in_retire) { retire = in_retire; }
        ResourceRetire* get_retire() const { return retire; }

        GPUTimeline&       get_timeline() { return timeline; }
        const GPUTimeline& get_timeline() const { return timeline; }

        auto allocate(const GPUBufferDescriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT) -> FGBufferObject;
        void recycle(const GPUBufferDescriptor& descriptor, FGBufferObject buffer, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0);

        auto allocate(const GPUTextureDescriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT) -> FGTextureObject;
        void recycle(const GPUTextureDescriptor& descriptor, FGTextureObject texture, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0);

        void reclaim_unused();
        void reclaim_unused_if(FunctionRef<bool(const GPUTextureDescriptor&)> texture_pred);
        void reclaim_unused_if(FunctionRef<bool(const GPUBufferDescriptor&)> buffer_pred);
        void reclaim_unused_if(FunctionRef<bool(const GPUTextureDescriptor&)> texture_pred, FunctionRef<bool(const GPUBufferDescriptor&)> buffer_pred);
        void tick(uint max_unused_frames = 60);

        void clear();

        uint allocated_texture_count() const;
        uint allocated_buffer_count() const;

    private:
        bool is_entry_reusable(const ulong (&queue_targets)[3], GPUQueueType queue) const;
        void release_texture_entry(FGTextureEntry& entry, bool immediate);
        void release_buffer_entry(FGBufferEntry& entry, bool immediate);

        GPUDevice                                      owner_device{};
        ResourceRetire*                                retire = nullptr;
        GPUTimeline                                    timeline;
        HashMap<GPUBufferDescriptor, FGBufferVector>   buffers;
        HashMap<GPUTextureDescriptor, FGTextureVector> textures;
    };

    FORCE_INLINE GPUBindGroup FrameGraphContext::allocate(const GPUBindGroupDescriptor& descriptor) const
    {
        if (arena) {
            return arena->allocate(descriptor, device);
        }
        return device.create_bind_group(descriptor);
    }

    FORCE_INLINE GPUBufferSlice FrameGraphContext::allocate_uniform(usize size, usize alignment) const
    {
        DEBUG_ASSERT(arena != nullptr, "FrameGraphContext::allocate_uniform requires a valid FrameArena");
        if (!arena) {
            spdlog::error("FrameGraphContext::allocate_uniform called without an active FrameArena");
            return {};
        }
        return arena->allocate_uniform(size, alignment, device);
    }

    FORCE_INLINE GPUBufferSlice FrameGraphContext::create_uniform(const void* data, usize size, usize alignment) const
    {
        DEBUG_ASSERT(arena != nullptr, "FrameGraphContext::create_uniform requires a valid FrameArena");
        if (!arena) {
            spdlog::error("FrameGraphContext::create_uniform called without an active FrameArena");
            return {};
        }
        return arena->create_uniform(data, size, alignment, device);
    }

    // -------------------------------------------------------------------------
    // built-in resource types
    // -------------------------------------------------------------------------

    struct FrameGraphTexture
    {
        using Self       = FrameGraphTexture;
        using Descriptor = GPUTextureDescriptor;

        void create(FrameGraphAllocator* allocator, const Descriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT)
        {
            assert(allocator && "FrameGraphTexture::create requires a valid allocator");
            auto handle = allocator->allocate(descriptor, queue);
            texture     = handle.texture;
            view        = handle.view;
            state       = descriptor.memory_hint.is_aliased() ? aliased_undefined_texture_state() : undefined_texture_state();
            written     = false;
            this->queue = queue;
            format      = descriptor.format;
            layers      = descriptor.array_layers;
            levels      = descriptor.mip_level_count;
        }

        void destroy(FrameGraphAllocator* allocator, const Descriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0)
        {
            assert(allocator && "FrameGraphTexture::destroy requires a valid allocator");
            auto handle = FGTextureObject{texture, view};
            allocator->recycle(descriptor, handle, queue, timeline_value);
            texture.reset();
            view.reset();
            written     = false;
            this->queue = GPUQueueType::DEFAULT;
        }

        void pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers = nullptr);
        void pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers = nullptr);

        GPUTextureHandle       texture;
        GPUTextureViewHandle   view;
        GPUTextureFormat       format{};
        uint                   layers  = 1;
        uint                   levels  = 1;
        TextureTransitionState state   = undefined_texture_state();
        bool                   written = false;
        GPUQueueType           queue   = GPUQueueType::DEFAULT;
    };

    struct FrameGraphBuffer
    {
        using Self       = FrameGraphBuffer;
        using Descriptor = GPUBufferDescriptor;

        void create(FrameGraphAllocator* allocator, const Descriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT)
        {
            assert(allocator && "FrameGraphBuffer::create requires a valid allocator");
            buffer      = allocator->allocate(descriptor, queue);
            size        = descriptor.size;
            state       = descriptor.memory_hint.is_aliased() ? aliased_undefined_buffer_state() : undefined_buffer_state();
            written     = false;
            this->queue = queue;
        }

        void destroy(FrameGraphAllocator* allocator, const Descriptor& descriptor, GPUQueueType queue = GPUQueueType::DEFAULT, ulong timeline_value = 0)
        {
            assert(allocator && "FrameGraphBuffer::destroy requires a valid allocator");
            allocator->recycle(descriptor, buffer, queue, timeline_value);
            buffer.reset();
            size        = 0;
            state       = undefined_buffer_state();
            written     = false;
            this->queue = GPUQueueType::DEFAULT;
        }

        void pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers = nullptr);
        void pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers = nullptr);

        GPUBufferHandle       buffer;
        GPUSize64             size    = 0;
        BufferTransitionState state   = undefined_buffer_state();
        bool                  written = false;
        GPUQueueType          queue   = GPUQueueType::DEFAULT;
    };

    struct FrameGraphTlas
    {
        using Self       = FrameGraphTlas;
        using Descriptor = GPUTlasDescriptor;

        GPUTlasHandle         tlas;
        BufferTransitionState state = undefined_buffer_state();
    };

    // -------------------------------------------------------------------------
    // graph
    // -------------------------------------------------------------------------

    struct FrameGraphBuilder;
    struct FrameGraphPassBuilder;

    struct FrameGraphSyncPoint
    {
        uint         sync_id    = 0;
        GPUQueueType from_queue = GPUQueueType::DEFAULT;
        GPUQueueType to_queue   = GPUQueueType::DEFAULT;
        uint         from_pass  = ~0u;
        uint         to_pass    = ~0u;
    };

    struct FrameGraphQueueBatch
    {
        uint         batch_id     = 0;
        GPUQueueType queue_type   = GPUQueueType::DEFAULT;
        Vector<uint> passes       = {};
        Vector<uint> wait_syncs   = {};
        Vector<uint> signal_syncs = {};
    };

    struct FrameGraph
    {
    public:
        friend struct FrameGraphBuilder;
        friend struct FrameGraphPassBuilder;

        using Pass        = FrameGraphPass;
        using Builder     = FrameGraphBuilder;
        using PassBuilder = FrameGraphPassBuilder;
        using Context     = FrameGraphContext;
        using Resource    = FrameGraphResource;
        using Resources   = FrameGraphResources;
        using Buffer      = FrameGraphBuffer;
        using Texture     = FrameGraphTexture;
        using Tlas        = FrameGraphTlas;
        using Allocator   = FrameGraphAllocator;

        template <typename T>
        using Handle        = FrameGraphHandle<T>;
        using TextureHandle = FrameGraphHandle<FrameGraphTexture>;
        using BufferHandle  = FrameGraphHandle<FrameGraphBuffer>;
        using TlasHandle    = FrameGraphHandle<FrameGraphTlas>;

        explicit FrameGraph()                  = default;
        explicit FrameGraph(FrameGraph&&)      = delete;
        explicit FrameGraph(const FrameGraph&) = delete;
        virtual ~FrameGraph();

        void execute(FrameGraphContext* context, FrameGraphAllocator* allocator);

        const FrameGraphResourceModel* get_physical_resource(uint pid) const
        {
            return (pid < physical_resources.size()) ? physical_resources[pid].get() : nullptr;
        }

        usize physical_resource_count() const
        {
            return physical_resources.size();
        }

        View<FrameGraphQueueBatch> get_queue_batches() const { return batches; }
        View<FrameGraphSyncPoint>  get_sync_points() const { return sync_points; }
        bool                       has_async_compute() const { return has_compute_queue; }

    private:
        void compile();

        bool has_cycles() const;

        template <typename T>
        void for_all_consumers(const FrameGraphResourceNode& resource, T&& callback)
        {
            for (auto& pass : resource.consumers)
                callback(passes.at(pass));
        }

        template <typename T>
        void for_all_producers(const FrameGraphResourceNode& resource, T&& callback)
        {
            for (auto& pass : resource.producers)
                callback(passes.at(pass));
        }

        template <typename T>
        void for_all_reads(const FrameGraphPassNode& pass, T&& callback)
        {
            for (auto& resource : pass.reads)
                callback(resource);
        }

        template <typename T>
        void for_all_writes(const FrameGraphPassNode& pass, T&& callback)
        {
            for (auto& resource : pass.writes)
                callback(resource);
        }

    private:
        Vector<FrameGraphPassNode>           passes;
        Vector<FrameGraphResourceNode>       resources;
        Vector<Own<FrameGraphResourceModel>> physical_resources;
        Vector<uint>                         execution_order;
        Vector<FrameGraphQueueBatch>         batches;
        Vector<FrameGraphSyncPoint>          sync_points;
        Vector<uint>                         deferred_deletes;
        bool                                 has_compute_queue = false;
        bool                                 has_multi_queue   = false;
        FrameGraphResources                  registry;
    };

    // -------------------------------------------------------------------------
    // pass builder
    // -------------------------------------------------------------------------

    struct FrameGraphPassBuilder
    {
    public:
        FrameGraphPassBuilder(FrameGraph& graph, uint pass_id)
            : graph(graph), pass_id(pass_id) {}

        template <typename T>
        [[nodiscard]] FrameGraphHandle<T> import(const T& entry)
        {
            uint index      = static_cast<uint>(graph.resources.size());
            auto physical   = std::make_unique<FrameGraphResourceEntry<T>>();
            physical->type  = FrameGraphResourceType::IMPORTED;
            physical->value = entry;

            uint physical_id = static_cast<uint>(graph.physical_resources.size());
            graph.physical_resources.push_back(std::move(physical));

            auto resource                 = FrameGraphResourceNode{};
            resource.rsid                 = index;
            resource.physical_id          = physical_id;
            resource.creator_pass         = pass_id;
            resource.entry                = graph.physical_resources.back().get();
            resource.version_producers[0] = pass_id;

            graph.resources.push_back(resource);
            return FrameGraphHandle<T>{index};
        }

        template <typename T>
        [[nodiscard]] FrameGraphHandle<T> create(const typename T::Descriptor& desc)
        {
            uint index     = static_cast<uint>(graph.resources.size());
            auto physical  = std::make_unique<FrameGraphResourceEntry<T>>();
            physical->type = FrameGraphResourceType::TRANSIENT;
            physical->desc = desc;

            uint physical_id = static_cast<uint>(graph.physical_resources.size());
            graph.physical_resources.push_back(std::move(physical));

            auto resource                 = FrameGraphResourceNode{};
            resource.rsid                 = index;
            resource.physical_id          = physical_id;
            resource.creator_pass         = pass_id;
            resource.entry                = graph.physical_resources.back().get();
            resource.version_producers[0] = pass_id;

            graph.resources.push_back(resource);
            return FrameGraphHandle<T>{index};
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> duplicate(FrameGraphHandle<T> resource)
        {
            auto& from_resource = graph.resources.at(resource.id);

            uint index                                       = static_cast<uint>(graph.resources.size());
            auto res_node                                    = FrameGraphResourceNode{};
            res_node.rsid                                    = index;
            res_node.physical_id                             = from_resource.physical_id;
            res_node.creator_pass                            = pass_id;
            res_node.entry                                   = from_resource.entry;
            res_node.duplicate                               = true;
            res_node.version_producers                       = from_resource.version_producers;
            res_node.version_producers[resource.version + 1] = pass_id;

            graph.resources.push_back(res_node);
            return FrameGraphHandle<T>{index, resource.version + 1};
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> read(FrameGraphHandle<T> resource, FrameGraphReadOp op = FrameGraphReadOp::READ)
        {
            auto  read_resource = FrameGraphReadResource{FrameGraphResource{resource.id, resource.version}, op};
            auto& pass_node     = graph.passes.at(pass_id);
            pass_node.reads.push_back(read_resource);

            auto& resource_node = graph.resources.at(resource.id);
            resource_node.consumers.push_back(pass_id);
            resource_node.last_pass = pass_id;
            resource_node.version_consumers[resource.version].push_back(pass_id);

            return resource;
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> write(FrameGraphHandle<T> resource, FrameGraphWriteOp op = FrameGraphWriteOp::WRITE)
        {
            auto  write_resource = FrameGraphWriteResource{FrameGraphResource{resource.id, resource.version}, op};
            auto& pass_node      = graph.passes.at(pass_id);
            pass_node.writes.push_back(write_resource);

            auto& resource_node = graph.resources.at(resource.id);
            resource_node.producers.push_back(pass_id);
            resource_node.last_pass                               = pass_id;
            resource_node.version_producers[resource.version + 1] = pass_id;

            return FrameGraphHandle<T>{resource.id, resource.version + 1};
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> render(FrameGraphHandle<T> resource)
        {
            return write(resource, FrameGraphWriteOp::RENDER);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> sample(FrameGraphHandle<T> resource)
        {
            return read(resource, FrameGraphReadOp::SAMPLE);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> present(FrameGraphHandle<T> resource)
        {
            return read(resource, FrameGraphReadOp::PRESENT);
        }

        void preserve()
        {
            auto& pass_node = graph.passes.at(pass_id);
            if (pass_node.entry)
                pass_node.entry->preserve();
        }

        void set_queue(GPUQueueType queue)
        {
            auto& pass_node = graph.passes.at(pass_id);
            if (pass_node.entry)
                pass_node.entry->set_queue(queue);
        }

        GPUQueueType get_queue() const
        {
            auto& pass_node = graph.passes.at(pass_id);
            return pass_node.entry ? pass_node.entry->get_queue() : GPUQueueType::DEFAULT;
        }

    private:
        FrameGraph& graph;
        uint        pass_id;
    };

    // -------------------------------------------------------------------------
    // builder
    // -------------------------------------------------------------------------

    struct FrameGraphBuilder
    {
    public:
        explicit FrameGraphBuilder();
        FrameGraphBuilder(FrameGraphBuilder&&)                  = delete;
        FrameGraphBuilder(const FrameGraphBuilder&)             = delete;
        FrameGraphBuilder&  operator=(const FrameGraphBuilder&) = delete;
        FrameGraphBuilder&& operator=(FrameGraphBuilder&&)      = delete;
        virtual ~FrameGraphBuilder()                            = default;

        // modern idiomatic pass declaration with PassData
        template <typename Data, typename Setup, typename Exec>
        Data add_pass(StringView name, Setup&& setup, Exec&& exec)
        {
            auto& pass_entry = create_pass(name);
            Data  data{};

            FrameGraphPassBuilder pass_builder(*graph, this->pass);
            setup(data, pass_builder);

            pass_entry.execute([data, exec = std::forward<Exec>(exec)](FrameGraphResources& resources, FrameGraphContext* ctx) {
                exec(data, resources, ctx);
            });
            return data;
        }

        // modern idiomatic pass declaration without PassData
        template <typename Setup, typename Exec>
        void add_pass(StringView name, Setup&& setup, Exec&& exec)
        {
            auto& pass_entry = create_pass(name);

            FrameGraphPassBuilder pass_builder(*graph, this->pass);
            setup(pass_builder);

            pass_entry.execute([exec = std::forward<Exec>(exec)](FrameGraphResources& resources, FrameGraphContext* ctx) {
                exec(resources, ctx);
            });
        }

        [[nodiscard]] auto create_pass(StringView name) -> FrameGraphPass&;

        template <typename T>
        [[nodiscard]] FrameGraphHandle<T> import(const T& entry)
        {
            uint index      = static_cast<uint>(graph->resources.size());
            auto physical   = std::make_unique<FrameGraphResourceEntry<T>>();
            physical->type  = FrameGraphResourceType::IMPORTED;
            physical->value = entry;

            uint physical_id = static_cast<uint>(graph->physical_resources.size());
            graph->physical_resources.push_back(std::move(physical));

            auto resource                 = FrameGraphResourceNode{};
            resource.rsid                 = index;
            resource.physical_id          = physical_id;
            resource.creator_pass         = is_pass_valid() ? pass : std::numeric_limits<uint>::max();
            resource.entry                = graph->physical_resources.back().get();
            resource.version_producers[0] = resource.creator_pass;

            graph->resources.push_back(resource);
            return FrameGraphHandle<T>{index};
        }

        template <typename T>
        [[nodiscard]] FrameGraphHandle<T> create(const typename T::Descriptor& desc)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to create(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.create<T>(desc);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> duplicate(FrameGraphHandle<T> resource)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to duplicate(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.duplicate(resource);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> read(FrameGraphHandle<T> resource, FrameGraphReadOp op = FrameGraphReadOp::READ)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to read(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.read(resource, op);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> write(FrameGraphHandle<T> resource, FrameGraphWriteOp op = FrameGraphWriteOp::WRITE)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to write(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.write(resource, op);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> render(FrameGraphHandle<T> resource)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to render(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.render(resource);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> sample(FrameGraphHandle<T> resource)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to sample(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.sample(resource);
        }

        template <typename T = void>
        [[nodiscard]] FrameGraphHandle<T> present(FrameGraphHandle<T> resource)
        {
            assert(is_pass_valid() && "must call FrameGraphBuilder::create_pass(...) prior to present(...)");
            FrameGraphPassBuilder pb(*graph, pass);
            return pb.present(resource);
        }

        [[nodiscard]] auto build() -> Own<FrameGraph>;

        Blackboard&       get_blackboard() { return blackboard; }
        const Blackboard& get_blackboard() const { return blackboard; }

    private:
        bool is_pass_valid() const { return pass != 0xFFFFFFFFu; }

    private:
        Own<FrameGraph> graph      = nullptr;
        Blackboard      blackboard = {};
        uint            pass       = 0xFFFFFFFFu;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FRAME_GRAPH_H
