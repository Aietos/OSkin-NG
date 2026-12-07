#include "Papyrus/Papyrus.h"

#include "API/Functions.h"
#include "API/OSkinAPI.h"
#include "STL.h"

namespace {
    using Tag = RE::StaticFunctionTag;

    constexpr std::string_view ScriptCaller{"a Papyrus script"};

    std::int32_t GetVersion(Tag*) { return static_cast<std::int32_t>(OSkin::API::InterfaceVersion::Latest); }

    bool IsSkinnable(Tag*, RE::Actor* a_actor) { return API::Functions::IsSkinnable(a_actor); }

    std::string GetSkin(Tag*, RE::Actor* a_actor) { return API::Functions::GetSkin(a_actor); }

    bool IsSkinPickedByHand(Tag*, RE::Actor* a_actor) { return API::Functions::IsSkinPickedByHand(a_actor); }

    // ReSharper disable once CppPassValueParameterByConstReference
    std::string GetPartPack(Tag*, RE::Actor* a_actor, const std::string a_part) {  // NOLINT(*-unnecessary-value-param)
        for (std::size_t field{0}; field < Skin::kFieldTotal; ++field) {
            if (stl::cmp(Skin::FieldNames[field], a_part)) {
                return API::Functions::GetPartPack(a_actor, static_cast<Skin::Field>(field));
            }
        }

        logger::warn("A Papyrus script asked for the part {}, which OSkin doesn't have", a_part);

        return {};
    }

    // ReSharper disable once CppPassValueParameterByConstReference
    bool SetSkin(Tag*, RE::Actor* a_actor, const std::string a_skin) {  // NOLINT(*-unnecessary-value-param)
        return API::Functions::SetSkin(a_actor, a_skin, ScriptCaller);
    }

    void FollowRules(Tag*, RE::Actor* a_actor) { API::Functions::FollowRules(a_actor); }

    void Reroll(Tag*, RE::Actor* a_actor) { API::Functions::Reroll(a_actor); }

    void ReapplySkin(Tag*, RE::Actor* a_actor) { API::Functions::ReapplySkin(a_actor); }

    std::vector<std::string> GetSkinNames(Tag*) { return API::Functions::GetSkinNames(); }

    std::vector<std::string> GetSkinsFor(Tag*, RE::Actor* a_actor) { return API::Functions::GetSkinsFor(a_actor); }

    std::vector<std::string> GetPackNames(Tag*) { return API::Functions::GetPackNames(); }

    bool Register(RE::BSScript::IVirtualMachine* a_vm) {
        constexpr auto script{"OSkin"sv};

        a_vm->RegisterFunction("GetVersion"sv, script, GetVersion);
        a_vm->RegisterFunction("IsSkinnable"sv, script, IsSkinnable);
        a_vm->RegisterFunction("GetSkin"sv, script, GetSkin);
        a_vm->RegisterFunction("IsSkinPickedByHand"sv, script, IsSkinPickedByHand);
        a_vm->RegisterFunction("GetPartPack"sv, script, GetPartPack);
        a_vm->RegisterFunction("SetSkin"sv, script, SetSkin);
        a_vm->RegisterFunction("FollowRules"sv, script, FollowRules);
        a_vm->RegisterFunction("Reroll"sv, script, Reroll);
        a_vm->RegisterFunction("ReapplySkin"sv, script, ReapplySkin);
        a_vm->RegisterFunction("GetSkinNames"sv, script, GetSkinNames);
        a_vm->RegisterFunction("GetSkinsFor"sv, script, GetSkinsFor);
        a_vm->RegisterFunction("GetPackNames"sv, script, GetPackNames);

        return true;
    }
}  // namespace

void Papyrus::Bind() {
    if (const auto* const papyrus{SKSE::GetPapyrusInterface()}) {
        papyrus->Register(Register);
    }
}
