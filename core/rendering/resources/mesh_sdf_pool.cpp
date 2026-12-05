#include <core/rendering/resources/mesh_sdf_pool.h>
#include <algorithm>

namespace lumen {

Error MeshSdfPool::initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count)
{
    dd = &r_dd;
    frame_count = p_frame_count ? p_frame_count : 1;
    return Error::OK;
}

void MeshSdfPool::shutdown()
{
    clear();
    _collect(true);
}

void MeshSdfPool::begin_frame(uint64_t p_frame_number)
{
    frame_number = p_frame_number;
    _collect(false);
}

void MeshSdfPool::_collect(bool p_all)
{
    for (size_t i = 0; i < retired.size();) {
        if (!p_all && retired[i].frame + frame_count > frame_number) {
            i++;
            continue;
        }
        dd->buffer_free(retired[i].buffer);
        if (retired[i].texture.image) dd->image_free(retired[i].texture);
        retired[i] = retired.back();
        retired.pop_back();
    }
}

void MeshSdfPool::load(uint32_t p_id, const LMeshSdf& p_sdf)
{
    if (meshes.size() <= p_id) meshes.resize(p_id + 1);
    unload(p_id);
    if (p_sdf.empty()) return;
    Mesh& m = meshes[p_id];
    const VkDeviceSize bytes = (VkDeviceSize)((p_sdf.voxels.size() * sizeof(uint16_t) + 3) & ~(size_t)3);
    m.buffer = dd->buffer_create({ .size = bytes, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "mesh_sdf" });
    if (!m.buffer.buffer) return;
    const drivers::DeviceDriverVulkan::BufferUpload upload{ &m.buffer, p_sdf.voxels.data(), (VkDeviceSize)(p_sdf.voxels.size() * sizeof(uint16_t)), 0 };
    if (dd->buffer_upload_batch(&upload, 1) != Error::OK) {
        dd->buffer_free(m.buffer);
        m = Mesh{};
        return;
    }
    std::vector<int8_t> distances(p_sdf.voxels.size());
    for (size_t i = 0; i < distances.size(); i++) distances[i] = (int8_t)std::max((int)(int8_t)(p_sdf.voxels[i] & 0xFFu), -127);
    m.texture = dd->image_create_volume(distances.data(), VK_FORMAT_R8_SNORM, 1, p_sdf.header.dims.x, p_sdf.header.dims.y, p_sdf.header.dims.z, "mesh_sdf_texture");
    m.dims = p_sdf.header.dims;
    m.voxel = p_sdf.header.voxel;
    m.origin = p_sdf.header.origin;
    m.bounds_min = m.origin;
    m.bounds_max = m.origin + vec3(m.dims - uvec3(1)) * m.voxel;
    version++;
}

void MeshSdfPool::unload(uint32_t p_id)
{
    if (p_id >= meshes.size() || !meshes[p_id].buffer.buffer) return;
    retired.push_back({ frame_number, meshes[p_id].buffer, meshes[p_id].texture });
    meshes[p_id] = Mesh{};
    version++;
}

void MeshSdfPool::clear()
{
    for (uint32_t i = 0; i < (uint32_t)meshes.size(); i++) unload(i);
    meshes.clear();
    version++;
}

}
