#pragma once

namespace Skin::Diagnostics {
    std::string LoadedTextures(RE::BSLightingShaderMaterialBase* a_material);

    void LogActor(RE::Actor* a_actor, std::string_view a_when);
}  // namespace Skin::Diagnostics
