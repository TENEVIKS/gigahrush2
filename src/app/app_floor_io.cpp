#include "app/app_floor_io.h"

#include <cstdio>
#include <utility>
#include <vector>

#include "app/app_paths.h"
#include "app/save_slot.h"

namespace giga::app {

void FloorIoState::slot_dir_path(char* out, std::size_t cap, int slot) const {
    if (!out || cap == 0) return;
    const std::string p = app_paths().slot_dir(slot);
    std::snprintf(out, cap, "%s", p.c_str());
}

void FloorIoState::run_save_path(char* out, std::size_t cap) const {
    if (!out || cap == 0) return;
    const std::string p = app_paths().run_save(saveSlot);
    std::snprintf(out, cap, "%s", p.c_str());
}

bool FloorIoState::commit_run(const game::SaveState& st,
                              const game::FloorDeltas& deltas) {
    std::uint32_t floors = 0;
    std::size_t total = 0;
    for (int i = 0; i < game::kFloorSlots; ++i) {
        if (deltas.stamp[i] == written_[i] || deltas.bytes[i].empty()) continue;
        const int floor = i + game::kMinFloor;
        const std::string path = slot_floor_write(saveSlot, floor);
        if (path.empty() || !write_bytes_file(deltas.bytes[i], path.c_str())) {
            std::fprintf(stderr, "[save] ОШИБКА: дельта этажа %d не легла на диск\n",
                         floor);
            return false;
        }
        written_[i] = deltas.stamp[i];
        total += deltas.bytes[i].size();
        ++floors;
    }
    std::vector<std::uint8_t> bytes;
    game::save_write(st, bytes);
    const bool ok = slot_commit(saveSlot, bytes);
    std::fprintf(stderr,
                 "[save] коммит слота %d%s: дельт этажей %u (%.2f МиБ), запись мира %.2f МиБ\n",
                 saveSlot, ok ? "" : " НЕ УДАЛСЯ", floors,
                 static_cast<double>(total) / (1024.0 * 1024.0),
                 static_cast<double>(bytes.size()) / (1024.0 * 1024.0));
    return ok;
}

void FloorIoState::read_deltas(const game::FloorColumn& floors,
                               game::FloorDeltas& deltas) {
    deltas.clear();
    std::uint32_t n = 0;
    std::size_t total = 0;
    for (std::uint32_t i = 0; i < floors.count; ++i) {
        const int floor = floors.numbers[i];
        const std::string path = slot_floor_read(saveSlot, floor);
        std::vector<std::uint8_t> bytes;
        if (path.empty() || !read_bytes_file(bytes, path.c_str()) || bytes.empty())
            continue;
        total += bytes.size();
        ++n;
        deltas.put(floor, std::move(bytes));
    }
    for (int i = 0; i < game::kFloorSlots; ++i) written_[i] = deltas.stamp[i];
    std::fprintf(stderr, "[load] слот %d: дельт этажей с диска %u (%.2f МиБ)\n", saveSlot,
                 n, static_cast<double>(total) / (1024.0 * 1024.0));
}

bool FloorIoState::read_run(game::SaveState& st, const char* path,
                            game::SaveError& err) {
    err = game::SaveError::None;
    if (!path || *path == '\0') return false;
    std::vector<std::uint8_t> bytes;
    if (!read_bytes_file(bytes, path)) return false;
    return game::save_read(bytes.data(), bytes.size(), st, &err);
}

}
