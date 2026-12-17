#include "Skin/Diagnostics.h"

#include "STL.h"
#include "Skin/Body.h"
#include "Skin/Distribution.h"

namespace {
    using Texture = RE::BSTextureSet::Texture;

    std::string_view PathKindName(const std::string_view a_path) {
        switch (Skin::Packs::ReadGamePath(a_path).kind) {
            case Skin::Packs::PathKind::kRaceFolder:
                return " (race folder)";
            case Skin::Packs::PathKind::kOwn:
                return " (own)";
            case Skin::Packs::PathKind::kVanilla:
                break;
        }

        return "";
    }

    std::string_view ExclusionName(const Skin::Distribution::Exclusion a_exclusion) {
        using Exclusion = Skin::Distribution::Exclusion;

        switch (a_exclusion) {
            case Exclusion::kOwnTextures:
                return "own skin textures";
            case Exclusion::kCotrHead:
                return "Charmers of the Reach head";
            case Exclusion::kCotrFace:
                return "Charmers of the Reach face textures";
            case Exclusion::kRsvIgnore:
                return "RSVignore keyword";
            case Exclusion::kNone:
                break;
        }

        return "none";
    }

    void LogRules(RE::Actor* a_actor) {
        const auto* const head{Skin::GetFaceHeadPart(a_actor)};
        const char* const mesh{head ? head->GetModel() : nullptr};
        const auto resolved{Skin::Distribution::Resolve(a_actor, Skin::Distribution::GetHandPick(a_actor))};

        const auto* const base{a_actor->GetActorBase()};
        const std::array<const RE::BGSKeywordForm*, 2> keywordForms{base, a_actor->GetRace()};
        std::string keywords;

        for (const auto* const form : keywordForms) {
            if (!form) continue;

            for (const auto* const keyword : form->GetKeywords()) {
                if (keyword) {
                    keywords += std::format("{}{}", keywords.empty() ? "" : ", ", keyword->GetFormEditorID());
                }
            }
        }

        logger::info("    face head part {} ({}), weight {:.1f}, voice type {}",
                     head ? stl::get_editorID(head) : "none", mesh ? mesh : "", base ? base->weight : 0.0f,
                     base && base->voiceType ? base->voiceType->GetFormEditorID() : "none");
        logger::info("    keywords on the NPC and race: {}", keywords.empty() ? "none" : keywords);
        logger::info("    left out of the rules: {} {}, own paths mapped {}, Charmers of the Reach head {}, skin {}",
                     ExclusionName(resolved.exclusion), resolved.exclusionDetail, resolved.paths.ownPaths,
                     resolved.paths.cotrHead, resolved.any ? resolved.mix.name : "default");
        logger::info("    the race's face normal map {}",
                     resolved.paths.raceHeadNormal.empty() ? "none" : resolved.paths.raceHeadNormal);
    }

    std::string TextureName(const RE::NiPointer<RE::NiSourceTexture>& a_texture) {
        if (!a_texture) return "none";

        const char* const name{a_texture->name.c_str()};

        return std::format("{}{}", name ? name : "", a_texture->rendererTexture ? "" : " (NOT LOADED)");
    }

}  // namespace

std::string Skin::Diagnostics::LoadedTextures(RE::BSLightingShaderMaterialBase* a_material) {
    if (!a_material) return {};

    auto text{std::format("diffuse {}, normal {}, specular {}", TextureName(a_material->diffuseTexture),
                          TextureName(a_material->normalTexture),
                          TextureName(a_material->specularBackLightingTexture))};

    if (a_material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen) {
        const auto* const faceGen{static_cast<RE::BSLightingShaderMaterialFacegen*>(a_material)};
        text += std::format(", subsurface {}, detail {}, tint {}", TextureName(faceGen->subsurfaceTexture),
                            TextureName(faceGen->detailTexture), TextureName(faceGen->tintTexture));
    }

    return text;
}

void Skin::Diagnostics::LogActor(RE::Actor* a_actor, const std::string_view a_when) {
    auto* const root{a_actor ? a_actor->Get3D(false) : nullptr};

    if (!root) return;

    const char* const name{a_actor->GetName()};

    logger::info("Skin textures of {} ({:08X}), {}", name ? name : "", a_actor->GetFormID(), a_when);
    LogRules(a_actor);

    std::size_t emptyOverlays{0};

    Skin::VisitGeometries(root, [&](RE::BSGeometry* a_geometry) {
        auto* const property{
            netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get())};
        auto* const material{property ? static_cast<RE::BSLightingShaderMaterialBase*>(property->material) : nullptr};
        auto* const textureSet{material ? material->textureSet.get() : nullptr};

        if (!textureSet) return RE::BSVisit::BSVisitControl::kContinue;

        const auto feature{material->GetFeature()};
        const char* const diffuse{textureSet->GetTexturePath(Texture::kDiffuse)};
        const std::string_view geometryName{a_geometry->name.c_str()};
        const std::string_view diffusePath{diffuse ? diffuse : ""};
        const bool overlay{Skin::IsOverlay(geometryName)};

        // RaceMenu keeps a geometry for each overlay slot, the unused ones show its blank texture
        if (overlay && stl::contains(diffusePath, "overlays\\default.dds")) {
            ++emptyOverlays;
            return RE::BSVisit::BSVisitControl::kContinue;
        }

        // The mouth isn't a face material, so it's found by name
        const bool mouth{stl::contains(geometryName, "teeth") || stl::contains(geometryName, "mouth") ||
                         stl::contains(geometryName, "tongue") || stl::contains(diffusePath, "mouth") ||
                         stl::contains(diffusePath, "teeth")};

        if (!mouth && feature != RE::BSShaderMaterial::Feature::kFaceGen &&
            feature != RE::BSShaderMaterial::Feature::kFaceGenRGBTint) {
            return RE::BSVisit::BSVisitControl::kContinue;
        }

        std::string paths;

        for (const auto slot : {Texture::kDiffuse, Texture::kNormal, Texture::kSubsurfaceTint, Texture::kDetailMap,
                                Texture::kMultilayer, Texture::kSpecular}) {
            const char* const path{textureSet->GetTexturePath(slot)};

            if (path && *path) {
                paths += std::format(" [{}] {}{}", std::to_underlying(slot), path, overlay ? "" : PathKindName(path));
            }
        }

        logger::info("    {} {:X} (shader {}){}", a_geometry->name.c_str(),
                     reinterpret_cast<std::uintptr_t>(a_geometry), std::to_underlying(feature), paths);
        logger::info("        loaded {}", LoadedTextures(material));

        return RE::BSVisit::BSVisitControl::kContinue;
    });

    if (emptyOverlays > 0) {
        logger::info("    {} empty RaceMenu overlay slots", emptyOverlays);
    }
}
