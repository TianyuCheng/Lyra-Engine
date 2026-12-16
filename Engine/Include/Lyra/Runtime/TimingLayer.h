#pragma once

#ifndef LYRA_ENGINE_RUNTIME_TIMING_LAYER_H
#define LYRA_ENGINE_RUNTIME_TIMING_LAYER_H

// local imports
#include <Lyra/Utilities/Time.h>
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    /**
     * @brief TimingLayer handles the high-resolution timing of the application.
     */
    struct TimingLayer
    {
    public:
        /**
         * @brief Default constructor that initializes the high-resolution clock.
         */
        TimingLayer();

        /**
         * @brief Register the FrameTimeContext to the services and bind its update event.
         */
        void bind(Application& app);

        /**
         * @brief Main update loop for calculating delta time and total time.
         */
        void update(AppContext& context);

        /**
         * @brief Pause the application's clock.
         */
        void pause() { clock.paused = true; }
        /**
         * @brief Resume the application's clock.
         */
        void resume() { clock.paused = false; }
        /**
         * @brief Set the time scale for the application.
         */
        void set_time_scale(float scale) { clock.time_scale = scale; }

        /**
         * @brief Queue a single fixed-dt step while the clock is paused.
         */
        void step(float fixed_dt = 1.0f / 60.0f);

    private:
        FrameTimeContext                               clock;               ///< The timing state of the application.
        std::chrono::high_resolution_clock::time_point start_time;          ///< Time when the application started.
        std::chrono::high_resolution_clock::time_point last_frame_time;     ///< Time of the previous frame update.
        float                                          pending_step = 0.0f; ///< Queued single-step delta when paused.
    };

} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_TIMING_LAYER_H
