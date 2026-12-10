#include "PdfSelection.h"
#include "Translator.h"

#include <ole2.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace {
DWORD WindowProcess(HWND window)
{
    DWORD process = 0;
    if (window) GetWindowThreadProcessId(window, &process);
    return process;
}

bool IsGlobalFormat(UINT format)
{
    if (format == CF_UNICODETEXT || format == CF_TEXT ||
        format == CF_OEMTEXT || format == CF_LOCALE || format == CF_DIB ||
        format == CF_DIBV5 || format == CF_HDROP || format == CF_TIFF ||
        format == CF_SYLK || format == CF_DIF || format == CF_RIFF ||
        format == CF_WAVE || format == CF_DSPTEXT) return true;
    wchar_t name[96]{};
    const int length = GetClipboardFormatNameW(format, name, 96);
    if (!length) return false;
    const std::wstring_view label(name, length);
    // These OLE formats describe a live clipboard object, whose references cannot be cloned.
    return label != L"Ole Private Data" && label != L"DataObject" && label != L"Ole Clipboard PersistOnFlush";
}

struct CloseClipboardGuard {
    ~CloseClipboardGuard() { CloseClipboard(); }
};

struct FreeFormatData {
    UINT id;
    void operator()(HANDLE value) const
    {
        if (id == CF_BITMAP || id == CF_PALETTE) DeleteObject(value);
        else GlobalFree(value);
    }
};
using ClipboardMemory = std::unique_ptr<void, FreeFormatData>;

struct SavedFormat {
    UINT id;
    ClipboardMemory data;
};

bool SaveClipboard(std::vector<SavedFormat>& saved)
{
    constexpr SIZE_T maxBytes = 64 * 1024 * 1024;
    SIZE_T bytes = 0;
    std::vector<UINT> formats;
    UINT next = 0;
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        next = EnumClipboardFormats(next);
        if (!next) {
            if (GetLastError() != ERROR_SUCCESS) return false;
            break;
        }
        if (next != CF_BITMAP && next != CF_PALETTE && !IsGlobalFormat(next)) return false;
        formats.push_back(next);
    }
    for (const UINT format : formats) {
        HANDLE original = GetClipboardData(format);
        if (!original) return false;
        SIZE_T size = 0;
        if (format == CF_BITMAP) {
            BITMAP bitmap{};
            if (!GetObjectW(original, sizeof(bitmap), &bitmap) || bitmap.bmHeight <= 0 ||
                bitmap.bmWidthBytes <= 0 || !bitmap.bmPlanes) return false;
            const SIZE_T rowBytes = static_cast<SIZE_T>(bitmap.bmWidthBytes) * bitmap.bmPlanes;
            if (static_cast<SIZE_T>(bitmap.bmHeight) > (maxBytes - bytes) / rowBytes) return false;
            size = static_cast<SIZE_T>(bitmap.bmHeight) * rowBytes;
        } else if (format == CF_PALETTE) {
            const UINT entries = GetPaletteEntries(static_cast<HPALETTE>(original), 0, 0, nullptr);
            if (!entries) return false;
            size = static_cast<SIZE_T>(entries) * sizeof(PALETTEENTRY);
        } else {
            if (GlobalFlags(original) == GMEM_INVALID_HANDLE) return false;
            size = GlobalSize(original);
        }
        if (size > maxBytes - bytes) return false;
        const auto id = static_cast<CLIPFORMAT>(format);
        HANDLE copy = !size && format != CF_BITMAP && format != CF_PALETTE ?
            GlobalAlloc(GMEM_MOVEABLE, 0) : OleDuplicateData(original, id, GMEM_MOVEABLE);
        if (!copy || copy == original) return false;
        bytes += size;
        saved.push_back({format, ClipboardMemory(copy, FreeFormatData{format})});
    }
    return true;
}

std::wstring ReadClipboardText()
{
    HGLOBAL data = GetClipboardData(CF_UNICODETEXT);
    if (!data) return {};
    const auto* text = static_cast<const wchar_t*>(GlobalLock(data));
    if (!text) return {};
    const size_t capacity = std::min<size_t>(GlobalSize(data) / sizeof(wchar_t), MaxSelectionLength + 1);
    const size_t length = wcsnlen_s(text, capacity);
    std::wstring selected(text, length);
    GlobalUnlock(data);
    return selected;
}

