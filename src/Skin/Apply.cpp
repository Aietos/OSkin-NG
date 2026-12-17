#include "Skin/Apply.h"

#include "STL.h"
#include "Skin/Body.h"
#include "Skin/Loader.h"

namespace {
    using Texture = RE::BSTextureSet::Texture;

    // The tint mask (kMultilayer) is never swapped
    constexpr std::array swapSlots{Texture::kDiffuse, Texture::kNormal, Texture::kSubsurfaceTint, Texture::kDetailMap,
                                   Texture::kSpecular};

    std::string Describe(RE::Actor* a_actor) {
        const char* const name{a_actor->GetName()};

        return std::format("{} ({:08X})", name ? name : "", a_actor->GetFormID());
    }

    // The game puts some textures on a material without their paths in its texture set, like a head part's texture
    // set, vanilla NPCs' face tint and the player's tint made in character creation. Reloading from the set would lose
    // them, so the slots a swap doesn't change keep what the material had
    void KeepUnchangedTextures(RE::BSLightingShaderMaterialBase* a_new, RE::BSLightingShaderMaterialBase* a_old,
                               const std::array<bool, Texture::kTotal>& a_changed) {
        using TexturePointer = RE::NiPointer<RE::NiSourceTexture>;

        const auto keep = [&](const Texture a_slot, TexturePointer& a_to, const TexturePointer& a_from) {
            if (!a_changed[a_slot] && a_from) {
                a_to = a_from;
            }
        };

        keep(Texture::kDiffuse, a_new->diffuseTexture, a_old->diffuseTexture);
        keep(Texture::kNormal, a_new->normalTexture, a_old->normalTexture);
        keep(Texture::kSpecular, a_new->specularBackLightingTexture, a_old->specularBackLightingTexture);

        if (a_new->GetFeature() != RE::BSShaderMaterial::Feature::kFaceGen) return;

        auto* const newFace{static_cast<RE::BSLightingShaderMaterialFacegen*>(a_new)};
        auto* const oldFace{static_cast<RE::BSLightingShaderMaterialFacegen*>(a_old)};

        newFace->tintTexture = oldFace->tintTexture;
        keep(Texture::kSubsurfaceTint, newFace->subsurfaceTexture, oldFace->subsurfaceTexture);
        keep(Texture::kDetailMap, newFace->detailTexture, oldFace->detailTexture);
    }

    // The game's textures, so a swap can be undone. Each actor's part remembers its own, since a pack's female file
    // can stand in for any race folder. The first one seen for each key is the fallback
    std::atomic<std::uint64_t> g_applyCount{0};

    std::mutex g_originalsLock;
    std::unordered_map<std::string, std::string> g_originals;
    std::unordered_map<RE::FormID, std::unordered_map<std::string, std::string>> g_partOriginals;

    std::string PartKey(const RE::BSGeometry* a_geometry, const std::string& a_packKey) {
        return std::format("{}|{}", a_geometry->name.c_str(), a_packKey);
    }

    void RememberOriginal(const std::string& a_key, const char* a_path) {
        std::lock_guard lock{g_originalsLock};

        g_originals.try_emplace(a_key, a_path);
    }

    void RememberSwap(const RE::FormID a_actor, const RE::BSGeometry* a_geometry, const std::string& a_packKey,
                      const std::string& a_original) {
        std::lock_guard lock{g_originalsLock};

        g_partOriginals[a_actor].insert_or_assign(PartKey(a_geometry, a_packKey), a_original);
    }

    std::optional<std::string> FindPartOriginal(const RE::FormID a_actor, const RE::BSGeometry* a_geometry,
                                                const std::string& a_key) {
        std::lock_guard lock{g_originalsLock};

        const auto actor{g_partOriginals.find(a_actor)};

        if (actor == g_partOriginals.end()) return std::nullopt;

        if (const auto part{actor->second.find(PartKey(a_geometry, a_key))}; part != actor->second.end()) {
            return part->second;
        }

        // A mesh's name can change after a swap (TNG's skin pieces carry a form ID it makes again), and the same
        // texture on one actor always replaced the same original
        const auto suffix{std::format("|{}", a_key)};

        for (const auto& [part, original] : actor->second) {
            if (part.ends_with(suffix)) return original;
        }

        return std::nullopt;
    }

