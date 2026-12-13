#include <filesystem>

#include <doctest/doctest.h>
#include <Lyra/FileSystem/VFSPath.h>

#include "Panels/AssetBrowserView.h"

using namespace lyra;

namespace
{
    struct TempAssetDirs
    {
        Path root;
        Path app_root;
        Path app_sub;
        Path app_sub2;
        Path sys_root;

        TempAssetDirs()
        {
            root     = std::filesystem::temp_directory_path() / "lyra_editor_asset_browser_test";
            app_root = root / "app";
            app_sub  = app_root / "Models";
            app_sub2 = app_root / "Shaders";
            sys_root = root / "sys";

            std::filesystem::remove_all(root);
            std::filesystem::create_directories(app_sub);
            std::filesystem::create_directories(app_sub2);
            std::filesystem::create_directories(sys_root);
        }

        ~TempAssetDirs()
        {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    };
} // namespace

TEST_CASE("editor::asset_browser" * doctest::description("Editor AssetBrowserView domain switching and navigation history"))
{
    TempAssetDirs    dirs;
    AssetBrowserView browser(dirs.app_root, dirs.sys_root);

    SUBCASE("Initial state defaults to App domain")
    {
        CHECK_FALSE(browser.is_read_only());
        CHECK_EQ(browser.get_current_scheme(), StringView(vfs::SchemeApp));
        CHECK_EQ(browser.get_app_root(), dirs.app_root);
        CHECK_EQ(browser.get_sys_root(), dirs.sys_root);
        CHECK_FALSE(browser.can_go_back());
        CHECK_FALSE(browser.can_go_forward());
    }

    SUBCASE("Domain switching toggles read-only and scheme")
    {
        browser.switch_domain(AssetBrowserDomain::Sys);
        CHECK(browser.is_read_only());
        CHECK_EQ(browser.get_current_scheme(), StringView(vfs::SchemeSys));
        CHECK(browser.can_go_back());
        CHECK_FALSE(browser.can_go_forward());

        browser.switch_domain(AssetBrowserDomain::App);
        CHECK_FALSE(browser.is_read_only());
        CHECK_EQ(browser.get_current_scheme(), StringView(vfs::SchemeApp));
    }

    SUBCASE("Navigation history back, forward, and branch truncation")
    {
        browser.navigate_to(dirs.app_sub, AssetBrowserDomain::App);
        CHECK(browser.can_go_back());
        CHECK_FALSE(browser.can_go_forward());

        browser.navigate_to(dirs.app_sub2, AssetBrowserDomain::App);
        CHECK(browser.can_go_back());
        CHECK_FALSE(browser.can_go_forward());

        browser.action_navigate_back();
        CHECK(browser.can_go_back());
        CHECK(browser.can_go_forward());

        // Navigating to a new path from the middle of history truncates forward entries
        browser.navigate_to(dirs.sys_root, AssetBrowserDomain::Sys);
        CHECK(browser.is_read_only());
        CHECK(browser.can_go_back());
        CHECK_FALSE(browser.can_go_forward());

        browser.action_navigate_back();
        CHECK_FALSE(browser.is_read_only());
        CHECK(browser.can_go_forward());

        browser.action_navigate_forward();
        CHECK(browser.is_read_only());
        CHECK_FALSE(browser.can_go_forward());
    }
}
