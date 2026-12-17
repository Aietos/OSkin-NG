#include "Skin/Packs.h"

#include "STL.h"
#include "Skin/Archives.h"

std::string Skin::Packs::Normalize(const std::string_view a_path) {
    std::string path;
    path.reserve(a_path.size());

    for (const char c : a_path) {
        const char normalized{c == '/' ? '\\' : stl::to_lower(c)};

        if (normalized == '\\' && (path.empty() || path.back() == '\\')) continue;

        path.push_back(normalized);
    }

    return path;
}

std::string_view Skin::Packs::TexturesRelative(const std::string& a_path) {
    std::string_view key{a_path};

    if (key.starts_with('\\')) key.remove_prefix(1);

    if (key.starts_with("data\\")) key.remove_prefix(5);

    if (key.starts_with("textures\\")) key.remove_prefix(9);

    return key;
}

namespace {
    using Skin::Packs::Normalize;
    using Skin::Packs::TexturesRelative;

    constexpr std::string_view packsFolder{"Data\\Textures\\OSkin"};
    constexpr std::string_view characterPrefix{"actors\\character\\"};
    constexpr std::string_view packsPrefix{"oskin\\"};
    constexpr std::string_view earsPrefix{"ears\\"};

    // Human, elf and orc races share the body mesh, beast races don't
    constexpr std::array<std::pair<std::string_view, std::string_view>, 18> sharedRaceFolders{{
        {"bretonfemale", "female"},
        {"darkelffemale", "female"},
        {"highelffemale", "female"},
        {"imperialfemale", "female"},
        {"nordfemale", "female"},
        {"redguardfemale", "female"},
        {"woodelffemale", "female"},
        {"orcfemale", "female"},
        {"femaleorc", "female"},
        {"bretonmale", "male"},
        {"darkelfmale", "male"},
        {"highelfmale", "male"},
        {"imperialmale", "male"},
        {"nordmale", "male"},
        {"redguardmale", "male"},
        {"woodelfmale", "male"},
        {"orcmale", "male"},
        {"maleorc", "male"},
    }};

    constexpr auto vanillaCharacterFolders{std::to_array<std::string_view>(
        {"argonianfemale", "argonianmale",   "beards",         "bretonfemale", "bretonmale",    "character assets",
         "darkelffemale",  "darkelfmale",    "eyes",           "facegendata",  "facemods",      "female",
         "femalebrows",    "femalechild",    "femaleold",      "femaleorc",    "gore",          "hair",
         "highelffemale",  "highelfmale",    "imperialfemale", "imperialmale", "khajiitfemale", "khajiitmale",
         "male",           "malebrows",      "malechild",      "maleold",      "manekin",       "mouth",
         "orcmale",        "redguardfemale", "redguardmale",   "werewolf",     "woodelffemale", "woodelfmale"})};

    // Mods put these on everyone, SOS and TNG genitals, RaceMenu overlays and SlaveTats
    constexpr auto sharedModFolders{std::to_array<std::string_view>({"sos", "overlays", "slavetats"})};

    // These are never an NPC's own skin, they hold the game's skin outside actors\character (Briarhearts, the
    // blacksmith's apron) and creatures like the Vampire Lord
    constexpr auto vanillaPrefixes{std::to_array<std::string_view>({"armor\\", "clothes\\", "actors\\"})};

    constexpr std::string_view ubePrefix{"!ube\\"};
    constexpr std::string_view rsvPrefix{"rsv\\"};
    constexpr std::string_view trxPrefix{"[trx]"};

    // TRX keeps a Default folder for the human races and one for each race that differs. Beast races and werewolves
    // have their own meshes, the afflicted their own look
    constexpr auto trxOwnFolders{std::to_array<std::string_view>({"argonian", "khajiit", "werewolf", "afflicted"})};

    // UBE 2.0's own folders under !UBE, the other folders there are NPC mods' own skins
    constexpr auto ubeFolders{std::to_array<std::string_view>(
        {"body", "head", "head ao", "gash", "nails", "custom_scars", "paint", "[spaz490]"})};

    std::vector<Skin::Packs::Pack> g_packs;

    // Set by Scan, the menus offer parts few setups have only when a pack has their files
    bool g_anyEars{false};
    bool g_anyFemaleGenitals{false};
    bool g_anyMaleGenitals{false};

    void MarkSex(Skin::Packs::Pack& a_pack, const std::string_view a_key) {
        const auto slash{a_key.find('\\')};
        const auto folder{slash == std::string_view::npos ? std::string_view{} : a_key.substr(0, slash)};
        const auto file{slash == std::string_view::npos ? a_key : a_key.substr(a_key.rfind('\\') + 1)};

        // Women's heads use male\blankdetailmap.dds too, so female skins ship it
        if (file == "blankdetailmap.dds") return;

        if (folder.ends_with("female") || folder.starts_with("female")) {
            a_pack.female = true;
        } else if (folder.ends_with("male") || folder.starts_with("male") || folder == "sos") {
            a_pack.male = true;
        } else if (file.contains("female")) {
            a_pack.female = true;
        } else if (file.contains("male")) {
            a_pack.male = true;
        }
    }

