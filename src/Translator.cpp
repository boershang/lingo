#include "Translator.h"
#include <algorithm>
#include <vector>

std::wstring NormalizeSelection(std::wstring_view text, bool preserveLines)
{
    std::wstring normalized;
    bool space = false;
    bool lastWasCr = false;
    int lines = 0;
    for (wchar_t ch : text) {
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\u00a0') {
            space = !normalized.empty();
            if (preserveLines && space && (ch == L'\r' || (ch == L'\n' && !lastWasCr))) {
                lines = std::min(lines + 1, 2);
            }
            lastWasCr = ch == L'\r';
            continue;
        }
        if (lines) normalized.append(lines, L'\n');
        else if (space) normalized += L' ';
        lines = 0;
        space = false;
        lastWasCr = false;
        normalized += ch;
    }
    return normalized;
}

Translation TranslateOffline(std::wstring_view normalized)
{
    std::wstring key = NormalizeSelection(normalized);
    for (wchar_t& ch : key) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    }
    while (!key.empty() && (key.back() == L'.' || key.back() == L'!' || key.back() == L'?')) {
        key.pop_back();
    }
    if (key.empty()) return {};

    constexpr struct { std::wstring_view source, target; } dictionary[] = {
        {L"hello", L"你好"},
        {L"hello world", L"你好，世界"},
        {L"world", L"世界"},
        {L"computer", L"计算机"},
        {L"mouse", L"鼠标"},
        {L"translation", L"翻译"},
        {L"robot", L"机器人"},
        {L"kinematics", L"运动学"},
        {L"torque", L"扭矩"},
        {L"bearing", L"轴承"},
        {L"gear ratio", L"传动比"},
        {L"degrees of freedom", L"自由度"},
        {L"parallel mechanism", L"并联机构"},
        {L"the robot has three degrees of freedom", L"该机器人具有三个自由度。"},
        {L"the parallel mechanism has three degrees of freedom", L"该并联机构具有三个自由度。"},
    };
    for (const auto& entry : dictionary) {
        if (key == entry.source) return {std::wstring(entry.target), true};
    }
    return {L"未收录此选区。可在托盘菜单启用在线翻译。", false};
}

namespace {
struct Segment {
    std::wstring_view text;
    size_t precedingLines;
};

size_t ChooseBoundary(std::wstring_view text)
{
    size_t index = 0, wordEnd = 0, sentenceEnd = 0;
    int bytes = 0;
    while (index < text.size()) {
        const wchar_t ch = text[index];
        const bool pair = ch >= 0xd800 && ch <= 0xdbff && index + 1 < text.size() &&
            text[index + 1] >= 0xdc00 && text[index + 1] <= 0xdfff;
        const int width = pair ? 4 : (ch <= 0x7f ? 1 : (ch <= 0x7ff ? 2 : 3));
        if (bytes + width > MaxOnlineSegmentBytes) break;
        bytes += width;
        index += pair ? 2 : 1;
        if (ch == L' ') wordEnd = index;
        if (index < text.size() && text[index] == L' ' &&
            (ch == L'.' || ch == L'!' || ch == L'?' || ch == L';')) sentenceEnd = index;
    }
    if (index == text.size()) return index;
    // Prefer a sentence boundary when it still makes good use of the request.
    if (sentenceEnd >= index / 2 && sentenceEnd) return sentenceEnd;
    return wordEnd >= index / 2 && wordEnd ? wordEnd : index;
}

std::vector<Segment> SplitSelection(std::wstring_view text)
{
    std::vector<Segment> segments;
    size_t lines = 0;
    while (!text.empty()) {
        if (text.front() == L'\n') {
            ++lines;
            text.remove_prefix(1);
            continue;
        }
        auto paragraph = text.substr(0, text.find(L'\n'));
        text.remove_prefix(paragraph.size());
        while (!paragraph.empty()) {
            const size_t length = ChooseBoundary(paragraph);
            auto chunk = paragraph.substr(0, length);
            paragraph.remove_prefix(length);
            while (!chunk.empty() && chunk.back() == L' ') chunk.remove_suffix(1);
            while (!paragraph.empty() && paragraph.front() == L' ') paragraph.remove_prefix(1);
            if (!chunk.empty()) {
                segments.push_back({chunk, lines});
                lines = 0;
            }
        }
    }
    return segments;
}

bool IsAsciiWord(wchar_t ch)
{
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
           (ch >= L'0' && ch <= L'9');
}
}

Translation TranslateSelection(std::wstring_view normalized,
    const std::function<Translation(std::wstring_view)>& translateSegment)
{
    const auto segments = SplitSelection(normalized);
    if (segments.empty()) return {};
    if (segments.size() > 12) return {L"选中的段落较多，请分两次划选翻译。", false};
    std::wstring combined;
    for (const auto& segment : segments) {
        auto translated = TranslateOffline(segment.text);
        if (!translated.copyable) translated = translateSegment(segment.text);
        if (!translated.copyable || translated.text.empty()) return translated;
        if (!combined.empty()) {
            if (segment.precedingLines) {
                for (size_t i = 0; i < segment.precedingLines; ++i) combined += L"\r\n";
            } else if (IsAsciiWord(combined.back()) && IsAsciiWord(translated.text.front())) {
                combined += L' ';
            }
        }
        combined += translated.text;
    }
    return {std::move(combined), true};
}
