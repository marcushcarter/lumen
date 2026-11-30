#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/pass_category.h>
#include <core/rendering/resources/geometry_pool.h>
#include <core/io/embedded_resource.h>
#include <algorithm>
#include <cfloat>
#include <cstring>

namespace lumen {

using Buffer = drivers::DeviceDriverVulkan::Buffer;

static VkDeviceSize _align(VkDeviceSize p_v, VkDeviceSize p_a)
{
    return (p_v + p_a - 1) / p_a * p_a;
}

static void _world_box(const vec3& p_min, const vec3& p_extent, const mat4& p_model, vec3& r_lo, vec3& r_hi)
{
    const vec3 c = vec3(p_model * vec4(p_min + p_extent * 0.5f, 1.0f));
    const vec3 h = p_extent * 0.5f;
    const vec3 e = abs(vec3(p_model[0])) * h.x + abs(vec3(p_model[1])) * h.y + abs(vec3(p_model[2])) * h.z;
    r_lo = c - e;
    r_hi = c + e;
}

static float _box_distance(const vec3& p_point, const vec3& p_lo, const vec3& p_hi)
{
    return length(glm::max(glm::max(p_lo - p_point, p_point - p_hi), vec3(0.0f)));
}

static RtInstanceGpu _instance(const mat4& p_model, const Instance& p_instance)
{
    RtInstanceGpu g{};
    const mat4 inv = inverse(p_model);
    for (int r = 0; r < 3; r++) {
        g.object_to_world[r] = vec4(p_model[0][r], p_model[1][r], p_model[2][r], p_model[3][r]);
        g.world_to_object[r] = vec4(inv[0][r], inv[1][r], inv[2][r], inv[3][r]);
    }
    g.mesh = p_instance.mesh_id;
    g.slot_base = p_instance.slot_base;
    g.entity = p_instance.entity_id;
    g.tint = p_instance.tint;
    return g;
}

static drivers::DeviceDriverVulkan::Pipeline _pipeline(drivers::DeviceDriverVulkan& r_dd, const wchar_t* p_resource, const char* p_name)
{
    EmbeddedResource::Blob blob = EmbeddedResource::load(p_resource);
    VkShaderModule cs = r_dd.shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::COMPUTE, .glsl = (const char*)blob.data, .glsl_size = blob.size, .name = p_name });
    drivers::DeviceDriverVulkan::Pipeline pipe = r_dd.compute_pipeline_create({ cs, p_name });
    r_dd.shader_free(cs);
    return pipe;
}

bool RayTracingScene::hardware() const
{
    return geometry && geometry->rt.hardware();
}

Error RayTracingScene::initialize(drivers::DeviceDriverVulkan& r_dd, GeometryPool& r_geometry, uint32_t p_frame_count)
{
    dd = &r_dd;
    geometry = &r_geometry;
    frame_count = p_frame_count ? p_frame_count : 1;
    slots.resize(frame_count);
    skin_pipe = _pipeline(*dd, L"SHADERS_RAYTRACING_RT_SKIN_COMP", "raytracing/rt_skin.comp");
    refit_pipe = _pipeline(*dd, L"SHADERS_RAYTRACING_RT_REFIT_COMP", "raytracing/rt_refit.comp");
    LUMEN_ERR_FAIL_COND_V_MSG(!skin_pipe.pipeline || !refit_pipe.pipeline, Error::FAILED, "RayTracingScene: pipeline creation failed.");
    _create_passes();
    reset();
    return Error::OK;
}

void RayTracingScene::shutdown()
{
    if (!dd) return;
    auto free_accel = [this](RtAccel& r_accel) {
        if (r_accel.handle) dd->functions.DestroyAccelerationStructureKHR(dd->device, r_accel.handle, nullptr);
        dd->buffer_free(r_accel.buffer);
        r_accel = {};
    };
    for (auto& [entity, e] : skin_blas) free_accel(e.blas);
    skin_blas.clear();
    for (Slot& s : slots) {
        dd->buffer_free(s.staging);
        dd->buffer_free(s.scene);
        dd->buffer_free(s.skin_positions);
        dd->buffer_free(s.skin_nodes);
        dd->buffer_free(s.scratch);
        free_accel(s.tlas);
    }
    slots.clear();
    dd->pipeline_free(skin_pipe);
    dd->pipeline_free(refit_pipe);
    dd = nullptr;
}

