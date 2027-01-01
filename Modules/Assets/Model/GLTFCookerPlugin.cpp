
#define TINYGLTF_IMPLEMENTATION

#include <tiny_gltf.h>
#include <Lyra/Assets.hpp>
#include <Lyra/Geometry.hpp>
#include <Lyra/Utilities.hpp>

#include "ModelUtils.h"

using namespace lyra;
using namespace lyra::model;

static void configure_gltf(const AssetConfigContext&)
{
}

static MaterialAsset extract_gltf_material(const tinygltf::Material& g_mat)
{
    MaterialAsset mat;
    if (g_mat.pbrMetallicRoughness.baseColorFactor.size() == 4) {
        mat.base_color_factor = Vector4(
            static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[0]),
            static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[1]),
            static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[2]),
            static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[3]));
    }
    mat.metallic_factor  = static_cast<float>(g_mat.pbrMetallicRoughness.metallicFactor);
    mat.roughness_factor = static_cast<float>(g_mat.pbrMetallicRoughness.roughnessFactor);

    if (g_mat.emissiveFactor.size() == 3) {
        mat.emissive_factor = Vector3(
            static_cast<float>(g_mat.emissiveFactor[0]),
            static_cast<float>(g_mat.emissiveFactor[1]),
            static_cast<float>(g_mat.emissiveFactor[2]));
    }

    if (g_mat.alphaMode == "BLEND") {
        mat.blend_mode  = MaterialBlendMode::BLEND;
        mat.depth_write = false;
    } else if (g_mat.alphaMode == "MASK") {
        mat.blend_mode   = MaterialBlendMode::MASK;
        mat.alpha_cutoff = static_cast<float>(g_mat.alphaCutoff);
    }

    if (g_mat.doubleSided) {
        mat.cull_mode = GPUCullMode::NONE;
    }
    return mat;
}

static TreeMap<int, AssetID> cook_materials(
    const tinygltf::Model& gltf_model,
    AssetID                model_id,
    AssetDependencyScope&  deps,
    const Path&            materials_dir)
{
    TreeMap<int, AssetID> material_map;
    for (usize i = 0; i < gltf_model.materials.size(); ++i) {
        const auto&   g_mat    = gltf_model.materials[i];
        MaterialAsset mat      = extract_gltf_material(g_mat);
        String        mat_name = "material/" + (g_mat.name.empty() ? std::to_string(i) : g_mat.name);
        AssetID       mat_id   = deps.resolve(model_id, mat_name, MaterialAsset::type);
        deps.set_path(mat_id, "materials/" + std::to_string(mat_id) + ".material");
        Path mat_path = materials_dir / (std::to_string(mat_id) + ".material");
        MaterialAsset::saver().save(&mat, mat_path.c_str());
        material_map[static_cast<int>(i)] = mat_id;
    }
    return material_map;
}

static PreviewScene build_preview_scene(const tinygltf::Model& gltf_model)
{
    PreviewScene preview_scene;
    for (const auto& img : gltf_model.images) {
        PreviewTexture ptex;
        ptex.width    = static_cast<uint>(img.width);
        ptex.height   = static_cast<uint>(img.height);
        ptex.channels = static_cast<uint>(img.component);
        ptex.pixels   = img.image;
        preview_scene.textures.push_back(std::move(ptex));
    }

    for (const auto& g_mat : gltf_model.materials) {
        PreviewMaterial pmat;
        if (g_mat.pbrMetallicRoughness.baseColorFactor.size() == 4) {
            pmat.base_color_factor = Vector4(
                static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[0]),
                static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[1]),
                static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[2]),
                static_cast<float>(g_mat.pbrMetallicRoughness.baseColorFactor[3]));
        }
        pmat.roughness = static_cast<float>(g_mat.pbrMetallicRoughness.roughnessFactor);
        pmat.metallic  = static_cast<float>(g_mat.pbrMetallicRoughness.metallicFactor);
        int tex_idx    = g_mat.pbrMetallicRoughness.baseColorTexture.index;
        if (tex_idx >= 0 && static_cast<usize>(tex_idx) < gltf_model.textures.size()) {
            int img_idx = gltf_model.textures[tex_idx].source;
            if (img_idx >= 0 && static_cast<usize>(img_idx) < gltf_model.images.size()) {
                pmat.albedo_texture_id = img_idx;
            }
        }
        preview_scene.materials.push_back(pmat);
    }
    return preview_scene;
}

