#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/FileSystem.hpp>

#include "EditorAssetSlot.h"
#include "Panels/AssetBrowserView.h"

#define LYRA_ASSET_PICKER_MODAL_NAME (LYRA_ICON_SEARCH " Select Asset")

using namespace lyra;

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static CString icon_for_asset_type(UUID type_id)
{
    if (type_id == MeshAsset::type) {
        return LYRA_ICON_MESH;
    }
    if (type_id == MaterialAsset::type || type_id == MaterialShaderAsset::type) {
        return LYRA_ICON_SCENE;
    }
    if (type_id == TextureAsset::type) {
        return LYRA_ICON_FILE;
    }
    return LYRA_ICON_FILE;
}

static String short_type_label(UUID type_id, CString type_name)
{
    if (type_id == MeshAsset::type) return "Mesh";
    if (type_id == MaterialAsset::type) return "Material";
    if (type_id == TextureAsset::type) return "Texture";
    if (type_id == MaterialShaderAsset::type) return "MaterialShader";
    if (type_id == SkeletonAsset::type) return "Skeleton";
    if (type_id == AnimationClipAsset::type) return "AnimationClip";
    if (type_id == GaussianSplatAsset::type) return "GaussianSplat";
    if (type_id == ModelAsset::type) return "Model";
    if (type_id == PipelineAsset::type) return "Pipeline";
    if (type_name && type_name[0] != '\0') return String(type_name);
    return "Asset";
}

static bool extension_matches_type(StringView ext_lower, UUID type_id)
{
    if (type_id == UUID{}) {
        return true;
    }
    if (type_id == MaterialAsset::type) {
        return ext_lower == ".mat" || ext_lower == ".material";
    }
    if (type_id == MaterialShaderAsset::type) {
        return ext_lower == ".matshader";
    }
    if (type_id == TextureAsset::type) {
        return ext_lower == ".png" || ext_lower == ".jpg" || ext_lower == ".jpeg" ||
               ext_lower == ".tga" || ext_lower == ".bmp" || ext_lower == ".hdr" ||
               ext_lower == ".exr" || ext_lower == ".ktx" || ext_lower == ".ktx2" || ext_lower == ".tex";
    }
    if (type_id == MeshAsset::type) {
        return ext_lower == ".mesh" || ext_lower == ".model" || ext_lower == ".glb" ||
               ext_lower == ".gltf" || ext_lower == ".obj" || ext_lower == ".stl";
    }
    if (type_id == ModelAsset::type) {
        return ext_lower == ".model" || ext_lower == ".glb" || ext_lower == ".gltf" ||
               ext_lower == ".obj" || ext_lower == ".stl";
    }
    if (type_id == PipelineAsset::type) {
        return ext_lower == ".pipeline";
    }
    if (type_id == SkeletonAsset::type) {
        return ext_lower == ".skeleton";
    }
    if (type_id == AnimationClipAsset::type) {
        return ext_lower == ".anim";
    }
    if (type_id == GaussianSplatAsset::type) {
        return ext_lower == ".ply" || ext_lower == ".splat";
    }
    return false;
}

static String builtin_asset_name(GUID guid)
{
    if (guid == PROCEDURAL_CUBE_GUID) return "Procedural: Cube";
    if (guid == PROCEDURAL_SPHERE_GUID) return "Procedural: Sphere";
    if (guid == PROCEDURAL_PLANE_GUID) return "Procedural: Plane";
    if (guid == PROCEDURAL_CYLINDER_GUID) return "Procedural: Cylinder";
    if (guid == PROCEDURAL_ICOSPHERE_GUID) return "Procedural: Icosphere";
    if (guid == PROCEDURAL_MATERIAL_CUBE_GUID) return "Built-in: Cube Material";
    if (guid == PROCEDURAL_MATERIAL_SPHERE_GUID) return "Built-in: Sphere Material";
    if (guid == PROCEDURAL_MATERIAL_GROUND_GUID) return "Built-in: Ground Material";
    return {};
}

