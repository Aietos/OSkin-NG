#include "Skin/Distribution.h"

#include "API/Links.h"
#include "Config/Config.h"
#include "Preview/Preview.h"
#include "STL.h"
#include "Skin/Body.h"
#include "Skin/Diagnostics.h"

namespace {
    constexpr std::uint32_t ActorsRecord{'ACTS'};
    constexpr std::uint32_t ActorsVersion{2};

    // What the save keeps of an actor. Rule picks come from the config, so they aren't kept
    struct State {
        std::optional<std::string> handPick;
        std::uint32_t seed{0};
    };

    // Skins are applied on the main thread and on the threads that load NPCs at the same time
    std::mutex g_lock;
    std::unordered_map<RE::FormID, State> g_states;
    std::uint32_t g_globalSeed{0};
    std::unordered_map<RE::FormID, std::string> g_shownNames;
    std::unordered_map<RE::FormID, Skin::SkinPaths> g_paths;
    std::unordered_map<RE::FormID, std::string> g_loggedExclusions;

    // The mix the menu is making. The copy's skin hooks may read it from the threads that load NPCs
    constexpr std::string_view DraftPrefix{"<OSkin draft "};
    std::mutex g_draftLock;
    Skin::Mix g_draft;
    std::uint32_t g_draftCount{0};

    bool IsTarget(RE::Actor* a_actor) {
        return a_actor->GetActorBase() && a_actor->HasKeywordString("ActorTypeNPC") && !a_actor->IsChild();
    }

    // A leveled actor's temporary base can't be named, so the leveled pick and the placed record follow
    std::vector<const RE::TESNPC*> GetLookupNPCs(RE::Actor* a_actor) {
        std::vector<const RE::TESNPC*> npcs;

        const auto addWithTemplates = [&](const RE::TESForm* a_form) {
            for (int depth{0}; a_form && depth < 16; ++depth) {
                const auto* const npc{a_form->As<RE::TESNPC>()};

                if (!npc) break;

                if (std::ranges::find(npcs, npc) == npcs.end()) npcs.push_back(npc);

                if (npc->actorData.templateUseFlags.none(RE::ACTOR_BASE_DATA::TEMPLATE_USE_FLAG::kTraits)) break;

                a_form = npc->baseTemplateForm;
            }
        };

        addWithTemplates(a_actor->GetActorBase());

        if (const auto* const leveled{a_actor->extraList.GetByType<RE::ExtraLeveledCreature>()}) {
            addWithTemplates(leveled->templateBase);
            addWithTemplates(leveled->originalBase);
        }

        return npcs;
    }

    std::uint64_t HashBytes(std::uint64_t a_hash, const void* a_data, const std::size_t a_size) {
        const auto* const bytes{static_cast<const std::uint8_t*>(a_data)};

        for (std::size_t i = 0; i < a_size; ++i) {
            a_hash ^= bytes[i];
            a_hash *= 0x100000001b3;
        }

        return a_hash;
    }

    std::uint64_t HashText(const std::uint64_t a_hash, const std::string_view a_text) {
        return HashBytes(a_hash, a_text.data(), a_text.size());
    }

    // Spreads the bits, so close inputs give scores far apart
    std::uint64_t Mix64(std::uint64_t a_value) {
        a_value ^= a_value >> 30;
        a_value *= 0xbf58476d1ce4e5b9;
        a_value ^= a_value >> 27;
        a_value *= 0x94d049bb133111eb;
        a_value ^= a_value >> 31;

        return a_value;
    }

    // The same in every save and load order, a placed actor by plugin and ID, one made in game by FormID
    std::uint64_t ActorKey(RE::Actor* a_actor) {
        constexpr std::uint64_t start{0xcbf29ce484222325};

        if (const auto* const file{a_actor->IsDynamicForm() ? nullptr : a_actor->GetFile(0)}) {
            const auto local{a_actor->GetLocalFormID()};

            return HashBytes(HashText(start, file->GetFilename()), &local, sizeof(local));
        }

        const auto formID{a_actor->GetFormID()};

        return HashBytes(start, &formID, sizeof(formID));
    }

    struct Subject {
        std::uint64_t key{0};
        std::uint32_t seed{0};
        const RE::TESNPC* base{nullptr};
        const RE::TESRace* raceForm{nullptr};
        bool female{false};
        bool player{false};
        bool ube{false};
        bool vampire{false};
        bool beast{false};
        bool cotrHead{false};
        bool rsvIgnore{false};
        bool teethIgnore{false};
        float weight{0.0f};
        std::string headMesh;
        std::string raceHeadNormal;
        std::string race;
        std::string actorClass;
        std::string voiceType;
        std::string preset;
        std::vector<const RE::TESNPC*> lookupNPCs;
        std::vector<RE::FormID> lookupIDs;
        const Skin::Mix* baseSkin{nullptr};
    };