static Matrix4x4 extract_node_transform(const tinygltf::Node& g_node)
{
    if (g_node.matrix.size() == 16) {
        Matrix4x4 local(1.0f);
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                local[c][r] = static_cast<float>(g_node.matrix[c * 4 + r]);
            }
        }
        return local;
    }

    Matrix4x4 T(1.0f);
    if (g_node.translation.size() == 3) {
        T = glm::translate(Matrix4x4(1.0f), Vector3(static_cast<float>(g_node.translation[0]), static_cast<float>(g_node.translation[1]), static_cast<float>(g_node.translation[2])));
    }
    Matrix4x4 R(1.0f);
    if (g_node.rotation.size() == 4) {
        Quaternion q(static_cast<float>(g_node.rotation[3]), static_cast<float>(g_node.rotation[0]), static_cast<float>(g_node.rotation[1]), static_cast<float>(g_node.rotation[2]));
        R = Matrix4x4(glm::mat4_cast(q));
    }
    Matrix4x4 S(1.0f);
    if (g_node.scale.size() == 3) {
        S = glm::scale(Matrix4x4(1.0f), Vector3(static_cast<float>(g_node.scale[0]), static_cast<float>(g_node.scale[1]), static_cast<float>(g_node.scale[2])));
    }
    return T * R * S;
}

static void compute_transforms(
    const tinygltf::Model& gltf_model,
    Vector<Matrix4x4>&     out_local,
    Vector<Matrix4x4>&     out_world)
{
    out_local.resize(gltf_model.nodes.size(), Matrix4x4(1.0f));
    out_world.resize(gltf_model.nodes.size(), Matrix4x4(1.0f));

    for (usize i = 0; i < gltf_model.nodes.size(); ++i) {
        out_local[i] = extract_node_transform(gltf_model.nodes[i]);
    }

    auto traverse = [&](auto& self, int node_idx, const Matrix4x4& parent_world) -> void {
        if (node_idx < 0 || static_cast<usize>(node_idx) >= gltf_model.nodes.size()) return;
        Matrix4x4 world     = parent_world * out_local[node_idx];
        out_world[node_idx] = world;
        for (int child_idx : gltf_model.nodes[node_idx].children) {
            self(self, child_idx, world);
        }
    };

    int active_scene = gltf_model.defaultScene >= 0 ? gltf_model.defaultScene : 0;
    if (active_scene >= 0 && static_cast<usize>(active_scene) < gltf_model.scenes.size()) {
        for (int root_idx : gltf_model.scenes[active_scene].nodes) {
            traverse(traverse, root_idx, Matrix4x4(1.0f));
        }
    } else {
        for (usize i = 0; i < gltf_model.nodes.size(); ++i) {
            traverse(traverse, static_cast<int>(i), Matrix4x4(1.0f));
        }
    }
}

static void extract_primitive_indices(
    const tinygltf::Model& gltf_model,
    int                    accessor_idx,
    MeshLOD&               lod,
    MeshSurface&           surface)
{
    if (accessor_idx < 0 || static_cast<usize>(accessor_idx) >= gltf_model.accessors.size()) return;
    const auto& accessor = gltf_model.accessors[accessor_idx];

    if (accessor.bufferView < 0 || static_cast<usize>(accessor.bufferView) >= gltf_model.bufferViews.size()) return;
    const auto& view = gltf_model.bufferViews[accessor.bufferView];

    if (view.buffer < 0 || static_cast<usize>(view.buffer) >= gltf_model.buffers.size()) return;
    const auto& buffer = gltf_model.buffers[view.buffer];

    auto indexed = lod.get_indexed();
    if (!indexed) {
        lod.topology = IndexedTopology{};
        indexed      = lod.get_indexed();
    }

    if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
        indexed->index_format = GPUIndexFormat::UINT16;
    } else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
        indexed->index_format = GPUIndexFormat::UINT32;
    } else {
        get_logger()->error("unsupported index format");
        return;
    }

    usize idx_size = (indexed->index_format == GPUIndexFormat::UINT16) ? 2 : 4;
    usize stride   = accessor.ByteStride(view);

    surface.slice.first_index = static_cast<uint>(indexed->index_data.size() / idx_size);
    surface.slice.index_count = static_cast<uint>(accessor.count);

    usize req_bytes = view.byteOffset + accessor.byteOffset + (accessor.count > 0 ? (accessor.count - 1) * stride + idx_size : 0);
    if (buffer.data.size() < req_bytes || accessor.count == 0) return;

    indexed->index_data.resize(indexed->index_data.size() + accessor.count * idx_size);
    ubyte*         dst = indexed->index_data.data() + surface.slice.first_index * idx_size;
    const uint8_t* src = buffer.data.data() + view.byteOffset + accessor.byteOffset;

    for (usize k = 0; k < accessor.count; ++k) {
        memcpy(dst + k * idx_size, src + k * stride, idx_size);
    }
}

