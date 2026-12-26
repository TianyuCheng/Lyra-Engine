#include <doctest/doctest.h>
#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

using namespace lyra;

TEST_CASE("FroxelGridDesc::from_extent computes tile grid and clamps depth planes")
{
    SUBCASE("Standard 1920x1080 with 16x16x24 default config")
    {
        auto desc = FroxelGridDesc::from_extent({1920, 1080}, 0.1f, 1000.0f);
        CHECK_EQ(desc.grid_x, 120u);
        CHECK_EQ(desc.grid_y, 68u); // ceil(1080 / 16) = 68
        CHECK_EQ(desc.grid_z, 24u);
        CHECK_EQ(desc.total_froxels(), 120u * 68u * 24u);
        CHECK_EQ(desc.near_plane, doctest::Approx(0.1f));
        CHECK_EQ(desc.far_plane, doctest::Approx(1000.0f));
        CHECK_EQ(desc.screen_resolution.x, doctest::Approx(1920.0f));
        CHECK_EQ(desc.screen_resolution.y, doctest::Approx(1080.0f));
    }

    SUBCASE("Minimum 1x1 grid for tiny or zero extent and invalid planes")
    {
        auto desc = FroxelGridDesc::from_extent({0, 0}, -1.0f, -5.0f);
        CHECK_EQ(desc.grid_x, 1u);
        CHECK_EQ(desc.grid_y, 1u);
        CHECK_EQ(desc.grid_z, 24u);
        CHECK(desc.near_plane > 0.0f);
        CHECK(desc.far_plane > desc.near_plane);
    }

    SUBCASE("Custom volumetric froxel config")
    {
        FroxelGridConfig cfg{};
        cfg.tile_size_x        = 8;
        cfg.tile_size_y        = 8;
        cfg.depth_slices       = 64;
        cfg.depth_distribution = FroxelDepthDistribution::LINEAR;

        auto desc = FroxelGridDesc::from_extent({1280, 720}, 0.5f, 200.0f, cfg);
        CHECK_EQ(desc.grid_x, 160u);
        CHECK_EQ(desc.grid_y, 90u);
        CHECK_EQ(desc.grid_z, 64u);
        CHECK_EQ(desc.depth_distribution, FroxelDepthDistribution::LINEAR);
    }
}

TEST_CASE("FroxelGridDesc depth slice mapping roundtrips")
{
    SUBCASE("Exponential depth distribution")
    {
        FroxelGridConfig cfg{};
        cfg.depth_slices       = 24;
        cfg.depth_distribution = FroxelDepthDistribution::EXPONENTIAL;
        auto desc              = FroxelGridDesc::from_extent({1280, 720}, 0.1f, 100.0f, cfg);

        CHECK_EQ(desc.slice_to_view_z(0.0f), doctest::Approx(0.1f));
        CHECK_EQ(desc.slice_to_view_z(24.0f), doctest::Approx(100.0f));

        for (uint s = 0; s <= 24; ++s) {
            float z    = desc.slice_to_view_z(static_cast<float>(s));
            float back = desc.view_z_to_slice(z);
            CHECK_EQ(back, doctest::Approx(static_cast<float>(s)).epsilon(1e-4f));
        }
    }

    SUBCASE("Linear depth distribution")
    {
        FroxelGridConfig cfg{};
        cfg.depth_slices       = 32;
        cfg.depth_distribution = FroxelDepthDistribution::LINEAR;
        auto desc              = FroxelGridDesc::from_extent({1280, 720}, 1.0f, 65.0f, cfg);

        CHECK_EQ(desc.slice_to_view_z(0.0f), doctest::Approx(1.0f));
        CHECK_EQ(desc.slice_to_view_z(16.0f), doctest::Approx(33.0f));
        CHECK_EQ(desc.slice_to_view_z(32.0f), doctest::Approx(65.0f));
        CHECK_EQ(desc.view_z_to_slice(33.0f), doctest::Approx(16.0f).epsilon(1e-4f));
    }
}