    std::string ToUtf8(const fs::path& a_path) {
        const auto text{a_path.u8string()};

        return {reinterpret_cast<const char*>(text.data()), text.size()};
    }

    // A pack can keep a mod's own layout, so everything up to a textures folder and then actors\character is
    // dropped. "00 Core\textures\actors\character\female\x.dds" keys as "female\x.dds"
    std::string_view StripModLayout(std::string_view a_key) {
        constexpr std::string_view texturesFolder{"textures\\"};

        for (std::size_t start = 0; start < a_key.size();) {
            if (a_key.substr(start).starts_with(texturesFolder)) {
                a_key.remove_prefix(start + texturesFolder.size());
                break;
            }

            const auto slash{a_key.find('\\', start)};

            if (slash == std::string_view::npos) break;

            start = slash + 1;
        }

        if (a_key.starts_with(characterPrefix)) {
            a_key.remove_prefix(characterPrefix.size());
        }

        return a_key;
    }

    constexpr std::size_t maxWeightSteps{100};

    // "female\femalebody_7_msn.dds" is step 7 of "female\femalebody_1_msn.dds", the first number in the file name
    // between an underscore and an underscore or the extension counts
    std::optional<std::pair<std::string, std::size_t>> ReadStep(const std::string_view a_key) {
        const auto slash{a_key.rfind('\\')};
        const auto start{slash == std::string_view::npos ? 0 : slash + 1};

        for (auto underscore{a_key.find('_', start)}; underscore != std::string_view::npos;
             underscore = a_key.find('_', underscore + 1)) {
            auto end{underscore + 1};

            while (end < a_key.size() && a_key[end] >= '0' && a_key[end] <= '9') ++end;

            if (end == underscore + 1 || end >= a_key.size() || (a_key[end] != '_' && a_key[end] != '.')) continue;

            std::size_t step{0};
            std::from_chars(a_key.data() + underscore + 1, a_key.data() + end, step);

            if (step == 0 || step > maxWeightSteps) return std::nullopt;

            return std::pair{std::format("{}1{}", a_key.substr(0, underscore + 1), a_key.substr(end)), step};
        }

        return std::nullopt;
    }

    // Matches the steps the game picked for RSV's skins in a test, its own code can't be read. 11 steps are weights
    // 0, 10 ... 100
    std::size_t StepIndex(const float a_weight, const std::size_t a_count) {
        const float scaled{std::clamp(a_weight, 0.0f, 100.0f) / 100.0f * static_cast<float>(a_count - 1)};

        return static_cast<std::size_t>(std::lround(scaled));
    }

    // Files numbered _1 to _N of one name are weight steps, like the texture sets in a skin's swap list (RSV)
    void FindWeightSteps(Skin::Packs::Pack& a_pack) {
        std::unordered_map<std::string, std::vector<std::string>> steps;

        for (const auto& [key, path] : a_pack.textures) {
            if (const auto step{ReadStep(key)}) {
                auto& list{steps[step->first]};

                if (list.size() < step->second) list.resize(step->second);

                list[step->second - 1] = path;
            }
        }

        for (auto& [key, list] : steps) {
            if (list.size() < 2) continue;

            // A missing step takes the one below it, the lowest ones take the first one there is
            for (std::size_t i{1}; i < list.size(); ++i) {
                if (list[i].empty()) list[i] = list[i - 1];
            }

            for (auto i{list.size() - 1}; i > 0; --i) {
                if (list[i - 1].empty()) list[i - 1] = list[i];
            }

            a_pack.steps.emplace(key, std::move(list));
        }

        if (!a_pack.steps.empty()) {
            const auto& [key, list]{*a_pack.steps.begin()};

            logger::info("The skin pack {} picks {} of its files by weight, like {} in {} steps", a_pack.name,
                         a_pack.steps.size(), key, list.size());
        }
    }
}  // namespace

namespace {
    // A JSON in oskin_packs makes packs of folders other mods install, so a skin mod's files can be used where they
    // are. A file with "folder" is one pack named after the file, a file with "packs" holds several by name
    constexpr std::string_view linksFolder{"Data\\SKSE\\Plugins\\OSkin\\oskin_packs"};

    constexpr auto linkKeys{std::to_array<std::string_view>({"folder", "keyFolder", "variant", "keys"})};

    struct Link {
        std::vector<std::string> folders;
        std::string keyFolder;
        std::string variant;
        std::unordered_map<std::string, std::string> keys;
    };

    struct PackFolder {
        fs::path folder;
        std::string textureFolder;
    };

    // Linked packs' files are outside textures\OSkin, so their paths are kept to know them after a swap
    std::unordered_map<std::string, std::string> g_linkedKeys;