    std::string FindOriginal(const RE::FormID a_actor, const RE::BSGeometry* a_geometry, const std::string& a_key) {
        if (auto original{FindPartOriginal(a_actor, a_geometry, a_key)}) return std::move(*original);

        std::lock_guard lock{g_originalsLock};

        const auto original{g_originals.find(a_key)};

        return original == g_originals.end() ? std::string{} : original->second;
    }

    struct Source {
        bool fromPack{false};
        std::string original;
    };

    // A linked pack's folder can also be what the game gives an NPC, as with RSV's own skins, so a linked file is
    // only a swap when this actor's part has a record of it
    Source ReadSource(const RE::FormID a_actor, const RE::BSGeometry* a_geometry, const char* a_path,
                      const std::string& a_key) {
        if (!Skin::Packs::IsPackPath(a_path)) return {.original = a_path};

        if (!Skin::Packs::IsLinkedPath(a_path)) return {true, FindOriginal(a_actor, a_geometry, a_key)};

        if (auto original{FindPartOriginal(a_actor, a_geometry, a_key)}) return {true, std::move(*original)};

        return {.original = a_path};
    }

    Skin::Field ChannelField(const Texture a_slot) {
        switch (a_slot) {
            case Texture::kDiffuse:
                return Skin::kDiffuse;
            case Texture::kNormal:
                return Skin::kNormal;
            case Texture::kSubsurfaceTint:
                return Skin::kSubsurface;
            case Texture::kSpecular:
                return Skin::kSpecular;
            default:
                return Skin::kFieldTotal;
        }
    }

    struct Found {
        const Skin::Packs::Pack* pack{nullptr};
        const std::string* texture{nullptr};
        const std::string* key{nullptr};
    };

    // Keys tried in turn, a group's keys stand for the same file so each source tries all of them
    struct KeyGroup {
        std::vector<std::string> keys;
    };

    using KeyGroups = std::vector<KeyGroup>;

    std::optional<Found> FindForKeys(const Skin::Mix& a_mix, const Texture a_slot, const bool a_face,
                                     const KeyGroup& a_group, const float a_weight) {
        const auto& keys{a_group.keys};

        const auto find = [&](const Skin::Packs::Pack& a_pack) -> std::optional<Found> {
            for (const auto& key : keys) {
                if (const auto* const texture{Skin::Packs::Find(a_pack, key, a_weight)}) {
                    return Found{&a_pack, texture, &key};
                }
            }

            return std::nullopt;
        };

        const auto& first{keys.front()};
        const auto part{first.starts_with("mouth\\")             ? Skin::kTeeth
                        : Skin::Packs::IsFemaleGenitalKey(first) ? Skin::kFemaleGenitals
                        : Skin::Packs::IsMaleGenitalKey(first)   ? Skin::kMaleGenitals
                                                                 : Skin::kFieldTotal};

        // The ears are part of the head, their textures only fit their own mesh. Genitals without their own pack
        // follow the body's channels, teeth aren't skin and come whole from the teeth pack or the base
        const auto channel{part == Skin::kTeeth ? Skin::kFieldTotal : ChannelField(a_slot)};
        const auto fields{Skin::Packs::IsEarKey(first)
                              ? std::array{Skin::kEars, Skin::kHead, Skin::kFieldTotal, Skin::kFieldTotal}
                              : std::array{a_face && a_slot == Texture::kNormal ? Skin::kHeadNormal : Skin::kFieldTotal,
                                           a_face ? Skin::kHead : Skin::kFieldTotal, part, channel}};

        for (const auto field : fields) {
            if (field == Skin::kFieldTotal) continue;

            if (a_mix.gameParts[field]) return Found{};

            if (const auto* const pack{a_mix.Get(field)}) {
                if (auto found{find(*pack)}) return found;
            }
        }

        if (a_mix.base) return find(*a_mix.base);

        return std::nullopt;
    }