    Subject MakeSubject(RE::Actor* a_actor, const bool a_presets) {
        auto* const base{a_actor->GetActorBase()};
        Subject subject{.key = ActorKey(a_actor), .base = base, .player = a_actor->IsPlayerRef()};

        if (!base) return subject;

        {
            std::lock_guard lock{g_lock};

            const auto state{g_states.find(a_actor->GetFormID())};
            subject.seed = g_globalSeed ^ (state != g_states.end() ? state->second.seed : 0);
        }

        subject.female = base->GetSex() == RE::SEX::kFemale;
        subject.ube = Skin::IsUBE(a_actor);
        subject.weight = base->weight;
        subject.raceForm = a_actor->GetRace();
        subject.race = subject.raceForm ? stl::get_editorID(subject.raceForm) : std::string{};
        subject.actorClass = base->npcClass ? stl::get_editorID(base->npcClass) : std::string{};
        subject.voiceType = base->voiceType ? base->voiceType->GetFormEditorID() : "";
        subject.lookupNPCs = GetLookupNPCs(a_actor);

        for (const auto* const npc : subject.lookupNPCs) {
            subject.lookupIDs.push_back(npc->GetFormID());
        }

        if (a_presets) {
            subject.preset = API::OBody::GetPreset(a_actor);
        }

        // Vampire races have the keyword, some vampires only have the faction
        static const auto* const vampireFaction{RE::TESForm::LookupByEditorID<RE::TESFaction>("DLC1VampireFaction")};

        subject.vampire = a_actor->HasKeywordString("Vampire") ||
                          (vampireFaction && std::ranges::any_of(base->factions, [](const RE::FACTION_RANK& a_rank) {
                               return a_rank.faction == vampireFaction;
                           }));

        subject.beast = subject.raceForm && subject.raceForm->HasKeywordString("IsBeastRace");

        if (const auto* const head{Skin::GetFaceHeadPart(a_actor)}) {
            const char* const model{head->GetModel()};

            subject.headMesh = model ? model : "";
            subject.cotrHead = Skin::Packs::IsCotrPath(subject.headMesh);
        }

        // Not the actor's race, which a script may have changed since the face was made
        auto* const faceNPC{base->GetRootFaceNPC()};
        const auto* const raceFace{Skin::GetRaceFaceHeadPart(faceNPC->race, faceNPC->GetSex() == RE::SEX::kFemale)};
        const char* const raceNormal{raceFace && raceFace->textureSet
                                         ? raceFace->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kNormal)
                                         : nullptr};

        subject.raceHeadNormal = raceNormal ? raceNormal : "";

        // The keywords NPC mods give with SPID to be left out of Racial Skin Variance
        subject.rsvIgnore = a_actor->HasKeywordString("RSVignore");
        subject.teethIgnore = a_actor->HasKeywordString("TEETHignore");

