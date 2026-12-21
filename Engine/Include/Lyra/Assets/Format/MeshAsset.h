#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_MESHASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_MESHASSET_H

#include <Lyra/Graphics/RHIEnums.h>

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Assets/AMSEnums.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief Semantics for mesh attributes.
     */
    enum struct MeshSemantics : uint
    {
        POSITION,
        NORMAL,
        TANGENT,
        BITANGENT,
        COLOR0,
        COLOR1,
        COLOR2,
        COLOR3,
        TEXCOORD0,
        TEXCOORD1,
        TEXCOORD2,
        TEXCOORD3,
        TEXCOORD4,
        TEXCOORD5,
        TEXCOORD6,
        TEXCOORD7,
        JOINTS0,
        JOINTS1,
        WEIGHTS0,
        WEIGHTS1,
        CUSTOM0,
        CUSTOM1,
        CUSTOM2,
        CUSTOM3,
        CUSTOM4,
        CUSTOM5,
        CUSTOM6,
        CUSTOM7,
    };

    /**
     * @brief A single vertex attribute stream.
     */
    struct MeshAttribute
    {
        MeshSemantics   semantics;
        GPUVertexFormat format;
        uint            element_count;
        Vector<ubyte>   data;
    };

    /**
     * @brief Range in geometry buffers.
     */
    struct GeometrySlice
    {
        uint first_index;
        uint index_count;
        uint first_vertex;
        uint vertex_count;
    };

    /**
     * @brief A logical submesh with material and bounds.
     */
    struct MeshSurface
    {
        GeometrySlice       slice;
        MaterialAssetHandle material;
        Vector3             min_bounds;
        Vector3             max_bounds;

        // space for meshlet info (placeholder)
        uint first_meshlet = 0;
        uint meshlet_count = 0;
    };

    /**
     * @brief GPU descriptor for a single cluster/meshlet (32 bytes).
     */
    struct MeshletDesc
    {
        Vector3 center;          ///< Bounding sphere center.
        float   radius;          ///< Bounding sphere radius.
        byte    cone_axis[3];    ///< Normal cone axis for backface culling.
        byte    cone_cutoff;     ///< cos(angle / 2) quantized in [-128..127].
        uint    vertex_offset;   ///< Offset into meshlet_vertices array.
        uint    triangle_offset; ///< Offset into meshlet_triangles array.
        ushort  vertex_count;    ///< Number of unique vertices in cluster (<= 64).
        ushort  triangle_count;  ///< Number of triangles in cluster (<= 126).
    };

    static_assert(sizeof(MeshletDesc) == 32, "MeshletDesc must be exactly 32 bytes for GPU cache line alignment");

    /**
     * @brief Traditional indexed geometry topology.
     */
    struct IndexedTopology
    {
        Vector<ubyte>  index_data;                            ///< Raw index buffer data.
        GPUIndexFormat index_format = GPUIndexFormat::UINT32; ///< Format of indices.
    };

    /**
     * @brief Meshlet/cluster topology for task and mesh shader pipelines.
     */
    struct MeshletTopology
    {
        Vector<MeshletDesc> meshlets;          ///< GPU-ready cluster descriptors.
        Vector<uint>        meshlet_vertices;  ///< Global vertex index indirection table.
        Vector<ubyte>       meshlet_triangles; ///< Packed micro-indices (3 bytes per triangle).
    };

    using MeshTopology = Variant<IndexedTopology, MeshletTopology>;

    /**
     * @brief Level of detail.
     */
    struct MeshLOD
    {
        Vector<MeshAttribute> attributes;                      ///< Vertex attribute streams for this LOD.
        Vector<MeshSurface>   surfaces;                        ///< Mesh surfaces for this LOD.
        MeshTopology          topology    = IndexedTopology{}; ///< Pluggable inline topology variant.
        float                 screen_size = 1.0f;              ///< Minimum screen-height fraction for the previous LOD before switching to this LOD.

        const IndexedTopology* get_indexed() const
        {
            return std::get_if<IndexedTopology>(&topology);
        }

        IndexedTopology* get_indexed()
        {
            return std::get_if<IndexedTopology>(&topology);
        }

        const MeshletTopology* get_meshlets() const
        {
            return std::get_if<MeshletTopology>(&topology);
        }

        MeshletTopology* get_meshlets()
        {
            return std::get_if<MeshletTopology>(&topology);
        }
    };

    /**
     * @brief A mesh asset containing geometry description.
     */
    struct MeshAsset
    {
        static constexpr CString name = "MeshAsset";

        static constexpr AssetTypeID type = make_uuid("a9c372f8-0001-4f6e-9821-3810a9c8f001");

        static constexpr uint MESH_ASSET_VERSION = 0;

        static constexpr uint MESH_MAGIC = 0x534D594C; // 'LYMS'
        static constexpr uint CHUNK_BBOX = 0x584F4242; // 'BBOX'
        static constexpr uint CHUNK_ATTR = 0x52545441; // 'ATTR'
        static constexpr uint CHUNK_INDX = 0x58444E49; // 'INDX'
        static constexpr uint CHUNK_LODS = 0x53444F4C; // 'LODS'
        static constexpr uint CHUNK_MSHL = 0x4C48534D; // 'MSHL'
        static constexpr uint CHUNK_LODI = 0x49444F4C; // 'LODI'

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        Vector<MeshLOD> lods; ///< Levels of detail.

        Vector3 min_bounds; ///< Global AABB min.
        Vector3 max_bounds;

        SkeletonAssetHandle skeleton; ///< Optional skeleton for skinned meshes.
    };

    using MeshAssetHandle = AssetHandle<MeshAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_MESHASSET_H
