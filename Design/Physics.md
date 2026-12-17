# Physics System

The **Physics Subsystem** (`Lyra/Physics/`) provides a plugin-based rigid-body simulation and spatial query abstraction decoupled from concrete physics engines.

---

## 1. Plugin Interface (`PhysicsAPI`)

`PhysicsAPI` (`Lyra/Physics/PhysicsAPI.h`) defines a C-ABI-style function pointer table implemented by backend modules under `Modules/Physics/`:

- **`Modules/Physics/Jolt`**: Production backend powered by Jolt Physics, integrated with `JobScheduler` for multithreaded simulation stepping.
- **`Modules/Physics/Mock`**: Headless mock backend for unit tests and builds without physics simulation.

### Core Capabilities
- **World Lifecycle & Stepping**: `create_world()`, `delete_world()`, and `step_simulation(world, delta_time, collision_steps, scheduler)`.
- **Materials**: `create_material()`, `release_material()` (`PhysicsMaterialDescriptor` for friction, restitution).
- **Collision Shapes**: `create_box_shape()`, `create_sphere_shape()`, `create_capsule_shape()`, `create_cylinder_shape()`, `create_convex_hull_shape()`, `create_triangle_mesh_shape()`, `create_compound_shape()`, and `release_shape()`.
- **Rigid Bodies**: `create_body()`, `delete_body()`, transform sync (`set_transform()`, `get_transform()`), `MotionType` control, forces/impulses (`add_force()`, `add_impulse()`), linear/angular velocities, and activation state.

---

## 2. ECS Integration & Queries

- **Components (`Lyra/Components/Physics.h`)**: Attaches rigid-body and collider descriptors to `World` entities, synchronized with `TransformLocal` / `TransformWorld`.
- **Collision Layers (`Lyra/Physics/PhysicsLayers.h`)**: Defines broadphase/object layer filtering bitmasks.
- **Spatial Queries (`Lyra/Physics/PhysicsQueries.h`)**: Raycasts, shape casts, and overlap queries against the active `PhysicsWorldHandle`.
- **Events (`Lyra/Physics/PhysicsEvents.h`)**: Contact added/persisted/removed and trigger events collected during simulation steps.
