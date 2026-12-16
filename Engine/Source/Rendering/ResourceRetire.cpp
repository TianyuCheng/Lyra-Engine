#include <Lyra/Rendering/ResourceRetire.h>

using namespace lyra;

void ResourceRetire::init(uint frames_in_flight)
{
    for_each_queue([frames_in_flight](auto& q) {
        q.init(frames_in_flight);
    });
}

void ResourceRetire::tick()
{
    for_each_queue([](auto& q) {
        q.tick();
    });
}

void ResourceRetire::drain()
{
    for_each_queue([](auto& q) {
        q.drain();
    });
}

bool ResourceRetire::empty() const
{
    bool is_empty = true;
    for_each_queue([&is_empty](const auto& q) {
        is_empty = is_empty && q.empty();
    });
    return is_empty;
}

usize ResourceRetire::size() const
{
    usize total = 0;
    for_each_queue([&total](const auto& q) {
        total += q.size();
    });
    return total;
}