static void scan_disk_assets_for_type(
    const Path&               root_dir,
    StringView                scheme,
    UUID                      type_id,
    HashSet<GUID>&            seen_guids,
    HashSet<String>&          seen_vpaths,
    Vector<AssetPickerEntry>& out)
{
    std::error_code ec;
    if (root_dir.empty() || !fs::exists(root_dir, ec)) return;
    for (auto it = fs::recursive_directory_iterator(root_dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        Path   full_path = it->path();
        String ext_lower = to_lower_copy(full_path.extension().string());
        if (ext_lower == ".import" || !extension_matches_type(ext_lower, type_id)) {
            continue;
        }

        Path rel_path = fs::relative(full_path, root_dir, ec);
        if (ec || rel_path.empty()) {
            continue;
        }

        String vpath = VFSPath(scheme, rel_path.generic_string()).to_string();
        if (seen_vpaths.contains(vpath)) {
            continue;
        }

        GUID guid = deterministic_guid(0, vpath);
        if (seen_guids.contains(guid)) continue;

        seen_vpaths.insert(vpath);
        seen_guids.insert(guid);
        out.push_back(AssetPickerEntry{
            .guid         = guid,
            .type         = type_id,
            .display_name = full_path.filename().string(),
            .vpath        = vpath,
            .is_builtin   = false,
        });
    }
}

static Vector<AssetPickerEntry> build_index(UUID type_id, const Vector<AssetRegistryInfo>& registry, const Path& app_root, const Path& sys_root)
{
    Vector<AssetPickerEntry> entries;
    HashSet<GUID>            seen_guids;
    HashSet<String>          seen_vpaths;

    // built-in procedural meshes / materials
    if (type_id == MeshAsset::type) {
        const std::pair<GUID, CString> builtins[] = {
            {PROCEDURAL_CUBE_GUID, "Procedural: Cube"},
            {PROCEDURAL_SPHERE_GUID, "Procedural: Sphere"},
            {PROCEDURAL_PLANE_GUID, "Procedural: Plane"},
            {PROCEDURAL_CYLINDER_GUID, "Procedural: Cylinder"},
            {PROCEDURAL_ICOSPHERE_GUID, "Procedural: Icosphere"},
        };
        for (const auto& [guid, name] : builtins) {
            seen_guids.insert(guid);
            entries.push_back(AssetPickerEntry{
                .guid         = guid,
                .type         = MeshAsset::type,
                .display_name = name,
                .vpath        = "",
                .is_builtin   = true,
            });
        }
    } else if (type_id == MaterialAsset::type) {
        const std::pair<GUID, CString> builtins[] = {
            {PROCEDURAL_MATERIAL_CUBE_GUID, "Built-in: Cube Material"},
            {PROCEDURAL_MATERIAL_SPHERE_GUID, "Built-in: Sphere Material"},
            {PROCEDURAL_MATERIAL_GROUND_GUID, "Built-in: Ground Material"},
        };
        for (const auto& [guid, name] : builtins) {
            seen_guids.insert(guid);
            entries.push_back(AssetPickerEntry{
                .guid         = guid,
                .type         = MaterialAsset::type,
                .display_name = name,
                .vpath        = "",
                .is_builtin   = true,
            });
        }
    }

    for (const auto& info : registry) {
        if (info.guid == 0 || seen_guids.contains(info.guid)) {
            continue;
        }
        seen_guids.insert(info.guid);
        if (!info.path.empty()) {
            seen_vpaths.insert(info.path);
        }
        VFSPath vp   = VFSPath::parse(info.path);
        Path    p    = vp.is_valid() ? Path(vp.path) : Path(info.path);
        String  name = p.filename().string();
        if (name.empty()) {
            name = info.path;
        }
        entries.push_back(AssetPickerEntry{
            .guid         = info.guid,
            .type         = info.type,
            .display_name = std::move(name),
            .vpath        = info.path,
            .is_builtin   = false,
        });
    }
    scan_disk_assets_for_type(app_root, vfs::SchemeApp, type_id, seen_guids, seen_vpaths, entries);
    scan_disk_assets_for_type(sys_root, vfs::SchemeSys, type_id, seen_guids, seen_vpaths, entries);

    std::sort(entries.begin(), entries.end(), [](const AssetPickerEntry& a, const AssetPickerEntry& b) {
        if (a.is_builtin != b.is_builtin) {
            return a.is_builtin > b.is_builtin;
        }
        return to_lower_copy(a.display_name) < to_lower_copy(b.display_name);
    });

    return entries;
}

static auto index_job(AppContext& context, UUID type_id)
{
    auto                  ams     = context.services.try_get<AssetServer*>();
    auto                  browser = context.services.try_get<AssetBrowserView*>();
    Optional<AssetTypeID> filter  = type_id == UUID{} ? std::nullopt : Optional<AssetTypeID>(type_id);
    // No editor or server references escape to the worker.
    return [type_id, registry = ams ? ams->list_assets(filter) : Vector<AssetRegistryInfo>{},
               app = browser ? browser->get_app_root() : Path{},
               sys = browser ? browser->get_sys_root() : Path{}] {
        return build_index(type_id, registry, app, sys);
    };
}

// -----------------------------------------------------------------------------
// EditorAssetPickerState
// -----------------------------------------------------------------------------

void EditorAssetPickerState::open_for_slot(StringView slot_key, StringView label, GUID current, UUID type_id, StringView type_name)
{
    active_slot_key  = String(slot_key);
    modal_label      = String(label);
    current_guid     = current;
    filter_type      = type_id;
    filter_type_name = String(type_name);
    search_buf[0]    = '\0';
    open_modal       = true;
    show_modal       = true;
}

void EditorAssetPickerState::submit_result(GUID picked_guid)
{
    has_pending_result = true;
    pending_slot_key   = active_slot_key;
    pending_guid       = picked_guid;
    show_modal         = false;
}

bool EditorAssetPickerState::consume_result(StringView slot_key, GUID& in_out_guid)
{
    if (!has_pending_result || pending_slot_key != slot_key) {
        return false;
    }

    has_pending_result = false;
    pending_slot_key.clear();
    if (in_out_guid != pending_guid) {
        in_out_guid = pending_guid;
        return true;
    }
    return false;
}

void EditorAssetPickerState::close()
{
    open_modal = false;
    show_modal = false;
}

void EditorAssetPickerState::invalidate_cache()
{
    ++generation;
    cached_entries.clear();
    cached_ams_revision = 0;
}

void EditorAssetPickerState::refresh_revision(AppContext& context)
{
    auto        ams      = context.services.try_get<AssetServer*>();
    auto        browser  = context.services.try_get<AssetBrowserView*>();
    lyra::ulong ams_rev  = ams ? ams->get_revision() : 0;
    Path        app_root = browser ? browser->get_app_root() : Path{};
    Path        sys_root = browser ? browser->get_sys_root() : Path{};

    if (cached_ams_revision != ams_rev || cached_app_root != app_root || cached_sys_root != sys_root) {
        invalidate_cache();
        cached_ams_revision = ams_rev;
        cached_app_root     = app_root;
        cached_sys_root     = sys_root;
    }
}

const Vector<AssetPickerEntry>& EditorAssetPickerState::get_compatible_assets(AppContext& context, UUID type_id)
{
    refresh_revision(context);
    auto it = cached_entries.find(type_id);
    if (it != cached_entries.end()) {
        return it->second;
    }

    ++disk_scan_count;
    auto [inserted, _] = cached_entries.emplace(type_id, collect_compatible_assets(context, type_id));
    return inserted->second;
}

// -----------------------------------------------------------------------------
// Asset Reference Resolution & Picker Helpers
// -----------------------------------------------------------------------------

String lyra::format_asset_display_name(AppContext& context, GUID guid, UUID type_id)
{
    if (guid == 0) {
        return "None";
    }

    if (String builtin = builtin_asset_name(guid); !builtin.empty()) {
        return builtin;
    }

    if (auto ams = context.services.try_get<AssetServer*>()) {
        String vpath = ams->get_path(guid);
        if (!vpath.empty()) {
            VFSPath vp = VFSPath::parse(vpath);
            Path    p  = vp.is_valid() ? Path(vp.path) : Path(vpath);
            String  fn = p.filename().string();
            return fn.empty() ? vpath : fn;
        }
    }

    char buf[48];
    snprintf(buf, sizeof(buf), "%s (0x%08llX)", short_type_label(type_id, nullptr).c_str(), static_cast<unsigned long long>(guid & 0xFFFFFFFFULL));
    return String(buf);
}

Vector<AssetPickerEntry> lyra::collect_compatible_assets(AppContext& context, UUID type_id)
{
    return index_job(context, type_id)();
}

const Vector<AssetPickerEntry>* EditorAssetPickerState::poll_assets(AppContext& context, UUID type_id)
{
    refresh_revision(context);
    if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = pending.get();
        if (pending_generation == generation) cached_entries.insert_or_assign(pending_type, std::move(result));
    }
    if (auto it = cached_entries.find(type_id); it != cached_entries.end()) return &it->second;
    if (!pending.valid()) {
        ++disk_scan_count;
        pending_generation = generation;
        pending_type       = type_id;
        pending            = std::async(std::launch::async, index_job(context, type_id));
    }
    return nullptr;
}

