#include <editor/documents/material/panels/material_details_panel.h>
#include <editor/documents/material/material_document.h>
#include <editor/assets/asset_field.h>
#include <editor/ui/ui_widgets.h>
#include <core/rendering/renderer.h>
#include <imgui.h>

namespace lumen {

void MaterialDetailsPanel::_draw_warnings(EditorContext& )
{
    LMaterial& m = tab->material;

    if (m.alpha_mode == AlphaMode::MASKED && !m.mask_texture.valid()) {
        ui_warning("Masked with no mask texture: renders as opaque");
    }
}

void MaterialDetailsPanel::draw_contents(EditorContext& ctx)
{
    if (!tab) return;
    LMaterial& m = tab->material;
    bool changed = false;
    ui_field_push_style();

    if (ui_category("Info")) tab->draw_info();

    if (ui_category("Material")) {
        if (ImGui::BeginCombo("Shading Model", shading_model_name(m.shading_model))) {
            for (uint8_t i = 0; i < (uint8_t)ShadingModel::COUNT; ++i) {
                if (ImGui::Selectable(shading_model_name((ShadingModel)i), i == (uint8_t)m.shading_model)) {
                    m.shading_model = (ShadingModel)i;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginCombo("Alpha Mode", alpha_mode_name(m.alpha_mode))) {
            for (int i = (int)AlphaMode::NONE; i <= (int)AlphaMode::BLEND; ++i) {
                if (ImGui::Selectable(alpha_mode_name((AlphaMode)i), i == (int)m.alpha_mode)) {
                    m.alpha_mode = (AlphaMode)i;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        changed |= ImGui::Checkbox("Two Sided", &m.two_sided);
    }

    if (ui_category("Surface")) {
        changed |= ImGui::ColorEdit3("Color", &m.color.x, ImGuiColorEditFlags_NoInputs);
        changed |= asset_field(ctx, "Base Color", "###mat_base_tex", m.base_color_texture, AssetType::TEXTURE);
    }

    if (m.shading_model != ShadingModel::UNLIT && ui_category("Lighting")) {
        changed |= asset_field(ctx, "Normal", "###mat_normal_tex", m.normal_texture, AssetType::TEXTURE);
        if (m.normal_texture.valid()) changed |= ImGui::SliderFloat("Normal Scale", &m.normal_scale, 0.0f, 2.0f);
        changed |= ImGui::SliderFloat("Roughness", &m.roughness, 0.0f, 1.0f);
        changed |= asset_field(ctx, "Roughness Map", "###mat_rough_tex", m.roughness_texture, AssetType::TEXTURE, nullptr, &m.roughness_channel);
        changed |= ImGui::SliderFloat("Metallic", &m.metallic, 0.0f, 1.0f);
        changed |= asset_field(ctx, "Metallic Map", "###mat_metal_tex", m.metallic_texture, AssetType::TEXTURE, nullptr, &m.metallic_channel);
        changed |= asset_field(ctx, "AO Map", "###mat_ao_tex", m.ao_texture, AssetType::TEXTURE, nullptr, &m.ao_channel);
        if (m.ao_texture.valid()) changed |= ImGui::SliderFloat("AO Strength", &m.ao_strength, 0.0f, 1.0f);
    }

    if (ui_category("Emissive")) {
        changed |= ImGui::ColorEdit3("Emissive Color", &m.emissive_color.x, ImGuiColorEditFlags_NoInputs);
        changed |= asset_field(ctx, "Emissive Map", "###mat_emissive_tex", m.emissive_texture, AssetType::TEXTURE);
        changed |= ImGui::DragFloat("Intensity", &m.emissive_intensity, 0.1f, 0.0f, 100000.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    }

    if (m.alpha_mode == AlphaMode::MASKED && ui_category("Masking")) {
        changed |= asset_field(ctx, "Mask Texture", "###mat_mask_tex", m.mask_texture, AssetType::TEXTURE, nullptr, &m.mask_channel);
        changed |= ImGui::SliderFloat("Alpha Cutoff", &m.alpha_cutoff, 0.0f, 1.0f);
    }

    ui_category_flush();
    _draw_warnings(ctx);
    ui_field_pop_style();

    if (changed && ctx.renderer) ctx.renderer->materials.set(m);
}

}