void RayTracingScene::reset()
{
    static_version = UINT64_MAX;
    static_rt_version = UINT64_MAX;
    static_valid = false;
    static_instances.clear();
    static_nodes.clear();
    static_order.clear();
    static_hw.clear();
    static_root = RT_ROOT_NONE;
    static_stamp++;
    prepared = false;
}

bool RayTracingScene::_fit(Buffer& r_buffer, VkDeviceSize p_bytes, VkBufferUsageFlags p_usage, bool p_host, const char* p_name)
{
    p_bytes = std::max<VkDeviceSize>(p_bytes, 256);
    if (r_buffer.buffer && r_buffer.capacity >= p_bytes) return true;
    geometry->rt.buffer_retire(r_buffer);
    VkDeviceSize capacity = 4096;
    while (capacity < p_bytes) capacity *= 2;
    r_buffer = dd->buffer_create({ .size = capacity, .usage = p_usage, .device_local = !p_host, .host_visible = p_host, .pool = p_host ? dd->upload_pool : nullptr, .name = p_name });
    return r_buffer.buffer != VK_NULL_HANDLE;
}

uint32_t RayTracingScene::_tlas(const std::vector<vec3>& p_lo, const std::vector<vec3>& p_hi, uint32_t p_instance_base, uint32_t p_node_base, uint32_t p_order_base, std::vector<RtBvhNode>& r_nodes, std::vector<uint32_t>& r_order)
{
    if (p_lo.empty()) return RT_ROOT_NONE;
    if (rt_bvh_build(p_lo, p_hi, TLAS_LEAF, TLAS_MAX_LEAF, p_order_base + (uint32_t)r_order.size(), p_node_base + (uint32_t)r_nodes.size(), bvh)) return RT_ROOT_NONE;
    r_nodes.insert(r_nodes.end(), bvh.nodes.begin(), bvh.nodes.end());
    for (uint32_t i : bvh.order) r_order.push_back(p_instance_base + i);
    return bvh.root;
}

bool RayTracingScene::keep(const vec3& p_center, const vec3& p_lo, const vec3& p_hi, float p_range)
{
    const float d = _box_distance(p_center, p_lo, p_hi);
    if (d > p_range) return false;
    return 0.5f * length(p_hi - p_lo) >= d * MIN_SIZE_RATIO;
}

float RayTracingScene::lod_budget(float p_distance, const mat4& p_model)
{
    const float scale = std::max(length(vec3(p_model[0])), std::max(length(vec3(p_model[1])), length(vec3(p_model[2]))));
    return p_distance * LOD_ERROR_RATIO / std::max(scale, 1e-6f);
}

void RayTracingScene::_set_lod(RtInstanceGpu& r_instance, const RtGeometry::Mesh& p_mesh, uint32_t p_lod) const
{
    r_instance.indices = p_mesh.indices(p_lod);
    r_instance.tri_first = p_mesh.lods[p_lod].tri_first;
    r_instance.lod = p_lod;
    if (p_mesh.lods[p_lod].index16) r_instance.flags |= RT_INSTANCE_INDEX16;
    if (!(r_instance.flags & RT_INSTANCE_SKINNED)) {
        r_instance.positions = p_mesh.gpu.positions;
        r_instance.nodes = p_mesh.nodes(p_lod);
    }
}

VkAccelerationStructureInstanceKHR RayTracingScene::hw_instance(const RtInstanceGpu& p_instance, uint32_t p_index, VkDeviceAddress p_blas)
{
    VkAccelerationStructureInstanceKHR hw{};
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) hw.transform.matrix[r][c] = p_instance.object_to_world[r][c];
    hw.instanceCustomIndex = p_index;
    hw.mask = 0xFF;
    hw.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    hw.accelerationStructureReference = p_blas;
    return hw;
}

