# Scene Architecture

The **Scene Subsystem** (`Lyra/Scene/`) implements a hybrid architecture combining an entity-component system (ECS) with an auxiliary hierarchical scene graph.

While pure ECS flat-pools maximize cache locality for parallel data processing, 3D rendering and gameplay require hierarchical scene graphs for parent-child spatial attachment, relative motion, and recursive transform evaluation. Lyra bridges both worlds by pairing [EnTT](https://github.com/skypjack/entt) with an incremental `SceneTree`.

## Core Components of the Hierarchy

### `World` and `SceneNode`
The `World` struct (`Lyra/Scene/World.h`) owns the central ECS `Registry` (`entt::registry`) and exposes convenience helpers for entity creation, component attachment, parenting, transform manipulation, and recursive destruction (`destroy_tree()`).

Entities are referenced through `SceneNode` (`Lyra/Scene/SceneNode.h`), a lightweight wrapper around `Entity` that implicitly converts to `Entity`:

```cpp
World world;
Entity cam_entity = world.create("MainCamera"); // attaches TransformLocal, TransformWorld, NodeName
SceneNode node(cam_entity);
world.add_component<Camera>(node);
```

Entities tagged with `DontDestroyOnLoad` are preserved across `LoadMode::SINGLE` scene transitions.

### `SceneTree`
`SceneTree` (`Lyra/Scene/SceneTree.h`) is an auxiliary data structure that maintains parent-child relationships using an index-based tree:

```cpp
struct Node
{
    Entity    entity;
    NodeIndex parent       = INVALID_NODE;
    NodeIndex first_child  = INVALID_NODE;
    NodeIndex next_sibling = INVALID_NODE;
    uint      depth        = 0;
};
```

Instead of requiring manual tree management, `SceneTree` listens to EnTT component signals (`TransformLocal`, `Parent`) to keep the hierarchy synchronized with entity creations, destructions, and parenting changes.

### Transform Propagation
Transform evaluations are split into two components (`Lyra/Components/Transform.h`):

- **`TransformLocal`**: Defines local position (`Vector3`), scale (`Vector3`), and rotation (`Quaternion`). Includes dirty flags (`TransformFlag::LOCAL_DIRTY`, `TransformFlag::WORLD_DIRTY`).
- **`TransformWorld`**: Contains the evaluated $4 \times 4$ transformation matrix (`Matrix4x4 xform`).

During the scene update phase, `SceneTree::update()` traverses nodes from roots to children, propagating parent matrices downward to compute final world matrices:

$$\mathbf{M}_{\text{world}} = \mathbf{M}_{\text{parent}} \times \mathbf{M}_{\text{local}}$$

```mermaid
flowchart LR
    World["World (EnTT Registry)"] -->|"EnTT Signals (create/destroy/parent)"| Tree["SceneTree (Root-to-Child Order)"]
    Tree -->|"SceneTree::update()"| Xform["TransformLocal -> TransformWorld Propagation"]
    Xform --> Render["RenderWorld::extract_scene()"]
```

## Built-In Components (`Lyra/Components/`)

Scene components live under `Lyra/Components/` and are decoupled from `SceneTree` internals:

### `Camera` (`Lyra/Components/Camera.h`)
Encapsulates view, projection, exposure, and camera controller components:
- **`Camera`**: Perspective (`fov`) and orthographic (`size`) projection modes, `aspect`, `near_plane`, `far_plane`, `priority`, and `active`. Produces projection matrices adapted to Lyra's reversed-Z $[0, 1]$ depth convention.
- **`CameraExposure`**: Manual photographic (aperture, shutter speed, ISO), EV compensation, or GPU histogram auto-exposure.
- **`FlyCamera` & `OrbitCamera`**: Built-in camera controller components driven by `Modules/Scripting/CameraControl`.

### Lighting (`Lyra/Components/Light.h`, `Lyra/Components/Sun.h`)
Illumination sources are split into dedicated ECS components:
- **`DirectionalLight` & `Sun`**: Global directional light / atmospheric sun with direction, color, and illuminance (lux).
- **`PointLight`**: Omnidirectional light with `color`, `falloff` (range in meters), and `intensity` (candela).
- **`SpotLight`**: Cone-restricted light with `direction`, `angle`, `falloff`, and `intensity`.
- **`SkyLight`**: Environment ambient lighting with `intensity`, `color`, and 9-band spherical harmonics (`sh9`).

### `Mesh` & `SkinnedMesh` (`Lyra/Components/Mesh.h`, `Lyra/Components/SkinnedMesh.h`)
Binds rendering assets to scene nodes:
- References `AssetHandle<MeshAsset>` and material asset references.
- `SkinnedMesh` pairs with `Animator` and `AnimationSystem` (`Lyra/Scene/AnimationSystem.h`) for skeletal pose evaluation (`evaluate_bind_pose`, `evaluate_animation_clip`, `update_skinned_animations`).

### Additional Built-In Components
- **Simulation**: `Physics` (`Lyra/Components/Physics.h`), `Audio` (`Lyra/Components/Audio.h`).
- **Environment & Volume**: `Cloudscape.h`, `Water.h`, `SDFVolume.h`, `VolumeMedium.h`, `GaussianSplat.h`.

## Spatial Partitioning (`OctTree` & `QuadTree`)

`Lyra/Scene/OctTree.h` and `Lyra/Scene/QuadTree.h` provide spatial acceleration structures for broad-phase scene queries, culling, and editor picking.

## Scene Management (`SceneManager`)

The `SceneManager` (`Lyra/Scene/SceneManager.h`) handles loading, instantiating, and transitioning scenes:

### Loading Modes & Templates
- **`LoadMode::SINGLE`**: Clears all entities without `DontDestroyOnLoad` in the current `World` and activates the newly loaded scene.
- **`LoadMode::ADDITIVE`**: Spawns entities from the scene file into the existing world without clearing current entities.
- **`SceneTemplate`**: Standard scene authoring templates (`EMPTY`, `DEFAULT_3D`).

### Instantiating Prefabs and Models
Models imported from formats like glTF contain internal hierarchies. `SceneManager::spawn_model()` unpacks `ModelAsset` hierarchies into corresponding `SceneNode` entities, recreating node transforms, meshes, and material assignments under a specified parent node.

## Practical Example: Constructing a Scene Hierarchy

The following example creates a parent rig, attaches child camera and point-light entities using `World` helpers, transforms local coordinates, and evaluates the world hierarchy:

```cpp
#include <Lyra/Scene/World.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>

using namespace lyra;

void construct_scene()
{
    World     world;
    SceneTree tree(world);

    // 1. Create parent scene node (automatically gets TransformLocal + TransformWorld)
    SceneNode root = world.create("RigRoot");
    world.translate(root, Vector3(0.0f, 1.0f, 0.0f));

    // 2. Create child camera node
    SceneNode camera_node = world.create("MainCamera");
    world.add_child(root, camera_node);
    world.translate(camera_node, Vector3(0.0f, 2.0f, -5.0f));

    auto& cam      = world.add_component<Camera>(camera_node);
    cam.fov        = 60.0f;
    cam.near_plane = 0.1f;
    cam.far_plane  = 1000.0f;

    // 3. Create child point light node
    SceneNode light_node = world.create("KeyLight");
    world.add_child(root, light_node);
    world.translate(light_node, Vector3(2.0f, 3.0f, 0.0f));

    auto& light     = world.add_component<PointLight>(light_node);
    light.color     = Vector3(1.0f, 0.9f, 0.7f);
    light.falloff   = 15.0f;
    light.intensity = 500.0f;

    // 4. Propagate parent -> child world matrices
    tree.update();

    // Query evaluated world matrix of the camera
    const auto& cam_world     = world.get_component<TransformWorld>(camera_node);
    Vector3     final_cam_pos = Vector3(cam_world.xform[3]);
    (void)final_cam_pos;
}
```
