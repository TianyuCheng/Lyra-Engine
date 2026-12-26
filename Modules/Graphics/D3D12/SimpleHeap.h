#pragma once

#ifndef LYRA_MODULE_GRAPHICS_D3D12_SIMPLE_HEAP_H
#define LYRA_MODULE_GRAPHICS_D3D12_SIMPLE_HEAP_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

template <typename T>
struct Heap
{
    lyra::Vector<T> data = {};
    lyra::uint      tail = 0;

    lyra::uint allocate()
    {
        if (tail >= data.size())
            data.resize(data.size() * 2 + 1);
        return tail++;
    }

    void reset()
    {
        tail = 0;
    }

    void free()
    {
        tail = 0;
        data.clear();
    }

    T& at(lyra::uint i)
    {
        return data.at(i);
    }

    const T& at(lyra::uint i) const
    {
        return data.at(i);
    }
};

#endif // LYRA_MODULE_GRAPHICS_D3D12_SIMPLE_HEAP_H
