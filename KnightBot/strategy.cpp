#include "strategy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

using Position = kf::Position;
// 1. Направления, команды и геометрия поля.
// Север, восток, юг, запад.
constexpr int dx[] = {0, 1, 0, -1}; // Изменение координат от направления взгляда.
constexpr int dy[] = {-1, 0, 1, 0};

enum class Action { Move, Left, Right, Main, Off, Wait };
constexpr std::array ownActions{Action::Main, Action::Move, Action::Left,
                                Action::Right, Action::Off};
constexpr std::array enemyActions{Action::Main, Action::Move, Action::Left,
                                  Action::Right, Action::Off, Action::Wait};

int directionIndex(const std::string& direction) {
    if (direction == "North") return 0;
    if (direction == "East") return 1;
    if (direction == "South") return 2;
    return 3;
}

bool hasBonus(const kf::FighterState& f, const std::string& bonus) {
    return std::find(f.activeBonuses.begin(), f.activeBonuses.end(), bonus)
        != f.activeBonuses.end();
}

int distance(Position a, Position b) {
    return std::abs(a.x-b.x) + std::abs(a.y-b.y);
}

Position shifted(Position p, int dir, int steps = 1) {
    return {p.x + steps*dx[dir], p.y + steps*dy[dir]};
}

int facing(Position p, int dir, Position q) {
    return (q.x-p.x)*dx[dir] + (q.y-p.y)*dy[dir];
}

bool canHit(Position p, int dir, const std::string& weapon, Position q) {
    int x = q.x-p.x, y = q.y-p.y;
    int forward = x*dx[dir]+y*dy[dir];
    int side = std::abs(x*dy[dir]-y*dx[dir]);
    if (weapon == "Sword") return forward == 1 && side <= 1;
    if (weapon == "Spear") return side == 0 && forward >= 1 && forward <= 2;
    // Лук в дуэли стреляет по линии противника независимо от взгляда.
    if (weapon == "Bow") return (x == 0 || y == 0) &&
        (std::abs(x)+std::abs(y) == 3 || std::abs(x)+std::abs(y) == 4);
    return false;
}

// 2. Локальная модель: прогноз не меняет состояние на сервере.
struct Fighter {
    Position p;
    int dir, hp;
    bool horse, reverse;
    int ringPushes = 0;
    int ringStart = 0;
};
struct World {
    Fighter me, enemy;
    int turn;
    std::uint64_t picked = 0;
};
Fighter copyFighter(const kf::FighterState& f) {
    return {f.position, directionIndex(f.direction), f.hitPoints,
            hasBonus(f,"Horse"), hasBonus(f,"Reverse")};
}

// 4. Стратегия: моделирование правил дуэли и оценка действий.
class Strategy {
    const kf::MatchState& state;
    const kf::FighterState& me;
    const kf::FighterState& enemy;
    const Position center;
    const Memory& memory;

    int margin(Position p, int turn) const {
        int shrink = turn/5 - state.turnNumber/5;
        return std::min({p.x-state.boundsMin.x, state.boundsMax.x-p.x,
                         p.y-state.boundsMin.y, state.boundsMax.y-p.y}) - shrink;
    }

    bool available(const World& w, std::size_t i) const {
        return i < 64 && !(w.picked & (std::uint64_t{1} << i)) &&
            !state.bonuses[i].isCollected && !state.bonuses[i].isDestroyed;
    }

    static void turn(Fighter& f, Action a) {
        if (a == Action::Left) f.dir = (f.dir+3)%4;
        if (a == Action::Right) f.dir = (f.dir+1)%4;
    }

    static Position move(const Fighter& f, Position occupied) {
        int dir = (f.dir + (f.reverse ? 2 : 0))%4;
        Position p = shifted(f.p,dir,f.horse ? 2 : 1);
        if (distance(p,occupied) == 0) {
            if (!f.horse) return f.p;
            p = shifted(p,dir);
        }
        return p;
    }

    void collect(World& w, Fighter& f, Fighter& other) const {
        for (std::size_t i=0; i<state.bonuses.size(); ++i) {
            const auto& b = state.bonuses[i];
            if (!available(w,i) || distance(f.p,b.position) != 0) continue;
            w.picked |= std::uint64_t{1} << i;
            if (b.type == "Heart") ++f.hp;
            else if (b.type == "Bolt") --other.hp;
            else if (b.type == "Storm") { --f.hp; --other.hp; }
            else if (b.type == "Horse") f.horse = true;
            else if (b.type == "Reverse") f.reverse = true;
            else if (b.type == "Tp" || b.type == "TP") std::swap(f.p,other.p);
            else if (b.type == "Ring" && distance(f.p,other.p)>0 &&
                     std::abs(f.p.x-other.p.x)<=1 && std::abs(f.p.y-other.p.y)<=1) {
                f.ringPushes = 2;
                f.ringStart = w.turn + 1;
            }
            // Отложенный Storm через пять ходов вне горизонта прогноза.
            break;
        }
    }

