#pragma once

#include "../../include/victory_mod_sdk.h"

#include <array>
#include <cstring>

namespace teleport {
struct teleport_write {
    uintptr_t address;
    const void* target;
    size_t size;
};

inline victory_game_result write_teleport_positions(
    const std::array<teleport_write, 3>& steps,
    bool (*read)(uintptr_t, void*, size_t), bool (*write)(uintptr_t, const void*, size_t)) {
    // Each transform occupies one 16-byte row or a smaller world-position vector.
    std::array<std::array<unsigned char, 16>, 3> original{};
    for (size_t i=0; i<steps.size(); ++i) {
        const auto& step=steps[i];
        if (step.size>original[i].size() || !read(step.address, original[i].data(), step.size))
            return VICTORY_GAME_FAILED;
    }
    for (size_t i=0; i<steps.size(); ++i) {
        const auto& step=steps[i];
        if (write(step.address, step.target, step.size)) continue;

        // The failed write may have copied some bytes. Restore it and earlier writes in reverse order.
        bool restored=true;
        for (size_t undo=i+1; undo>0; --undo) {
            const auto index=undo-1;
            const auto& rollback=steps[index];
            const auto* saved=original[index].data();
            if (write(rollback.address, saved, rollback.size)) continue;

            // A read-only row may still contain its original bytes.
            std::array<unsigned char, 16> actual{};
            if (!read(rollback.address, actual.data(), rollback.size) ||
                std::memcmp(actual.data(), saved, rollback.size)!=0) restored=false;
        }
        return restored ? VICTORY_GAME_FAILED : VICTORY_GAME_PARTIAL;
    }
    return VICTORY_GAME_OK;
}
}
