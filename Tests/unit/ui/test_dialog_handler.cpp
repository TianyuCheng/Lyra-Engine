#include <doctest/doctest.h>

#include <Lyra/UISystem/Widgets/UIDialog.h>
#include <Lyra/UISystem/Widgets/UICommand.h>

using namespace lyra;

TEST_CASE("ui::dialog::scoped_handler" * doctest::description("Custom DialogHandler overrides OS dialogs safely and restores on exit"))
{
    CHECK_FALSE(ui::dialog::has_handler());

    {
        int    alert_count = 0;
        String last_alert_title;

        ui::dialog::DialogHandler handler;
        handler.open_file = [](const ui::dialog::Options&) -> Optional<Path> {
            return Path("app://Scenes/Main.scene");
        };
        handler.confirm = [](const String& title, const String&) -> bool {
            return title == "Allow";
        };
        handler.alert = [&](const String& title, const String&, ui::StatusRole) {
            ++alert_count;
            last_alert_title = title;
        };

        ui::dialog::ScopedDialogHandler guard(std::move(handler));
        CHECK(ui::dialog::has_handler());

        auto opened = ui::dialog::open_file();
        REQUIRE(opened.has_value());
        CHECK_EQ(*opened, Path("app://Scenes/Main.scene"));

        // unset callbacks return safe non-blocking defaults
        CHECK_FALSE(ui::dialog::save_file().has_value());
        CHECK(ui::dialog::open_files().empty());
        CHECK_FALSE(ui::dialog::select_folder().has_value());

        CHECK(ui::dialog::confirm("Allow", "Proceed?"));
        CHECK_FALSE(ui::dialog::confirm("Deny", "Proceed?"));

        ui::dialog::alert("Notice", "Saved", ui::StatusRole::Info);
        CHECK_EQ(alert_count, 1);
        CHECK_EQ(last_alert_title, "Notice");

        // nested ScopedDialogHandler overrides and restores outer handler
        {
            ui::dialog::DialogHandler       inner;
            ui::dialog::ScopedDialogHandler inner_guard(std::move(inner));
            CHECK_FALSE(ui::dialog::open_file().has_value());
            CHECK_FALSE(ui::dialog::confirm("Allow", "Proceed?"));
        }

        CHECK(ui::dialog::has_handler());
        CHECK(ui::dialog::confirm("Allow", "Proceed?"));
    }

    CHECK_FALSE(ui::dialog::has_handler());
}

TEST_CASE("ui::command::clear_resets_palette" * doctest::description("ui::command::clear resets commands and palette open state"))
{
    ui::command::clear();
    ui::command::open_palette();
    CHECK(ui::command::is_palette_open());

    ui::command::clear();
    CHECK_FALSE(ui::command::is_palette_open());
    CHECK(ui::command::get_all_commands().empty());
}
