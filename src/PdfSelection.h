#pragma once

#include <windows.h>
#include <functional>
#include <string>

bool IsPdfApplication(HWND window);
std::wstring ReadCopiedText(HWND clipboardWindow);

struct PdfSelection {
    std::wstring text;
    bool clipboardUnsupported = false;
    bool clipboardRestoreFailed = false;
};

PdfSelection CopyPdfSelection(HWND source, HWND clipboardWindow,
                              const std::function<bool()>& stillCurrent);
