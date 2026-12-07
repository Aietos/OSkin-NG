#pragma once

namespace Skin::Archives {
    // Pack folder name -> its .dds files, relative to the pack folder. Everything is lowercase with backslashes, the
    // way archives store names
    using PackFiles = std::map<std::string, std::vector<std::string>>;

    // The files under textures\OSkin in the archives the game mounts, from the ini archive lists and each loaded
    // plugin's .bsa and " - Textures.bsa"
    // Only the names are read, so compressed and uncompressed archives are the same
    PackFiles ListPackFiles();

    struct Location {
        fs::path archive;
        std::uint32_t offset{0};
        std::uint32_t size{0};
    };

    // Where a pack file's bytes are in the archive that gives it, by its path like "textures\oskin\<pack>\x.dds".
    // Filled by ListPackFiles, before anything else asks
    std::optional<Location> FindPackFile(std::string_view a_texturePath);
}  // namespace Skin::Archives
