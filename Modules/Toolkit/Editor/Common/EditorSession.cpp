#include <Lyra/UISystem.hpp>

#include "EditorSession.h"

using namespace lyra;

void EditorSession::bind(Application& app)
{
    auto& services = app.get_services();
    services.add<EditorSession*>(this);
    services.add<EditorTruth*>(&truth);
    services.add<EditorRecentScenes*>(&recent_scenes);
    services.add<EditorClipboard*>(&clipboard);
    services.add<EntitySelection*>(&selection);
    services.add<AssetDocumentManager*>(&documents);
    services.add<ComponentEditSession*>(&edits);
    truth.bind(app.get_context());
    recent_scenes.bind(app.get_context());
    play_session.bind(app);
}

EditorSession::~EditorSession()
{
    for (const auto& id : commands)
        ui::command::unregister_command(id);
}
