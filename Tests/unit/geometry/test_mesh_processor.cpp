#include <cmath>
#include <doctest/doctest.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Geometry/MeshProcessor.h>
#include <Lyra/Utilities/Stdint.h>

using namespace lyra;

TEST_CASE("geometry::meshlet_desc_layout" * doctest::description("Verify MeshletDesc 32-byte layout and alignment"))
{
    static_assert(sizeof(MeshletDesc) == 32, "MeshletDesc must be 32 bytes");
    CHECK(sizeof(MeshletDesc) == 32);
    CHECK(sizeof(Vector3) == 12);
    CHECK(sizeof(float) == 4);
    CHECK(sizeof(uint) == 4);
    CHECK(sizeof(ushort) == 2);
    CHECK(sizeof(byte) == 1);
}

TEST_CASE("geometry::mikktspace_tangent_generation" * doctest::description("Generate MikkTSpace standard tangents"))
{
    MeshLOD lod;

    // Planar quad in XY plane, normal facing +Z
    Vector<Vector3> positions = {
        Vector3(0.0f, 0.0f, 0.0f),
        Vector3(1.0f, 0.0f, 0.0f),
        Vector3(1.0f, 1.0f, 0.0f),
        Vector3(0.0f, 1.0f, 0.0f)};

    Vector<Vector3> normals = {
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, 1.0f)};

    Vector<Vector2> uvs = {
        Vector2(0.0f, 0.0f),
        Vector2(1.0f, 0.0f),
        Vector2(1.0f, 1.0f),
        Vector2(0.0f, 1.0f)};

    MeshAttribute pos_attr;
    pos_attr.semantics     = MeshSemantics::POSITION;
    pos_attr.format        = GPUVertexFormat::FLOAT32x3;
    pos_attr.element_count = 4;
    pos_attr.data.resize(positions.size() * sizeof(Vector3));
    std::memcpy(pos_attr.data.data(), positions.data(), pos_attr.data.size());
    lod.attributes.push_back(std::move(pos_attr));

    MeshAttribute norm_attr;
    norm_attr.semantics     = MeshSemantics::NORMAL;
    norm_attr.format        = GPUVertexFormat::FLOAT32x3;
    norm_attr.element_count = 4;
    norm_attr.data.resize(normals.size() * sizeof(Vector3));
    std::memcpy(norm_attr.data.data(), normals.data(), norm_attr.data.size());
    lod.attributes.push_back(std::move(norm_attr));

    MeshAttribute uv_attr;
    uv_attr.semantics     = MeshSemantics::TEXCOORD0;
    uv_attr.format        = GPUVertexFormat::FLOAT32x2;
    uv_attr.element_count = 4;
    uv_attr.data.resize(uvs.size() * sizeof(Vector2));
    std::memcpy(uv_attr.data.data(), uvs.data(), uv_attr.data.size());
    lod.attributes.push_back(std::move(uv_attr));

    Vector<uint> indices = {
        0, 1, 2,
        0, 2, 3};

    IndexedTopology indexed;
    indexed.index_format = GPUIndexFormat::UINT32;
    indexed.index_data.resize(indices.size() * sizeof(uint));
    std::memcpy(indexed.index_data.data(), indices.data(), indexed.index_data.size());
    lod.topology = std::move(indexed);

    bool ok = MeshProcessor::generate_mikktspace_tangents(lod);
    CHECK(ok);

    const MeshAttribute* tangent_attr = nullptr;
    for (const auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::TANGENT) {
            tangent_attr = &attr;
            break;
        }
    }

    REQUIRE(tangent_attr != nullptr);
    CHECK(tangent_attr->format == GPUVertexFormat::FLOAT32x4);
    CHECK(tangent_attr->element_count == 4);
    CHECK(tangent_attr->data.size() == 4 * sizeof(Vector4));

    const auto tangents = reinterpret_cast<const Vector4*>(tangent_attr->data.data());
    for (usize i = 0; i < 4; ++i) {
        // Tangent should point along +X (1, 0, 0)
        CHECK(tangents[i].x == doctest::Approx(1.0f).epsilon(0.01f));
        CHECK(tangents[i].y == doctest::Approx(0.0f).epsilon(0.01f));
        CHECK(tangents[i].z == doctest::Approx(0.0f).epsilon(0.01f));
        // Handedness sign should be +1 or -1
        CHECK(std::abs(tangents[i].w) == doctest::Approx(1.0f));
    }
}

