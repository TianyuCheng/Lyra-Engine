#include <Lyra/Runtime/AssetLayer.h>

using namespace lyra;

AssetLayer::AssetLayer(const AMSDescriptor& descriptor) : ams(descriptor)
{
}

void AssetLayer::bind(Application& app)
{
    // save asset manager into services
    app.get_services().add<AssetServer*>(&ams);

    // bind asset manager events
    app.bind<AppEvent::UPDATE, &AssetLayer::update>(*this);
    app.bind<AppEvent::DESTROY, &AssetLayer::on_destroy>(*this);
}

void AssetLayer::update(AppContext&)
{
    ams.poll_events();
    ams.purge();
    ams.flush();
}

void AssetLayer::shutdown()
{
    ams.shutdown();
}

void AssetLayer::on_destroy(AppContext&)
{
    shutdown();
}
