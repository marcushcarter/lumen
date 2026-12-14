#pragma once
#include <editor/layout/panel.h>
#include <IconsFontAwesome6.h>
#include <cstdint>
#include <string>

namespace lumen {

struct BuildPanel : Panel
{
    static constexpr uint32_t MAX_TEXT = 256;

    char folder_buf[MAX_TEXT] = {};
    char exe_buf[MAX_TEXT] = {};

    const char* name() const override { return "Build"; }
    const char* icon() const override { return ICON_FA_HAMMER; }
    bool closable() const override { return true; }

    bool _text_setting(const char* p_label, const char* p_hint, const char* p_tooltip, char* r_buf, std::string& r_value);
    void draw_contents(EditorContext& ctx) override;
};

}
