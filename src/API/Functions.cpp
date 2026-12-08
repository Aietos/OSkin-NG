#include "API/Functions.h"

#include "Config/Config.h"
#include "Preview/Preview.h"
#include "Skin/Body.h"
#include "Skin/Distribution.h"
#include "UI/Util.h"

namespace {
    std::vector<std::string> InMenuOrder(const std::vector<std::string>& a_names) {
        std::vector<UI::Util::NameOrder> orders;
        orders.reserve(a_names.size());

        for (const auto& name : a_names) {
            orders.push_back(UI::Util::MakeNameOrder(name));
        }

        std::ranges::stable_sort(orders, UI::Util::IsBeforeInNameOrder);

        std::vector<std::string> sorted;
        sorted.reserve(orders.size());

        for (auto& order : orders) {
            sorted.push_back(std::move(order.name));
        }

        return sorted;
    }

    std::vector<std::string> Names(const std::vector<const Skin::Mix*>& a_skins) {
        std::vector<std::string> names;
        names.reserve(a_skins.size());

        for (const auto* const skin : a_skins) {
            names.push_back(skin->name);
        }

        return InMenuOrder(names);
    }
}  // namespace

bool API::Functions::IsSkinnable(RE::Actor* a_actor) {
    return a_actor && a_actor->GetActorBase() && UI::Util::IsSkinTarget(a_actor) &&
           !Preview::Session::GetInstance().GetCopyTarget(a_actor);
}

std::string API::Functions::GetSkin(RE::Actor* a_actor) {
    if (!IsSkinnable(a_actor)) return {};

    // Not the picked name as it is, a picked skin that was removed since then shows the game's skin
    return Skin::Distribution::Resolve(a_actor, Skin::Distribution::GetHandPick(a_actor)).baseSource.skin;
}

bool API::Functions::IsSkinPickedByHand(RE::Actor* a_actor) {
    return IsSkinnable(a_actor) && Skin::Distribution::IsPickedByHand(a_actor);
}

std::string API::Functions::GetPartPack(RE::Actor* a_actor, const Skin::Field a_part) {
    if (!IsSkinnable(a_actor) || a_part >= Skin::kFieldTotal) return {};

    const auto resolved{Skin::Distribution::Resolve(a_actor, Skin::Distribution::GetHandPick(a_actor))};
    const auto* const pack{resolved.fields[a_part].pack};

    return pack ? pack->name : std::string{};
}

bool API::Functions::SetSkin(RE::Actor* a_actor, const std::string_view a_skin, const std::string_view a_from) {
    if (!IsSkinnable(a_actor)) return false;

    std::string name;

    if (!a_skin.empty()) {
        const auto config{Parser::JSONParser::GetInstance().GetConfig()};
        const auto* const skin{config->FindSkin(a_skin)};

        if (!skin) {
            logger::warn("{} asked to give {} the skin {}, there's no such pack or mix", a_from, a_actor->GetName(),
                         a_skin);
            return false;
        }

        name = skin->name;
    }

    Skin::Distribution::SetSkinByHand(a_actor, name, a_from);

    return true;
}

void API::Functions::FollowRules(RE::Actor* a_actor) {
    if (IsSkinnable(a_actor)) {
        Skin::Distribution::FollowRules(a_actor);
    }
}

void API::Functions::Reroll(RE::Actor* a_actor) {
    if (IsSkinnable(a_actor)) {
        Skin::Distribution::Reroll(a_actor);
    }
}

void API::Functions::ReapplySkin(RE::Actor* a_actor) {
    if (IsSkinnable(a_actor)) {
        Skin::Distribution::Reapply(a_actor);
    }
}

std::vector<std::string> API::Functions::GetSkinNames() {
    return Names(Parser::JSONParser::GetInstance().GetConfig()->GetAllSkins());
}

std::vector<std::string> API::Functions::GetSkinsFor(RE::Actor* a_actor) {
    if (!IsSkinnable(a_actor)) return {};

    const auto config{Parser::JSONParser::GetInstance().GetConfig()};

    return Names(config->GetMenuSkins(UI::Util::IsFemale(a_actor), Skin::IsUBE(a_actor)));
}

std::vector<std::string> API::Functions::GetPackNames() {
    std::vector<std::string> names;

    for (const auto& pack : Skin::Packs::GetAll()) {
        names.push_back(pack.name);
    }

    return InMenuOrder(names);
}
