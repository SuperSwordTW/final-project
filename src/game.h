#ifndef GAME_H
#define GAME_H

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

inline const std::string enemyType[] = {"a", "b", "c", "d"};
inline const std::string itemType[] = {"Turret", "Chain", "Sniper", "LMG", "ElectricFence"};

class Character {
protected:
    std::string name;
    int health;
    int x;
    int y;
    int speed; // The smaller the number the faster
public:
    Character(int health, int x, int y, int speed);
    void move(int dr, int dc); // move by an offset of dir
    bool alive() const;
    int getHealth() const { return health; }
    virtual int getSpeed() const;
};

// Builder settings
const int PLAYER_SPEED = 1;  // the player flies one cell every PLAYER_SPEED ticks
const int BUILD_TICKS = 5;   // ticks the player spends building once it reaches the site
const int PLAYER_TRAIL = 4;  // how many past cells are drawn as a fading trail

// One build order: what to build (Game::TURRET or Game::CHAIN) and on which wall cell
struct BuildJob {
    int kind = 0;
    std::pair<int, int> cell = {-1, -1};
};

// Straight flight line from `from` to `to` (Bresenham), one cell per step, diagonals allowed.
// It never looks at the maze: that is what lets the player fly over (phase through) walls.
// The returned cells exclude `from` and end with `to`.
std::vector<std::pair<int, int>> planFlight(std::pair<int, int> from, std::pair<int, int> to);

// The builder: it takes build orders, flies straight to each site (ignoring walls)
// and builds there. Its whole flight is planned up front and stored, so both the game
// and the renderer always know where it is going.
class Player : public Character {
private:
    std::deque<BuildJob> jobs;                   // queued orders, front = the one being worked on
    std::vector<std::pair<int, int>> flight;     // planned cells to the current site
    int flightIdx = 0;                           // next cell of `flight` to fly into
    int buildProgress = 0;                       // ticks spent building at the current site
    std::deque<std::pair<int, int>> trail;       // recently visited cells, newest first

public:
    Player(int r, int c) : Character(1, r, c, PLAYER_SPEED) {}
    std::pair<int, int> getPos() const { return {x, y}; }
    void order(const BuildJob& job) { jobs.push_back(job); }
    bool hasJobAt(int r, int c) const;
    const std::deque<BuildJob>& getJobs() const { return jobs; }
    const std::vector<std::pair<int, int>>& getFlight() const { return flight; }
    int getFlightIdx() const { return flightIdx; }
    const std::deque<std::pair<int, int>>& getTrail() const { return trail; }
    int getBuildProgress() const { return buildProgress; }
    bool isFlying() const { return !jobs.empty() && getPos() != jobs.front().cell; }
    // One tick: plan the flight, fly one cell, or build.
    // Returns true (and fills `done`) when the front job has just finished building.
    bool update(int tick, BuildJob& done);
};

class Enemy : public Character {
private:
    int slowness = 0; // Speed used while slowed, 0 = not slowed
    int reward;
    int spawn = 0;    // index of the corner spawn point it came from (0..3)
    int id = -1;      // unique per game, so the renderer can follow it from one tick to the next
public:
    Enemy(int health, int r, int c, int speed, int reward = 2, int spawn = 0);
    std::pair<int, int> getPos() const;
    bool hurt(int damage); // 1 Alive, 0 Dead
    void slow(int amount);
    void clearSlow();
    bool isSlowed() const;
    int getSpeed() const;
    int getReward() const { return reward; }
    int getSpawn() const { return spawn; }
    int getId() const { return id; }
    void setId(int newId) { id = newId; }
};

class Item {
protected:
    std::string name;
    int x;
    int y;
    int attackDist;
public:
    Item(std::string name, int r, int c, int attackDist);
    virtual ~Item() = default;

