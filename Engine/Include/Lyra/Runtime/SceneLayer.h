#pragma once

#ifndef LYRA_ENGINE_RUNTIME_SCENE_LAYER_H
#define LYRA_ENGINE_RUNTIME_SCENE_LAYER_H

#include <Lyra/Scene/World.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Scene/SceneManager.h>

// local import
#include <Lyra/Runtime/AppTypes.h>
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    /**
     * @brief The SceneLayer struct manages the ECS world, scene tree, and scene manager.
     */
    struct SceneLayer
    {
    public:
        /**
         * @brief Default constructor for SceneLayer.
         */
        SceneLayer();

        /**
         * @brief Register the World, SceneTree, and SceneManager to the services.
         */
        void bind(Application& app);

        /**
         * @brief Main update loop for the scene.
         */
        void update(AppContext&);

        /**
         * @brief Access the SceneManager instance.
         */
        FORCE_INLINE auto get_manager() -> SceneManager& { return *scene_manager; }
        FORCE_INLINE auto get_manager() const -> const SceneManager& { return *scene_manager; }

        /**
         * @brief Access the World instance.
         */
        FORCE_INLINE World& get_world() { return world; }
        FORCE_INLINE auto   get_world() const -> const World& { return world; }

        /**
         * @brief Access the SceneTree instance.
         */
        FORCE_INLINE auto get_hierarchy() -> SceneTree& { return hierarchy; }
        FORCE_INLINE auto get_hierarchy() const -> const SceneTree& { return hierarchy; }

    private:
        World             world;         ///< The ECS world instance.
        SceneTree         hierarchy;     ///< The scene graph hierarchy for the world.
        Own<SceneManager> scene_manager; ///< The scene manager instance.
    };

} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_SCENE_LAYER_H