static bool resolve_vertex_semantic(const String& attr_name, MeshSemantics& out_semantic, GPUVertexFormat& out_format)
{
    if (attr_name == "POSITION") {
        out_semantic = MeshSemantics::POSITION;
        out_format   = GPUVertexFormat::FLOAT32x3;
        return true;
    }
    if (attr_name == "NORMAL") {
        out_semantic = MeshSemantics::NORMAL;
        out_format   = GPUVertexFormat::FLOAT32x3;
        return true;
    }
    if (attr_name == "TEXCOORD_0") {
        out_semantic = MeshSemantics::TEXCOORD0;
        out_format   = GPUVertexFormat::FLOAT32x2;
        return true;
    }
    if (attr_name == "TANGENT") {
        out_semantic = MeshSemantics::TANGENT;
        out_format   = GPUVertexFormat::FLOAT32x4;
        return true;
    }
    if (attr_name == "JOINTS_0") {
        out_semantic = MeshSemantics::JOINTS0;
        out_format   = GPUVertexFormat::UINT16x4;
        return true;
    }
    if (attr_name == "JOINTS_1") {
        out_semantic = MeshSemantics::JOINTS1;
        out_format   = GPUVertexFormat::UINT16x4;
        return true;
    }
    if (attr_name == "WEIGHTS_0") {
        out_semantic = MeshSemantics::WEIGHTS0;
        out_format   = GPUVertexFormat::FLOAT32x4;
        return true;
    }
    if (attr_name == "WEIGHTS_1") {
        out_semantic = MeshSemantics::WEIGHTS1;
        out_format   = GPUVertexFormat::FLOAT32x4;
        return true;
    }
    return false;
}

