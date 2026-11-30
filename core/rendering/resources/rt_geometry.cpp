#include <core/rendering/resources/rt_geometry.h>
#include <algorithm>
#include <cstring>

namespace lumen {

using Buffer = drivers::DeviceDriverVulkan::Buffer;

static VkDeviceSize _align(VkDeviceSize p_v, VkDeviceSize p_a)
{
    return (p_v + p_a - 1) / p_a * p_a;
}

static void _barrier(VkCommandBuffer p_cmd, VkPipelineStageFlags2 p_src_stage, VkAccessFlags2 p_src_access, VkPipelineStageFlags2 p_dst_stage, VkAccessFlags2 p_dst_access)
{
    VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = p_src_stage;
    mb.srcAccessMask = p_src_access;
    mb.dstStageMask = p_dst_stage;
    mb.dstAccessMask = p_dst_access;
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(p_cmd, &dep);
}

Error RtGeometry::initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count)
{
    dd = &r_dd;
    frame_count = p_frame_count ? p_frame_count : 1;
    backend = dd->capabilities.ray_tracing.supported ? RtBackend::HARDWARE : RtBackend::SOFTWARE;
    table = dd->buffer_create({ .size = (VkDeviceSize)MAX_MESHES * sizeof(RtMeshGpu), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "rt_mesh_table" });
    LUMEN_ERR_FAIL_COND_V_MSG(!table.buffer, Error::FAILED, "RtGeometry: mesh table allocation failed.");
    return Error::OK;
}

void RtGeometry::shutdown()
{
    clear();
    _collect(true);
    dd->buffer_free(scratch);
    dd->buffer_free(table);
}

void RtGeometry::begin_frame(uint64_t p_frame_number)
{
    frame_number = p_frame_number;
    _collect(false);
}

VkBufferUsageFlags RtGeometry::input_usage() const
{
    return hardware() ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0;
}

void RtGeometry::buffer_retire(Buffer& r_buffer)
{
    if (r_buffer.buffer) retired.push_back({ frame_number, r_buffer, VK_NULL_HANDLE });
    r_buffer = {};
}

void RtGeometry::accel_retire(RtAccel& r_accel)
{
    if (r_accel.handle || r_accel.buffer.buffer) retired.push_back({ frame_number, r_accel.buffer, r_accel.handle });
    r_accel = {};
}

void RtGeometry::_collect(bool p_all)
{
    for (size_t i = 0; i < retired.size();) {
        if (!p_all && retired[i].frame + frame_count > frame_number) { i++; continue; }
        if (retired[i].accel) dd->functions.DestroyAccelerationStructureKHR(dd->device, retired[i].accel, nullptr);
        dd->buffer_free(retired[i].buffer);
        retired[i] = retired.back();
        retired.pop_back();
    }
}

