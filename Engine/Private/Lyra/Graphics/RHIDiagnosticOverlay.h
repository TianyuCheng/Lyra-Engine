#pragma once

#ifndef LYRA_ENGINE_GRAPHICS_RHI_DIAGNOSTIC_OVERLAY_H
#define LYRA_ENGINE_GRAPHICS_RHI_DIAGNOSTIC_OVERLAY_H

#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIDiagnostics.h>

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Sync.h>
#include <Lyra/Utilities/Logger.h>

namespace lyra
{
    /**
     * @brief Transparent interception layer wrapping RenderAPI for GPU crash root-cause diagnostics.
     *
     * Functions like a Vulkan loader layer: intercepts draw/dispatch/pass calls to populate
     * a persistent ring buffer of execution markers without invading backend implementations.
     */
    struct RHIDiagnosticOverlay
    {
    public:
        static constexpr uint DEFAULT_RING_CAPACITY = 4096;

        static auto init(RenderAPI* base_api, StringView backend_name = "") -> RenderAPI*;
        static void shutdown();
        static bool is_enabled();

        static auto get_entries() -> View<RHIBreadcrumbEntry>;
        static uint get_total_recorded();

        static uint record_pass_begin(StringView pass_name, ulong pass_hash = 0);
        static uint record_pass_end();
        static void record_pipeline(ulong pipeline_hash);
        static uint record_draw(uint vertex_count, uint instance_count, uint first_vertex = 0);
        static uint record_draw_indexed(uint index_count, uint instance_count, uint first_index = 0);
        static uint record_dispatch(uint x, uint y, uint z);
        static uint record_marker(StringView marker_label);

        static void mark_completed(uint sequence_index);
        static void mark_all_completed_up_to(uint sequence_index);
        static void reset_frame();

        static auto analyze(StringView failure_reason = "", StringView backend = "") -> RHICrashReport;
        static auto format_report(const RHICrashReport& report) -> String;
        static Path write_crash_dump(const RHICrashReport& report, const Path& output_dir = ".");
        static Path on_device_loss(StringView failure_reason, StringView backend = "", bool trigger_break = true);

        static auto get_base_api() -> RenderAPI* { return s_base_api; }

    private:
        static uint push_entry(const RHIBreadcrumbEntry& entry);

        static inline RenderAPI*                 s_base_api             = nullptr;
        static inline RenderAPI                  s_intercepted_api      = {};
        static inline bool                       s_enabled              = false;
        static inline String                     s_backend_name         = "Generic";
        static inline Mutex                      s_mutex                = {};
        static inline uint                       s_capacity             = DEFAULT_RING_CAPACITY;
        static inline uint                       s_total_recorded       = 0;
        static inline Vector<RHIBreadcrumbEntry> s_entries              = {};
        static inline ulong                      s_active_pass_hash     = 0;
        static inline char                       s_active_pass_name[32] = {};
        static inline ulong                      s_active_pipeline_hash = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_GRAPHICS_RHI_DIAGNOSTIC_OVERLAY_H