Optional<GUID> lyra::resolve_asset_guid_for_type(AppContext& context, StringView vpath, UUID expected_type)
{
    if (vpath.empty()) {
        return std::nullopt;
    }

    String vpath_str(vpath);
    Path   p(vpath_str);
    String ext_lower = to_lower_copy(p.extension().string());

    auto ams = context.services.try_get<AssetServer*>();
    if (ams) {
        AssetID existing = ams->get_guid(vpath_str.c_str());
        if (existing != 0) {
            if (expected_type == UUID{}) {
                return existing;
            }
            for (const auto& info : ams->list_assets(expected_type)) {
                if (info.guid == existing) {
                    return existing;
                }
            }
            // if a model was dropped on a Mesh slot, accept if extension matches
            if (!extension_matches_type(ext_lower, expected_type)) {
                return std::nullopt;
            }
        }
    }

    if (!extension_matches_type(ext_lower, expected_type)) {
        return std::nullopt;
    }

    // register or load standalone asset on demand so the returned GUID resolves cleanly
    if (ams) {
        if (expected_type == MaterialAsset::type) {
            if (auto res = ams->load_asset<MaterialAsset>(vpath_str.c_str()); res && res->valid()) {
                return res->guid;
            }
        } else if (expected_type == TextureAsset::type) {
            if (auto res = ams->load_asset<TextureAsset>(vpath_str.c_str()); res && res->valid()) {
                return res->guid;
            }
        } else if (expected_type == MeshAsset::type) {
            if (auto res = ams->load_asset<MeshAsset>(vpath_str.c_str()); res && res->valid()) {
                return res->guid;
            }
        } else if (expected_type == MaterialShaderAsset::type) {
            if (auto res = ams->load_asset<MaterialShaderAsset>(vpath_str.c_str()); res && res->valid()) {
                return res->guid;
            }
        } else if (expected_type == PipelineAsset::type) {
            if (auto res = ams->load_asset<PipelineAsset>(vpath_str.c_str()); res && res->valid()) {
                return res->guid;
            }
        }

        AssetID guid = ams->get_guid(vpath_str.c_str());
        if (guid == 0) {
            guid = deterministic_guid(0, vpath_str);
            if (expected_type != UUID{}) {
                ams->register_asset_entry(guid, Path(vpath_str), expected_type);
            }
        }
        return guid;
    }

    return deterministic_guid(0, vpath_str);
}