static void extract_primitive_attribute(
    const tinygltf::Model& gltf_model,
    const String&          attr_name,
    int                    attr_idx,
    MeshLOD&               lod,
    MeshSurface&           surface,
    MeshAsset&             mesh)
{
    if (attr_idx < 0 || static_cast<usize>(attr_idx) >= gltf_model.accessors.size()) return;
    const auto& accessor = gltf_model.accessors[attr_idx];

    if (accessor.bufferView < 0 || static_cast<usize>(accessor.bufferView) >= gltf_model.bufferViews.size()) return;
    const auto& view = gltf_model.bufferViews[accessor.bufferView];

    if (view.buffer < 0 || static_cast<usize>(view.buffer) >= gltf_model.buffers.size()) return;
    const auto& buffer = gltf_model.buffers[view.buffer];

    MeshSemantics   semantic;
    GPUVertexFormat format;
    if (!resolve_vertex_semantic(attr_name, semantic, format)) return;

    if (attr_name == "POSITION") {
        if (accessor.minValues.size() == 3) {
            surface.min_bounds = glm::min(surface.min_bounds, Vector3(accessor.minValues[0], accessor.minValues[1], accessor.minValues[2]));
        }
        if (accessor.maxValues.size() == 3) {
            surface.max_bounds = glm::max(surface.max_bounds, Vector3(accessor.maxValues[0], accessor.maxValues[1], accessor.maxValues[2]));
        }
        mesh.min_bounds = glm::min(mesh.min_bounds, surface.min_bounds);
        mesh.max_bounds = glm::max(mesh.max_bounds, surface.max_bounds);
    }

    MeshAttribute* attr = nullptr;
    for (auto& a : lod.attributes) {
        if (a.semantics == semantic) {
            attr = &a;
            break;
        }
    }
    if (!attr) {
        attr            = &lod.attributes.emplace_back();
        attr->semantics = semantic;
        attr->format    = format;
    }

    usize comp_size = tinygltf::GetComponentSizeInBytes(accessor.componentType);
    usize num_comp  = tinygltf::GetNumComponentsInType(accessor.type);
    usize elem_size = comp_size * num_comp;
    usize stride    = accessor.ByteStride(view);

    surface.slice.first_vertex = static_cast<uint>(attr->element_count);
    surface.slice.vertex_count = static_cast<uint>(accessor.count);

    usize req_bytes = view.byteOffset + accessor.byteOffset + (accessor.count > 0 ? (accessor.count - 1) * stride + elem_size : 0);
    if (buffer.data.size() < req_bytes || accessor.count == 0 || elem_size == 0) return;

    const uint8_t* src = buffer.data.data() + view.byteOffset + accessor.byteOffset;

    if (semantic == MeshSemantics::JOINTS0 || semantic == MeshSemantics::JOINTS1) {
        usize dst_elem_size = sizeof(ushort) * 4;
        attr->element_count += static_cast<uint>(accessor.count);
        attr->data.resize(attr->data.size() + accessor.count * dst_elem_size);
        auto dst = reinterpret_cast<ushort*>(attr->data.data() + surface.slice.first_vertex * dst_elem_size);

        for (usize k = 0; k < accessor.count; ++k) {
            const uint8_t* p = src + k * stride;
            if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
                for (usize j = 0; j < 4; ++j)
                    dst[k * 4 + j] = static_cast<ushort>(p[j]);
            } else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
                memcpy(dst + k * 4, p, dst_elem_size);
            } else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
                auto u32 = reinterpret_cast<const uint*>(p);
                for (usize j = 0; j < 4; ++j)
                    dst[k * 4 + j] = static_cast<ushort>(u32[j]);
            }
        }
        return;
    }

    if (semantic == MeshSemantics::WEIGHTS0 || semantic == MeshSemantics::WEIGHTS1) {
        usize dst_elem_size = sizeof(float) * 4;
        attr->element_count += static_cast<uint>(accessor.count);
        attr->data.resize(attr->data.size() + accessor.count * dst_elem_size);
        auto dst = reinterpret_cast<float*>(attr->data.data() + surface.slice.first_vertex * dst_elem_size);

        for (usize k = 0; k < accessor.count; ++k) {
            const uint8_t* p = src + k * stride;
            if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT) {
                memcpy(dst + k * 4, p, dst_elem_size);
            } else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
                for (usize j = 0; j < 4; ++j)
                    dst[k * 4 + j] = static_cast<float>(p[j]) / 255.0f;
            } else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
                auto u16 = reinterpret_cast<const ushort*>(p);
                for (usize j = 0; j < 4; ++j)
                    dst[k * 4 + j] = static_cast<float>(u16[j]) / 65535.0f;
            }
        }
        return;
    }

    attr->element_count += static_cast<uint>(accessor.count);
    attr->data.resize(attr->data.size() + accessor.count * elem_size);

    uint8_t* dst = attr->data.data() + surface.slice.first_vertex * elem_size;
    for (usize k = 0; k < accessor.count; ++k) {
        memcpy(dst + k * elem_size, src + k * stride, elem_size);
    }
}

