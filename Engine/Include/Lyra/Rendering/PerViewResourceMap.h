#pragma once

#ifndef LYRA_ENGINE_RENDERING_PER_VIEW_RESOURCE_MAP_H
#define LYRA_ENGINE_RENDERING_PER_VIEW_RESOURCE_MAP_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Utility container managing per-view GPU resources keyed by RenderViewID.
     *
     * Supports automatic recreation when a view's extent changes and frame-based
     * garbage collection for destroyed or inactive views.
     *
     * @tparam T Resource bundle type owned per view.
     */
    template <typename T>
    struct PerViewResourceMap
    {
    public:
        struct Entry
        {
            T           resource        = {};
            GPUExtent2D extent          = {0, 0};
            ulong       last_used_frame = 0;
        };

        PerViewResourceMap()  = default;
        ~PerViewResourceMap() = default;

        T* find(RenderViewID id)
        {
            auto it = entries.find(id.value);
            return it != entries.end() ? &it->second.resource : nullptr;
        }

        const T* find(RenderViewID id) const
        {
            auto it = entries.find(id.value);
            return it != entries.end() ? &it->second.resource : nullptr;
        }

        Entry* find_entry(RenderViewID id)
        {
            auto it = entries.find(id.value);
            return it != entries.end() ? &it->second : nullptr;
        }

        const Entry* find_entry(RenderViewID id) const
        {
            auto it = entries.find(id.value);
            return it != entries.end() ? &it->second : nullptr;
        }

        /**
         * @brief Retrieve an existing entry for `id` matching `extent`, or create/recreate it.
         *
         * If an existing entry has a different extent, `retire_fn(entry.resource)` is invoked
         * before `create_fn(extent)` builds the replacement.
         */
        template <typename CreateFn, typename RetireFn>
        Entry& get_or_create(RenderViewID id, GPUExtent2D extent, CreateFn&& create_fn, RetireFn&& retire_fn)
        {
            auto it = entries.find(id.value);
            if (it != entries.end()) {
                Entry& entry          = it->second;
                entry.last_used_frame = current_frame;
                if (entry.extent.width == extent.width && entry.extent.height == extent.height) {
                    return entry;
                }
                retire_fn(entry.resource);
                entry.resource = create_fn(extent);
                entry.extent   = extent;
                return entry;
            }

            Entry new_entry{};
            new_entry.resource        = create_fn(extent);
            new_entry.extent          = extent;
            new_entry.last_used_frame = current_frame;
            auto [inserted, _]        = entries.emplace(id.value, std::move(new_entry));
            return inserted->second;
        }

        template <typename RetireFn>
        bool erase(RenderViewID id, RetireFn&& retire_fn)
        {
            auto it = entries.find(id.value);
            if (it == entries.end()) {
                return false;
            }
            retire_fn(it->second.resource);
            entries.erase(it);
            return true;
        }

        /**
         * @brief Advance the internal frame counter and retire entries unused for more than `max_unused_frames`.
         */
        template <typename RetireFn>
        void gc(ulong max_unused_frames, RetireFn&& retire_fn)
        {
            ++current_frame;
            for (auto it = entries.begin(); it != entries.end();) {
                if (current_frame - it->second.last_used_frame > max_unused_frames) {
                    retire_fn(it->second.resource);
                    entries.erase(it++);
                } else {
                    ++it;
                }
            }
        }

        template <typename RetireFn>
        void clear(RetireFn&& retire_fn)
        {
            for (auto& [key, entry] : entries) {
                retire_fn(entry.resource);
            }
            entries.clear();
        }

        template <typename Fn>
        void for_each(Fn&& fn)
        {
            for (auto& [key, entry] : entries) {
                fn(RenderViewID{key}, entry);
            }
        }

        usize size() const { return entries.size(); }
        bool  empty() const { return entries.empty(); }

        void advance_frame() { ++current_frame; }

    private:
        ulong                 current_frame = 0;
        HashMap<ulong, Entry> entries;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PER_VIEW_RESOURCE_MAP_H