        return subject;
    }

    bool NamesNpc(const Parser::Rule& a_rule, const Subject& a_subject) {
        return a_rule.byNpc && std::ranges::any_of(a_subject.lookupIDs, [&](const RE::FormID a_formID) {
                   return a_rule.npcs.contains(a_formID);
               });
    }

    Skin::SkinPaths GetPaths(RE::Actor* a_actor, RE::Actor* a_rulesActor) {
        std::lock_guard lock{g_lock};

        Skin::SkinPaths paths;

        for (const auto* const actor : {a_actor, a_rulesActor}) {
            const auto known{actor ? g_paths.find(actor->GetFormID()) : g_paths.end()};

            if (known == g_paths.end()) continue;

            if (paths.ownPath.empty()) paths.ownPath = known->second.ownPath;

            if (paths.cotrPath.empty()) paths.cotrPath = known->second.cotrPath;
        }

        return paths;
    }

    // While the 3D is built its parts are put on one by one, some later than the rest (SOS genitals), so what each
    // shows adds up. A scan of the whole 3D replaces it
    bool RememberPaths(RE::Actor* a_actor, Skin::SkinPaths a_paths, const bool a_whole) {
        std::lock_guard lock{g_lock};

        auto& known{g_paths[a_actor->GetFormID()]};

        if (a_whole) {
            const bool changed{known.ownPath.empty() != a_paths.ownPath.empty() ||
                               known.cotrPath.empty() != a_paths.cotrPath.empty()};

            known = std::move(a_paths);

            return changed;
        }

        const bool added{(known.ownPath.empty() && !a_paths.ownPath.empty()) ||
                         (known.cotrPath.empty() && !a_paths.cotrPath.empty())};

        if (known.ownPath.empty()) known.ownPath = std::move(a_paths.ownPath);

        if (known.cotrPath.empty()) known.cotrPath = std::move(a_paths.cotrPath);

        return added;
    }

    bool IsUnder(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root) {
        for (const auto* node{a_object}; node; node = node->parent) {
            if (node == a_root) return true;
        }

        return false;
    }

    std::pair<Skin::Distribution::Exclusion, std::string> FindExclusion(const Subject& a_subject,
                                                                        const Skin::SkinPaths& a_paths,
                                                                        const Parser::Config& a_config) {
        using Exclusion = Skin::Distribution::Exclusion;

        if (!a_config.DoExcludedNpcsGetSkins()) {
            if (a_subject.cotrHead) return {Exclusion::kCotrHead, a_subject.headMesh};

            if (!a_paths.cotrPath.empty()) return {Exclusion::kCotrFace, a_paths.cotrPath};

            if (a_subject.rsvIgnore) return {Exclusion::kRsvIgnore, "RSVignore"};
        }

        if (!a_paths.ownPath.empty() && !a_config.DoOwnTexturesGetSkins()) {
            return {Exclusion::kOwnTextures, a_paths.ownPath};
        }

        return {Exclusion::kNone, {}};
    }

    bool HasName(const std::vector<std::string>& a_names, const std::string_view a_name) {
        return std::ranges::any_of(a_names, [=](const std::string& a_listed) { return stl::cmp(a_listed, a_name); });
    }

    bool HasFiles(const Skin::Packs::Pack* a_pack, bool (*a_isKey)(std::string_view)) {
        return a_pack && std::ranges::any_of(a_pack->textures | std::views::keys, a_isKey);
    }

    bool IsMouthKey(const std::string_view a_key) { return a_key.starts_with("mouth\\"); }

    bool HasMouthFiles(const Skin::Mix& a_skin) {
        return !a_skin.gameParts[Skin::kTeeth] && HasFiles(a_skin.teeth ? a_skin.teeth : a_skin.base, IsMouthKey);
    }

    bool HasEarFiles(const Skin::Mix& a_skin) {
        if (a_skin.gameParts[Skin::kEars] || (!a_skin.ears && a_skin.gameParts[Skin::kHead])) return false;

        return HasFiles(a_skin.ears ? a_skin.ears : a_skin.head ? a_skin.head : a_skin.base, Skin::Packs::IsEarKey);
    }

    bool HasFiles(const Skin::Mix& a_skin, const Skin::Field a_part, bool (*a_isKey)(std::string_view)) {
        if (a_skin.gameParts[a_part]) return false;

        const auto* const own{a_skin.Get(a_part)};

        return HasFiles(own ? own : a_skin.base, a_isKey);
    }

    // Teeth and ears are the same for every sex and body, and anyone can have genitals of either kind, so a rule for
    // only those takes any skin with their files
    bool SetsOnlyAnySexParts(const Parser::Rule& a_rule) {
        if (a_rule.wholeSkin) return false;

        bool any{false};

        for (std::size_t field{0}; field < Skin::kFieldTotal; ++field) {
            if (!a_rule.parts[field]) continue;

            if (field != Skin::kTeeth && field != Skin::kEars && field != Skin::kFemaleGenitals &&
                field != Skin::kMaleGenitals) {
                return false;
            }

            any = true;
        }

        return any;
    }

    // Picks by score, so a skin added to a rule only takes the actors it now wins
    const Skin::Mix* PickRuleSkin(const Parser::Rule& a_rule, const Subject& a_subject,
                                  const Parser::Config& a_config) {
        const bool anySex{SetsOnlyAnySexParts(a_rule)};
        const Skin::Mix* best{nullptr};
        std::uint64_t bestScore{0};

        const auto consider = [&](const Skin::Mix& a_skin) {
            const bool fits{anySex ? (a_rule.parts[Skin::kTeeth] && HasMouthFiles(a_skin)) ||
                                         (a_rule.parts[Skin::kEars] && HasEarFiles(a_skin)) ||
                                         (a_rule.parts[Skin::kFemaleGenitals] &&
                                          HasFiles(a_skin, Skin::kFemaleGenitals, Skin::Packs::IsFemaleGenitalKey)) ||
                                         (a_rule.parts[Skin::kMaleGenitals] &&
                                          HasFiles(a_skin, Skin::kMaleGenitals, Skin::Packs::IsMaleGenitalKey))
                                   : a_config.CanGiveSkin(a_skin, a_subject.female, a_subject.ube)};

            if (!fits) return;

            auto hash{HashBytes(0xcbf29ce484222325, &a_subject.key, sizeof(a_subject.key))};
            hash = HashBytes(hash, &a_subject.seed, sizeof(a_subject.seed));
            hash = HashText(hash, a_rule.name);
            hash = HashText(hash, a_skin.name);

            if (const auto score{Mix64(hash)}; !best || score > bestScore) {
                best = &a_skin;
                bestScore = score;
            }
        };

        for (const auto& name : a_rule.skins) {
            if (const auto* const skin{a_config.FindSkin(name)}) {
                consider(*skin);
            }
        }

        if (a_rule.allSkins) {
            for (const auto* const skin : a_config.GetAllSkins()) {
                if (Parser::Config::HasBodyColor(*skin, a_subject.female) && !HasName(a_rule.exceptSkins, skin->name) &&
                    !HasName(a_rule.skins, skin->name)) {
                    consider(*skin);
                }
            }
        }

        return best;
    }

    // Each NPC gets the same answer every time, until they're re-rolled
    bool PassesChance(const Parser::Rule& a_rule, const Subject& a_subject) {
        constexpr std::uint64_t steps{1000000};

        auto hash{HashBytes(0xcbf29ce484222325, &a_subject.key, sizeof(a_subject.key))};
        hash = HashBytes(hash, &a_subject.seed, sizeof(a_subject.seed));
        hash = HashText(hash, "chance");
        hash = HashText(hash, a_rule.name);

        return static_cast<double>(Mix64(hash) % steps) < *a_rule.chance / 100.0 * static_cast<double>(steps);
    }

    Skin::Distribution::RuleMiss Check(const Parser::Rule& a_rule, const Subject& a_subject,
                                       const Parser::Config& a_config) {
        using Miss = Skin::Distribution::RuleMiss;

        if (a_rule.off) return Miss::kRuleOff;

        if (!a_subject.base || (a_rule.builtIn && a_config.IsDistributionDisabled(a_subject.female))) {
            return Miss::kOff;
        }

        if (a_subject.player && !a_config.DoesPlayerFollowRules() && !NamesNpc(a_rule, a_subject)) {
            return Miss::kPlayer;
        }

        if (a_rule.female && *a_rule.female != a_subject.female) return Miss::kSex;

        if (!a_rule.races.empty() && !HasName(a_rule.races, a_subject.race)) return Miss::kRace;

        if (!a_rule.classes.empty() && !HasName(a_rule.classes, a_subject.actorClass)) return Miss::kClass;

        if (!a_rule.factions.empty()) {
            const bool inFaction{std::ranges::any_of(a_rule.factions, [&](const std::string& a_faction) {
                const auto* const form{RE::TESForm::LookupByEditorID<RE::TESFaction>(a_faction)};

                return form && std::ranges::any_of(a_subject.base->factions, [=](const RE::FACTION_RANK& a_rank) {
                           return a_rank.faction == form;
                       });
            })};

            if (!inFaction) return Miss::kFaction;
        }

        // By editor ID, so keywords that SPID makes count too
        if (!a_rule.keywords.empty()) {
            const bool hasKeyword{std::ranges::any_of(a_rule.keywords, [&](const std::string& a_keyword) {
                return a_subject.base->HasKeywordString(a_keyword) ||
                       (a_subject.raceForm && a_subject.raceForm->HasKeywordString(a_keyword));
            })};

            if (!hasKeyword) return Miss::kKeyword;
        }

        if (!a_rule.voiceTypes.empty() && !HasName(a_rule.voiceTypes, a_subject.voiceType)) return Miss::kVoiceType;

        if (!a_rule.plugins.empty()) {
            const bool fromPlugin{std::ranges::any_of(a_rule.plugins, [&](const std::string& a_plugin) {
                return std::ranges::any_of(a_subject.lookupNPCs, [&](const RE::TESNPC* a_npc) {
                    return Parser::Config::IsNPCFromPlugin(a_npc, a_plugin);
                });
            })};

            if (!fromPlugin) return Miss::kPlugin;
        }

        if (a_rule.byNpc && !NamesNpc(a_rule, a_subject)) return Miss::kNpc;

        if (a_rule.weight && (a_subject.weight < a_rule.weight->first || a_subject.weight > a_rule.weight->second)) {
            return Miss::kWeight;
        }

        if (a_rule.vampire && *a_rule.vampire != a_subject.vampire) return Miss::kVampire;

        if (!a_rule.presets.empty() && (a_subject.preset.empty() || !HasName(a_rule.presets, a_subject.preset))) {
            return Miss::kPreset;
        }

        if (!a_rule.baseSkins.empty()) {
            const auto* const skin{a_subject.baseSkin};
            const bool listed{skin && (HasName(a_rule.baseSkins, skin->name) ||
                                       (skin->base && HasName(a_rule.baseSkins, skin->base->name)))};

            if (a_rule.wholeSkin || !listed) return Miss::kBaseSkin;
        }

        if (a_rule.chance && !PassesChance(a_rule, a_subject)) return Miss::kChance;

        if (!a_rule.gameSkin && !PickRuleSkin(a_rule, a_subject, a_config)) return Miss::kNoSkin;

        return Miss::kNone;
    }

    const Skin::Mix* FindBaseSkin(const Subject& a_subject, const bool a_namedOnly, const Parser::Config& a_config,
                                  const std::string_view a_editedRule = {}) {
        for (const auto& rule : a_config.GetRules()) {
            if (!rule.wholeSkin || (a_namedOnly && !NamesNpc(rule, a_subject))) continue;

            if (!a_editedRule.empty() && rule.name == a_editedRule) continue;

            if (Check(rule, a_subject, a_config) != Skin::Distribution::RuleMiss::kNone) continue;

            return rule.gameSkin ? nullptr : PickRuleSkin(rule, a_subject, a_config);
        }

        return nullptr;
    }

    RE::NiPointer<RE::Actor> RulesActor(RE::Actor* a_actor) {
        if (auto target{Preview::Session::GetInstance().GetRuleSubject(a_actor)}) return target;

        if (auto* const original{API::OBody::GetPreviewCopyTarget(a_actor)}) return RE::NiPointer<RE::Actor>{original};

        return RE::NiPointer<RE::Actor>{a_actor};
    }

    std::optional<Skin::Field> FollowedPart(const Skin::Mix& a_mix, const Skin::Field a_part) {
        if (a_part != Skin::kHeadNormal && a_part != Skin::kEars) return std::nullopt;

        const auto isKey{a_part == Skin::kEars ? Skin::Packs::IsEarKey : Skin::Packs::IsHeadNormalKey};
        const std::array links{Skin::kHead, a_part == Skin::kHeadNormal ? Skin::kNormal : Skin::kFieldTotal};

        for (const auto link : links) {
            if (link == Skin::kFieldTotal) continue;

            if (a_mix.gameParts[link]) return link;

            if (const auto* const pack{a_mix.Get(link)}; pack && HasFiles(pack, isKey)) return link;
        }

        return std::nullopt;
    }

    void FollowParts(Skin::Distribution::Resolved& a_resolved) {
        for (const auto part :
             {Skin::kHead, Skin::kHeadNormal, Skin::kEars, Skin::kFemaleGenitals, Skin::kMaleGenitals}) {
            if (a_resolved.mix.Get(part) || a_resolved.mix.gameParts[part]) continue;

            if (const auto next{FollowedPart(a_resolved.mix, part)}) {
                a_resolved.fields[part] = a_resolved.fields[*next];
            } else if (part != Skin::kHeadNormal && part != Skin::kEars && a_resolved.mix.Get(Skin::kDiffuse)) {
                a_resolved.fields[part] = a_resolved.fields[Skin::kDiffuse];
            }
        }
    }

    Skin::Distribution::Resolved ResolveHandPick(RE::Actor* a_actor, const std::string& a_skin,
                                                 const Parser::Config& a_config) {
        using Kind = Skin::Distribution::FieldSource::Kind;

        Skin::Distribution::Resolved resolved{.byHand = true};

        if (a_skin.starts_with(DraftPrefix)) {
            std::lock_guard lock{g_draftLock};

            if (g_draft.SetsAny()) {
                resolved.mix = g_draft;

                // For the log, it may have no name yet
                if (resolved.mix.name.empty()) {
                    resolved.mix.name = "the mix being made";
                }
            }
        } else if (!a_skin.empty()) {
            if (const auto* const mix{a_config.FindSkin(a_skin)}) {
                resolved.mix = *mix;
            } else {
                logger::warn("{} has the skin {}, but there's no such pack or mix anymore", a_actor->GetName(), a_skin);
            }
        }

        resolved.base = resolved.mix.base;
        resolved.any = resolved.mix.SetsAny();

        if (!resolved.any) return resolved;

        // Without a base the parts it doesn't set keep the game's skin, the menu shows them without a pack
        resolved.baseSource = {.kind = Kind::kHandPick, .pack = resolved.base, .skin = resolved.mix.name};

        for (std::size_t field = 0; field < Skin::kFieldTotal; ++field) {
            const auto* const own{resolved.mix.Get(static_cast<Skin::Field>(field))};
            const auto* const pack{resolved.mix.gameParts[field] ? nullptr : own ? own : resolved.base};

            resolved.fields[field] = {.kind = Kind::kHandPick, .pack = pack, .skin = resolved.mix.name};
        }

        FollowParts(resolved);

        return resolved;
    }

    Skin::Distribution::Resolved ResolveRules(const Subject& a_subject, const bool a_namedOnly,
                                              const Parser::Config& a_config) {
        using Kind = Skin::Distribution::FieldSource::Kind;

        const auto& subject{a_subject};
        Skin::Distribution::Resolved resolved;
        std::array<bool, Skin::kFieldTotal> taken{};
        bool baseTaken{false};
        std::string baseSkin;
        std::string names;

        for (const auto& rule : a_config.GetRules()) {
            if (a_namedOnly && !NamesNpc(rule, subject)) continue;

            if (Check(rule, subject, a_config) != Skin::Distribution::RuleMiss::kNone) continue;

            const auto* const skin{rule.gameSkin ? nullptr : PickRuleSkin(rule, subject, a_config)};
            Skin::Distribution::RuleUse use{
                .name = rule.name, .skin = skin ? skin->name : std::string{}, .random = rule.builtIn};

            if (rule.wholeSkin && !baseTaken) {
                baseTaken = true;
                use.used = true;

                if (skin) {
                    resolved.base = skin->base;
                    baseSkin = skin->name;
                    resolved.baseSource = {.kind = Kind::kRule,
                                           .pack = skin->base,
                                           .rule = rule.name,
                                           .skin = skin->name,
                                           .random = rule.builtIn};
                } else {
                    resolved.baseSource = {.kind = Kind::kRule, .rule = rule.name, .random = rule.builtIn};
                }
            }

            for (std::size_t field = 0; field < Skin::kFieldTotal; ++field) {
                const auto part{static_cast<Skin::Field>(field)};

                if (!rule.Sets(part) || taken[field]) continue;

                taken[field] = true;
                use.used = true;

                const auto* const own{skin ? skin->Get(part) : nullptr};
                const auto followed{skin && !own && !rule.wholeSkin ? FollowedPart(*skin, part) : std::nullopt};
                const bool keepsDefault{!skin || skin->gameParts[field] || (followed && skin->gameParts[*followed]) ||
                                        (!own && !rule.wholeSkin && !followed && !skin->base)};

                if (keepsDefault) {
                    resolved.mix.gameParts[field] = true;
                    resolved.fields[field] = {.kind = Kind::kRule,
                                              .rule = rule.name,
                                              .skin = skin ? skin->name : std::string{},
                                              .random = rule.builtIn};
                    continue;
                }

                const auto* const pack{own              ? own
                                       : rule.wholeSkin ? nullptr
                                       : followed       ? skin->Get(*followed)
                                                        : skin->base};

                resolved.mix.Get(part) = pack;
                resolved.fields[field] = {.kind = Kind::kRule,
                                          .pack = pack ? pack : skin->base,
                                          .rule = rule.name,
                                          .skin = skin->name,
                                          .random = rule.builtIn};
            }

            if (use.used) {
                names += (names.empty() ? "" : ", ") + rule.name;
            }

            resolved.rules.push_back(std::move(use));
        }

        FollowParts(resolved);

        resolved.mix.base = resolved.base;
        resolved.any = resolved.base || std::ranges::any_of(resolved.fields, [](const auto& a_source) {
                           return a_source.pack != nullptr;
                       });

        if (!names.empty()) {
            resolved.mix.name = std::format("{} from the rules {}", baseSkin.empty() ? "parts" : baseSkin, names);
        }

        return resolved;
    }

    template <class T>
    void Append(std::vector<std::uint8_t>& a_buffer, const T& a_value) {
        const auto* const bytes{reinterpret_cast<const std::uint8_t*>(&a_value)};

        a_buffer.insert(a_buffer.end(), bytes, bytes + sizeof(T));
    }

    template <class T>
    bool Take(const std::vector<std::uint8_t>& a_buffer, std::size_t& a_offset, T& a_value) {
        if (a_offset + sizeof(T) > a_buffer.size()) return false;

        std::memcpy(&a_value, a_buffer.data() + a_offset, sizeof(T));
        a_offset += sizeof(T);

        return true;
    }

    // A seed that isn't 0, which is no re-roll
    std::uint32_t NewSeed() { return stl::random<std::uint32_t>(1, (std::numeric_limits<std::uint32_t>::max)()); }

    // Mods can change skins from any thread and Papyrus from its own, but textures may only change on the main thread
    void ShowChange(RE::Actor* a_actor, std::string a_when) {
        const auto show = [](RE::Actor* a_shown, const std::string& a_shownWhen) {
            Skin::Distribution::ApplyCurrent(a_shown);

            if (!a_shownWhen.empty()) {
                Skin::Diagnostics::LogActor(a_shown, a_shownWhen);
            }
        };

        if (stl::IsMainThread()) {
            show(a_actor, a_when);

            return;
        }

        SKSE::GetTaskInterface()->AddTask([show, handle{a_actor->GetHandle()}, when{std::move(a_when)}] {
            if (const auto actor{handle.get()}) {
                show(actor.get(), when);
            }
        });
    }
}  // namespace

