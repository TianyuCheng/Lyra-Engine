#include <fstream>
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Utilities/GUID.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Scene/SceneManager.h>
#include <Lyra/JobSystem/JobScheduler.h>
#include <Lyra/Scene/SceneManagerImpl.h>
#include <Lyra/Assets/Format/SceneAsset.h>
#include <Lyra/Rendering/ProceduralMesh.h>

using namespace lyra;

SceneManager::SceneManager(World& world, SceneTree& hierarchy, AssetServer& ams)
    : impl(std::make_unique<Impl>(world, hierarchy, ams))
{
}

SceneManager::~SceneManager() = default;

SceneManager::SceneManager(SceneManager&&) noexcept = default;

SceneManager& SceneManager::operator=(SceneManager&&) noexcept = default;

SceneNode SceneManager::spawn(ModelAssetHandle model, const SpawnParams& params)
{
    return impl->spawn(model, params);
}

SceneNode SceneManager::spawn_cube(const SpawnParams& params)
{
    return impl->spawn_cube(params);
}

SceneNode SceneManager::spawn_sphere(const SpawnParams& params)
{
    return impl->spawn_sphere(params);
}

SceneNode SceneManager::spawn_plane(const SpawnParams& params)
{
    return impl->spawn_plane(params);
}

SceneNode SceneManager::spawn_cylinder(const SpawnParams& params)
{
    return impl->spawn_cylinder(params);
}

SceneNode SceneManager::spawn_icosphere(const SpawnParams& params)
{
    return impl->spawn_icosphere(params);
}

SceneNode SceneManager::spawn_primitive(AssetID procedural_guid, const String& default_name, const SpawnParams& params)
{
    return impl->spawn_primitive(procedural_guid, default_name, params);
}

SceneInstanceID SceneManager::create(const String& name, SceneTemplate templ)
{
    return impl->create(name, templ);
}

Result<SceneInstanceID> SceneManager::load(SceneAssetHandle handle, LoadMode mode)
{
    return impl->load(handle, mode);
}

Result<SceneInstanceID> SceneManager::load(SceneAssetHandle handle, const SpawnParams& params, LoadMode mode)
{
    return impl->load(handle, params, mode);
}

Result<SceneInstanceID> SceneManager::load(const Path& path, LoadMode mode)
{
    return impl->load(path, mode);
}

Result<void> SceneManager::unload(SceneInstanceID instance_id)
{
    return impl->unload(instance_id);
}

void SceneManager::clear()
{
    impl->clear();
}

SceneAsset SceneManager::serialize() const
{
    return impl->serialize();
}

Vector<String> SceneManager::find_unpersisted_components() const
{
    return impl->find_unpersisted_components();
}

Result<void> SceneManager::save(const Path& path)
{
    return impl->save(path);
}

Result<void> SceneManager::save_active()
{
    return impl->save_active();
}

const SceneInstance* SceneManager::get_active() const
{
    return impl->get_active();
}

String SceneManager::get_active_name() const
{
    return impl->get_active_name();
}

Path SceneManager::get_active_path() const
{
    return impl->get_active_path();
}

const SceneInstance* SceneManager::get_instance(SceneInstanceID id) const
{
    return impl->get_instance(id);
}

Vector<SceneInstance> SceneManager::get_instances() const
{
    return impl->get_instances();
}

bool SceneManager::rebind_instance_root(SceneInstanceID id, SceneNode new_root)
{
    return impl->rebind_instance_root(id, new_root);
}

void SceneManager::restore_instance_record(const SceneInstance& record)
{
    impl->restore_instance_record(record);
}

String SceneManager::resolve_unique_name(SceneNode parent, const String& base_name) const
{
    return impl->resolve_unique_name(parent, base_name);
}

bool SceneManager::is_dirty() const
{
    return impl->dirty;
}

void SceneManager::set_dirty(bool is_dirty)
{
    impl->dirty = is_dirty;
}

void SceneManager::on_loaded(LoadedCallback cb)
{
    impl->loaded_callbacks.push_back(std::move(cb));
}

void SceneManager::on_unloaded(UnloadedCallback cb)
{
    impl->unloaded_callbacks.push_back(std::move(cb));
}

void SceneManager::update()
{
    impl->update();
}
