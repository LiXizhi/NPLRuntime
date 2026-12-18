#pragma once
#include <string>

namespace ParaEngine { namespace RealWorld {
// Slots can be reused by any world. Only treat a face as part of SimCity
// when it still points at the corresponding local procedural material.
inline int cityMaterial(int slot, const std::string& diffuse)
{
    static const char* const names[] = {
        "asphalt", "concrete", nullptr, "track_ns", "track_ew",
        "center_ns", "center_ew", "stripe_ns", "stripe_ew",
        "crossing_ns", "crossing_ew", "drain", "utility_cut",
        "clinker", "limestone", "jade_tile", "terracotta", "zinc", "window",
        "roller_blind", "stock_shelf", "shop_sign", "noodle_sign", "pharmacy_sign"
    };
    if (slot < 104 || slot >= 104 + int(sizeof(names)/sizeof(*names))) return 0;
    const char* name = names[slot-104];
    if (!name) return 0;
    size_t end = diffuse.size();
    auto consume = [&](const char* suffix) {
        size_t n = std::char_traits<char>::length(suffix);
        while (n)
        {
            if (!end) return false;
            const char c = diffuse[--end], expected = suffix[--n];
            if (c != expected && !(expected == '/' && c == '\\')) return false;
        }
        return true;
    };
    return consume("/base.png") && consume(name) && consume("temp/SimCity/materials/") &&
        (!end || diffuse[end-1] == '/' || diffuse[end-1] == '\\') ? slot : 0;
}
}}
