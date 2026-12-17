// Compact, cross-world cache of the shape parameters used to build leaf
// clusters. No coordinates, lighting, player data or device handles on disk.
#pragma once
#include "RealWorldCanopy.h"
#include <array>
#include <cstdint>
#include <istream>
#include <mutex>
#include <ostream>

namespace ParaEngine { namespace RealWorld {
template<class Shape> class CanopyCache
{
    struct Entry { uint32_t key; Shape value; };
    using Table = std::array<Entry,4096>;
    Table table{};
    std::mutex guard;

    static uint32_t checksum(const Table& data)
    {
        uint32_t h=2166136261u;
        auto append=[&](const auto& values) {
            auto p=reinterpret_cast<const unsigned char*>(&values);
            for(size_t i=0;i<sizeof(values);++i) h=(h^p[i])*16777619u;
        };
        append(canopyIn); append(canopyBias); append(canopyOut); append(canopyBase);
        append(data);
        return h;
    }
    static unsigned index(uint32_t mask) { return (mask*2654435761u)>>20; }
public:
    bool read(uint32_t mask,Shape& shape)
    {
        std::lock_guard<std::mutex> lock(guard);
        const auto& slot=table[index(mask)];
        if(!mask || slot.key!=mask) return false;
        shape=slot.value;
        return true;
    }
    void insert(uint32_t mask,Shape shape)
    {
        std::lock_guard<std::mutex> lock(guard);
        table[index(mask)]={mask,shape};
    }
    // Read at most once per world, written when leaving. Mode switches only
    // exchange in-memory geometry.
    static constexpr size_t fileBytes() { return sizeof(uint32_t) + sizeof(Table); }
    bool restore(std::istream& src)
    {
        Table data;
        uint32_t signature;
        if(!src.read(reinterpret_cast<char*>(&signature),sizeof(signature)) ||
           !src.read(reinterpret_cast<char*>(&data),sizeof(data)) ||
           signature!=checksum(data)) return false;
        for(const auto& e:data)
            if(e.key && !e.value.valid()) return false;
        std::lock_guard<std::mutex> lock(guard);
        table=data;
        return true;
    }
    void save(std::ostream& dest)
    {
        Table data;
        {
            std::lock_guard<std::mutex> lock(guard);
            data=table;
        }
        uint32_t signature=checksum(data);
        dest.write(reinterpret_cast<const char*>(&signature),sizeof(signature));
        dest.write(reinterpret_cast<const char*>(&data),sizeof(data));
    }
};
}}
