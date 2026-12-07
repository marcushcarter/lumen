#pragma once
#include <core/settings/user_settings.h>
#include <filesystem>

namespace lumen {

struct SettingsMenu
{
    std::filesystem::path path;
    UserSettings applied;
    UserSettings pending;
    bool open = false;

    void load(const std::filesystem::path& p_path);
    void show();
    bool close();
    bool draw();
};

}