    Found FindTexture(const Skin::Mix& a_mix, const Texture a_slot, const bool a_face, const KeyGroups& a_groups,
                      const float a_weight) {
        for (const auto& group : a_groups) {
            if (const auto found{FindForKeys(a_mix, a_slot, a_face, group, a_weight)}) return *found;
        }

        return {};
    }

    std::optional<std::string_view> BodyEnding(const Texture a_slot) {
        switch (a_slot) {
            case Texture::kDiffuse:
                return "";
            case Texture::kNormal:
                return "_msn";
            case Texture::kSubsurfaceTint:
                return "_sk";
            case Texture::kSpecular:
                return "_s";
            default:
                return std::nullopt;
        }
    }

    KeyGroups LookupKeys(const std::string& a_gamePath, const bool a_skin, const bool a_head, const bool a_faceHead,
                         const Skin::PathRules& a_rules, const Texture a_slot) {
        using Kind = Skin::Packs::PathKind;

        const auto game{Skin::Packs::ReadGamePath(a_gamePath)};

        // A Charmers of the Reach head has its own UVs, only a file a pack has for its exact path can fit it
        if (a_head && a_rules.cotrHead) {
            return game.kind == Kind::kVanilla ? KeyGroups{} : KeyGroups{{.keys = {game.key}}};
        }

        KeyGroups groups{{.keys = {game.key}}};

        // A vampire's FaceGen was made with the vampire face files or the living ones, a pack's vampire files come
        // first either way
        if (const auto face{a_head && a_rules.vampire ? Skin::Packs::ReadFaceKey(game.key) : std::nullopt}) {
            auto& keys{groups.front().keys};

            keys = {face->vampire};

            for (const auto* const key : {&game.key, &face->living}) {
                if (std::ranges::find(keys, *key) == keys.end()) {
                    keys.push_back(*key);
                }
            }
        }

        if (a_skin && game.kind == Kind::kRaceFolder) {
            groups.push_back({.keys = {game.raceKey}});
        }

        if (game.kind != Kind::kOwn || !a_rules.ownPaths) return groups;

        const bool headNormal{a_skin && Skin::Packs::IsHeadNormalKey(game.key)};

        // Beast races' heads are their own meshes
        if (headNormal && a_rules.beast) return groups;

        const auto bodyEnding{a_rules.beast ? std::nullopt : BodyEnding(a_slot)};

        for (auto& key : Skin::Packs::OwnPathKeys(game.key, a_skin, a_rules.female, bodyEnding)) {
            groups.push_back({.keys = {std::move(key)}});
        }

        if (a_faceHead && a_slot == Texture::kNormal && !a_rules.beast && !a_rules.ube &&
            !a_rules.raceHeadNormal.empty() && Skin::Packs::ReadGamePath(a_rules.raceHeadNormal).kind != Kind::kOwn) {
            for (auto& group : LookupKeys(a_rules.raceHeadNormal, a_skin, a_head, false, a_rules, a_slot)) {
                groups.push_back(std::move(group));
            }
        }

        return groups;
    }

    std::mutex g_mappedLock;
    std::unordered_set<std::string> g_mappedLogged;

    void LogMapped(const std::string& a_gamePath, const Found& a_found) {
        {
            std::lock_guard lock{g_mappedLock};

            if (!g_mappedLogged.insert(a_gamePath).second) return;
        }

        logger::info("{} takes {} from {}", a_gamePath, *a_found.texture, a_found.pack->name);
    }

    std::pair<RE::BSLightingShaderProperty*, RE::BSLightingShaderMaterialBase*> LightingMaterial(
        RE::BSGeometry* a_geometry) {
        auto* const property{
            netimmerse_cast<RE::BSLightingShaderProperty*>(a_geometry->GetGeometryRuntimeData().shaderProperty.get())};
        auto* const material{property ? static_cast<RE::BSLightingShaderMaterialBase*>(property->material) : nullptr};

        return {property, material && material->textureSet ? material : nullptr};
    }

