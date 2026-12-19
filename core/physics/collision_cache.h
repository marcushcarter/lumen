#pragma once
#include <core/assets/guid.h>
#include <core/assets/mesh.h>
#include <filesystem>
#include <memory>

namespace hh {

struct CollisionCache
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    uint64_t version = 0;

    CollisionCache();
    ~CollisionCache();
    CollisionCache(const CollisionCache&) = delete;
    CollisionCache& operator=(const CollisionCache&) = delete;

    bool load(Guid p_mesh, const std::filesystem::path& p_mesh_bin);
    bool add(const Collision& p_collision);
    void unload(Guid p_guid);
    void clear();
    bool has(Guid p_guid) const;
    bool find_type(Guid p_guid, CollisionType& r_type) const;
};

}
