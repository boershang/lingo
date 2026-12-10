#include "SelectionReader.h"
#include "PdfSelection.h"
#include "OnlineTranslator.h"
#include "Translator.h"
#include "TranslationCache.h"
#include "PopupStyle.h"
#include "resource.h"
#include "ApiCredentials.h"

#include <shellapi.h>
#include <roapi.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace {
constexpr UINT MousePressed = WM_APP + 1;
constexpr UINT MouseReleased = WM_APP + 2;
constexpr UINT TranslationReady = WM_APP + 3;
constexpr UINT TrayEvent = WM_APP + 4;
constexpr UINT_PTR SelectionTimer = 1;
constexpr UINT CopyId = 100;
constexpr UINT CloseId = 101;
constexpr UINT PauseId = 102;
constexpr UINT ExitId = 103;
constexpr UINT OnlineId = 104;
constexpr UINT PdfClipboardId = 105;
constexpr UINT ReadClipboardId = 106;
constexpr UINT DeepSeekId = 107;
constexpr UINT DeepSeekKeyId = 108;
constexpr UINT MyMemoryId = 109;
constexpr UINT CustomApiId = 110;
constexpr UINT CustomApiKeyId = 111;
constexpr wchar_t WindowClass[] = L"MouseTranslator.Popup";
constexpr wchar_t SettingsKey[] = L"Software\\MouseTranslator";
constexpr wchar_t AppName[] = L"掠译（lingo）";

struct Result {
    SelectionRequest request;
    Translation translation;
};

struct OnlineJob {
    SelectionRequest request;
    std::wstring source;
    UINT_PTR epoch;
};

HICON LoadSmallAppIcon(HINSTANCE instance)
{
    const int width = GetSystemMetrics(SM_CXSMICON);
    const int height = GetSystemMetrics(SM_CYSMICON);
    return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_LINGO),
        IMAGE_ICON, width, height, LR_SHARED));
}

INT_PTR CALLBACK DeepSeekKeyDialog(HWND dialog, UINT message, WPARAM command, LPARAM)
{
    if (message == WM_INITDIALOG) {
        SendDlgItemMessageW(dialog, IDC_DEEPSEEK_KEY, EM_SETLIMITTEXT, MaxDeepSeekKey + 1, 0);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(command) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(command) != IDOK) return FALSE;

    std::array<wchar_t, MaxDeepSeekKey + 2> key{};
    const UINT length = GetDlgItemTextW(dialog, IDC_DEEPSEEK_KEY, key.data(),
                                       static_cast<int>(key.size()));
    const bool valid = ValidApiKey(key.data(), length);
    BOOL saved = FALSE;
    if (valid) {
        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = const_cast<wchar_t*>(DeepSeekCredential);
        credential.CredentialBlobSize = length * sizeof(wchar_t);
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(key.data());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        saved = CredWriteW(&credential, 0);
    }
    SecureZeroMemory(key.data(), sizeof(key));
    if (saved) {
        SetDlgItemTextW(dialog, IDC_DEEPSEEK_KEY, L"");
        EndDialog(dialog, IDOK);
    } else {
        MessageBoxW(dialog, valid ? L"无法保存密钥，请检查 Windows 凭据管理器。" :
            L"请输入有效的 API Key，避免包含空格或换行。", AppName, MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(dialog, IDC_DEEPSEEK_KEY));
    }
    return TRUE;
}