// -----------------------------------------------------------------------------
// Editor Asset Slot Widget & Modal
// -----------------------------------------------------------------------------

bool lyra::draw_asset_slot(
    AppContext&             context,
    EditorAssetPickerState& picker,
    StringView              slot_key,
    CString                 label,
    GUID&                   in_out_guid,
    UUID                    type_id,
    CString                 type_name)
{
    bool changed = picker.consume_result(slot_key, in_out_guid);

    auto   ams          = context.services.try_get<AssetServer*>();
    auto   browser      = context.services.try_get<AssetBrowserView*>();
    String vpath        = (ams && in_out_guid != 0) ? ams->get_path(in_out_guid) : String();
    String display_name = format_asset_display_name(context, in_out_guid, type_id);
    String button_text  = String(icon_for_asset_type(type_id)) + " " + display_name;

    ui::field(label, [&]() {
        ui::row([&]() {
            // optional inline thumbnail if available in AssetBrowserView cache
            if (browser && !vpath.empty()) {
                auto [thumb_id, thumb_size] = browser->get_asset_thumbnail(vpath);
                if (thumb_id != GUITextureHandle{} && thumb_size.x > 0.0f && thumb_size.y > 0.0f) {
                    ui::image(thumb_id, Vector2(18.0f, 18.0f));
                }
            }

            ui::button(button_text.c_str(), [&]() {
                picker.open_for_slot(slot_key, label ? label : "Asset", in_out_guid, type_id, short_type_label(type_id, type_name));
            },
                in_out_guid != 0 ? ui::ButtonRole::Standard : ui::ButtonRole::Ghost);

            if (!vpath.empty()) {
                ui::tooltip(vpath.c_str());
            } else if (in_out_guid == 0) {
                String tip = "Click to pick or drop a " + short_type_label(type_id, type_name);
                ui::tooltip(tip.c_str());
            }

            auto handle_drop = [&](const void* data, usize) {
                auto dropped_vpath = static_cast<CString>(data);
                if (!dropped_vpath) {
                    return;
                }
                if (auto resolved = resolve_asset_guid_for_type(context, dropped_vpath, type_id)) {
                    if (in_out_guid != *resolved) {
                        in_out_guid = *resolved;
                        changed     = true;
                    }
                }
            };
            ui::drag_drop_target("LYRA_ASSET_FILE", handle_drop);
            ui::drag_drop_target("LYRA_ASSET_MODEL", handle_drop);

            if (browser && !vpath.empty()) {
                ui::icon_button(LYRA_ICON_SEARCH, [&]() {
                    (void)browser->locate_asset(vpath);
                },
                    "Locate in Asset Browser", ui::ButtonRole::Ghost);
            }

            if (in_out_guid != 0) {
                ui::icon_button(LYRA_ICON_DELETE, [&]() {
                    in_out_guid = 0;
                    changed     = true;
                },
                    "Clear Reference", ui::ButtonRole::Ghost);
            }
        });
    });

    return changed;
}

