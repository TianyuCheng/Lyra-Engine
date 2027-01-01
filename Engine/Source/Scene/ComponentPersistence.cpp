
#include <Lyra/Components.hpp>
#include <Lyra/Scene/ComponentPersistence.h>

using namespace lyra;

namespace lyra::generated::components
{
    void register_scene_fields(ComponentPersistenceRegistry& registry);
}

template <typename T>
static ComponentPersistenceAdapter make_persisted_adapter(
    CString name,
    void (*serialize_fn)(const World&, Entity, SceneAsset::Node&),
    void (*deserialize_fn)(World&, Entity, const SceneAsset::Node&))
{
    return ComponentPersistenceAdapter{
        .name               = name,
        .type_hash          = entt::type_id<T>().hash(),
        .disabled_type_hash = entt::type_id<Disabled<T>>().hash(),
        .policy             = PersistencePolicy::PERSISTED,
        .serialize          = serialize_fn,
        .deserialize        = deserialize_fn,
        .is_disabled        = [](const World& w, Entity e) -> bool {
            return w.registry.any_of<Disabled<T>>(e);
        },
        .set_disabled = [](World& w, Entity e, bool disabled) {
            if (disabled) {
                w.registry.emplace_or_replace<Disabled<T>>(e);
            } else {
                w.registry.remove<Disabled<T>>(e);
            }
        },
    };
}

ComponentPersistenceRegistry& ComponentPersistenceRegistry::instance()
{
    static ComponentPersistenceRegistry reg;
    return reg;
}

ComponentPersistenceRegistry::ComponentPersistenceRegistry()
{
    register_builtins();
    generated::components::register_scene_fields(*this);
}

void ComponentPersistenceRegistry::register_adapter(ComponentPersistenceAdapter adapter)
{
    if (!adapter.name || adapter.type_hash == 0) {
        return;
    }

    handled_hashes.insert(adapter.type_hash);
    if (adapter.disabled_type_hash != 0) {
        handled_hashes.insert(adapter.disabled_type_hash);
    }

    String key(adapter.name);
    auto   it = name_to_index.find(key);
    if (it != name_to_index.end()) {
        adapters[it->second] = std::move(adapter);
    } else {
        name_to_index[key] = adapters.size();
        adapters.push_back(std::move(adapter));
    }
}

void ComponentPersistenceRegistry::register_transient(CString name, entt::id_type type_hash)
{
    register_adapter(ComponentPersistenceAdapter{
        .name      = name,
        .type_hash = type_hash,
        .policy    = PersistencePolicy::TRANSIENT,
    });
}

const ComponentPersistenceAdapter* ComponentPersistenceRegistry::find(entt::id_type hash) const
{
    for (const auto& adapter : adapters) {
        if (adapter.type_hash == hash) return &adapter;
    }
    return nullptr;
}

bool ComponentPersistenceRegistry::is_type_handled(entt::id_type type_hash) const
{
    return handled_hashes.contains(type_hash);
}

bool ComponentPersistenceRegistry::is_name_persisted(StringView name) const
{
    auto it = name_to_index.find(String(name));
    return it != name_to_index.end() && adapters[it->second].policy == PersistencePolicy::PERSISTED;
}

void ComponentPersistenceRegistry::serialize_entity(const World& world, Entity entity, SceneAsset::Node& dst) const
{
    for (const auto& adapter : adapters) {
        if (adapter.policy != PersistencePolicy::PERSISTED) {
            continue;
        }
        if (adapter.serialize) {
            adapter.serialize(world, entity, dst);
        }
        if (adapter.is_disabled && adapter.is_disabled(world, entity)) {
            dst.disabled_components.push_back(adapter.name);
        }
    }
}

void ComponentPersistenceRegistry::deserialize_entity(World& world, Entity entity, const SceneAsset::Node& src) const
{
    for (const auto& adapter : adapters) {
        if (adapter.policy == PersistencePolicy::PERSISTED && adapter.deserialize) {
            adapter.deserialize(world, entity, src);
        }
    }

    for (const auto& disabled_name : src.disabled_components) {
        auto it = name_to_index.find(disabled_name);
        if (it != name_to_index.end()) {
            const auto& adapter = adapters[it->second];
            if (adapter.set_disabled) {
                adapter.set_disabled(world, entity, true);
            }
        }
    }
}

