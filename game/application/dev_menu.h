#pragma once
#include <core/settings/user_settings.h>
#include <filesystem>

namespace lumen {

struct FrameStats;

struct DevMenu
{
    std::filesystem::path path;
    UserSettings applied;
    UserSettings saved;
    int debug_view = 0;
    bool open = false;

    void load(const std::filesystem::path& p_path);
    void show();
    void close();
    bool draw(const FrameStats& p_stats);
};

}