void Skin::Distribution::ApplyForActor(RE::Actor* a_actor, RE::NiAVObject* a_root, const std::string_view a_source) {
    if (!a_actor || !a_root || !IsTarget(a_actor)) return;

    // The preview shows its own skin on the actor it's on, and on their copy
    if (std::optional<std::string> shown; Preview::Session::GetInstance().GetSkinShownOn(a_actor, shown)) {
        ShowSkin(a_actor, a_root, shown, a_source);

        return;
    }

    // OBody's preview copy wears the skin of the NPC it copies, and gets none of its own
    if (auto* const original{API::OBody::GetPreviewCopyTarget(a_actor)}) {
        ShowSkin(a_actor, a_root, GetHandPick(original), a_source);

        return;
    }

    ShowSkin(a_actor, a_root, GetHandPick(a_actor), a_source);
}

namespace {
    std::string DescribeExclusion(const Skin::Distribution::Resolved& a_resolved) {
        using Exclusion = Skin::Distribution::Exclusion;

        const auto& detail{a_resolved.exclusionDetail};
        std::vector<std::string> parts;

        switch (a_resolved.exclusion) {
            case Exclusion::kOwnTextures:
                parts.push_back(std::format("has their own skin textures ({})", detail));
                break;
            case Exclusion::kCotrHead:
                parts.push_back(std::format("has a Charmers of the Reach head ({})", detail));
                break;
            case Exclusion::kCotrFace:
                parts.push_back(std::format("has Charmers of the Reach face textures ({})", detail));
                break;
            case Exclusion::kRsvIgnore:
                parts.emplace_back("has the RSVignore keyword");
                break;
            case Exclusion::kNone:
                break;
        }

        if (!parts.empty()) {
            parts.emplace_back("only rules that list them under NPCs give them skins");
        }

        if (a_resolved.paths.cotrHead) {
            parts.emplace_back("their Charmers of the Reach head keeps its textures");
        }

        if (a_resolved.teethIgnored) {
            parts.emplace_back("their teeth keep their default textures (TEETHignore keyword)");
        }

        std::string text;

        for (const auto& part : parts) {
            text += (text.empty() ? "" : ", ") + part;
        }

        return text;
    }

