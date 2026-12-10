#pragma once

#include <windows.h>
#include <wincred.h>
#include <winhttp.h>
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

inline constexpr wchar_t DeepSeekCredential[] = L"Lingo/DeepSeekAPI";
inline constexpr wchar_t CustomApiCredential[] = L"Lingo/CustomTranslationAPI";
inline constexpr size_t MaxDeepSeekKey = 256;
inline constexpr size_t MaxApiSetting = 240;

struct CustomApiEndpoint {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port;
};

inline std::optional<CustomApiEndpoint> ParseCustomApiEndpoint(std::wstring_view url)
{
    if (url.empty() || url.size() > MaxApiSetting || std::any_of(url.begin(), url.end(), [](wchar_t c) {
        return c <= L' ' || c >= 127 || c == L'\\' || c == L'@' || c == L'#' || c == L'?';
    })) return std::nullopt;
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.data(), static_cast<DWORD>(url.size()), 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS || !parts.dwHostNameLength ||
        parts.dwExtraInfoLength || !parts.nPort) return std::nullopt;
    std::wstring path;
    if (parts.dwUrlPathLength) path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    while (!path.empty() && path.back() == L'/') path.pop_back();
    constexpr std::wstring_view suffix = L"/chat/completions";
    if (path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        path += suffix;
    }
    return CustomApiEndpoint{std::wstring(parts.lpszHostName, parts.dwHostNameLength),
                             std::move(path), parts.nPort};
}

inline bool ValidApiModel(std::wstring_view model)
{
    return !model.empty() && model.size() <= MaxApiSetting &&
        std::all_of(model.begin(), model.end(), [](wchar_t ch) { return ch > L' ' && ch < 127; });
}

inline bool ValidApiKey(const wchar_t* value, size_t length)
{
    if (length == 0 || length > MaxDeepSeekKey) return false;
    for (size_t i = 0; i < length; ++i) {
        const wchar_t ch = value[i];
        if (!(ch >= L'a' && ch <= L'z') && !(ch >= L'A' && ch <= L'Z') &&
            !(ch >= L'0' && ch <= L'9') && std::wstring_view(L"-_.~+/=").find(ch) ==
            std::wstring_view::npos) return false;
    }
    return true;
}