TEST_CASE("geometry::meshlet_partitioning_and_flattening" * doctest::description("Meshlet partitioning and flattening"))
{
    MeshLOD lod;

    // Generate a 10x10 quad grid (11x11 = 121 vertices, 100 quads = 200 triangles, 600 indices)
    const uint grid_size = 10;
    const uint vert_dim  = grid_size + 1;

    Vector<Vector3> positions;
    positions.reserve(vert_dim * vert_dim);

    for (uint y = 0; y <= grid_size; ++y) {
        for (uint x = 0; x <= grid_size; ++x) {
            positions.emplace_back(static_cast<float>(x), static_cast<float>(y), 0.0f);
        }
    }

    Vector<uint> indices;
    indices.reserve(grid_size * grid_size * 6);

    for (uint y = 0; y < grid_size; ++y) {
        for (uint x = 0; x < grid_size; ++x) {
            uint p0 = y * vert_dim + x;
            uint p1 = y * vert_dim + (x + 1);
            uint p2 = (y + 1) * vert_dim + (x + 1);
            uint p3 = (y + 1) * vert_dim + x;

            indices.push_back(p0);
            indices.push_back(p1);
            indices.push_back(p2);

            indices.push_back(p0);
            indices.push_back(p2);
            indices.push_back(p3);
        }
    }

    CHECK(positions.size() == 121);
    CHECK(indices.size() == 600);

    MeshAttribute pos_attr;
    pos_attr.semantics     = MeshSemantics::POSITION;
    pos_attr.format        = GPUVertexFormat::FLOAT32x3;
    pos_attr.element_count = static_cast<uint>(positions.size());
    pos_attr.data.resize(positions.size() * sizeof(Vector3));
    std::memcpy(pos_attr.data.data(), positions.data(), pos_attr.data.size());
    lod.attributes.push_back(std::move(pos_attr));

    IndexedTopology indexed;
    indexed.index_format = GPUIndexFormat::UINT32;
    indexed.index_data.resize(indices.size() * sizeof(uint));
    std::memcpy(indexed.index_data.data(), indices.data(), indexed.index_data.size());
    lod.topology = std::move(indexed);

    // Build meshlets with max 64 vertices and 126 triangles
    bool meshlet_ok = MeshProcessor::build_meshlets(lod, 64, 126, 0.5f);
    CHECK(meshlet_ok);

    const auto meshlets = lod.get_meshlets();
    REQUIRE(meshlets != nullptr);

    // 121 vertices and 200 triangles should be partitioned into at least 2 meshlets
    CHECK(meshlets->meshlets.size() >= 2);

    uint total_triangles = 0;
    for (const auto& m : meshlets->meshlets) {
        CHECK(m.vertex_count > 0);
        CHECK(m.vertex_count <= 64);
        CHECK(m.triangle_count > 0);
        CHECK(m.triangle_count <= 126);

        CHECK(m.vertex_offset + m.vertex_count <= meshlets->meshlet_vertices.size());
        CHECK(m.triangle_offset + m.triangle_count * 3 <= meshlets->meshlet_triangles.size());

        // Bounding sphere radius should be positive
        CHECK(m.radius > 0.0f);

        // Verify micro-indices point to local vertices within [0, vertex_count)
        for (uint t = 0; t < static_cast<uint>(m.triangle_count) * 3u; ++t) {
            ubyte micro_idx = meshlets->meshlet_triangles[m.triangle_offset + t];
            CHECK(micro_idx < m.vertex_count);
        }

        // Verify meshlet vertex indices point to valid mesh vertices within [0, 121)
        for (uint v = 0; v < m.vertex_count; ++v) {
            uint global_vert = meshlets->meshlet_vertices[m.vertex_offset + v];
            CHECK(global_vert < positions.size());
        }

        total_triangles += m.triangle_count;
    }

    CHECK(total_triangles == 200);

    // Test flattening back to indexed topology
    IndexedTopology flattened = MeshProcessor::flatten_meshlets_to_indexed(*meshlets);
    CHECK(flattened.index_format == GPUIndexFormat::UINT32);
    CHECK(flattened.index_data.size() == indices.size() * sizeof(uint));

    const auto flat_indices = reinterpret_cast<const uint*>(flattened.index_data.data());
    for (usize i = 0; i < indices.size(); ++i) {
        CHECK(flat_indices[i] < positions.size());
    }
}

