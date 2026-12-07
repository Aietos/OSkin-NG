#pragma once

#include "Skin/Apply.h"

// The C++ and the Papyrus API both call these, so they work the same. Mods call them from any thread
namespace API::Functions {
    [[nodiscard]] bool IsSkinnable(RE::Actor* a_actor);

    [[nodiscard]] std::string GetSkin(RE::Actor* a_actor);

    [[nodiscard]] bool IsSkinPickedByHand(RE::Actor* a_actor);

    [[nodiscard]] std::string GetPartPack(RE::Actor* a_actor, Skin::Field a_part);

    bool SetSkin(RE::Actor* a_actor, std::string_view a_skin, std::string_view a_from);

    void FollowRules(RE::Actor* a_actor);

    void Reroll(RE::Actor* a_actor);

    void ReapplySkin(RE::Actor* a_actor);

    [[nodiscard]] std::vector<std::string> GetSkinNames();

    [[nodiscard]] std::vector<std::string> GetSkinsFor(RE::Actor* a_actor);

    [[nodiscard]] std::vector<std::string> GetPackNames();
}  // namespace API::Functions