    std::string ToFolder(const std::string_view a_text, const bool a_textures) {
        auto folder{Normalize(a_text)};

        while (folder.ends_with('\\')) folder.pop_back();

        if (!a_textures) return folder;

        return std::format("textures\\{}", TexturesRelative(folder));
    }

    std::optional<Link> ReadLink(const rapidjson::Value& a_value, const std::string& a_name) {
        if (!a_value.IsObject()) {
            logger::warn("The linked skin pack {} isn't a JSON object", a_name);

            return std::nullopt;
        }

        for (auto member{a_value.MemberBegin()}; member != a_value.MemberEnd(); ++member) {
            if (std::ranges::find(linkKeys, std::string_view{member->name.GetString()}) == linkKeys.end()) {
                logger::warn("The linked skin pack {} has the unknown key \"{}\", it's ignored", a_name,
                             member->name.GetString());
            }
        }

        Link link;

        if (const auto folder{a_value.FindMember("folder")}; folder != a_value.MemberEnd()) {
            if (folder->value.IsString()) {
                link.folders.push_back(ToFolder(folder->value.GetString(), true));
            } else if (folder->value.IsArray()) {
                for (const auto& entry : folder->value.GetArray()) {
                    if (entry.IsString()) link.folders.push_back(ToFolder(entry.GetString(), true));
                }
            }
        }

        if (link.folders.empty()) {
            logger::warn("The linked skin pack {} has no \"folder\"", a_name);

            return std::nullopt;
        }

        if (const auto keyFolder{a_value.FindMember("keyFolder")};
            keyFolder != a_value.MemberEnd() && keyFolder->value.IsString()) {
            link.keyFolder = ToFolder(keyFolder->value.GetString(), false);
        }

        if (const auto variant{a_value.FindMember("variant")}; variant != a_value.MemberEnd()) {
            if (variant->value.IsString()) {
                link.variant = Normalize(variant->value.GetString());
            } else {
                logger::warn("The linked skin pack {} has a \"variant\" that isn't one word, it's ignored", a_name);
            }
        }

        if (const auto keys{a_value.FindMember("keys")}; keys != a_value.MemberEnd() && keys->value.IsObject()) {
            for (auto member{keys->value.MemberBegin()}; member != keys->value.MemberEnd(); ++member) {
                if (member->value.IsString()) {
                    link.keys.emplace(Normalize(member->name.GetString()), Normalize(member->value.GetString()));
                }
            }
        }

        return link;
    }

    std::vector<std::pair<std::string, Link>> ReadLinkFile(const fs::path& a_path) {
        const auto fileName{ToUtf8(a_path.filename())};
        stl::FilePtrManager file{a_path.c_str()};

        if (file.error() != 0) {
            logger::warn("Couldn't open {}", fileName);

            return {};
        }

        char buffer[4096];
        rapidjson::FileReadStream bis(file.get(), buffer, std::size(buffer));
        rapidjson::AutoUTFInputStream<unsigned, rapidjson::FileReadStream> eis(bis);
        rapidjson::Document document;

        if (document.ParseStream<0, rapidjson::AutoUTF<unsigned>>(eis).HasParseError() || !document.IsObject()) {
            logger::warn("{} isn't a valid JSON object", fileName);

            return {};
        }

        std::vector<std::pair<std::string, Link>> links;

        const auto packs{document.FindMember("packs")};

        if (packs == document.MemberEnd()) {
            const auto name{ToUtf8(a_path.stem())};

            if (auto link{ReadLink(document, name)}) {
                links.emplace_back(name, std::move(*link));
            }

            return links;
        }

        if (!packs->value.IsObject()) {
            logger::warn("{}: \"packs\" should be an object of packs by name", fileName);

            return links;
        }

        if (document.MemberCount() > 1) {
            logger::warn("{} has \"packs\", its other keys are ignored", fileName);
        }

        for (auto pack{packs->value.MemberBegin()}; pack != packs->value.MemberEnd(); ++pack) {
            const std::string name{pack->name.GetString()};

            if (auto link{ReadLink(pack->value, name)}) {
                links.emplace_back(name, std::move(*link));
            }
        }

        return links;
    }

    // A file's key, and whether it was renamed. A renamed file wins over a file that already has that name
    std::pair<std::string, bool> LinkedKey(const Link& a_link, const std::string& a_relative) {
        if (const auto renamed{a_link.keys.find(a_relative)}; renamed != a_link.keys.end()) {
            return {renamed->second, true};
        }

        auto name{a_relative};
        bool variant{false};

        // The variant's word is taken out of the file name, so MaleBodyFantasy_1.dds stands in for malebody_1.dds
        if (!a_link.variant.empty()) {
            const auto slash{a_relative.rfind('\\')};
            const auto start{slash == std::string::npos ? 0 : slash + 1};

            for (auto found{name.find(a_link.variant, start)}; found != std::string::npos;
                 found = name.find(a_link.variant, start)) {
                name.erase(found, a_link.variant.size());
                variant = true;
            }
        }

        if (a_link.keyFolder.empty()) return {std::string{StripModLayout(name)}, variant};

        return {std::format("{}\\{}", a_link.keyFolder, name), variant};
    }