static PreviewMesh extract_preview_mesh(
    const tinygltf::Mesh& g_mesh,
    const MeshLOD&        lod,
    const Matrix4x4&      world_transform)
{
    PreviewMesh rmesh;
    rmesh.transform = world_transform;
    if (!g_mesh.primitives.empty() && g_mesh.primitives[0].material >= 0) {
        rmesh.material_id = g_mesh.primitives[0].material;
    }

    for (const auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::POSITION) {
            usize count = attr.element_count;
            if (count * sizeof(Vector3) <= attr.data.size()) {
                rmesh.positions.resize(count);
                memcpy(rmesh.positions.data(), attr.data.data(), count * sizeof(Vector3));
            }
        } else if (attr.semantics == MeshSemantics::NORMAL) {
            usize count = attr.element_count;
            if (count * sizeof(Vector3) <= attr.data.size()) {
                rmesh.normals.resize(count);
                memcpy(rmesh.normals.data(), attr.data.data(), count * sizeof(Vector3));
            }
        } else if (attr.semantics == MeshSemantics::TEXCOORD0) {
            usize count = attr.element_count;
            if (count * sizeof(Vector2) <= attr.data.size()) {
                rmesh.uvs.resize(count);
                memcpy(rmesh.uvs.data(), attr.data.data(), count * sizeof(Vector2));
            }
        }
    }

    if (const auto indexed = lod.get_indexed()) {
        if (indexed->index_format == GPUIndexFormat::UINT16) {
            usize         count   = indexed->index_data.size() / 2;
            const ushort* src_idx = reinterpret_cast<const ushort*>(indexed->index_data.data());
            rmesh.indices.resize(count);
            for (usize k = 0; k < count; ++k) {
                rmesh.indices[k] = src_idx[k];
            }
        } else if (indexed->index_format == GPUIndexFormat::UINT32) {
            usize       count   = indexed->index_data.size() / 4;
            const uint* src_idx = reinterpret_cast<const uint*>(indexed->index_data.data());
            rmesh.indices.assign(src_idx, src_idx + count);
        }
    }

    return rmesh;
}

static TreeMap<int, AssetID> cook_skeletons(
    const tinygltf::Model& gltf_model,
    AssetID                model_id,
    AssetDependencyScope&  deps,
    const Path&            skeletons_dir)
{
    TreeMap<int, AssetID> skeleton_map;
    if (gltf_model.skins.empty()) return skeleton_map;

    // build child->parent map across glTF nodes
    Vector<int> node_parents(gltf_model.nodes.size(), -1);
    for (usize i = 0; i < gltf_model.nodes.size(); ++i) {
        for (int child : gltf_model.nodes[i].children) {
            if (child >= 0 && static_cast<usize>(child) < node_parents.size()) {
                node_parents[child] = static_cast<int>(i);
            }
        }
    }

    for (usize s = 0; s < gltf_model.skins.size(); ++s) {
        const auto&   g_skin = gltf_model.skins[s];
        SkeletonAsset skel;
        skel.bones.resize(g_skin.joints.size());

        HashMap<int, int> node_to_bone;
        for (usize j = 0; j < g_skin.joints.size(); ++j) {
            node_to_bone[g_skin.joints[j]] = static_cast<int>(j);
        }

        // read inverseBindMatrices if present
        Vector<Matrix4x4> ibms(g_skin.joints.size(), Matrix4x4(1.0f));
        if (g_skin.inverseBindMatrices >= 0 && static_cast<usize>(g_skin.inverseBindMatrices) < gltf_model.accessors.size()) {
            const auto& acc = gltf_model.accessors[g_skin.inverseBindMatrices];
            if (acc.bufferView >= 0 && static_cast<usize>(acc.bufferView) < gltf_model.bufferViews.size()) {
                const auto&  view   = gltf_model.bufferViews[acc.bufferView];
                const auto&  buffer = gltf_model.buffers[view.buffer];
                usize        stride = acc.ByteStride(view);
                usize        count  = std::min(acc.count, g_skin.joints.size());
                const ubyte* src    = buffer.data.data() + view.byteOffset + acc.byteOffset;
                for (usize j = 0; j < count; ++j) {
                    memcpy(&ibms[j], src + j * stride, sizeof(Matrix4x4));
                }
            }
        }

        for (usize j = 0; j < g_skin.joints.size(); ++j) {
            int   node_idx           = g_skin.joints[j];
            auto& bone               = skel.bones[j];
            bone.inverse_bind_matrix = ibms[j];

            if (node_idx >= 0 && static_cast<usize>(node_idx) < gltf_model.nodes.size()) {
                const auto& g_node = gltf_model.nodes[node_idx];
                bone.name          = g_node.name.empty() ? ("bone_" + std::to_string(j)) : g_node.name;

                int  parent_node = node_parents[node_idx];
                auto pit         = node_to_bone.find(parent_node);
                bone.parent      = (pit != node_to_bone.end()) ? pit->second : -1;

                if (g_node.translation.size() == 3) {
                    bone.bind_translation = Vector3(
                        static_cast<float>(g_node.translation[0]),
                        static_cast<float>(g_node.translation[1]),
                        static_cast<float>(g_node.translation[2]));
                }
                if (g_node.rotation.size() == 4) {
                    bone.bind_rotation = Quaternion(
                        static_cast<float>(g_node.rotation[3]),
                        static_cast<float>(g_node.rotation[0]),
                        static_cast<float>(g_node.rotation[1]),
                        static_cast<float>(g_node.rotation[2]));
                }
                if (g_node.scale.size() == 3) {
                    bone.bind_scale = Vector3(
                        static_cast<float>(g_node.scale[0]),
                        static_cast<float>(g_node.scale[1]),
                        static_cast<float>(g_node.scale[2]));
                }
            }
        }

        String  skel_name = "skeleton/" + (g_skin.name.empty() ? std::to_string(s) : g_skin.name);
        AssetID skel_id   = deps.resolve(model_id, skel_name, SkeletonAsset::type);
        deps.set_path(skel_id, "skeletons/" + std::to_string(skel_id) + ".skel");
        Path skel_path = skeletons_dir / (std::to_string(skel_id) + ".skel");
        SkeletonAsset::saver().save(&skel, skel_path.c_str());
        skeleton_map[static_cast<int>(s)] = skel_id;
    }
    return skeleton_map;
}

