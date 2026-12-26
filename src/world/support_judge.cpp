#include "world/support_judge.h"

#include <algorithm>
#include <bit>
#include <cstdio>

#include "core/jobs.h"
#include "world/matter_stamp.h"
#include "world/medium.h"

namespace giga {
namespace {

static_assert(kSubDim == 8 && kPlaceAtomBits == 9,
              "ключ узла и слова маски считают клетку 8^3: атом — девять бит ключа места");

constexpr std::uint32_t kLocalBudget = 512u;
constexpr std::uint32_t kBigFloodBudget = 4096u;
constexpr std::uint32_t kBigConvertBudget = 512u;
constexpr std::uint32_t kNone = 0xFFFFFFFFu;

enum : std::uint8_t { kActive = 0, kStands, kFalls };

inline std::uint32_t key_at(int ax, int ay, int az) {
    return place_of(ax >> 3, ay >> 3, az >> 3, ax & 7, ay & 7, az & 7).key;
}

inline bool solid_key(const MacroGrid& g, std::uint32_t key) {
    return g.masks()[key >> 9].test(static_cast<int>(key & 511u));
}

void map_reset(SupportMap& m, std::size_t want) {
    if (m.key.size() < want) {
        m.key.assign(want, 0);
        m.val.assign(want, 0);
    } else {
        for (const std::uint32_t i : m.used) m.key[i] = 0;
    }
    m.used.clear();
}

inline std::uint32_t map_slot(std::uint32_t key, std::size_t size) {
    return ((key + 1u) * 0x9E3779B9u >> 3) & static_cast<std::uint32_t>(size - 1);
}

void map_grow(SupportMap& m) {
    std::vector<std::uint32_t> keys, vals;
    keys.reserve(m.used.size());
    vals.reserve(m.used.size());
    for (const std::uint32_t i : m.used) {
        keys.push_back(m.key[i]);
        vals.push_back(m.val[i]);
    }
    const std::size_t n = m.key.size() < 32 ? 64 : m.key.size() * 2;
    m.key.assign(n, 0);
    m.val.assign(n, 0);
    m.used.clear();
    for (std::size_t j = 0; j < keys.size(); ++j) {
        std::uint32_t i = map_slot(keys[j] - 1u, n);
        while (m.key[i]) i = (i + 1) & static_cast<std::uint32_t>(n - 1);
        m.key[i] = keys[j];
        m.val[i] = vals[j];
        m.used.push_back(i);
    }
}

bool map_find(const SupportMap& m, std::uint32_t key, std::uint32_t* val) {
    if (m.key.empty()) return false;
    std::uint32_t i = map_slot(key, m.key.size());
    while (true) {
        const std::uint32_t k = m.key[i];
        if (k == key + 1u) {
            if (val) *val = m.val[i];
            return true;
        }
        if (k == 0) return false;
        i = (i + 1) & static_cast<std::uint32_t>(m.key.size() - 1);
    }
}

// true — ключ положен; false — уже лежал, *was — его число
bool map_put(SupportMap& m, std::uint32_t key, std::uint32_t val, std::uint32_t* was) {
    if ((m.used.size() + 1) * 2 > m.key.size()) map_grow(m);
    std::uint32_t i = map_slot(key, m.key.size());
    while (true) {
        const std::uint32_t k = m.key[i];
        if (k == key + 1u) {
            if (was) *was = m.val[i];
            return false;
        }
        if (k == 0) break;
        i = (i + 1) & static_cast<std::uint32_t>(m.key.size() - 1);
    }
    m.key[i] = key + 1u;
    m.val[i] = val;
    m.used.push_back(i);
    return true;
}

const int kDir6[6][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                         {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};

// sx<=6 (перед <<1)
constexpr std::uint64_t kSxNo7 = 0x7F7F7F7F7F7F7F7Full;
// sx>=1 (перед >>1)
constexpr std::uint64_t kSxNo0 = 0xFEFEFEFEFEFEFEFEull;
constexpr std::uint64_t kSx7 = ~kSxNo7;
constexpr std::uint64_t kSx0 = ~kSxNo0;
constexpr std::uint64_t kSy7 = 0xFF00000000000000ull;
constexpr std::uint64_t kSy0 = 0x00000000000000FFull;

inline bool comp_grow(std::uint64_t* b, const std::uint64_t* mask) {
    bool changed = false;
    for (int i = 0; i < 8; ++i) {
        std::uint64_t g = ((b[i] & kSxNo7) << 1) | ((b[i] & kSxNo0) >> 1) |
                          (b[i] << 8) | (b[i] >> 8);
        if (i > 0) g |= b[i - 1];
        if (i < 7) g |= b[i + 1];
        g = (b[i] | g) & mask[i];
        if (g != b[i]) {
            b[i] = g;
            changed = true;
        }
    }
    return changed;
}

void load_bearing_words(const World& w, const SubField<CellType>* mats,
                        std::uint32_t ci, std::uint64_t out[8]) {
    const SubMask& m = w.grid().masks()[ci];
    const CellType* pg = (mats && mats->paged(ci)) ? mats->page(ci) : nullptr;
    if (!pg) {
        // Бесстраничная клетка однородна: kMatFlow решает за все атомы разом.
        const std::uint64_t keep =
            material_bears_load(w.grid().types()[ci]) ? ~std::uint64_t{0}
                                                      : std::uint64_t{0};
        for (int i = 0; i < 8; ++i) out[i] = m.words[i] & keep;
        return;
    }
    for (int i = 0; i < 8; ++i) {
        std::uint64_t bits = m.words[i], keep = 0;
        while (bits != 0) {
            const int b = std::countr_zero(bits);
            bits &= bits - 1;
            if (material_bears_load(pg[i * 64 + b])) keep |= std::uint64_t{1} << b;
        }
        out[i] = keep;
    }
}

void parts_reset(SupportParts& s) {
    map_reset(s.cells, 16384);
    s.first.clear();
    s.count.clear();
    s.words.clear();
}

std::uint32_t cell_partition(const World& w, const SubField<CellType>* mats,
                             SupportParts& s, std::uint32_t ci) {
    std::uint32_t entry = 0;
    if (map_find(s.cells, ci, &entry)) return entry;
    std::uint64_t sw[8];
    load_bearing_words(w, mats, ci, sw);
    bool full = true;
    for (int wi = 0; wi < 8 && full; ++wi) full = sw[wi] == ~std::uint64_t{0};
    entry = static_cast<std::uint32_t>(s.first.size());
    const std::uint32_t first = static_cast<std::uint32_t>(s.words.size() / 8);
    std::uint16_t count = 0;
    if (full) {
        for (int wi = 0; wi < 8; ++wi) s.words.push_back(~std::uint64_t{0});
        count = 1;
    } else {
        std::uint64_t rest[8];
        for (int wi = 0; wi < 8; ++wi) rest[wi] = sw[wi];
        std::uint64_t comp[8];
        for (;;) {
            int seedW = -1;
            for (int wi = 0; wi < 8; ++wi)
                if (rest[wi] != 0) {
                    seedW = wi;
                    break;
                }
            if (seedW < 0) break;
            for (int wi = 0; wi < 8; ++wi) comp[wi] = 0;
            comp[seedW] = rest[seedW] & (~rest[seedW] + 1);
            while (comp_grow(comp, sw)) {
            }
            for (int wi = 0; wi < 8; ++wi) {
                s.words.push_back(comp[wi]);
                rest[wi] &= ~comp[wi];
            }
            ++count;
        }
    }
    s.first.push_back(first);
    s.count.push_back(count);
    map_put(s.cells, ci, entry, nullptr);
    return entry;
}

std::uint32_t node_of_atom(const World& w, const SubField<CellType>* mats,
                           SupportParts& s, std::uint32_t key) {
    const std::uint32_t ci = key >> 9;
    const std::uint32_t bit = key & 511u;
    const std::uint32_t e = cell_partition(w, mats, s, ci);
    const std::uint32_t first = s.first[e];
    const std::uint64_t b = std::uint64_t{1} << (bit & 63u);
    for (std::uint16_t j = 0; j < s.count[e]; ++j)
        if (s.words[(first + j) * 8 + (bit >> 6)] & b) return (ci << 8) | j;
    return kNone;
}

inline std::uint64_t face_overlap(const std::uint64_t cw[8], int d,
                                  const SubMask& nm, std::uint64_t nb[8]) {
    std::uint64_t any = 0;
    switch (d) {
    case 0:
        for (int w = 0; w < 8; ++w)
            any |= nb[w] = ((cw[w] & kSx7) >> 7) & nm.words[w];
        break;
    case 1:
        for (int w = 0; w < 8; ++w)
            any |= nb[w] = ((cw[w] & kSx0) << 7) & nm.words[w];
        break;
    case 2:
        for (int w = 0; w < 8; ++w)
            any |= nb[w] = ((cw[w] & kSy7) >> 56) & nm.words[w];
        break;
    case 3:
        for (int w = 0; w < 8; ++w)
            any |= nb[w] = ((cw[w] & kSy0) << 56) & nm.words[w];
        break;
    case 4:
        any = nb[0] = cw[7] & nm.words[0];
        break;
    case 5:
        any = nb[7] = cw[0] & nm.words[7];
        break;
    }
    return any;
}

inline void node_words(const SupportParts& s, std::uint32_t entry, std::uint32_t node,
                       std::uint64_t cw[8]) {
    // копия: разбиение соседей растит words, указатель внутрь вектора не пережил бы реаллокацию
    const std::uint64_t* src = &s.words[(s.first[entry] + (node & 255u)) * 8];
    for (int k = 0; k < 8; ++k) cw[k] = src[k];
}

// один обход соседей на оба суда: fn(узел соседа, грань) — false обрывает обход; true — узел под маской
template <class Fn>
bool each_neighbour(const World& w, const SubField<CellType>* mats, SupportParts& s,
                    std::uint32_t node, Fn&& fn) {
    const std::uint32_t ci = node >> 8;
    std::uint64_t cw[8];
    node_words(s, cell_partition(w, mats, s, ci), node, cw);
    if (w.masks().shielded_cell(ci) && w.masks().shield_overlap(ci, cw)) return true;
    const int cx = static_cast<int>(ci & 127u);
    const int cy = static_cast<int>((ci >> 7) & 127u);
    const int cz = static_cast<int>((ci >> 14) & 127u);
    for (int d = 0; d < 6; ++d) {
        const std::size_t nci = macro_index(wrap_macro(cx + kDir6[d][0]),
                                            wrap_macro(cy + kDir6[d][1]),
                                            wrap_macro(cz + kDir6[d][2]));
        // сырая маска соседа — предфильтр: решает пересечение с его опорными компонентами
        std::uint64_t nb[8] = {};
        if (face_overlap(cw, d, w.grid().masks()[nci], nb) == 0) continue;
        const std::uint32_t ne = cell_partition(w, mats, s, static_cast<std::uint32_t>(nci));
        for (std::uint16_t j = 0; j < s.count[ne]; ++j) {
            const std::uint64_t* jw = &s.words[(s.first[ne] + j) * 8];
            bool touch = false;
            for (int k = 0; k < 8 && !touch; ++k) touch = (jw[k] & nb[k]) != 0;
            if (touch && !fn((static_cast<std::uint32_t>(nci) << 8) | j, d)) return false;
        }
    }
    return false;
}

bool crumble_atoms(World& w, SubField<CellType>*& mats, std::uint32_t ci,
                   const std::uint64_t words[8]) {
    const bool cellShielded = w.masks().shielded_cell(ci);
    const SubMask& m = w.grid().masks()[ci];
    CellType* pg = mats ? mats->page(ci) : nullptr;
    bool wrote = false;
    for (int wi = 0; wi < 8; ++wi) {
        // AND с живой маской: выбитое карвом после вердикта не воскрешаем
        std::uint64_t bits = words[wi] & m.words[wi];
        while (bits != 0) {
            const int bit = wi * 64 + std::countr_zero(bits);
            bits &= bits - 1;
            if (cellShielded && w.masks().shielded(ci, bit)) continue;
            const CellType src = pg ? pg[bit] : w.grid().types()[ci];
            const CellType dst = material_detach_product(src);
            if (dst == src) continue;
            if (!pg) {
                if (!mats) mats = &w.get_or_create_sub_material();
                pg = matter_page(w.grid(), *mats, ci);
            }
            pg[bit] = dst;
            wrote = true;
        }
    }
    return wrote;
}

// клетка, осыпанная целиком, остаётся без страницы, как после подъёма из записи: иначе записи этажа разойдутся
void settle_fell(World& w, std::vector<std::uint32_t>& cells) {
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    SubField<CellType>* mats = w.cached_sub_material();
    for (const std::uint32_t ci : cells) {
        const SubMask& m = w.grid().masks()[ci];
        CellType uniform{};
        if (mats && (m.empty() || m.full()) && mats->collapse_if_uniform(ci, &uniform))
            w.grid().types_mut()[ci] = uniform;
        medium_recount_if_present(w, ci);
    }
}

void collect_mobile_cells(const World& w, std::vector<std::uint32_t>& out) {
    out.clear();
    const SubField<CellType>* mats = w.cached_sub_material();
    static_assert(kMacroCells % 64 == 0, "битсет пометок словами");
    std::vector<std::uint64_t> marked(kMacroCells / 64, 0);
    auto mark = [&](int x, int y, int z) {
        const std::size_t ci =
            macro_index(wrap_macro(x), wrap_macro(y), wrap_macro(z));
        marked[ci >> 6] |= std::uint64_t{1} << (ci & 63u);
    };
    // Предикат параллелен по z-срезам; пометка соседей пишет через срезы — только серийно
    static_assert((kMacroDim * kMacroDim) % 64 == 0,
                  "срез z обязан быть кратен слову битсета");
    std::vector<std::uint64_t> mobileBits(kMacroCells / 64, 0);
    {
        std::uint64_t* mb = mobileBits.data();
        const SubMask* masks = w.grid().masks().data();
        const CellType* types = w.grid().types().data();
        constexpr int kSlice = kMacroDim * kMacroDim;
        parallel_for(kMacroDim, [mb, masks, types, mats](int z) {
            const std::size_t lo = static_cast<std::size_t>(z) * kSlice;
            for (std::size_t ci = lo; ci < lo + kSlice; ++ci) {
                const SubMask& m = masks[ci];
                bool mobile = false;
                if (m.empty()) {
                    // Пустая маска = вся клетка типа только у материи сред
                    // (закон чтения) — это и есть однородная жидкость/газ.
                    mobile = material_is_medium(types[ci]);
                } else if (mats && mats->paged(ci)) {
                    const CellType* pg = mats->page(ci);
                    for (int wi = 0; wi < 8 && !mobile; ++wi) {
                        std::uint64_t bits = m.words[wi];
                        while (bits != 0) {
                            const int b = std::countr_zero(bits);
                            bits &= bits - 1;
                            const CellType mt = pg[wi * 64 + b];
                            if (mt != kCellAir && !material_bears_load(mt)) {
                                mobile = true;
                                break;
                            }
                        }
                    }
                } else {
                    mobile = !material_bears_load(types[ci]);
                }
                if (mobile) mb[ci >> 6] |= std::uint64_t{1} << (ci & 63u);
            }
        });
    }
    for (std::uint32_t wi = 0; wi < kMacroCells / 64; ++wi) {
        std::uint64_t bits = mobileBits[wi];
        while (bits != 0) {
            const int b = std::countr_zero(bits);
            bits &= bits - 1;
            const std::uint32_t ci = wi * 64 + static_cast<std::uint32_t>(b);
            const int x = static_cast<int>(ci & 127u);
            const int y = static_cast<int>((ci >> 7) & 127u);
            const int z = static_cast<int>(ci >> 14);
            mark(x, y, z);
            for (const auto& d : kDir6) mark(x + d[0], y + d[1], z + d[2]);
        }
    }
    for (std::uint32_t wi = 0; wi < kMacroCells / 64; ++wi) {
        std::uint64_t bits = marked[wi];
        while (bits != 0) {
            const int b = std::countr_zero(bits);
            bits &= bits - 1;
            out.push_back(wi * 64 + static_cast<std::uint32_t>(b));
        }
    }
}

struct Sweep {
    World& w;
    SubField<CellType>*& mats;
    SupportCourt& c;
    std::vector<std::uint32_t>& dirty;
    // одиночный проход чужой кусок не вливает, а примыкает к нему
    bool solo = true;
    // куски сошлись с разным смещением: связь идёт вокруг тора, местной её считать нельзя
    bool winding = false;
};

std::uint32_t run_root(const SupportCourt& c, std::uint32_t r) {
    while (c.runs[r].alias != r) r = c.runs[r].alias;
    return r;
}

void sweep_reset(SupportCourt& c) {
    parts_reset(c.parts);
    map_reset(c.seen, 1024);
    c.node.clear();
    c.next.clear();
    c.runOf.clear();
    c.off.clear();
    c.done.clear();
    c.runs.clear();
}

inline bool big_cached(const SupportCourt& c, std::uint32_t ci) {
    return !c.bigCells.empty() && ((c.bigCells[ci >> 6] >> (ci & 63u)) & 1ull) != 0ull;
}

// перемена в клетке, которую обходил большой суд: его дело судится заново, оправдание снято
inline void big_disturb(SupportCourt& c, std::uint32_t ci) {
    if (!big_cached(c, ci)) return;
    c.bigDirty = true;
    c.acquitted = false;
}

inline bool same_off(const SupportCourt& c, std::uint32_t at, const std::int32_t o[3]) {
    return c.off[at * 3] == o[0] && c.off[at * 3 + 1] == o[1] && c.off[at * 3 + 2] == o[2];
}

std::uint32_t node_add(SupportCourt& c, std::uint32_t node, std::uint32_t r, const std::int32_t o[3]) {
    const std::uint32_t at = static_cast<std::uint32_t>(c.node.size());
    c.node.push_back(node);
    c.next.push_back(kNone);
    c.runOf.push_back(r);
    c.off.insert(c.off.end(), o, o + 3);
    c.done.push_back(0);
    return at;
}

// кусок, которому принадлежит узел; новый узел начинает свой кусок со смещением o
std::uint32_t run_at(Sweep& s, std::uint32_t node, std::uint32_t seedAtom, const std::int32_t o[3]) {
    SupportCourt& c = s.c;
    std::uint32_t at = static_cast<std::uint32_t>(c.node.size());
    if (!map_put(c.seen, node, at, &at)) {
        if (!same_off(c, at, o)) s.winding = true;
        return run_root(c, c.runOf[at]);
    }
    const std::uint32_t r = static_cast<std::uint32_t>(c.runs.size());
    node_add(c, node, r, o);
    c.runs.push_back(SupportRun{at, at, at, r, seedAtom, 1u, kActive, false, false});
    return r;
}

// один узел куска: соседи встают в его цепочку; тот же узел с другим смещением — кусок замкнулся через шов
void run_step(Sweep& s, std::uint32_t r) {
    SupportCourt& c = s.c;
    std::uint32_t at = c.runs[r].cur;
    while (at != kNone && c.done[at]) at = c.next[at];
    if (at == kNone) {
        c.runs[r].cur = kNone;
        c.runs[r].state = kFalls;
        return;
    }
    c.runs[r].cur = c.next[at];
    c.done[at] = 1;
    const std::int32_t o[3] = {c.off[at * 3], c.off[at * 3 + 1], c.off[at * 3 + 2]};
    const bool shielded =
        each_neighbour(s.w, s.mats, c.parts, c.node[at], [&s, &c, &o, r](std::uint32_t nk, int d) {
            SupportRun& run = c.runs[r];
            const std::int32_t no[3] = {o[0] + kDir6[d][0], o[1] + kDir6[d][1], o[2] + kDir6[d][2]};
            std::uint32_t to = static_cast<std::uint32_t>(c.node.size());
            if (map_put(c.seen, nk, to, &to)) {
                node_add(c, nk, r, no);
                c.next[run.tail] = to;
                run.tail = to;
                ++run.nodes;
                if (run.cur == kNone) run.cur = to;
                return true;
            }
            const std::uint32_t other = run_root(c, c.runOf[to]);
            if (other == r) {
                if (same_off(c, to, no)) return true;
                run.state = kStands;
                return false;
            }
            if (c.runs[other].fell) return true;
            if (s.solo) {
                run.alias = other;
                return false;
            }
            if (!same_off(c, to, no)) {
                s.winding = true;
                return true;
            }
            SupportRun& piece = c.runs[other];
            piece.alias = r;
            c.next[run.tail] = piece.head;
            run.tail = piece.tail;
            run.nodes += piece.nodes;
            if (run.cur == kNone) run.cur = piece.head;
            if (piece.state == kStands) run.state = kStands;
            run.queued = run.queued || piece.queued;
            return true;
        });
    if (shielded) c.runs[r].state = kStands;
}

void run_fall(Sweep& s, std::uint32_t r) {
    SupportCourt& c = s.c;
    for (std::uint32_t at = c.runs[r].head; at != kNone; at = c.next[at]) {
        const std::uint32_t node = c.node[at];
        const std::uint32_t ci = node >> 8;
        std::uint64_t cw[8];
        node_words(c.parts, cell_partition(s.w, s.mats, c.parts, ci), node, cw);
        if (!crumble_atoms(s.w, s.mats, ci, cw)) continue;
        s.dirty.push_back(ci);
        big_disturb(c, ci);
    }
    c.runs[r].fell = true;
}

// исчерпанный кусок падает, несудимый уходит большому суду; примкнувший к чужому куску разделит его исход
void run_close(Sweep& s, std::uint32_t r) {
    SupportRun& run = s.c.runs[r];
    if (run.alias != r || run.fell || run.queued || run.state == kStands) return;
    if (run.state == kFalls) {
        run_fall(s, r);
        return;
    }
    run.queued = true;
    s.c.cases.push_back(run.seed);
}

void judge_solo(Sweep& s, std::uint32_t r) {
    SupportCourt& c = s.c;
    std::uint32_t budget = kLocalBudget;
    while (c.runs[r].alias == r && c.runs[r].state == kActive && !c.runs[r].queued && budget-- != 0)
        run_step(s, r);
    run_close(s, r);
}

// куски, на которые потеря развела соседей, шагают по очереди, пока несудимым не останется один:
// он несёт прежнюю опору целого, и обходить его незачем — если среди прочих никто не дошёл до маски
void judge_pieces(Sweep& s) {
    SupportCourt& c = s.c;
    const auto live = [&c](std::uint32_t r) {
        return c.runs[r].alias == r && c.runs[r].state == kActive;
    };
    std::uint32_t budget = kLocalBudget;
    while (budget != 0 && !s.winding) {
        std::uint32_t active = 0;
        for (const std::uint32_t r : c.pieces) active += live(r);
        if (active <= 1) break;
        for (const std::uint32_t r : c.pieces) {
            if (!live(r)) continue;
            if (budget == 0) break;
            --budget;
            run_step(s, r);
        }
    }
    std::uint32_t open = 0;
    std::uint32_t last = kNone;
    bool stands = false;
    for (const std::uint32_t r : c.pieces) {
        if (c.runs[r].alias != r) continue;
        if (c.runs[r].state == kStands) {
            stands = true;
        } else if (c.runs[r].state == kFalls) {
            run_fall(s, r);
        } else {
            ++open;
            last = r;
        }
    }
    if (open == 1 && !s.winding) {
        if (stands) {
            s.solo = true;
            judge_solo(s, last);
        }
        return;
    }
    for (const std::uint32_t r : c.pieces) run_close(s, r);
}

inline void atom_xyz(std::uint32_t key, int a[3]) {
    const std::uint32_t ci = key >> 9;
    const int bit = static_cast<int>(key & 511u);
    a[0] = static_cast<int>(ci & 127u) * kSubDim + (bit & 7);
    a[1] = static_cast<int>((ci >> 7) & 127u) * kSubDim + ((bit >> 3) & 7);
    a[2] = static_cast<int>(ci >> 14) * kSubDim + (bit >> 6);
}

inline std::uint32_t bearing_node(Sweep& s, std::uint32_t key) {
    return solid_key(s.w.grid(), key) ? node_of_atom(s.w, s.mats, s.c.parts, key) : kNone;
}

// четверть тора в атомах: шире — смещения соседей группы от её первого атома уже не однозначны
constexpr int kGroupReach = kMacroDim * kSubDim / 4;

void judge_lost(Sweep& s, const std::uint32_t* idx, std::size_t n) {
    SupportCourt& c = s.c;
    sweep_reset(c);
    s.solo = false;
    s.winding = false;
    c.pieces.clear();
    int home[3];
    atom_xyz(c.keys[idx[0]], home);
    constexpr int kSpan = kMacroDim * kSubDim;
    for (std::size_t i = 0; i < n; ++i) {
        int a[3];
        atom_xyz(c.keys[idx[i]], a);
        for (const auto& d : kDir6) {
            const std::uint32_t nk = key_at(a[0] + d[0], a[1] + d[1], a[2] + d[2]);
            const std::uint32_t node = bearing_node(s, nk);
            if (node == kNone) continue;
            std::int32_t o[3];
            for (int k = 0; k < 3; ++k) {
                const int far = ((a[k] + d[k] - home[k] + kSpan / 2) & (kSpan - 1)) - kSpan / 2;
                if (far > kGroupReach || far < -kGroupReach) s.winding = true;
                o[k] = ((home[k] + far) >> 3) - (home[k] >> 3);
            }
            const std::uint32_t r = run_at(s, node, nk, o);
            if (std::find(c.pieces.begin(), c.pieces.end(), r) == c.pieces.end())
                c.pieces.push_back(r);
        }
    }
    if (c.pieces.size() > 1) judge_pieces(s);
}

// прибавленное к стоящему опоры не меняет; судится только кусок, вставший отдельно от прежнего твёрдого
void judge_added(Sweep& s, const std::uint32_t* idx, std::size_t n) {
    SupportCourt& c = s.c;
    sweep_reset(c);
    s.solo = true;
    s.winding = false;
    for (std::size_t i = 0; i < n; ++i) {
        int a[3];
        atom_xyz(c.keys[idx[i]], a);
        for (const auto& d : kDir6) {
            const std::uint32_t nk = key_at(a[0] + d[0], a[1] + d[1], a[2] + d[2]);
            std::uint32_t j = 0;
            if (map_find(c.atoms, nk, &j) && c.added[j]) continue;
            if (bearing_node(s, nk) != kNone) return;
        }
    }
    const std::uint32_t key = c.keys[idx[0]];
    const std::uint32_t node = bearing_node(s, key);
    const std::int32_t zero[3] = {0, 0, 0};
    if (node != kNone) judge_solo(s, run_at(s, node, key, zero));
}

std::uint32_t find_root(std::vector<std::uint32_t>& p, std::uint32_t i) {
    while (p[i] != i) {
        p[i] = p[p[i]];
        i = p[i];
    }
    return i;
}

void judge_touched(World& w, SubField<CellType>*& mats, std::vector<std::uint32_t>& dirty) {
    SupportCourt& c = w.support();
    sweep_reset(c);
    map_reset(c.atoms, 256);
    c.keys.clear();
    for (const std::uint32_t key : c.touched) {
        big_disturb(c, key >> 9);
        if (map_put(c.atoms, key, static_cast<std::uint32_t>(c.keys.size()), nullptr))
            c.keys.push_back(key);
    }
    c.touched.clear();
    Sweep s{w, mats, c, dirty};
    const std::uint32_t n = static_cast<std::uint32_t>(c.keys.size());
    c.added.resize(n);
    c.parent.resize(n);
    c.order.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        c.added[i] = bearing_node(s, c.keys[i]) != kNone;
        c.parent[i] = i;
        c.order[i] = i;
    }
    // связные группы изменённых атомов: ушедшие с ушедшими, вставшие со вставшими
    for (std::uint32_t i = 0; i < n; ++i) {
        int a[3];
        atom_xyz(c.keys[i], a);
        for (int d = 0; d < 6; d += 2) {
            std::uint32_t j = 0;
            if (!map_find(c.atoms, key_at(a[0] + kDir6[d][0], a[1] + kDir6[d][1], a[2] + kDir6[d][2]),
                          &j) ||
                c.added[j] != c.added[i])
                continue;
            const std::uint32_t ri = find_root(c.parent, i);
            const std::uint32_t rj = find_root(c.parent, j);
            if (ri != rj) c.parent[ri] = rj;
        }
    }
    for (std::uint32_t i = 0; i < n; ++i) c.parent[i] = find_root(c.parent, i);
    std::sort(c.order.begin(), c.order.end(), [&c](std::uint32_t a, std::uint32_t b) {
        return c.parent[a] != c.parent[b] ? c.parent[a] < c.parent[b] : a < b;
    });
    for (std::uint32_t lo = 0; lo < n;) {
        std::uint32_t hi = lo + 1;
        while (hi < n && c.parent[c.order[hi]] == c.parent[c.order[lo]]) ++hi;
        if (c.added[c.order[lo]])
            judge_added(s, &c.order[lo], hi - lo);
        else
            judge_lost(s, &c.order[lo], hi - lo);
        lo = hi;
    }
}

void big_mark(SupportCourt& c) {
    if (c.bigCells.empty()) c.bigCells.assign(kMacroCells / 64, 0ull);
    const SupportMap& m = c.bigParts.cells;
    // рост таблицы пересобирает порядок: метим заново с начала, метка идемпотентна
    if (c.bigMarked > m.used.size() || c.bigMarkedCap != m.key.size()) c.bigMarked = 0;
    c.bigMarkedCap = m.key.size();
    for (; c.bigMarked < m.used.size(); ++c.bigMarked) {
        const std::uint32_t ci = m.key[m.used[c.bigMarked]] - 1u;
        c.bigCells[ci >> 6] |= 1ull << (ci & 63u);
    }
}

void big_forget(SupportCourt& c) {
    if (!c.bigCells.empty())
        for (const std::uint32_t i : c.bigParts.cells.used) {
            const std::uint32_t ci = c.bigParts.cells.key[i] - 1u;
            c.bigCells[ci >> 6] &= ~(1ull << (ci & 63u));
        }
    c.bigMarked = 0;
    parts_reset(c.bigParts);
    map_reset(c.bigSeen, 4096);
    c.bigQueue.clear();
    c.bigOff.clear();
    c.bigHead = 0;
    c.bigFirst = 0;
    c.bigDirty = false;
    c.acquitted = false;
}

void big_step(World& w, SubField<CellType>*& mats, std::vector<std::uint32_t>& dirty) {
    SupportCourt& c = w.support();
    std::uint32_t budget = kBigFloodBudget;
    for (;;) {
        if (c.convertHead < c.convert.size()) {
            std::uint32_t left = kBigConvertBudget;
            while (left-- != 0 && c.convertHead < c.convert.size()) {
                const SupportCourt::StoredNode& sn = c.convert[c.convertHead++];
                if (crumble_atoms(w, mats, sn.ci, sn.wv)) dirty.push_back(sn.ci);
            }
            if (c.convertHead < c.convert.size()) return;
            c.convert.clear();
            c.convertHead = 0;
        }
        if (!c.bigOpen) {
            if (c.caseHead >= c.cases.size()) {
                c.cases.clear();
                c.caseHead = 0;
                return;
            }
            const std::uint32_t seed = c.cases[c.caseHead];
            const auto seed_node = [&] {
                return solid_key(w.grid(), seed) ? node_of_atom(w, mats, c.bigParts, seed) : kNone;
            };
            // оправданное прежними делами остаётся опорой, пока рядом ничего не меняли: до него и обходим
            if (!c.acquitted) big_forget(c);
            const std::uint32_t node = seed_node();
            c.bigFirst = c.bigQueue.size();
            c.bigHead = c.bigFirst;
            if (node == kNone ||
                !map_put(c.bigSeen, node, static_cast<std::uint32_t>(c.bigFirst), nullptr)) {
                big_mark(c);
                ++c.caseHead;
                continue;
            }
            c.bigQueue.push_back(node);
            c.bigOff.insert(c.bigOff.end(), 3, 0);
            c.bigOpen = true;
        }
        bool stands = false;
        while (!stands && c.bigHead < c.bigQueue.size() && budget != 0) {
            --budget;
            const std::size_t at = c.bigHead++;
            const std::int32_t o[3] = {c.bigOff[at * 3], c.bigOff[at * 3 + 1], c.bigOff[at * 3 + 2]};
            bool wrapped = false;
            const bool shielded =
                each_neighbour(w, mats, c.bigParts, c.bigQueue[at], [&](std::uint32_t nk, int d) {
                    const std::int32_t no[3] = {o[0] + kDir6[d][0], o[1] + kDir6[d][1],
                                                o[2] + kDir6[d][2]};
                    std::uint32_t to = static_cast<std::uint32_t>(c.bigQueue.size());
                    if (map_put(c.bigSeen, nk, to, &to)) {
                        c.bigQueue.push_back(nk);
                        c.bigOff.insert(c.bigOff.end(), no, no + 3);
                        return true;
                    }
                    // узел прежнего дела оправдан; свой узел с другим смещением — кусок замкнулся через шов тора
                    wrapped = to < c.bigFirst || c.bigOff[to * 3] != no[0] ||
                              c.bigOff[to * 3 + 1] != no[1] || c.bigOff[to * 3 + 2] != no[2];
                    return !wrapped;
                });
            stands = shielded || wrapped;
        }
        big_mark(c);
        if (!stands && c.bigHead < c.bigQueue.size()) return;
        c.bigOpen = false;
        if (stands) {
            c.acquitted = !c.bigDirty;
            ++c.caseHead;
            continue;
        }
        // пока шёл обход, рядом меняли твёрдое: приговор «без опоры» по устаревшему обходу не выносят
        if (c.bigDirty) continue;
        c.acquitted = false;
        c.convert.reserve(c.bigQueue.size() - c.bigFirst);
        for (std::size_t at = c.bigFirst; at < c.bigQueue.size(); ++at) {
            const std::uint32_t node = c.bigQueue[at];
            SupportCourt::StoredNode sn;
            sn.ci = node >> 8;
            node_words(c.bigParts, cell_partition(w, mats, c.bigParts, sn.ci), node, sn.wv);
            c.convert.push_back(sn);
        }
        std::fprintf(stderr, "[big-judge] вердикт: БЕЗ ОПОРЫ, %zu узлов — конверсия порциями по %u\n",
                     c.convert.size(), kBigConvertBudget);
        ++c.caseHead;
    }
}


}

void support_judge_entry(World& w) {
    SupportCourt& c = w.support();
    SubField<CellType>* mats = w.cached_sub_material();
    std::vector<std::uint32_t> cells, fell;
    collect_mobile_cells(w, cells);
    sweep_reset(c);
    Sweep s{w, mats, c, fell};
    for (const std::uint32_t ci : cells) {
        if (w.grid().masks()[ci].empty()) continue;
        const std::uint32_t e = cell_partition(w, mats, c.parts, ci);
        for (std::uint16_t j = 0; j < c.parts.count[e]; ++j) {
            const std::uint64_t* jw = &c.parts.words[(c.parts.first[e] + j) * 8];
            int wi = 0;
            while (jw[wi] == 0) ++wi;
            const std::uint32_t seed = place_of_index(ci, wi * 64 + std::countr_zero(jw[wi])).key;
            const std::int32_t zero[3] = {0, 0, 0};
            s.winding = false;
            judge_solo(s, run_at(s, (ci << 8) | j, seed, zero));
        }
    }
    const std::size_t cases = c.cases.size();
    // этаж ещё не живёт: дела большого суда досуживаются здесь же, первому тику их не оставляют
    while (c.caseHead < c.cases.size() || c.bigOpen || c.convertHead < c.convert.size())
        big_step(w, mats, fell);
    settle_fell(w, fell);
    c.touched.clear();
    std::fprintf(stderr, "[judge] суд входа: клеток у подвижного %zu, осыпалось клеток %zu, дел %zu\n",
                 cells.size(), fell.size(), cases);
}

void support_judge_step(World& w, std::vector<std::uint32_t>& dirtyOut) {
    SubField<CellType>* mats = w.cached_sub_material();
    if (!w.support().touched.empty()) judge_touched(w, mats, dirtyOut);
    big_step(w, mats, dirtyOut);
    if (!dirtyOut.empty()) settle_fell(w, dirtyOut);
}

}