    virtual bool attack(Enemy& target) const = 0;
    // act on the enemies and return the indices of the
    // enemies it hit
    // Default: attack() every enemy once.
    virtual std::vector<int> act(std::vector<Enemy>& enemies);
    bool inRange(const Enemy& target) const;
    int distTo(const Enemy& target) const;
    std::pair<int, int> getPos() const { return {x, y}; }
    void setPos(int r, int c) { x = r; y = c; }
    std::string getName() const { return name; }
    int getRange() const { return attackDist; }
    // A copy of this item (keeping its kind, upgrade and cooldown), used when it is moved
    virtual std::shared_ptr<Item> clone() const = 0;
    //virtual bool upgrade(); // TODO
};

// Base turret: every attackCoolDown ticks it hits every enemy in range.
// Its upgrades (Sniper, LMG) only change which enemies it picks as targets.
class Turret : public Item {
protected:
    int damage;
    int attackCoolDown; // ticks between two shots, 1 = fires every tick
    int coolDownLeft = 0; // ticks until it may fire again, 0 = ready

public:
    Turret(std::string name, int r, int c, int attackDist, int damage, int attackCoolDown);
    virtual bool attack(Enemy& target) const;
    std::vector<int> act(std::vector<Enemy>& enemies);
    // Indices of the enemies one volley hits, one entry per bullet
    virtual std::vector<int> pickTargets(const std::vector<Enemy>& enemies) const;
    std::shared_ptr<Item> clone() const { return std::make_shared<Turret>(*this); }
};

// Sniper: very long range and a huge single hit, but a slow reload.
// It always aims at the toughest enemy in range (most health left),
// ties go to the closest one.
class Sniper : public Turret {
public:
    Sniper(std::string name, int r, int c, int attackDist, int damage, int attackCoolDown) : Turret(name, r, c, attackDist, damage, attackCoolDown) {}
    std::vector<int> pickTargets(const std::vector<Enemy>& enemies) const;
    std::shared_ptr<Item> clone() const { return std::make_shared<Sniper>(*this); }
};

// LMG: short range, weak bullets, but it fires a burst of `bullets` every tick.
// The burst is spread over the closest enemies in range; with fewer enemies than
// bullets it wraps around, so a lone enemy eats the whole burst.
class LMG : public Turret {
private:
    int bullets; // bullets per volley

public:
    LMG(std::string name, int r, int c, int attackDist, int damage, int attackCoolDown, int bullets);
    std::vector<int> pickTargets(const std::vector<Enemy>& enemies) const;
    std::shared_ptr<Item> clone() const { return std::make_shared<LMG>(*this); }
};

class Chain : public Item {
protected:
    int slowAmount; // speed the target is slowed to (bigger = slower)

public:
    Chain(std::string name, int r, int c, int attackDist, int slowAmount): Item(name, r, c, attackDist), slowAmount(slowAmount) {}
    virtual bool attack(Enemy& target) const;
    std::shared_ptr<Item> clone() const { return std::make_shared<Chain>(*this); }
};

// Electric Fence: a chain upgrade. Like a chain it slows every enemy in range,
// and on top of that it shocks each of them for `damage` every tick.
class ElectricFence : public Chain {
private:
    int damage;

public:
    ElectricFence(std::string name, int r, int c, int attackDist, int slowAmount, int damage = 1): Chain(name, r, c, attackDist, slowAmount), damage(damage) {}
    bool attack(Enemy& target) const;
    std::shared_ptr<Item> clone() const { return std::make_shared<ElectricFence>(*this); }
};



