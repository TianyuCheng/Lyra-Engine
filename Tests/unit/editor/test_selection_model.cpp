#include <doctest/doctest.h>

#include "Common/SelectionModel.h"

using namespace lyra;

TEST_CASE("editor::selection_model" * doctest::description("Editor SelectionModel multi-selection operations"))
{
    SelectionModel selection;
    CHECK(selection.empty());
    CHECK_EQ(selection.size(), 0);
    CHECK_FALSE(selection.is_selected("Cube"));

    SUBCASE("Toggle adds and removes items")
    {
        selection.toggle("Cube");
        CHECK_FALSE(selection.empty());
        CHECK_EQ(selection.size(), 1);
        CHECK(selection.is_selected("Cube"));

        selection.toggle("Light");
        CHECK_EQ(selection.size(), 2);
        CHECK(selection.is_selected("Cube"));
        CHECK(selection.is_selected("Light"));

        selection.toggle("Cube");
        CHECK_EQ(selection.size(), 1);
        CHECK_FALSE(selection.is_selected("Cube"));
        CHECK(selection.is_selected("Light"));
    }

    SUBCASE("Select only replaces existing selection")
    {
        selection.toggle("Cube");
        selection.toggle("Light");
        selection.select_only("Camera");

        CHECK_EQ(selection.size(), 1);
        CHECK(selection.is_selected("Camera"));
        CHECK_FALSE(selection.is_selected("Cube"));
        CHECK_FALSE(selection.is_selected("Light"));
    }

    SUBCASE("Clear empties selection")
    {
        selection.toggle("Cube");
        selection.toggle("Light");
        selection.clear();

        CHECK(selection.empty());
        CHECK_EQ(selection.size(), 0);
        CHECK_FALSE(selection.is_selected("Cube"));
    }
}
