#pragma once

#ifndef LYRA_ENGINE_SCENE_GENERATED_PERSISTENCE_H
#define LYRA_ENGINE_SCENE_GENERATED_PERSISTENCE_H

#include <Lyra/Scene/ComponentPersistence.h>

#include <Lyra/Components/Audio.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Physics.h>
#include <Lyra/Components/SDFVolume.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Components/GaussianSplat.h>

namespace lyra::generated::components
{
    // Opt in only types whose public reflection fields are the complete authored
    // state. Legacy scene properties and runtime-only components retain their policies.
    template <typename T>
    constexpr bool use_scene_fields = std::is_same_v<T, OrbitCamera> ||
                                      std::is_same_v<T, SkinnedMesh> || std::is_same_v<T, Animator> ||
                                      std::is_same_v<T, AudioSourceComponent> || std::is_same_v<T, AudioListenerComponent> ||
                                      std::is_same_v<T, RigidBodyComponent> || std::is_same_v<T, ColliderComponent> ||
                                      std::is_same_v<T, CharacterControllerComponent> || std::is_same_v<T, SDFVolume> ||
                                      std::is_same_v<T, GaussianSplatComponent>;

    template <typename T>
    String field_key(CString name)
    {
        if constexpr (requires(T v) { v.guid; }) return String("lyra:asset:") + name;
        return String("lyra:field:") + name;
    }

    template <typename T>
    String encode_field(const T& v)
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<float>::max_digits10);
        if constexpr (requires { v.guid; })
            out << v.guid;
        else if constexpr (std::is_enum_v<T>)
            out << static_cast<int64_t>(v);
        else if constexpr (std::is_same_v<T, GeometryForms>)
            out << +v.value;
        else if constexpr (std::is_arithmetic_v<T>)
            out << +v;
        else {
            static_assert(std::is_same_v<T, Vector3> || std::is_same_v<T, Vector4>);
            for (int i = 0; i < v.length(); ++i)
                out << (i ? " " : "") << v[i];
        }
        return out.str();
    }

    template <typename T>
    bool decode_field(const String& value, T& v)
    {
        std::istringstream in(value);
        in.imbue(std::locale::classic());
        if constexpr (requires { v.guid; })
            in >> v.guid;
        else if constexpr (std::is_enum_v<T>) {
            int64_t n{};
            in >> n;
            if (!std::in_range<std::underlying_type_t<T>>(n)) return false;
            v = static_cast<T>(n);
        } else if constexpr (std::is_same_v<T, GeometryForms>) {
            uint n{};
            in >> n;
            v = GeometryForms(n);
        } else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool> && sizeof(T) == 1) {
            int64_t n{};
            in >> n;
            if (!std::in_range<T>(n)) return false;
            v = static_cast<T>(n);
        } else if constexpr (std::is_arithmetic_v<T>)
            in >> v;
        else {
            for (int i = 0; i < v.length(); ++i)
                in >> v[i];
        }
        return !in.fail() && in.peek() == std::char_traits<char>::eof();
    }

    template <typename T, typename Fields, typename Name>
    void register_fields(ComponentPersistenceRegistry& registry, Fields, Name)
    {
        if constexpr (use_scene_fields<T>) {
            registry.register_adapter(ComponentPersistenceAdapter{
                .name               = Name{}(),
                .type_hash          = entt::type_id<T>().hash(),
                .disabled_type_hash = entt::type_id<Disabled<T>>().hash(),
                .serialize          = [](const World& w, Entity e, SceneAsset::Node& node) {
                    if (auto component = w.registry.try_get<T>(e)) {
                        Fields{}(*component, [&]<typename V>(CString name, const V& value) {
                            node.component_fields.emplace(field_key<V>(name), encode_field(value));
                        });
                    }
                },
                .deserialize = [](World& w, Entity e, const SceneAsset::Node& node) {
                    if (node.component_fields.empty()) return;
                    T    component{};
                    bool found = false;
                    bool valid = true;
                    Fields{}(component, [&]<typename V>(CString name, V& value) {
                        auto key = field_key<V>(name);
                        if (auto it = node.component_fields.find(key); it != node.component_fields.end()) {
                            found = true;
                            valid &= decode_field(it->second, value);
                        }
                    });
                    if (found && valid) w.registry.emplace_or_replace<T>(e, std::move(component));
                },
                .is_disabled = [](const World& w, Entity e) {
                    return w.registry.any_of<Disabled<T>>(e);
                },
                .set_disabled = [](World& w, Entity e, bool disabled) {
                    if (disabled && w.registry.any_of<T>(e))
                        w.registry.emplace_or_replace<Disabled<T>>(e);
                    else
                        w.registry.remove<Disabled<T>>(e);
                },
            });
        }
    }
} // namespace lyra::generated::components

#endif // LYRA_ENGINE_SCENE_GENERATED_PERSISTENCE_H