// CONST_
// Default values
const int TURRET_RANGE = 3; // Manhattan distance
const int TURRET_DAMAGE = 1;
const int TURRET_COOLDOWN = 1; // ticks between shots
// Sniper upgrade: long range, one big hit on the toughest enemy, slow reload
const int SNIPER_RANGE = 6;
const int SNIPER_DAMAGE = 12;
const int SNIPER_COOLDOWN = 8;
// LMG upgrade: short range, a burst of weak bullets every tick
const int LMG_RANGE = 3;
const int LMG_DAMAGE = 1;
const int LMG_COOLDOWN = 1;
const int LMG_BULLETS = 3;
const int CHAIN_RANGE = 2; // Manhattan distance
const int CHAIN_SLOW = 2;
// Electric Fence upgrade: a stronger slow plus a shock every tick to everyone in range
const int FENCE_RANGE = 2;
const int FENCE_SLOW = 3;
const int FENCE_DAMAGE = 1;
// Percentage of an item's cost given back when it is broken
const int BREAK_REFUND_PERCENT = 80;
// No turret / chain may be built within this many cells of an enemy spawn point
// (counting diagonals, so radius 2 keeps a 5x5 square around each spawn clear)
const int SPAWN_SAFE_RADIUS = 4;
// After an item is moved, that item can't be moved again for this many ticks (100 ms each).
// Every item has its own cooldown, so other items can still be moved.
const int MOVE_COOLDOWN = 50;
// Item cap: how many turrets / chains (built or queued) may be on the map at once.
// It starts at ITEM_CAP_START; each expansion adds ITEM_CAP_STEP slots. The n-th expansion
// costs n * ITEM_CAP_FEE_STEP (10, 20, ..., 100), up to ITEM_CAP_MAX_EXPANSIONS expansions.
const int ITEM_CAP_START = 10;
const int ITEM_CAP_STEP = 5;
const int ITEM_CAP_FEE_STEP = 20;
const int ITEM_CAP_MAX_EXPANSIONS = 20;
// tick wraps at this value
const int TICK_CYCLE = 2520;
// Maze shifting (Origin Shift): how often a shift starts, how many origin moves it makes,
// and how many ticks pass between two moves (so the shift plays out on screen)
const int MAZE_SHIFT_PERIOD = 200;
const int ORIGIN_SHIFT_STEPS = 30;
const int ORIGIN_SHIFT_DELAY = 1;
// How many enemies may reach the core before the game is lost
const int CORE_HEALTH = 15;

// One turret shot, kept for a few ticks so it can be drawn as a fading flash
struct AttackEffect {
    std::pair<int, int> from; // turret cell
    std::pair<int, int> to;   // cell the enemy was in when it was hit
    int age;                  // ticks since the shot, 0 = this tick
};
const int ATTACK_EFFECT_TICKS = 3; // how many ticks a shot stays visible

// One chain firing, kept for a few ticks so the chain can be drawn pulsing.
// The slowed enemies themselves are drawn from Enemy::isSlowed(), at their current cell.
struct SlowEffect {
    std::pair<int, int> from; // chain cell
    int age;                  // ticks since the chain last slowed someone, 0 = this tick
};
const int SLOW_EFFECT_TICKS = 3;

// One passage changed by shiftMaze(), kept for a few ticks so the change can be drawn:
// a closed passage flashes as its new wall rises, an opened one crumbles away.
struct ShiftEffect {
    std::pair<int, int> cell; // the connector that changed
    bool opened;              // true = wall knocked down, false = passage walled up
    int age;                  // ticks since the shift, 0 = this tick
};
const int SHIFT_EFFECT_TICKS = 6;

// LEVEL_ design
// Maze size?
// 1: 1 enemy spawn point, 15 enemies, normal speed
// 2: 2 enemy spawn point, 30 enemies, faster
// 3: 4 enemy spawn point, 60 enemies, faster

