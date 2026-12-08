#pragma once

namespace Skin::Loader {
    // Follows the loading screen
    void Install();

    void Pump();

    void Stop();

    [[nodiscard]] bool CanWait();

    [[nodiscard]] bool Request(const std::vector<std::string>& a_paths,
                               std::vector<RE::NiPointer<RE::NiTexture>>& a_textures);

    void Wait(RE::Actor* a_actor, RE::NiAVObject* a_root, std::string_view a_source, std::string_view a_skin,
              std::vector<std::string> a_paths, std::vector<RE::NiPointer<RE::NiTexture>> a_textures);

    // While it exists the game's background thread builds the actor's 3D, so put off swaps leave them alone
    class BackgroundLoad {
    public:
        BackgroundLoad(bool a_background, const RE::Actor* a_actor);
        ~BackgroundLoad();

        BackgroundLoad(const BackgroundLoad&) = delete;
        BackgroundLoad(BackgroundLoad&&) = delete;
        BackgroundLoad& operator=(const BackgroundLoad&) = delete;
        BackgroundLoad& operator=(BackgroundLoad&&) = delete;

    private:
        RE::FormID formID;
    };

    // Whether a swap must not load textures from disk, outside the menu's own waiting
    [[nodiscard]] bool MustDefer();

    // Loads the textures on OSkin's thread, then runs the actor's swap again in a task
    void Defer(RE::Actor* a_actor, const RE::NiAVObject* a_root, std::string_view a_source,
               std::vector<std::string> a_paths, std::vector<RE::NiPointer<RE::NiTexture>> a_textures);

    void Forget(RE::Actor* a_actor, RE::NiAVObject* a_root);

    [[nodiscard]] bool IsLoading(RE::FormID a_actor);
}  // namespace Skin::Loader
