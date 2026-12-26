#pragma once

// Who is in the world, for the enemies' draws (docs/WRECK.md): the player's AC and every character near it, where each stands, and when one
// died or left. Read-only, over bridge/TargetObjects.h, which checks each object before a field of it is believed. A few characters a look
// are asked about in full, all of them are asked for their place and their life. Pure over the bridge's memory: enemy_mesh_selftest.

#include <algorithm>
#include <cstdint>
#include <vector>

#include "bridge/LifeObjects.h"
#include "bridge/Objects.h"
#include "bridge/TargetObjects.h"
#include "wreck/EnemyDraws.h"

namespace rv::wreck {

struct Person {
    draws::Char c;
    float away = 0;                    // metres from the player's AC
    uint64_t deadMs = 0;               // when it was first seen dead; 0: alive
    uint64_t goneMs = 0;               // when its object was no longer there (it died before); 0: there
    uint64_t chr = 0, data = 0, physics = 0;
    uint32_t pass = 0;                 // the count of characters it was last in
    int up = 0;                        // looks in a row at which one that was dead had AP again
};

class Roster {
public:
    static constexpr uint64_t kEachMs = 250;       // from one count of the characters to the next
    static constexpr uint64_t kKeepDeadMs = 20000;
    static constexpr int kSlice = 6, kMost = 48, kMostListed = 1024;

    // The player's AC first. Empty: not in play.
    const std::vector<Person>& Step(bridge::Memory& m, const bridge::AddressTable& t, uint64_t nowMs, float range) {
        const bridge::Player player = bridge::Player::Find(m, t);
        bridge::Target mine;
        if (!player.Valid() || (all_.empty() || all_[0].chr != player.Address() ? bridge::ReadTarget(m, t, player.Address(), &mine) != bridge::TargetNo::None : false)) {
            Reset();
            return all_;
        }
        if (all_.empty() || all_[0].chr != player.Address()) {
            Reset();
            all_.push_back(Of(mine));
            all_[0].c.mine = true;
        }
        Ask(m, t, nowMs, range);
        for (Person& p : all_) Look(m, nowMs, &p);
        for (Person& p : all_) p.away = draws::VLen(draws::VSub(p.c.at, all_[0].c.at));
        all_.erase(std::remove_if(all_.begin() + 1, all_.end(),
                                  [&](const Person& p) { return p.deadMs ? nowMs - p.deadMs > kKeepDeadMs : p.goneMs || p.away > range * 1.5f; }),
                   all_.end());
        return all_;
    }
    void Reset() {
        all_.clear();
        list_.clear();
        next_ = 0;
        countedMs_ = 0;
    }

private:
    static Person Of(const bridge::Target& g) {
        Person p;
        p.c = {g.handle, g.classRva, g.apMost, g.radius, g.height, {g.pos[0], g.pos[1], g.pos[2]}};
        p.chr = g.chr;
        p.data = g.data;
        p.physics = g.physics;
        return p;
    }
    static void Look(bridge::Memory& m, uint64_t nowMs, Person* p) {
        if (p->goneMs) return;
        uint64_t handle = 0;
        if (!bridge::detail::At(m, p->chr, bridge::layout::kChrHandle, &handle) || handle != p->c.handle) {
            p->goneMs = nowMs;
            return;
        }
        if (!p->deadMs && !p->c.mine) {
            const bridge::Life l = bridge::ReadLife(m, p->chr);
            if (l.Down()) {
                p->deadMs = nowMs;
                p->c.dead = true;
            }
        } else if (p->deadMs) {  // brought back (the test hangar's AC)
            p->up = bridge::ReadLife(m, p->chr).Down() ? 0 : p->up + 1;
            if (p->up >= 8) p->deadMs = 0, p->up = 0, p->c.dead = false;
        }
        float at[3];
        if (bridge::ReadPlace(m, p->physics, p->chr, at)) p->c.at = {at[0], at[1], at[2]};
    }
    void Ask(bridge::Memory& m, const bridge::AddressTable& t, uint64_t nowMs, float range) {
        if (next_ >= list_.size()) {
            if (countedMs_ && nowMs - countedMs_ < kEachMs) return;
            countedMs_ = nowMs ? nowMs : 1;
            next_ = 0;
            list_.resize(kMostListed);
            const int n = bridge::ListCharacters(m, t, list_.data(), kMostListed);
            list_.resize(static_cast<size_t>(std::max(n, 0)));
        }
        for (int i = 0; i < kSlice && next_ < list_.size();) {
            const uint64_t chr = list_[next_++];
            if (std::any_of(all_.begin(), all_.end(), [&](const Person& p) { return p.chr == chr && !p.goneMs; })) continue;
            ++i;
            bridge::Target g;
            if (all_.size() >= kMost || bridge::ReadTarget(m, t, chr, &g) != bridge::TargetNo::None || g.dead || !g.loaded) continue;
            Person p = Of(g);
            if (draws::VLen(draws::VSub(p.c.at, all_[0].c.at)) <= range * 1.25f) all_.push_back(p);
        }
    }

    std::vector<Person> all_;
    std::vector<uint64_t> list_;
    size_t next_ = 0;
    uint64_t countedMs_ = 0;
};

}  // namespace rv::wreck