    void LogExclusion(RE::Actor* a_actor, const Skin::Distribution::Resolved& a_resolved) {
        // Hand picks and the preview don't change how the rules treat the NPC
        if (a_resolved.byHand) return;

        auto text{DescribeExclusion(a_resolved)};

        {
            std::lock_guard lock{g_lock};

            auto& logged{g_loggedExclusions[a_actor->GetFormID()]};

            if (logged == text) return;

            logged = text;
        }

        const char* const name{a_actor->GetName()};

        logger::info("{} ({:08X}) {}", name ? name : "", a_actor->GetFormID(),
                     text.empty() ? "follows all the rules again" : text);
    }
}  // namespace

void Skin::Distribution::ShowSkin(RE::Actor* a_actor, RE::NiAVObject* a_root, const std::optional<std::string>& a_skin,
                                  const std::string_view a_source) {
    // A part attached to the 3D is scanned with all the rest, so what was taken off no longer counts
    auto* const whole{a_actor->Get3D(false)};
    const bool scanWhole{whole && IsUnder(a_root, whole)};
    const bool newPaths{RememberPaths(a_actor, ScanSkinPaths(a_actor, scanWhole ? whole : a_root), scanWhole)};
    const auto resolved{Resolve(a_actor, a_skin)};
    const auto* const mix{resolved.any ? &resolved.mix : nullptr};

    LogExclusion(a_actor, resolved);

    {
        std::lock_guard lock{g_lock};

        g_shownNames.insert_or_assign(a_actor->GetFormID(), resolved.any ? resolved.baseSource.skin : std::string{});
    }

    Apply(a_actor, a_root, mix, resolved.paths, a_source);

    if (!newPaths) return;

    // The parts that got a skin before the paths changed follow the new rules too. They may be on screen already,
    // so off the main thread that waits for the task phase
    if (!stl::IsMainThread()) {
        SKSE::GetTaskInterface()->AddTask([handle{a_actor->GetHandle()}] {
            if (const auto actor{handle.get()}; actor && actor->Is3DLoaded()) {
                ApplyForActor(actor.get(), actor->Get3D(false), "New skin paths");
            }
        });

        return;
    }

    if (whole && whole != a_root) {
        Apply(a_actor, whole, mix, resolved.paths, std::format("{} (whole 3D)", a_source));
    }
}