    RE::NiSourceTexture* LoadedTexture(RE::BSLightingShaderMaterialBase* a_material, const Texture a_slot) {
        switch (a_slot) {
            case Texture::kDiffuse:
                return a_material->diffuseTexture.get();
            case Texture::kNormal:
                return a_material->normalTexture.get();
            case Texture::kSpecular:
                return a_material->specularBackLightingTexture.get();
            default:
                break;
        }

        if (a_material->GetFeature() != RE::BSShaderMaterial::Feature::kFaceGen) return nullptr;

        auto* const faceGen{static_cast<RE::BSLightingShaderMaterialFacegen*>(a_material)};

        if (a_slot == Texture::kSubsurfaceTint) return faceGen->subsurfaceTexture.get();

        if (a_slot == Texture::kDetailMap) return faceGen->detailTexture.get();

        return nullptr;
    }

    // The game puts a head part's texture set on the face's material and leaves the mesh's own paths in its texture
    // set, so a head can show files its texture set doesn't name (Khajiit Overhaul's heads name files that don't exist)
    std::string GamePath(RE::BSLightingShaderMaterialBase* a_material, const Texture a_slot) {
        const char* const path{a_material->textureSet->GetTexturePath(a_slot)};

        if (!path || !*path) return {};

        const auto* const loaded{LoadedTexture(a_material, a_slot)};
        const char* const loadedName{loaded ? loaded->name.c_str() : nullptr};
        const auto name{Skin::Packs::Normalize(loadedName ? loadedName : "")};

        // The game's stand-ins for missing files have names like BSShader_DefNormalMap
        if (!name.ends_with(".dds")) return path;

        const auto relative{Skin::Packs::TexturesRelative(name)};

        if (relative == Skin::Packs::TexturesRelative(Skin::Packs::Normalize(path))) return path;

        return std::format("textures\\{}", relative);
    }

    bool IsSkinMaterial(const RE::BSLightingShaderMaterialBase* a_material) {
        const auto feature{a_material->GetFeature()};

        return feature == RE::BSShaderMaterial::Feature::kFaceGen ||
               feature == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
    }

    // RaceMenu's face overlays copy the face's textures onto Skin Tint geometry named "Face [Ovl0]" or "Face [SOvl0]"
    bool IsOnHead(const RE::BSGeometry* a_geometry, const RE::BSLightingShaderMaterialBase* a_material) {
        return a_material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen ||
               std::string_view{a_geometry->name.c_str()}.starts_with("Face [");
    }

    // Adapted from SkinTXST in powerof3's Papyrus Extender
    void SwapMaterial(RE::BSGeometry* a_geometry, RE::BSLightingShaderProperty* a_property,
                      RE::BSLightingShaderMaterialBase* a_material,
                      const std::array<const char*, Texture::kTotal>& a_paths,
                      const std::array<bool, Texture::kTotal>& a_changed) {
        auto* const material{static_cast<RE::BSLightingShaderMaterialBase*>(a_material->Create())};

        if (!material) return;

        auto* const textureSet{RE::BSShaderTextureSet::Create()};

        if (!textureSet) {
            material->~BSLightingShaderMaterialBase();
            RE::free(material);

            return;
        }

        for (std::uint32_t slot = 0; slot < Texture::kTotal; ++slot) {
            if (a_paths[slot]) {
                textureSet->SetTexturePath(static_cast<Texture>(slot), a_paths[slot]);
            }
        }

        material->CopyMembers(a_material);
        material->ClearTextures();
        material->OnLoadTextureSet(0, textureSet);
        KeepUnchangedTextures(material, a_material, a_changed);

        a_property->SetMaterial(material, true);
        a_property->SetupGeometry(a_geometry);
        a_property->FinishSetupGeometry(a_geometry);

        material->~BSLightingShaderMaterialBase();
        RE::free(material);
    }

    struct Change {
        RE::NiPointer<RE::BSGeometry> geometry;
        RE::NiPointer<RE::BSLightingShaderProperty> property;
        std::array<std::string, Texture::kTotal> targets;
        std::vector<std::pair<std::string, std::string>> swaps;
    };

