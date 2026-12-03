#include <algorithm>
#include <Lyra/Utilities/Enums.h>
#include <Lyra/Rendering/RendererSettings.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

namespace lyra
{
    namespace
    {
        void deserialize_background_table(BackgroundSettings& s, const TOML& tbl)
        {
            if (auto val = tbl["mode"].value<StringView>()) {
                if (auto parsed = parse_enum<BackgroundMode>(*val)) {
                    s.mode = *parsed;
                }
            } else if (auto val_i = tbl["mode"].value<int64_t>()) {
                auto idx = static_cast<uint>(std::max<int64_t>(0, *val_i));
                if (idx <= static_cast<uint>(BackgroundMode::CUBEMAP)) {
                    s.mode = static_cast<BackgroundMode>(idx);
                }
            }

            if (auto arr = tbl["clear_color"].as_array(); arr && arr->size() >= 3) {
                if (auto r = (*arr)[0].value<double>()) s.clear_color.x = static_cast<float>(*r);
                if (auto g = (*arr)[1].value<double>()) s.clear_color.y = static_cast<float>(*g);
                if (auto b = (*arr)[2].value<double>()) s.clear_color.z = static_cast<float>(*b);
                if (arr->size() >= 4) {
                    if (auto a = (*arr)[3].value<double>()) s.clear_color.w = static_cast<float>(*a);
                }
            }

            if (auto val = tbl["sky_exposure"].value<double>()) s.sky_exposure = static_cast<float>(*val);
            if (auto val = tbl["sky_rotation"].value<double>()) s.sky_rotation = static_cast<float>(*val);
        }

        void deserialize_tonemapping_table(TonemappingSettings& s, const TOML& tbl)
        {
            if (auto val = tbl["exposure"].value<double>()) s.exposure = static_cast<float>(*val);

            if (auto val = tbl["operator"].value<StringView>()) {
                if (auto parsed = parse_enum<TonemapOperator>(*val)) {
                    s.set_operator(*parsed);
                }
            } else if (auto val_i = tbl["operator_type"].value<int64_t>()) {
                s.operator_type = static_cast<uint>(std::max<int64_t>(0, *val_i));
            }

            if (auto val = tbl["bloom_intensity"].value<double>()) s.bloom_intensity = static_cast<float>(*val);
            if (auto val = tbl["use_auto_exposure"].value<bool>()) s.use_auto_exposure = *val;
        }
    } // namespace

    // -------------------------------------------------------------------------
    // BackgroundSettings
    // -------------------------------------------------------------------------

    void BackgroundSettings::inspect()
    {
        ui::section("Background", LYRA_ICON_CAMERA, [&]() {
            ui::properties([&]() {
                ui::enumeration("Mode", mode);
                if (mode == BackgroundMode::SOLID_COLOR) {
                    ui::color("Clear Color", clear_color, {.alpha = true});
                } else {
                    ui::number("Sky Exposure", sky_exposure, {.speed = 0.05f, .min = 0.01f, .max = 20.0f});
                    if (mode == BackgroundMode::CUBEMAP) {
                        ui::number("Sky Rotation", sky_rotation, {.speed = 0.02f, .min = -6.28318f, .max = 6.28318f});
                    }
                }
            });
        });
    }

    TOML BackgroundSettings::serialize() const
    {
        TOML tbl;
        serialize(tbl);
        return tbl;
    }

    void BackgroundSettings::serialize(TOML& tbl) const
    {
        tbl.insert_or_assign("mode", String(enum_to_string(mode)));
        toml::array color_arr;
        color_arr.push_back(static_cast<double>(clear_color.x));
        color_arr.push_back(static_cast<double>(clear_color.y));
        color_arr.push_back(static_cast<double>(clear_color.z));
        color_arr.push_back(static_cast<double>(clear_color.w));
        tbl.insert_or_assign("clear_color", std::move(color_arr));
        tbl.insert_or_assign("sky_exposure", static_cast<double>(sky_exposure));
        tbl.insert_or_assign("sky_rotation", static_cast<double>(sky_rotation));
    }

    void BackgroundSettings::deserialize(const TOML& tbl)
    {
        if (auto sub = tbl["background"].as_table()) {
            deserialize_background_table(*this, *sub);
        } else {
            deserialize_background_table(*this, tbl);
        }
    }

    BackgroundSettings BackgroundSettings::from_toml(StringView toml_text)
    {
        BackgroundSettings s;
        try {
            auto parsed = toml::parse(toml_text);
            s.deserialize(parsed);
        } catch (...) {
        }
        return s;
    }

    // -------------------------------------------------------------------------
    // TonemappingSettings
    // -------------------------------------------------------------------------

    void TonemappingSettings::inspect()
    {
        ui::section("Post Processing", LYRA_ICON_CAMERA, [&]() {
            ui::properties([&]() {
                auto op = get_operator();
                ui::enumeration("Tonemap Operator", op);
                set_operator(op);
                ui::number("Exposure", exposure, {.speed = 0.05f, .min = 0.01f, .max = 10.0f});
                ui::number("Bloom Intensity", bloom_intensity, {.speed = 0.05f, .min = 0.0f, .max = 10.0f});
                ui::toggle("Auto Exposure", use_auto_exposure);
            });
        });
    }

    TOML TonemappingSettings::serialize() const
    {
        TOML tbl;
        serialize(tbl);
        return tbl;
    }

    void TonemappingSettings::serialize(TOML& tbl) const
    {
        tbl.insert_or_assign("operator", String(enum_to_string(get_operator())));
        tbl.insert_or_assign("operator_type", static_cast<int64_t>(operator_type));
        tbl.insert_or_assign("exposure", static_cast<double>(exposure));
        tbl.insert_or_assign("bloom_intensity", static_cast<double>(bloom_intensity));
        tbl.insert_or_assign("use_auto_exposure", use_auto_exposure);
    }

    void TonemappingSettings::deserialize(const TOML& tbl)
    {
        if (auto sub = tbl["tonemapping"].as_table()) {
            deserialize_tonemapping_table(*this, *sub);
        } else {
            deserialize_tonemapping_table(*this, tbl);
        }
    }

    TonemappingSettings TonemappingSettings::from_toml(StringView toml_text)
    {
        TonemappingSettings s;
        try {
            auto parsed = toml::parse(toml_text);
            s.deserialize(parsed);
        } catch (...) {
        }
        return s;
    }

} // namespace lyra
