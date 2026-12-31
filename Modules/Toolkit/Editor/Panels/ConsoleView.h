#pragma once

#ifndef LYRA_EDITOR_PANELS_CONSOLE_VIEW_H
#define LYRA_EDITOR_PANELS_CONSOLE_VIEW_H

#include <Lyra/Runtime/Application.h>

#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Filtered (and optionally collapsed) log entry rendered by ConsoleView.
     */
    struct VisibleLogEntry
    {
        LogLevel verbosity = LogLevel::info;
        String   payload;
        uint     count = 1;
    };

    struct ConsoleView
    {
    public:
        explicit ConsoleView(usize capacity);

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // filter & display state
        void set_collapse_duplicates(bool enabled) { collapse_duplicates = enabled; }
        bool is_collapse_duplicates() const { return collapse_duplicates; }
        void set_auto_scroll(bool enabled) { auto_scroll = enabled; }
        bool is_auto_scroll() const { return auto_scroll; }
        void set_filter_text(StringView text);
        auto get_filter_text() const -> StringView { return filter; }
        void set_level_enabled(LogLevel level, bool enabled);
        bool is_level_enabled(LogLevel level) const;

        // inspection & clipboard helpers
        auto get_level_counts() const -> Array<usize, 6>;
        auto collect_visible_entries() const -> Vector<VisibleLogEntry>;
        auto format_visible_logs() const -> String;
        auto copy_all_visible() const -> String;

    private:
        void show_bar(const Array<usize, 6>& level_counts);
        void show_logs();

    private:
        uint8_t level_filter        = 0x3F; // bitmask for individual level toggles
        char    filter[1024]        = "";
        bool    auto_scroll         = true;
        bool    collapse_duplicates = false;
        int     selected_row        = -1;
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_CONSOLE_VIEW_H