    std::optional<Change> Plan(RE::Actor* a_actor, RE::BSGeometry* a_geometry, RE::BSLightingShaderProperty* a_property,
                               RE::BSLightingShaderMaterialBase* a_material, const Skin::Mix* a_mix,
                               const Skin::PathRules& a_rules, const std::string_view a_faceName) {
        const bool face{a_material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen};
        const bool skin{IsSkinMaterial(a_material)};
        const bool head{skin && IsOnHead(a_geometry, a_material)};
        const std::string_view name{a_geometry->name.c_str()};
        const bool faceHead{head &&
                            ((!a_faceName.empty() && stl::cmp(name, a_faceName)) || name.starts_with("Face ["))};
        const auto* const base{a_actor->GetActorBase()};
        const float weight{base ? base->weight : 0.0f};
        Change change{.geometry = RE::NiPointer{a_geometry}, .property = RE::NiPointer{a_property}};

        for (const auto slot : swapSlots) {
            const auto path{GamePath(a_material, slot)};

            if (path.empty()) continue;

            const auto key{Skin::Packs::ToPackKey(path)};
            const auto [fromPack, original]{ReadSource(a_actor->GetFormID(), a_geometry, path.c_str(), key)};

            // The game's own file in a linked folder keys like the pack's file, so it's remembered by its own path
            if (!fromPack) {
                RememberOriginal(Skin::Packs::IsLinkedPath(path) ? Skin::Packs::ReadGamePath(path).key : key,
                                 path.c_str());
            }

            // Looked up by the game's original texture, so race folders still work after a swap
            const auto keys{original.empty() ? KeyGroups{{.keys = {key}}}
                                             : LookupKeys(original, skin, head, faceHead, a_rules, slot)};
            const auto found{a_mix ? FindTexture(*a_mix, slot, face || faceHead, keys, weight) : Found{}};
            const auto* const texture{found.texture};
            const std::string target{texture ? *texture : fromPack ? original : std::string{}};

            if (texture && found.key != &keys.front().keys.front()) {
                LogMapped(original, found);
            }

            if (target.empty() || stl::cmp(target, path)) continue;

            if (texture && !original.empty()) {
                change.swaps.emplace_back(Skin::Packs::ToPackKey(*texture), original);
            }

            change.targets[slot] = target;
        }

        if (std::ranges::all_of(change.targets, &std::string::empty)) return std::nullopt;

        return change;
    }

    bool Swap(RE::Actor* a_actor, const Change& a_change) {
        // Read again, an earlier swap may have changed it
        auto* const material{static_cast<RE::BSLightingShaderMaterialBase*>(a_change.property->material)};

        if (!material || !material->textureSet) return false;

        std::array<std::string, Texture::kTotal> kept;
        std::array<const char*, Texture::kTotal> paths{};
        std::array<bool, Texture::kTotal> changed{};

        for (std::uint32_t slot = 0; slot < Texture::kTotal; ++slot) {
            const auto& target{a_change.targets[slot]};
            changed[slot] = !target.empty();

            if (target.empty()) {
                kept[slot] = GamePath(material, static_cast<Texture>(slot));
            }

            const auto& path{target.empty() ? kept[slot] : target};
            paths[slot] = path.empty() ? nullptr : path.c_str();
        }

        for (const auto& [packKey, original] : a_change.swaps) {
            RememberSwap(a_actor->GetFormID(), a_change.geometry.get(), packKey, original);
        }

        SwapMaterial(a_change.geometry.get(), a_change.property.get(), material, paths, changed);

        return true;
    }
}  // namespace