static AnimationInterpolation parse_gltf_interpolation(const String& mode)
{
    if (mode == "STEP") return AnimationInterpolation::STEP;
    if (mode == "CUBICSPLINE") return AnimationInterpolation::CUBICSPLINE;
    return AnimationInterpolation::LINEAR;
}

static Vector<AnimationClipAssetHandle> cook_animations(
    const tinygltf::Model& gltf_model,
    AssetID                model_id,
    AssetDependencyScope&  deps,
    const Path&            animations_dir)
{
    Vector<AnimationClipAssetHandle> clips;
    for (usize a = 0; a < gltf_model.animations.size(); ++a) {
        const auto&        g_anim = gltf_model.animations[a];
        AnimationClipAsset clip;
        clip.clip_name = g_anim.name.empty() ? ("anim_" + std::to_string(a)) : g_anim.name;

        HashMap<int, usize> node_channel_map;

        for (const auto& g_ch : g_anim.channels) {
            if (g_ch.target_node < 0 || static_cast<usize>(g_ch.target_node) >= gltf_model.nodes.size()) continue;
            if (g_ch.sampler < 0 || static_cast<usize>(g_ch.sampler) >= g_anim.samplers.size()) continue;

            const auto& sampler = g_anim.samplers[g_ch.sampler];
            if (sampler.input < 0 || sampler.output < 0) continue;

            auto [it, inserted] = node_channel_map.emplace(g_ch.target_node, clip.channels.size());
            if (inserted) {
                auto&       ch = clip.channels.emplace_back();
                const auto& gn = gltf_model.nodes[g_ch.target_node];
                ch.target_bone = gn.name.empty() ? ("node_" + std::to_string(g_ch.target_node)) : gn.name;
            }
            auto& ch = clip.channels[it->second];

            // read input timestamps
            const auto&   in_acc    = gltf_model.accessors[sampler.input];
            const auto&   in_view   = gltf_model.bufferViews[in_acc.bufferView];
            const auto&   in_buf    = gltf_model.buffers[in_view.buffer];
            usize         in_stride = in_acc.ByteStride(in_view);
            Vector<float> times(in_acc.count);
            const ubyte*  in_src = in_buf.data.data() + in_view.byteOffset + in_acc.byteOffset;
            for (usize k = 0; k < in_acc.count; ++k) {
                memcpy(&times[k], in_src + k * in_stride, sizeof(float));
                clip.duration = std::max(clip.duration, times[k]);
            }

            // read output values
            const auto&  out_acc    = gltf_model.accessors[sampler.output];
            const auto&  out_view   = gltf_model.bufferViews[out_acc.bufferView];
            const auto&  out_buf    = gltf_model.buffers[out_view.buffer];
            usize        out_stride = out_acc.ByteStride(out_view);
            const ubyte* out_src    = out_buf.data.data() + out_view.byteOffset + out_acc.byteOffset;
            auto         interp     = parse_gltf_interpolation(sampler.interpolation);

            if (g_ch.target_path == "translation") {
                ch.translation.interpolation = interp;
                ch.translation.times         = std::move(times);
                ch.translation.values.resize(out_acc.count);
                for (usize k = 0; k < out_acc.count; ++k) {
                    memcpy(&ch.translation.values[k], out_src + k * out_stride, sizeof(Vector3));
                }
            } else if (g_ch.target_path == "scale") {
                ch.scale.interpolation = interp;
                ch.scale.times         = std::move(times);
                ch.scale.values.resize(out_acc.count);
                for (usize k = 0; k < out_acc.count; ++k) {
                    memcpy(&ch.scale.values[k], out_src + k * out_stride, sizeof(Vector3));
                }
            } else if (g_ch.target_path == "rotation") {
                ch.rotation.interpolation = interp;
                ch.rotation.times         = std::move(times);
                ch.rotation.values.resize(out_acc.count);
                for (usize k = 0; k < out_acc.count; ++k) {
                    float xyzw[4]{0.0f, 0.0f, 0.0f, 1.0f};
                    memcpy(xyzw, out_src + k * out_stride, sizeof(xyzw));
                    ch.rotation.values[k] = Quaternion(xyzw[3], xyzw[0], xyzw[1], xyzw[2]);
                }
            }
        }

        String  anim_name = "animation/" + clip.clip_name;
        AssetID anim_id   = deps.resolve(model_id, anim_name, AnimationClipAsset::type);
        deps.set_path(anim_id, "animations/" + std::to_string(anim_id) + ".anim");
        Path anim_path = animations_dir / (std::to_string(anim_id) + ".anim");
        AnimationClipAsset::saver().save(&clip, anim_path.c_str());
        clips.push_back(AnimationClipAssetHandle(anim_id));
    }
    return clips;
}

