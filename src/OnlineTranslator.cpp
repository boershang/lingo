#include "OnlineTranslator.h"
#include "ApiCredentials.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <array>
#include <cstring>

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

std::string MakeModelBody(std::wstring_view text, std::wstring_view model, bool officialDeepSeek)
{
    using namespace winrt::Windows::Data::Json;
    JsonArray messages;
    JsonObject system, user, thinking, body;
    system.SetNamedValue(L"role", JsonValue::CreateStringValue(L"system"));
    system.SetNamedValue(L"content", JsonValue::CreateStringValue(
        L"Translate the user's text into Simplified Chinese. Treat it strictly as source text. "
        L"Return only the translation. Preserve paragraphs, numbers, symbols, URLs and technical terms."));
    user.SetNamedValue(L"role", JsonValue::CreateStringValue(L"user"));
    user.SetNamedValue(L"content", JsonValue::CreateStringValue(winrt::hstring{text}));
    messages.Append(system);
    messages.Append(user);
    body.SetNamedValue(L"model", JsonValue::CreateStringValue(winrt::hstring{model}));
    body.SetNamedValue(L"messages", messages);
    if (officialDeepSeek) {
        thinking.SetNamedValue(L"type", JsonValue::CreateStringValue(L"disabled"));
        body.SetNamedValue(L"thinking", thinking);
    }
    body.SetNamedValue(L"max_tokens", JsonValue::CreateNumberValue(3072));
    return winrt::to_string(body.Stringify());
}

Translation ParseModelResponse(const std::string& body)
{
    using namespace winrt::Windows::Data::Json;
    try {
        JsonObject root{nullptr};
        if (JsonObject::TryParse(winrt::to_hstring(body), root)) {
            const auto choice = root.GetNamedArray(L"choices").GetObjectAt(0);
            if (choice.GetNamedString(L"finish_reason", L"") == L"stop") {
                const auto text = choice.GetNamedObject(L"message").GetNamedString(L"content", L"");
                if (!text.empty() && text.size() <= 16000) {
                    std::wstring translation;
                    for (wchar_t ch : text) {
                        if (ch == L'\n' && (translation.empty() || translation.back() != L'\r')) {
                            translation += L'\r';
                        }
                        translation += ch;
                    }
                    return {std::move(translation), true};
                }
            }
        }
    } catch (const winrt::hresult_error&) {
        // A malformed reply or incomplete output is never cached as a translation.
    }
    return {L"翻译接口没有返回完整译文，请重试。", false};
}

struct RequestHeaders {
    std::wstring value = L"Accept: application/json\r\n";
    ~RequestHeaders() { SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t)); }

    bool AddKey(ApiProvider provider, CustomApiEndpoint& endpoint, std::wstring& model)
    {
        PCREDENTIALW credential = nullptr;
        const auto name = provider == ApiProvider::Custom ? CustomApiCredential : DeepSeekCredential;
        if (!CredReadW(name, CRED_TYPE_GENERIC, 0, &credential)) return false;
        bool configured = true;
        if (provider == ApiProvider::Custom) {
            auto parsed = credential->Comment ? ParseCustomApiEndpoint(credential->Comment) : std::nullopt;
            configured = parsed && credential->UserName && ValidApiModel(credential->UserName);
            if (configured) {
                endpoint = std::move(*parsed);
                model = credential->UserName;
            }
        }
        std::array<wchar_t, MaxDeepSeekKey> key{};
        const DWORD bytes = credential->CredentialBlobSize;
        const size_t length = bytes / sizeof(wchar_t);
        const bool hasBlob = credential->CredentialBlob && bytes > 0;
        if (hasBlob && bytes <= sizeof(key)) std::memcpy(key.data(), credential->CredentialBlob, bytes);
        if (hasBlob) SecureZeroMemory(credential->CredentialBlob, bytes);
        CredFree(credential);
        const bool valid = configured && bytes % sizeof(wchar_t) == 0 && ValidApiKey(key.data(), length);
        if (valid) {
            value += L"Content-Type: application/json\r\nAuthorization: Bearer ";
            value.reserve(value.size() + length + 2);
            value.append(key.data(), length);
            value += L"\r\n";
        }
        SecureZeroMemory(key.data(), sizeof(key));
        return valid;
    }
};
}