INT_PTR CALLBACK CustomApiDialog(HWND dialog, UINT message, WPARAM command, LPARAM)
{
    if (message == WM_INITDIALOG) {
        for (const int field : {IDC_CUSTOM_API_URL, IDC_CUSTOM_API_MODEL}) {
            SendDlgItemMessageW(dialog, field, EM_SETLIMITTEXT, MaxApiSetting + 1, 0);
        }
        SendDlgItemMessageW(dialog, IDC_CUSTOM_API_KEY, EM_SETLIMITTEXT, MaxDeepSeekKey + 1, 0);
        PCREDENTIALW credential = nullptr;
        if (CredReadW(CustomApiCredential, CRED_TYPE_GENERIC, 0, &credential)) {
            if (credential->Comment) SetDlgItemTextW(dialog, IDC_CUSTOM_API_URL, credential->Comment);
            if (credential->UserName) SetDlgItemTextW(dialog, IDC_CUSTOM_API_MODEL, credential->UserName);
            if (credential->CredentialBlob) {
                SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
            }
            CredFree(credential);
        }
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(command) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(command) != IDOK) return FALSE;

    std::array<wchar_t, MaxApiSetting + 2> url{}, model{};
    std::array<wchar_t, MaxDeepSeekKey + 2> key{};
    GetDlgItemTextW(dialog, IDC_CUSTOM_API_URL, url.data(), static_cast<int>(url.size()));
    GetDlgItemTextW(dialog, IDC_CUSTOM_API_MODEL, model.data(), static_cast<int>(model.size()));
    const UINT length = GetDlgItemTextW(dialog, IDC_CUSTOM_API_KEY, key.data(), static_cast<int>(key.size()));
    const wchar_t* issue = nullptr;
    int field = IDC_CUSTOM_API_KEY;
    if (!ParseCustomApiEndpoint(url.data())) {
        issue = L"请输入有效的 HTTPS 接口地址，地址中不能有账号、查询参数或空格。";
        field = IDC_CUSTOM_API_URL;
    } else if (!ValidApiModel(model.data())) {
        issue = L"请填写服务商提供的模型 ID。";
        field = IDC_CUSTOM_API_MODEL;
    } else if (!ValidApiKey(key.data(), length)) {
        issue = L"请输入服务商的 API Key，避免包含空格或换行。";
    } else {
        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = const_cast<wchar_t*>(CustomApiCredential);
        credential.Comment = url.data();
        credential.UserName = model.data();
        credential.CredentialBlobSize = length * sizeof(wchar_t);
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(key.data());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        if (!CredWriteW(&credential, 0)) issue = L"无法保存配置，请检查 Windows 凭据管理器。";
    }
    SecureZeroMemory(key.data(), sizeof(key));
    if (!issue) {
        SetDlgItemTextW(dialog, IDC_CUSTOM_API_KEY, L"");
        EndDialog(dialog, IDOK);
    } else {
        MessageBoxW(dialog, issue, AppName, MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(dialog, field));
    }
    return TRUE;
}

const wchar_t* ApiProviderName(ApiProvider provider)
{
    switch (provider) {
    case ApiProvider::DeepSeek: return L"DeepSeek 官方";
    case ApiProvider::Custom: return L"第三方接口";
    default: return L"MyMemory";
    }
}

class App {
public:
    int Run(HINSTANCE instance)
    {
        instance_ = instance;
        online_ = ReadPreference(L"OnlineTranslation");
        provider_ = ReadApiProvider();
        pdfClipboard_ = ReadPreference(L"PdfClipboard");
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = Dispatch;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_LINGO));
        windowClass.hIconSm = LoadSmallAppIcon(instance);
        windowClass.style = CS_DROPSHADOW;
        windowClass.lpszClassName = WindowClass;
        if (!RegisterClassExW(&windowClass)) return StartupFailed();

        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            WindowClass, AppName, WS_POPUP | WS_CLIPCHILDREN,
            0, 0, 320, 100, nullptr, nullptr, instance, this);
        if (!window_) return StartupFailed();
        label_ = CreateControl(L"EDIT", L"", ES_MULTILINE | ES_READONLY |
                               ES_AUTOVSCROLL | WS_VSCROLL, 0);
        copy_ = CreateControl(L"BUTTON", L"复制译文", BS_OWNERDRAW, CopyId);
        close_ = CreateControl(L"BUTTON", L"关闭", BS_OWNERDRAW, CloseId);
        if (!label_ || !copy_ || !close_ || !AddTray() || !StartHook()) {
            DestroyWindow(window_);
            return StartupFailed();
        }
        for (HWND button : {copy_, close_}) SetWindowSubclass(button, PopupStyle::ButtonHover, 1, 0);
        try {
            worker_ = std::thread(&App::Work, this);
            networkWorker_ = std::thread(&App::WorkOnline, this);
        } catch (...) {
            DestroyWindow(window_);
            return StartupFailed();
        }
        MSG message{};
        BOOL status;
        while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (IsWindow(window_)) DestroyWindow(window_);
        return status == -1 ? 1 : 0;
    }

