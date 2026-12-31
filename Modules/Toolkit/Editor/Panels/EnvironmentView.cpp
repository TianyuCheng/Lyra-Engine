#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/FileSystem.hpp>

#include "HierarchyView.h"
#include "EnvironmentView.h"
#include "AssetBrowserView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"

#define LYRA_ENVIRONMENT_WINDOW_NAME (LYRA_ICON_SUN " Environment")

using namespace lyra;

static String get_entity_display_name(const World& world, Entity entity, CString fallback)
{
    if (auto name = world.registry.try_get<NodeName>(entity)) {
        if (!name->name.empty()) {
            return name->name;
        }
    }
    return fallback;
}

static void select_and_reveal_entity(AppContext& context, Entity entity)
{
    select_entity(context, entity);
    if (auto hierarchy = context.services.try_get<HierarchyView*>()) {
        hierarchy->reveal_entity(entity);
    }
}

static Entity create_environment_entity(AppContext& context, CString name)
{
    Entity entity = create_empty_entity(context, resolve_active_root(context));
    if (entity == entt::null) {
        return entt::null;
    }
    if (auto world = context.services.try_get<World*>()) {
        world->set_name(SceneNode(entity), name);
    }
    return entity;
}

// -----------------------------------------------------------------------------
// EnvironmentView
// -----------------------------------------------------------------------------

EnvironmentView::EnvironmentView(const Path& project_root)
    : project_root(project_root)
{
}

void EnvironmentView::bind(Application& app)
{
    app.get_services().add<EnvironmentView*>(this);
    app.bind<AppEvent::UPDATE, &EnvironmentView::update>(*this);
}

Path EnvironmentView::resolve_settings_path(AppContext& context) const
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (scene_mgr && !scene_mgr->get_active_path().empty()) {
        Path    active = scene_mgr->get_active_path();
        VFSPath parsed = VFSPath::parse(active.generic_string());
        Path    physical;

        if (parsed.is_valid() && parsed.scheme == vfs::SchemeApp) {
            Path app_root;
            if (auto browser = context.services.try_get<AssetBrowserView*>()) {
                app_root = browser->get_app_root();
            } else if (!project_root.empty()) {
                app_root = project_root / "Assets";
            }
            if (!app_root.empty()) {
                physical = app_root / parsed.path;
            }
        } else if (active.is_absolute()) {
            physical = active;
        }

        if (!physical.empty()) {
            Path sidecar = physical;
            sidecar.replace_extension(".render.toml");
            return sidecar;
        }
    }

    if (!project_root.empty()) {
        return project_root / "Renderer.toml";
    }
    return Path("Renderer.toml");
}

bool EnvironmentView::save_settings(AppContext& context, const Path& override_path)
{
    auto rm = context.services.try_get<RendererManager*>();
    if (!rm || !rm->has_active_renderer()) {
        last_status = "No active renderer to save";
        return false;
    }

    Path target = override_path.empty() ? resolve_settings_path(context) : override_path;
    if (target.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
    }

    auto res = rm->save_config_file(target);
    if (!res) {
        last_status = "Save failed: " + res.error();
        return false;
    }

    last_saved_path = target;
    last_status     = "Saved " + target.filename().string();
    return true;
}

bool EnvironmentView::load_settings(AppContext& context, const Path& override_path)
{
    auto rm = context.services.try_get<RendererManager*>();
    if (!rm || !rm->has_active_renderer()) {
        last_status = "No active renderer to configure";
        return false;
    }

    Path target = override_path.empty() ? resolve_settings_path(context) : override_path;
    auto res    = rm->load_config_file(target);
    if (!res) {
        last_status = "Load failed: " + res.error();
        return false;
    }

    last_saved_path = target;
    last_status     = "Loaded " + target.filename().string();
    return true;
}

bool EnvironmentView::switch_renderer_backend(AppContext& context, RendererBackend backend)
{
    auto rm = context.services.try_get<RendererManager*>();
    if (!rm) {
        last_status = "RendererManager unavailable";
        return false;
    }

    if (rm->get_active_backend().has_value() && *rm->get_active_backend() == backend) {
        return true;
    }

    auto res = rm->switch_renderer(context, backend);
    if (!res) {
        last_status = "Switch failed: " + res.error();
        return false;
    }

    last_status = "Switched renderer to " + String(enum_to_string(backend));
    return true;
}

