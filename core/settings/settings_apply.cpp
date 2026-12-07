#include <core/settings/settings_apply.h>
#include <core/rendering/render_view.h>

namespace lumen {

void settings_apply_view(const UserSettings& p_settings, RenderView& r_view)
{
    switch (p_settings.upscale_resolution) {
        case 0: r_view.render_scale = 1.0f; break;
        case 1: r_view.render_scale = 0.667f; break;
        case 2: r_view.render_scale = 0.58f; break;
        case 3: r_view.render_scale = 0.5f; break;
        case 4: r_view.render_scale = 0.333f; break;
    }

    r_view.contrast = 1.0f + ((float)p_settings.contrast - 50.0f) / 100.0f;
}

}