    // A pack under textures\OSkin also has its files in the archives the game mounts. Its folder is empty when it's
    // only in archives
    void AddPack(Skin::Packs::Pack&& a_pack, const std::vector<PackFolder>& a_folders, const Link* a_link,
                 const std::vector<std::string>& a_archiveFiles = {}) {
        struct File {
            std::string key;
            std::string path;
            bool renamed{false};
            std::size_t folder{0};
            std::size_t depth{0};
        };

        std::vector<File> files;
        std::unordered_set<std::string> added;

        const auto add = [&](std::string&& a_key, const std::string& a_relative, const bool a_renamed,
                             const std::size_t a_folder) {
            if (a_key.empty()) return;

            // Elven ears match by file name, a race's own normal map in a subfolder loses to the shared one
            if (auto ear{Skin::Packs::EarKey(a_key)}) {
                a_key = std::move(*ear);
            }

            const auto depth{static_cast<std::size_t>(std::ranges::count(a_relative, '\\'))};

            files.push_back({std::move(a_key), std::format("{}\\{}", a_folders[a_folder].textureFolder, a_relative),
                             a_renamed, a_folder, depth});
        };

        for (std::size_t i{0}; i < a_folders.size(); ++i) {
            const auto& [folder, textureFolder]{a_folders[i]};

            if (folder.empty()) continue;

            std::error_code error;

            for (const auto& entry : fs::recursive_directory_iterator(folder, error)) {
                if (!entry.is_regular_file(error)) continue;

                auto relative{Normalize(ToUtf8(entry.path().lexically_relative(folder)))};

                if (!relative.ends_with(".dds")) continue;

                auto [key, renamed]{a_link ? LinkedKey(*a_link, relative)
                                           : std::pair{std::string{StripModLayout(relative)}, false}};

                add(std::move(key), relative, renamed, i);
                added.insert(std::move(relative));
            }

            if (error) {
                logger::error("Couldn't read all of {}: {}", ToUtf8(folder), error.message());
            }
        }

        // The game loads one file for a path, loose over archives and one archive over another
        std::size_t fromArchives{0};

        for (const auto& relative : a_archiveFiles) {
            if (!added.insert(relative).second) continue;

            add(std::string{StripModLayout(relative)}, relative, false, 0);
            ++fromArchives;
        }

        // Sorted, so when two files give the same key the same one wins every time
        std::ranges::sort(files, [](const File& a_left, const File& a_right) {
            return std::tie(a_right.renamed, a_left.folder, a_left.depth, a_left.path) <
                   std::tie(a_left.renamed, a_right.folder, a_right.depth, a_right.path);
        });

        constexpr std::size_t duplicatesLogged{5};
        std::size_t duplicates{0};
        std::unordered_map<std::string, std::tuple<bool, std::size_t, std::size_t>> winners;

        // Steps from another folder or of another kind (a variant's or not) are another look, RSV keeps its base
        // steps next to the patches' first step
        std::unordered_map<std::string, std::pair<bool, std::size_t>> stepSources;
        std::size_t otherSteps{0};

        for (auto& file : files) {
            if (const auto existing{a_pack.textures.find(file.key)}; existing != a_pack.textures.end()) {
                if (winners[file.key] == std::tuple{file.renamed, file.folder, file.depth} &&
                    ++duplicates <= duplicatesLogged) {
                    logger::warn("The skin pack {} has two files for {}, {} is used and {} isn't", a_pack.name,
                                 file.key, existing->second, file.path);
                }

                continue;
            }

            if (const auto step{ReadStep(file.key)}) {
                const std::pair source{file.renamed, file.folder};
                const auto [known, first]{stepSources.try_emplace(step->first, source)};

                if (!first && known->second != source) {
                    ++otherSteps;
                    continue;
                }
            }

            MarkSex(a_pack, file.key);

            if (file.key.starts_with("!ube\\")) {
                a_pack.ube = true;
            }

            if (a_link) {
                g_linkedKeys.emplace(TexturesRelative(file.path), file.key);
            }

            winners.emplace(file.key, std::tuple{file.renamed, file.folder, file.depth});
            a_pack.textures.emplace(std::move(file.key), std::move(file.path));
        }

        a_pack.duplicateFiles = duplicates;

        if (otherSteps > 0) {
            logger::info(
                "The skin pack {} leaves out {} weight steps from another folder or variant than their file's first "
                "step",
                a_pack.name, otherSteps);
        }

        if (duplicates > duplicatesLogged) {
            logger::warn(
                "The skin pack {} has {} files that another of its files already gives, only the first {} are "
                "listed above",
                a_pack.name, duplicates, duplicatesLogged);
        }

        if (a_pack.textures.empty()) {
            logger::warn("The skin pack {} has no .dds files", a_pack.name);
            return;
        }

        std::string linked;

        for (const auto& [folder, textureFolder] : a_folders) {
            linked += std::format("{} {}", linked.empty() ? ", linked to" : " and", textureFolder);
        }

        logger::info("Found the skin pack {} with {} textures ({}{}){}", a_pack.name, a_pack.textures.size(),
                     a_pack.female && a_pack.male ? "female and male"
                     : a_pack.female              ? "female"
                     : a_pack.male                ? "male"
                                                  : "no female or male files",
                     fromArchives > 0 ? std::format(", {} from archives", fromArchives) : "", a_link ? linked : "");
        FindWeightSteps(a_pack);
        g_packs.push_back(std::move(a_pack));
    }