void lyra::render_asset_picker_modal(AppContext& context, EditorAssetPickerState& picker)
{
    if (picker.open_modal) {
        ui::open_modal(LYRA_ASSET_PICKER_MODAL_NAME);
        picker.open_modal = false;
    }

    if (!picker.show_modal) {
        return;
    }

    picker.poll_assets(context, picker.filter_type);

    ui::modal(LYRA_ASSET_PICKER_MODAL_NAME, &picker.show_modal, [&]() {
        String header = picker.modal_label;
        if (!picker.filter_type_name.empty()) {
            header += " (" + picker.filter_type_name + ")";
        }
        ui::label(header.c_str(), ui::StatusRole::Muted);
        ui::search_bar(picker.search_buf, sizeof(picker.search_buf), 300.0f, "Search assets...");
        ui::separator();

        String filter_lower = to_lower_copy(picker.search_buf);

        ui::button(LYRA_ICON_DELETE " None (Clear)", [&]() {
            picker.submit_result(0);
            ui::close_modal();
        },
            picker.current_guid == 0 ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);

        auto it        = picker.cached_entries.find(picker.filter_type);
        auto available = it == picker.cached_entries.end() ? nullptr : &it->second;
        if (!available) ui::label("Indexing assets…", ui::StatusRole::Muted);
        static const Vector<AssetPickerEntry> empty;
        const auto&                           entries = available ? *available : empty;
        usize                                 shown   = 0;

        for (const auto& entry : entries) {
            if (!filter_lower.empty()) {
                String hay = to_lower_copy(entry.display_name) + " " + to_lower_copy(entry.vpath);
                if (hay.find(filter_lower) == String::npos) {
                    continue;
                }
            }

            String item_label = String(icon_for_asset_type(entry.type)) + " " + entry.display_name;
            if (!entry.vpath.empty()) {
                item_label += "  [" + entry.vpath + "]";
            }

            bool selected = (entry.guid == picker.current_guid && picker.current_guid != 0);
            ui::button(item_label.c_str(), [&, entry]() {
                GUID final_guid = entry.guid;
                if (!entry.is_builtin && !entry.vpath.empty()) {
                    if (auto resolved = resolve_asset_guid_for_type(context, entry.vpath, picker.filter_type)) {
                        final_guid = *resolved;
                    }
                }
                picker.submit_result(final_guid);
                ui::close_modal();
            },
                selected ? ui::ButtonRole::Primary : ui::ButtonRole::Standard);
            ++shown;
        }

        if (available && shown == 0) {
            ui::label("No matching assets found", ui::StatusRole::Muted);
        }

        ui::separator();
        ui::row(ui::Alignment::End, [&]() {
            ui::button("Cancel", [&]() {
                picker.close();
                ui::close_modal();
            });
        });
    });
}