void RayTracingScene::_static_rebuild(const FrameData& p_frame, const vec3& p_center)
{
    const StaticInstances& st = p_frame.static_insts;
    const RtGeometry& rt = geometry->rt;
    const float range = RAY_RANGE + REGION_STEP;
    static_instances.clear();
    static_lo.clear();
    static_hi.clear();
    static_nodes.clear();
    static_order.clear();
    static_hw.clear();
    for (size_t i = 0; i < st.instances.size(); i++) {
        if (!keep(p_center, st.bounds_min[i], st.bounds_max[i], range)) continue;
        const Instance& inst = st.instances[i];
        const RtGeometry::Mesh* m = rt.get(inst.mesh_id);
        if (!m || m->skinned) continue;
        const mat4& model = st.transforms[inst.transform_id].curr_mtx;
        const float distance = std::max(_box_distance(p_center, st.bounds_min[i], st.bounds_max[i]) - REGION_STEP, 0.0f);
        const uint32_t lod = m->pick(lod_budget(distance, model));
        const VkDeviceAddress blas = m->blas_address(lod);
        if (rt.hardware() && !blas) continue;
        RtInstanceGpu g = _instance(model * m->dequantize(), inst);
        _set_lod(g, *m, lod);
        if (rt.hardware()) static_hw.push_back(hw_instance(g, (uint32_t)static_instances.size(), blas));
        static_instances.push_back(g);
        static_lo.push_back(st.bounds_min[i]);
        static_hi.push_back(st.bounds_max[i]);
    }
    static_root = _tlas(static_lo, static_hi, 0, 0, 0, static_nodes, static_order);
    static_version = st.version;
    static_rt_version = rt.version;
    static_center = p_center;
    static_valid = true;
    static_stamp++;
}

bool RayTracingScene::_layout(Slot& r_slot)
{
    const uint32_t need_instances = (uint32_t)(static_instances.size() + instances.size());
    const uint32_t need_nodes = (uint32_t)(static_nodes.size() + nodes.size());
    const uint32_t need_order = (uint32_t)(static_order.size() + order.size());
    const uint32_t need_jobs = (uint32_t)jobs.size();
    const uint32_t need_hw = (uint32_t)(static_hw.size() + hw_instances.size());
    Layout& l = r_slot.layout;
    const bool fits = l.bytes && need_instances <= l.instance_cap && need_nodes <= l.node_cap && need_order <= l.order_cap && need_jobs <= l.job_cap && need_hw <= l.hw_cap;
    if (!fits) {
        auto grow = [](uint32_t p_cap, uint32_t p_need) {
            uint32_t c = std::max(p_cap, 256u);
            while (c < p_need) c *= 2;
            return c;
        };
        l.instance_cap = grow(l.instance_cap, need_instances);
        l.node_cap = grow(l.node_cap, need_nodes);
        l.order_cap = grow(l.order_cap, need_order);
        l.job_cap = grow(l.job_cap, need_jobs);
        l.hw_cap = grow(l.hw_cap, need_hw);
        VkDeviceSize at = _align(sizeof(RtSceneGpu), SECTION_ALIGN);
        auto section = [&](VkDeviceSize p_bytes) {
            const VkDeviceSize o = at;
            at = _align(at + p_bytes, SECTION_ALIGN);
            return o;
        };
        l.instances_at = section((VkDeviceSize)l.instance_cap * sizeof(RtInstanceGpu));
        l.nodes_at = section((VkDeviceSize)l.node_cap * sizeof(RtBvhNode));
        l.order_at = section((VkDeviceSize)l.order_cap * sizeof(uint32_t));
        l.jobs_at = section((VkDeviceSize)l.job_cap * sizeof(RtSkinJob));
        l.hw_at = section(hardware() ? (VkDeviceSize)l.hw_cap * sizeof(VkAccelerationStructureInstanceKHR) : 16);
        l.bytes = at;
        r_slot.static_stamp = UINT64_MAX;
    }
    const VkBufferUsageFlags input = geometry->rt.input_usage();
    const VkBuffer old_staging = r_slot.staging.buffer;
    const VkBuffer old_scene = r_slot.scene.buffer;
    if (!_fit(r_slot.staging, l.bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, "rt_scene_staging")) return false;
    if (!_fit(r_slot.scene, l.bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | input, false, "rt_scene")) return false;
    if (r_slot.staging.buffer != old_staging || r_slot.scene.buffer != old_scene) r_slot.static_stamp = UINT64_MAX;
    return true;
}

