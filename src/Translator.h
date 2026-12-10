#pragma once

#include <string>
#include <string_view>
#include <functional>

inline constexpr int MaxSelectionLength = 2000;
inline constexpr int MaxOnlineSegmentBytes = 500;

enum class ApiProvider { MyMemory, DeepSeek, Custom };

struct Translation {
    std::wstring text;
    bool copyable = false;
};

std::wstring NormalizeSelection(std::wstring_view text, bool preserveLines = false);
Translation TranslateOffline(std::wstring_view normalized);
Translation TranslateSelection(std::wstring_view normalized,
    const std::function<Translation(std::wstring_view)>& translateSegment);
