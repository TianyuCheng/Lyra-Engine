#pragma once

#ifndef LYRA_ENGINE_UISYSTEM_WIDGETS_UIDIALOG_H
#define LYRA_ENGINE_UISYSTEM_WIDGETS_UIDIALOG_H

#include <Lyra/UISystem/Widgets/UIEnums.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra::ui::dialog
{
    struct Filter
    {
        String name; // e.g. "Lyra Scene (*.lyra)"
        String spec; // e.g. "*.lyra;*.scene"
    };

    struct Options
    {
        String         title;
        Path           default_path;
        Vector<Filter> filters;
        bool           allow_multiple = false;
    };

    // =========================================================================
    // 1. Synchronous File Dialogs
    // =========================================================================

    auto open_file(const Options& options = {}) -> Optional<Path>;
    auto open_files(const Options& options = {}) -> Vector<Path>;
    auto save_file(const Options& options = {}) -> Optional<Path>;
    auto select_folder(const Options& options = {}) -> Optional<Path>;

    // =========================================================================
    // 2. Asynchronous File Dialogs
    // =========================================================================

    using OnFileSelected  = Function<void(const Optional<Path>&)>;
    using OnFilesSelected = Function<void(const Vector<Path>&)>;

    void open_file_async(const Options& options, OnFileSelected on_selected);
    void save_file_async(const Options& options, OnFileSelected on_selected);
    void select_folder_async(const Options& options, OnFileSelected on_selected);

    // =========================================================================
    // 3. User Alert & Confirmation
    // =========================================================================

    bool confirm(const String& title, const String& message);
    void alert(const String& title, const String& message, StatusRole role = StatusRole::Info);

    // =========================================================================
    // 4. Custom Dialog Handler (Headless / Automated Testing)
    // =========================================================================

    /// @brief Optional callbacks overriding native OS file dialogs and message boxes.
    ///        When installed, unset callbacks return safe non-blocking defaults instead of opening OS windows.
    struct DialogHandler
    {
        Function<Optional<Path>(const Options&)>                 open_file;
        Function<Vector<Path>(const Options&)>                   open_files;
        Function<Optional<Path>(const Options&)>                 save_file;
        Function<Optional<Path>(const Options&)>                 select_folder;
        Function<bool(const String&, const String&)>             confirm;
        Function<void(const String&, const String&, StatusRole)> alert;
    };

    /// @brief Install a custom dialog handler overriding native OS dialogs.
    void set_handler(DialogHandler handler);

    /// @brief Restore native OS dialog behavior.
    void reset_handler();

    /// @brief Check whether a custom dialog handler is currently installed.
    bool has_handler();

    /// @brief RAII guard that installs a DialogHandler and restores the previous handler on destruction.
    struct ScopedDialogHandler
    {
    public:
        explicit ScopedDialogHandler(DialogHandler handler);
        ~ScopedDialogHandler();

        ScopedDialogHandler(const ScopedDialogHandler&)            = delete;
        ScopedDialogHandler& operator=(const ScopedDialogHandler&) = delete;

    private:
        Ref<DialogHandler> previous;
    };

} // namespace lyra::ui::dialog

#endif // LYRA_ENGINE_UISYSTEM_WIDGETS_UIDIALOG_H
