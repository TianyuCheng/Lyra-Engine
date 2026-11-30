#include <Lyra/Geometry/MeshProcessor.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Math.h>
#include <meshoptimizer.h>
#include <mikktspace.h>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("MeshProcessor", LogLevel::info);
    return logger;
}

// =========================================================================
// MikkTSpace implementation
// =========================================================================

struct MikkUserData
{
    const Vector3*  positions   = nullptr;
    const Vector3*  normals     = nullptr;
    const Vector2*  uvs         = nullptr;
    const ushort*   indices16   = nullptr;
    const uint*     indices32   = nullptr;
    uint            index_count = 0;
    Vector<Vector4> accumulated_tangents;
    Vector<uint>    tangent_counts;

    uint get_vertex_index(uint face, uint vert) const
    {
        uint flat_idx = face * 3 + vert;
        if (flat_idx >= index_count) return 0;
        return indices16 ? static_cast<uint>(indices16[flat_idx]) : indices32[flat_idx];
    }
};

static int mikk_get_num_faces(const SMikkTSpaceContext* context)
{
    const auto user = static_cast<const MikkUserData*>(context->m_pUserData);
    return static_cast<int>(user->index_count / 3);
}

static int mikk_get_num_vertices_of_face(const SMikkTSpaceContext* /*context*/, const int /*face*/)
{
    return 3;
}

static void mikk_get_position(const SMikkTSpaceContext* context, float pos_out[], const int face, const int vert)
{
    const auto  user = static_cast<const MikkUserData*>(context->m_pUserData);
    uint        idx  = user->get_vertex_index(static_cast<uint>(face), static_cast<uint>(vert));
    const auto& pos  = user->positions[idx];
    pos_out[0]       = pos.x;
    pos_out[1]       = pos.y;
    pos_out[2]       = pos.z;
}

static void mikk_get_normal(const SMikkTSpaceContext* context, float norm_out[], const int face, const int vert)
{
    const auto  user = static_cast<const MikkUserData*>(context->m_pUserData);
    uint        idx  = user->get_vertex_index(static_cast<uint>(face), static_cast<uint>(vert));
    const auto& norm = user->normals[idx];
    norm_out[0]      = norm.x;
    norm_out[1]      = norm.y;
    norm_out[2]      = norm.z;
}

static void mikk_get_tex_coord(const SMikkTSpaceContext* context, float uv_out[], const int face, const int vert)
{
    const auto  user = static_cast<const MikkUserData*>(context->m_pUserData);
    uint        idx  = user->get_vertex_index(static_cast<uint>(face), static_cast<uint>(vert));
    const auto& uv   = user->uvs[idx];
    uv_out[0]        = uv.x;
    uv_out[1]        = uv.y;
}

static void mikk_set_tspace_basic(
    const SMikkTSpaceContext* context,
    const float               tangent[],
    const float               sign,
    const int                 face,
    const int                 vert)
{
    auto user = static_cast<MikkUserData*>(context->m_pUserData);
    uint idx  = user->get_vertex_index(static_cast<uint>(face), static_cast<uint>(vert));

    user->accumulated_tangents[idx] += Vector4(tangent[0], tangent[1], tangent[2], sign);
    user->tangent_counts[idx]++;
}