    int offRange(const World& w, const Fighter& f, const Fighter& other,
                 const std::string& item) const {
        int n = facing(f.p,f.dir,other.p);
        if (n <= 0 || n != distance(f.p,other.p)) return 0;
        if (item == "Hammer") return n == 1 ? n : 0;
        if (item != "GrapplingHook" && item != "Grappling Hook" && item != "Hook") return 0;
        if (n > 5) return 0;
        // Ближайший бонус может перехватить крюк.
        for (std::size_t i=0; i<state.bonuses.size(); ++i) {
            if (!available(w,i)) continue;
            Position b = state.bonuses[i].position;
            int k = facing(f.p,f.dir,b);
            if (k > 0 && k < n && k == distance(f.p,b)) return 0;
        }
        return n;
    }

    void useOff(World& w, Fighter& f, Fighter& other, const std::string& item) const {
        if (!offRange(w,f,other,item)) return;
        if (item == "Hammer") other.p = shifted(other.p,f.dir,2);
        else {
            other.p = shifted(other.p,f.dir,-2);
            if (distance(other.p,f.p) == 0) other.p = shifted(f.p,f.dir,-1);
        }
    }

    static void pushRing(Fighter& f, Fighter& other, int t) {
        if (f.ringPushes == 0 || t < f.ringStart || other.hp <= 0) return;
        int x = other.p.x - f.p.x, y = other.p.y - f.p.y;
        other.p.x += (x > 0) - (x < 0);
        other.p.y += (y > 0) - (y < 0);
        --f.ringPushes;
    }

    World simulate(World w, Action a, Action e, bool* landed = nullptr) const {
        ++w.turn;
        turn(w.me,a); turn(w.enemy,e);
        Position p = a == Action::Move ? move(w.me,w.enemy.p) : w.me.p;
        Position q = e == Action::Move ? move(w.enemy,w.me.p) : w.enemy.p;
        if (distance(p,q) == 0) { p=w.me.p; q=w.enemy.p; }
        bool moved = distance(p,w.me.p) != 0;
        bool enemyMoved = distance(q,w.enemy.p) != 0;
        w.me.p=p; w.enemy.p=q;
        if (moved) collect(w,w.me,w.enemy);
        if (enemyMoved && w.enemy.hp>0 && distance(w.enemy.p,q)==0)
            collect(w,w.enemy,w.me);
        if (a == Action::Off && w.me.hp>0 && w.enemy.hp>0)
            useOff(w,w.me,w.enemy,me.offhandItem);
        if (e == Action::Off && w.enemy.hp>0 && w.me.hp>0)
            useOff(w,w.enemy,w.me,enemy.offhandItem);
        // Основные атаки одновременны: сначала проверяем оба попадания.
        bool bothAlive = w.me.hp>0 && w.enemy.hp>0;
        bool hit = bothAlive && a == Action::Main &&
            canHit(w.me.p,w.me.dir,me.mainWeapon,w.enemy.p) &&
            !(e == Action::Off && enemy.offhandItem == "Shield" &&
              facing(w.enemy.p,w.enemy.dir,w.me.p)>0);
        bool enemyHit = bothAlive && e == Action::Main &&
            canHit(w.enemy.p,w.enemy.dir,enemy.mainWeapon,w.me.p) &&
            !(a == Action::Off && me.offhandItem == "Shield" &&
              facing(w.me.p,w.me.dir,w.enemy.p)>0);
        if (landed) *landed = hit;
        w.enemy.hp -= hit; w.me.hp -= enemyHit;
        pushRing(w.me,w.enemy,w.turn);
        pushRing(w.enemy,w.me,w.turn);
        if (margin(w.me.p,w.turn)<0) --w.me.hp;
        if (margin(w.enemy.p,w.turn)<0) --w.enemy.hp;
        return w;
    }

    static bool terminal(const World& w) { return w.me.hp<=0 || w.enemy.hp<=0; }

