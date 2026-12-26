#include "SoftRaytracing.h"
#include <Lyra/Utilities/Sync.h>

using namespace lyra;
using namespace lyra::softgpu;

static RTCDevice s_embree_device = nullptr;
static Mutex     s_embree_mutex;

RTCDevice lyra::softgpu::get_or_create_embree_device()
{
    LockGuard lock(s_embree_mutex);
    if (!s_embree_device) {
#if defined(_WIN32) && defined(_DEBUG)
        // Embree 4.4.1 Debug builds on MSVC can segfault in the AVX-512 intersector.
        s_embree_device = rtcNewDevice("isa=avx2");
#else
        s_embree_device = rtcNewDevice("");
#endif
    }
    return s_embree_device;
}

SoftBlas::SoftBlas(const GPUBlasDescriptor& desc)
    : label(desc.label ? desc.label : "")
{
}

SoftBlas::~SoftBlas()
{
    destroy();
}

void SoftBlas::destroy()
{
    if (scene) {
        rtcReleaseScene(scene);
        scene = nullptr;
    }
    fallback_indices.clear();
    built = false;
}

SoftBlas::SoftBlas(SoftBlas&& other) noexcept
    : scene(other.scene), label(other.label), fallback_indices(std::move(other.fallback_indices)), built(other.built)
{
    other.scene = nullptr;
    other.built = false;
}

SoftBlas& SoftBlas::operator=(SoftBlas&& other) noexcept
{
    if (this != &other) {
        destroy();
        scene            = other.scene;
        label            = other.label;
        fallback_indices = std::move(other.fallback_indices);
        built            = other.built;
        other.scene      = nullptr;
        other.built      = false;
    }
    return *this;
}

void SoftBlas::build(const GPUBlasBuildEntry& entry, const SoftResourceManager<SoftBuffer>& buffer_pool)
{
    RTCDevice device = get_or_create_embree_device();
    if (scene) {
        rtcReleaseScene(scene);
        scene = nullptr;
    }

    scene = rtcNewScene(device);
    fallback_indices.clear();

    for (const auto& tri_geom : entry.geometries.triangles) {
        if (!tri_geom.vertex_buffer.valid()) continue;

        const auto&  vbuf    = fetch_resource(buffer_pool, tri_geom.vertex_buffer);
        const ubyte* vdata   = vbuf.data.data();
        usize        vstride = tri_geom.vertex_stride;
        const ubyte* vptr    = vdata + tri_geom.first_vertex * vstride;

        RTCGeometry geom = rtcNewGeometry(device, RTC_GEOMETRY_TYPE_TRIANGLE);

        if (tri_geom.index_buffer.valid() && tri_geom.size.index_count > 0) {
            const auto&  ibuf           = fetch_resource(buffer_pool, tri_geom.index_buffer);
            const ubyte* idata          = ibuf.data.data();
            bool         is_16          = (tri_geom.size.index_format == GPUIndexFormat::UINT16);
            uint         triangle_count = tri_geom.size.index_count / 3;
            usize        idx_stride     = is_16 ? sizeof(ushort) * 3 : sizeof(uint) * 3;
            const ubyte* iptr           = idata + tri_geom.first_index * (is_16 ? 2 : 4);

            rtcSetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_VERTEX, 0,
                RTC_FORMAT_FLOAT3, vptr, 0, vstride, tri_geom.size.vertex_count);
            rtcSetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_INDEX, 0,
                is_16 ? RTC_FORMAT_USHORT3 : RTC_FORMAT_UINT3, iptr, 0, idx_stride, triangle_count);
        } else {
            uint triangle_count = tri_geom.size.vertex_count / 3;
            fallback_indices.resize(tri_geom.size.vertex_count);
            for (uint i = 0; i < tri_geom.size.vertex_count; ++i) {
                fallback_indices[i] = i;
            }

            rtcSetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_VERTEX, 0,
                RTC_FORMAT_FLOAT3, vptr, 0, vstride, tri_geom.size.vertex_count);
            rtcSetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_INDEX, 0,
                RTC_FORMAT_UINT3, fallback_indices.data(), 0, sizeof(uint) * 3, triangle_count);
        }

        rtcCommitGeometry(geom);
        rtcAttachGeometry(scene, geom);
        rtcReleaseGeometry(geom);
    }

    rtcCommitScene(scene);
    built = true;
}

