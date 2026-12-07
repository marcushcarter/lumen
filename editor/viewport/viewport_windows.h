#pragma once
#include <core/settings/user_settings.h>

namespace lumen {

struct EditorContext;

struct ViewportWindow
{
    const char* name;
    void (*draw)(EditorContext& ctx);
    bool open = false;
};

UserSettings& editor_game_settings();
void viewport_window_toggle(const char* p_name);
void viewport_windows_draw(EditorContext& ctx);

}
