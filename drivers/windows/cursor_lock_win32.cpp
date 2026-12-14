#include <drivers/windows/cursor_lock_win32.h>
#include <windows.h>

namespace lumen::drivers {

static constexpr USHORT HID_USAGE_PAGE_GENERIC = 0x01;
static constexpr USHORT HID_USAGE_GENERIC_MOUSE = 0x02;

static bool g_registered = false;
static long g_raw_dx = 0;
static long g_raw_dy = 0;

static void _register()
{
    if (g_registered) return;
    RAWINPUTDEVICE device{};
    device.usUsagePage = HID_USAGE_PAGE_GENERIC;
    device.usUsage = HID_USAGE_GENERIC_MOUSE;
    g_registered = RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
}

void CursorLockWin32::on_raw_input(int64_t p_lparam)
{
    RAWINPUT raw{};
    UINT size = sizeof(raw);
    if (GetRawInputData((HRAWINPUT)p_lparam, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
    if (raw.header.dwType != RIM_TYPEMOUSE || (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) return;
    g_raw_dx += raw.data.mouse.lLastX;
    g_raw_dy += raw.data.mouse.lLastY;
}

void CursorLockWin32::_clip()
{
    _register();
    g_raw_dx = 0;
    g_raw_dy = 0;
    const RECT r{ anchor_x, anchor_y, anchor_x + 1, anchor_y + 1 };
    ClipCursor(&r);
    active = true;
}

void CursorLockWin32::begin()
{
    POINT p{};
    GetCursorPos(&p);
    anchor_x = p.x;
    anchor_y = p.y;
    _clip();
}

void CursorLockWin32::begin_at(float p_client_x, float p_client_y)
{
    POINT p{ (LONG)p_client_x, (LONG)p_client_y };
    if (HWND window = GetActiveWindow()) ClientToScreen(window, &p);
    SetCursorPos((int)p.x, (int)p.y);
    anchor_x = p.x;
    anchor_y = p.y;
    _clip();
}

void CursorLockWin32::end(float p_offset_x, float p_offset_y)
{
    if (!active) return;
    ClipCursor(nullptr);
    if (p_offset_x != 0.0f || p_offset_y != 0.0f) SetCursorPos((int)(anchor_x + (long)p_offset_x), (int)(anchor_y + (long)p_offset_y));
    active = false;
}

void CursorLockWin32::take_delta(float& r_dx, float& r_dy)
{
    r_dx = 0.0f;
    r_dy = 0.0f;
    if (!active) return;
    const RECT r{ anchor_x, anchor_y, anchor_x + 1, anchor_y + 1 };
    ClipCursor(&r);
    r_dx = (float)g_raw_dx;
    r_dy = (float)g_raw_dy;
    g_raw_dx = 0;
    g_raw_dy = 0;
}

}