bool SoftBlas::intersect(const Vector3& origin, const Vector3& dir, float t_min, float t_max,
    float& hit_t, float& hit_u, float& hit_v, uint& hit_geom, uint& hit_prim) const
{
    if (!scene || !built) return false;

    RTCIntersectArguments args;
    rtcInitIntersectArguments(&args);
    args.flags = RTC_RAY_QUERY_FLAG_INCOHERENT;

    alignas(16) RTCRayHit rayhit{};
    rayhit.ray.org_x  = origin.x;
    rayhit.ray.org_y  = origin.y;
    rayhit.ray.org_z  = origin.z;
    rayhit.ray.dir_x  = dir.x;
    rayhit.ray.dir_y  = dir.y;
    rayhit.ray.dir_z  = dir.z;
    rayhit.ray.tnear  = t_min;
    rayhit.ray.tfar   = t_max;
    rayhit.ray.mask   = 0xFF;
    rayhit.ray.time   = 0.0f;
    rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rayhit.hit.primID = RTC_INVALID_GEOMETRY_ID;
    for (unsigned int l = 0; l < RTC_MAX_INSTANCE_LEVEL_COUNT; ++l) {
        rayhit.hit.instID[l] = RTC_INVALID_GEOMETRY_ID;
    }

    rtcIntersect1(scene, &rayhit, &args);

    if (rayhit.hit.geomID != RTC_INVALID_GEOMETRY_ID) {
        hit_t    = rayhit.ray.tfar;
        hit_u    = rayhit.hit.u;
        hit_v    = rayhit.hit.v;
        hit_geom = rayhit.hit.geomID;
        hit_prim = rayhit.hit.primID;
        return true;
    }
    return false;
}

SoftTlas::SoftTlas(const GPUTlasDescriptor& desc)
    : max_instances(desc.max_instances), label(desc.label ? desc.label : "")
{
}

SoftTlas::~SoftTlas()
{
    destroy();
}

void SoftTlas::destroy()
{
    if (scene) {
        rtcReleaseScene(scene);
        scene = nullptr;
    }
    instances.clear();
    built = false;
}

SoftTlas::SoftTlas(SoftTlas&& other) noexcept
    : scene(other.scene), instances(std::move(other.instances)), max_instances(other.max_instances), label(other.label), built(other.built)
{
    other.scene = nullptr;
    other.built = false;
}

SoftTlas& SoftTlas::operator=(SoftTlas&& other) noexcept
{
    if (this != &other) {
        destroy();
        scene         = other.scene;
        instances     = std::move(other.instances);
        max_instances = other.max_instances;
        label         = other.label;
        built         = other.built;
        other.scene   = nullptr;
        other.built   = false;
    }
    return *this;
}

void SoftTlas::build(const GPUTlasBuildEntry& entry, const SoftResourceManager<SoftBlas>& blas_pool)
{
    RTCDevice device = get_or_create_embree_device();
    if (scene) {
        rtcReleaseScene(scene);
        scene = nullptr;
    }

    scene = rtcNewScene(device);
    instances.clear();

    for (const auto& desc_inst : entry.instances) {
        if (!desc_inst.blas.valid()) continue;

        auto blas = blas_pool.find(desc_inst.blas.to_slotmap_handle<SoftBlas>());
        if (!blas || !blas->scene) continue;

        RTCGeometry inst_geom = rtcNewGeometry(device, RTC_GEOMETRY_TYPE_INSTANCE);
        rtcSetGeometryInstancedScene(inst_geom, blas->scene);

        float xfm[16] = {
            desc_inst.transform[0][0], desc_inst.transform[1][0], desc_inst.transform[2][0], 0.0f,
            desc_inst.transform[0][1], desc_inst.transform[1][1], desc_inst.transform[2][1], 0.0f,
            desc_inst.transform[0][2], desc_inst.transform[1][2], desc_inst.transform[2][2], 0.0f,
            desc_inst.transform[0][3], desc_inst.transform[1][3], desc_inst.transform[2][3], 1.0f};
        rtcSetGeometryTransform(inst_geom, 0, RTC_FORMAT_FLOAT4X4_COLUMN_MAJOR, xfm);
        rtcSetGeometryMask(inst_geom, static_cast<unsigned int>(desc_inst.mask));

        rtcCommitGeometry(inst_geom);
        rtcAttachGeometry(scene, inst_geom);
        rtcReleaseGeometry(inst_geom);

        SoftTlasInstance ti{};
        ti.transform = Matrix4x4(
            xfm[0], xfm[1], xfm[2], xfm[3],
            xfm[4], xfm[5], xfm[6], xfm[7],
            xfm[8], xfm[9], xfm[10], xfm[11],
            xfm[12], xfm[13], xfm[14], xfm[15]);
        ti.is_identity = (ti.transform == Matrix4x4(1.0f));
        if (ti.is_identity) {
            ti.det_sign      = 1.0f;
            ti.inv_transform = Matrix4x4(1.0f);
        } else {
            float det        = glm::determinant(glm::mat3(ti.transform));
            ti.det_sign      = (det < 0.0f) ? -1.0f : 1.0f;
            ti.inv_transform = (std::abs(det) > 1e-12f) ? glm::inverse(ti.transform) : Matrix4x4(1.0f);
        }
        ti.custom_index = desc_inst.custom_data;
        ti.mask         = desc_inst.mask;
        ti.blas         = desc_inst.blas;
        instances.push_back(ti);
    }

    rtcCommitScene(scene);
    built = true;
}

