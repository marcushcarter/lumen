#include <editor/application/editor_resources.h>
#include <core/io/image_io.h>
#include <core/io/embedded_resource.h>
#include <algorithm>

namespace hh {

Error EditorResources::initialize(drivers::DeviceDriverVulkan& r_dd)
{
    using enum Error;

    dd = &r_dd;

    ImageData<uint8_t, 4> icon_data = ImageIO::load_from_resource<uint8_t, 4>(L"ICON_PNG");
    if (icon_data.valid()) icon_image = dd->image_create_texture(icon_data.pixels, static_cast<uint32_t>(icon_data.width), static_cast<uint32_t>(icon_data.height), "editor_icon");
    ImageIO::free_image(icon_data);

    return OK;
}

void EditorResources::shutdown()
{
    dd->device_wait_idle();
    dd->image_free(icon_image);
}

}
