#pragma once

#include <json-c/json.h>

#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace AtomState {

constexpr size_t maxNodes = 16;
using Color = std::array<float, 3>;

struct Snapshot {
    std::set<std::string> tokens;
    std::map<std::string, std::string> nodeColors;
    std::array<Color, 5> palette;
    double epochMs = 0;
    pid_t ownerPid = 0;
    bool reduced = false;
};

inline json_object* member(json_object* object, const char* key) {
    json_object* value = nullptr;
    if (json_object_is_type(object, json_type_object))
        json_object_object_get_ex(object, key, &value);
    return value;
}

inline std::optional<std::string_view> string(json_object* value) {
    if (!json_object_is_type(value, json_type_string))
        return std::nullopt;
    std::string_view text(json_object_get_string(value), json_object_get_string_len(value));
    if (text.find('\0') != std::string_view::npos)
        return std::nullopt;
    return text;
}

inline std::optional<Color> hexColor(std::string_view text) {
    if (text.size() != 7 || text.front() != '#')
        return std::nullopt;
    unsigned rgb = 0;
    const auto [end, error] = std::from_chars(text.data() + 1, text.data() + text.size(), rgb, 16);
    if (error != std::errc{} || end != text.data() + text.size())
        return std::nullopt;
    return Color{float((rgb >> 16) & 255), float((rgb >> 8) & 255), float(rgb & 255)};
}

inline bool colorRole(std::string_view value) {
    return value == "theme" || value == "accent" || value == "cool" || value == "secondary";
}

// Parse into a temporary snapshot: a rejected update must not change any part
// of the palette currently being rendered.
inline std::optional<Snapshot> parse(json_object* root) {
    auto* list = member(root, "tokens");
    auto* palette = member(root, "palette");
    auto* epoch = member(root, "epochMs");
    auto* owner = member(root, "ownerPid");
    auto* reduced = member(root, "reduced");
    if (!json_object_is_type(list, json_type_array) || json_object_array_length(list) > maxNodes ||
        !json_object_is_type(palette, json_type_object) ||
        !json_object_is_type(owner, json_type_int) ||
        !json_object_is_type(reduced, json_type_boolean))
        return std::nullopt;
    if (!json_object_is_type(epoch, json_type_int) && !json_object_is_type(epoch, json_type_double))
        return std::nullopt;

    Snapshot next;
    next.epochMs = json_object_get_double(epoch);
    const auto pid = json_object_get_int64(owner);
    if (!std::isfinite(next.epochMs) || next.epochMs <= 0 || pid <= 0 ||
        pid > std::numeric_limits<pid_t>::max())
        return std::nullopt;
    next.ownerPid = static_cast<pid_t>(pid);
    next.reduced = json_object_get_boolean(reduced);

    for (size_t i = 0; i < json_object_array_length(list); ++i) {
        auto token = string(json_object_array_get_idx(list, i));
        if (!token || !token->starts_with("Atom:") || token->size() <= 5 || token->size() > 64)
            return std::nullopt;
        next.tokens.emplace(*token);
    }

    constexpr std::array names = {"background", "accent", "cool", "foreground", "secondary"};
    for (size_t i = 0; i < names.size(); ++i) {
        auto* role = member(palette, names[i]);
        if (i == 4 && !role)
            role = member(palette, "accent");
        auto text = string(role);
        auto color = text ? hexColor(*text) : std::nullopt;
        if (!color)
            return std::nullopt;
        next.palette[i] = *color;
    }

    auto* nodeColors = member(root, "nodeColors");
    if (nodeColors && !json_object_is_type(nodeColors, json_type_object))
        return std::nullopt;
    for (const auto& token : next.tokens) {
        auto* value = member(nodeColors, token.c_str());
        if (!value)
            continue;
        auto color = string(value);
        if (!color || (!colorRole(*color) && !hexColor(*color)))
            return std::nullopt;
        next.nodeColors.emplace(token, *color);
    }
    return next;
}

} // namespace AtomState
