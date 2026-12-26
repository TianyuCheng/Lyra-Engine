# Physics System

The **Physics Subsystem** (`Lyra/Physics/`) provides a plugin-based rigid-body simulation, kinematic character controller, and spatial query abstraction decoupled from concrete physics engines.

---

## 1. Plugin Interface (`PhysicsAPI`)

`PhysicsAPI` (`Lyra/Physics/PhysicsAPI.h`) defines a C-style function-pointer table implemented by backend modules under `Modules/Physics/`:

- **`Modules/Physics/Jolt`**: Production backend powered by Jolt Physics, integrated with `JobScheduler` for multithreaded simulation stepping.
- **`Modules/Physics/Mock`**: Headless mock backend for unit tests and builds without physics simulation.

### Core Capabilities
- **World Lifecycle & Stepping**: `create_world()`, `delete_world()`, and `step_simulation(world, delta_time, collision_steps, scheduler)`.
- **Materials**: `create_material()`, `release_material()` (`PhysicsMaterialDescriptor` for static/dynamic friction, restitution, and combine modes).
- **Collision Shapes**: `create_box_shape()`, `create_sphere_shape()`, `create_capsule_shape()`, `create_cylinder_shape()`, `create_convex_hull_shape()`, `create_triangle_mesh_shape()`, `create_compound_shape()`, and `release_shape()`.
- **Rigid Bodies & Characters**: `create_body()`, `delete_body()`, transform sync (`set_transform()`, `get_transform()`), `MotionType` control (`Static`, `Kinematic`, `Dynamic`), forces/impulses (`add_force()`, `add_impulse()`), linear/angular velocities, activation state, and virtual character controllers (`PhysicsCharacter`).

---

## 2. High-Level C++ Wrappers (`Lyra/Physics/PhysicsTypes.h`)

Application and gameplay code typically interacts through ergonomic wrappers rather than raw `PhysicsAPI` pointers:
- **`Physics`**: Global coordinator (`Physics::init(PhysicsBackend::Jolt)`, `Physics::shutdown()`, `Physics::set_active_world()`).
- **`PhysicsWorld`**: `create()`, `step()`, `create_body()`, `create_material()`, `create_character()`, spatial queries (`raycast()`, `raycast_all()`, `sweep()`, `overlap_sphere()`, `overlap_box()`), `fetch_contact_events()`, `fetch_trigger_events()`, and `extract_debug_lines()`.
- **`PhysicsShape`**, **`PhysicsBody`**, **`PhysicsMaterial`**, **`PhysicsCharacter`**: Typed handle wrappers with fluent manipulation methods.

---

## 3. ECS Integration & Queries

- **Components (`Lyra/Components/Physics.h`)**: Attaches rigid-body and collider descriptors to `World` entities, synchronized with `TransformLocal` / `TransformWorld`.
- **Collision Layers (`Lyra/Physics/PhysicsLayers.h`)**: Defines broadphase/object layer filtering bitmasks.
- **Spatial Queries (`Lyra/Physics/PhysicsQueries.h`)**: `RaycastQuery`, `ShapeSweepQuery`, `OverlapSphereQuery`, and `OverlapBoxQuery`.
- **Events (`Lyra/Physics/PhysicsEvents.h`)**: `ContactEvent` (added/persisted/removed) and `TriggerEvent` records collected during simulation steps.

---

## 4. Practical Example: Stepping a World & Running a Raycast

```cpp
#include <Lyra/Physics/PhysicsTypes.h>
#include <Lyra/Physics/PhysicsDescs.h>
#include <Lyra/Physics/PhysicsQueries.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

void physics_example()
{
    if (auto res = Physics::init(PhysicsBackend::Jolt); !res) {
        spdlog::error("Physics init failed: {}", res.error());
        return;
    }

    PhysicsWorld world = PhysicsWorld::create(PhysicsWorldDescriptor{
        .gravity = Vector3(0.0f, -9.81f, 0.0f),
    });

    // 1. Static ground plane (box half-extents: 20 x 0.5 x 20)
    PhysicsShape floor_shape = PhysicsShape::create_box(Vector3(20.0f, 0.5f, 20.0f));
    PhysicsBody  floor_body  = world.create_body(RigidBodyDescriptor{
         .motion_type = MotionType::Static,
         .shape       = floor_shape,
         .position    = Vector3(0.0f, -0.5f, 0.0f),
    });

    // 2. Dynamic falling sphere
    PhysicsShape ball_shape = PhysicsShape::create_sphere(0.5f);
    PhysicsBody  ball_body  = world.create_body(RigidBodyDescriptor{
         .motion_type = MotionType::Dynamic,
         .shape       = ball_shape,
         .position    = Vector3(0.0f, 5.0f, 0.0f),
         .mass        = 2.0f,
    });

    // 3. Step simulation at 60 Hz
    for (int i = 0; i < 60; ++i) {
        world.step(1.0f / 60.0f);
    }

    // 4. Cast a ray downward from above the origin
    RaycastQuery ray{
        .origin       = Vector3(0.0f, 10.0f, 0.0f),
        .direction    = Vector3(0.0f, -1.0f, 0.0f),
        .max_distance = 50.0f,
    };
    if (auto hit = world.raycast(ray)) {
        spdlog::info("Hit at y={:.2f} (distance={:.2f})", hit->position.y, hit->distance);
    }

    ball_body.destroy();
    floor_body.destroy();
    ball_shape.destroy();
    floor_shape.destroy();
    world.destroy();
    Physics::shutdown();
}
```