bool SoftTlas::intersect(const Vector3& origin, const Vector3& dir, float t_min, float t_max, ubyte ray_mask,
    const SoftResourceManager<SoftBlas>& /*blas_pool*/,
    float& hit_t, float& hit_u, float& hit_v, uint& hit_instance, uint& hit_geom, uint& hit_prim) const
{
    if (!scene || !built) return false;

    RTCIntersectArguments args;
    rtcInitIntersectArguments(&args);
    args.flags = RTC_RAY_QUERY_FLAG_INCOHERENT;

    alignas(16) RTCRayHit rayhit{};
    rayhit.ray.org_x  = origin.x;
    rayhit.ray.org_y  = origin.y;
    rayhit.ray.org_z  = origin.z;
    rayhit.ray.dir_x  = dir.x;
    rayhit.ray.dir_y  = dir.y;
    rayhit.ray.dir_z  = dir.z;
    rayhit.ray.tnear  = t_min;
    rayhit.ray.tfar   = t_max;
    rayhit.ray.mask   = ray_mask;
    rayhit.ray.time   = 0.0f;
    rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rayhit.hit.primID = RTC_INVALID_GEOMETRY_ID;
    for (unsigned int l = 0; l < RTC_MAX_INSTANCE_LEVEL_COUNT; ++l) {
        rayhit.hit.instID[l] = RTC_INVALID_GEOMETRY_ID;
    }

    rtcIntersect1(scene, &rayhit, &args);

    if (rayhit.hit.geomID != RTC_INVALID_GEOMETRY_ID) {
        hit_t         = rayhit.ray.tfar;
        hit_u         = rayhit.hit.u;
        hit_v         = rayhit.hit.v;
        uint inst_idx = (rayhit.hit.instID[0] != RTC_INVALID_GEOMETRY_ID) ? rayhit.hit.instID[0] : 0;
        hit_instance  = (inst_idx < instances.size()) ? instances[inst_idx].custom_index : inst_idx;
        hit_geom      = rayhit.hit.geomID;
        hit_prim      = rayhit.hit.primID;
        return true;
    }
    return false;
}