Skin::Distribution::Resolved Skin::Distribution::Resolve(RE::Actor* a_actor, const std::optional<std::string>& a_skin) {
    const auto config{Parser::JSONParser::GetInstance().GetConfig()};
    const auto rulesActor{RulesActor(a_actor)};
    auto subject{MakeSubject(rulesActor.get(), !a_skin && config->UsesPresets())};
    const auto paths{GetPaths(a_actor, rulesActor.get())};
    auto [exclusion, detail]{FindExclusion(subject, paths, *config)};

    if (!a_skin && config->UsesBaseSkins()) {
        subject.baseSkin = FindBaseSkin(subject, exclusion != Exclusion::kNone, *config);
    }

    auto resolved{a_skin ? ResolveHandPick(a_actor, *a_skin, *config)
                         : ResolveRules(subject, exclusion != Exclusion::kNone, *config)};

    resolved.exclusion = exclusion;
    resolved.exclusionDetail = std::move(detail);
    resolved.paths = {.ownPaths = resolved.byHand || exclusion != Exclusion::kNone || config->DoOwnTexturesGetSkins(),
                      .cotrHead = subject.cotrHead || !paths.cotrPath.empty(),
                      .female = subject.female,
                      .vampire = subject.vampire,
                      .beast = subject.beast,
                      .ube = subject.ube,
                      .raceHeadNormal = std::move(subject.raceHeadNormal)};

    if (!resolved.byHand && subject.teethIgnore) {
        resolved.mix.gameParts[kTeeth] = true;
        resolved.mix.teeth = nullptr;
        resolved.fields[kTeeth] = {};
        resolved.teethIgnored = true;
    }

    return resolved;
}