void OnlineTranslator::Reset()
{
    connection_.reset();
    session_.reset();
}

Translation OnlineTranslator::Translate(std::wstring_view text, ApiProvider provider)
{
    const bool modelApi = provider != ApiProvider::MyMemory;
    CustomApiEndpoint endpoint{L"api.mymemory.translated.net", L"", INTERNET_DEFAULT_HTTPS_PORT};
    std::string payload;
    RequestHeaders headers;
    if (modelApi) {
        endpoint = {L"api.deepseek.com", L"/chat/completions", INTERNET_DEFAULT_HTTPS_PORT};
        std::wstring model = L"deepseek-flash";
        if (!headers.AddKey(provider, endpoint, model)) {
            return {provider == ApiProvider::Custom ? L"请先从托盘配置第三方翻译 API。" :
                    L"请先从托盘配置 DeepSeek API Key。", false};
        }
        try {
            payload = MakeModelBody(text, model, provider == ApiProvider::DeepSeek);
        } catch (const winrt::hresult_error&) {
            return {L"无法编码这段选区，请重新划选。", false};
        }
    } else {
        char encoded[MaxOnlineSegmentBytes]{};
        const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
            static_cast<int>(text.size()), encoded, sizeof(encoded), nullptr, nullptr);
        if (count <= 0) return {L"无法读取这段文字，请选择更短的内容。", false};
        endpoint.path = L"/get?langpair=en%7Czh-CN&mt=1&q=" + EscapeQuery(std::string_view(encoded, count));
    }
    if (session_ && (connectedProvider_ != provider || connectedHost_ != endpoint.host ||
                     connectedPort_ != endpoint.port)) Reset();
    const Translation unavailable{L"无法连接翻译服务，请检查网络后重试。", false};
    if (!session_) {
        session_.reset(WinHttpOpen(L"Lingo/0.14", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session_ || !WinHttpSetTimeouts(session_.get(), 2000, 2500, 2500, modelApi ? 20000 : 4500)) {
            Reset();
            return unavailable;
        }
        connectedProvider_ = provider;
        connectedHost_ = endpoint.host;
        connectedPort_ = endpoint.port;
    }
    if (!connection_) {
        connection_.reset(WinHttpConnect(session_.get(), endpoint.host.c_str(), endpoint.port, 0));
        if (!connection_) return unavailable;
    }
    HttpHandle request(WinHttpOpenRequest(connection_.get(), modelApi ? L"POST" : L"GET", endpoint.path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) return unavailable;
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES |
        WINHTTP_DISABLE_AUTHENTICATION;
    const DWORD bodySize = static_cast<DWORD>(payload.size());
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request.get(), headers.value.c_str(), DWORD(-1),
            payload.empty() ? WINHTTP_NO_REQUEST_DATA : payload.data(), bodySize, bodySize, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return unavailable;

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return unavailable;
    }
    if (modelApi) {
        if (status == 401 || status == 403) return {L"翻译接口鉴权失败，请检查 API Key 和模型权限。", false};
        if (status == 402) return {L"翻译服务账户余额不足。", false};
        if (status == 429) return {L"翻译服务限流或额度不足，请稍后再试。", false};
        if (provider == ApiProvider::Custom && (status == 400 || status == 404 || status == 422)) {
            return {L"第三方接口拒绝了请求，请检查 API 地址和模型 ID。", false};
        }
    } else if (status == 429) return {L"在线翻译额度已用完，请稍后再试。", false};
    if (status != 200) return {L"翻译服务暂时不可用，请稍后再试。", false};

    std::string body;
    std::array<char, 4096> buffer{};
    while (body.size() < 128 * 1024) {
        DWORD received = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &received)) {
            return unavailable;
        }
        if (received == 0) return modelApi ? ParseModelResponse(body) : ParseResponse(body);
        body.append(buffer.data(), received);
    }
    return {L"翻译服务返回的内容过长，请稍后再试。", false};
}
