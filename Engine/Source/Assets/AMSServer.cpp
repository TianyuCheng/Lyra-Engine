#include <ctime>
#include <fstream>

#include <absl/strings/ascii.h>
#include <Lyra/Utilities/Sync.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Assets/AMSPreview.h>
#include <Lyra/Assets/AMSWatcher.h>
#include <Lyra/Assets/AMSRegistry.h>
#include <Lyra/FileSystem/VFSPath.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/JobSystem/JobSystem.h>
#include <Lyra/Assets/AMSServerImpl.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

AssetServer::AssetServer(const AMSDescriptor& descriptor)
    : impl(std::make_unique<Impl>(this, descriptor))
{
}

AssetServer::~AssetServer() = default;

AssetServer::AssetServer(AssetServer&&) noexcept = default;

AssetServer& AssetServer::operator=(AssetServer&&) noexcept = default;

void AssetServer::register_loader_api(AssetTypeID type_id, StringView type_name, AssetLoaderAPI loader, AssetConfigContext context)
{
    impl->register_loader_api(type_id, type_name, loader, context);
}

void AssetServer::register_cooker_api(AssetTypeID type_id, StringView type_name, AssetCookerAPI cooker, AssetConfigContext context)
{
    impl->register_cooker_api(type_id, type_name, cooker, context);
}

void AssetServer::register_saver_api(AssetTypeID type_id, StringView type_name, AssetSaverAPI saver, AssetConfigContext context)
{
    impl->register_saver_api(type_id, type_name, saver, context);
}

void AssetServer::purge()
{
    impl->purge();
}

void AssetServer::flush()
{
    impl->flush();
}

void AssetServer::shutdown()
{
    impl->shutdown();
}

AssetID AssetServer::get_guid(FSPath path) const
{
    return impl->get_guid(path);
}

String AssetServer::get_path(AssetID guid) const
{
    return impl->get_path(guid);
}

Vector<AssetRegistryInfo> AssetServer::list_assets(Optional<AssetTypeID> type_filter) const
{
    return impl->list_assets(type_filter);
}

void AssetServer::register_asset_entry(AssetID guid, const Path& path, AssetTypeID type_id, const Vector<AssetID>& dependencies, const Path& cooked_path)
{
    impl->register_asset_entry(guid, path, type_id, dependencies, cooked_path);
}

Ref<const void> AssetServer::get_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    return impl->get_asset(type_id, handle);
}

Result<RawAssetHandle> AssetServer::load_asset(AssetTypeID type_id, FSPath path)
{
    return impl->load_asset(type_id, path);
}

Result<RawAssetHandle> AssetServer::load_asset(AssetTypeID type_id, AssetID guid)
{
    return impl->load_asset(type_id, guid);
}

void AssetServer::unload_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    impl->unload_asset(type_id, handle);
}

void AssetServer::clone_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    impl->clone_asset(type_id, handle);
}

Result<void> AssetServer::save_asset(AssetTypeID type_id, const void* asset, OSPath path)
{
    return impl->save_asset(type_id, asset, path);
}

void AssetServer::reload_asset(AssetID guid)
{
    impl->reload_asset(guid);
}

String AssetServer::resolve_load_path(AssetTypeID type_id, AssetID guid)
{
    return impl->resolve_load_path(type_id, guid);
}

Future<Result<AssetID>> AssetServer::import_asset(const Path& path, bool force)
{
    return impl->import_asset(path, force);
}

void AssetServer::reimport_all(bool force)
{
    impl->reimport_all(force);
}

Result<void> AssetServer::delete_asset(const Path& path)
{
    return impl->delete_asset(path);
}

Result<void> AssetServer::delete_asset(AssetID guid)
{
    return impl->delete_asset(guid);
}

Result<void> AssetServer::move_asset(const Path& source_path, const Path& destination_path)
{
    return impl->move_asset(source_path, destination_path);
}

Result<void> AssetServer::move_asset(AssetID guid, const Path& destination_path)
{
    return impl->move_asset(guid, destination_path);
}

Result<void> AssetServer::duplicate_asset(const Path& source_path, const Path& destination_path)
{
    return impl->duplicate_asset(source_path, destination_path);
}

void AssetServer::set_watching(bool enable)
{
    impl->set_watching(enable);
}

bool AssetServer::is_watching() const
{
    return impl->is_watching();
}

AssetPipelineStats AssetServer::get_pipeline_stats() const
{
    return impl->get_pipeline_stats();
}

bool AssetServer::has_cooker_for(const Path& path) const
{
    return impl->has_cooker_for(path);
}

std::pair<Path, Path> AssetServer::resolve_asset_path(const Path& path) const
{
    return impl->resolve_asset_path(path);
}

void AssetServer::poll_events()
{
    impl->poll_events();
}

Future<Path> AssetServer::preview(const PreviewScene& scene, JSON& metadata)
{
    return impl->preview(scene, metadata);
}

void AssetServer::set_on_asset_reloaded(AssetReloadCallback callback)
{
    impl->set_on_asset_reloaded(std::move(callback));
}

void AssetServer::set_on_filesystem_changed(FileSystemChangeCallback callback)
{
    impl->set_on_filesystem_changed(std::move(callback));
}

void AssetServer::notify_source_changed()
{
    impl->revision.fetch_add(1, std::memory_order_release);
}

lyra::ulong AssetServer::get_revision() const
{
    return impl->get_revision();
}
