#include "OnlineTranslator.h"

#include <winrt/Windows.Data.Json.h>

#include <array>

namespace {
std::wstring EscapeQuery(std::string_view utf8)
{
    std::wstring query;
    constexpr wchar_t digits[] = L"0123456789ABCDEF";
    for (unsigned char byte : utf8) {
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' || byte == '.') {
            query += static_cast<wchar_t>(byte);
        } else {
            query += L'%';
            query += digits[byte >> 4];
            query += digits[byte & 15];
        }
    }
    return query;
}

Translation ParseResponse(const std::string& body)
{
    using namespace winrt::Windows::Data::Json;
    try {
        JsonObject root{nullptr};
        if (JsonObject::TryParse(winrt::to_hstring(body), root)) {
            const auto status = root.GetNamedNumber(L"responseStatus", 0);
            if (status == 429) return {L"在线翻译额度已用完，请稍后再试。", false};
            if (status == 200) {
                const auto result = root.GetNamedObject(L"responseData")
                    .GetNamedString(L"translatedText", L"");
                if (!result.empty() && result.size() <= 1600) {
                    return {std::wstring(result), true};
                }
            }
        }
    } catch (const winrt::hresult_error&) {
        // Invalid or incomplete replies cannot be displayed as translations.
    }
    return {L"翻译服务暂未返回译文，请稍后再试。", false};
}
}

void OnlineTranslator::Reset()
{
    connection_.reset();
    session_.reset();
}

Translation OnlineTranslator::Translate(std::wstring_view text)
{
    char encoded[MaxOnlineSegmentBytes]{};
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), encoded, sizeof(encoded), nullptr, nullptr);
    if (count <= 0) return {L"无法读取这段文字，请选择更短的内容。", false};
    const std::string_view utf8(encoded, count);
    const auto path = L"/get?langpair=en%7Czh-CN&mt=1&q=" + EscapeQuery(utf8);
    const Translation unavailable{L"无法连接翻译服务，请检查网络后重试。", false};
    if (!session_) {
        session_.reset(WinHttpOpen(L"Lingo/0.12", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session_ || !WinHttpSetTimeouts(session_.get(), 2000, 2500, 2500, 4500)) {
            Reset();
            return unavailable;
        }
    }
    if (!connection_) {
        connection_.reset(WinHttpConnect(session_.get(), L"api.mymemory.translated.net",
            INTERNET_DEFAULT_HTTPS_PORT, 0));
        if (!connection_) return unavailable;
    }
    HttpHandle request(WinHttpOpenRequest(connection_.get(), L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) return unavailable;
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES |
        WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request.get(), L"Accept: application/json\r\n", DWORD(-1),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return unavailable;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return unavailable;
    }
    if (status == 429) return {L"在线翻译额度已用完，请稍后再试。", false};
    if (status != 200) return {L"翻译服务暂时不可用，请稍后再试。", false};

    std::string body;
    std::array<char, 4096> buffer{};
    while (body.size() < 128 * 1024) {
        DWORD received = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &received)) {
            return unavailable;
        }
        if (received == 0) return ParseResponse(body);
        body.append(buffer.data(), received);
    }
    return {L"翻译服务返回的内容过长，请稍后再试。", false};
}