const int LEVEL_SPAWN_POINT[3] = {0, 1, 3};
const int LEVEL_ENEMIES_COUNT[3] = {15, 30, 60};
const int LEVEL_SPEED[3] = {7, 6, 5};
const int LEVEL_HEALTH[3] = {20, 30, 40};
const int LEVEL_SPAWN_RATE = 20; // ticks between two spawns in the story levels
// Infinity mode: the first 3 levels match the story, after that every level gets
// INFINITY_EXTRA_ENEMIES more enemies, INFINITY_HEALTH_GROWTH percent more health
// and a faster spawn rate (down to INFINITY_MIN_SPAWN_RATE). Enemies never get faster
// than speed 2, so chains can still slow them.
const int INFINITY_EXTRA_ENEMIES = 5;
const int INFINITY_HEALTH_GROWTH = 30; // percent per level
const int INFINITY_MIN_SPEED = 3;
const int INFINITY_MIN_SPAWN_RATE = 4;

class Game {
private:
    int TURRET_COST = 10;
    int CHAIN_COST = 5;
    int SNIPER_COST = 15; // upgrade price, paid on top of the turret
    int LMG_COST = 15;    // upgrade price, paid on top of the turret
    int FENCE_COST = 12;  // upgrade price, paid on top of the chain
    int level = 0;
    bool infinite = false; // infinity mode: levels never run out

    const int dr[5] = {0, -1, 1, 0, 0};
    const int dc[5] = {0, 0, 0, -1, 1};
    std::vector<std::vector<int>> maze; // 0 Space, 1 Wall, 2 Core, 3 Spawn, 4 Turret, 5 Chain
    int n;
    int m;
    std::pair<int, int> core;                 // centre cell of the core room
    std::vector<std::pair<int, int>> spawns;  // the four corner spawn points
    std::vector<Enemy> enemies;
    std::vector<std::shared_ptr<Item>> items; // pointers, because Item is abstract (polymorphism)

    // Render
    std::vector<AttackEffect> attacks;   // recent shots, drawn by render()
    std::vector<SlowEffect> slows;       // recent chain pulses, drawn by render()
    std::vector<ShiftEffect> shifts;     // recent maze shifts, drawn by render()

    // Origin Shift: the maze is kept as a tree in which every maze cell (odd coordinates)
    // points to a neighbouring parent cell; the origin is the root and points nowhere.
    std::vector<std::vector<std::pair<int, int>>> parent; // {-1, -1} for the origin and for non-cells
    std::pair<int, int> origin = {-1, -1};
    int shiftStepsLeft = 0;                // origin moves still to play in the current shift

    Player player;                 // the builder, starts on the core
    int tick = 0; // Game tick, use to control enemy flow
    int money = 0;
    int capExpansions = 0; // how many times the item cap was expanded
    // Per item cell: ticks until that item may be moved again. Only cells still
    // cooling down are stored; it is kept by cell (not on the Item) so snapshots stay untouched.
    std::map<std::pair<int, int>, int> moveCooldowns;
    int spawnedEnemyCnt = 0;
    int nextEnemyId = 0;          // id given to the next enemy that spawns
    int coreHealth = CORE_HEALTH; // drops by 1 for every enemy that reaches the core
    bool gameOver = false;        // true once coreHealth hits 0: the game stops ticking
    bool won = false;             // true once the last level is cleared: the game stops ticking

    void enemiesReachCore();

    void animateAttack(const Item& item, const Enemy& target);
    void animateSlow(const Item& item);
    void ageAttacks();
    void ageSlows();
    void animateShift(std::pair<int, int> cell, bool opened);
    void ageShifts();
    bool buildAt(int kind, int r, int c); // build without charging (already paid)


    // Maze shifting helpers
    bool originShiftStep();
    void rerootAt(std::pair<int, int> cell);
    bool enemyAt(int r, int c) const;
    bool canOpen(int r, int c) const;
public:
    enum Cell { SPACE = 0, WALL = 1, CORE = 2, SPAWN = 3, TURRET = 4, CHAIN = 5 };
    enum Upgrade { UPGRADE_SNIPER = 0, UPGRADE_LMG = 1, UPGRADE_FENCE = 2 };

