# Windowing & Input System

Platform presentation and user input are split into two decoupled subsystems: **Windowing** (`Lyra/Windowing/`) and **InputSystem** (`Lyra/InputSystem/`).

---

## 1. Window System Interface (`Lyra/Windowing/`)

`WindowAPI` (`Lyra/Windowing/WSIAPI.h`) defines a C-style function-pointer interface implemented by backend modules under `Modules/Windowing/`:

- **`Modules/Windowing/Glfw`**: Cross-platform desktop windowing implementation powered by GLFW.
- **`Modules/Windowing/Mock`**: Headless mock backend for CI and non-windowed tests.

### Core Capabilities
- **Monitor & Window Lifecycle**: `list_monitors()`, `create_window(WindowDescriptor)`, `delete_window()`, `show_window()`, `run_in_loop()`.
- **Window State & Geometry**: Position/size getters and setters, focus, alpha/opacity, title, clipboard text, minimized state, and content/framebuffer DPI scales (`get_content_scale()`, `get_framebuffer_scale()`).
- **Cursor & Input Polling**: `set_cursor_mode()`, `set_cursor_pos()`, `get_cursor_pos()`, `bind_window_callback()`, and `query_input_events(window, WindowInputQuery&)`.

---

## 2. Input System (`Lyra/InputSystem/`)

`InputManager` (`Lyra/InputSystem/InputManager.h`) evaluates abstract actions and composite axes from raw `WindowInput` events each frame (driven automatically by `InputLayer`):

```mermaid
flowchart LR
    GLFW["Modules/Windowing/Glfw (WindowAPI)"] -->|"query_input_events()"| Raw["WindowInput"]
    Raw -->|"InputLayer"| Mgr["InputManager"]
    Map["InputMap (ButtonChord / Axis1DComposite / Axis2DComposite)"] --> Mgr
    Filter["InputFilter (Deadzone / Sensitivity)"] --> Mgr
    Mgr --> Queries["is_action_down() / get_axis() / get_axis_2d()"]
```

- **Actions & Chords**:
  - Built-in `InputAction` enums (`MOVE_FORWARD`, `SPRINT`, `JUMP`, `ATTACK`, `LOOK_ACTIVATE`, `CUSTOM_0..CUSTOM_7`), indexed custom actions (`is_custom_action_down()`, etc.), and string-named action aliases (`register_action_alias()`).
  - Supports single `DeviceButton` bindings and multi-key `ButtonChord` bindings with `down`, `pressed`, and `released` edge queries.
- **1D & 2D Composite Axes**:
  - `InputAxis` (`get_axis()`) and `InputAxis2D` (`get_axis_2d()`) backed by `Axis1DComposite` / `Axis2DComposite` (`InputMap.h`) and `InputFilter.h` (deadzones, sensitivity, smoothing).
- **State Management**: `set_default_bindings()`, `clear_all_bindings()`, and partial resets (`reset_mouse()`, `reset_keyboard()`).

---

## 3. Practical Example: Binding Custom Actions & Polling Input

### Configuring Bindings on `InputManager`
```cpp
#include <Lyra/Runtime/Application.h>
#include <Lyra/InputSystem/InputManager.h>

using namespace lyra;

void setup_custom_input(AppContext& ctx)
{
    auto* input = ctx.service<InputManager*>();

    // Register a named alias for a custom action slot
    input->register_action_alias("Dash", InputAction::CUSTOM_0);
    input->bind_action("Dash", ButtonChord::key(KeyButton::KEY_SPACE, ModifierKey::SHIFT));

    // Bind a custom 2D movement axis (arrow keys)
    Axis2DComposite arrows{};
    arrows.up.push_back(ButtonChord::key(KeyButton::KEY_UP));
    arrows.down.push_back(ButtonChord::key(KeyButton::KEY_DOWN));
    arrows.left.push_back(ButtonChord::key(KeyButton::KEY_LEFT));
    arrows.right.push_back(ButtonChord::key(KeyButton::KEY_RIGHT));
    input->bind_custom_axis_2d(0, arrows);
}
```

### Polling Actions & Axes Inside a Gameplay System
```cpp
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

using namespace lyra;

[[lyra::system(UPDATE, group = "Gameplay/Input")]]
void poll_movement(ScriptContext& ctx, TransformLocal& xform)
{
    Vector2 move = ctx.get_axis_2d(InputAxis2D::MOVE);
    float   mult = ctx.is_action_pressed("Dash") ? 3.0f : 1.0f;
    ctx.translate(xform, Vector3(move.x, 0.0f, move.y) * 5.0f * mult * ctx.dt());
}
```