    void AddLinkedPack(const std::string& a_name, const Link& a_link) {
        if (Skin::Packs::FindPack(a_name)) {
            logger::warn("The linked skin pack {} has the name of another pack, it's skipped", a_name);
            return;
        }

        std::vector<PackFolder> folders;

        for (const auto& textureFolder : a_link.folders) {
            fs::path folder{fs::path{"Data"} / fs::path{textureFolder}};
            std::error_code error;

            if (fs::is_directory(folder, error)) {
                folders.push_back({std::move(folder), textureFolder});
            } else {
                logger::info("The linked skin pack {} points to {}, which isn't installed", a_name, textureFolder);
            }
        }

        if (folders.empty()) return;

        Skin::Packs::Pack pack;
        pack.name = a_name;

        AddPack(std::move(pack), folders, &a_link);
    }
}  // namespace

void Skin::Packs::Scan() {
    g_packs.clear();
    g_linkedKeys.clear();

    std::error_code error;

    // Keyed by the lowercase pack name, the way archives store names. Each loose folder takes its own, the rest are
    // packs only in archives
    auto archives{Archives::ListPackFiles()};

    if (const fs::path root{packsFolder}; fs::is_directory(root, error)) {
        for (const auto& folder : fs::directory_iterator(root, error)) {
            if (!folder.is_directory(error)) continue;

            Pack pack;
            pack.name = ToUtf8(folder.path().filename());
            auto textureFolder{std::format("textures\\OSkin\\{}", pack.name)};
            std::vector<std::string> archiveFiles;

            if (const auto inArchives{archives.find(Normalize(pack.name))}; inArchives != archives.end()) {
                archiveFiles = std::move(inArchives->second);
                archives.erase(inArchives);
            }

            AddPack(std::move(pack), {{folder.path(), std::move(textureFolder)}}, nullptr, archiveFiles);
        }

        if (error) {
            logger::error("Couldn't read all of {}: {}", packsFolder, error.message());
        }
    } else if (archives.empty()) {
        logger::info("No skin packs, {} doesn't exist and no archive has textures\\OSkin", packsFolder);
    }

    for (const auto& [name, files] : archives) {
        Pack pack;
        pack.name = name;

        AddPack(std::move(pack), {{fs::path{}, std::format("textures\\OSkin\\{}", name)}}, nullptr, files);
    }

    error.clear();

    if (const fs::path links{linksFolder}; fs::is_directory(links, error)) {
        for (const auto& entry : fs::directory_iterator(links, error)) {
            if (!entry.is_regular_file(error) || entry.path().extension() != ".json") continue;

            for (const auto& [name, link] : ReadLinkFile(entry.path())) {
                AddLinkedPack(name, link);
            }
        }
    }

    std::ranges::sort(g_packs, {}, &Pack::name);

    const auto any = [](bool (*a_isKey)(std::string_view)) {
        return std::ranges::any_of(g_packs, [=](const Pack& a_pack) {
            return std::ranges::any_of(a_pack.textures | std::views::keys, a_isKey);
        });
    };

    g_anyEars = any(IsEarKey);
    g_anyFemaleGenitals = any(IsFemaleGenitalKey);
    g_anyMaleGenitals = any(IsMaleGenitalKey);
}

const std::vector<Skin::Packs::Pack>& Skin::Packs::GetAll() { return g_packs; }

bool Skin::Packs::AnyHasEars() { return g_anyEars; }

bool Skin::Packs::AnyHasFemaleGenitals() { return g_anyFemaleGenitals; }

bool Skin::Packs::AnyHasMaleGenitals() { return g_anyMaleGenitals; }

const Skin::Packs::Pack* Skin::Packs::FindPack(const std::string_view a_name) {
    const auto pack{std::ranges::find_if(g_packs, [=](const Pack& a_pack) { return stl::cmp(a_pack.name, a_name); })};

    return pack == g_packs.end() ? nullptr : &*pack;
}

bool Skin::Packs::IsPackPath(const std::string_view a_texturePath) {
    const auto path{Normalize(a_texturePath)};
    const auto relative{TexturesRelative(path)};

    return relative.starts_with(packsPrefix) || g_linkedKeys.contains(std::string{relative});
}

