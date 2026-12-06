#pragma once

#ifndef LYRA_ENGINE_GEOMETRY_MESH_PROCESSOR_H
#define LYRA_ENGINE_GEOMETRY_MESH_PROCESSOR_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Assets/Format/MeshAsset.h>

namespace lyra
{
    /**
     * @brief Configuration for automatic mesh LOD simplification.
     */
    struct MeshLODGenerationSettings
    {
        uint  max_lods      = 4;     ///< Maximum total LODs including LOD 0.
        uint  min_triangles = 256;   ///< Minimum LOD 0 triangle count required to generate lower LODs.
        float max_error     = 0.05f; ///< Maximum normalized geometric error allowed during simplification.
        bool  lock_borders  = true;  ///< Lock open mesh / UV seam borders to prevent cracks.
    };

    /**
     * @brief Geometry processing algorithms for mesh assets (MikkTSpace tangents, meshletization, LODs, flattening).
     */
    struct MeshProcessor
    {
        /**
         * @brief Generate simplified discrete LODs (LOD 1..N) from LOD 0 using meshoptimizer.
         * @param asset The mesh asset whose lods[0] will be simplified into additional LODs.
         * @param settings Simplification parameters.
         * @return True if LOD 0 is valid and LOD generation succeeded (including early-out for small meshes).
         */
        static bool generate_lods(MeshAsset& asset, const MeshLODGenerationSettings& settings = {});
        /**
         * @brief Generate tangent vectors with handedness using the MikkTSpace standard.
         *        Requires POSITION, NORMAL, and TEXCOORD0 attribute streams in the LOD.
         *        Appends or replaces the TANGENT attribute stream (GPUVertexFormat::FLOAT32x4).
         * @param lod The target mesh level of detail to process.
         * @return True if tangents were successfully generated, false otherwise.
         */
        static bool generate_mikktspace_tangents(MeshLOD& lod);

        /**
         * @brief Build meshlet clusters and micro-indices using meshoptimizer.
         *        Converts an IndexedTopology into a MeshletTopology on the LOD.
         * @param lod The target mesh level of detail to process.
         * @param max_vertices Maximum vertices per meshlet (default 64, max supported 64).
         * @param max_triangles Maximum triangles per meshlet (default 124, max supported 126).
         * @param cone_weight Weight for normal cone clustering in [0..1] (default 0.5f).
         * @return True if meshlets were successfully built, false otherwise.
         */
        static bool build_meshlets(
            MeshLOD& lod,
            uint     max_vertices  = 64,
            uint     max_triangles = 124,
            float    cone_weight   = 0.5f);

        /**
         * @brief Reconstruct a flat IndexedTopology from a MeshletTopology.
         *        Used for legacy rasterization fallback, SoftGPU execution, or ray tracing BLAS builders.
         * @param meshlet_topo The meshlet topology to flatten.
         * @return Equivalent IndexedTopology containing unpacked triangle indices.
         */
        static auto flatten_meshlets_to_indexed(const MeshletTopology& meshlet_topo) -> IndexedTopology;
    };
} // namespace lyra

#endif // LYRA_ENGINE_GEOMETRY_MESH_PROCESSOR_H