void RayTracingScene::prepare(const FrameData& p_frame, uint32_t p_slot, uint64_t p_frame_number)
{
    prepared = false;
    if (!dd || p_slot >= slots.size()) return;
    slot = p_slot;
    frame_number = p_frame_number;
    joints = p_frame.camera.joints;
    RtGeometry& rt = geometry->rt;
    Slot& s = slots[slot];
    const vec3 cam = vec3(p_frame.camera.position);

    if (!static_valid || p_frame.static_insts.version != static_version || rt.version != static_rt_version || distance(cam, static_center) > REGION_STEP) _static_rebuild(p_frame, cam);

    const uint32_t static_n = static_count();
    instances.clear();
    dynamic_lods.clear();
    skinned.clear();
    nodes.clear();
    order.clear();
    dynamic_lo.clear();
    dynamic_hi.clear();
    jobs.clear();
    skin_builds.clear();
    hw_instances.clear();
    copies.clear();
    skin_vertices = 0;
    skin_node_count = 0;

    for (size_t k = 0; k < p_frame.instances_scratch.size(); k++) {
        const Instance& inst = p_frame.instances_scratch[k];
        const RtGeometry::Mesh* m = rt.get(inst.mesh_id);
        const LMesh* lm = geometry->get(inst.mesh_id);
        if (!m || !lm) continue;
        const mat4& model = p_frame.transforms_scratch[k].curr_mtx;
        vec3 lo, hi;
        const bool posed = inst.skin_id != SKIN_NONE && inst.skin_id < p_frame.skins_scratch.size();
        float d = 0.0f;
        if (posed) {
            if (!m->skinned || jobs.size() >= MAX_SKINNED) continue;
            const SkinInstance& sk = p_frame.skins_scratch[inst.skin_id];
            _world_box(sk.box_min, sk.box_extent, model, lo, hi);
            d = _box_distance(cam, lo, hi);
            if (d > SKINNED_RANGE) continue;
        } else {
            _world_box(lm->pos_min, lm->pos_extent, model, lo, hi);
            d = _box_distance(cam, lo, hi);
            if (!keep(cam, lo, hi, RAY_RANGE)) continue;
        }
        const uint32_t lod = m->pick(lod_budget(d, model));
        RtInstanceGpu g = _instance(posed ? model : model * m->dequantize(), inst);
        if (posed) {
            const LMeshRtLod& l = m->lods[lod];
            if (skin_vertices + l.vertex_count > MAX_SKIN_VERTICES) continue;
            jobs.push_back({ inst.mesh_id, p_frame.skins_scratch[inst.skin_id].joint_base, skin_vertices, skin_node_count, lod, l.vertex_count, { 0, 0 } });
            g.flags |= RT_INSTANCE_SKINNED;
            skinned.push_back((uint32_t)instances.size());
            skin_vertices += l.vertex_count;
            skin_node_count += l.node_count;
        } else if (rt.hardware() && !m->blas_address(lod)) {
            continue;
        }
        _set_lod(g, *m, lod);
        instances.push_back(g);
        dynamic_lods.push_back(lod);
        dynamic_lo.push_back(lo);
        dynamic_hi.push_back(hi);
    }

    if (!jobs.empty()) {
        if (!_fit(s.skin_positions, (VkDeviceSize)skin_vertices * sizeof(vec3), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | rt.input_usage(), false, "rt_skin_positions")) return;
        if (!rt.hardware() && !_fit(s.skin_nodes, (VkDeviceSize)skin_node_count * sizeof(RtBvhNode), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, "rt_skin_nodes")) return;
        for (size_t j = 0; j < skinned.size(); j++) {
            RtInstanceGpu& g = instances[skinned[j]];
            g.positions = s.skin_positions.device_address + (VkDeviceSize)jobs[j].vertex_offset * sizeof(vec3);
            g.nodes = rt.hardware() ? 0 : s.skin_nodes.device_address + (VkDeviceSize)jobs[j].node_offset * sizeof(RtBvhNode);
        }
    }

    const uint32_t dynamic_root = _tlas(dynamic_lo, dynamic_hi, static_n, (uint32_t)static_nodes.size(), (uint32_t)static_order.size(), nodes, order);

    hw_count = 0;
    if (rt.hardware()) {
        const VkDeviceSize align = std::max<VkDeviceSize>(dd->capabilities.ray_tracing.scratch_alignment, 256);
        VkDeviceSize scratch_bytes = 0;
        for (size_t j = 0; j < skinned.size(); j++) {
            const RtInstanceGpu& g = instances[skinned[j]];
            const RtGeometry::Mesh* m = rt.get(g.mesh);
            const uint32_t lod = jobs[j].lod;
            SkinBlas& e = skin_blas[g.entity];
            if (e.mesh != g.mesh || e.lod != lod || !e.blas.handle) {
                rt.accel_retire(e.blas);
                const VkAccelerationStructureGeometryKHR geo = RtGeometry::triangles(0, false, m->lods[lod].vertex_count, 0, m->index_type(lod));
                VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
                info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
                info.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
                info.geometryCount = 1;
                info.pGeometries = &geo;
                e.blas = rt.accel_create(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, info, &m->lods[lod].tri_count, "rt_skin_blas");
                e.mesh = g.mesh;
                e.lod = lod;
                e.built = false;
            }
            e.frame = frame_number;
            if (!e.blas.handle) continue;
            const bool update = e.built;
            skin_builds.push_back({ g.entity, g.mesh, lod, jobs[j].vertex_offset, scratch_bytes, update });
            scratch_bytes += _align(update ? e.blas.update_scratch : e.blas.build_scratch, align);
        }
        for (auto it = skin_blas.begin(); it != skin_blas.end();) {
            if (it->second.frame + SKIN_BLAS_KEEP_FRAMES < frame_number) {
                rt.accel_retire(it->second.blas);
                it = skin_blas.erase(it);
            } else {
                ++it;
            }
        }

        for (uint32_t i = 0; i < (uint32_t)instances.size(); i++) {
            const RtInstanceGpu& g = instances[i];
            VkDeviceAddress blas = 0;
            if (g.flags & RT_INSTANCE_SKINNED) {
                auto it = skin_blas.find(g.entity);
                if (it != skin_blas.end() && it->second.blas.handle) blas = it->second.blas.address;
            } else if (const RtGeometry::Mesh* m = rt.get(g.mesh)) {
                blas = m->blas_address(dynamic_lods[i]);
            }
            if (blas) hw_instances.push_back(hw_instance(g, static_n + i, blas));
        }
        hw_count = (uint32_t)(static_hw.size() + hw_instances.size());

        const uint32_t need = std::max<uint32_t>(hw_count, 1u);
        if (!s.tlas.handle || s.tlas_capacity < need) {
            rt.accel_retire(s.tlas);
            uint32_t capacity = 256;
            while (capacity < need) capacity *= 2;
            VkAccelerationStructureGeometryKHR geo{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
            geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
            geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
            VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
            info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
            info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            info.geometryCount = 1;
            info.pGeometries = &geo;
            s.tlas = rt.accel_create(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, info, &capacity, "rt_tlas");
            s.tlas_capacity = s.tlas.handle ? capacity : 0;
            if (!s.tlas.handle) return;
        }
        tlas_scratch_at = scratch_bytes;
        scratch_bytes += _align(s.tlas.build_scratch, align);
        if (!_fit(s.scratch, scratch_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, "rt_scene_scratch")) return;
    }

    if (!_layout(s)) return;
    const Layout& l = s.layout;

    const VkDeviceAddress base = s.scene.device_address;
    header = {};
    header.instances = base + l.instances_at;
    header.nodes = base + l.nodes_at;
    header.order = base + l.order_at;
    header.meshes = rt.table_address();
    header.tlas = rt.hardware() ? s.tlas.address : 0;
    header.static_root = static_root;
    header.dynamic_root = dynamic_root;
    header.instance_count = static_n + (uint32_t)instances.size();
    header.backend = (uint32_t)rt.backend;

    auto put = [&](VkDeviceSize p_at, const void* p_data, VkDeviceSize p_bytes) {
        if (!p_bytes) return;
        dd->buffer_update(s.staging, p_data, p_bytes, p_at);
        dd->buffer_flush(s.staging, p_at, p_bytes);
        copies.push_back({ p_at, p_at, p_bytes });
    };
    put(0, &header, sizeof(header));
    if (s.static_stamp != static_stamp) {
        put(l.instances_at, static_instances.data(), static_instances.size() * sizeof(RtInstanceGpu));
        put(l.nodes_at, static_nodes.data(), static_nodes.size() * sizeof(RtBvhNode));
        put(l.order_at, static_order.data(), static_order.size() * sizeof(uint32_t));
        put(l.hw_at, static_hw.data(), static_hw.size() * sizeof(VkAccelerationStructureInstanceKHR));
        s.static_stamp = static_stamp;
    }
    put(l.instances_at + (VkDeviceSize)static_n * sizeof(RtInstanceGpu), instances.data(), instances.size() * sizeof(RtInstanceGpu));
    put(l.nodes_at + (VkDeviceSize)static_nodes.size() * sizeof(RtBvhNode), nodes.data(), nodes.size() * sizeof(RtBvhNode));
    put(l.order_at + (VkDeviceSize)static_order.size() * sizeof(uint32_t), order.data(), order.size() * sizeof(uint32_t));
    put(l.jobs_at, jobs.data(), jobs.size() * sizeof(RtSkinJob));
    put(l.hw_at + (VkDeviceSize)static_hw.size() * sizeof(VkAccelerationStructureInstanceKHR), hw_instances.data(), hw_instances.size() * sizeof(VkAccelerationStructureInstanceKHR));
    prepared = true;
}

void RayTracingScene::_create_passes()
{
    upload_pass.name = "RtUpload";
    upload_pass.category = PASS_CATEGORY_UPLOAD;
    upload_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("RtScene", VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    upload_pass.execute = [this](RenderGraph::CommandList& cl) {
        Slot& s = slots[slot];
        if (!copies.empty()) vkCmdCopyBuffer(cl.cmd, s.staging.buffer, s.scene.buffer, (uint32_t)copies.size(), copies.data());
    };

    skin_pass.name = "RtSkin";
    skin_pass.category = PASS_CATEGORY_GI;
    skin_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("RtScene", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RtSkinPositions", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    skin_pass.execute = [this](RenderGraph::CommandList& cl) {
        Slot& s = slots[slot];
        struct Push {
            VkDeviceAddress jobs;
            VkDeviceAddress meshes;
            VkDeviceAddress positions;
            VkDeviceAddress joints;
        } pc{ s.scene.device_address + s.layout.jobs_at, header.meshes, s.skin_positions.device_address, joints };
        cl.dd->command_bind_pipeline(cl.cmd, skin_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT skin", (uint32_t)jobs.size());
    };

    refit_pass.name = "RtRefit";
    refit_pass.category = PASS_CATEGORY_GI;
    refit_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("RtScene", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("RtSkinPositions", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RtSkinNodes", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    refit_pass.execute = [this](RenderGraph::CommandList& cl) {
        Slot& s = slots[slot];
        struct Push {
            VkDeviceAddress jobs;
            VkDeviceAddress meshes;
            VkDeviceAddress positions;
            VkDeviceAddress nodes;
        } pc{ s.scene.device_address + s.layout.jobs_at, header.meshes, s.skin_positions.device_address, s.skin_nodes.device_address };
        cl.dd->command_bind_pipeline(cl.cmd, refit_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT refit", (uint32_t)jobs.size());
    };

    build_pass.name = "RtBuild";
    build_pass.category = PASS_CATEGORY_GI;
    build_pass.setup = [this](RenderGraph::Builder& b) {
        b.read_buffer("RtScene", VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
        if (!jobs.empty()) b.read_buffer("RtSkinPositions", VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
        b.write_buffer("RtTlas", VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    };
    build_pass.execute = [this](RenderGraph::CommandList& cl) { _record_hardware(cl.cmd); };
}

void RayTracingScene::_record_hardware(VkCommandBuffer p_cmd)
{
    Slot& s = slots[slot];
    RtGeometry& rt = geometry->rt;

    {
        VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(p_cmd, &dep);
    }

    if (!skin_builds.empty()) {
        std::vector<VkAccelerationStructureGeometryKHR> geos(skin_builds.size());
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(skin_builds.size());
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(skin_builds.size());
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_ptrs(skin_builds.size());
        uint32_t n = 0;
        for (const SkinBuild& b : skin_builds) {
            auto it = skin_blas.find(b.entity);
            const RtGeometry::Mesh* m = rt.get(b.mesh);
            if (it == skin_blas.end() || !m || b.lod >= m->lods.size() || !it->second.blas.handle) continue;
            VkAccelerationStructureGeometryKHR& geo = geos[n];
            geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
            geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
            geo.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            geo.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            geo.geometry.triangles.vertexData.deviceAddress = s.skin_positions.device_address + (VkDeviceSize)b.vertex_offset * sizeof(vec3);
            geo.geometry.triangles.vertexStride = sizeof(vec3);
            geo.geometry.triangles.maxVertex = m->lods[b.lod].vertex_count - 1;
            geo.geometry.triangles.indexType = m->index_type(b.lod);
            geo.geometry.triangles.indexData.deviceAddress = m->indices(b.lod);
            VkAccelerationStructureBuildGeometryInfoKHR& info = infos[n];
            info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
            info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            info.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
            info.mode = b.update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            info.srcAccelerationStructure = b.update ? it->second.blas.handle : VK_NULL_HANDLE;
            info.dstAccelerationStructure = it->second.blas.handle;
            info.geometryCount = 1;
            info.pGeometries = &geo;
            info.scratchData.deviceAddress = s.scratch.device_address + b.scratch_offset;
            ranges[n] = { m->lods[b.lod].tri_count, 0, 0, 0 };
            range_ptrs[n] = &ranges[n];
            it->second.built = true;
            n++;
        }
        if (n) dd->functions.CmdBuildAccelerationStructuresKHR(p_cmd, n, infos.data(), range_ptrs.data());

        VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(p_cmd, &dep);
    }

    VkAccelerationStructureGeometryKHR geo{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geo.geometry.instances.arrayOfPointers = VK_FALSE;
    geo.geometry.instances.data.deviceAddress = s.scene.device_address + s.layout.hw_at;
    VkAccelerationStructureBuildGeometryInfoKHR info{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.dstAccelerationStructure = s.tlas.handle;
    info.geometryCount = 1;
    info.pGeometries = &geo;
    info.scratchData.deviceAddress = s.scratch.device_address + tlas_scratch_at;
    const VkAccelerationStructureBuildRangeInfoKHR range{ hw_count, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR* range_ptr = &range;
    dd->functions.CmdBuildAccelerationStructuresKHR(p_cmd, 1, &info, &range_ptr);
}

bool RayTracingScene::ensure(const FrameData& p_frame, RenderGraph& g)
{
    if (g.buffer_resource("RtScene")) return prepared;
    prepare(p_frame, g.current_frame, g.epoch);
    if (prepared) build(g);
    return prepared;
}

void RayTracingScene::build(RenderGraph& g)
{
    if (!prepared || slot >= slots.size()) return;
    Slot& s = slots[slot];
    g.import_buffer("RtScene", &s.scene, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    g.add(&upload_pass);
    if (!jobs.empty()) {
        g.import_buffer("RtSkinPositions", &s.skin_positions, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        g.add(&skin_pass);
        if (!hardware()) {
            g.import_buffer("RtSkinNodes", &s.skin_nodes, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
            g.add(&refit_pass);
        }
    }
    if (hardware()) {
        g.import_buffer("RtTlas", &s.tlas.buffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        g.add(&build_pass);
    }
}

}