void EnvironmentView::draw_scene_lighting_section(AppContext& context)
{
    auto world     = context.services.try_get<World*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return;
    }

    ui::section("Scene Sky & Lighting", LYRA_ICON_SUN, [&]() {
        // active sun / directional light
        Entity primary_sun = entt::null;
        for (Entity e : world->registry.view<Sun>()) {
            primary_sun = e;
            break;
        }
        if (primary_sun == entt::null) {
            for (Entity e : world->registry.view<DirectionalLight>()) {
                primary_sun = e;
                break;
            }
        }

        if (primary_sun != entt::null) {
            String label = get_entity_display_name(*world, primary_sun, "Sun");
            ui::row([&]() {
                ui::label(LYRA_ICON_SUN);
                ui::label(label.c_str());
                ui::spacer();
                ui::button("Select", [&]() {
                    select_and_reveal_entity(context, primary_sun);
                },
                    ui::ButtonRole::Ghost);
            });

            if (auto dir_light = world->registry.try_get<DirectionalLight>(primary_sun)) {
                DirectionalLight before  = *dir_light;
                bool             changed = false;
                ui::properties([&]() {
                    ui::color("Sun Color", dir_light->color, [&]() {
                        changed = true;
                    });
                    ui::ScalarConfig lux_cfg{100.0f, 0.0f, 150000.0f, 110000.0f};
                    ui::number("Illuminance (lx)", dir_light->intensity, [&]() {
                        changed = true;
                    },
                        lux_cfg);
                    ui::VectorConfig dir_cfg{0.01f, -1.0f, 1.0f, 0.0f};
                    ui::vec3("Direction", dir_light->direction, [&]() {
                        changed = true;
                    },
                        dir_cfg);
                });
                if (changed) {
                    if (truth) {
                        truth->begin_modify_component(*world, primary_sun, "DirectionalLight", make_ref<DirectionalLight>(before), "Edit Sun Light");
                        truth->end_modify(*world, primary_sun);
                    } else if (scene_mgr) {
                        scene_mgr->set_dirty(true);
                    }
                }
            }
        } else {
            ui::row([&]() {
                ui::label("No Sun / Directional Light in scene", ui::StatusRole::Muted);
                ui::spacer();
                ui::button(LYRA_ICON_SUN " Create Sun", [&]() {
                    (void)create_sun_entity(context, resolve_active_root(context));
                },
                    ui::ButtonRole::Primary);
            });
        }

        ui::separator();

        // sky light (IBL / SH9 ambient)
        Entity primary_sky = entt::null;
        for (Entity e : world->registry.view<SkyLight>()) {
            primary_sky = e;
            break;
        }
        if (primary_sky != entt::null) {
            String sky_label = get_entity_display_name(*world, primary_sky, "Sky Light");
            ui::row([&]() {
                ui::label(LYRA_ICON_LIGHT);
                ui::label(sky_label.c_str());
                ui::spacer();
                ui::button("Select##sky", [&]() {
                    select_and_reveal_entity(context, primary_sky);
                },
                    ui::ButtonRole::Ghost);
            });
            auto&    sky     = world->registry.get<SkyLight>(primary_sky);
            SkyLight before  = sky;
            bool     changed = false;
            ui::properties([&]() {
                ui::color("Sky Color", sky.color, [&]() {
                    changed = true;
                });
                ui::ScalarConfig sky_cfg{0.05f, 0.0f, 100.0f, 1.0f};
                ui::number("Sky Intensity", sky.intensity, [&]() {
                    changed = true;
                },
                    sky_cfg);
            });
            if (changed) {
                if (truth) {
                    truth->begin_modify_component(*world, primary_sky, "SkyLight", make_ref<SkyLight>(before), "Edit Sky Light");
                    truth->end_modify(*world, primary_sky);
                } else if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        } else {
            ui::row([&]() {
                ui::label("No Sky Light in scene", ui::StatusRole::Muted);
                ui::spacer();
                ui::button("Add Sky Light", [&]() {
                    Entity e = create_environment_entity(context, "Sky Light");
                    if (e != entt::null) {
                        if (truth) truth->begin_modify(*world, e, "Add Sky Light");
                        world->add_component<SkyLight>(SceneNode(e), SkyLight{});
                        if (truth) {
                            truth->end_modify(*world, e);
                        } else if (scene_mgr) {
                            scene_mgr->set_dirty(true);
                        }
                    }
                },
                    ui::ButtonRole::Ghost);
            });
        }

        // quick environment volume & cloudscape links
        Entity primary_fog = entt::null;
        for (Entity e : world->registry.view<VolumeMedium>()) {
            primary_fog = e;
            break;
        }
        Entity primary_cloud = entt::null;
        for (Entity e : world->registry.view<Cloudscape>()) {
            primary_cloud = e;
            break;
        }

        ui::row([&]() {
            if (primary_fog != entt::null) {
                ui::button("Select Fog Volume", [&]() {
                    select_and_reveal_entity(context, primary_fog);
                },
                    ui::ButtonRole::Ghost);
            } else {
                ui::button("Add Volumetric Fog", [&]() {
                    Entity e = create_environment_entity(context, "Volumetric Fog");
                    if (e != entt::null) {
                        if (truth) truth->begin_modify(*world, e, "Add Volumetric Fog");
                        world->add_component<VolumeMedium>(SceneNode(e), VolumeMedium{});
                        if (truth) {
                            truth->end_modify(*world, e);
                        } else if (scene_mgr) {
                            scene_mgr->set_dirty(true);
                        }
                    }
                },
                    ui::ButtonRole::Ghost);
            }

            if (primary_cloud != entt::null) {
                ui::button("Select Cloudscape", [&]() {
                    select_and_reveal_entity(context, primary_cloud);
                },
                    ui::ButtonRole::Ghost);
            } else {
                ui::button("Add Cloudscape", [&]() {
                    Entity e = create_environment_entity(context, "Cloudscape");
                    if (e != entt::null) {
                        if (truth) truth->begin_modify(*world, e, "Add Cloudscape");
                        world->add_component<Cloudscape>(SceneNode(e), Cloudscape{});
                        if (truth) {
                            truth->end_modify(*world, e);
                        } else if (scene_mgr) {
                            scene_mgr->set_dirty(true);
                        }
                    }
                },
                    ui::ButtonRole::Ghost);
            }
        });
    });
}