Skin::Distribution::RuleMiss Skin::Distribution::CheckRule(const Parser::Rule& a_rule, RE::Actor* a_actor) {
    const auto config{Parser::JSONParser::GetInstance().GetConfig()};
    const auto rulesActor{RulesActor(a_actor)};
    const bool baseSkin{!a_rule.baseSkins.empty()};
    auto subject{MakeSubject(rulesActor.get(), !a_rule.presets.empty() || (baseSkin && config->UsesPresets()))};

    std::optional<bool> excludedFound;

    const auto excluded = [&] {
        if (!excludedFound) {
            excludedFound =
                FindExclusion(subject, GetPaths(a_actor, rulesActor.get()), *config).first != Exclusion::kNone;
        }

        return *excludedFound;
    };

    if (baseSkin) {
        subject.baseSkin = FindBaseSkin(subject, excluded(), *config, a_rule.name);
    }

    const auto miss{Check(a_rule, subject, *config)};

    if (miss == RuleMiss::kRuleOff || NamesNpc(a_rule, subject)) return miss;

    return excluded() ? RuleMiss::kNotNamed : miss;
}

void Skin::Distribution::ForgetPaths(RE::Actor* a_actor) {
    if (!a_actor) return;

    std::lock_guard lock{g_lock};

    g_paths.erase(a_actor->GetFormID());
}

std::optional<std::string> Skin::Distribution::GetHandPick(RE::Actor* a_actor) {
    std::lock_guard lock{g_lock};

    const auto state{g_states.find(a_actor->GetFormID())};

    return state == g_states.end() ? std::nullopt : state->second.handPick;
}

bool Skin::Distribution::IsPickedByHand(RE::Actor* a_actor) { return GetHandPick(a_actor).has_value(); }

std::string Skin::Distribution::GetShownSkinName(RE::Actor* a_actor) {
    if (auto handPick{GetHandPick(a_actor)}) return *handPick;

    std::lock_guard lock{g_lock};

    const auto shown{g_shownNames.find(a_actor->GetFormID())};

    return shown == g_shownNames.end() ? std::string{} : shown->second;
}

void Skin::Distribution::SetSkinByHand(RE::Actor* a_actor, const std::string& a_skin, const std::string_view a_from) {
    {
        std::lock_guard lock{g_lock};

        g_states[a_actor->GetFormID()].handPick = a_skin;
    }

    logger::info("{} gets {} from {}", a_actor->GetName(),
                 a_skin.empty() ? std::string{"their default skin"} : "the skin " + a_skin, a_from);
    ShowChange(a_actor, std::format("after a skin was picked by {}", a_from));
}

void Skin::Distribution::FollowRules(RE::Actor* a_actor) {
    {
        std::lock_guard lock{g_lock};

        const auto state{g_states.find(a_actor->GetFormID())};

        if (state == g_states.end() || !state->second.handPick) return;

        state->second.handPick.reset();

        if (state->second.seed == 0) {
            g_states.erase(state);
        }
    }

    logger::info("{} follows the rules again", a_actor->GetName());
    ShowChange(a_actor, "after the skin picked by hand was dropped");
}

void Skin::Distribution::Reroll(RE::Actor* a_actor) {
    {
        std::lock_guard lock{g_lock};

        auto& state{g_states[a_actor->GetFormID()]};
        state.handPick.reset();
        state.seed = NewSeed();
    }

    logger::info("{} gets new picks from the rules", a_actor->GetName());
    ShowChange(a_actor, "after a re-roll");
}

