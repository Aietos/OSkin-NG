#pragma once

#include "Skin/Packs.h"

namespace Skin {
    enum Field : std::size_t {
        kDiffuse,
        kNormal,
        kSubsurface,
        kSpecular,
        kHead,
        kHeadNormal,
        kTeeth,
        kEars,
        kFemaleGenitals,
        kMaleGenitals,
        kFieldTotal
    };

    inline constexpr std::array<std::string_view, kFieldTotal> FieldNames{
        "diffuse",    "normal", "subsurface", "specular",       "head",
        "headNormal", "teeth",  "ears",       "femaleGenitals", "maleGenitals"};

    struct Mix {
        std::string name;
        const Packs::Pack* base{nullptr};
        const Packs::Pack* diffuse{nullptr};
        const Packs::Pack* normal{nullptr};
        const Packs::Pack* subsurface{nullptr};
        const Packs::Pack* specular{nullptr};
        const Packs::Pack* head{nullptr};
        const Packs::Pack* headNormal{nullptr};
        const Packs::Pack* teeth{nullptr};
        const Packs::Pack* ears{nullptr};
        const Packs::Pack* femaleGenitals{nullptr};
        const Packs::Pack* maleGenitals{nullptr};
        std::array<bool, kFieldTotal> gameParts{};

        // A mix without a base keeps the default skin for everything it doesn't set
        [[nodiscard]] bool SetsAny() const {
            if (base) return true;

            for (std::size_t field{0}; field < kFieldTotal; ++field) {
                if (Get(static_cast<Field>(field))) return true;
            }

            return false;
        }

        // None when it only sets parts anyone can have (teeth, ears, male genitals)
        [[nodiscard]] const Packs::Pack* SexPack() const {
            if (base) return base;

            for (const auto* const pack : {diffuse, normal, subsurface, specular, head, headNormal, femaleGenitals}) {
                if (pack) return pack;
            }

            return nullptr;
        }

        [[nodiscard]] const Packs::Pack*& Get(const Field a_field) {
            return const_cast<const Packs::Pack*&>(std::as_const(*this).Get(a_field));
        }

        [[nodiscard]] const Packs::Pack* const& Get(const Field a_field) const {
            switch (a_field) {
                case kDiffuse:
                    return diffuse;
                case kNormal:
                    return normal;
                case kSubsurface:
                    return subsurface;
                case kSpecular:
                    return specular;
                case kHead:
                    return head;
                case kHeadNormal:
                    return headNormal;
                case kEars:
                    return ears;
                case kFemaleGenitals:
                    return femaleGenitals;
                case kMaleGenitals:
                    return maleGenitals;
                default:
                    return teeth;
            }
        }
    };

    // Parts few setups have (Goam's ears, genitals) are only offered in the menus when a pack has their files
    [[nodiscard]] inline bool HasPacksFor(const Field a_field) {
        switch (a_field) {
            case kEars:
                return Packs::AnyHasEars();
            case kFemaleGenitals:
                return Packs::AnyHasFemaleGenitals();
            case kMaleGenitals:
                return Packs::AnyHasMaleGenitals();
            default:
                return true;
        }
    }

    struct PathRules {
        bool ownPaths{false};
        bool cotrHead{false};
        bool female{false};
        bool vampire{false};
        bool beast{false};
        bool ube{false};
        std::string raceHeadNormal;
    };

    RE::BSVisit::BSVisitControl VisitGeometries(
        RE::NiAVObject* a_object, const std::function<RE::BSVisit::BSVisitControl(RE::BSGeometry*)>& a_visit);

    std::uint32_t Apply(RE::Actor* a_actor, RE::NiAVObject* a_root, const Mix* a_mix, const PathRules& a_rules,
                        std::string_view a_source);

    struct SkinPaths {
        std::string ownPath;
        std::string cotrPath;
    };

    SkinPaths ScanSkinPaths(RE::Actor* a_actor, RE::NiAVObject* a_root);

    // Goes up each time Apply looks at an actor's 3D, which is whenever their 3D changes (for example, dressing), so
    // what was read from an actor's meshes is only read again after it moved
    std::uint64_t GetApplyCount();

    // The keys of the game's own textures (from before any swap) on the actor's meshes, of those a_isKey takes
    std::vector<std::string> WornKeys(RE::Actor* a_actor, bool (*a_isKey)(std::string_view));

    std::string WornFaceNormal(RE::Actor* a_actor);

    // RaceMenu's overlays ("Body [Ovl0]", "Face [SOvl0]") hold paint like tattoos or pubic hair from any folder, their
    // other textures are copies of the skin under them
    [[nodiscard]] inline bool IsOverlay(const std::string_view a_geometryName) {
        return a_geometryName.contains("[Ovl") || a_geometryName.contains("[SOvl");
    }

    const Packs::Pack* FaceNormalPack(const Mix& a_mix, std::string_view a_gameNormal, const PathRules& a_rules);
}  // namespace Skin
