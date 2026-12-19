#pragma once

namespace hh {

struct ProfilingSettings
{
    bool gpu = false;

    bool gpu_on() const { return gpu; }
};

}