bool MeshProcessor::generate_mikktspace_tangents(MeshLOD& lod)
{
    const MeshAttribute* pos_attr = nullptr;
    const MeshAttribute* nrm_attr = nullptr;
    const MeshAttribute* uv_attr  = nullptr;

    for (const auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::POSITION) pos_attr = &attr;
        if (attr.semantics == MeshSemantics::NORMAL) nrm_attr = &attr;
        if (attr.semantics == MeshSemantics::TEXCOORD0) uv_attr = &attr;
    }

    if (!pos_attr || !nrm_attr || !uv_attr) {
        get_logger()->warn("cannot generate mikktspace tangents: missing position, normal, or texcoord0");
        return false;
    }

    const auto indexed = lod.get_indexed();
    if (!indexed || indexed->index_data.empty()) {
        get_logger()->warn("cannot generate mikktspace tangents: indexed topology required");
        return false;
    }

    uint vertex_count = pos_attr->element_count;
    if (vertex_count == 0) return false;

    MikkUserData user;
    user.positions = reinterpret_cast<const Vector3*>(pos_attr->data.data());
    user.normals   = reinterpret_cast<const Vector3*>(nrm_attr->data.data());
    user.uvs       = reinterpret_cast<const Vector2*>(uv_attr->data.data());
    user.accumulated_tangents.resize(vertex_count, Vector4(0.0f));
    user.tangent_counts.resize(vertex_count, 0);

    if (indexed->index_format == GPUIndexFormat::UINT16) {
        user.indices16   = reinterpret_cast<const ushort*>(indexed->index_data.data());
        user.index_count = static_cast<uint>(indexed->index_data.size() / sizeof(ushort));
    } else {
        user.indices32   = reinterpret_cast<const uint*>(indexed->index_data.data());
        user.index_count = static_cast<uint>(indexed->index_data.size() / sizeof(uint));
    }

    if (user.index_count < 3) return false;

    SMikkTSpaceInterface iface{};
    iface.m_getNumFaces          = mikk_get_num_faces;
    iface.m_getNumVerticesOfFace = mikk_get_num_vertices_of_face;
    iface.m_getPosition          = mikk_get_position;
    iface.m_getNormal            = mikk_get_normal;
    iface.m_getTexCoord          = mikk_get_tex_coord;
    iface.m_setTSpaceBasic       = mikk_set_tspace_basic;

    SMikkTSpaceContext context{};
    context.m_pInterface = &iface;
    context.m_pUserData  = &user;

    // run mikktspace generator
    if (!genTangSpaceDefault(&context)) {
        get_logger()->error("mikktspace genTangSpaceDefault failed");
        return false;
    }

    // find or create tangent attribute
    MeshAttribute* tan_attr = nullptr;
    for (auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::TANGENT) {
            tan_attr = &attr;
            break;
        }
    }

    if (!tan_attr) {
        tan_attr            = &lod.attributes.emplace_back();
        tan_attr->semantics = MeshSemantics::TANGENT;
        tan_attr->format    = GPUVertexFormat::FLOAT32x4;
    }

    tan_attr->element_count = vertex_count;
    tan_attr->data.resize(vertex_count * sizeof(Vector4));
    auto dst = reinterpret_cast<Vector4*>(tan_attr->data.data());

    for (uint i = 0; i < vertex_count; ++i) {
        Vector4 acc = user.accumulated_tangents[i];
        Vector3 t   = Vector3(acc.x, acc.y, acc.z);
        float   len = glm::length(t);
        if (len > 1e-6f) {
            t = glm::normalize(t);
        } else {
            t = Vector3(1.0f, 0.0f, 0.0f);
        }
        float sign = (acc.w >= 0.0f) ? 1.0f : -1.0f;
        dst[i]     = Vector4(t.x, t.y, t.z, sign);
    }

    return true;
}

// =========================================================================
// Meshletization implementation
// =========================================================================

