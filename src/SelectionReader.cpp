#include "SelectionReader.h"
#include "Translator.h"

#include <algorithm>
#include <cwchar>
#include <utility>

using Microsoft::WRL::ComPtr;

bool IsChromiumWindow(HWND window)
{
    wchar_t name[64]{};
    return GetClassNameW(window, name, 64) &&
        std::wcscmp(name, L"Chrome_WidgetWin_1") == 0;
}

namespace {
bool NearSelection(IUIAutomationTextRange* range, const SelectionRequest& request, bool browser)
{
    SAFEARRAY* rectangles = nullptr;
    if (FAILED(range->GetBoundingRectangles(&rectangles)) || !rectangles) return false;

    const UINT dpi = GetDpiForWindow(request.source);
    const double margin = MulDiv(browser ? 28 : 14, dpi ? dpi : 96, 96);
    bool nearStart = false;
    bool nearEnd = false;
    double* values = nullptr;
    if (SafeArrayGetDim(rectangles) == 1 &&
        SUCCEEDED(SafeArrayAccessData(rectangles, reinterpret_cast<void**>(&values)))) {
        const ULONG count = rectangles->rgsabound[0].cElements;
        for (ULONG i = 0; i + 3 < count && !(nearStart && nearEnd); i += 4) {
            const double x = values[i], y = values[i + 1];
            const double width = values[i + 2], height = values[i + 3];
            if (width <= 0 || height <= 0) continue;
            const auto containsPoint = [&](POINT point) {
                return point.x >= x - margin && point.x <= x + width + margin &&
                       point.y >= y - margin && point.y <= y + height + margin;
            };
            nearStart = nearStart || containsPoint(request.start);
            nearEnd = nearEnd || containsPoint(request.end);
        }
        SafeArrayUnaccessData(rectangles);
    }
    SafeArrayDestroy(rectangles);
    return nearStart && nearEnd;
}

std::wstring ReadRange(IUIAutomationElement* element, const SelectionRequest& request, bool browser)
{
    ComPtr<IUIAutomationTextPattern> pattern;
    if (FAILED(element->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern))) ||
        !pattern) return {};
    ComPtr<IUIAutomationTextRangeArray> ranges;
    if (FAILED(pattern->GetSelection(&ranges)) || !ranges) return {};
    int count = 0;
    if (FAILED(ranges->get_Length(&count)) || count != 1) return {};
    ComPtr<IUIAutomationTextRange> range;
    if (FAILED(ranges->GetElement(0, &range)) || !range) return {};

    BSTR value = nullptr;
    if (FAILED(range->GetText(MaxSelectionLength + 1, &value))) return {};
    const auto length = SysStringLen(value);
    std::wstring selected;
    if (length && NearSelection(range.Get(), request, browser)) {
        selected.assign(value, std::min<UINT>(length, MaxSelectionLength + 1));
    }
    SysFreeString(value);
    return selected;
}

bool IsPassword(IUIAutomationElement* element)
{
    BOOL password = FALSE;
    return element && SUCCEEDED(element->get_CurrentIsPassword(&password)) && password;
}

bool PublicElement(IUIAutomationElement* element, DWORD sourceProcess)
{
    int process = 0;
    BOOL password = TRUE;
    return element && SUCCEEDED(element->get_CurrentProcessId(&process)) &&
        static_cast<DWORD>(process) == sourceProcess &&
        SUCCEEDED(element->get_CurrentIsPassword(&password)) && !password;
}

std::wstring ReadAncestors(IUIAutomationTreeWalker* walker,
                           ComPtr<IUIAutomationElement> element, DWORD process,
                           const SelectionRequest& request, bool browser)
{
    for (int depth = 0; element && depth < (browser ? 20 : 8); ++depth) {
        if (IsPassword(element.Get())) break;
        if (PublicElement(element.Get(), process)) {
            auto selection = ReadRange(element.Get(), request, browser);
            if (!selection.empty()) return selection;
        }
        ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(element.Get(), &parent))) break;
        element = std::move(parent);
    }
    return {};
}

std::wstring ReadBrowserDocument(IUIAutomation* automation, const SelectionRequest& request,
                                 DWORD process)
{
    ComPtr<IUIAutomationElement> window, document;
    ComPtr<IUIAutomationCondition> documents;
    VARIANT controlType{};
    controlType.vt = VT_I4;
    controlType.lVal = UIA_DocumentControlTypeId;
    if (FAILED(automation->ElementFromHandle(request.source, &window)) || !window ||
        FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, controlType, &documents)) ||
        FAILED(window->FindFirst(TreeScope_Descendants, documents.Get(), &document)) ||
        !PublicElement(document.Get(), process)) return {};
    return ReadRange(document.Get(), request, true);
}
}

SelectionReader::SelectionReader()
{
    ComPtr<IUIAutomation2> automation;
    if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&automation)))) {
        automation->put_ConnectionTimeout(350);
        automation->put_TransactionTimeout(500);
        automation_ = automation;
    }
}

bool SelectionReader::IsProtected() const
{
    if (!automation_) return false;
    ComPtr<IUIAutomationElement> focused;
    return SUCCEEDED(automation_->GetFocusedElement(&focused)) && IsPassword(focused.Get());
}

std::wstring SelectionReader::Read(const SelectionRequest& request) const
{
    if (!automation_ || !request.source || GetForegroundWindow() != request.source) return {};
    DWORD process = 0;
    GetWindowThreadProcessId(request.source, &process);
    if (!process || process == GetCurrentProcessId()) return {};
    const bool browser = IsChromiumWindow(request.source);

    ComPtr<IUIAutomationElement> start, end, focused;
    automation_->GetFocusedElement(&focused);
    automation_->ElementFromPoint(request.start, &start);
    automation_->ElementFromPoint(request.end, &end);
    if (IsPassword(start.Get()) || IsPassword(end.Get()) || IsPassword(focused.Get())) return {};
    if (!browser && (!PublicElement(start.Get(), process) || !PublicElement(end.Get(), process))) {
        return {};
    }

    if (PublicElement(focused.Get(), process)) {
        auto selection = ReadRange(focused.Get(), request, browser);
        if (!selection.empty()) return selection;
    }
    ComPtr<IUIAutomationTreeWalker> walker;
    const HRESULT status = browser ? automation_->get_RawViewWalker(&walker) :
                                     automation_->get_ControlViewWalker(&walker);
    if (SUCCEEDED(status) && walker) {
        auto selection = ReadAncestors(walker.Get(), end, process, request, browser);
        if (!selection.empty()) return selection;
        if (browser) {
            selection = ReadAncestors(walker.Get(), start, process, request, true);
            if (!selection.empty()) return selection;
        }
    }
    if (browser) return ReadBrowserDocument(automation_.Get(), request, process);
    return {};
}
