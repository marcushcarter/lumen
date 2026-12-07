#pragma once
#include <core/settings/user_settings.h>
#include <filesystem>

namespace lumen {

struct SettingsMenu
{
    std::filesystem::path path;
    UserSettings applied;
    UserSettings saved;
    bool open = false;

    void load(const std::filesystem::path& p_path);
    void show();
    void close();
    bool draw();
};

}
