#include "UI/Util.h"

#include "API/Links.h"
#include "STL.h"

std::string_view UI::Util::TrimWhitespace(std::string_view text) {
    constexpr std::string_view whitespace{" \t\r\n\f\v"};
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(whitespace);
    return text.substr(first, last - first + 1);
}

std::wstring UI::Util::Utf8ToWide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

namespace {
    std::uint32_t GameCodePage() {
        static const std::uint32_t codePage{[] {
            auto* const settings{RE::INISettingCollection::GetSingleton()};
            const auto* const setting{settings ? settings->GetSetting("sLanguage:General") : nullptr};
            const std::string_view language{
                setting && setting->GetType() == RE::Setting::Type::kString && setting->data.s ? setting->data.s : ""};

            if (stl::cmp(language, "RUSSIAN")) return 1251u;

            if (stl::cmp(language, "POLISH") || stl::cmp(language, "CZECH")) return 1250u;

            if (stl::cmp(language, "TURKISH")) return 1254u;

            if (stl::cmp(language, "JAPANESE")) return 932u;

            if (stl::cmp(language, "CHINESE")) return 936u;

            return 1252u;
        }()};

        return codePage;
    }
}  // namespace

std::string UI::Util::GameText(const char* a_text) {
    if (!a_text) return {};

    const std::string_view text{a_text};
    const int size{static_cast<int>(text.size())};
    const bool ascii{
        std::ranges::all_of(text, [](const char a_char) { return static_cast<unsigned char>(a_char) < 0x80; })};

    if (ascii || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0) > 0) {
        return std::string{text};
    }

    const auto codePage{GameCodePage()};
    const int wideLength{MultiByteToWideChar(codePage, 0, text.data(), size, nullptr, 0)};

    if (wideLength <= 0) return std::string{text};

    std::wstring wide(static_cast<std::size_t>(wideLength), L'\0');
    MultiByteToWideChar(codePage, 0, text.data(), size, wide.data(), wideLength);

    const int length{WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, nullptr, 0, nullptr, nullptr)};
    std::string utf8(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, utf8.data(), length, nullptr, nullptr);

    return utf8;
}

std::string UI::Util::FormFullName(const RE::TESForm* a_form) {
    const RE::TESFullName* fullName{nullptr};

    switch (a_form ? a_form->GetFormType() : RE::FormType::None) {
        case RE::FormType::Faction:
            fullName = static_cast<const RE::TESFaction*>(a_form);
            break;
        case RE::FormType::Race:
            fullName = static_cast<const RE::TESRace*>(a_form);
            break;
        case RE::FormType::Class:
            fullName = static_cast<const RE::TESClass*>(a_form);
            break;
        default:
            break;
    }

    return fullName ? GameText(fullName->fullName.c_str()) : std::string{};
}

std::wstring UI::Util::ToLowerWide(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    std::wstring lower(text.size(), L'\0');
    const int length =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING, text.data(),
                      static_cast<int>(text.size()), lower.data(), static_cast<int>(lower.size()), nullptr, nullptr, 0);
    if (length <= 0) {
        return text;
    }
    lower.resize(static_cast<std::size_t>(length));
    return lower;
}

int UI::Util::CompareLinguistic(const std::wstring& a, const std::wstring& b) {
    const int result =
        CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.data(),
                        static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), nullptr, nullptr, 0);
    if (result == 0) {
        return a.compare(b);
    }
    return result - CSTR_EQUAL;
}

bool UI::Util::IsSkinTarget(RE::Actor* a_actor) {
    return a_actor && a_actor->HasKeywordString("ActorTypeNPC") && !a_actor->IsChild() &&
           !API::OBody::GetPreviewCopyTarget(a_actor);
}

UI::Util::NameOrder UI::Util::MakeNameOrder(const std::string& a_name) {
    const auto trimmed = TrimWhitespace(a_name);
    const std::wstring wide = Utf8ToWide(trimmed);

    NameOrder order;
    order.name = a_name;
    order.displayName = trimmed.empty() ? a_name : std::string{trimmed};
    order.searchText = ToLowerWide(wide);

    // Leading symbols are skipped, so "(HIMBO) Foo" sorts under H
    std::size_t firstAlnum = wide.size();
    if (!wide.empty()) {
        std::vector<WORD> types(wide.size());
        if (GetStringTypeW(CT_CTYPE1, wide.data(), static_cast<int>(wide.size()), types.data())) {
            for (std::size_t i = 0; i < types.size(); ++i) {
                if (types[i] & (C1_ALPHA | C1_DIGIT)) {
                    firstAlnum = i;
                    break;
                }
            }
        }
    }

    order.hasAlnum = firstAlnum < wide.size();
    order.sortKey = order.hasAlnum ? wide.substr(firstAlnum) : wide;
    return order;
}

bool UI::Util::IsBeforeInNameOrder(const NameOrder& a, const NameOrder& b) {
    if (a.hasAlnum != b.hasAlnum) {
        return a.hasAlnum;
    }
    if (const int cmp = CompareLinguistic(a.sortKey, b.sortKey); cmp != 0) {
        return cmp < 0;
    }
    return a.name < b.name;
}

bool UI::Util::IsFemale(RE::Actor* a_actor) {
    const auto* const base{a_actor ? a_actor->GetActorBase() : nullptr};

    return base && base->GetSex() == RE::SEX::kFemale;
}