bool SoftTlas::intersect_inline(const Vector3& origin, const Vector3& dir, float t_min, float t_max, ubyte ray_mask,
    uint flags, LyraRayQueryResult& out_result) const
{
    out_result            = {};
    out_result.status     = 0u;
    out_result.hit_t      = t_max;
    out_result.front_face = 1u;

    if (!scene || !built) return false;

    // RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH (0x04) fast path for shadow/visibility rays
    constexpr uint kRayFlagAcceptFirstHit = 0x04u;
    if ((flags & kRayFlagAcceptFirstHit) != 0u) {
        RTCOccludedArguments occ_args;
        rtcInitOccludedArguments(&occ_args);
        occ_args.flags = RTC_RAY_QUERY_FLAG_INCOHERENT;

        alignas(16) RTCRay ray{};
        ray.org_x = origin.x;
        ray.org_y = origin.y;
        ray.org_z = origin.z;
        ray.dir_x = dir.x;
        ray.dir_y = dir.y;
        ray.dir_z = dir.z;
        ray.tnear = t_min;
        ray.tfar  = t_max;
        ray.mask  = ray_mask;
        ray.time  = 0.0f;

        rtcOccluded1(scene, &ray, &occ_args);
        if (ray.tfar < 0.0f) {
            out_result.status = 1u;
            out_result.hit_t  = t_min;
            return true;
        }
        return false;
    }

    RTCIntersectArguments args;
    rtcInitIntersectArguments(&args);
    args.flags = RTC_RAY_QUERY_FLAG_INCOHERENT;

    alignas(16) RTCRayHit rayhit{};
    rayhit.ray.org_x  = origin.x;
    rayhit.ray.org_y  = origin.y;
    rayhit.ray.org_z  = origin.z;
    rayhit.ray.dir_x  = dir.x;
    rayhit.ray.dir_y  = dir.y;
    rayhit.ray.dir_z  = dir.z;
    rayhit.ray.tnear  = t_min;
    rayhit.ray.tfar   = t_max;
    rayhit.ray.mask   = ray_mask;
    rayhit.ray.time   = 0.0f;
    rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rayhit.hit.primID = RTC_INVALID_GEOMETRY_ID;
    for (unsigned int l = 0; l < RTC_MAX_INSTANCE_LEVEL_COUNT; ++l) {
        rayhit.hit.instID[l] = RTC_INVALID_GEOMETRY_ID;
    }

    rtcIntersect1(scene, &rayhit, &args);

    if (rayhit.hit.geomID != RTC_INVALID_GEOMETRY_ID) {
        uint inst_idx           = (rayhit.hit.instID[0] != RTC_INVALID_GEOMETRY_ID) ? rayhit.hit.instID[0] : 0u;
        out_result.status       = 1u;
        out_result.hit_t        = rayhit.ray.tfar;
        out_result.bary_u       = rayhit.hit.u;
        out_result.bary_v       = rayhit.hit.v;
        out_result.instance_id  = (inst_idx < instances.size()) ? instances[inst_idx].custom_index : inst_idx;
        out_result.geometry_id  = rayhit.hit.geomID;
        out_result.primitive_id = rayhit.hit.primID;
        Vector3 ng(rayhit.hit.Ng_x, rayhit.hit.Ng_y, rayhit.hit.Ng_z);
        Vector3 local_dir = dir;
        float   det_sign  = 1.0f;
        if (inst_idx < instances.size() && !instances[inst_idx].is_identity) {
            local_dir = Vector3(instances[inst_idx].inv_transform * Vector4(dir, 0.0f));
            det_sign  = instances[inst_idx].det_sign;
        }
        float ng_dot_dir      = glm::dot(ng, local_dir) * det_sign;
        out_result.front_face = (ng_dot_dir < 0.0f) ? 1u : 0u;
        return true;
    }
    return false;
}

void lyra::softgpu::softgpu_trace_ray_inline(
    const void*         tlas_ptr,
    uint                flags,
    uint                ray_mask,
    const float         origin[3],
    const float         direction[3],
    float               t_min,
    float               t_max,
    LyraRayQueryResult* out_result)
{
    if (!out_result) return;
    out_result->status     = 0u;
    out_result->hit_t      = t_max;
    out_result->bary_u     = 0.0f;
    out_result->bary_v     = 0.0f;
    out_result->front_face = 1u;
    if (!tlas_ptr || !origin || !direction) return;

    auto tlas = static_cast<const SoftTlas*>(tlas_ptr);
    tlas->intersect_inline(
        Vector3(origin[0], origin[1], origin[2]),
        Vector3(direction[0], direction[1], direction[2]),
        t_min,
        t_max,
        static_cast<ubyte>(ray_mask & 0xFFu),
        flags,
        *out_result);
}

void SoftRayQuery::trace_ray_inline(const SoftTlas& tlas, uint /*flags*/, ubyte ray_mask,
    const Vector3& orig, const Vector3& dir, float min_t, float max_t,
    const SoftResourceManager<SoftBlas>& blas_pool)
{
    origin    = orig;
    direction = dir;
    t_min     = min_t;
    t_max     = max_t;
    mask      = ray_mask;

    float t, u, v;
    uint  inst_id, geom_id, prim_id;
    if (tlas.intersect(orig, dir, min_t, max_t, ray_mask, blas_pool, t, u, v, inst_id, geom_id, prim_id)) {
        status       = SoftRayQueryStatus::TRIANGLE_HIT;
        hit_t        = t;
        barycentrics = Vector2(u, v);
        instance_id  = inst_id;
        geometry_id  = geom_id;
        primitive_id = prim_id;
    } else {
        status       = SoftRayQueryStatus::NOTHING;
        hit_t        = max_t;
        barycentrics = Vector2(0.0f);
    }
}
