#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_SESSION_H
#define LYRA_EDITOR_COMMON_EDITOR_SESSION_H

#include "EditorTruth.h"
#include "PlaySession.h"
#include "EditorActions.h"
#include "SelectionModel.h"
#include "AssetDocumentManager.h"
#include "ComponentEditSession.h"

namespace lyra
{
    // One session per editor application. Panels borrow these services and can
    // be closed without destroying documents, selections, or in-flight edits.
    struct EditorSession
    {
        EditorTruth          truth;
        PlaySession          play_session;
        EditorRecentScenes   recent_scenes;
        EditorClipboard      clipboard;
        EntitySelection      selection;
        ComponentEditSession edits;
        AssetDocumentManager documents;
        Vector<String>       commands;

        explicit EditorSession(const Path& cache)
            : recent_scenes(cache.empty() ? Path{} : cache / "recent_scenes.json") {}

        void bind(Application& app);
        ~EditorSession();
    };
} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_SESSION_H