bool Skin::Packs::IsLinkedPath(const std::string_view a_texturePath) {
    const auto path{Normalize(a_texturePath)};

    return g_linkedKeys.contains(std::string{TexturesRelative(path)});
}

std::string Skin::Packs::ToPackKey(const std::string_view a_texturePath) {
    const auto path{Normalize(a_texturePath)};
    auto key{TexturesRelative(path)};

    if (const auto linked{g_linkedKeys.find(std::string{key})}; linked != g_linkedKeys.end()) {
        return linked->second;
    }

    if (key.starts_with(characterPrefix)) {
        key.remove_prefix(characterPrefix.size());
    } else if (key.starts_with(packsPrefix)) {
        // A texture that was already swapped, so it keys the same as the original
        key.remove_prefix(packsPrefix.size());
        const auto packEnd{key.find('\\')};

        key = packEnd == std::string_view::npos ? std::string_view{} : StripModLayout(key.substr(packEnd + 1));
    }

    if (auto ear{EarKey(key)}) return std::move(*ear);

    return std::string{key};
}

// Goam's elven ears keep their file names in any folder, a skin patch's own folder or a race's subfolder
std::optional<std::string> Skin::Packs::EarKey(const std::string_view a_key) {
    const auto slash{a_key.rfind('\\')};
    const auto file{slash == std::string_view::npos ? a_key : a_key.substr(slash + 1)};

    if (!file.starts_with("goamear")) return std::nullopt;

    return std::format("{}{}", earsPrefix, file);
}

bool Skin::Packs::IsEarKey(const std::string_view a_key) { return a_key.starts_with(earsPrefix); }

namespace {
    std::string_view FileName(const std::string_view a_key) {
        const auto slash{a_key.rfind('\\')};

        return slash == std::string_view::npos ? a_key : a_key.substr(slash + 1);
    }
}  // namespace

// BHUNP's canal (VaginalAnalCanal) and 3BA's genital mesh, the outside is in the body texture
bool Skin::Packs::IsFemaleGenitalKey(const std::string_view a_key) {
    const auto file{FileName(a_key)};

    return file.starts_with("femalebody_etc") || file.contains("vagina") ||
           (file.starts_with("female") && file.contains("genital"));
}

// SOS and TNG, and the add-ons with their own folders (TRX for men and futa, ERF, BnP's addons)
bool Skin::Packs::IsMaleGenitalKey(const std::string_view a_key) {
    const auto file{FileName(a_key)};

    if (IsFemaleGenitalKey(a_key)) return false;

    return a_key.starts_with("sos\\") || a_key.starts_with(trxPrefix) || a_key.starts_with("erf_futanari\\") ||
           a_key.contains("dicks\\") || file.contains("genital") || file.contains("schlong") || file.contains("shlong");
}

bool Skin::Packs::IsGenitalKey(const std::string_view a_key) {
    return IsFemaleGenitalKey(a_key) || IsMaleGenitalKey(a_key);
}

bool Skin::Packs::IsHeadNormalKey(const std::string_view a_key) {
    const auto file{FileName(a_key)};

    return file.contains("head") && file.ends_with("_msn.dds");
}

bool Skin::Packs::IsSharedRaceFolder(const std::string_view a_folder) {
    return std::ranges::any_of(sharedRaceFolders, [=](const auto& a_race) { return a_race.first == a_folder; });
}

const std::string* Skin::Packs::Find(const Pack& a_pack, const std::string& a_key, const float a_weight) {
    // Any step's path finds the step for this NPC's weight, an NPC wearing RSV's skin shows one of its steps
    const auto lookup = [&](const std::string& a_lookupKey) -> const std::string* {
        const auto step{ReadStep(a_lookupKey)};

        if (step) {
            if (const auto steps{a_pack.steps.find(step->first)}; steps != a_pack.steps.end()) {
                return &steps->second[StepIndex(a_weight, steps->second.size())];
            }
        }

        if (const auto texture{a_pack.textures.find(a_lookupKey)}; texture != a_pack.textures.end()) {
            return &texture->second;
        }

        // A pack with one file covers every step
        if (step && step->second != 1) {
            if (const auto first{a_pack.textures.find(step->first)}; first != a_pack.textures.end()) {
                return &first->second;
            }
        }

        return nullptr;
    };

    if (const auto* const texture{lookup(a_key)}) return texture;

    if (a_key.starts_with(trxPrefix)) {
        const auto fileStart{a_key.rfind('\\')};
        const auto raceStart{fileStart == std::string::npos ? fileStart : a_key.rfind('\\', fileStart - 1)};

        if (raceStart == std::string::npos) return nullptr;

        const std::string_view race{std::string_view{a_key}.substr(raceStart + 1, fileStart - raceStart - 1)};

        if (race == "default" || std::ranges::find(trxOwnFolders, race) != trxOwnFolders.end()) return nullptr;

        return lookup(std::format("{}\\default{}", a_key.substr(0, raceStart), a_key.substr(fileStart)));
    }

    const auto slash{a_key.find('\\')};

    if (slash == std::string::npos) return nullptr;

    const std::string_view folder{a_key.data(), slash};
    const std::string_view file{std::string_view{a_key}.substr(slash + 1)};

    for (const auto& [race, shared] : sharedRaceFolders) {
        if (folder != race) continue;

        if (const auto* const texture{lookup(std::format("{}\\{}", shared, file))}) return texture;

        // Every human, elf and orc head is the same mesh, only the Orcs' head normal map has its own name
        if (file == std::format("{}headorc_msn.dds", shared)) {
            return lookup(std::format("{0}\\{0}head_msn.dds", shared));
        }

        return nullptr;
    }

    return nullptr;
}

