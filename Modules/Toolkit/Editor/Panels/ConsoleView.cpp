#include <Lyra/UISystem.hpp>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Function.h>

// local imports
#include "ConsoleView.h"
#include "Common/EditorLayout.h"
#include "Common/EditorActions.h"

#define LYRA_CONSOLE_WINDOW_NAME (LYRA_ICON_CONSOLE " Console")

using namespace lyra;

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static ui::StatusRole status_role_for_level(LogLevel level)
{
    switch (level) {
        case LogLevel::trace:
            return ui::StatusRole::Muted;
        case LogLevel::debug:
            return ui::StatusRole::Info;
        case LogLevel::info:
            return ui::StatusRole::Success;
        case LogLevel::warn:
            return ui::StatusRole::Warning;
        case LogLevel::err:
            return ui::StatusRole::Error;
        case LogLevel::critical:
            return ui::StatusRole::Critical;
        default:
            return ui::StatusRole::Muted;
    }
}

ConsoleView::ConsoleView(usize capacity)
{
    get_console_sink()->get_console().resize(capacity);
    filter[0] = '\0';
}

void ConsoleView::bind(Application& app)
{
    app.get_services().add<ConsoleView*>(this);
    app.bind<AppEvent::UPDATE, &ConsoleView::update>(*this);
}

void ConsoleView::set_filter_text(StringView text)
{
    usize copy_len = std::min(text.size(), sizeof(filter) - 1);
    std::memcpy(filter, text.data(), copy_len);
    filter[copy_len] = '\0';
}

void ConsoleView::set_level_enabled(LogLevel level, bool enabled)
{
    int idx = static_cast<int>(level);
    if (idx < 0 || idx >= 6) {
        return;
    }
    if (enabled) {
        level_filter |= static_cast<uint8_t>(1u << idx);
    } else {
        level_filter &= static_cast<uint8_t>(~(1u << idx));
    }
}

bool ConsoleView::is_level_enabled(LogLevel level) const
{
    int idx = static_cast<int>(level);
    if (idx < 0 || idx >= 6) {
        return false;
    }
    return (level_filter & (1u << idx)) != 0;
}

Array<usize, 6> ConsoleView::get_level_counts() const
{
    Array<usize, 6> counts{};
    counts.fill(0);
    auto& sink = get_console_sink()->get_console();
    sink.for_each([&](const ConsoleLog& log) {
        int idx = static_cast<int>(log.verbosity);
        if (idx >= 0 && idx < 6 && !log.payload.empty()) {
            ++counts[static_cast<usize>(idx)];
        }
    });
    return counts;
}

Vector<VisibleLogEntry> ConsoleView::collect_visible_entries() const
{
    Vector<VisibleLogEntry> entries;
    String                  filter_lower = to_lower_copy(filter);

    auto& sink = get_console_sink()->get_console();
    sink.for_each([&](const ConsoleLog& log) {
        if (log.payload.empty() || !is_level_enabled(log.verbosity)) {
            return;
        }
        if (!filter_lower.empty() && to_lower_copy(log.payload).find(filter_lower) == String::npos) {
            return;
        }
        if (collapse_duplicates && !entries.empty() &&
            entries.back().verbosity == log.verbosity &&
            entries.back().payload == log.payload) {
            ++entries.back().count;
            return;
        }
        entries.push_back(VisibleLogEntry{
            .verbosity = log.verbosity,
            .payload   = log.payload,
            .count     = 1,
        });
    });

    return entries;
}

String ConsoleView::format_visible_logs() const
{
    auto   entries = collect_visible_entries();
    String out;
    for (usize i = 0; i < entries.size(); ++i) {
        if (i > 0) {
            out += '\n';
        }
        out += entries[i].payload;
        if (collapse_duplicates && entries[i].count > 1) {
            out += " (x" + std::to_string(entries[i].count) + ")";
        }
    }
    return out;
}

String ConsoleView::copy_all_visible() const
{
    String text = format_visible_logs();
    if (!text.empty()) {
        ui::set_clipboard_text(text.c_str());
    }
    return text;
}

