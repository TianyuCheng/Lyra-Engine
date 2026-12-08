#include <cmath>
#include <algorithm>

#include <Lyra/Scene/AnimationSystem.h>
#include <Lyra/Components/SkinnedMesh.h>

using namespace lyra;

template <typename T>
static T lerp_value(const T& a, const T& b, float t)
{
    return glm::mix(a, b, t);
}

template <>
Quaternion lerp_value<Quaternion>(const Quaternion& a, const Quaternion& b, float t)
{
    return glm::normalize(glm::slerp(a, b, t));
}

template <typename T>
static T normalize_if_quat(const T& v)
{
    return v;
}

template <>
Quaternion normalize_if_quat<Quaternion>(const Quaternion& v)
{
    return glm::normalize(v);
}

template <typename T>
static T sample_track(const AnimationTrack<T>& track, float time, const T& fallback)
{
    if (track.empty()) return fallback;
    const usize count = track.times.size();
    if (count == 1 || time <= track.times.front()) {
        return (track.interpolation == AnimationInterpolation::CUBICSPLINE && track.values.size() >= 3)
                   ? track.values[1]
                   : track.values.front();
    }
    if (time >= track.times.back()) {
        return (track.interpolation == AnimationInterpolation::CUBICSPLINE && track.values.size() >= count * 3)
                   ? track.values[(count - 1) * 3 + 1]
                   : track.values[count - 1];
    }

    auto  it  = std::upper_bound(track.times.begin(), track.times.end(), time);
    usize idx = static_cast<usize>(std::distance(track.times.begin(), it)) - 1;
    usize nxt = idx + 1;

    float t0 = track.times[idx];
    float t1 = track.times[nxt];
    float dt = t1 - t0;
    float u  = (dt > 1e-6f) ? (time - t0) / dt : 0.0f;

    if (track.interpolation == AnimationInterpolation::STEP) {
        return track.values[idx];
    }

    if (track.interpolation == AnimationInterpolation::CUBICSPLINE && track.values.size() >= (nxt + 1) * 3) {
        const T& p0 = track.values[idx * 3 + 1];
        const T& b0 = track.values[idx * 3 + 2];
        const T& a1 = track.values[nxt * 3 + 0];
        const T& p1 = track.values[nxt * 3 + 1];

        float u2 = u * u;
        float u3 = u2 * u;
        float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
        float h10 = u3 - 2.0f * u2 + u;
        float h01 = -2.0f * u3 + 3.0f * u2;
        float h11 = u3 - u2;
        return normalize_if_quat(p0 * h00 + (b0 * dt) * h10 + p1 * h01 + (a1 * dt) * h11);
    }

    return lerp_value(track.values[idx], track.values[nxt], u);
}

static void compute_world_bone_recursive(
    usize                  idx,
    const SkeletonAsset&   skeleton,
    View<Matrix4x4>        local_transforms,
    Vector<Matrix4x4>&     world_transforms,
    Vector<bool>&          visited)
{
    if (visited[idx]) return;
    int parent = skeleton.bones[idx].parent;
    if (parent >= 0 && static_cast<usize>(parent) < skeleton.bones.size()) {
        compute_world_bone_recursive(static_cast<usize>(parent), skeleton, local_transforms, world_transforms, visited);
        world_transforms[idx] = world_transforms[static_cast<usize>(parent)] * local_transforms[idx];
    } else {
        world_transforms[idx] = local_transforms[idx];
    }
    visited[idx] = true;
}

static Matrix4x4 compose_trs(const Vector3& t, const Quaternion& r, const Vector3& s)
{
    Matrix4x4 tm = glm::translate(Matrix4x4(1.0f), t);
    Matrix4x4 rm = glm::mat4_cast(r);
    Matrix4x4 sm = glm::scale(Matrix4x4(1.0f), s);
    return tm * rm * sm;
}

