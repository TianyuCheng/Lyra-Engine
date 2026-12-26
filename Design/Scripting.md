# Scripting System

The **Scripting System** (`Lyra/Scripting/`) implements high-performance, native C++ ECS systems loaded dynamically through module boundaries. Instead of embedding an interpreted language with language-boundary marshalling and garbage collection overhead, Lyra executes compiled C++ systems against an [EnTT](https://github.com/skypjack/entt)-backed entity-component system.

## Module Interface (`ScriptAPI`)

Script modules export `ScriptAPI` (`Lyra/Scripting/ScriptTypes.h`), defining systems, reflected component inspectors, and parameters:

```cpp
struct ScriptAPI
{
    CString (*get_api_name)()                                   = nullptr;
    uint (*get_scripts)(ScriptDescriptor* out)                  = nullptr;
    void (*run)(ScriptID id, ScriptContext& ctx)                = nullptr;
    uint (*get_params)(ScriptID id, ScriptFieldDescriptor* out) = nullptr;
    uint (*get_components)(ComponentDescriptor* out)            = nullptr;
};
```

### System Metadata (`ScriptDescriptor`)
Systems declare execution metadata at registration:
- **`name`**: Unique system name (hashed into a 64-bit `ScriptID`).
- **`group`**: Hierarchical category path (e.g., `"Gameplay/Camera"`).
- **`stage`**: Pipeline stage when the system executes (`AppEvent::UPDATE`, `AppEvent::UPDATE_FIXED`, `AppEvent::UPDATE_PRE`, `AppEvent::UPDATE_POST`, etc.).
- **`flags`**: Execution flags, such as `ScriptFlag::RUN_IN_EDITOR` to permit execution while `SimulationState::EDIT` is active.
- **`queries`**: Component dependency declarations inferred from the function signature.

## Build System & Code Generation (`lyra-bindgen`)

Manually writing `ScriptAPI` dispatch tables, system reflection, and inspector widgets is tedious and error-prone. Lyra automates this through the `lyra-bindgen` tool (`Tools/BindGen/`) and CMake helpers (`lyra_project()` for external projects, `lyra_bindgen()` for in-tree modules).

### Supported C++ Attributes

| Attribute | Target | Purpose |
| :--- | :--- | :--- |
| `[[lyra::component("DisplayName", category = "...", icon = "...")]]` | `struct` | Registers a reflected ECS component and generates a `lyra::ui` inspector. |
| `[[lyra::system(STAGE, group = "...", run_in_editor)]]` | Free function | Registers an ECS system at `AppEvent::<STAGE>` (e.g., `UPDATE`, `UPDATE_FIXED`). |
| `[[lyra::label("Text")]]` | Field | Custom inspector display label. |
| `[[lyra::range(min, max)]]` | Field | Numeric slider/drag clamp bounds. |
| `[[lyra::speed(step)]]` | Field | Drag speed step in the inspector. |
| `[[lyra::edit(euler, ...)]]` | Field | Specialized editor drawer (e.g., Euler angles for `Quaternion`). |
| `[[lyra::condition("expr")]]` | Field | Conditional visibility based on sibling fields. |
| `[[lyra::tooltip("Text")]]` | Struct / Field | Hover tooltip shown in the inspector. |
| `[[lyra::hidden]]` | Field | Excludes runtime-only state from the inspector. |

### Workflow
1. **Source Attributes**: Annotate C++ structs with `[[lyra::component(...)]]` and functions with `[[lyra::system(...)]]`.
2. **Build-Time Code Generation**: CMake triggers `lyra-bindgen` on the specified headers and source files before compiling the target.
3. **Generated Artifacts**: The tool outputs `<MODULE>.gen.cpp`, which automatically generates:
   - System execution wrappers (injecting component references directly via `ctx.each<...>()` when components appear in the function signature).
   - Component reflection descriptors and `lyra::ui` inspector widgets (`inspect`).
   - Static `script_descriptors` and `component_descriptors` tables.
   - `create_script_api() -> ScriptAPI` and automatic static registration with `ScriptRegistry` via `ScriptAutoRegistrar`.

### CMake Configuration

#### External User Projects (`lyra_project`)
User projects consuming the installed SDK use `lyra_project()` from `LyraBindGen.cmake` (see [Projects & `lyra` CLI](Projects.md)):

```cmake
find_package(Lyra-Engine REQUIRED)

lyra_project(MyGame
    HEADERS
        Source/PlayerController.h
    SOURCES
        Source/PlayerSystems.cpp
)
```

`lyra edit` and `lyra play` automatically discover and load the compiled shared library from `Build/`, registering its components and systems inside a scoped `ScriptRegistry` token.

#### In-Tree Engine Modules (`lyra_module` + `lyra_bindgen`)
Built-in modules inside the `Lyra-Engine` repository use `lyra_module()` and `lyra_bindgen()`:

```cmake
lyra_module(camera-control OBJECT)

lyra_bindgen(camera-control
    MODULE CameraControl
    SOURCES
        CameraControl.cpp
)
```

## Execution Facade (`ScriptContext`)

Systems receive a `ScriptContext` facade (`Lyra/Scripting/ScriptContext.h`) rather than raw `World&` or `Registry&` references. This prevents unchecked structural mutations during iteration and provides per-frame utilities:

- **Frame Timing**: `ctx.dt()` and `ctx.time()`.
- **Input State**: Key/mouse edges (`ctx.is_key_down()`, `ctx.is_key_pressed()`, `ctx.mouse_delta()`) and mapped actions/axes (`ctx.is_action_down()`, `ctx.get_axis()`, `ctx.get_axis_2d()`).
- **Scratch Memory**: `ctx.scratch()` provides a per-frame `MemoryArena` reset automatically each frame.
- **Transform Manipulation**: `ctx.translate()`, `ctx.rotate()`, and `ctx.scale()` (automatically marking `TransformFlag::LOCAL_DIRTY`).
- **Component Lookup**: `ctx.get<T>(node)`, `ctx.try_get<T>(node)`, `ctx.has<T...>(node)`.

### Entity Iteration & Queries

Systems can either let `lyra-bindgen` inject per-entity components in the function signature, or iterate manually through `ctx`:

#### Signature-Injected Systems (Recommended)
When a `[[lyra::system]]` function accepts component references after `ScriptContext&`, `lyra-bindgen` generates the `ctx.each<...>()` loop automatically (see `Modules/Scripting/CameraControl/CameraControl.cpp`):

```cpp
[[lyra::system(UPDATE, group = "Gameplay/Motion")]]
void integrate_velocity(ScriptContext& ctx, TransformLocal& transform, const Velocity& velocity)
{
    ctx.translate(transform, velocity.direction * velocity.speed * ctx.dt());
}
```

#### Explicit `ctx.each()` and `ctx.query()`
For systems that need multiple queries or custom loop logic, accept only `ScriptContext&` and call `ctx.each<...>()` or `ctx.query<...>()`:

```cpp
// Batched each() iteration (automatically excludes Disabled<T> components)
ctx.each<TransformLocal, Velocity>([&](SceneNode node, TransformLocal& t, Velocity& v) {
    ctx.translate(t, v.direction * v.speed * ctx.dt());
});

// Range-based structured binding query
for (auto [node, t, v] : ctx.query<TransformLocal, Velocity>()) {
    ctx.translate(t, v.direction * v.speed * ctx.dt());
}
```

### Automatic `Disabled<T>` Filtering
Components can be temporarily disabled without removing them by attaching `Disabled<T>`. `ctx.each()` checks active `Disabled<T>` storage and automatically excludes disabled entities via `entt::exclude`.

### Deferred Entity Commands (`ScriptCommandQueue`)
Structural operations during iteration are queued via `ScriptContext` and flushed by `ScriptLayer` at safe synchronization points:

```cpp
// Queued structural commands execute on flush() without invalidating iterators
ctx.create([](SceneNode new_node) {
    // Invoked on flush once World::create() has allocated new_node
});

ctx.add_component<Velocity>(node, Vector3(0.0f, 0.0f, 1.0f), 10.0f);
ctx.remove_component<Velocity>(node);
ctx.destroy(node);
```

## Component Reflection & Inspector

Script modules expose custom components to the editor via `ComponentDescriptor` (`Lyra/Scripting/ScriptTypes.h`):

```cpp
struct ComponentDescriptor
{
    CString name                                        = nullptr;
    CString category                                    = nullptr;
    CString icon                                        = nullptr;
    bool (*has_component)(World& world, SceneNode node) = nullptr;
    void (*inspect)(World& world, SceneNode node)       = nullptr;
};
```

When an entity is selected in `lyra-editor`, `inspect` draws `lyra::ui` property widgets for editing component fields live.

## Step-by-Step Tutorial: Writing a Gameplay Component & System

### Step 1: Define Reflected Components (`Source/Player.h`)
```cpp
#pragma once

#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities.hpp>

namespace lyra
{
    struct [[lyra::component("Player Controller", category = "Gameplay")]] PlayerController
    {
        [[lyra::range(1.0f, 20.0f), lyra::label("Move Speed")]]
        float move_speed = 5.0f;

        [[lyra::range(0.1f, 2.0f), lyra::label("Fire Cooldown (s)")]]
        float fire_cooldown = 0.5f;

        [[lyra::hidden]]
        float last_fire_time = 0.0f;
    };

    struct [[lyra::component("Boost Tag", category = "Gameplay")]] BoostActive
    {
        float remaining = 2.0f;
    };
} // namespace lyra
```

### Step 2: Implement Systems (`Source/PlayerSystems.cpp`)
```cpp
#include "Player.h"

using namespace lyra;

// Signature-injected system: lyra-bindgen iterates every entity with PlayerController + TransformLocal
[[lyra::system(UPDATE, group = "Gameplay/Player")]]
void update_players(ScriptContext& ctx, SceneNode node, PlayerController& player, TransformLocal& xform)
{
    Vector2 move_axis = ctx.get_axis_2d(InputAxis2D::MOVE);
    Vector3 movement  = Vector3(move_axis.x, 0.0f, move_axis.y) * player.move_speed * ctx.dt();
    ctx.translate(xform, movement);

    // Trigger a temporary boost component via deferred command queue
    if (ctx.is_action_pressed(InputAction::SPRINT) && !ctx.has<BoostActive>(node)) {
        ctx.add_component<BoostActive>(node, BoostActive{.remaining = 2.0f});
    }
}

[[lyra::system(UPDATE, group = "Gameplay/Player")]]
void update_boosts(ScriptContext& ctx, SceneNode node, BoostActive& boost)
{
    boost.remaining -= ctx.dt();
    if (boost.remaining <= 0.0f) {
        ctx.remove_component<BoostActive>(node);
    }
}
```

### Step 3: Register in `CMakeLists.txt` and Run
```cmake
find_package(Lyra-Engine REQUIRED)

lyra_project(MyGame
    HEADERS Source/Player.h
    SOURCES Source/PlayerSystems.cpp
)
```

Build the plugin and launch `lyra edit -p .` or `lyra play -p .`. `Player Controller` appears in the Inspector with sliders for `Move Speed` and `Fire Cooldown (s)`, while `last_fire_time` stays hidden.
