#pragma once

#include "Model.h"

#include <algorithm>
#include <cstdint>
#include <optional>

// Actor addresses are identifiers for one run only. Never dereference a saved
// address without checking that the car is still in the live server roster.
struct TrackRoster {
    std::array<std::uintptr_t, maxTasPlayers> ids{};
    std::size_t count{};

    std::optional<std::size_t> find(std::uintptr_t id) const {
        for (std::size_t i = 0; i < count; ++i) {
            if (ids[i] == id) return i;
        }
        return std::nullopt;
    }

    void add(std::uintptr_t id) {
        if (id && count < ids.size() && !find(id)) {
            ids[count++] = id;
        }
    }

    bool select(std::size_t requested, std::size_t active) {
        if (requested > count || active >= requested) return false;
        count = requested;
        // The local controller always drives the selected track. Only the
        // displaced bot switches to P1, leaving all other assignments intact.
        std::swap(ids[0], ids[active]);
        return true;
    }

    bool availableIn(const TrackRoster& live, std::size_t active) const {
        if (active >= count || !live.count || ids[active] != live.ids[0]) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if (!live.find(ids[i])) return false;
        }
        return true;
    }
};