TEST_CASE("FroxelGridDesc indexing and FroxelGridUniforms packing")
{
    auto desc = FroxelGridDesc::from_extent({320, 180}, 0.1f, 100.0f);
    CHECK_EQ(desc.grid_x, 20u);
    CHECK_EQ(desc.grid_y, 12u);
    CHECK_EQ(desc.grid_z, 24u);

    // Flat index at (0, 0, 0) and (grid_x-1, grid_y-1, grid_z-1)
    CHECK_EQ(desc.froxel_index(0, 0, 0), 0u);
    CHECK_EQ(desc.froxel_index(19, 11, 23), desc.total_froxels() - 1u);

    // Near-plane pixel (0, 0) maps to froxel 0
    CHECK_EQ(desc.compute_froxel_index(0.0f, 0.0f, 0.1f), 0u);

    // Out-of-bounds pixel clamps to last froxel
    CHECK_EQ(desc.compute_froxel_index(9999.0f, 9999.0f, 9999.0f), desc.total_froxels() - 1u);

    // Uniform packing
    auto uniforms = FroxelGridUniforms::from_desc(desc);
    CHECK_EQ(uniforms.screen_and_planes.x, doctest::Approx(320.0f));
    CHECK_EQ(uniforms.screen_and_planes.y, doctest::Approx(180.0f));
    CHECK_EQ(uniforms.screen_and_planes.z, doctest::Approx(0.1f));
    CHECK_EQ(uniforms.screen_and_planes.w, doctest::Approx(100.0f));
    CHECK_EQ(uniforms.grid_x, 20u);
    CHECK_EQ(uniforms.grid_y, 12u);
    CHECK_EQ(uniforms.grid_z, 24u);
    CHECK_EQ(uniforms.tile_size_x, 16u);
    CHECK_EQ(uniforms.tile_size_y, 16u);
    CHECK_EQ(uniforms.depth_distribution, 0u);
}

TEST_CASE("LightCullingPass::compute_index_list_capacity compares fixed and compact allocations")
{
    // 4K (3840x2160) with default 16x16x24 froxels => 240 x 135 x 24 = 777,600 clusters
    const auto desc_4k = FroxelGridDesc::from_extent({3840, 2160}, 0.1f, 100.0f);
    CHECK_EQ(desc_4k.grid_x, 240u);
    CHECK_EQ(desc_4k.grid_y, 135u);
    CHECK_EQ(desc_4k.grid_z, 24u);
    CHECK_EQ(desc_4k.total_froxels(), 777600u);

    SUBCASE("Fixed 64 indices per cluster reserves ~190 MiB at 4K")
    {
        LightCullingConfig fixed_cfg{};
        fixed_cfg.allocation_mode        = LightCullingAllocationMode::FIXED;
        fixed_cfg.max_lights_per_cluster = 64u;
        const uint cap                   = LightCullingPass::compute_index_list_capacity(desc_4k.total_froxels(), 65u, fixed_cfg);
        CHECK_EQ(cap, 777600u * 64u);
    }

    SUBCASE("Compact allocation shrinks dramatically for empty and typical 4K scenes")
    {
        LightCullingConfig compact_cfg{};
        compact_cfg.allocation_mode = LightCullingAllocationMode::COMPACT;

        // Zero local lights needs only a 1-uint placeholder
        CHECK_EQ(LightCullingPass::compute_index_list_capacity(desc_4k.total_froxels(), 0u, compact_cfg), 1u);

        // 65 local lights at 4K uses avg_budget = 777,600 * 8 = 6,220,800 (~23.7 MiB, 8x smaller than fixed)
        const uint cap_4k = LightCullingPass::compute_index_list_capacity(desc_4k.total_froxels(), 65u, compact_cfg);
        CHECK_EQ(cap_4k, 777600u * 8u);
        CHECK_LT(cap_4k, 777600u * 64u);
    }

    SUBCASE("Compact allocation scales to worst-case when below floor")
    {
        // 640x480 with 16x16x24 = 28,800 clusters; 65 lights worst-case = 1,872,000 (< 2M floor)
        const auto         desc_vga = FroxelGridDesc::from_extent({640, 480}, 0.1f, 100.0f);
        LightCullingConfig compact_cfg{};
        compact_cfg.allocation_mode = LightCullingAllocationMode::COMPACT;
        const uint cap              = LightCullingPass::compute_index_list_capacity(desc_vga.total_froxels(), 65u, compact_cfg);
        CHECK_EQ(cap, desc_vga.total_froxels() * 65u);
    }

    SUBCASE("Explicit capacity override and LightCullingStats helpers")
    {
        LightCullingConfig cfg{};
        cfg.allocation_mode         = LightCullingAllocationMode::COMPACT;
        cfg.explicit_index_capacity = 128u;
        CHECK_EQ(LightCullingPass::compute_index_list_capacity(desc_4k.total_froxels(), 65u, cfg), 128u);

        LightCullingStats stats{};
        stats.total_light_refs       = 650u;
        stats.written_light_refs     = 640u;
        stats.overflow_clusters      = 10u;
        stats.dropped_light_refs     = 10u;
        stats.max_lights_per_cluster = 65u;
        stats.non_empty_clusters     = 10u;
        stats.capacity_indices       = 1280u;

        CHECK(stats.has_overflow());
        CHECK_EQ(stats.occupancy_ratio(), doctest::Approx(0.5));
        CHECK_EQ(stats.average_lights_per_cluster(100u), doctest::Approx(6.5));
        CHECK_EQ(stats.average_lights_per_non_empty_cluster(), doctest::Approx(65.0));
    }
}
