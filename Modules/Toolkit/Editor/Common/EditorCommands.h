#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_COMMANDS_H
#define LYRA_EDITOR_COMMON_EDITOR_COMMANDS_H

#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

#ifdef __APPLE__
#define LYRA_EDITOR_MOD_LABEL "Cmd"
#else
#define LYRA_EDITOR_MOD_LABEL "Ctrl"
#endif

namespace lyra
{
    struct AppContext;

    // registers all built-in editor commands to the command palette and shortcut dispatcher
    void setup_editor_commands(AppContext& context, Vector<String>& ids);

    // resets modal dialog state owned by editor commands
    void reset_editor_modals();

    // renders modal dialogs triggered by editor commands (e.g. new scene dialog)
    void render_editor_modals(AppContext& context);

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_COMMANDS_H
