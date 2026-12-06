#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace live_ui::workshop_metadata {

struct Field {
    std::size_t first = std::string_view::npos;
    std::size_t last = std::string_view::npos;

    explicit operator bool() const { return first != std::string_view::npos; }
    std::string_view value(std::string_view bytes) const { return *this ? bytes.substr(first, last - first) : std::string_view{}; }
};

struct Document {
    Field title, description;
    std::size_t end = std::string_view::npos;
    std::uint64_t id = 0, owner = 0;
    bool crlf = false;
};

inline std::string_view trim(std::string_view value)
{
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}

inline std::optional<Document> parse(std::string_view bytes)
{
    if (bytes.find('\0') != std::string_view::npos) return std::nullopt;
    Document doc;
    doc.crlf = bytes.find("\r\n") != std::string_view::npos;
    bool quoted = false;
    for (std::size_t lineStart = 0; lineStart < bytes.size();) {
        const auto newline = bytes.find('\n', lineStart);
        const auto line = trim(bytes.substr(lineStart, newline - lineStart));
        if (!quoted && !line.empty()) {
            const auto key = line.substr(0, line.find_first_of(" \t"));
            const auto rest = trim(line.substr(key.size()));
            if (key == "$END") {
                if (!rest.empty() || !doc.id || !doc.owner) return std::nullopt;
                doc.end = lineStart;
                return doc;
            }
            if (key == "$ITEM_ID" || key == "$OWNER_ID") {
                auto& number = key == "$ITEM_ID" ? doc.id : doc.owner;
                if (number || rest.empty()) return std::nullopt;
                const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), number);
                if (parsed.ec != std::errc{} || parsed.ptr != rest.data() + rest.size() || !number) return std::nullopt;
            }
            if (key == "$ITEM_NAME" || key == "$ITEM_DESC") {
                auto& field = key == "$ITEM_NAME" ? doc.title : doc.description;
                if (field || rest.empty() || rest.front() != '"') return std::nullopt;
                const auto first = static_cast<std::size_t>(rest.data() - bytes.data()) + 1;
                const auto last = bytes.find('"', first);
                if (last == std::string_view::npos || (key == "$ITEM_NAME" && last > newline)) return std::nullopt;
                const auto after = bytes.find('\n', last);
                if (!trim(bytes.substr(last + 1, after - last - 1)).empty()) return std::nullopt;
                field = {first, last};
                lineStart = after == std::string_view::npos ? bytes.size() : after + 1;
                continue;
            }
        }
        for (const char c : line) {
            if (c == '"') quoted = !quoted;
        }
        lineStart = newline == std::string_view::npos ? bytes.size() : newline + 1;
    }
    return std::nullopt;
}

inline std::string lineEndings(std::string_view text, bool crlf)
{
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        if (crlf && text[i] == '\n') result.push_back('\r');
        result.push_back(text[i]);
    }
    return result;
}

inline bool supportedText(std::string_view value, bool multiline)
{
    for (const auto c : value) {
        if (c == '"' || (static_cast<unsigned char>(c) < 32 && !(multiline && (c == '\n' || c == '\t')))) return false;
    }
    return true;
}

inline std::string replace(std::string_view source, const Document& doc, std::string_view title, std::string_view description)
{
    std::string result(source);
    const auto newline = doc.crlf ? "\r\n" : "\n";
    std::string inserted;
    const auto stage = [&](const Field& field, std::string_view name, std::string_view value) {
        if (field || value.empty()) return;
        inserted += name;
        inserted += " \"";
        inserted += lineEndings(value, doc.crlf);
        inserted += '"';
        inserted += newline;
    };
    stage(doc.title, "$ITEM_NAME", title);
    stage(doc.description, "$ITEM_DESC", description);
    result.insert(doc.end, inserted);
    const auto apply = [&](const Field& field, std::string_view value) {
        if (field && lineEndings(field.value(source), false) != value) {
            const auto raw = field.value(source);
            const bool crlf = raw.find('\n') == std::string_view::npos ? doc.crlf : raw.find("\r\n") != std::string_view::npos;
            result.replace(field.first, field.last - field.first, lineEndings(value, crlf));
        }
    };
    if (doc.title && doc.description && doc.title.first > doc.description.first) {
        apply(doc.title, title);
        apply(doc.description, description);
    } else {
        apply(doc.description, description);
        apply(doc.title, title);
    }
    return result;
}

} // namespace live_ui::workshop_metadata
