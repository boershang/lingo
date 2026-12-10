#pragma once

#include "Translator.h"

#include <windows.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <string>

struct SelectionRequest {
    HWND source = nullptr;
    POINT start{};
    POINT end{};
    UINT_PTR generation = 0;
    bool online = false;
    bool pdfClipboard = false;
    bool manualClipboard = false;
    ApiProvider provider = ApiProvider::MyMemory;
};

bool IsChromiumWindow(HWND window);

class SelectionReader {
public:
    SelectionReader();
    std::wstring Read(const SelectionRequest& request) const;
    bool IsProtected() const;

private:
    Microsoft::WRL::ComPtr<IUIAutomation> automation_;
};