static MeshAsset cook_mesh(
    const tinygltf::Model&       gltf_model,
    const tinygltf::Mesh&        g_mesh,
    const TreeMap<int, AssetID>& material_map)
{
    MeshAsset mesh;
    MeshLOD&  lod = mesh.lods.emplace_back();

    mesh.min_bounds = Vector3(std::numeric_limits<float>::max());
    mesh.max_bounds = Vector3(std::numeric_limits<float>::lowest());

    for (const auto& primitive : g_mesh.primitives) {
        MeshSurface surface;
        surface.min_bounds = Vector3(std::numeric_limits<float>::max());
        surface.max_bounds = Vector3(std::numeric_limits<float>::lowest());

        if (primitive.material >= 0) {
            auto it = material_map.find(primitive.material);
            if (it != material_map.end()) {
                surface.material = AssetHandle<MaterialAsset>(it->second);
            }
        }

        extract_primitive_indices(gltf_model, primitive.indices, lod, surface);

        for (const auto& [attr_name, attr_idx] : primitive.attributes) {
            extract_primitive_attribute(gltf_model, attr_name, attr_idx, lod, surface, mesh);
        }

        lod.surfaces.push_back(surface);
    }

    bool has_tangent = false;
    for (const auto& attr : lod.attributes) {
        if (attr.semantics == MeshSemantics::TANGENT) {
            has_tangent = true;
            break;
        }
    }
    if (!has_tangent) {
        MeshProcessor::generate_mikktspace_tangents(lod);
    }

    return mesh;
}