private:
    static inline App* mouseApp_ = nullptr;
    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr, label_ = nullptr, copy_ = nullptr, close_ = nullptr;
    HFONT font_ = nullptr, buttonFont_ = nullptr;
    UINT fontDpi_ = 0;
    int cornerDiameter_ = 24, footerY_ = 0, padding_ = 18;
    HHOOK hook_ = nullptr;
    NOTIFYICONDATAW tray_{};
    UINT taskbarCreated_ = 0;
    bool enabled_ = true, pressed_ = false, dragged_ = false, online_ = true, pdfClipboard_ = true;
    ApiProvider provider_ = ApiProvider::MyMemory;
    POINT start_{};
    int dragX_ = 4, dragY_ = 4;
    std::atomic<UINT_PTR> generation_{0};
    SelectionRequest released_{};
    std::optional<SelectionRequest> scheduled_;
    Translation displayed_;
    std::mutex mutex_;
    std::condition_variable available_;
    std::condition_variable networkAvailable_;
    std::thread worker_;
    std::thread networkWorker_;
    bool stopping_ = false;
    std::optional<SelectionRequest> pending_;
    std::optional<OnlineJob> onlinePending_;
    std::optional<Result> ready_;
    TranslationCache cache_;
    UINT_PTR networkEpoch_ = 0;

    int StartupFailed() const
    {
        MessageBoxW(nullptr, L"无法启动划词翻译。请检查 Windows 桌面和系统托盘是否可用。",
                    AppName, MB_OK | MB_ICONERROR);
        return 1;
    }

    HWND CreateControl(const wchar_t* type, const wchar_t* caption, DWORD style, UINT id)
    {
        return CreateWindowExW(0, type, caption, WS_CHILD | WS_VISIBLE | style,
            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
            instance_, nullptr);
    }

    bool AddTray()
    {
        tray_.cbSize = sizeof(tray_);
        tray_.hWnd = window_;
        tray_.uID = 1;
        tray_.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        tray_.uCallbackMessage = TrayEvent;
        tray_.hIcon = LoadSmallAppIcon(instance_);
        UpdateTip();
        return Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
    }

    void UpdateTip()
    {
        const wchar_t* status = enabled_ ? (online_ ? ApiProviderName(provider_) : L"离线") : L"已暂停";
        swprintf_s(tray_.szTip, L"%ls · %ls", AppName, status);
    }

    void ResetTranslationState()
    {
        ++generation_;
        CancelScheduled();
        {
            std::lock_guard lock(mutex_);
            ++networkEpoch_;
            cache_.Clear();
        }
        networkAvailable_.notify_one();
        ShowWindow(window_, SW_HIDE);
    }

    void SetOnline(bool enabled)
    {
        online_ = enabled;
        ResetTranslationState();
        const DWORD preference = enabled ? 1 : 0;
        RegSetKeyValueW(HKEY_CURRENT_USER, SettingsKey, L"OnlineTranslation",
            REG_DWORD, &preference, sizeof(preference));
        UpdateTip();
        Shell_NotifyIconW(NIM_MODIFY, &tray_);
    }

    void SetApiProvider(ApiProvider provider)
    {
        provider_ = provider;
        const DWORD preference = static_cast<DWORD>(provider);
        RegSetKeyValueW(HKEY_CURRENT_USER, SettingsKey, L"ApiProvider",
            REG_DWORD, &preference, sizeof(preference));
        SetOnline(true);
    }

    static bool ReadPreference(const wchar_t* name, bool defaultValue = true)
    {
        DWORD value = 0, size = sizeof(value);
        const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, SettingsKey, name,
            RRF_RT_REG_DWORD, nullptr, &value, &size);
        return status == ERROR_SUCCESS ? value != 0 : defaultValue;
    }

    static ApiProvider ReadApiProvider()
    {
        DWORD value = 0, size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, SettingsKey, L"ApiProvider", RRF_RT_REG_DWORD,
                        nullptr, &value, &size) != ERROR_SUCCESS) {
            return ReadPreference(L"UseDeepSeek", false) ? ApiProvider::DeepSeek : ApiProvider::MyMemory;
        }
        return value <= static_cast<DWORD>(ApiProvider::Custom) ?
            static_cast<ApiProvider>(value) : ApiProvider::MyMemory;
    }

    void ShowTrayMenu()
    {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, PauseId, enabled_ ? L"暂停划词" : L"恢复划词");
        std::wstring onlineLabel = L"在线翻译（";
        onlineLabel += ApiProviderName(provider_);
        onlineLabel += L"）";
        AppendMenuW(menu, MF_STRING | (online_ ? MF_CHECKED : MF_UNCHECKED),
                    OnlineId, onlineLabel.c_str());
        if (const HMENU providers = CreatePopupMenu()) {
            AppendMenuW(providers, MF_STRING, MyMemoryId, L"MyMemory");
            AppendMenuW(providers, MF_STRING, DeepSeekId, L"DeepSeek 官方");
            AppendMenuW(providers, MF_STRING, CustomApiId, L"第三方接口");
            CheckMenuRadioItem(providers, 0, 2, static_cast<UINT>(provider_), MF_BYPOSITION);
            AppendMenuW(providers, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(providers, MF_STRING, DeepSeekKeyId, L"配置 DeepSeek 官方 Key…");
            AppendMenuW(providers, MF_STRING, CustomApiKeyId, L"配置第三方接口…");
            if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(providers), L"翻译服务")) {
                DestroyMenu(providers);
            }
        }
        AppendMenuW(menu, MF_STRING | (pdfClipboard_ ? MF_CHECKED : MF_UNCHECKED),
                    PdfClipboardId, L"Zotero / PDF 兼容取词");
        AppendMenuW(menu, MF_STRING | (enabled_ ? MF_ENABLED : MF_GRAYED),
                    ReadClipboardId, L"翻译剪贴板文字");
        AppendMenuW(menu, MF_STRING, ExitId, L"退出");
        POINT point{};
        GetCursorPos(&point);
        SetForegroundWindow(window_);
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                           point.x, point.y, 0, window_, nullptr);
        DestroyMenu(menu);
        PostMessageW(window_, WM_NULL, 0, 0);
        if (command == ReadClipboardId) {
            const auto generation = ++generation_;
            CancelScheduled();
            {
                std::lock_guard lock(mutex_);
                pending_ = SelectionRequest{nullptr, point, point, generation, online_, false, true, provider_};
            }
            available_.notify_one();
        }
        if (command == ExitId) DestroyWindow(window_);
        if (command == OnlineId) SetOnline(!online_);
        if (command == MyMemoryId) SetApiProvider(ApiProvider::MyMemory);
        if (command == DeepSeekKeyId || (command == DeepSeekId && !KeyExists(DeepSeekCredential))) {
            ShowWindow(window_, SW_HIDE);
            if (DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_DEEPSEEK_KEY), nullptr,
                                DeepSeekKeyDialog, 0) == IDOK) SetApiProvider(ApiProvider::DeepSeek);
        } else if (command == DeepSeekId) {
            SetApiProvider(ApiProvider::DeepSeek);
        }
        if (command == CustomApiKeyId || (command == CustomApiId && !KeyExists(CustomApiCredential))) {
            ShowWindow(window_, SW_HIDE);
            if (DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_CUSTOM_API), nullptr,
                                CustomApiDialog, 0) == IDOK) SetApiProvider(ApiProvider::Custom);
        } else if (command == CustomApiId) {
            SetApiProvider(ApiProvider::Custom);
        }
        if (command == PdfClipboardId) {
            pdfClipboard_ = !pdfClipboard_;
            ++generation_;
            CancelScheduled();
            const DWORD preference = pdfClipboard_ ? 1 : 0;
            RegSetKeyValueW(HKEY_CURRENT_USER, SettingsKey, L"PdfClipboard",
                REG_DWORD, &preference, sizeof(preference));
        }
        if (command == PauseId) {
            enabled_ = !enabled_;
            pressed_ = false;
            ++generation_;
            CancelScheduled();
            ShowWindow(window_, SW_HIDE);
            UpdateTip();
            Shell_NotifyIconW(NIM_MODIFY, &tray_);
        }
    }

    static bool KeyExists(const wchar_t* target)
    {
        PCREDENTIALW credential = nullptr;
        if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &credential)) return false;
        if (credential->CredentialBlob) {
            SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
        }
        CredFree(credential);
        return true;
    }

    bool StartHook()
    {
        dragX_ = std::max(2, GetSystemMetrics(SM_CXDRAG));
        dragY_ = std::max(2, GetSystemMetrics(SM_CYDRAG));
        mouseApp_ = this;
        hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, instance_, 0);
        return hook_ != nullptr;
    }

    static LRESULT CALLBACK MouseHook(int code, WPARAM event, LPARAM data)
    {
        if (code == HC_ACTION && mouseApp_->enabled_) {
            mouseApp_->OnMouse(event, reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt);
        }
        return CallNextHookEx(nullptr, code, event, data);
    }

    void OnMouse(WPARAM event, POINT point)
    {
        switch (event) {
        case WM_LBUTTONDOWN:
            start_ = point;
            pressed_ = true;
            dragged_ = false;
            ++generation_;
            PostMessageW(window_, MousePressed, generation_, 0);
            break;
        case WM_MOUSEMOVE:
            if (pressed_ && (std::abs(point.x - start_.x) >= dragX_ ||
                             std::abs(point.y - start_.y) >= dragY_)) dragged_ = true;
            break;
        case WM_LBUTTONUP:
            if (pressed_ && dragged_) {
                released_ = {GetForegroundWindow(), start_, point, generation_, online_, pdfClipboard_,
                             false, provider_};
                PostMessageW(window_, MouseReleased, generation_, 0);
            }
            pressed_ = false;
            break;
        }
    }

    void CancelScheduled()
    {
        KillTimer(window_, SelectionTimer);
        scheduled_.reset();
        std::lock_guard lock(mutex_);
        pending_.reset();
        onlinePending_.reset();
    }

    void QueueSelection()
    {
        KillTimer(window_, SelectionTimer);
        auto request = std::exchange(scheduled_, std::nullopt);
        if (!enabled_ || !request || request->generation != generation_ ||
            !request->source || request->source != GetForegroundWindow()) return;
        request->pdfClipboard = request->pdfClipboard && IsPdfApplication(request->source);
        const bool startInSource =
            request->source == GetAncestor(WindowFromPoint(request->start), GA_ROOT);
        const bool endInSource =
            request->source == GetAncestor(WindowFromPoint(request->end), GA_ROOT);
        if (!startInSource && !endInSource) return;
        if (!(startInSource && endInSource)) {
            RECT bounds{};
            if (!(request->pdfClipboard || IsChromiumWindow(request->source)) ||
                !GetWindowRect(request->source, &bounds) ||
                !PtInRect(&bounds, request->start) || !PtInRect(&bounds, request->end)) return;
        }
        {
            std::lock_guard lock(mutex_);
            pending_ = *request;
        }
        available_.notify_one();
    }

    void Work()
    {
        if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return;
        {
            SelectionReader reader;
            for (;;) {
                SelectionRequest request;
                {
                    std::unique_lock lock(mutex_);
                    available_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                    if (stopping_) break;
                    request = *std::exchange(pending_, std::nullopt);
                }
                auto text = request.manualClipboard ? ReadCopiedText(window_) : reader.Read(request);
                if (text.empty() && request.manualClipboard) {
                    Publish(request, {L"未读到剪贴板文字。请选中文字并按 Ctrl+C 再试。", false});
                    continue;
                }
                if (text.empty() && !request.pdfClipboard && request.generation == generation_) {
                    // Give the target time to publish a selection after mouse-up.
                    const auto retryAfter = std::chrono::milliseconds(
                        IsChromiumWindow(request.source) ? 100 : 50);
                    std::unique_lock lock(mutex_);
                    if (!available_.wait_for(lock, retryAfter, [this, &request] {
                        return stopping_ || pending_.has_value() || request.generation != generation_;
                    })) {
                        lock.unlock();
                        text = reader.Read(request);
                    }
                }
                if (text.empty() && request.pdfClipboard && request.generation == generation_ &&
                    request.source == GetForegroundWindow() && !reader.IsProtected()) {
                    auto copied = CopyPdfSelection(request.source, window_, [&] {
                        return request.generation == generation_ &&
                               request.source == GetForegroundWindow();
                    });
                    if (copied.clipboardUnsupported) {
                        Publish(request, {L"原剪贴板格式无法备份。请按 Ctrl+C 复制选区，再点托盘菜单的「翻译剪贴板文字」。", false});
                        continue;
                    }
                    if (copied.clipboardRestoreFailed) {
                        Publish(request, {L"原剪贴板内容未能完整恢复。", false});
                        continue;
                    }
                    text = std::move(copied.text);
                }
                if (text.empty() || !IsCurrent(request)) continue;
                if (text.size() > MaxSelectionLength) {
                    Publish(request, {L"选区超过 2,000 个字符，请分段划选。", false});
                    continue;
                }
                text = NormalizeSelection(text, true);
                auto translation = TranslateOffline(text);
                if (translation.text.empty()) continue;
                if (!request.online || translation.copyable) {
                    Publish(request, std::move(translation));
                    continue;
                }
                {
                    std::lock_guard lock(mutex_);
                    if (stopping_) break;
                    if (request.generation != generation_) continue;
                    if (auto cached = cache_.Find(text)) {
                        ready_ = Result{request, std::move(*cached)};
                    } else {
                        ready_ = Result{request, {L"翻译中…", false}};
                        onlinePending_ = OnlineJob{request, std::move(text), networkEpoch_};
                    }
                }
                PostMessageW(window_, TranslationReady, 0, 0);
                networkAvailable_.notify_one();
            }
        }
        RoUninitialize();
    }

    bool IsCurrent(const SelectionRequest& request) const
    {
        return request.generation == generation_ &&
            (request.manualClipboard || request.source == GetForegroundWindow());
    }

    void Publish(const SelectionRequest& request, Translation translation)
    {
        {
            std::lock_guard lock(mutex_);
            if (stopping_ || request.generation != generation_) return;
            ready_ = Result{request, std::move(translation)};
        }
        PostMessageW(window_, TranslationReady, 0, 0);
    }

    void WorkOnline()
    {
        const bool initialized = SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED));
        OnlineTranslator translator;
        UINT_PTR activeEpoch = 0;
        for (;;) {
            OnlineJob job;
            std::optional<Translation> cached;
            {
                std::unique_lock lock(mutex_);
                networkAvailable_.wait(lock, [this, activeEpoch] {
                    return stopping_ || onlinePending_.has_value() || activeEpoch != networkEpoch_;
                });
                if (stopping_) break;
                if (activeEpoch != networkEpoch_) {
                    translator.Reset();
                    activeEpoch = networkEpoch_;
                }
                if (!onlinePending_) continue;
                job = std::move(*onlinePending_);
                onlinePending_.reset();
                cached = cache_.Find(job.source);
            }
            if (!IsCurrent(job.request)) continue;
            Translation result;
            if (cached) {
                result = std::move(*cached);
            } else if (!initialized) {
                result = {L"无法启动在线翻译。", false};
            } else if (job.request.provider != ApiProvider::MyMemory) {
                result = translator.Translate(job.source, job.request.provider);
            } else {
                result = TranslateSelection(job.source, [&](std::wstring_view segment) -> Translation {
                    return IsCurrent(job.request) ? translator.Translate(segment) : Translation{};
                });
            }
            if (result.text.empty()) continue;
            {
                std::lock_guard lock(mutex_);
                if (stopping_) break;
                if (!cached && job.epoch == networkEpoch_) cache_.Store(std::move(job.source), result);
            }
            Publish(job.request, std::move(result));
        }
        translator.Reset();
        if (initialized) RoUninitialize();
    }

    void ShowResult()
    {
        std::optional<Result> result;
        {
            std::lock_guard lock(mutex_);
            result = std::exchange(ready_, std::nullopt);
        }
        if (!enabled_ || !result || !IsCurrent(result->request)) return;
        displayed_ = std::move(result->translation);
        SetWindowTextW(label_, displayed_.text.c_str());
        SetWindowTextW(copy_, L"复制译文");
        EnableWindow(copy_, displayed_.copyable);

        const POINT point = result->request.end;
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (!GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        // Move hidden to the destination first so GetDpiForWindow uses that monitor.
        SetWindowPos(window_, nullptr, point.x, point.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        const UINT dpi = GetDpiForWindow(window_);
        const auto scale = [dpi](int value) { return MulDiv(value, dpi ? dpi : 96, 96); };
        if (!font_ || !buttonFont_ || fontDpi_ != dpi) {
            const auto createFont = [&](int pixels, int weight) {
                return CreateFontW(-scale(pixels), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                    DEFAULT_PITCH | FF_ROMAN, L"SimSun");
            };
            if (const HFONT font = createFont(18, FW_NORMAL)) {
                SendMessageW(label_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
                if (font_) DeleteObject(font_);
                font_ = font;
            }
            if (const HFONT font = createFont(13, FW_SEMIBOLD)) {
                for (HWND control : {copy_, close_}) {
                    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
                }
                if (buttonFont_) DeleteObject(buttonFont_);
                buttonFont_ = font;
            }
            fontDpi_ = dpi;
        }
        const RECT area = monitor.rcWork;
        const int width = std::min(scale(344), static_cast<int>(area.right - area.left));
        const int gap = scale(12), copyWidth = scale(92), closeWidth = scale(48);
        const int buttonHeight = scale(32), footerHeight = 2 * gap + buttonHeight;
        cornerDiameter_ = scale(24);
        padding_ = scale(18);
        const int labelWidth = std::max(1, width - 2 * padding_);
        const int scrollWidth = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi ? dpi : 96);
        SendMessageW(label_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        const int maxLabelHeight = std::max(1, std::min(scale(255),
            static_cast<int>(area.bottom - area.top) - 2 * padding_ - footerHeight));
        int labelHeight = std::min(scale(25), maxLabelHeight);
        bool scroll = false;
        if (HDC dc = GetDC(label_)) {
            HGDIOBJ oldFont = font_ ? SelectObject(dc, font_) : nullptr;
            const auto measure = [&](int availableWidth) {
                RECT measured{0, 0, std::max(1, availableWidth), 0};
                DrawTextW(dc, displayed_.text.c_str(), -1, &measured,
                    DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
                return static_cast<int>(measured.bottom) + scale(4);
            };
            const int needed = measure(labelWidth);
            scroll = needed > maxLabelHeight;
            labelHeight = std::clamp(scroll ? measure(labelWidth - scrollWidth) : needed,
                labelHeight, maxLabelHeight);
            if (oldFont) SelectObject(dc, oldFont);
            ReleaseDC(label_, dc);
        }
        footerY_ = 2 * padding_ + labelHeight;
        const int height = footerY_ + footerHeight;
        MoveWindow(label_, padding_, padding_, labelWidth, labelHeight, TRUE);
        ShowScrollBar(label_, SB_VERT, scroll);
        SendMessageW(label_, EM_SETSEL, 0, 0);
        SendMessageW(label_, WM_VSCROLL, SB_TOP, 0);
        MoveWindow(close_, width - padding_ - closeWidth, footerY_ + gap, closeWidth, buttonHeight, TRUE);
        MoveWindow(copy_, width - padding_ - closeWidth - scale(6) - copyWidth, footerY_ + gap,
                   copyWidth, buttonHeight, TRUE);
        int x = point.x + gap, y = point.y + gap;
        if (x + width > area.right) x = point.x - width - gap;
        if (y + height > area.bottom) y = point.y - height - gap;
        x = std::clamp(x, static_cast<int>(area.left), static_cast<int>(area.right) - width);
        y = std::clamp(y, static_cast<int>(area.top), static_cast<int>(area.bottom) - height);
        const HRGN shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, cornerDiameter_, cornerDiameter_);
        if (shape && !SetWindowRgn(window_, shape, TRUE)) DeleteObject(shape);
        SetWindowPos(window_, HWND_TOPMOST, x, y, width, height, SWP_SHOWWINDOW | SWP_NOACTIVATE);
        InvalidateRect(window_, nullptr, FALSE);
    }

    void DrawPopup(HDC dc)
    {
        const auto colors = PopupStyle::Colors();
        RECT bounds{};
        GetClientRect(window_, &bounds);
        PopupStyle::RoundedRect(dc, bounds, cornerDiameter_, colors.surface, colors.outline);
        if (footerY_ > 0) {
            RECT line{padding_, footerY_, bounds.right - padding_, footerY_ + 1};
            SetDCBrushColor(dc, colors.divider);
            FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
    }

    void Copy()
    {
        if (!displayed_.copyable) return;
        const size_t bytes = (displayed_.text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!memory) return;
        void* buffer = GlobalLock(memory);
        if (buffer) {
            std::memcpy(buffer, displayed_.text.c_str(), bytes);
            GlobalUnlock(memory);
            if (OpenClipboard(window_)) {
                if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) memory = nullptr;
                CloseClipboard();
            }
        }
        if (memory) {
            GlobalFree(memory);
            SetWindowTextW(copy_, L"重试");
        } else {
            SetWindowTextW(copy_, L"已复制");
        }
    }

    void Shutdown()
    {
        Shell_NotifyIconW(NIM_DELETE, &tray_);
        if (hook_) UnhookWindowsHookEx(hook_);
        mouseApp_ = nullptr;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        available_.notify_one();
        networkAvailable_.notify_one();
        if (worker_.joinable()) worker_.join();
        if (networkWorker_.joinable()) networkWorker_.join();
        PostQuitMessage(0);
    }

    static LRESULT CALLBACK Dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE) {
            auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            app->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return app ? app->Handle(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (taskbarCreated_ && message == taskbarCreated_) {
            AddTray();
            return 0;
        }
        switch (message) {
        case MousePressed: {
            if (wParam != generation_) return 0;
            CancelScheduled();
            RECT bounds{};
            GetWindowRect(window_, &bounds);
            if (!PtInRect(&bounds, start_)) ShowWindow(window_, SW_HIDE);
            return 0;
        }
        case MouseReleased:
            if (enabled_ && wParam == generation_ && released_.generation == generation_) {
                scheduled_ = released_;
                if (!SetTimer(window_, SelectionTimer, 25, nullptr)) QueueSelection();
            }
            return 0;
        case WM_TIMER:
            if (wParam == SelectionTimer) QueueSelection();
            return 0;
        case TranslationReady:
            ShowResult();
            return 0;
        case TrayEvent:
            if (lParam == WM_RBUTTONUP || lParam == WM_LBUTTONUP) ShowTrayMenu();
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const HDC dc = BeginPaint(window_, &paint);
            DrawPopup(dc);
            EndPaint(window_, &paint);
            return 0;
        }
        case WM_PRINTCLIENT:
            DrawPopup(reinterpret_cast<HDC>(wParam));
            return 0;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == label_) {
                const auto colors = PopupStyle::Colors();
                const HDC dc = reinterpret_cast<HDC>(wParam);
                SetTextColor(dc, displayed_.copyable ? colors.text : colors.muted);
                SetBkColor(dc, colors.surface);
                SetDCBrushColor(dc, colors.surface);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            break;
        case WM_DRAWITEM:
            if (wParam == CopyId || wParam == CloseId) {
                PopupStyle::DrawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam),
                    wParam == CopyId, MulDiv(14, fontDpi_ ? fontDpi_ : 96, 96));
                return TRUE;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wParam) == CopyId) Copy();
            if (LOWORD(wParam) == CloseId) ShowWindow(window_, SW_HIDE);
            return 0;
        case WM_DESTROY:
            Shutdown();
            return 0;
        case WM_NCDESTROY:
            if (font_) DeleteObject(font_);
            if (buttonFont_) DeleteObject(buttonFont_);
            break;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }
};
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE singleInstance = CreateMutexW(nullptr, FALSE, L"Local\\MouseTranslator.Instance");
    if (!singleInstance) return 1;
    const DWORD mutexStatus = GetLastError();
    if (mutexStatus == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"已有一个掠译实例正在运行。更新时，请先从系统托盘退出旧版，再打开新版。",
                    AppName, MB_OK | MB_ICONINFORMATION);
        CloseHandle(singleInstance);
        return 0;
    }
    const int result = App{}.Run(instance);
    CloseHandle(singleInstance);
    return result;
}