RE::BSVisit::BSVisitControl Skin::VisitGeometries(
    RE::NiAVObject* a_object, const std::function<RE::BSVisit::BSVisitControl(RE::BSGeometry*)>& a_visit) {
    if (!a_object) return RE::BSVisit::BSVisitControl::kContinue;

    if (auto* const geometry{a_object->AsGeometry()}) return a_visit(geometry);

    auto* const node{a_object->AsNode()};

    if (!node) return RE::BSVisit::BSVisitControl::kContinue;

    std::vector<RE::NiPointer<RE::NiAVObject>> children;
    children.reserve(node->GetChildren().size());

    for (const auto& child : node->GetChildren()) {
        if (child) {
            children.push_back(child);
        }
    }

    for (const auto& child : children) {
        if (VisitGeometries(child.get(), a_visit) == RE::BSVisit::BSVisitControl::kStop) {
            return RE::BSVisit::BSVisitControl::kStop;
        }
    }

    return RE::BSVisit::BSVisitControl::kContinue;
}

std::uint32_t Skin::Apply(RE::Actor* a_actor, RE::NiAVObject* a_root, const Mix* a_mix, const PathRules& a_rules,
                          const std::string_view a_source) {
    if (!a_actor || !a_root) return 0;

    ++g_applyCount;

    const std::string_view skin{a_mix ? std::string_view{a_mix->name} : "their default skin"};
    const auto* const face{GetFaceHeadPart(a_actor)};
    const std::string_view faceName{face ? face->formEditorID.c_str() : ""};
    std::uint32_t materials{0};
    std::vector<Change> changes;

    Skin::VisitGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
        const auto [property, material]{LightingMaterial(a_geometry)};

        if (!material) return RE::BSVisit::BSVisitControl::kContinue;

        ++materials;

        if (auto change{Plan(a_actor, a_geometry, property, material, a_mix, a_rules, faceName)}) {
            changes.push_back(std::move(*change));
        }

        return RE::BSVisit::BSVisitControl::kContinue;
    });

    if (changes.empty()) {
        if (Loader::CanWait()) {
            Loader::Forget(a_actor, a_root);
        }

        return 0;
    }

    // Held until the swap is done, so the game keeps them in memory
    std::vector<RE::NiPointer<RE::NiTexture>> textures;
    const bool wait{Loader::CanWait()};

    if (wait || Loader::MustDefer()) {
        std::vector<std::string> paths;

        for (const auto& change : changes) {
            for (const auto& target : change.targets) {
                if (!target.empty() && std::ranges::find(paths, target) == paths.end()) {
                    paths.push_back(target);
                }
            }
        }

        if (!Loader::Request(paths, textures)) {
            if (wait) {
                Loader::Wait(a_actor, a_root, a_source, skin, std::move(paths), std::move(textures));
            } else {
                logger::info("{} {}: put off until the textures of {} are loaded", a_source, Describe(a_actor), skin);
                Loader::Defer(a_actor, a_root, a_source, std::move(paths), std::move(textures));
            }

            return 0;
        }

        if (wait) {
            Loader::Forget(a_actor, a_root);
        }
    }

    std::uint32_t swapped{0};

    for (const auto& change : changes) {
        if (Swap(a_actor, change)) {
            ++swapped;
        }
    }

    if (swapped == 0) return 0;

    logger::info("{} {}: swapped {} of {} materials to {}", a_source, Describe(a_actor), swapped, materials, skin);

    if (a_source.starts_with("Preview") || a_source.starts_with("Menu")) {
        for (const auto& change : changes) {
            if (IsOverlay(change.geometry->name.c_str())) continue;

            std::string files;

            for (std::uint32_t slot = 0; slot < Texture::kTotal; ++slot) {
                if (!change.targets[slot].empty()) {
                    files += std::format(" [{}] {}", slot, change.targets[slot]);
                }
            }

            logger::info("    {}:{}", change.geometry->name.c_str(), files);
        }
    }

    return swapped;
}