std::size_t Skin::Distribution::RerollAll(const std::vector<RE::Actor*>& a_loaded) {
    {
        std::lock_guard lock{g_lock};

        g_globalSeed = NewSeed();

        std::erase_if(g_states, [](auto& a_entry) {
            a_entry.second.seed = 0;

            return !a_entry.second.handPick;
        });
    }

    for (auto* const actor : a_loaded) {
        ApplyCurrent(actor);
    }

    logger::info("Re-rolled the skins of all NPCs, {} loaded ones change now", a_loaded.size());

    return a_loaded.size();
}

void Skin::Distribution::ApplyCurrent(RE::Actor* a_actor) {
    ApplyForActor(a_actor, a_actor->Get3D(false), "Menu");

    if (a_actor->IsPlayerRef()) {
        ApplyForActor(a_actor, a_actor->Get3D(true), "Menu (first person)");
    }
}

void Skin::Distribution::Reapply(RE::Actor* a_actor) { ShowChange(a_actor, {}); }

void Skin::Distribution::ApplyToLoadedActors(const std::string_view a_source) {
    auto* const processLists{RE::ProcessLists::GetSingleton()};

    if (processLists) {
        for (auto* const handles : {&processLists->highActorHandles, &processLists->middleHighActorHandles}) {
            for (const auto& handle : *handles) {
                if (const auto actor{handle.get()}) {
                    ApplyForActor(actor.get(), actor->Get3D(false), a_source);
                }
            }
        }
    }

    if (auto* const player{RE::PlayerCharacter::GetSingleton()}) {
        ApplyForActor(player, player->Get3D(false), a_source);
        ApplyForActor(player, player->Get3D(true), std::format("{} (first person)", a_source));
    }
}

void Skin::Distribution::SaveState(SKSE::SerializationInterface* a_save) {
    std::vector<std::uint8_t> buffer;

    {
        std::lock_guard lock{g_lock};

        Append(buffer, g_globalSeed);
        Append(buffer, static_cast<std::uint32_t>(g_states.size()));

        for (const auto& [formID, state] : g_states) {
            const std::string skin{state.handPick.value_or(std::string{})};
            const auto length{static_cast<std::uint16_t>(std::min<std::size_t>(skin.size(), 0xFFFF))};
            const std::uint8_t flags{state.handPick ? std::uint8_t{1} : std::uint8_t{0}};

            Append(buffer, formID);
            Append(buffer, flags);
            Append(buffer, state.seed);
            Append(buffer, length);
            buffer.insert(buffer.end(), skin.begin(), skin.begin() + length);
        }
    }

    if (!a_save->OpenRecord(ActorsRecord, ActorsVersion) ||
        !a_save->WriteRecordData(buffer.data(), static_cast<std::uint32_t>(buffer.size()))) {
        logger::error("Couldn't write the actors' skins to the save");
    }
}

void Skin::Distribution::LoadState(SKSE::SerializationInterface* a_load) {
    std::uint32_t type{0};
    std::uint32_t version{0};
    std::uint32_t length{0};

    while (a_load->GetNextRecordInfo(type, version, length)) {
        if (type != ActorsRecord) continue;

        // Version 1 kept every skin, the ones the rules picked too. Only the hand picks are kept from it
        if (version != 1 && version != ActorsVersion) {
            logger::warn("The save has actor skins of an unknown version {}, they're ignored", version);
            continue;
        }

        std::vector<std::uint8_t> buffer(length);
        std::size_t offset{0};
        std::uint32_t globalSeed{0};
        std::uint32_t count{0};
        std::uint32_t loaded{0};

        a_load->ReadRecordData(buffer.data(), length);

        if (version == ActorsVersion) {
            Take(buffer, offset, globalSeed);
        }

        Take(buffer, offset, count);

        {
            std::lock_guard lock{g_lock};

            g_globalSeed = globalSeed;
        }

        for (std::uint32_t i = 0; i < count; ++i) {
            RE::FormID formID{0};
            std::uint8_t flags{0};
            std::uint32_t seed{0};
            std::uint16_t nameLength{0};

            if (!Take(buffer, offset, formID) || !Take(buffer, offset, flags) ||
                (version == ActorsVersion && !Take(buffer, offset, seed)) || !Take(buffer, offset, nameLength) ||
                offset + nameLength > buffer.size()) {
                logger::error("The actors' skins in the save are cut short, read {} of {}", i, count);
                break;
            }

            std::string skin{reinterpret_cast<const char*>(buffer.data() + offset), nameLength};
            RE::FormID resolved{0};

            offset += nameLength;

            if ((flags & 1) == 0 && seed == 0) continue;

            if (!a_load->ResolveFormID(formID, resolved)) continue;

            std::lock_guard lock{g_lock};

            auto& state{g_states[resolved]};
            state.seed = seed;

            if ((flags & 1) != 0) {
                state.handPick = std::move(skin);
            }

            ++loaded;
        }

        logger::info("Read the skins of {} actors from the save", loaded);
    }
}

void Skin::Distribution::RevertState(SKSE::SerializationInterface*) {
    std::lock_guard lock{g_lock};

    g_states.clear();
    g_shownNames.clear();
    g_paths.clear();
    g_loggedExclusions.clear();
    g_globalSeed = 0;
}

std::string Skin::Distribution::SetDraftMix(const Mix& a_mix) {
    std::lock_guard lock{g_draftLock};

    g_draft = a_mix;

    return std::format("{}{}", DraftPrefix, ++g_draftCount);
}
