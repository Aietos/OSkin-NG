#pragma once

namespace Skin::Packs {
    struct Pack {
        std::string name;
        // These strings live as long as the game
        std::unordered_map<std::string, std::string> textures;
        // The _1 file's key, then each weight step's texture
        std::unordered_map<std::string, std::vector<std::string>> steps;
        bool female{false};
        bool male{false};
        bool ube{false};
        std::size_t duplicateFiles{0};
    };

    void Scan();

    const std::vector<Pack>& GetAll();

    bool AnyHasEars();

    bool AnyHasFemaleGenitals();

    bool AnyHasMaleGenitals();

    const Pack* FindPack(std::string_view a_name);

    std::string ToPackKey(std::string_view a_texturePath);

    bool IsPackPath(std::string_view a_texturePath);

    bool IsLinkedPath(std::string_view a_texturePath);

    // "ears\<file>" for an elven ears texture, wherever it is
    std::optional<std::string> EarKey(std::string_view a_key);

    bool IsEarKey(std::string_view a_key);

    // Lowercase with single backslashes, the way OSkin and the game's archives compare paths
    std::string Normalize(std::string_view a_path);

    // A normalized path without the data and textures folders in front
    std::string_view TexturesRelative(const std::string& a_path);

    bool IsFemaleGenitalKey(std::string_view a_key);

    bool IsMaleGenitalKey(std::string_view a_key);

    bool IsGenitalKey(std::string_view a_key);

    bool IsHeadNormalKey(std::string_view a_key);

    bool IsSharedRaceFolder(std::string_view a_folder);

    const std::string* Find(const Pack& a_pack, const std::string& a_key, float a_weight);

    enum class PathKind { kVanilla, kRaceFolder, kOwn };

    struct GamePath {
        std::string key;
        std::string raceKey;
        PathKind kind{PathKind::kVanilla};
    };

    GamePath ReadGamePath(std::string_view a_texturePath);

    std::vector<std::string> OwnPathKeys(std::string_view a_key, bool a_skin, bool a_female,
                                         std::optional<std::string_view> a_bodyEnding);

    struct FaceKeys {
        std::string vampire;
        std::string living;
    };

    // The vampire and the living form of a human, elf or orc face file, like "female\femaleheadvampire_msn.dds" and
    // "female\femalehead_msn.dds"
    std::optional<FaceKeys> ReadFaceKey(std::string_view a_key);

    bool IsCotrPath(std::string_view a_path);
}  // namespace Skin::Packs