TEST_CASE("mesh_processor::generate_lods")
{
    constexpr uint  grid = 20; // 20x20 quads = 800 triangles (> min_triangles = 256)
    Vector<Vector3> positions;
    Vector<Vector3> normals;
    positions.reserve((grid + 1) * (grid + 1));
    normals.reserve((grid + 1) * (grid + 1));

    for (uint y = 0; y <= grid; ++y) {
        for (uint x = 0; x <= grid; ++x) {
            positions.push_back(Vector3(static_cast<float>(x), static_cast<float>(y), 0.0f));
            normals.push_back(Vector3(0.0f, 0.0f, 1.0f));
        }
    }

    Vector<uint> indices;
    indices.reserve(grid * grid * 6);
    for (uint y = 0; y < grid; ++y) {
        for (uint x = 0; x < grid; ++x) {
            uint tl = y * (grid + 1) + x;
            uint tr = tl + 1;
            uint bl = (y + 1) * (grid + 1) + x;
            uint br = bl + 1;
            indices.insert(indices.end(), {tl, bl, tr, tr, bl, br});
        }
    }

    MeshAsset mesh{};
    mesh.min_bounds = Vector3(0.0f, 0.0f, 0.0f);
    mesh.max_bounds = Vector3(static_cast<float>(grid), static_cast<float>(grid), 0.0f);

    MeshLOD&      lod0 = mesh.lods.emplace_back();
    MeshAttribute pos_attr{};
    pos_attr.semantics     = MeshSemantics::POSITION;
    pos_attr.format        = GPUVertexFormat::FLOAT32x3;
    pos_attr.element_count = static_cast<uint>(positions.size());
    pos_attr.data.resize(positions.size() * sizeof(Vector3));
    std::memcpy(pos_attr.data.data(), positions.data(), pos_attr.data.size());

    MeshAttribute norm_attr{};
    norm_attr.semantics     = MeshSemantics::NORMAL;
    norm_attr.format        = GPUVertexFormat::FLOAT32x3;
    norm_attr.element_count = static_cast<uint>(normals.size());
    norm_attr.data.resize(normals.size() * sizeof(Vector3));
    std::memcpy(norm_attr.data.data(), normals.data(), norm_attr.data.size());

    lod0.attributes.push_back(std::move(pos_attr));
    lod0.attributes.push_back(std::move(norm_attr));

    IndexedTopology topo{};
    topo.index_format = GPUIndexFormat::UINT32;
    topo.index_data.resize(indices.size() * sizeof(uint));
    std::memcpy(topo.index_data.data(), indices.data(), topo.index_data.size());
    lod0.topology = std::move(topo);

    MeshLODGenerationSettings settings{};
    settings.max_lods      = 4;
    settings.min_triangles = 256;
    settings.max_error     = 0.1f;

    REQUIRE(MeshProcessor::generate_lods(mesh, settings));
    REQUIRE(mesh.lods.size() >= 2);
    REQUIRE(mesh.lods.size() <= 4);
    CHECK(mesh.lods[0].screen_size == doctest::Approx(1.0f));

    usize prev_tris = indices.size() / 3;
    for (usize i = 1; i < mesh.lods.size(); ++i) {
        const auto& lod     = mesh.lods[i];
        const auto* indexed = lod.get_indexed();
        REQUIRE(indexed != nullptr);
        const usize tri_count = indexed->index_data.size() / (sizeof(uint) * 3);
        CHECK(tri_count < prev_tris);
        CHECK(lod.screen_size < mesh.lods[i - 1].screen_size);
        prev_tris = tri_count;

        REQUIRE(lod.attributes.size() == 2);
        const usize vcount = lod.attributes[0].element_count;
        CHECK(lod.attributes[1].element_count == vcount);

        const auto* lod_idx = reinterpret_cast<const uint*>(indexed->index_data.data());
        for (usize k = 0; k < indexed->index_data.size() / sizeof(uint); ++k) {
            CHECK(lod_idx[k] < vcount);
        }
    }
}
