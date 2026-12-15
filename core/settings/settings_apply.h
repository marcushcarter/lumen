#pragma once
#include <core/settings/user_settings.h>

namespace lumen {

struct RenderView;
namespace drivers { struct DeviceDriverVulkan; }

void settings_detect_support(const drivers::DeviceDriverVulkan& p_dd);
void settings_apply_view(const UserSettings& p_settings, RenderView& r_view);
void settings_apply_dev(bool p_dev, RenderView& r_view);

}
