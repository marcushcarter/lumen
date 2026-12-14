#pragma once
#include <cstdint>

namespace lumen::drivers {

struct CursorLockWin32
{
    long anchor_x = 0;
    long anchor_y = 0;
    bool active = false;

    static void on_raw_input(int64_t p_lparam);

    void _clip();
    void begin();
    void begin_at(float p_client_x, float p_client_y);
    void end(float p_offset_x = 0.0f, float p_offset_y = 0.0f);
    void take_delta(float& r_dx, float& r_dy);
};

}
