#pragma once
#include <editor/layout/panel.h>
#include <IconsFontAwesome6.h>

namespace lumen {

struct GraphViewPanel : Panel
{
    const char* name() const override { return "Graph View 1"; }
    const char* icon() const override { return ICON_FA_DIAGRAM_PROJECT; }
    void draw_contents(EditorContext& ctx) override { (void)ctx; }
};

}
