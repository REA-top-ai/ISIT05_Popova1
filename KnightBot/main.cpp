#include <iostream>
#include <string>
#include <chrono>
#include <thread>
#include <exception>
#include <cstdlib>
#include "strategy.h"
// 6. Подключение к серверу и основной цикл.
int runBot() {
    kf::Config config("https://knights-fight.ru/api");
    kf::Client client{config};
    std::string name, secret;
    std::cout << "Bot name: ";
    if (!(std::cin >> name)) return 1;
    if (const char* password = std::getenv("KNIGHTBOT_PASSWORD")) secret = password;
    else {
        std::cout << "Bot password: ";
        if (!(std::cin >> secret)) return 1;
    }
    auto login = client.login(name, secret);
    secret.clear();
    if (!login) {
        std::cerr << login.error().message;
        return 1;
    }
    std::cout << "KnightBot 5.1 Modular" << std::endl;
    std::cout << "UDP host: " << login->udpHost << std::endl;
    auto joined = client.joinLobby();

    if (!joined) {
        std::cerr << joined.error().message << std::endl;
        return 1;
    }
    if (joined->matchId.empty()) {
        std::cout << "No match yet. Run again to join." << std::endl;
        return 1;
    }

    std::cout << "Match started!" << std::endl;

    int lastTurn = -1;
    int seq = 1;
    int lastObservedTurn = -1;
    int errors = 0;
    int sent = 0;
    Memory memory;
    auto progress = std::chrono::steady_clock::now();

    while (std::chrono::steady_clock::now() - progress < std::chrono::seconds(90)) {
        auto state = client.matchState(joined->matchId);

        if (!state) {
            std::cerr << state.error().message << '\n';
            if (++errors >= 5) return 1;
            std::this_thread::sleep_for(std::chrono::milliseconds(200*errors));
            continue;
        }

        errors = 0;
        const auto& me = state->fighter1.name == name
            ? state->fighter1
            : state->fighter2;

        if (state->fighter1.name != name && state->fighter2.name != name) {
            std::cerr << "Bot not found in match\n";
            return 1;
        }

        if (state->winner != "None" && !state->winner.empty()) {
            std::string winner = state->winner;
            if (winner == "Fighter1") winner = state->fighter1.name;
            else if (winner == "Fighter2") winner = state->fighter2.name;
            std::cout << "Match finished! Winner: " << winner << std::endl;
            std::cout << "Commands sent: " << sent << '\n';
            return 0;
        }

        if (state->turnNumber != lastObservedTurn) {
            if (lastObservedTurn >= 0 && state->turnNumber > lastObservedTurn + 1)
                std::cout << "Skipped turns: "
                          << state->turnNumber - lastObservedTurn - 1 << std::endl;
            lastObservedTurn = state->turnNumber;
            progress = std::chrono::steady_clock::now();
        }

        // Не отправляем повторную команду на тот же ход.
        if (me.isAlive && state->turnNumber > lastTurn && me.bufferedMovesCount == 0) {
            const auto& enemy = state->fighter1.name == name
                ? state->fighter2 : state->fighter1;
            if (!enemy.isAlive) {
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                continue;
            }
            memory.observe(state->turnNumber,me,enemy);
            auto started = std::chrono::steady_clock::now();
            auto command = chooseCommand(*state, me, enemy,memory); // вызывает стратегию и получает выбранную команду
            auto result = client.sendCommand(command, seq++); // отправляет команду игровому серверу через SDK
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-started).count();
            if (lastTurn>=0 && state->turnNumber>lastTurn+1)
                std::cout << "Command gap: " << state->turnNumber-lastTurn-1 << '\n';
            std::cout << "Turn " << state->turnNumber
                      << " | HP " << me.hitPoints << ":" << enemy.hitPoints
                      << " | " << me.mainWeapon << "/" << me.offhandItem
                      << " | " << kf::toString(command) << '\n'
                      << "  Me (" << me.position.x << "," << me.position.y << ") " << me.direction
                      << " | Enemy " << enemy.name << " (" << enemy.position.x << "," << enemy.position.y << ") "
                      << enemy.direction << " " << enemy.mainWeapon
                      << " | decision+send " << elapsed << " ms"
                      << " | bounds " << state->boundsMin.x << ".." << state->boundsMax.x << std::endl;

            if (!result) {
                std::cerr << result.error().message;
                return 1;
            }
            lastTurn = state->turnNumber;
            memory.last = command;
            memory.sent = true;
            ++sent;
        }

        std::this_thread::sleep_for(
            std::chrono::milliseconds(50));
    }

    std::cerr << "No new game turn for 90 seconds.\n";
    return 1;
}

int main() {
    try {
        return runBot();
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << '\n';
        return 1;
    }
}
