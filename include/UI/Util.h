#pragma once

namespace UI::Util {
    std::string_view TrimWhitespace(std::string_view text);

    std::wstring Utf8ToWide(std::string_view text);

    // The game keeps names in their plugin's code page, the menu and the JSON files need UTF-8
    std::string GameText(const char* a_text);

    // A faction's, race's or class's name, empty for other forms
    std::string FormFullName(const RE::TESForm* a_form);

    std::wstring ToLowerWide(const std::wstring& text);

    int CompareLinguistic(const std::wstring& a, const std::wstring& b);

    bool IsSkinTarget(RE::Actor* a_actor);

    bool IsFemale(RE::Actor* a_actor);

    struct NameOrder {
        std::string name;
        std::string displayName;
        std::wstring searchText;
        std::wstring sortKey;
        bool hasAlnum{false};
    };

    NameOrder MakeNameOrder(const std::string& a_name);

    bool IsBeforeInNameOrder(const NameOrder& a, const NameOrder& b);
}  // namespace UI::Util
