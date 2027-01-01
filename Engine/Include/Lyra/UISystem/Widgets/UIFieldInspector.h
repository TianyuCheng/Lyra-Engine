#pragma once

#ifndef LYRA_ENGINE_UISYSTEM_WIDGETS_UI_FIELD_INSPECTOR_H
#define LYRA_ENGINE_UISYSTEM_WIDGETS_UI_FIELD_INSPECTOR_H

#include <Lyra/Scripting/ScriptTypes.h>
#include <Lyra/UISystem/Widgets/UIControls.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

namespace lyra
{
    // Default UI consumer of the generated typed field visitor.
    struct FieldInspector
    {
        const InspectHooks* hooks;
        bool                changed = false;

        template <typename T>
        void operator()(const ReflectedField& field, T& value)
        {
            if (!field.visible) return;
            const auto label  = hooks && hooks->is_field_mixed && hooks->is_field_mixed(hooks->user, field.index)
                                    ? field.mixed_label
                                    : field.label;
            auto       edited = value;
            auto       commit = [&] {
                if (!changed && hooks && hooks->before_change) hooks->before_change(hooks->user);
                changed = true;
                if (hooks && hooks->on_field_changed) hooks->on_field_changed(hooks->user, field.index);
                value = edited;
            };
            if constexpr (std::is_same_v<T, bool>) {
                ui::toggle(label, edited, [&](const bool&) {
                    commit();
                });
            } else if constexpr (std::is_floating_point_v<T>) {
                float number = static_cast<float>(edited);
                ui::number(label, number, [&] {
                    edited = static_cast<T>(number);
                    commit();
                },
                    {field.speed, field.min, field.max, field.reset});
            } else if constexpr (std::is_integral_v<T>) {
                int number = static_cast<int>(edited);
                ui::integer(label, number, [&] {
                    if (std::in_range<T>(number)) {
                        edited = static_cast<T>(number);
                        commit();
                    }
                },
                    std::max(1, static_cast<int>(field.speed)), static_cast<int>(field.min), static_cast<int>(field.max));
            } else if constexpr (std::is_same_v<T, Vector2>) {
                ui::vec2(label, edited, commit, {field.speed, field.min, field.max, field.reset});
            } else if constexpr (std::is_same_v<T, Vector3> || std::is_same_v<T, Vector4>) {
                if (field.drawer == FieldDrawer::PICKER)
                    ui::color_picker(label, edited, commit);
                else if (field.drawer == FieldDrawer::COLOR)
                    ui::color(label, edited, commit);
                else if constexpr (std::is_same_v<T, Vector3>)
                    ui::vec3(label, edited, commit, {field.speed, field.min, field.max, field.reset});
                else
                    ui::vec4(label, edited, commit, {field.speed, field.min, field.max, field.reset});
            } else if constexpr (std::is_same_v<T, Quaternion>) {
                Vector3 angles = glm::degrees(glm::eulerAngles(edited));
                ui::vec3(label, angles, [&] {
                    edited = Quaternion(glm::radians(angles));
                    commit();
                });
            } else if constexpr (std::is_enum_v<T>) {
                ui::enumeration<T>(label, edited, [&](const T&) {
                    commit();
                });
            } else if constexpr (requires { edited.guid; edited.valid(); }) {
                if (hooks && hooks->edit_reference) {
                    UUID type{};
                    if constexpr (requires { T::type; }) type = T::type;
                    if (hooks->edit_reference(hooks->user, label, edited.guid, type, field.type)) commit();
                } else {
                    ui::label((String(label) + (edited.valid() ? ": Bound" : ": None")).c_str());
                }
            }
        }

        static bool draw(const InspectHooks* hooks, auto visit, bool has_fields)
        {
            FieldInspector inspector{hooks};
            if (has_fields)
                ui::properties([&] {
                    visit(inspector);
                });
            else
                ui::label("No editable properties", ui::StatusRole::Muted);
            return inspector.changed;
        }

        static bool section(CString title, CString icon, auto inspect)
        {
            bool changed = false;
            ui::section(title, icon, [&] {
                changed = inspect();
            });
            return changed;
        }
    };
} // namespace lyra

#endif // LYRA_ENGINE_UISYSTEM_WIDGETS_UI_FIELD_INSPECTOR_H
