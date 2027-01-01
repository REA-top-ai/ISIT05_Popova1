#pragma once
#include "kf/sdk/Client.hpp"

using Command = kf::Command;

// 3. Память о предыдущем ходе: обнаружение повторных промахов.
struct Memory {
    int turn = -1;
    int enemyHp = 0;
    int misses = 0, stationary = 0;
    kf::Position previous{};
    Command last = Command::Move;
    bool sent = false;

    void observe(int t, const kf::FighterState& me, const kf::FighterState& enemy) {
        if (t == turn) return;
        stationary = sent && t == turn+1 && me.position.x == previous.x &&
            me.position.y == previous.y ? stationary+1 : 0;
        previous = me.position;
        if (sent && t == turn + 1) {
            if (last == Command::HitMain && enemy.hitPoints >= enemyHp)
                ++misses;
            else misses = 0;
        } else {
            misses = 0;
        }
        turn = t;
        enemyHp = enemy.hitPoints;
        sent = false;
    }
};

Command chooseCommand(const kf::MatchState& state, const kf::FighterState& me,
                      const kf::FighterState& enemy, const Memory& memory);
