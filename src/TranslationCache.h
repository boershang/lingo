#pragma once

#include "Translator.h"
#include <algorithm>
#include <list>
#include <optional>
#include <utility>

// The caller serializes access from the selection and network workers.
class TranslationCache {
public:
    std::optional<Translation> Find(std::wstring_view source)
    {
        const auto item = std::find_if(items_.begin(), items_.end(), [source](const auto& entry) {
            return entry.first == source;
        });
        if (item == items_.end()) return std::nullopt;
        items_.splice(items_.begin(), items_, item);
        return item->second;
    }

    void Store(std::wstring source, const Translation& translation)
    {
        if (!translation.copyable || translation.text.empty() || Find(source)) return;
        items_.emplace_front(std::move(source), translation);
        if (items_.size() > 64) items_.pop_back();
    }

    void Clear() { items_.clear(); }

private:
    std::list<std::pair<std::wstring, Translation>> items_;
};