namespace {
    bool IsVanillaFolder(const std::string_view a_folder) {
        return std::ranges::find(vanillaCharacterFolders, a_folder) != vanillaCharacterFolders.end() ||
               std::ranges::find(sharedModFolders, a_folder) != sharedModFolders.end() ||
               Skin::Packs::IsSharedRaceFolder(a_folder);
    }

    bool IsRaceFolder(const std::string_view a_folder) {
        return a_folder == "female" || a_folder == "male" || a_folder == "femaleold" || a_folder == "maleold" ||
               Skin::Packs::IsSharedRaceFolder(a_folder);
    }

    std::string_view SexFolder(const std::string_view a_folder) {
        for (const auto& [race, shared] : sharedRaceFolders) {
            if (a_folder == race) return shared;
        }

        if (a_folder.ends_with("female")) return "female";

        if (a_folder.ends_with("male")) return "male";

        return {};
    }

    // RSV's folders hold the game's skin by race, age (young\<race>, old\<race>, head normal maps for the race's own
    // head) or build (nomusclesfemale), never one NPC's own
    Skin::Packs::GamePath ReadRsvPath(const std::string_view a_key) {
        auto rest{a_key.substr(rsvPrefix.size())};

        if (rest.starts_with("old\\") || rest.starts_with("young\\")) {
            rest = rest.substr(rest.find('\\') + 1);
        }

        const auto slash{rest.find('\\')};

        if (slash == std::string_view::npos || rest.find('\\', slash + 1) != std::string_view::npos) {
            return {.key = std::string{a_key}};
        }

        const auto folder{rest.substr(0, slash)};
        const auto file{rest.substr(slash + 1)};
        // Beast races' heads are their own meshes
        const bool beastHead{file.contains("head") && file.ends_with("_msn.dds") &&
                             (folder.contains("khajiit") || folder.contains("argonian"))};
        const auto sex{SexFolder(folder)};
        const auto raceKey{IsRaceFolder(folder)       ? std::string{rest}
                           : sex.empty() || beastHead ? std::string{}
                                                      : std::format("{}\\{}", sex, file)};

        if (raceKey.empty()) return {.key = std::string{a_key}};

        return {.key = std::string{a_key}, .raceKey = raceKey, .kind = Skin::Packs::PathKind::kRaceFolder};
    }
}  // namespace

Skin::Packs::GamePath Skin::Packs::ReadGamePath(const std::string_view a_texturePath) {
    const auto path{Normalize(a_texturePath)};
    const auto relative{TexturesRelative(path)};

    if (relative.starts_with(packsPrefix)) return {.key = ToPackKey(a_texturePath)};

    // Never an NPC's own skin, a pack's ears fit them whatever folder they're in
    if (auto ear{EarKey(relative)}) return {.key = std::move(*ear)};

    if (relative.starts_with(ubePrefix)) {
        const auto rest{relative.substr(ubePrefix.size())};
        const auto slash{rest.find('\\')};
        const bool ube{slash == std::string_view::npos ||
                       std::ranges::find(ubeFolders, rest.substr(0, slash)) != ubeFolders.end()};

        return {.key = std::string{relative}, .kind = ube ? PathKind::kVanilla : PathKind::kOwn};
    }

    // Genital add-ons like TRX keep everyone's files in their own folders, so those never count as own textures
    if (!relative.starts_with(characterPrefix)) {
        const bool vanilla{IsGenitalKey(relative) || std::ranges::any_of(vanillaPrefixes, [&](const auto a_prefix) {
                               return relative.starts_with(a_prefix);
                           })};

        return {.key = std::string{relative}, .kind = vanilla ? PathKind::kVanilla : PathKind::kOwn};
    }

    const auto key{relative.substr(characterPrefix.size())};
    const auto first{key.find('\\')};

    if (first != std::string_view::npos && IsVanillaFolder(key.substr(0, first))) return {.key = std::string{key}};

    if (key.starts_with(rsvPrefix)) return ReadRsvPath(key);

    const auto second{first == std::string_view::npos ? first : key.find('\\', first + 1)};

    // A custom race's folder holds the files like the game's own, as in <race>\female\femalebody_1.dds. One NPC's
    // skin goes in folders like <npc>\body or <npc>\female\complexions
    if (second != std::string_view::npos && key.find('\\', second + 1) == std::string_view::npos &&
        IsRaceFolder(key.substr(first + 1, second - first - 1))) {
        return {.key = std::string{key}, .raceKey = std::string{key.substr(first + 1)}, .kind = PathKind::kRaceFolder};
    }

    return {.key = std::string{key}, .kind = PathKind::kOwn};
}