    Game(int n, int m, int money, bool infinite = false);
    void generateMaze();
    void shiftMaze();
    const std::vector<std::vector<int>>& getMaze() const { return maze; }
    std::pair<int, int> getCore() const { return core; }
    const std::vector<std::pair<int, int>>& getSpawns() const { return spawns; }
    const std::vector<Enemy>& getEnemies() const { return enemies; }
    const std::vector<AttackEffect>& getAttacks() const { return attacks; }
    const std::vector<SlowEffect>& getSlows() const { return slows; }
    const std::vector<ShiftEffect>& getShifts() const { return shifts; }
    bool isShifting() const { return shiftStepsLeft > 0; }
    std::pair<int, int> getOrigin() const { return origin; }
    int getTick() const { return tick; }
    void spawnEnemy();
    std::vector<int> enemyFindPath(const Enemy& enemy) const;
    bool placeTurret(int r, int c);
    bool placeChain(int r, int c);

    bool nearSpawn(int r, int c) const;   // within SPAWN_SAFE_RADIUS of any spawn point
    bool canBuildAt(int r, int c) const;  // a wall block that isn't near a spawn
    bool orderBuild(int kind, int r, int c); // pay now, the player flies over and builds it
    const Player& getPlayer() const { return player; }

    int getMoney() const { return money; }
    int getTurretCost() const { return TURRET_COST; }
    int getChainCost() const { return CHAIN_COST; }
    // Cost of building a cell kind (TURRET or CHAIN), 0 for anything else
    int costOf(int kind) const { return kind == TURRET ? TURRET_COST : kind == CHAIN ? CHAIN_COST : 0; }
    bool canAfford(int kind) const { return money >= costOf(kind); }
    // Money given back for breaking a cell kind (TURRET or CHAIN), 0 for anything else
    int refundOf(int kind) const { return costOf(kind) * BREAK_REFUND_PERCENT / 100; }
    // Item cap: built items and queued build orders both count towards it
    int itemCount() const { return (int)items.size() + (int)player.getJobs().size(); }
    int itemCap() const { return ITEM_CAP_START + capExpansions * ITEM_CAP_STEP; }
    bool hasItemRoom() const { return itemCount() < itemCap(); }
    bool capMaxed() const { return capExpansions >= ITEM_CAP_MAX_EXPANSIONS; }
    int capExpandCost() const { return capMaxed() ? 0 : (capExpansions + 1) * ITEM_CAP_FEE_STEP; }
    bool canExpandCap() const { return !capMaxed() && money >= capExpandCost(); }
    bool expandCap(); // pay the fee and add ITEM_CAP_STEP slots
    bool breakItem(int r, int c); // remove a turret / chain right away, refunding part of its cost
    // Move a built turret / chain (upgrades included) to another buildable wall, for free
    bool moveItem(int fromR, int fromC, int toR, int toC);
    int getMoveCooldown(int r, int c) const; // ticks left for the item on (r, c), 0 = it may move
    int upgradeCostOf(int upgrade) const;
    bool canUpgrade(int r, int c) const;                // a plain (not yet upgraded) turret or chain stands there
    bool canUpgradeTo(int r, int c, int upgrade) const; // ... and `upgrade` is one of its upgrades
    bool upgradeItem(int r, int c, int upgrade);        // turret -> Sniper / LMG, chain -> Electric Fence, paying for it
    const Item* itemAt(int r, int c) const;        // the item on a cell, nullptr if none
    int getLevel() const { return level; }
    int getCoreHealth() const { return coreHealth; }
    bool isGameOver() const { return gameOver; }
    bool isWon() const { return won; }
    bool nextLevel();
    bool isInfinite() const { return infinite; }

    // Settings of the current level (story table, or scaled up in infinity mode)
    int levelSpawnPoints() const; // highest spawn index used: 0..3
    int levelEnemyCount() const;
    int levelSpeed() const;
    int levelHealth() const;
    int levelSpawnRate() const;   // ticks between two spawns
    int levelReward() const;      // money per kill

    void loop();
};

#endif // GAME_H