    // Оценка пути: два порядка движения по осям, включая реальные повороты.
    static int rotations(int a, int b) { int d=std::abs(a-b); return std::min(d,4-d); }
    static int pathCost(const Fighter& f, Position p, int finalDir=-1) {
        int x=p.x-f.p.x, y=p.y-f.p.y, best=1000;
        int dirs[]={x>0 ? 1 : 3, y>0 ? 2 : 0};
        int lengths[]={std::abs(x),std::abs(y)};
        for (int order=0; order<2; ++order) {
            int dir=f.dir, cost=0;
            for (int j=0; j<2; ++j) {
                int k=(order+j)%2;
                if (!lengths[k]) continue;
                int next=(dirs[k]+(f.reverse ? 2 : 0))%4;
                cost+=rotations(dir,next)+(f.horse ? (lengths[k]+1)/2 : lengths[k]);
                dir=next;
            }
            best=std::min(best,cost+(finalDir<0 ? 0 : rotations(dir,finalDir)));
        }
        return best;
    }

    // Приблизительное число перемещений и поворотов до позиции атаки.
    int attackDistance(const World& w) const {
        int best = 1000;
        for (int d=0; d<4; ++d) {
            int first = me.mainWeapon=="Bow" ? 3 : 1;
            int last = me.mainWeapon=="Bow" ? 4 : (me.mainWeapon=="Spear" ? 2 : 1);
            int sides = me.mainWeapon=="Sword" ? 1 : 0;
            for (int n=first; n<=last; ++n) for (int side=-sides; side<=sides; ++side) {
                Position p=shifted(shifted(w.enemy.p,d,-n),(d+1)%4,side);
                if (margin(p,w.turn)<0) continue;
                int cost=pathCost(w.me,p,me.mainWeapon=="Bow" ? -1 : d);
                // Дальний прогноз сужения не должен исключать все цели сразу.
                cost+=3*std::max(0,-margin(p,w.turn+std::min(cost,2)));
                best=std::min(best,cost);
            }
        }
        return best;
    }

    double evaluate(const World& w) const {
        if (w.me.hp<=0 && w.enemy.hp<=0) return -30; // ничья лучше поражения
        if (w.me.hp<=0) return -600;
        if (w.enemy.hp<=0) return 600 + 5*w.me.hp;
        double score = (me.hitPoints<=1 ? 80.0 : 56.0)*(w.me.hp-me.hitPoints)
                     + 48.0*(enemy.hitPoints-w.enemy.hp);
        int m=margin(w.me.p,w.turn);
        int nextShrink=5-w.turn%5;
        // Уходим от края заранее, учитывая ближайшее сужение.
        int maxMargin=std::max(0,margin(center,w.turn));
        int reserve=std::min(maxMargin,nextShrink<=2 ? 2 : 1);
        score += 2.5*std::min(m,3) - 13.0*std::max(0,reserve-m);
        if (m<0) score-=32;
        if (margin(w.me.p,w.turn+2)<0) score-= w.me.hp==1 ? 45 : 28;
        score -= (m<=2 ? 2.5 : 0.9)*pathCost(w.me,center);
        score += 6.0*std::max(0,-margin(w.enemy.p,w.turn));

        int dist=distance(w.me.p,w.enemy.p);
        bool bow=me.mainWeapon=="Bow";
        int route=attackDistance(w);
        if (route<1000) score -= (bow ? 4.0 : 2.8)*route;
        else score -= (bow ? 4.0 : 2.8)*(3+pathCost(w.me,center)); // пережить сужение
        if (canHit(w.me.p,w.me.dir,me.mainWeapon,w.enemy.p)) score+=bow ? 19 : 15;
        if (canHit(w.enemy.p,w.enemy.dir,enemy.mainWeapon,w.me.p)) score-=24;
        if (me.mainWeapon=="Spear" && dist==2 &&
            canHit(w.me.p,w.me.dir,me.mainWeapon,w.enemy.p)) score+=6;
        if (bow) {
            if (dist<=2 && enemy.mainWeapon!="Bow") score-=13.0*(3-dist);
            if (route<1000) score-=2.0*std::min(std::abs(dist-3),std::abs(dist-4));
        }
        if (offRange(w,w.enemy,w.me,enemy.offhandItem) && m<=1) score-=9;
        if (offRange(w,w.me,w.enemy,me.offhandItem)) score+=3;

        // Учитываем полезные бонусы, до которых можно успеть добраться.
        double bonusScore=0;
        for (std::size_t i=0; i<state.bonuses.size(); ++i) {
            if (!available(w,i)) continue;
            const auto& b=state.bonuses[i];
            int d=distance(w.me.p,b.position);
            if (margin(b.position,w.turn+d)<0) continue;
            double value=0;
            if (b.type=="Heart") value=w.me.hp<=2 ? 22 : 15;
            if (b.type=="Bolt") value=w.enemy.hp<=1 ? 25 : 17;
            if (b.type=="Horse" && !w.me.horse) value=10;
            if (b.type=="Ring") value=7;
            bonusScore=std::max(bonusScore,value/(1.0+d));
        }
        return score+bonusScore;
    }