bool MeshProcessor::build_meshlets(
    MeshLOD& lod,
    uint     max_vertices,
    uint     max_triangles,
    float    cone_weight)
{
    const MeshAttribute* pos_attr = nullptr;
    for (const auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::POSITION) {
            pos_attr = &attr;
            break;
        }
    }

    if (!pos_attr || pos_attr->element_count == 0) {
        get_logger()->warn("cannot build meshlets: missing position attribute");
        return false;
    }

    const auto indexed = lod.get_indexed();
    if (!indexed || indexed->index_data.empty()) {
        get_logger()->warn("cannot build meshlets: missing indexed topology");
        return false;
    }

    const auto vertex_positions = reinterpret_cast<const float*>(pos_attr->data.data());
    usize      vertex_count     = pos_attr->element_count;
    usize      positions_stride = sizeof(Vector3);

    // convert 16-bit indices to 32-bit if needed for meshopt
    Vector<uint> temp_indices32;
    const uint*  indices_ptr = nullptr;
    usize        index_count = 0;

    if (indexed->index_format == GPUIndexFormat::UINT16) {
        index_count          = indexed->index_data.size() / sizeof(ushort);
        const auto indices16 = reinterpret_cast<const ushort*>(indexed->index_data.data());
        temp_indices32.resize(index_count);
        for (usize i = 0; i < index_count; ++i) {
            temp_indices32[i] = static_cast<uint>(indices16[i]);
        }
        indices_ptr = temp_indices32.data();
    } else {
        index_count = indexed->index_data.size() / sizeof(uint);
        indices_ptr = reinterpret_cast<const uint*>(indexed->index_data.data());
    }

    if (index_count < 3) return false;

    MeshletTopology result;

    // if surfaces exist, process each surface slice into meshlets
    Vector<MeshSurface> surfaces_copy = lod.surfaces;
    if (surfaces_copy.empty()) {
        MeshSurface full_surface;
        full_surface.slice.first_index  = 0;
        full_surface.slice.index_count  = static_cast<uint>(index_count);
        full_surface.slice.first_vertex = 0;
        full_surface.slice.vertex_count = static_cast<uint>(vertex_count);
        surfaces_copy.push_back(full_surface);
    }

    for (auto& surf : surfaces_copy) {
        uint surf_first_index = surf.slice.first_index;
        uint surf_index_count = surf.slice.index_count;

        if (surf_first_index + surf_index_count > index_count || surf_index_count < 3) {
            surf.first_meshlet = static_cast<uint>(result.meshlets.size());
            surf.meshlet_count = 0;
            continue;
        }

        const uint* surf_indices = indices_ptr + surf_first_index;

        usize                   max_meshlets = meshopt_buildMeshletsBound(surf_index_count, max_vertices, max_triangles);
        Vector<meshopt_Meshlet> opt_meshlets(max_meshlets);
        Vector<uint>            opt_meshlet_vertices(surf_index_count);
        Vector<ubyte>           opt_meshlet_triangles(surf_index_count);

        usize meshlet_count = meshopt_buildMeshlets(
            opt_meshlets.data(),
            opt_meshlet_vertices.data(),
            opt_meshlet_triangles.data(),
            surf_indices,
            surf_index_count,
            vertex_positions,
            vertex_count,
            positions_stride,
            max_vertices,
            max_triangles,
            cone_weight);

        surf.first_meshlet = static_cast<uint>(result.meshlets.size());
        surf.meshlet_count = static_cast<uint>(meshlet_count);

        for (usize i = 0; i < meshlet_count; ++i) {
            const auto& m = opt_meshlets[i];

            meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                &opt_meshlet_vertices[m.vertex_offset],
                &opt_meshlet_triangles[m.triangle_offset],
                m.triangle_count,
                vertex_positions,
                vertex_count,
                positions_stride);

            MeshletDesc desc{};
            desc.center          = Vector3(bounds.center[0], bounds.center[1], bounds.center[2]);
            desc.radius          = bounds.radius;
            desc.cone_axis[0]    = bounds.cone_axis_s8[0];
            desc.cone_axis[1]    = bounds.cone_axis_s8[1];
            desc.cone_axis[2]    = bounds.cone_axis_s8[2];
            desc.cone_cutoff     = bounds.cone_cutoff_s8;
            desc.vertex_offset   = static_cast<uint>(result.meshlet_vertices.size());
            desc.triangle_offset = static_cast<uint>(result.meshlet_triangles.size());
            desc.vertex_count    = static_cast<ushort>(m.vertex_count);
            desc.triangle_count  = static_cast<ushort>(m.triangle_count);

            result.meshlets.push_back(desc);

            // copy vertex indirection indices
            for (uint v = 0; v < m.vertex_count; ++v) {
                result.meshlet_vertices.push_back(opt_meshlet_vertices[m.vertex_offset + v]);
            }

            // copy micro-indices (3 bytes per triangle)
            uint tri_indices_count = m.triangle_count * 3;
            for (uint t = 0; t < tri_indices_count; ++t) {
                result.meshlet_triangles.push_back(opt_meshlet_triangles[m.triangle_offset + t]);
            }
        }
    }

    if (!lod.surfaces.empty()) {
        lod.surfaces = std::move(surfaces_copy);
    }

    lod.topology = std::move(result);
    return true;
}

IndexedTopology MeshProcessor::flatten_meshlets_to_indexed(const MeshletTopology& meshlet_topo)
{
    IndexedTopology indexed;
    indexed.index_format = GPUIndexFormat::UINT32;

    uint total_indices = 0;
    for (const auto& m : meshlet_topo.meshlets) {
        total_indices += static_cast<uint>(m.triangle_count) * 3;
    }

    indexed.index_data.resize(total_indices * sizeof(uint));
    auto dst = reinterpret_cast<uint*>(indexed.index_data.data());

    uint out_idx = 0;
    for (const auto& m : meshlet_topo.meshlets) {
        uint tri_indices_count = static_cast<uint>(m.triangle_count) * 3;
        for (uint i = 0; i < tri_indices_count; ++i) {
            ubyte local_v  = meshlet_topo.meshlet_triangles[m.triangle_offset + i];
            uint  global_v = meshlet_topo.meshlet_vertices[m.vertex_offset + local_v];
            dst[out_idx++] = global_v;
        }
    }

    return indexed;
}
