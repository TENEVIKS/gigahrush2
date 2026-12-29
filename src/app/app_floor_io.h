#pragma once

#include <cstddef>
#include <cstdint>

#include "game/floor_column.h"
#include "game/save.h"

namespace giga::app {

inline constexpr int kMaxSaveSlots = 8;

class FloorIoState {
public:
    int saveSlot = 1;

    FloorIoState() = default;
    FloorIoState(const FloorIoState&) = delete;
    FloorIoState& operator=(const FloorIoState&) = delete;

    void slot_dir_path(char* out, std::size_t cap, int slot) const;
    void run_save_path(char* out, std::size_t cap) const;

    bool commit_run(const game::SaveState& st, const game::FloorDeltas& deltas);
    void read_deltas(const game::FloorColumn& floors, game::FloorDeltas& deltas);

    static bool read_run(game::SaveState& st, const char* path,
                         game::SaveError& err);

private:
    std::uint32_t written_[game::kFloorSlots] = {};
};

}