void lyra::evaluate_bind_pose(const SkeletonAsset& skeleton, Span<Matrix4x4> out_skin_matrices)
{
    const usize bone_count = std::min(skeleton.bones.size(), out_skin_matrices.size());
    if (bone_count == 0) return;

    Vector<Matrix4x4> local(bone_count);
    Vector<Matrix4x4> world(bone_count);
    Vector<bool>      visited(bone_count, false);

    for (usize i = 0; i < bone_count; ++i) {
        const auto& b = skeleton.bones[i];
        local[i]      = compose_trs(b.bind_translation, b.bind_rotation, b.bind_scale);
    }

    for (usize i = 0; i < bone_count; ++i) {
        compute_world_bone_recursive(i, skeleton, local, world, visited);
        out_skin_matrices[i] = world[i] * skeleton.bones[i].inverse_bind_matrix;
    }
}

void lyra::evaluate_animation_clip(
    const SkeletonAsset&      skeleton,
    const AnimationClipAsset& clip,
    float                     time,
    Span<Matrix4x4>           out_skin_matrices)
{
    const usize bone_count = std::min(skeleton.bones.size(), out_skin_matrices.size());
    if (bone_count == 0) return;

    Vector<Vector3>    translations(bone_count);
    Vector<Quaternion> rotations(bone_count);
    Vector<Vector3>    scales(bone_count);

    for (usize i = 0; i < bone_count; ++i) {
        translations[i] = skeleton.bones[i].bind_translation;
        rotations[i]    = skeleton.bones[i].bind_rotation;
        scales[i]       = skeleton.bones[i].bind_scale;
    }

    for (const auto& ch : clip.channels) {
        int bone_idx = skeleton.find_bone(ch.target_bone);
        if (bone_idx < 0 || static_cast<usize>(bone_idx) >= bone_count) continue;
        usize b = static_cast<usize>(bone_idx);
        if (!ch.translation.empty()) translations[b] = sample_track(ch.translation, time, translations[b]);
        if (!ch.rotation.empty()) rotations[b] = sample_track(ch.rotation, time, rotations[b]);
        if (!ch.scale.empty()) scales[b] = sample_track(ch.scale, time, scales[b]);
    }

    Vector<Matrix4x4> local(bone_count);
    Vector<Matrix4x4> world(bone_count);
    Vector<bool>      visited(bone_count, false);

    for (usize i = 0; i < bone_count; ++i) {
        local[i] = compose_trs(translations[i], rotations[i], scales[i]);
    }

    for (usize i = 0; i < bone_count; ++i) {
        compute_world_bone_recursive(i, skeleton, local, world, visited);
        out_skin_matrices[i] = world[i] * skeleton.bones[i].inverse_bind_matrix;
    }
}

void lyra::update_skinned_animations(World& world, AssetServer* ams, float delta_time)
{
    if (!ams) return;

    auto view = world.registry.view<SkinnedMesh>();
    for (auto entity : view) {
        auto& skinned = view.get<SkinnedMesh>(entity);

        SkeletonAssetHandle skel_handle = skinned.skeleton;
        if (!skel_handle.valid() && skinned.mesh.valid()) {
            if (auto mesh_asset = ams->get_asset<MeshAsset>(skinned.mesh)) {
                skel_handle = mesh_asset->skeleton;
            }
        }
        if (!skel_handle.valid()) continue;

        auto skeleton = ams->get_asset<SkeletonAsset>(skel_handle);
        if (!skeleton || skeleton->bones.empty()) continue;

        if (!skinned.bone_matrices.empty()) {
            skinned.prev_bone_matrices = skinned.bone_matrices;
            skinned.has_prev_bones     = true;
        }
        skinned.bone_matrices.resize(skeleton->bones.size(), Matrix4x4(1.0f));

        if (auto anim = world.registry.try_get<Animator>(entity)) {
            if (anim->clip.valid()) {
                if (auto clip = ams->get_asset<AnimationClipAsset>(anim->clip)) {
                    if (anim->playing && clip->duration > 0.0f) {
                        anim->time += delta_time * anim->speed;
                        if (anim->loop) {
                            anim->time = std::fmod(anim->time, clip->duration);
                            if (anim->time < 0.0f) anim->time += clip->duration;
                        } else {
                            anim->time = std::clamp(anim->time, 0.0f, clip->duration);
                        }
                    }
                    evaluate_animation_clip(*skeleton, *clip, anim->time, Span<Matrix4x4>(skinned.bone_matrices));
                    continue;
                }
            }
        }

        evaluate_bind_pose(*skeleton, Span<Matrix4x4>(skinned.bone_matrices));
    }
}
