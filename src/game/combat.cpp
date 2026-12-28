#include "game/combat.h"
#include "game/body_kind.h"
#include "game/hit_layer.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/math.h"
#include "core/rng.h"
#include "core/wrap.h"
#include "ecs/components.h"
#include "game/body_const.h"
#include "game/body_pose.h"
#include "game/brain.h"
#include "game/container.h"
#include "game/inventory.h"
#include "game/item_charge.h"
#include "game/look.h"
#include "game/prop_system.h"
#include "game/prop_table.h"
#include "sim/rigid.h"

#include "game/mob_table.h"
#include "game/ranged_table.h"
#include "game/rpg.h"
#include "game/effect.h"
#include "game/weapon_table.h"
#include "world/macro_grid.h"
#include "world/destruct.h"
#include "world/los.h"
#include "world/world.h"
#include "world/types.h"

namespace giga::game {

namespace {

float seg_kg(const Registry& reg, Entity e, FormId form, std::uint8_t seg) {
    const Mass* m = reg.try_get<const Mass>(e);
    return (m != nullptr ? m->kg - m->load : Mass{}.kg) *
           kFormSegs[form_def(form).first + seg].massFrac;
}

float item_kg(ItemId it) {
    return static_cast<float>(item_def(it).massG) * 0.001f;
}

float proj_kg(std::uint16_t prop) {
    const PropId id = static_cast<PropId>(prop);
    return prop_valid(id) ? static_cast<float>(prop_def(id).massG) * 0.001f : 0.0f;
}

struct Touch {
    Entity owner = entt::null;
    DamageResult dmg{};
};

Touch strike_touch(Registry& reg, NpcPool& pool, const HitSinks& s, const MacroGrid& grid,
                   std::uint64_t tick, Entity self, const vec3& eye,
                   const vec3& dir, float reach, float kg, const vec3& vel, ActionId action,
                   std::uint8_t cond) {
    Touch out;
    const float birth = shot_birth(reg, grid, s.layer, self, eye, dir);
    if (!(birth < reach)) return out;
    const vec3 from = eye + dir * birth;
    const vec3 to = eye + dir * reach;
    SubRayHit wall;
    Entity pin = entt::null;
    if (!solid_march(reg, grid, s.layer, from, to, wall, pin, RaySees::Strike)) return out;
    const std::uint32_t seed =
        static_cast<std::uint32_t>(tick) ^ static_cast<std::uint32_t>(entt::to_integral(self));
    if (wall.struck) {
        const vec3 touch = from + (to - from) * wall.t;
        const StrikeHit hit = strike_owner(reg, grid, wall, touch);
        const vec3 at = wrap_pos(touch, kWorldExtent);
        if (living(reg, hit.owner)) {
            const Contact c = contact(reg, kg, vel, hit.owner);
            const float scaled = static_cast<float>(hp_of_energy(c.energy)) *
                                 body_quantity(reg, self, Quantity::Melee, tick) + 0.5f;
            const std::int16_t raw =
                wear_damage_scale(static_cast<std::int16_t>(std::min(scaled, 32767.0f)), cond);
            out.dmg = act_land(reg, pool, action, hit.owner, raw, self,
                               LandCtx{s.particles, s.gravity, tick, s.bus, at, s.noise, hit.part});
            impulse_at(reg, hit.owner, c.push, at, hit.part);
            out.owner = hit.owner;
            return out;
        }
        const Contact c = contact(reg, kg, vel, hit.body);
        land_thing(reg, s, hit.body, hit.owner,
                   MatterHit{at, hit_normal(wall), vel, kCellAir, c.energy}, c.push, self, seed);
        return out;
    }
    if (wall.pinned) {
        const Contact c = contact(reg, kg, vel, pin);
        land_thing(reg, s, pin, pin,
                   MatterHit{atom_centre(wall), hit_normal(wall), vel, kCellAir, c.energy},
                   c.push, self, seed);
        return out;
    }
    const CellType mat =
        sub_material_at(*s.world, wall.cx, wall.cy, wall.cz, wall.sx, wall.sy, wall.sz);
    land_matter(s,
                MatterHit{atom_centre(wall), hit_normal(wall), vel, mat,
                          contact(reg, kg, vel, entt::null).energy},
                static_cast<std::uint32_t>(tick), self);
    return out;
}

}

void hand_switch_step(Registry& reg, const NpcPool& pool, std::uint64_t tick) {
    auto view = reg.view<const HandTrigger, Equipped, const NpcRef>();
    for (auto e : view) {
        const HandTrigger& ht = view.get<const HandTrigger>(e);
        if (ht.tick != static_cast<std::uint32_t>(tick)) continue;
        const std::uint8_t edge = static_cast<std::uint8_t>(ht.sockets & ~ht.held);
        if (edge == 0) continue;
        const NpcRef& nr = view.get<const NpcRef>(e);
        if (!pool.valid(nr.id)) continue;
        Equipped& eq = view.get<Equipped>(e);
        for (int h = 0; h < 2; ++h) {
            if ((edge & (1u << h)) == 0) continue;
            if (hand_verb(equipped_hand(pool.inventory(nr.id), eq, h == 1)) !=
                HandVerb::Switch)
                continue;
            eq.off ^= hand_bit(h == 1);
        }
    }
}

void equip_forget_step(Registry& reg, const NpcPool& pool) {
    auto view = reg.view<Equipped, const NpcRef>();
    for (auto e : view) {
        const NpcId id = view.get<const NpcRef>(e).id;
        if (!pool.valid(id)) continue;
        equip_forget_stale(pool.inventory(id), view.get<Equipped>(e));
    }
}

namespace {

// чем стреляет гнездо тела: ствол в руке либо действие строки вида
struct Muzzle {
    ActionId action = static_cast<ActionId>(kActionCount);
    ActSlot slot = ActSlot::Body;
    const RangedDef* gun = nullptr;
    ItemSlot* cell = nullptr;
};

struct Shot {
    Entity shooter;
    vec3 eye;
    vec3 dir;
    float kg;
    float speedMps;
    ActionId action;
    std::uint8_t projType;
    LightId light;
    std::uint8_t part;
};

// дробины расходятся вокруг взгляда; у действия строки вида дробина одна и разброса нет
bool shot_fan(const Registry& reg, Entity shooter, const Muzzle& m, const MobDef& row, int socket,
              std::uint64_t tick, std::vector<Shot>& out) {
    const Frame sight = body_sight(reg, shooter);
    const vec3 fwd = frame_fwd(sight);
    const vec3 up = (fwd.z > 0.9f || fwd.z < -0.9f) ? vec3{1, 0, 0} : vec3{0, 0, 1};
    vec3 rt{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z,
            fwd.x * up.y - fwd.y * up.x};
    const float rl = std::sqrt(rt.x * rt.x + rt.y * rt.y + rt.z * rt.z);
    if (rl < 1e-4f) return false;
    rt = vec3{rt.x / rl, rt.y / rl, rt.z / rl};
    const vec3 ud{rt.y * fwd.z - rt.z * fwd.y, rt.z * fwd.x - rt.x * fwd.z,
                  rt.x * fwd.y - rt.y * fwd.x};
    const bool gun = m.gun != nullptr;
    const float spread = gun ? static_cast<float>(m.gun->spreadE4) * 1e-4f *
                                   body_quantity(reg, shooter, Quantity::Spread, tick)
                             : 0.0f;
    const std::uint8_t pellets = gun ? m.gun->pellets : std::uint8_t{1};
    const float kg = proj_kg(gun ? m.gun->projProp : row.projProp);
    const float mps = proj_speed_mps(gun ? m.gun->projSpeedDmps : row.projSpeedDmps);
    const std::uint8_t type = gun ? static_cast<std::uint8_t>(ProjType::Bullet) : row.projType;
    const LightId light =
        gun ? static_cast<LightId>(item_flight_light(item_charge_fill(m.cell->item))) : kNoLight;
    const BodyPlan* plan = reg.try_get<const BodyPlan>(shooter);
    const std::uint8_t seg = plan != nullptr ? form_organ_seg(plan->form, FormOrgan::Strike,
                                                              static_cast<std::uint8_t>(socket))
                                             : kNoSeg;
    const std::uint8_t part = seg != kNoSeg ? seg : std::uint8_t{0};
    std::uint32_t seed = static_cast<std::uint32_t>(tick) * 0x9e3779b9u ^
                         static_cast<std::uint32_t>(entt::to_integral(shooter)) ^
                         // гнёзда — разные роллы
                         (socket != 0 ? 0xB16B00B5u : 0u);
    for (std::uint8_t i = 0; i < pellets; ++i) {
        seed += 0x9e3779b9u;
        const std::uint32_t h = hash_u32(seed);
        const float a = static_cast<float>(h & 0xFFFFu) / 65535.0f * 6.2831853f;
        const float r = static_cast<float>((h >> 16) & 0xFFFFu) / 65535.0f;
        const float mag = std::sqrt(r) * spread * 0.5f;
        const float ox = std::cos(a) * mag, oy = std::sin(a) * mag;
        const vec3 dir{fwd.x + rt.x * ox + ud.x * oy, fwd.y + rt.y * ox + ud.y * oy,
                       fwd.z + rt.z * ox + ud.z * oy};
        out.push_back(Shot{shooter, sight.pos, dir, kg, mps, m.action, type, light, part});
    }
    return true;
}

}

void ranged_step(Registry& reg, NpcPool& pool, const MacroGrid& grid, LayerId layer,
                 std::uint64_t tick, NoiseField* noise) {
    static thread_local std::vector<Shot> shots;
    shots.clear();
    (void)reg.storage<PlayerRanged>();
    (void)reg.storage<Acting>();

    auto view = reg.view<const Transform, const BodyKind>(entt::exclude<Dead, Corpse>);
    for (auto shooter : view) {
        const Transform& tr = view.get<const Transform>(shooter);
        if (tr.layer != layer) continue;
        const MobDef& row = *kind_row(reg, shooter);
        const NpcRef* nr = reg.try_get<const NpcRef>(shooter);
        if (nr != nullptr && !pool.valid(nr->id)) continue;
        Inventory* inv = nr != nullptr ? &pool.inventory(nr->id) : nullptr;
        const Equipped* eqp = inv != nullptr ? reg.try_get<const Equipped>(shooter) : nullptr;

        Muzzle muzzle[kMobActsMax];
        bool armed = false;
        ItemId guns[2] = {kInvalidItem, kInvalidItem};
        for (int i = 0; i < static_cast<int>(kMobActsMax); ++i) {
            Muzzle& m = muzzle[i];
            const int at = eqp != nullptr && i < 2 ? equipped_index(*inv, *eqp, hand_slot(i == 1)) : -1;
            const ItemId held = at >= 0 ? inv->slots[at].item : kInvalidItem;
            if (const RangedDef* def = ranged_for_item(held); def != nullptr && !ranged_is_thrown(held)) {
                m = Muzzle{def->action, hand_act(i == 1), def, &inv->slots[at]};
                guns[i] = held;
            } else if (const ActionId a = row.acts[i];
                       a != kNoMobAct && kActionDelivery[a] == ActDelivery::Projectile) {
                m = Muzzle{a, ActSlot::Body, nullptr, nullptr};
            }
            armed = armed || m.action < kActionCount;
        }
        PlayerRanged* worn = eqp != nullptr ? reg.try_get<PlayerRanged>(shooter) : nullptr;
        const bool wore = worn != nullptr && (worn->hand[0].weapon != kInvalidItem ||
                                              worn->hand[1].weapon != kInvalidItem);
        if (!armed && !wore) continue;

        Acting& act = reg.get_or_emplace<Acting>(shooter);
        if (eqp != nullptr) {
            PlayerRanged& pr = worn != nullptr ? *worn : reg.emplace<PlayerRanged>(shooter);
            for (int i = 0; i < 2; ++i)
                if (pr.hand[i].weapon != guns[i]) {
                    pr.hand[i].weapon = guns[i];
                    break_action(act, hand_act(i == 1), kBreakHand, tick);
                }
        }

        for (int i = 0; i < static_cast<int>(kMobActsMax); ++i) {
            const Muzzle& m = muzzle[i];
            if (m.action >= kActionCount) continue;
            const bool pressed = hand_triggered(reg, shooter, tick, i);
            // молчание о начатом замахе — срыв: мозг держит спуск каждый тик, пока целится
            if (acting_what(act, m.slot, tick) == m.action && !acting_applied(act, m.slot)) {
                if (!pressed)
                    (void)break_action(act, m.slot, kBreakTarget, tick);
                else if (acting_take_apply(act, m.slot, tick))
                    (void)shot_fan(reg, shooter, m, row, i, tick, shots);
                continue;
            }
            if (acting_busy(act, m.slot, tick)) continue;
            if (m.cell != nullptr && charge_of(*m.cell) == 0) {
                const HandTrigger* ht = reg.try_get<const HandTrigger>(shooter);
                const std::uint8_t bit = static_cast<std::uint8_t>(1u << i);
                if (ht != nullptr && ht->tick == static_cast<std::uint32_t>(tick) &&
                    (ht->sockets & bit) != 0u && (ht->held & bit) == 0u)
                    noise_publish(*noise, layer, tr.pos, sound_noise(SoundRow::DryFire),
                                  noise_actor_token(static_cast<std::uint32_t>(
                                      entt::to_integral(shooter))));
                continue;
            }
            if (!pressed) continue;
            const std::uint32_t pace =
                (m.gun != nullptr ? static_cast<std::uint32_t>(m.gun->cooldownMs) : row.attackCdMs) *
                body_e3(reg, shooter, Quantity::Cooldown, tick) / 1000u;
            const ActCarrier carrier{
                .windupMs = m.gun != nullptr ? 0u : row.windupMs,
                .lenMs = m.gun != nullptr ? std::clamp(pace, 1u, 65535u) : pace,
                .what = m.gun != nullptr ? Deed{item_ref(m.cell->item)} : Deed{},
                .slot = m.slot};
            if (!act_start(act, m.action, carrier, tick, ActPurse{.carrier = m.cell, .bag = inv}))
                continue;
            if (acting_take_apply(act, m.slot, tick))
                (void)shot_fan(reg, shooter, m, row, i, tick, shots);
        }
    }
    // Фаза 2 — вид закрыт, рождать можно.
    for (const Shot& sh : shots)
        spawn_projectile(reg, grid, layer, sh.eye, sh.dir, sh.kg, sh.speedMps, sh.shooter,
                         sh.part, sh.action, sh.projType, sh.light);
}

static void throw_one(Registry& reg, NpcPool& pool, LayerId layer, Entity thrower,
                      std::uint64_t tick, const GravityFrame& gf) {
    const NpcRef* nr = reg.try_get<const NpcRef>(thrower);
    if (!nr || !pool.valid(nr->id)) return;
    Inventory& inv = pool.inventory(nr->id);
    const Equipped* eqp = reg.try_get<Equipped>(thrower);
    const auto hand_throws = [&](bool right) {
        return eqp != nullptr && hand_verb(equipped_hand(inv, *eqp, right)) == HandVerb::Throw;
    };
    const bool wantL = hand_triggered(reg, thrower, tick, 0) && hand_throws(false);
    const bool wantR = hand_triggered(reg, thrower, tick, 1) && hand_throws(true);
    if (!wantL && !wantR) return;
    const vec3 fwd = frame_fwd(body_sight(reg, thrower));

    Acting& act = reg.get_or_emplace<Acting>(thrower);

    auto equipped_thrown = [&](bool right) -> ItemId {
        if (!eqp) return kInvalidItem;
        const ItemId hi = equipped_hand(inv, *eqp, right);
        return (ranged_for_item(hi) && ranged_is_thrown(hi)) ? hi : kInvalidItem;
    };
    for (int hIdx = 0; hIdx < 2; ++hIdx) {
        const bool isR = hIdx == 1;
        if (!(isR ? wantR : wantL)) continue;
        const ActSlot hs = hand_act(isR);
        if (acting_busy(act, hs, tick)) continue;
        const ItemId item = equipped_thrown(isR);
        const RangedDef* def = ranged_for_item(item);
        if (!def || !ranged_is_thrown_prop(*def)) continue;
        Frame grip;
        if (!body_slot_frame(reg, thrower, gf, hand_slot(isR), grip)) continue;

        ItemSlot* from = nullptr;
        for (ItemSlot& sl : inv.slots)
            if (sl.item == item && sl.count > 0) {
                from = &sl;
                break;
            }
        if (!act_start(act, def->action,
                       ActCarrier{.lenMs = def->cooldownMs, .what = Deed{item_ref(item)}, .slot = hs},
                       tick, ActPurse{.carrier = from, .bag = &inv}))
            continue;

        const Velocity* carrierVel = reg.try_get<const Velocity>(thrower);
        const Entity g = spawn_grenade(
            reg, layer, grip, static_cast<PropId>(def->projProp),
            carrierVel != nullptr ? carrierVel->v : vec3{}, thrower,
            static_cast<std::uint16_t>(def->fuseDs) * 100u, tick,
            static_cast<std::uint8_t>(kActionChannel[def->action]));
        if (g == entt::null) continue;
        // Граната встаёт на якорь руки: отпускает её та же дверь, что ношу, — без якоря нет ни скорости, ни отдачи
        anchor_attach(reg, g, thrower, body_hand_node(reg, thrower, hIdx), Frame{}, 0.0f, 0.0f);
        drop_carried(reg, thrower, fwd, proj_speed_mps(def->projSpeedDmps), hIdx);
    }
}

void throw_step(Registry& reg, NpcPool& pool, LayerId layer, std::uint64_t tick,
                const GravityField* gravity) {
    const GravityFrame gf = steer_frame_of(gravity);
    (void)reg.storage<Acting>();
    static thread_local std::vector<Entity> throwers;
    throwers.clear();
    for (auto [e, ht, tr] : reg.view<const HandTrigger, const Transform>().each())
        if (ht.tick == static_cast<std::uint32_t>(tick) && tr.layer == layer &&
            !reg.any_of<Dead, Corpse>(e))
            throwers.push_back(e);
    for (const Entity e : throwers) throw_one(reg, pool, layer, e, tick, gf);
}

Blow body_blow(const MobDef& row, int socket, const Inventory* inv, const Equipped* eq) {
    const int cell = inv != nullptr && eq != nullptr && socket < 2
                         ? equipped_intact_index(*inv, *eq, hand_slot(socket == 1))
                         : -1;
    if (cell >= 0)
        if (const MeleeDef* m = melee_for_item(inv->slots[cell].item))
            return Blow{m->action, proj_speed_mps(m->speedDmps),
                        static_cast<float>(row.reachMm + m->lengthMm) * 0.001f, m->cooldownMs,
                        cell};
    // гнездо без своего действия бьёт тем же касанием вида: у человека обе руки — один замах
    const ActionId own = row.acts[socket] != kNoMobAct ? row.acts[socket]
                                                       : mob_act(row, ActDelivery::Contact);
    if (own == kNoMobAct || kActionDelivery[own] != ActDelivery::Contact || row.strikeDmps == 0)
        return Blow{};
    return Blow{own, proj_speed_mps(row.strikeDmps), static_cast<float>(row.reachMm) * 0.001f,
                row.attackCdMs, -1};
}

static ActSlot strike_slot(ActionId act, int hand) {
    return kActionInHand[act] ? hand_act(hand == 1) : ActSlot::Body;
}

void swing_step(Registry& reg, NpcPool& pool, EventBus* bus, LayerId layer, std::uint64_t tick,
                const MacroGrid* grid, CarveProposalQueue* carves, ParticleBurstQueue* particles,
                const GravityField* gravity, World* world, SwingLog* log, NoiseField* noise,
                std::vector<std::uint32_t>* dirtyCells) {
    (void)reg.storage<Acting>();
    (void)reg.storage<Dead>();
    const HitSinks sinks{bus, world, dirtyCells, carves, particles, noise, gravity, layer};
    auto view = reg.view<const HandTrigger, const Transform>();
    for (auto self : view) {
        if (view.get<const HandTrigger>(self).tick != static_cast<std::uint32_t>(tick))
            continue;
        const MobDef* const row = kind_row(reg, self);
        const BodyPlan* const plan = reg.try_get<const BodyPlan>(self);
        if (view.get<const Transform>(self).layer != layer || row == nullptr || plan == nullptr ||
            reg.any_of<Dead, Corpse>(self))
            continue;

        NpcId selfId = kInvalidNpc;
        if (const NpcRef* n = reg.try_get<const NpcRef>(self); n && pool.valid(n->id))
            selfId = n->id;
        Inventory* inv = selfId != kInvalidNpc ? &pool.inventory(selfId) : nullptr;
        const Equipped* selfEq = reg.try_get<Equipped>(self);
        Acting& act = reg.get_or_emplace<Acting>(self);

        Blow blows[2];
        std::uint8_t seg[2] = {kNoSeg, kNoSeg};
        std::uint8_t hands = 0;
        for (int h = 0; h < 2; ++h) {
            if (!hand_triggered(reg, self, tick, h)) continue;
            const ItemId hi = (inv && selfEq) ? equipped_hand(*inv, *selfEq, h == 1)
                                              : kInvalidItem;
            if (hand_verb(hi) != HandVerb::Swing) continue;
            blows[h] = body_blow(*row, h, inv, selfEq);
            seg[h] = form_organ_seg(plan->form, FormOrgan::Strike, static_cast<std::uint8_t>(h));
            if (blows[h].act == kNoMobAct || seg[h] == kNoSeg) continue;
            if (acting_busy(act, strike_slot(blows[h].act, h), tick)) continue;
            if (anchor_loaded(reg, self, seg[h])) continue;
            hands = static_cast<std::uint8_t>(hands | (1u << h));
        }
        if (hands == 0) continue;

        if (act_is_flow(act_slot(act, ActSlot::Body)))
            (void)break_action(act, ActSlot::Body, kBreakLeave, tick);
        if (acting_busy(act, ActSlot::Body, tick)) continue;

        const Frame sight = body_sight(reg, self);
        const vec3 eye = sight.pos;
        const vec3 fwd = frame_fwd(sight);
        for (int h = 0; h < 2; ++h) {
            if ((hands & (1u << h)) == 0) continue;
            const bool right = h == 1;
            const Blow& b = blows[h];
            ItemSlot* const tool = b.cell >= 0 ? &inv->slots[b.cell] : nullptr;
            const ItemId heldWeapon = tool != nullptr ? tool->item : kInvalidItem;
            const std::uint8_t weaponCond =
                tool != nullptr ? wear255(tool->item, tool->charge) : std::uint8_t{255};
            const std::uint64_t allE3 = body_e3(reg, self, Quantity::Cooldown, tick);
            const std::uint64_t heavyE3 = heavy_cooldown_e3(
                body_e3(reg, self, Quantity::Heavycooldown, tick),
                static_cast<std::uint16_t>(b.paceMs));
            const std::uint32_t pace = static_cast<std::uint32_t>(
                std::clamp<std::uint64_t>(b.paceMs * allE3 * heavyE3 / 1000000u, 1u, 65535u));
            const ItemId held =
                (inv && selfEq) ? equipped_hand(*inv, *selfEq, right) : kInvalidItem;
            const float struck = seg_kg(reg, self, plan->form, seg[h]) +
                                 (held != kInvalidItem ? item_kg(held) : 0.0f);
            if (!act_start(act, b.act,
                           ActCarrier{.lenMs = pace, .what = Deed{item_ref(heldWeapon)},
                                      .slot = strike_slot(b.act, h)},
                           tick, ActPurse{.carrier = tool, .bag = inv}))
                continue;
            const Velocity* selfVel = reg.try_get<const Velocity>(self);
            const Touch t = strike_touch(
                reg, pool, sinks, *grid, tick, self, eye, fwd, b.reach, struck,
                fwd * b.speedMps + (selfVel != nullptr ? selfVel->v : vec3{}), b.act, weaponCond);
            if (log->count < std::size(log->rec))
                log->rec[log->count++] = SwingRecord{self, t.owner, heldWeapon, t.dmg.applied,
                                                     right, t.dmg.lethal};
            else
                ++log->dropped;
        }
    }
}

}