Vector<String> ComponentPersistenceRegistry::find_unpersisted_components(const World& world) const
{
    Vector<String> unpersisted;
    for (auto&& [type_id, pool] : world.registry.storage()) {
        if (pool.empty() || handled_hashes.contains(type_id)) {
            continue;
        }
        unpersisted.emplace_back(pool.info().name());
    }
    std::sort(unpersisted.begin(), unpersisted.end());
    return unpersisted;
}

void ComponentPersistenceRegistry::register_builtins()
{
    // Structural / runtime-derived components explicitly handled outside component adapters
    register_transient<NodeName>("NodeName");
    register_transient<Parent>("Parent");
    register_transient<Children>("Children");
    register_adapter(make_persisted_adapter<TransformLocal>(
        "TransformLocal",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto local = w.registry.try_get<TransformLocal>(e)) {
                auto      scale       = glm::scale(Matrix4x4(1.0f), local->scale);
                Matrix4x4 rotation    = glm::mat4_cast(local->rotation);
                auto      translation = glm::translate(Matrix4x4(1.0f), local->position);
                dst.transform         = translation * rotation * scale;
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            (void)w.registry.get_or_emplace<TransformLocal>(e);
            w.registry.patch<TransformLocal>(e, [&](TransformLocal& local) {
                decompose_transform(src.transform, local.position, local.rotation, local.scale);
                local.flags.set(TransformFlag::LOCAL_DIRTY);
            });
        }));
    register_transient<TransformWorld>("TransformWorld");
    register_transient<DontDestroyOnLoad>("DontDestroyOnLoad");

    // Persisted authorable components + their Disabled<T> tags (single authoritative registration)
    register_adapter(make_persisted_adapter<Mesh>(
        "Mesh",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto m = w.registry.try_get<Mesh>(e)) {
                dst.has_mesh             = true;
                dst.mesh                 = m->mesh;
                dst.material             = m->material;
                dst.mesh_preferred_forms = m->preferred_forms.value;
                dst.mesh_cast_shadows    = m->cast_shadows;
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.has_mesh || src.mesh.valid()) {
                w.registry.emplace_or_replace<Mesh>(e,
                    Mesh{
                        .mesh            = src.mesh,
                        .material        = src.material,
                        .preferred_forms = GeometryForms(src.mesh_preferred_forms),
                        .cast_shadows    = src.mesh_cast_shadows,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<Camera>(
        "Camera",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto cam = w.registry.try_get<Camera>(e)) {
                dst.has_camera = true;
                dst.camera     = SceneAsset::CameraData{
                    .type       = static_cast<uint>(cam->type),
                    .fov        = cam->fov,
                    .size       = cam->size,
                    .aspect     = cam->aspect,
                    .near_plane = cam->near_plane,
                    .far_plane  = cam->far_plane,
                    .priority   = cam->priority,
                    .active     = cam->active,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.camera) {
                const auto& cam = *src.camera;
                w.registry.emplace_or_replace<Camera>(e,
                    Camera{
                        .type       = static_cast<ProjectionType>(cam.type),
                        .fov        = cam.fov,
                        .size       = cam.size,
                        .aspect     = cam.aspect,
                        .near_plane = cam.near_plane,
                        .far_plane  = cam.far_plane,
                        .priority   = cam.priority,
                        .active     = cam.active,
                    });
            } else if (src.has_camera || src.name == "Main Camera") {
                w.registry.emplace_or_replace<Camera>(e);
            }
        }));

    register_adapter(make_persisted_adapter<FlyCamera>(
        "FlyCamera",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto fc = w.registry.try_get<FlyCamera>(e)) {
                dst.fly_camera = SceneAsset::FlyCameraData{
                    .move_speed       = fc->move_speed,
                    .boost_multiplier = fc->boost_multiplier,
                    .look_sensitivity = fc->look_sensitivity,
                    .move_damping     = fc->move_damping,
                    .look_damping     = fc->look_damping,
                    .yaw              = fc->yaw,
                    .pitch            = fc->pitch,
                    .target_yaw       = fc->target_yaw,
                    .target_pitch     = fc->target_pitch,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.fly_camera) {
                const auto& fc = *src.fly_camera;
                w.registry.emplace_or_replace<FlyCamera>(e,
                    FlyCamera{
                        .move_speed       = fc.move_speed,
                        .boost_multiplier = fc.boost_multiplier,
                        .look_sensitivity = fc.look_sensitivity,
                        .move_damping     = fc.move_damping,
                        .look_damping     = fc.look_damping,
                        .yaw              = fc.yaw,
                        .pitch            = fc.pitch,
                        .target_yaw       = fc.target_yaw,
                        .target_pitch     = fc.target_pitch,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<CameraExposure>(
        "CameraExposure",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto ce = w.registry.try_get<CameraExposure>(e)) {
                dst.camera_exposure = SceneAsset::CameraExposureData{
                    .exposure_mode         = static_cast<uint>(ce->exposure_mode),
                    .aperture              = ce->aperture,
                    .shutter_speed         = ce->shutter_speed,
                    .iso                   = ce->iso,
                    .manual_ev100          = ce->manual_ev100,
                    .exposure_compensation = ce->exposure_compensation,
                    .min_ev                = ce->min_ev,
                    .max_ev                = ce->max_ev,
                    .speed_up              = ce->speed_up,
                    .speed_down            = ce->speed_down,
                    .low_percent           = ce->low_percent,
                    .high_percent          = ce->high_percent,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.camera_exposure) {
                const auto& ce = *src.camera_exposure;
                w.registry.emplace_or_replace<CameraExposure>(e,
                    CameraExposure{
                        .exposure_mode         = static_cast<ExposureMode>(ce.exposure_mode),
                        .aperture              = ce.aperture,
                        .shutter_speed         = ce.shutter_speed,
                        .iso                   = ce.iso,
                        .manual_ev100          = ce.manual_ev100,
                        .exposure_compensation = ce.exposure_compensation,
                        .min_ev                = ce.min_ev,
                        .max_ev                = ce.max_ev,
                        .speed_up              = ce.speed_up,
                        .speed_down            = ce.speed_down,
                        .low_percent           = ce.low_percent,
                        .high_percent          = ce.high_percent,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<DirectionalLight>(
        "DirectionalLight",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto dl = w.registry.try_get<DirectionalLight>(e)) {
                dst.directional_light = SceneAsset::DirectionalLightData{
                    .direction = dl->direction,
                    .color     = dl->color,
                    .intensity = dl->intensity,
                    .profile   = dl->profile,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.directional_light) {
                const auto& dl = *src.directional_light;
                w.registry.emplace_or_replace<DirectionalLight>(e,
                    DirectionalLight{
                        .direction = dl.direction,
                        .color     = dl.color,
                        .intensity = dl.intensity,
                        .profile   = dl.profile,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<PointLight>(
        "PointLight",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto pl = w.registry.try_get<PointLight>(e)) {
                dst.point_light = SceneAsset::PointLightData{
                    .position  = pl->position,
                    .color     = pl->color,
                    .direction = pl->direction,
                    .falloff   = pl->falloff,
                    .intensity = pl->intensity,
                    .profile   = pl->profile,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.point_light) {
                const auto& pl = *src.point_light;
                w.registry.emplace_or_replace<PointLight>(e,
                    PointLight{
                        .position  = pl.position,
                        .color     = pl.color,
                        .direction = pl.direction,
                        .falloff   = pl.falloff,
                        .intensity = pl.intensity,
                        .profile   = pl.profile,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<SpotLight>(
        "SpotLight",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto sl = w.registry.try_get<SpotLight>(e)) {
                dst.spot_light = SceneAsset::SpotLightData{
                    .position  = sl->position,
                    .color     = sl->color,
                    .direction = sl->direction,
                    .angle     = sl->angle,
                    .falloff   = sl->falloff,
                    .intensity = sl->intensity,
                    .profile   = sl->profile,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.spot_light) {
                const auto& sl = *src.spot_light;
                w.registry.emplace_or_replace<SpotLight>(e,
                    SpotLight{
                        .position  = sl.position,
                        .color     = sl.color,
                        .direction = sl.direction,
                        .angle     = sl.angle,
                        .falloff   = sl.falloff,
                        .intensity = sl.intensity,
                        .profile   = sl.profile,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<SkyLight>(
        "SkyLight",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto sky = w.registry.try_get<SkyLight>(e)) {
                dst.sky_light = SceneAsset::SkyLightData{
                    .intensity = sky->intensity,
                    .color     = sky->color,
                    .sh9       = sky->sh9,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.sky_light) {
                const auto& sky = *src.sky_light;
                w.registry.emplace_or_replace<SkyLight>(e,
                    SkyLight{
                        .intensity = sky.intensity,
                        .color     = sky.color,
                        .sh9       = sky.sh9,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<Sun>(
        "Sun",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto sun = w.registry.try_get<Sun>(e)) {
                dst.sun = SceneAsset::SunData{
                    .angular_radius = sun->angular_radius,
                    .halo_size      = sun->halo_size,
                    .halo_falloff   = sun->halo_falloff,
                    .limb_darkening = sun->limb_darkening,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.sun) {
                const auto& sun = *src.sun;
                w.registry.emplace_or_replace<Sun>(e,
                    Sun{
                        .angular_radius = sun.angular_radius,
                        .halo_size      = sun.halo_size,
                        .halo_falloff   = sun.halo_falloff,
                        .limb_darkening = sun.limb_darkening,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<VolumeMedium>(
        "VolumeMedium",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto vm = w.registry.try_get<VolumeMedium>(e)) {
                dst.volume_medium = SceneAsset::VolumeMediumData{
                    .shape          = static_cast<uint>(vm->shape),
                    .extents        = vm->extents,
                    .albedo         = vm->albedo,
                    .density        = vm->density,
                    .anisotropy     = vm->anisotropy,
                    .emission       = vm->emission,
                    .height_falloff = vm->height_falloff,
                    .base_height    = vm->base_height,
                    .edge_falloff   = vm->edge_falloff,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.volume_medium) {
                const auto& vm = *src.volume_medium;
                w.registry.emplace_or_replace<VolumeMedium>(e,
                    VolumeMedium{
                        .shape          = static_cast<VolumeShape>(vm.shape),
                        .extents        = vm.extents,
                        .albedo         = vm.albedo,
                        .density        = vm.density,
                        .anisotropy     = vm.anisotropy,
                        .emission       = vm.emission,
                        .height_falloff = vm.height_falloff,
                        .base_height    = vm.base_height,
                        .edge_falloff   = vm.edge_falloff,
                    });
            }
        }));

    register_adapter(make_persisted_adapter<Cloudscape>(
        "Cloudscape",
        [](const World& w, Entity e, SceneAsset::Node& dst) {
            if (auto cs = w.registry.try_get<Cloudscape>(e)) {
                dst.cloudscape = SceneAsset::CloudscapeData{
                    .bottom_altitude       = cs->bottom_altitude,
                    .top_altitude          = cs->top_altitude,
                    .coverage              = cs->coverage,
                    .density_scale         = cs->density_scale,
                    .cloud_type            = cs->cloud_type,
                    .shape_scale           = cs->shape_scale,
                    .detail_scale          = cs->detail_scale,
                    .detail_strength       = cs->detail_strength,
                    .curl_strength         = cs->curl_strength,
                    .wind_direction        = cs->wind_direction,
                    .wind_speed            = cs->wind_speed,
                    .height_shear          = cs->height_shear,
                    .multi_scatter_boost   = cs->multi_scatter_boost,
                    .powder_scale          = cs->powder_scale,
                    .phase_g_forward       = cs->phase_g_forward,
                    .phase_g_backward      = cs->phase_g_backward,
                    .phase_blend           = cs->phase_blend,
                    .horizon_fade_distance = cs->horizon_fade_distance,
                    .aerial_perspective    = cs->aerial_perspective,
                    .max_steps             = cs->max_steps,
                };
            }
        },
        [](World& w, Entity e, const SceneAsset::Node& src) {
            if (src.cloudscape) {
                const auto& cs = *src.cloudscape;
                w.registry.emplace_or_replace<Cloudscape>(e,
                    Cloudscape{
                        .bottom_altitude       = cs.bottom_altitude,
                        .top_altitude          = cs.top_altitude,
                        .coverage              = cs.coverage,
                        .density_scale         = cs.density_scale,
                        .cloud_type            = cs.cloud_type,
                        .shape_scale           = cs.shape_scale,
                        .detail_scale          = cs.detail_scale,
                        .detail_strength       = cs.detail_strength,
                        .curl_strength         = cs.curl_strength,
                        .wind_direction        = cs.wind_direction,
                        .wind_speed            = cs.wind_speed,
                        .height_shear          = cs.height_shear,
                        .multi_scatter_boost   = cs.multi_scatter_boost,
                        .powder_scale          = cs.powder_scale,
                        .phase_g_forward       = cs.phase_g_forward,
                        .phase_g_backward      = cs.phase_g_backward,
                        .phase_blend           = cs.phase_blend,
                        .horizon_fade_distance = cs.horizon_fade_distance,
                        .aerial_perspective    = cs.aerial_perspective,
                        .max_steps             = cs.max_steps,
                    });
            }
        }));
}