    double weight(const World& w, Action e) const {
        if (e==Action::Main) return canHit(w.enemy.p,w.enemy.dir,enemy.mainWeapon,w.me.p) ? 4.0 : 0.5;
        if (e==Action::Off) {
            if (enemy.offhandItem=="Shield" && canHit(w.me.p,w.me.dir,me.mainWeapon,w.enemy.p)) return 1.8;
            return offRange(w,w.enemy,w.me,enemy.offhandItem) ? 2.5 : 0.5;
        }
        if (e==Action::Move) return 2.0;
        if (e==Action::Wait) return 0.6;
        return 1.0;
    }

    // Проверяем, может ли атака попасть хотя бы при одном ответе соперника.
    bool possibleHit(const World& w) const {
        for (Action e : enemyActions) {
            bool hit = false;
            simulate(w,Action::Main,e,&hit);
            if (hit) return true;
        }
        return false;
    }

    // 5. Прогноз на два хода: средняя оценка и худший сценарий.
    double actionValue(const World& w, Action a, int depth) const {
        double sum=0, weights=0, worst=std::numeric_limits<double>::infinity();
        for (Action e:enemyActions) {
            bool hit = false;
            World next=simulate(w,a,e,&hit);
            double score=evaluate(next);
            if (depth>1 && !terminal(next)) {
                double future=-1e9;
                for (Action b:ownActions) {
                    if (b==Action::Main && !possibleHit(next)) continue;
                    future=std::max(future,actionValue(next,b,depth-1));
                }
                score=0.35*score+0.65*future;
            }
            // Штрафуем действия, которые не дают полезного результата.
            if (a==Action::Move && distance(next.me.p,w.me.p)==0) score-=14;
            if (a==Action::Main && !hit) score-=12;
            if (a==Action::Off && distance(next.enemy.p,w.enemy.p)==0 &&
                me.offhandItem!="Shield") score-=9;
            double k=weight(w,e);
            sum+=k*score; weights+=k; worst=std::min(worst,score);
        }
        double caution=w.me.hp<=1 ? 0.55 : 0.30;
        return (1-caution)*sum/weights+caution*worst;
    }

public:
    Strategy(const kf::MatchState& s, const kf::FighterState& m,
             const kf::FighterState& e, const Memory& history)
        : state(s), me(m), enemy(e),
          center{(s.boundsMin.x+s.boundsMax.x)/2,(s.boundsMin.y+s.boundsMax.y)/2},
          memory(history) {}

    Command choose() const {
        World w{copyFighter(me),copyFighter(enemy),state.turnNumber};
        double best=-1e9;
        Action chosen=Action::Move;
        for (Action a:ownActions) {
            if (a==Action::Main && !possibleHit(w)) continue;
            double value=actionValue(w,a,2);
            if (a==Action::Main && !canHit(w.me.p,w.me.dir,me.mainWeapon,w.enemy.p)) {
                if (memory.misses >= 2) continue;
                value -= 12 * memory.misses;
            }
            if (a==Action::Move && distance(move(w.me,w.enemy.p),w.me.p)==0)
                continue; // Клетка назначения занята в начале хода.
            // Не крутимся на месте без причины; в опасности решение за прогнозом.
            bool opposite=(a==Action::Left && memory.last==Command::TurnRight) ||
                          (a==Action::Right && memory.last==Command::TurnLeft);
            bool threat=canHit(w.enemy.p,w.enemy.dir,enemy.mainWeapon,w.me.p);
            if (opposite && memory.stationary>=2 && !threat) value-=12;
            if (memory.stationary>=3 && !threat && a==Action::Off &&
                !offRange(w,w.me,w.enemy,me.offhandItem)) value-=10;
            if (value>best) { best=value; chosen=a; }
        }
        switch (chosen) {
            case Action::Main: return Command::HitMain;
            case Action::Off: return Command::HitOff;
            case Action::Left: return Command::TurnLeft;
            case Action::Right: return Command::TurnRight;
            default: return Command::Move;
        }
    }
};

Command chooseCommand(const kf::MatchState& state, const kf::FighterState& me,
                      const kf::FighterState& enemy, const Memory& memory) {
    return Strategy(state,me,enemy,memory).choose();
}