bool RestoreClipboard(std::vector<SavedFormat>& saved)
{
    if (!EmptyClipboard()) return false;
    bool restored = true;
    for (auto& item : saved) {
        if (SetClipboardData(item.id, item.data.get())) item.data.release();
        else restored = false;
    }
    return restored;
}

bool KeysAreReleased()
{
    constexpr int keys[] = {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN, VK_LBUTTON, VK_RBUTTON, 'C'};
    for (const int key : keys) {
        if (GetAsyncKeyState(key) & 0x8000) return false;
    }
    return true;
}

bool SendCopyShortcut()
{
    INPUT keypress[4]{};
    constexpr WORD keys[] = {VK_LCONTROL, 'C', 'C', VK_LCONTROL};
    for (size_t i = 0; i < 4; ++i) {
        keypress[i].type = INPUT_KEYBOARD;
        keypress[i].ki.wVk = keys[i];
        keypress[i].ki.dwFlags = i < 2 ? 0 : KEYEVENTF_KEYUP;
    }
    const UINT sent = SendInput(4, keypress, sizeof(INPUT));
    if (sent && sent < 4) SendInput(2, keypress + 2, sizeof(INPUT));
    return sent == 4;
}
}

std::wstring ReadCopiedText(HWND clipboardWindow)
{
    if (!OpenClipboard(clipboardWindow)) return {};
    const CloseClipboardGuard clipboard;
    return ReadClipboardText();
}

bool IsPdfApplication(HWND window)
{
    const DWORD process = WindowProcess(window);
    if (!process) return false;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!handle) return false;
    wchar_t path[1024]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const BOOL queried = QueryFullProcessImageNameW(handle, 0, path, &length);
    CloseHandle(handle);
    if (!queried) return false;
    const wchar_t* slash = std::wcsrchr(path, L'\\');
    const wchar_t* name = slash ? slash + 1 : path;
    for (const wchar_t* supported : {L"zotero.exe", L"FoxitPDFReader.exe", L"FoxitReader.exe",
        L"FoxitPDFEditor.exe", L"Acrobat.exe", L"AcroRd32.exe", L"SumatraPDF.exe", L"PDFXEdit.exe"}) {
        if (_wcsicmp(name, supported) == 0) return true;
    }
    return false;
}

PdfSelection CopyPdfSelection(HWND source, HWND clipboardWindow,
                              const std::function<bool()>& stillCurrent)
{
    const DWORD target = WindowProcess(source);
    if (!target || !stillCurrent() || !KeysAreReleased()) return {};

    std::vector<SavedFormat> saved;
    DWORD previousSequence = 0;
    HWND previousOwner = nullptr;
    {
        if (!OpenClipboard(clipboardWindow)) return {};
        const CloseClipboardGuard clipboard;
        if (!SaveClipboard(saved)) return {{}, true, false};
        previousSequence = GetClipboardSequenceNumber();
        previousOwner = GetClipboardOwner();
    }
    if (!stillCurrent() || !KeysAreReleased() ||
        GetClipboardSequenceNumber() != previousSequence || GetClipboardOwner() != previousOwner ||
        !SendCopyShortcut()) return {};

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
    do {
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        if (GetClipboardSequenceNumber() == previousSequence &&
            GetClipboardOwner() == previousOwner) continue;
        if (!OpenClipboard(clipboardWindow)) continue;
        const CloseClipboardGuard clipboard;
        const HWND owner = GetClipboardOwner();
        // A copy from another application may be a new user clipboard action.
        if (WindowProcess(owner) != target) return {};
        if (owner == previousOwner && GetClipboardSequenceNumber() == previousSequence) continue;
        // Delayed rendering may run here while the clipboard is still locked.
        auto text = ReadClipboardText();
        const bool restored = RestoreClipboard(saved);
        if (!stillCurrent()) return {};
        return {std::move(text), false, !restored};
    } while (std::chrono::steady_clock::now() < deadline);
    return {};
}