Skin::SkinPaths Skin::ScanSkinPaths(RE::Actor* a_actor, RE::NiAVObject* a_root) {
    SkinPaths paths;

    if (!a_actor || !a_root) return paths;

    const auto* const face{GetFaceHeadPart(a_actor)};
    const std::string_view faceName{face ? face->formEditorID.c_str() : ""};

    Skin::VisitGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
        const auto [property, material]{LightingMaterial(a_geometry)};

        // The mouth is the teeth part, and UBE's (a FaceGen shader) uses textures from a !COR\Mouth folder
        const std::string_view name{a_geometry->name.c_str()};

        if (!material || !IsSkinMaterial(material) || stl::contains(name, "mouth") || IsOverlay(name)) {
            return RE::BSVisit::BSVisitControl::kContinue;
        }

        if (material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen && !faceName.empty() &&
            !stl::cmp(name, faceName)) {
            return RE::BSVisit::BSVisitControl::kContinue;
        }

        const bool head{IsOnHead(a_geometry, material)};

        for (const auto slot : swapSlots) {
            const auto path{GamePath(material, slot)};

            if (path.empty()) continue;

            const auto original{
                ReadSource(a_actor->GetFormID(), a_geometry, path.c_str(), Packs::ToPackKey(path)).original};

            if (original.empty()) continue;

            if (paths.ownPath.empty() && Packs::ReadGamePath(original).kind == Packs::PathKind::kOwn) {
                paths.ownPath = original;
            }

            if (head && paths.cotrPath.empty() && Packs::IsCotrPath(original)) {
                paths.cotrPath = original;
            }
        }

        return RE::BSVisit::BSVisitControl::kContinue;
    });

    return paths;
}

std::uint64_t Skin::GetApplyCount() { return g_applyCount.load(); }

std::vector<std::string> Skin::WornKeys(RE::Actor* a_actor, bool (*a_isKey)(std::string_view)) {
    std::vector<std::string> keys;
    auto* const root{a_actor ? a_actor->Get3D(false) : nullptr};

    if (!root) return keys;

    Skin::VisitGeometries(root, [&](RE::BSGeometry* a_geometry) {
        const auto [property, material]{LightingMaterial(a_geometry)};

        if (!material || IsOverlay(a_geometry->name.c_str())) return RE::BSVisit::BSVisitControl::kContinue;

        for (const auto slot : swapSlots) {
            const auto path{GamePath(material, slot)};

            if (path.empty()) continue;

            const auto original{
                ReadSource(a_actor->GetFormID(), a_geometry, path.c_str(), Packs::ToPackKey(path)).original};

            if (original.empty()) continue;

            auto key{Packs::ReadGamePath(original).key};

            if (a_isKey(key) && std::ranges::find(keys, key) == keys.end()) {
                keys.push_back(std::move(key));
            }
        }

        return RE::BSVisit::BSVisitControl::kContinue;
    });

    return keys;
}

std::string Skin::WornFaceNormal(RE::Actor* a_actor) {
    auto* const root{a_actor ? a_actor->Get3D(false) : nullptr};
    const auto* const face{root ? GetFaceHeadPart(a_actor) : nullptr};
    const std::string_view faceName{face ? face->formEditorID.c_str() : ""};
    std::string normal;

    if (faceName.empty()) return normal;

    Skin::VisitGeometries(root, [&](RE::BSGeometry* a_geometry) {
        const auto [property, material]{LightingMaterial(a_geometry)};

        if (!material || material->GetFeature() != RE::BSShaderMaterial::Feature::kFaceGen ||
            !stl::cmp(std::string_view{a_geometry->name.c_str()}, faceName)) {
            return RE::BSVisit::BSVisitControl::kContinue;
        }

        if (const auto path{GamePath(material, Texture::kNormal)}; !path.empty()) {
            normal = ReadSource(a_actor->GetFormID(), a_geometry, path.c_str(), Packs::ToPackKey(path)).original;
        }

        return RE::BSVisit::BSVisitControl::kStop;
    });

    return normal;
}

const Skin::Packs::Pack* Skin::FaceNormalPack(const Mix& a_mix, const std::string_view a_gameNormal,
                                              const PathRules& a_rules) {
    // Only which pack gives it, head normal maps have no weight steps
    return FindTexture(a_mix, Texture::kNormal, true,
                       LookupKeys(std::string{a_gameNormal}, true, true, true, a_rules, Texture::kNormal), 0.0f)
        .pack;
}
