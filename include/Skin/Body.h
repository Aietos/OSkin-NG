#pragma once

namespace Skin {
    bool IsUBE(RE::Actor* a_actor);

    RE::BGSHeadPart* GetFaceHeadPart(RE::Actor* a_actor);

    RE::BGSHeadPart* GetRaceFaceHeadPart(RE::TESRace* a_race, bool a_female);
}  // namespace Skin
