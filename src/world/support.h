#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace giga {

struct SupportMap {
    std::vector<std::uint32_t> key;
    std::vector<std::uint32_t> val;
    std::vector<std::uint32_t> used;
};

struct SupportParts {
    SupportMap cells;
    std::vector<std::uint32_t> first;
    std::vector<std::uint16_t> count;
    std::vector<std::uint64_t> words;
};

struct SupportRun {
    std::uint32_t head;
    std::uint32_t tail;
    std::uint32_t cur;
    std::uint32_t alias;
    std::uint32_t seed;
    std::uint32_t nodes;
    std::uint8_t state;
    bool fell;
    bool queued;
};

struct SupportCourt {
    struct StoredNode {
        std::uint32_t ci;
        std::uint64_t wv[8];
    };

    std::vector<std::uint32_t> touched;

    SupportParts parts;
    SupportMap seen;
    std::vector<std::uint32_t> node;
    std::vector<std::uint32_t> next;
    std::vector<std::uint32_t> runOf;
    std::vector<std::int32_t> off;
    std::vector<std::uint8_t> done;
    std::vector<SupportRun> runs;
    SupportMap atoms;
    std::vector<std::uint32_t> keys;
    std::vector<std::uint32_t> parent;
    std::vector<std::uint8_t> added;
    std::vector<std::uint32_t> order;
    std::vector<std::uint32_t> pieces;

    std::vector<std::uint32_t> cases;
    std::size_t caseHead = 0;
    SupportParts bigParts;
    SupportMap bigSeen;
    std::vector<std::uint32_t> bigQueue;
    std::vector<std::int32_t> bigOff;
    std::size_t bigHead = 0;
    std::size_t bigFirst = 0;
    std::vector<std::uint64_t> bigCells;
    std::size_t bigMarked = 0;
    std::size_t bigMarkedCap = 0;
    bool bigOpen = false;
    bool bigDirty = false;
    bool acquitted = false;
    std::vector<StoredNode> convert;
    std::size_t convertHead = 0;

    // ключ места атома, у которого твёрдое появилось или ушло: суд смотрит его и шесть соседей
    void touch(std::uint32_t key) { touched.push_back(key); }

    void clear() {
        touched.clear();
        cases.clear();
        caseHead = 0;
        bigCells.clear();
        bigMarked = 0;
        bigOpen = false;
        bigDirty = false;
        acquitted = false;
        convert.clear();
        convertHead = 0;
    }
};

}
