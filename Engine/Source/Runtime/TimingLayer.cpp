#include <Lyra/Runtime/TimingLayer.h>

using namespace lyra;

TimingLayer::TimingLayer()
{
    start_time      = std::chrono::high_resolution_clock::now();
    last_frame_time = start_time;
}

void TimingLayer::bind(Application& app)
{
    // add frame time context to services
    app.get_services().add<FrameTimeContext*>(&clock);

    // update timing before everything else
    app.bind<AppEvent::UPDATE_PRE, &TimingLayer::update>(*this);
}

void TimingLayer::step(float fixed_dt)
{
    if (clock.paused && fixed_dt > 0.0f) {
        pending_step = fixed_dt;
    }
}

void TimingLayer::update(AppContext&)
{
    auto now = std::chrono::high_resolution_clock::now();

    // calculate actual delta time
    std::chrono::duration<float> delta = now - last_frame_time;

    last_frame_time = now;
    clock.frame_index += 1;

    if (clock.paused) {
        if (pending_step > 0.0f) {
            clock.delta_time = pending_step * clock.time_scale;
            clock.total_time += clock.delta_time;
            pending_step = 0.0f;
        } else {
            clock.delta_time = 0.0f;
        }
    } else {
        clock.delta_time = delta.count() * clock.time_scale;
        clock.total_time += clock.delta_time;
    }
}
