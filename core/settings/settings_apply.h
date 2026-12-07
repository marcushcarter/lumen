#pragma once
#include <core/settings/user_settings.h>

namespace lumen {

struct RenderView;

void settings_apply_view(const UserSettings& p_settings, RenderView& r_view);

}