void EnvironmentView::update(AppContext& context)
{
    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_environment : nullptr;
    if (p_open && !*p_open) {
        return;
    }

    ui::workspace::dock_default(LYRA_ENVIRONMENT_WINDOW_NAME, ui::Area::Right);

    ui::panel(LYRA_ENVIRONMENT_WINDOW_NAME, p_open, [&]() {
        auto rm = context.services.try_get<RendererManager*>();

        ui::section("Renderer & Settings", LYRA_ICON_SETTINGS, [&]() {
            if (rm) {
                ui::properties([&]() {
                    RendererBackend current_backend = rm->get_active_backend().value_or(RendererBackend::FORWARD);
                    RendererBackend backend         = current_backend;
                    ui::enumeration<RendererBackend>("Backend", backend);
                    if (backend != current_backend) {
                        (void)switch_renderer_backend(context, backend);
                    }
                });

                Path   target_path = resolve_settings_path(context);
                String path_label  = "Config: " + target_path.filename().string();
                ui::label(path_label.c_str(), ui::StatusRole::Muted);

                ui::row([&]() {
                    ui::button(LYRA_ICON_SAVE " Save Settings", [&]() {
                        (void)save_settings(context);
                    },
                        ui::ButtonRole::Primary);
                    ui::button(LYRA_ICON_REFRESH " Load Settings", [&]() {
                        (void)load_settings(context);
                    });
                });
            } else {
                ui::label("RendererManager unavailable", ui::StatusRole::Muted);
            }

            if (!last_status.empty()) {
                ui::label(last_status.c_str(), ui::StatusRole::Info);
            }
        });

        draw_scene_lighting_section(context);

        if (rm && rm->has_active_renderer()) {
            ui::separator();
            rm->inspect();
        }
    });
}