void ConsoleView::update(AppContext& context)
{
    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_console : nullptr;
    if (p_open && !*p_open) {
        return;
    }

    ui::workspace::dock_default(LYRA_CONSOLE_WINDOW_NAME, ui::Area::Bottom);

    ui::panel(LYRA_CONSOLE_WINDOW_NAME, p_open, [&]() {
        auto counts = get_level_counts();
        show_bar(counts);
        show_logs();
    });
}

void ConsoleView::show_bar(const Array<usize, 6>& level_counts)
{
    ui::toolbar([&]() {
        // clear button
        ui::button(LYRA_ICON_DELETE " Clear", [&]() {
            get_console_sink()->get_console().clear();
            selected_row = -1;
        });

        // copy all visible logs button
        ui::button(LYRA_ICON_NEW_FILE " Copy All", [&]() {
            (void)copy_all_visible();
        });

        // collapse identical consecutive logs toggle
        ui::toggle_button("Collapse", collapse_duplicates, [&](bool val) {
            collapse_duplicates = val;
        });

        // auto-scroll toggle
        ui::toggle_button(LYRA_ICON_REFRESH " Auto-scroll", auto_scroll, [&](bool val) {
            auto_scroll = val;
        });

        ui::separator();

        // toggle buttons for each log level with live per-level counts
        auto level_button = [&](CString short_name, CString full_name, LogLevel level, ui::StatusRole role) {
            int   idx    = static_cast<int>(level);
            usize count  = (idx >= 0 && idx < 6) ? level_counts[static_cast<usize>(idx)] : 0;
            bool  active = is_level_enabled(level);

            char label_buf[32];
            if (count > 0) {
                snprintf(label_buf, sizeof(label_buf), "%s (%zu)", short_name, count);
            } else {
                snprintf(label_buf, sizeof(label_buf), "%s", short_name);
            }

            ui::toggle_button(label_buf, active, role, [&](bool) {
                set_level_enabled(level, !active);
            });

            char tip_buf[64];
            snprintf(tip_buf, sizeof(tip_buf), "%s: %zu message(s)", full_name, count);
            ui::tooltip(tip_buf);
        };

        level_button("T", "Trace", LogLevel::trace, ui::StatusRole::Muted);
        level_button("D", "Debug", LogLevel::debug, ui::StatusRole::Info);
        level_button("I", "Info", LogLevel::info, ui::StatusRole::Success);
        level_button("W", "Warning", LogLevel::warn, ui::StatusRole::Warning);
        level_button("E", "Error", LogLevel::err, ui::StatusRole::Error);
        level_button("C", "Critical", LogLevel::critical, ui::StatusRole::Critical);

        ui::separator();

        // right-aligned fixed-size case-insensitive search filter
        ui::spacer();
        ui::search_bar(filter, sizeof(filter), 250.0f, "Filter logs...");
    });
}

void ConsoleView::show_logs()
{
    auto entries = collect_visible_entries();

    ui::scroll_area("Logs", [&]() {
        for (usize i = 0; i < entries.size(); ++i) {
            const auto& entry  = entries[i];
            auto        role   = status_role_for_level(entry.verbosity);
            bool        is_sel = (selected_row == static_cast<int>(i));

            ui::row([&]() {
                if (collapse_duplicates && entry.count > 1) {
                    char badge_buf[24];
                    snprintf(badge_buf, sizeof(badge_buf), "x%u", entry.count);
                    ui::badge(badge_buf, role);
                }

                String row_label = entry.payload + "##log_row_" + std::to_string(i);
                ui::button(row_label.c_str(), [&, i]() {
                    selected_row = static_cast<int>(i);
                },
                    is_sel ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);

                ui::item_context_menu([&, payload = entry.payload]() {
                    ui::menu_item(LYRA_ICON_NEW_FILE " Copy Log", [payload]() {
                        ui::set_clipboard_text(payload.c_str());
                    });
                    ui::menu_item(LYRA_ICON_NEW_FILE " Copy All Visible", [&]() {
                        (void)copy_all_visible();
                    });
                });
            });
        }

        auto& sink = get_console_sink()->get_console();
        if (sink.modified()) {
            sink.reset();
            if (auto_scroll) {
                ui::scroll_to_bottom();
            }
        }
    });
}
