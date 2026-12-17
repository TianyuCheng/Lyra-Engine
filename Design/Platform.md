# Windowing & Input System

Platform presentation and user input are split into two decoupled subsystems: **Windowing** (`Lyra/Windowing/`) and **InputSystem** (`Lyra/InputSystem/`).

---

## 1. Window System Interface (`Lyra/Windowing/`)

`WindowAPI` (`Lyra/Windowing/WSIAPI.h`) defines a C-style function-pointer interface implemented by `Modules/Windowing/Glfw`:

- **Monitor & Window Lifecycle**: `list_monitors()`, `create_window(WindowDescriptor)`, `delete_window()`, `show_window()`, `run_in_loop()`.
- **Window State & Geometry**: Position/size getters and setters, focus, alpha/opacity, title, clipboard text, minimized state, and content/framebuffer DPI scales (`get_content_scale()`, `get_framebuffer_scale()`).
- **Cursor & Input Polling**: `set_cursor_mode()`, `set_cursor_pos()`, `get_cursor_pos()`, `bind_window_callback()`, and `query_input_events(window, WindowInputQuery&)`.

---

## 2. Input System (`Lyra/InputSystem/`)

`InputManager` (`Lyra/InputSystem/InputManager.h`) evaluates abstract actions and composite axes from raw `WindowInput` events each frame (driven by `InputLayer`):

```mermaid
flowchart LR
    GLFW["Modules/Windowing/Glfw (WindowAPI)"] -->|"query_input_events()"| Raw["WindowInput"]
    Raw -->|"InputLayer"| Mgr["InputManager"]
    Map["InputMap (ButtonChord / Axis1DComposite / Axis2DComposite)"] --> Mgr
    Filter["InputFilter (Deadzone / Sensitivity)"] --> Mgr
    Mgr --> Queries["is_action_down() / get_axis() / get_axis_2d()"]
```

- **Actions & Chords**:
  - Built-in `InputAction` enums, indexed custom actions (`is_custom_action_down()`, etc.), and string-named action aliases (`register_action_alias()`).
  - Supports single `DeviceButton` bindings and multi-key `ButtonChord` bindings with `down`, `pressed`, and `released` edge queries.
- **1D & 2D Composite Axes**:
  - `InputAxis` (`get_axis()`) and `InputAxis2D` (`get_axis_2d()`) backed by `Axis1DComposite` / `Axis2DComposite` (`InputMap.h`) and `InputFilter.h` (deadzones, sensitivity, smoothing).
- **State Management**: `set_default_bindings()`, `clear_all_bindings()`, and partial resets (`reset_mouse()`, `reset_keyboard()`).
