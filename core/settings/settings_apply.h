#pragma once
#include <core/settings/user_settings.h>

namespace lumen {

struct RenderView;
struct SceneRenderPath;
namespace drivers { struct DeviceDriverVulkan; }

void settings_detect_support(const drivers::DeviceDriverVulkan& p_dd);
void settings_apply_view(const UserSettings& p_settings, RenderView& r_view);
void settings_apply_path(const UserSettings& p_settings, SceneRenderPath& r_path);
void settings_apply_dev(bool p_dev, RenderView& r_view, SceneRenderPath* r_path);

}