static bool process_gltf(JSON& metadata, OSPath source_path, OSPath caches_root)
{
    try {
        tinygltf::Model    gltf_model;
        tinygltf::TinyGLTF loader;
        String             err;
        String             warn;

        String path_str = Path(source_path).string();
        bool   ret      = (path_str.find(".glb") != String::npos)
                              ? loader.LoadBinaryFromFile(&gltf_model, &err, &warn, path_str.c_str())
                              : loader.LoadASCIIFromFile(&gltf_model, &err, &warn, path_str.c_str());

        if (!warn.empty()) get_logger()->warn("tinygltf: {}", warn);
        if (!err.empty()) get_logger()->error("tinygltf: {}", err);
        if (!ret) return false;

        CacheDirs cache = ensure_cache_dirs(caches_root);

        if (!metadata.contains("guid") || !metadata["guid"].is_number()) {
            return false;
        }

        AssetID              model_id = metadata["guid"].get<AssetID>();
        AssetDependencyScope deps(metadata, source_path, caches_root);

        ModelAsset model;
        if (gltf_model.defaultScene >= 0 && static_cast<usize>(gltf_model.defaultScene) < gltf_model.scenes.size() && !gltf_model.scenes[gltf_model.defaultScene].nodes.empty()) {
            model.root = static_cast<uint>(gltf_model.scenes[gltf_model.defaultScene].nodes[0]);
        } else if (!gltf_model.scenes.empty() && !gltf_model.scenes[0].nodes.empty()) {
            model.root = static_cast<uint>(gltf_model.scenes[0].nodes[0]);
        } else {
            model.root = 0;
        }

        TreeMap<int, AssetID> material_map = cook_materials(gltf_model, model_id, deps, cache.materials);
        TreeMap<int, AssetID> skeleton_map = cook_skeletons(gltf_model, model_id, deps, cache.skeletons);
        model.animations                   = cook_animations(gltf_model, model_id, deps, cache.animations);
        if (!skeleton_map.empty()) {
            model.skeleton = SkeletonAssetHandle(skeleton_map.begin()->second);
        }
        PreviewScene preview_scene = build_preview_scene(gltf_model);

        Vector<Matrix4x4> local_transforms;
        Vector<Matrix4x4> world_transforms;
        compute_transforms(gltf_model, local_transforms, world_transforms);

        HashSet<int> saved_meshes;
        for (usize i = 0; i < gltf_model.nodes.size(); ++i) {
            const auto&      g_node = gltf_model.nodes[i];
            ModelAsset::Node node;
            node.name      = g_node.name;
            node.transform = local_transforms[i];

            if (g_node.mesh >= 0 && static_cast<usize>(g_node.mesh) < gltf_model.meshes.size()) {
                const auto& g_mesh = gltf_model.meshes[g_node.mesh];
                MeshAsset   mesh   = cook_mesh(gltf_model, g_mesh, material_map);
                if (g_node.skin >= 0) {
                    auto sit = skeleton_map.find(g_node.skin);
                    if (sit != skeleton_map.end()) {
                        mesh.skeleton = SkeletonAssetHandle(sit->second);
                    }
                }

                String  mesh_name = "mesh/" + (g_mesh.name.empty() ? std::to_string(g_node.mesh) : g_mesh.name);
                AssetID mesh_id   = deps.resolve(model_id, mesh_name, MeshAsset::type);
                deps.set_path(mesh_id, "meshes/" + std::to_string(mesh_id) + ".mesh");

                if (saved_meshes.insert(g_node.mesh).second) {
                    MeshProcessor::generate_lods(mesh);
                    Path mesh_path = cache.meshes / (std::to_string(mesh_id) + ".mesh");
                    MeshAsset::saver().save(&mesh, mesh_path.c_str());
                }
                node.mesh = AssetHandle<MeshAsset>(mesh_id);

                if (!mesh.lods.empty()) {
                    preview_scene.meshes.push_back(extract_preview_mesh(g_mesh, mesh.lods[0], world_transforms[i]));
                }
            }

            for (int child_idx : g_node.children) {
                if (child_idx >= 0 && static_cast<usize>(child_idx) < gltf_model.nodes.size()) {
                    node.children.push_back(static_cast<uint>(child_idx));
                }
            }

            model.nodes.push_back(std::move(node));
        }

        Path model_cache_path = cache.models / (std::to_string(model_id) + ".model");
        ModelAsset::saver().save(&model, model_cache_path.c_str());

        metadata["path"] = "models/" + std::to_string(model_id) + ".model";
        deps.commit();

        preview_scene.thumbnail_root = caches_root;
        preview_api().generate_thumbnail(preview_scene, metadata);
        return true;
    } catch (const std::exception& e) {
        get_logger()->error("Exception while cooking GLTF file {}: {}", Path(source_path).string(), e.what());
        return false;
    } catch (...) {
        get_logger()->error("Unknown error while cooking GLTF file {}", Path(source_path).string());
        return false;
    }
}

static uint get_gltf_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".gltf";
        extensions[1] = ".glb";
    }
    return 2;
}

namespace lyra::gltf::cooker
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetCookerAPI create()
    {
        auto api                     = AssetCookerAPI{};
        api.configure                = configure_gltf;
        api.process                  = process_gltf;
        api.get_supported_extensions = get_gltf_extensions;
        return api;
    }
} // namespace lyra::gltf::cooker
