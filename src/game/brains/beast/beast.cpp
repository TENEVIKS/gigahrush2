#include "game/brains/beast/beast.h"

#include <cmath>
#include <cstdint>

#include "core/math.h"
#include "core/rng.h"
#include "core/tick.h"
#include "core/wrap.h"
#include "world/types.h"

namespace giga::game {

namespace {

// 8 тиков при 125 Гц ≈ 16 решений в секунду: ходоку довольно, а цена — восьмая часть обхода
constexpr std::uint32_t kWanderPeriod = 8;

static_assert(kPerceivePeriod == static_cast<std::uint64_t>(kWanderPeriod),
              "perception and wander must share one stagger schedule");

constexpr float kWanderLegSeconds = 15.0f;

// Круг взгляда — восемь шагов по 45°, шаг держится четыре посещения: 8·4·kWanderPeriod = 256 тиков ≈ 2 с
constexpr std::uint32_t kGazeSteps = 8;
constexpr std::uint32_t kGazeDwell = 4;
constexpr std::uint8_t kLookAround = static_cast<std::uint8_t>(kGazeSteps * kGazeDwell);
constexpr std::uint32_t kLookAroundTicks = kLookAround * kWanderPeriod;

// Четверть тора 256 м: точка взгляда ближе половины тора, ближайший образ однозначен
constexpr float kGazeReachM = 64.0f;

// Нога без области путей меряется часами: круг взгляда стоя и три таких срока хода — 1024 тика ≈ 8 с
constexpr std::uint32_t kBlindLegTicks = 4u * kLookAroundTicks;

// Номера замыслов хода: ядро сверяет их только на «тот же — другой» и помнит, какой где упёрся
constexpr std::uint8_t kGoWalk = 1;
constexpr std::uint8_t kGoChase = 2;

struct Target {
    bool seen = false;
    vec3 bearing{0.0f, 0.0f, 0.0f};
};

Target target_of(const BrainSensed& sen) {
    if (sen.foe) return Target{true, sen.foeBearing};
    if (sen.debt > 0 && sen.hitAge <= static_cast<std::uint32_t>(kWanderLegSeconds * kSimHz))
        return Target{true, sen.debtorBearing};
    return Target{};
}

std::uint32_t cell_word(const vec3& p) {
    return 1u + static_cast<std::uint32_t>(
                    macro_index(wrap_macro(static_cast<int>(std::floor(p.x / kCellSize))),
                                wrap_macro(static_cast<int>(std::floor(p.y / kCellSize))),
                                wrap_macro(static_cast<int>(std::floor(p.z / kCellSize)))));
}

vec3 word_cell_centre(std::uint32_t w) {
    const std::uint32_t i = w - 1u;
    const std::uint32_t d = static_cast<std::uint32_t>(kMacroDim);
    return vec3{(static_cast<float>(i % d) + 0.5f) * kCellSize,
                (static_cast<float>((i / d) % d) + 0.5f) * kCellSize,
                (static_cast<float>(i / (d * d)) + 0.5f) * kCellSize};
}

void sense(BrainCtx& c, BrainSelf& s) {
    const BrainSensed& sen = s.sensed;
    if (sen.age != 0u) return;
    const Target t = target_of(sen);
    s.words.w[kBeastWordFight] = t.seen ? 1u : 0u;
    const vec3 pos = s.body.pos;
    const float speed = s.body.speed;
    if (t.seen) {
        brain_aim(c, s, s.body.eye + t.bearing);
        s.words.w[kBeastWordFoeCell] = cell_word(pos + t.bearing);
        s.words.w[kBeastWordFoeTick] = s.tick;
        const vec3 at = s.body.eye + t.bearing;
        word_f32_set(s.words, kBeastWordFoeX, at.x);
        word_f32_set(s.words, kBeastWordFoeY, at.y);
        word_f32_set(s.words, kBeastWordFoeZ, at.z);
        if (s.body.rooted) return;
        brain_go(c, s, kGoChase, go_toward(t.bearing, t.bearing, speed));
        return;
    }
    if (sen.hitAge <= static_cast<std::uint32_t>(kPerceivePeriod) && !sen.blind)
        brain_aim(c, s, sen.hitFrom);
}

// Шаг круга вокруг «вверх» тела; опорная ось — мировая, что не лежит вдоль «вверх». Без тяжести круга нет
vec3 ring_dir(const vec3& gravity, std::uint32_t step) {
    const float gm = length(gravity);
    if (!(gm > 1e-3f)) return vec3{0.0f, 0.0f, 0.0f};
    const vec3 up = gravity * (-1.0f / gm);
    const vec3 ref = std::fabs(up.x) < 0.5f ? vec3{1.0f, 0.0f, 0.0f} : vec3{0.0f, 1.0f, 0.0f};
    const vec3 a = normalize(cross(up, ref));
    const vec3 b = cross(up, a);
    const float t = static_cast<float>(step % kGazeSteps) * (6.2831853f / static_cast<float>(kGazeSteps));
    return a * std::cos(t) + b * std::sin(t);
}

void look_around(BrainCtx& c, BrainSelf& s, std::uint32_t step) {
    if (s.sensed.blind) return;
    // Взгляд этого тика уже заявлен — цель, сторона удара, прицел выстрела: круг его затёр бы
    if (vec3 held{0.0f, 0.0f, 0.0f}; brain_aimed(c, s, 0u, held)) return;
    const vec3 dir = ring_dir(s.body.gravity, step);
    if (dot(dir, dir) > 0.0f) brain_aim(c, s, s.body.eye + dir * kGazeReachM, AimKind::Look);
}

void walk(BrainCtx& c, BrainSelf& s, WordLeg& wt) {
    const vec3 pos = s.body.pos;
    const float speed = s.body.speed;

    const auto stop = [&] { brain_go(c, s, kGoWalk, go_hold()); };

    if (vec3 aimed{0.0f, 0.0f, 0.0f};
        s.words.w[kBeastWordFight] != 0u &&
        brain_aimed(c, s, static_cast<std::uint32_t>(kPerceivePeriod), aimed)) {
        const vec3 toFoe = wrap_delta3(pos, aimed, kWorldExtent);
        if (brain_go(c, s, kGoChase, go_toward(toFoe, toFoe, speed))) return;
    }

    if (const std::uint32_t mem = s.words.w[kBeastWordFoeCell];
        mem != 0u && s.tick - s.words.w[kBeastWordFoeTick] <=
                         static_cast<std::uint32_t>(kWanderLegSeconds * kSimHz)) {
        const vec3 toMem = wrap_delta3(pos, word_cell_centre(mem), kWorldExtent);
        if (cell_word(pos) != mem &&
            brain_go(c, s, kGoChase, go_toward(toMem, toMem, speed)))
            return;
        s.words.w[kBeastWordFoeCell] = 0u;
    }

    const RoomId myZone = s.body.zone;
    if (myZone == kNoRoom) {
        const std::uint32_t clock = s.tick + hash_u32(s.lot);
        const std::uint32_t phase = clock % kBlindLegTicks;
        if (phase < kLookAroundTicks) {
            stop();
            look_around(c, s, phase / (kGazeDwell * kWanderPeriod));
            return;
        }
        const vec3 dir = ring_dir(s.body.gravity, hash_u32(s.lot ^ (clock / kBlindLegTicks)));
        if (!brain_go(c, s, kGoWalk, go_along(dir, speed))) stop();
        return;
    }

    const bool arrived = (wt.zone != kNoRoom && myZone == wt.zone);
    if (wt.zone == kNoRoom || arrived) {
        wt.zone = kNoRoom;
        if (wt.cooldown == 0) wt.cooldown = kLookAround;
        --wt.cooldown;
        stop();
        look_around(c, s, wt.cooldown / kGazeDwell);
        if (wt.cooldown == 0)
            wt.zone = brain_zone_stroll(c, s, hash_u32(s.lot ^ s.tick), kWanderLegSeconds * speed);
        return;
    }

    const SteerFail fail = brain_zone_reach(c, s, wt.zone);
    if (fail == SteerFail::Edge || fail == SteerFail::NoRoute || fail == SteerFail::StepUp ||
        going_stalled(brain_going(c, s), wt.zone)) {
        wt.zone = kNoRoom;
        stop();
        return;
    }
    if (fail == SteerFail::NoBearing) {
        stop();
        return;
    }
    brain_go(c, s, kGoWalk, go_zone(wt.zone, speed));
}

// Навес: под каким углом снаряд со скоростью mps долетит до точки to при тяжести g; ложь — не добросить
bool lob(const vec3& to, float mps, const vec3& g, vec3& aim) {
    aim = to;
    const float gm = length(g);
    if (!(gm > 1e-3f) || !(mps > 0.0f)) return true;
    const vec3 up = g * (-1.0f / gm);
    const float y = dot(to, up);
    const vec3 flat = to - up * y;
    const float x = length(flat);
    if (!(x > 1e-3f)) return true;
    const float v2 = mps * mps;
    const float disc = v2 * v2 - gm * (gm * x * x + 2.0f * y * v2);
    if (disc < 0.0f) return false;
    const vec3 dir = flat * (1.0f / x) + up * ((v2 - std::sqrt(disc)) / (gm * x));
    aim = dir * (length(to) / length(dir));
    return true;
}

// Удар и снаряд идут по центру взгляда: ждать, пока он не ляжет в цель шириной с тело
bool gaze_on(BrainCtx& c, BrainSelf& s, const vec3& to) {
    const float d2 = dot(to, to);
    const float half = s.body.half.x;
    return brain_looking(c, s, to, std::sqrt(d2 / (d2 + half * half)));
}

// Дальность меряет мозг: замах мимо стоит того же темпа, что попавший. Вблизи — касание, иначе выстрел
void strike(BrainCtx& c, BrainSelf& s) {
    if (s.words.w[kBeastWordFight] == 0u) return;
    if (s.tick - s.words.w[kBeastWordFoeTick] >= static_cast<std::uint32_t>(kPerceivePeriod)) return;
    const vec3 at{word_f32(s.words, kBeastWordFoeX), word_f32(s.words, kBeastWordFoeY),
                  word_f32(s.words, kBeastWordFoeZ)};
    const vec3 to = wrap_delta3(s.body.eye, at, kWorldExtent);
    const float d2 = dot(to, to);
    std::uint8_t shot = 0;
    for (int i = 0; i < kBrainSockets; ++i) {
        const BrainHand h = brain_hand(c, s, i);
        if (!(h.reach > 0.0f) || d2 > h.reach * h.reach) continue;
        // касание — только по свежей точке: по устаревшей оно бьёт мимо идущего и зря платит темп
        if (h.verb == HandVerb::Swing) {
            if (s.sensed.age == 0u && gaze_on(c, s, to))
                brain_hands(c, s, static_cast<std::uint8_t>(1u << i));
            return;
        }
        // выстрел идёт по взгляду: выше цели целит мозг, каждый тик, пока держит спуск
        if (vec3 aim{0.0f, 0.0f, 0.0f};
            h.verb == HandVerb::Shoot && shot == 0 && d2 >= h.nearest * h.nearest &&
            lob(to, h.shotMps, s.body.gravity, aim)) {
            brain_aim(c, s, s.body.eye + aim);
            if (gaze_on(c, s, aim)) shot = static_cast<std::uint8_t>(1u << i);
        }
    }
    if (shot != 0) brain_hands(c, s, shot);
}

}

void beast_think(BrainCtx& c, BrainSelf& s) {
    sense(c, s);
    strike(c, s);
    if (brain_going(c, s).live) return;
    if (hash_u32(s.lot) % kWanderPeriod != s.tick % kWanderPeriod) return;
    if (s.body.rooted || !s.body.map) {
        look_around(c, s, s.tick / (kGazeDwell * kWanderPeriod));
        return;
    }
    WordLeg wt = leg_of(s.words.w[kBeastWordWanderLeg], s.body.zones);
    walk(c, s, wt);
    s.words.w[kBeastWordWanderLeg] = leg_word(wt);
}

}