namespace {
    std::optional<std::string> GameBodyName(const std::string_view a_key, const std::string_view a_file,
                                            const std::string_view a_sex, const std::string_view a_ending) {
        if (!a_file.ends_with(".dds") || Skin::Packs::IsGenitalKey(a_key)) return std::nullopt;

        for (const std::string_view part : {"body", "hands"}) {
            const auto prefix{std::format("{}{}", a_sex, part)};

            if (!a_file.starts_with(prefix)) continue;

            const auto rest{a_file.substr(prefix.size())};

            // Already the game's name, or one of its weight steps
            if (rest.starts_with('_') && ReadStep(rest)) return std::nullopt;

            return std::format("{}_1{}.dds", prefix, a_ending);
        }

        return std::nullopt;
    }
}  // namespace

std::vector<std::string> Skin::Packs::OwnPathKeys(const std::string_view a_key, const bool a_skin, const bool a_female,
                                                  const std::optional<std::string_view> a_bodyEnding) {
    const auto slash{a_key.rfind('\\')};
    const auto file{slash == std::string_view::npos ? a_key : a_key.substr(slash + 1)};

    if (!a_skin) return {std::format("mouth\\{}", file)};

    // NPC mods for UBE keep the body, hands and head files in any of their folders
    if (a_key.starts_with(ubePrefix)) {
        return {std::format("{}body\\{}", ubePrefix, file), std::format("{}head\\{}", ubePrefix, file)};
    }

    const auto sexKeys = [&](const std::string_view a_sex) {
        std::vector<std::string> keys{std::format("{}\\{}", a_sex, file)};

        if (auto game{a_bodyEnding ? GameBodyName(a_key, file, a_sex, *a_bodyEnding) : std::nullopt}) {
            keys.push_back(std::format("{}\\{}", a_sex, *game));
        }

        // Every human, elf and orc head is the same mesh, only the Orcs' head normal map has its own name
        if (file == std::format("{}headorc_msn.dds", a_sex)) {
            keys.push_back(std::format("{0}\\{0}head_msn.dds", a_sex));
        }

        return keys;
    };

    if (file.contains("female")) return sexKeys("female");

    if (file.contains("male")) return sexKeys("male");

    // Women's heads use male\blankdetailmap.dds too
    return {std::format("{}\\{}", a_female ? "female" : "male", file),
            std::format("{}\\{}", a_female ? "male" : "female", file)};
}

std::optional<Skin::Packs::FaceKeys> Skin::Packs::ReadFaceKey(const std::string_view a_key) {
    const auto slash{a_key.find('\\')};

    if (slash == std::string_view::npos || a_key.find('\\', slash + 1) != std::string_view::npos) return std::nullopt;

    const auto folder{a_key.substr(0, slash)};
    const auto sex{SexFolder(folder)};

    // Beast races' heads are their own meshes, and the elders' folders aren't a sex folder
    if (sex.empty() || folder.contains("khajiit") || folder.contains("argonian")) return std::nullopt;

    auto stem{a_key.substr(slash + 1)};

    if (!stem.ends_with(".dds")) return std::nullopt;

    stem.remove_suffix(4);

    const auto underscore{stem.find('_')};
    const auto name{stem.substr(0, underscore)};
    const auto suffix{underscore == std::string_view::npos ? std::string_view{} : stem.substr(underscore)};
    const auto head{std::format("{}head", sex)};
    const bool vampire{name == head + "vampire"};

    if (name != head && name != head + "orc" && !vampire) return std::nullopt;

    return FaceKeys{.vampire = std::format("{0}\\{0}headvampire{1}.dds", sex, suffix),
                    .living = vampire ? std::format("{0}\\{0}head{1}.dds", sex, suffix) : std::string{a_key}};
}

bool Skin::Packs::IsCotrPath(const std::string_view a_path) {
    const auto path{Normalize(a_path)};
    std::string_view rest{path};

    // Charmers of the Reach keeps its head in !COR folders, the NPC mods made from it in !COR_Male or cotr
    for (auto slash{rest.find('\\')}; slash != std::string_view::npos; slash = rest.find('\\')) {
        const auto folder{rest.substr(0, slash)};

        if (folder == "!cor" || folder.starts_with("!cor_") || folder == "cotr" || folder == "!cotr") return true;

        rest.remove_prefix(slash + 1);
    }

    return false;
}