RtAccel RtGeometry::accel_create(VkAccelerationStructureTypeKHR p_type, const VkAccelerationStructureBuildGeometryInfoKHR& p_info, const uint32_t* p_max_primitives, const char* p_name)
{
    RtAccel out;
    if (!hardware()) return out;
    VkAccelerationStructureBuildSizesInfoKHR sizes{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    dd->functions.GetAccelerationStructureBuildSizesKHR(dd->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &p_info, p_max_primitives, &sizes);
    out.buffer = dd->buffer_create({ .size = sizes.accelerationStructureSize, .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, .device_local = true, .name = p_name });
    if (!out.buffer.buffer) return {};
    VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    ci.buffer = out.buffer.buffer;
    ci.size = sizes.accelerationStructureSize;
    ci.type = p_type;
    if (dd->functions.CreateAccelerationStructureKHR(dd->device, &ci, nullptr, &out.handle) != VK_SUCCESS) {
        dd->buffer_free(out.buffer);
        return {};
    }
    VkAccelerationStructureDeviceAddressInfoKHR ai{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
    ai.accelerationStructure = out.handle;
    out.address = dd->functions.GetAccelerationStructureDeviceAddressKHR(dd->device, &ai);
    out.build_scratch = sizes.buildScratchSize;
    out.update_scratch = sizes.updateScratchSize;
    return out;
}

mat4 RtGeometry::Mesh::dequantize() const
{
    mat4 m(1.0f);
    m[0][0] = gpu.half_extent.x;
    m[1][1] = gpu.half_extent.y;
    m[2][2] = gpu.half_extent.z;
    m[3] = vec4(gpu.center, 1.0f);
    return m;
}

VkAccelerationStructureGeometryKHR RtGeometry::triangles(VkDeviceAddress p_positions, bool p_quantized, uint32_t p_vertex_count, VkDeviceAddress p_indices, VkIndexType p_index_type)
{
    VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    g.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    g.geometry.triangles.vertexFormat = p_quantized ? VK_FORMAT_R16G16B16A16_SNORM : VK_FORMAT_R32G32B32_SFLOAT;
    g.geometry.triangles.vertexData.deviceAddress = p_positions;
    g.geometry.triangles.vertexStride = p_quantized ? sizeof(i16vec4) : sizeof(vec3);
    g.geometry.triangles.maxVertex = p_vertex_count ? p_vertex_count - 1 : 0;
    g.geometry.triangles.indexType = p_index_type;
    g.geometry.triangles.indexData.deviceAddress = p_indices;
    return g;
}

void RtGeometry::load(uint32_t p_id, const LMeshRtData& p_rt, bool p_skinned, const vec2& p_uv_min, const vec2& p_uv_extent)
{
    if (p_id >= MAX_MESHES) return;
    if (meshes.size() <= p_id) meshes.resize(p_id + 1);
    unload(p_id);
    Mesh& m = meshes[p_id];
    if (p_rt.empty()) return;

    const LMeshRtHeader& h = p_rt.header;
    VkDeviceSize at = 0;
    auto place = [&](VkDeviceSize p_bytes) {
        const VkDeviceSize o = at;
        at = _align(at + p_bytes, 16);
        return o;
    };
    const VkDeviceSize positions = place((VkDeviceSize)h.vertex_count * sizeof(i16vec4));
    const VkDeviceSize attributes = place((VkDeviceSize)h.vertex_count * sizeof(VertexAttributes));
    const VkDeviceSize skin = p_skinned ? place((VkDeviceSize)h.vertex_count * sizeof(SkinVertex)) : 0;
    const VkDeviceSize indices = place(p_rt.indices.size());
    const VkDeviceSize slots = place(std::max<size_t>(p_rt.slots.size(), 4));
    const VkDeviceSize nodes = place((VkDeviceSize)h.node_count * sizeof(RtBvhNode));
    const VkDeviceSize levels = place((VkDeviceSize)h.level_count * sizeof(uint32_t));
    const VkDeviceSize lods = place((VkDeviceSize)h.lod_count * sizeof(LMeshRtLod));

    m.buffer = dd->buffer_create({ .size = at, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | input_usage(), .device_local = true, .name = "rt_mesh" });
    if (!m.buffer.buffer) return;

    std::vector<drivers::DeviceDriverVulkan::BufferUpload> uploads;
    auto add = [&](VkDeviceSize p_offset, const void* p_data, size_t p_bytes) {
        if (p_bytes) uploads.push_back({ &m.buffer, p_data, (VkDeviceSize)p_bytes, p_offset });
    };
    add(positions, p_rt.positions.data(), p_rt.positions.size() * sizeof(i16vec4));
    add(attributes, p_rt.attributes.data(), p_rt.attributes.size() * sizeof(VertexAttributes));
    if (p_skinned) add(skin, p_rt.skin.data(), p_rt.skin.size() * sizeof(SkinVertex));
    add(indices, p_rt.indices.data(), p_rt.indices.size());
    add(slots, p_rt.slots.data(), p_rt.slots.size());
    add(nodes, p_rt.nodes.data(), p_rt.nodes.size() * sizeof(RtBvhNode));
    add(levels, p_rt.levels.data(), p_rt.levels.size() * sizeof(uint32_t));
    add(lods, p_rt.lods.data(), p_rt.lods.size() * sizeof(LMeshRtLod));
    if (dd->buffer_upload_batch(uploads.data(), (uint32_t)uploads.size()) != Error::OK) {
        dd->buffer_free(m.buffer);
        return;
    }

    const VkDeviceAddress base = m.buffer.device_address;
    m.gpu.positions = base + positions;
    m.gpu.attributes = base + attributes;
    m.gpu.skin = p_skinned ? base + skin : 0;
    m.gpu.indices = base + indices;
    m.gpu.slots = base + slots;
    m.gpu.nodes = base + nodes;
    m.gpu.levels = base + levels;
    m.gpu.lods = base + lods;
    m.gpu.vertex_count = h.vertex_count;
    m.gpu.tri_count = h.tri_count;
    m.gpu.node_count = h.node_count;
    m.gpu.lod_count = h.lod_count;
    m.gpu.uv_min = p_uv_min;
    m.gpu.uv_extent = p_uv_extent;
    m.gpu.center = h.center;
    m.gpu.slot_width = h.slot_width;
    m.gpu.half_extent = h.half_extent;
    m.lods = p_rt.lods;
    m.skinned = p_skinned;

    if (hardware() && !p_skinned) {
        m.blas.resize(m.lods.size());
        for (uint32_t l = 0; l < (uint32_t)m.lods.size(); l++) {
            const VkAccelerationStructureGeometryKHR g = triangles(m.gpu.positions, true, m.lods[l].vertex_count, m.indices(l), m.index_type(l));
            VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
            info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            info.geometryCount = 1;
            info.pGeometries = &g;
            m.blas[l] = accel_create(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, info, &m.lods[l].tri_count, "rt_blas");
            if (m.blas[l].handle) pending_builds.push_back({ p_id, l });
        }
    }
    _mark(p_id);
    version++;
}

void RtGeometry::unload(uint32_t p_id)
{
    if (p_id >= meshes.size()) return;
    Mesh& m = meshes[p_id];
    if (!m.buffer.buffer && m.blas.empty() && m.lods.empty()) return;
    buffer_retire(m.buffer);
    for (RtAccel& a : m.blas) accel_retire(a);
    m = Mesh{};
    pending_builds.erase(std::remove_if(pending_builds.begin(), pending_builds.end(), [&](const PendingBuild& b) { return b.mesh == p_id; }), pending_builds.end());
    _mark(p_id);
    version++;
}

void RtGeometry::clear()
{
    for (uint32_t i = 0; i < (uint32_t)meshes.size(); i++) unload(i);
    meshes.clear();
    dirty.clear();
    pending_builds.clear();
    version++;
}

void RtGeometry::_mark(uint32_t p_id)
{
    if (std::find(dirty.begin(), dirty.end(), p_id) == dirty.end()) dirty.push_back(p_id);
}

void RtGeometry::record(VkCommandBuffer p_cmd)
{
    if (!dirty.empty()) {
        _barrier(p_cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        for (uint32_t id : dirty) {
            const RtMeshGpu entry = id < meshes.size() ? meshes[id].gpu : RtMeshGpu{};
            vkCmdUpdateBuffer(p_cmd, table.buffer, (VkDeviceSize)id * sizeof(RtMeshGpu), sizeof(RtMeshGpu), &entry);
        }
        dirty.clear();
        _barrier(p_cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    }

    if (!hardware() || pending_builds.empty()) return;

    const VkDeviceSize align = std::max<VkDeviceSize>(dd->capabilities.ray_tracing.scratch_alignment, 256);
    VkDeviceSize need = 0;
    VkDeviceSize total = 0;
    for (const PendingBuild& b : pending_builds) {
        const VkDeviceSize size = _align(meshes[b.mesh].blas[b.lod].build_scratch, align);
        need = std::max(need, size);
        total += size;
    }
    const VkDeviceSize want = std::max(std::min(MAX_BUILD_SCRATCH, total), need);
    if (scratch.capacity < want) {
        buffer_retire(scratch);
        scratch = dd->buffer_create({ .size = want, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = true, .name = "rt_blas_scratch" });
        if (!scratch.buffer) return;
    }

    _barrier(p_cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);

    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_ptrs;
    geometries.reserve(pending_builds.size());
    infos.reserve(pending_builds.size());
    ranges.reserve(pending_builds.size());

    auto flush = [&]() {
        if (infos.empty()) return;
        range_ptrs.clear();
        for (const VkAccelerationStructureBuildRangeInfoKHR& r : ranges) range_ptrs.push_back(&r);
        dd->functions.CmdBuildAccelerationStructuresKHR(p_cmd, (uint32_t)infos.size(), infos.data(), range_ptrs.data());
        _barrier(p_cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
        geometries.clear();
        infos.clear();
        ranges.clear();
    };

    VkDeviceSize offset = 0;
    for (const PendingBuild& b : pending_builds) {
        const Mesh& m = meshes[b.mesh];
        const RtAccel& a = m.blas[b.lod];
        if (!a.handle) continue;
        const VkDeviceSize size = _align(a.build_scratch, align);
        if (offset + size > scratch.capacity) {
            flush();
            offset = 0;
        }
        geometries.push_back(triangles(m.gpu.positions, true, m.lods[b.lod].vertex_count, m.indices(b.lod), m.index_type(b.lod)));
        VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.dstAccelerationStructure = a.handle;
        info.geometryCount = 1;
        info.pGeometries = &geometries.back();
        info.scratchData.deviceAddress = scratch.device_address + offset;
        infos.push_back(info);
        ranges.push_back({ m.lods[b.lod].tri_count, 0, 0, 0 });
        offset += size;
    }
    flush();
    pending_builds.clear();
    _barrier(p_cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
}

}
