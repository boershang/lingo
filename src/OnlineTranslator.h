#pragma once

#include "Translator.h"
#include <windows.h>
#include <winhttp.h>
#include <memory>

class OnlineTranslator {
public:
    Translation Translate(std::wstring_view text, ApiProvider provider = ApiProvider::MyMemory);
    void Reset();

private:
    struct CloseHandle {
        void operator()(HINTERNET handle) const { WinHttpCloseHandle(handle); }
    };
    using HttpHandle = std::unique_ptr<void, CloseHandle>;
    HttpHandle session_;
    HttpHandle connection_;
    ApiProvider connectedProvider_ = ApiProvider::MyMemory;
    std::wstring connectedHost_;
    INTERNET_PORT connectedPort_ = 0;
};
