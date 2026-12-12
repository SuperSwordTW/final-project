#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/screen.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <iostream>
#include <algorithm>
#include <vector>
#include <climits>
#include <string>
#include <random>
#include <stack>
#include <queue>
#include <utility>
#include <thread>
#include <chrono>
#include <mutex>
#include <atomic>
#include <memory>
using namespace std;

const string enemyType[] = {"a", "b", "c", "d"};
const string itemType[] = {"Turret", "Chain", "", ""};

class Character {
protected:
    string name;
    int health;
    int x;
    int y;
    int speed; // The smaller the number the faster
public:
    Character(int health, int x, int y, int speed);
    void move(int dr, int dc); // move by an offset of dir
    bool alive() const;
    virtual int getSpeed() const;
};

Character::Character(int health, int x, int y, int speed){
    this->health = health;
    this->x = x;
    this->y = y;
    this->speed = speed;
}

void Character::move(int dr, int dc){
    this->x += dr;
    this->y += dc;
}

bool Character::alive() const{
    return (this->health > 0);
}

int Character::getSpeed() const{
    return this->speed;
}

class Player : public Character {
private:


public:

};

class Enemy : public Character {
private:
    int slowness = 0; // Speed used while slowed, 0 = not slowed
    int reward;
public:
    Enemy(int health, int r, int c, int speed, int reward);
    pair<int, int> getPos() const;
    bool hurt(int damage); // 1 Alive, 0 Dead
    void slow(int amount);
    void clearSlow();
    bool isSlowed() const;
    int getSpeed() const;
    int getReward() const { return reward; }
};

Enemy::Enemy(int health, int r, int c, int speed, int reward = 1): Character(health, r, c, speed){
    this->reward = reward;
}


pair<int, int> Enemy::getPos() const{
    return {this->x, this->y};
}

// False: dead, True: still alive
bool Enemy::hurt(int damage){
    if (this->health - damage <= 0){
        this->health = 0;
        return false;
    } 
    this->health -= damage;
    return true;
}

// Several chains can reach the same enemy: the strongest slow wins
void Enemy::slow(int amount){
    this->slowness = max(this->slowness, amount);
}

void Enemy::clearSlow(){
    this->slowness = 0;
}

bool Enemy::isSlowed() const{
    return slowness > 1;
}

// A slow can only make the enemy slower, never faster than its base speed
int Enemy::getSpeed() const{
    return isSlowed() ? (int)(speed * slowness / 1.2) : speed;
}

class Item {
protected:
    string name;
    int x;
    int y;
    int attackDist;

public:
    Item(string name, int r, int c, int attackDist);
    virtual ~Item() = default;

    virtual bool attack(Enemy& target) const = 0;
    pair<int, int> getPos() const { return {x, y}; }
    string getName() const { return name; }
    //virtual bool upgrade(); // TODO
};

Item::Item(string name, int r, int c, int attackDist){
    this->name = name;
    this->x = r;
    this->y = c;
    this->attackDist = attackDist;
}

class Turret : public Item {
private:
    int damage;


public:

    Turret(string name, int r, int c, int attackDist, int damage) : Item(name, r, c, attackDist), damage(damage) {}
    bool attack(Enemy& target) const;
};

bool Turret::attack(Enemy& target) const{
    if (abs(x - target.getPos().first) + abs(y - target.getPos().second) > attackDist) return false;
    target.hurt(damage);
    return true;
}

class Chain : public Item {
private:
    int slowAmount; // speed the target is slowed to (bigger = slower)

public:
    Chain(string name, int r, int c, int attackDist, int slowAmount): Item(name, r, c, attackDist), slowAmount(slowAmount) {}
    bool attack(Enemy& target) const;
};

// Slow the target if it is in range. Returns true if it was slowed.
bool Chain::attack(Enemy& target) const{
    if (abs(x - target.getPos().first) + abs(y - target.getPos().second) > attackDist) return false;
    target.slow(slowAmount);
    return true;
}

// CONST_
// Default values
const int TURRET_RANGE = 3; // Manhattan distance
const int TURRET_DAMAGE = 1;
const int CHAIN_RANGE = 3; // Manhattan distance
const int CHAIN_SLOW = 2;
// tick wraps at this value
const int TICK_CYCLE = 2520;
// How many passages shiftMaze() moves each time it is called
const int MAZE_SHIFTS = 10;
// How many enemies may reach the core before the game is lost
const int CORE_HEALTH = 10;

// One turret shot, kept for a few ticks so it can be drawn as a fading flash
struct AttackEffect {
    pair<int, int> from; // turret cell
    pair<int, int> to;   // cell the enemy was in when it was hit
    int age;             // ticks since the shot, 0 = this tick
};
const int ATTACK_EFFECT_TICKS = 3; // how many ticks a shot stays visible

// One chain firing, kept for a few ticks so the chain can be drawn pulsing.
// The slowed enemies themselves are drawn from Enemy::isSlowed(), at their current cell.
struct SlowEffect {
    pair<int, int> from; // chain cell
    int age;             // ticks since the chain last slowed someone, 0 = this tick
};
const int SLOW_EFFECT_TICKS = 3;

// One passage changed by shiftMaze(), kept for a few ticks so the change can be drawn:
// a closed passage flashes as its new wall rises, an opened one crumbles away.
struct ShiftEffect {
    pair<int, int> cell; // the connector that changed
    bool opened;         // true = wall knocked down, false = passage walled up
    int age;             // ticks since the shift, 0 = this tick
};
const int SHIFT_EFFECT_TICKS = 6;

// LEVEL_ design
// Maze size?
// 1: 1 enemy spawn point, 15 enemies, normal speed
// 2: 2 enemy spawn point, 30 enemies, faster
// 3: 4 enemy spawn point, 60 enemies, faster

const int LEVEL_SPAWN_POINT[3] = {0, 1, 3};
const int LEVEL_ENEMIES_COUNT[3] = {15, 30, 60};
const int LEVEL_SPEED[3] = {5, 3, 2};
const int LEVEL_HEALTH[3] = {20, 30, 45};

class Game {
private:
    int TURRET_COST = 10;
    int CHAIN_COST = 5;
    int ENEMY_SPAWN_RATE = 20;

    int level = 0;

    const int dr[5] = {0, -1, 1, 0, 0};
    const int dc[5] = {0, 0, 0, -1, 1};
    vector<vector<int>> maze; // 0 Space, 1 Wall, 2 Core, 3 Spawn, 4 Turret, 5 Chain
    int n;
    int m;
    pair<int, int> core;               // centre cell of the core room
    vector<pair<int, int>> spawns;     // the four corner spawn points
    vector<Enemy> enemies;
    vector<shared_ptr<Item>> items; // pointers, because Item is abstract (polymorphism)
    vector<AttackEffect> attacks;   // recent shots, drawn by render()
    vector<SlowEffect> slows;       // recent chain pulses, drawn by render()
    vector<ShiftEffect> shifts;     // recent maze shifts, drawn by render()
    int tick = 0; // Game tick, use to control enemy flow
    int money = 0;
    int spawnedEnemyCnt = 0;
    int coreHealth = CORE_HEALTH; // drops by 1 for every enemy that reaches the core
    bool gameOver = false;        // true once coreHealth hits 0: the game stops ticking
    bool won = false;             // true once the last level is cleared: the game stops ticking

    void enemiesReachCore();

    void animateAttack(const Item& item, const Enemy& target);
    void animateSlow(const Item& item);
    void ageAttacks();
    void ageSlows();
    void animateShift(const vector<vector<int>>& before);
    void ageShifts();
    

    // Maze shifting helpers
    bool isPassable(int r, int c) const;
    bool isConnector(int r, int c) const;
    vector<vector<bool>> reachableFrom(int sr, int sc) const;
    bool allReached(const vector<vector<bool>>& reach) const;
public:
    enum Cell { SPACE = 0, WALL = 1, CORE = 2, SPAWN = 3, TURRET = 4, CHAIN = 5 };

    Game(int n, int m, int money);
    void generateMaze();
    void shiftMaze();
    const vector<vector<int>>& getMaze() const { return maze; }
    pair<int, int> getCore() const { return core; }
    const vector<pair<int, int>>& getSpawns() const { return spawns; }
    const vector<Enemy>& getEnemies() const { return enemies; }
    const vector<AttackEffect>& getAttacks() const { return attacks; }
    const vector<SlowEffect>& getSlows() const { return slows; }
    const vector<ShiftEffect>& getShifts() const { return shifts; }
    int getTick() const { return tick; }
    void spawnEnemy();
    vector<int> enemyFindPath(const Enemy& enemy) const;
    bool placeTurret(int r, int c);
    bool placeChain(int r, int c);
    int getMoney() const { return money; }
    int getTurretCost() const { return TURRET_COST; }
    int getChainCost() const { return CHAIN_COST; }
    // Cost of building a cell kind (TURRET or CHAIN), 0 for anything else
    int costOf(int kind) const { return kind == TURRET ? TURRET_COST : kind == CHAIN ? CHAIN_COST : 0; }
    bool canAfford(int kind) const { return money >= costOf(kind); }
    int getLevel() const { return level; }
    int getCoreHealth() const { return coreHealth; }
    bool isGameOver() const { return gameOver; }
    bool isWon() const { return won; }
    bool nextLevel();

    void loop();
};

Game::Game(int n, int m, int money){
    this->maze.resize(n);
    for (int i = 0; i < n; i++){
        maze[i].resize(m);
    }
    this->n = n;
    this->m = m;
    this->money = money;
}

void Game::generateMaze(){
    // Fill everything with walls. Cells live on odd coordinates;
    // the even rows/columns between them are walls that can be knocked down.
    for (int i = 0; i < n; i++)
        for (int j = 0; j < m; j++)
            maze[i][j] = WALL;

    spawns.clear();
    if (n < 3 || m < 3) return; // too small for any passage

    static mt19937 rng(random_device{}());

    const int dr[4] = {-2, 2, 0, 0};
    const int dc[4] = {0, 0, -2, 2};

    // Iterative randomized DFS (explicit stack avoids recursion depth limits)
    stack<pair<int, int>> st;
    maze[1][1] = SPACE;
    st.push({1, 1});

    while (!st.empty()) {
        auto [r, c] = st.top();

        // Collect unvisited neighbours two steps away
        vector<int> options;
        for (int d = 0; d < 4; d++) {
            int nr = r + dr[d], nc = c + dc[d];
            if (nr > 0 && nr < n - 1 && nc > 0 && nc < m - 1 && maze[nr][nc] == WALL)
                options.push_back(d);
        }

        if (options.empty()) {
            st.pop(); // dead end: backtrack
            continue;
        }

        // Pick a random neighbour, carve the wall between, and move there
        int d = options[uniform_int_distribution<int>(0, (int)options.size() - 1)(rng)];
        int nr = r + dr[d], nc = c + dc[d];
        maze[r + dr[d] / 2][c + dc[d] / 2] = SPACE;
        maze[nr][nc] = SPACE;
        st.push({nr, nc});
    }

    // Core: open a room in the middle of the maze. Its edges are snapped to
    // odd coordinates so it lines up with the cell grid.
    const int R = 2;
    int cr = n / 2, cc = m / 2;
    int r0 = cr - R, r1 = cr + R, c0 = cc - R, c1 = cc + R;
    if (r0 % 2 == 0) r0--;
    if (r1 % 2 == 0) r1++;
    if (c0 % 2 == 0) c0--;
    if (c1 % 2 == 0) c1++;
    r0 = max(r0, 1); r1 = min(r1, n - 2);
    c0 = max(c0, 1); c1 = min(c1, m - 2);
    for (int i = r0; i <= r1; i++)
        for (int j = c0; j <= c1; j++)
            maze[i][j] = CORE;
    // Core is the centre
    core = {cr, cc};

    // Spawns: the four corner cells (the "tips") of the maze.
    spawns = {{1, 1}, {1, m - 2}, {n - 2, 1}, {n - 2, m - 2}};
    for (auto [r, c] : spawns)
        maze[r][c] = SPAWN;
}


// A cell an enemy can stand on
bool Game::isPassable(int r, int c) const{
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    return maze[r][c] == SPACE || maze[r][c] == CORE || maze[r][c] == SPAWN;
}

// A connector is the slot between two maze cells (cells live on odd coordinates),
// so exactly one of its coordinates is even. The outer border is never a connector.
bool Game::isConnector(int r, int c) const{
    if (r <= 0 || r >= n - 1 || c <= 0 || c >= m - 1) return false;
    return (r % 2) != (c % 2);
}

// The two cells a connector joins: above/below it if its row is even, else left/right
pair<pair<int, int>, pair<int, int>> connectorSides(int r, int c){
    if (r % 2 == 0) return {{r - 1, c}, {r + 1, c}};
    return {{r, c - 1}, {r, c + 1}};
}

// BFS over passable cells, starting from (sr, sc)
vector<vector<bool>> Game::reachableFrom(int sr, int sc) const{
    vector<vector<bool>> reach(n, vector<bool>(m, false));
    if (!isPassable(sr, sc)) return reach;
    queue<pair<int, int>> q;
    reach[sr][sc] = true;
    q.push({sr, sc});
    while (!q.empty()) {
        int r = q.front().first;
        int c = q.front().second;
        q.pop();
        for (int d = 1; d <= 4; d++) {
            int nr = r + dr[d], nc = c + dc[d];
            if (!isPassable(nr, nc) || reach[nr][nc]) continue;
            reach[nr][nc] = true;
            q.push({nr, nc});
        }
    }
    return reach;
}

// True if every passable cell was reached
bool Game::allReached(const vector<vector<bool>>& reach) const{
    for (int i = 0; i < n; i++)
        for (int j = 0; j < m; j++)
            if (isPassable(i, j) && !reach[i][j]) return false;
    return true;
}

// Shifts the maze: a few open passages are walled up and, where that would cut
// part of the maze off, a different wall is knocked down to join it back.
// The maze stays connected, so every spawn (and every enemy) can still reach the core.
// Turrets and chains are never moved, and a passage with an enemy in it is never closed.
void Game::shiftMaze(){
    if (n < 3 || m < 3) return;
    static mt19937 rng(random_device{}());

    vector<vector<bool>> occupied(n, vector<bool>(m, false));
    for (const Enemy& e : enemies)
        occupied[e.getPos().first][e.getPos().second] = true;

    // Open passages that could be walled up, in random order
    vector<pair<int, int>> openings;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < m; j++)
            if (isConnector(i, j) && maze[i][j] == SPACE && !occupied[i][j])
                openings.push_back({i, j});
    shuffle(openings.begin(), openings.end(), rng);

    int shifted = 0;
    for (int k = 0; k < (int)openings.size() && shifted < MAZE_SHIFTS; k++) {
        int r = openings[k].first;
        int c = openings[k].second;
        if (maze[r][c] != SPACE) continue;

        maze[r][c] = WALL;
        vector<vector<bool>> reach = reachableFrom(core.first, core.second);
        if (allReached(reach)) { // it only closed a loop, the maze is still whole
            shifted++;
            continue;
        }

        // The maze is now split into the part that reaches the core and the part that
        // doesn't. Any plain wall with one side in each part can join them again.
        vector<pair<int, int>> bridges;
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < m; j++) {
                if (!isConnector(i, j) || maze[i][j] != WALL || (i == r && j == c)) continue;
                auto [a, b] = connectorSides(i, j);
                if (!isPassable(a.first, a.second) || !isPassable(b.first, b.second)) continue;
                if (reach[a.first][a.second] != reach[b.first][b.second])
                    bridges.push_back({i, j});
            }
        }

        if (bridges.empty()) { // nothing else can reconnect it: undo
            maze[r][c] = SPACE;
            continue;
        }
        // Randomly selects a bridge
        auto [br, bc] = bridges[uniform_int_distribution<int>(0, (int)bridges.size() - 1)(rng)];
        maze[br][bc] = SPACE;

        // Safety check: if the maze is somehow still split, undo both changes
        if (!allReached(reachableFrom(core.first, core.second))) {
            maze[br][bc] = WALL;
            maze[r][c] = SPACE;
            continue;
        }
        shifted++;
    }
}

void Game::spawnEnemy(){
    static mt19937 rng(random_device{}());
    uniform_int_distribution<int> pick(0, LEVEL_SPAWN_POINT[level]);  // inclusive: 0, 1, 2 or 3
    int idx = pick(rng);
    int r = spawns[idx].first;
    int c = spawns[idx].second;
    this->enemies.push_back(Enemy(LEVEL_HEALTH[level], r, c, LEVEL_SPEED[level]));
}

// Helper function: Manhattan distance heuristic function
int h(int r, int c, const int gr, const int gc){
    return abs(r - gr) + abs(c - gc);
}

// f = g + h, g = steps from the start.
struct Node {
    int f, g, r, c;
    // Overload < operator to sort Node with smaller f
    // on equal f, choose larger g (closer to goal)
    bool operator<(const Node& other) const {
        if (f != other.f) return f > other.f;
        return g < other.g;
    }
};

// A* search from the enemy's position to the core centre.
// Returns the whole path as a list of step directions, in order from the enemy to the core:
// 1: UP, 2: DOWN, 3: LEFT, 4: RIGHT.
// Returns an empty path if the enemy is already on the core centre or no path exists.
vector<int> Game::enemyFindPath(const Enemy& enemy) const{
    int sr = enemy.getPos().first;
    int sc = enemy.getPos().second;
    const int gr = core.first, gc = core.second;
    if (sr == gr && sc == gc) return {};

    // 1 UP, 2 DOWN, 3 LEFT, 4 RIGHT

    vector<vector<int>> g(n, vector<int>(m, INT_MAX));
    vector<vector<int>> parentDir(n, vector<int>(m, 0)); // direction used to enter the cell
    vector<vector<bool>> visited(n, vector<bool>(m, false));

    priority_queue<Node> open;

    g[sr][sc] = 0;
    open.push({h(sr, sc, gr, gc), 0, sr, sc});

    while (!open.empty()) {
        auto [f, cost, r, c] = open.top();
        open.pop();
        if (visited[r][c]) continue; // stale entry
        visited[r][c] = true;

        if (r == gr && c == gc) {
            // Walk back from the goal to the start, collecting every step, then flip it
            vector<int> path;
            while (r != sr || c != sc) {
                int dir = parentDir[r][c];
                path.push_back(dir);
                r -= dr[dir];
                c -= dc[dir];
            }
            reverse(path.begin(), path.end());
            return path;
        }

        for (int d = 1; d <= 4; d++) {
            int nr = r + dr[d], nc = c + dc[d];
            if (nr < 0 || nr >= n || nc < 0 || nc >= m) continue;
            if (maze[nr][nc] == WALL || maze[nr][nc] == TURRET || maze[nr][nc] == CHAIN || visited[nr][nc]) continue;
            int ng = cost + 1;
            if (ng < g[nr][nc]) {
                g[nr][nc] = ng;
                parentDir[nr][nc] = d;
                open.push({ng + h(nr, nc, gr, gc), ng, nr, nc});
            }
        }
    }
    return {}; // unreachable
}


// Turrets can only be built on wall blocks
bool Game::placeTurret(int r, int c){
    if (money < TURRET_COST) return false;
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    if (maze[r][c] != WALL) return false;
    maze[r][c] = TURRET;
    items.push_back(make_shared<Turret>(itemType[0], r, c, TURRET_RANGE, TURRET_DAMAGE)); // Polymorphism
    money -= TURRET_COST;
    return true;
}

// Chains, like turrets, can only be built on wall blocks
bool Game::placeChain(int r, int c){
    if (money < CHAIN_COST) return false;
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    if (maze[r][c] != WALL) return false;
    maze[r][c] = CHAIN;
    items.push_back(make_shared<Chain>(itemType[1], r, c, CHAIN_RANGE, CHAIN_SLOW)); // Polymorphism
    money -= CHAIN_COST;
    return true;
}

// Turret attack animation: the game runs on its own thread, so it can't draw directly.
// Record the shot here; render() draws it (via renderAttackEffect) for a few ticks.
void Game::animateAttack(const Item& item, const Enemy& target){
    attacks.push_back({item.getPos(), target.getPos(), 0});
}

// Advance every shot by one tick and drop the ones that have faded out
void Game::ageAttacks(){
    int kept = 0;
    for (int i = 0; i < (int)attacks.size(); i++){
        attacks[i].age++;
        if (attacks[i].age < ATTACK_EFFECT_TICKS) attacks[kept++] = attacks[i];
    }
    attacks.resize(kept);
}

// Chain slow animation: like animateAttack, only record it; render() draws it.
// A chain slowing several enemies in one tick only needs one pulse.
void Game::animateSlow(const Item& item){
    for (int i = 0; i < (int)slows.size(); i++){
        if (slows[i].from == item.getPos()){
            slows[i].age = 0;
            return;
        }
    }
    slows.push_back({item.getPos(), 0});
}

// Advance every chain pulse by one tick and drop the ones that have faded out
void Game::ageSlows(){
    int kept = 0;
    for (int i = 0; i < (int)slows.size(); i++){
        slows[i].age++;
        if (slows[i].age < SLOW_EFFECT_TICKS) slows[kept++] = slows[i];
    }
    slows.resize(kept);
}

// Maze shift animation: compare the maze from before shiftMaze() with the maze now and
// record every passage that was walled up or knocked down; render() draws them.
// Comparing the two mazes means passages that shiftMaze() closed and then undid are skipped.
void Game::animateShift(const vector<vector<int>>& before){
    for (int i = 0; i < n; i++){
        for (int j = 0; j < m; j++){
            if (before[i][j] == maze[i][j]) continue;
            if (before[i][j] == WALL && maze[i][j] == SPACE) shifts.push_back({{i, j}, true, 0});
            else if (before[i][j] == SPACE && maze[i][j] == WALL) shifts.push_back({{i, j}, false, 0});
        }
    }
}

// Advance every shift effect by one tick and drop the ones that have faded out
void Game::ageShifts(){
    int kept = 0;
    for (int i = 0; i < (int)shifts.size(); i++){
        shifts[i].age++;
        if (shifts[i].age < SHIFT_EFFECT_TICKS) shifts[kept++] = shifts[i];
    }
    shifts.resize(kept);
}

bool Game::nextLevel(){
    if (level < 2){
        level++;
        spawnedEnemyCnt = 0;
        return true;
    } 
    return false;
}

// An enemy that steps into the core room damages the core and is removed,
// so it doesn't sit on the core forever and block the level from ending.
void Game::enemiesReachCore(){
    for (int i = 0; i < (int)enemies.size(); ){
        int r = enemies[i].getPos().first;
        int c = enemies[i].getPos().second;
        if (maze[r][c] == CORE){
            coreHealth--;
            enemies.erase(enemies.begin() + i);
        } else {
            i++;
        }
    }
    if (coreHealth <= 0){
        coreHealth = 0;
        gameOver = true;
    }
}

// GAME_
// One game tick: wait a bit, spawn an enemy every few ticks,
// then move every enemy one step towards the core.
void Game::loop(){
    this_thread::sleep_for(chrono::milliseconds(100));
    if (gameOver || won) return; // the game is frozen once it is lost or won
    ageAttacks();
    ageSlows();
    ageShifts();
    // Enemy spawn rate
    if (tick % ENEMY_SPAWN_RATE == 0 && spawnedEnemyCnt < LEVEL_ENEMIES_COUNT[level]){
        spawnEnemy();
        spawnedEnemyCnt++;
    }

    for (int i = 0; i < (int)enemies.size(); i++){
        enemies[i].clearSlow(); // Reset slowness, chains re-apply it below while in range
    }
    
    for (int i = 0; i < (int)items.size(); i++){
        for (int j = 0; j < (int)enemies.size(); j++){
            if (items[i]->getName() == "Turret" && items[i]->attack(enemies[j])){
                // Attack animation
                animateAttack(*items[i], enemies[j]);
            }
            if (items[i]->getName() == "Chain" && items[i]->attack(enemies[j])){ // Apply slowness
                // Slowness animation
                animateSlow(*items[i]);
            }
        }
        for (int j = 0; j < (int)enemies.size(); ){
            if (!enemies[j].alive()){
                money += enemies[j].getReward();
                enemies.erase(enemies.begin() + j);
            } else {
                j++;
            }
        }
    }

    // Wave cleared: go to the next level, or win if this was the last one
    if (spawnedEnemyCnt >= LEVEL_ENEMIES_COUNT[level] && enemies.empty()){
        if (!nextLevel()) {
            won = true;
            return;
        }
    }

    for (int i = 0; i < (int)enemies.size(); i++){
        if (tick % enemies[i].getSpeed() == 0){
            vector<int> path = enemyFindPath(enemies[i]);
            if (!path.empty()) enemies[i].move(dr[path[0]], dc[path[0]]);
        }
    }
    enemiesReachCore();
    if (tick % 200 == 0 && tick != 0){
        vector<vector<int>> before = maze;
        shiftMaze();
        // Shift Animation
        animateShift(before);
    }
    tick = (tick + 1) % TICK_CYCLE;
}



// Draw the turret attack animation on one cell: the firing turret gets a muzzle flash,
// the enemy that was hit gets a red flash. Both fade out as the shot ages (-1 = no effect).
// It changes the cell's colours before they are applied: in FTXUI the innermost
// color()/bgcolor() wins, so wrapping an already coloured cell would have no visible effect.
void renderAttackEffect(ftxui::Color& fg, ftxui::Color& bg, int muzzleAge, int hitAge) {
    using namespace ftxui;
    static const Color muzzleBg[ATTACK_EFFECT_TICKS] = {
        Color::RGB(255, 230, 120), Color::RGB(200, 120, 30), Color::RGB(110, 55, 15),
    };
    static const Color hitBg[ATTACK_EFFECT_TICKS] = {
        Color::RGB(220, 40, 40), Color::RGB(130, 25, 25), Color::RGB(60, 15, 20),
    };
    if (hitAge >= 0 && hitAge < ATTACK_EFFECT_TICKS)
        bg = hitBg[hitAge];
    if (muzzleAge >= 0 && muzzleAge < ATTACK_EFFECT_TICKS) {
        bg = muzzleBg[muzzleAge];
        if (muzzleAge == 0) fg = Color::RGB(40, 20, 0); // dark glyph on the bright flash
    }
}

// Draw the chain slowness animation on one cell: a chain that just slowed someone glows
// icy blue and fades out (chainAge, -1 = no effect); a cell holding a slowed enemy gets a
// frosty tint that shimmers between two shades every tick, for as long as it stays slowed.
// Like renderAttackEffect, it changes the colours before they are applied.
void renderSlowEffect(ftxui::Color& fg, ftxui::Color& bg, int chainAge, bool hasSlowedEnemy, int tick) {
    using namespace ftxui;
    static const Color chainBg[SLOW_EFFECT_TICKS] = {
        Color::RGB(120, 220, 255), Color::RGB(50, 120, 170), Color::RGB(25, 55, 85),
    };
    static const Color frostBg[2] = { Color::RGB(25, 70, 110), Color::RGB(40, 100, 150) };
    if (hasSlowedEnemy) {
        fg = Color::RGB(170, 240, 255);
        bg = frostBg[tick % 2];
    }
    if (chainAge >= 0 && chainAge < SLOW_EFFECT_TICKS) {
        bg = chainBg[chainAge];
        if (chainAge == 0) fg = Color::RGB(0, 30, 50); // dark glyph on the bright glow
    }
}

// Draw the maze shift animation on one cell (shiftAge -1 = no effect).
// A passage that was walled up flashes magenta as the new wall rises and settles into
// a normal wall; a wall that was knocked down crumbles into rubble that fades into floor.
// Like the other effects, it changes the glyph and colours before they are applied.
void renderShiftEffect(string& glyph, ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                       int shiftAge, bool opened) {
    using namespace ftxui;
    if (shiftAge < 0 || shiftAge >= SHIFT_EFFECT_TICKS) return;
    if (opened) {
        static const string rubble[SHIFT_EFFECT_TICKS] = { "▓▓", "▒▒", "░░", "░ ", "· ", "· " };
        static const Color dustFg[SHIFT_EFFECT_TICKS] = {
            Color::RGB(255, 255, 255), Color::RGB(200, 220, 255), Color::RGB(150, 180, 240),
            Color::RGB(100, 130, 200), Color::RGB(70, 90, 140), Color::RGB(45, 55, 85),
        };
        static const Color dustBg[SHIFT_EFFECT_TICKS] = {
            Color::RGB(90, 140, 255), Color::RGB(60, 95, 180), Color::RGB(40, 60, 120),
            Color::RGB(30, 40, 75), Color::RGB(22, 26, 45), Color::RGB(18, 18, 28),
        };
        if (glyph == "  ") glyph = rubble[shiftAge]; // keep an enemy that walked in visible
        fg = dustFg[shiftAge];
        bg = dustBg[shiftAge];
    } else {
        static const Color riseFg[SHIFT_EFFECT_TICKS] = {
            Color::RGB(255, 255, 255), Color::RGB(255, 180, 255), Color::RGB(230, 140, 255),
            Color::RGB(180, 140, 255), Color::RGB(130, 140, 255), Color::RGB(100, 140, 255),
        };
        static const Color riseBg[SHIFT_EFFECT_TICKS] = {
            Color::RGB(220, 60, 220), Color::RGB(150, 40, 160), Color::RGB(95, 30, 110),
            Color::RGB(55, 25, 70), Color::RGB(30, 20, 45), Color::RGB(18, 18, 28),
        };
        if (shiftAge == 0) glyph = "██"; // the wall slams in solid, then shows its lines
        fg = riseFg[shiftAge];
        bg = riseBg[shiftAge];
    }
    if (shiftAge < 2) isBold = true;
}

// Draw an enemy's planned path on one cell (pathStep -1 = not on any path).
// Only plain empty floor gets a dot, so enemies, walls and effects stay readable.
// Every other step is lit and the lit steps swap every tick, so the line is dotted
// and flickers / marches towards the core.
void renderPathEffect(string& glyph, ftxui::Color& fg, int cell, int pathStep, int tick) {
    using namespace ftxui;
    if (pathStep < 0 || cell != Game::SPACE || glyph != "  ") return;
    if ((pathStep + tick) % 2 == 0) {
        glyph = "· ";
        fg = Color::RGB(85, 85, 95); // soft gray dot
    } else {
        glyph = "· ";
        fg = Color::RGB(45, 45, 55); // barely visible gray dot
    }
}

// What the player is about to build and where the mouse is: drawn as a blueprint by render()
struct BuildPreview {
    int kind = Game::SPACE;         // Game::TURRET, Game::CHAIN, or Game::SPACE when not placing
    pair<int, int> cell = {-1, -1}; // hovered maze cell, {-1, -1} when the mouse is off the maze
    bool affordable = true;         // false when the player hasn't got enough money for the item
};

// Range of the item a blueprint would build (Manhattan distance)
int previewRange(int kind) {
    return kind == Game::TURRET ? TURRET_RANGE : kind == Game::CHAIN ? CHAIN_RANGE : 0;
}

// Draw the build blueprint on one cell. On the hovered wall it shows a ghost of the item;
// on a hovered cell that can't be built on it shows a red cross. Open floor within the
// item's range gets a faint tint, so the player can see what the item would cover.
// Like the other effects, it changes the colours before they are applied.
void renderBlueprint(string& glyph, ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                     const vector<vector<int>>& maze, int i, int j, const BuildPreview& preview) {
    using namespace ftxui;
    if (preview.kind == Game::SPACE || preview.cell.first < 0) return;
    const auto [pr, pc] = preview.cell;
    const bool valid = maze[pr][pc] == Game::WALL;

    if (i == pr && j == pc) {
        if (valid && !preview.affordable) {
            glyph = "$ "; // a buildable wall, but not enough money
            fg = Color::RGB(255, 90, 90);
            bg = Color::RGB(70, 15, 20);
        } else if (valid) {
            glyph = preview.kind == Game::TURRET ? "▲ " : "∞ ";
            fg = preview.kind == Game::TURRET ? Color::RGB(255, 190, 120) : Color::RGB(180, 240, 255);
            bg = Color::RGB(30, 60, 130); // blueprint blue
        } else {
            glyph = "✕ ";
            fg = Color::RGB(255, 90, 90);
            bg = Color::RGB(70, 15, 20);
        }
        isBold = true;
        return;
    }

    // Range tint only on plain floor, so enemies and effects stay readable
    const bool plainFloor = glyph == "  " || glyph == "· "; // path dots count as floor
    if (valid && preview.affordable && maze[i][j] == Game::SPACE && plainFloor &&
        abs(i - pr) + abs(j - pc) <= previewRange(preview.kind)) {
        bg = Color::RGB(22, 36, 70);
    }
}

// Draw the maze with the enemies on top of it
// mazeBox receives the screen area of the maze, so mouse clicks can be mapped to cells
ftxui::Element render(const Game& game, ftxui::Box& mazeBox, const BuildPreview& preview) {
    using namespace ftxui;
    const auto& maze = game.getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    const auto core = game.getCore();

    // Count enemies per cell so stacked enemies can show a number
    vector<vector<int>> enemyCount(rowsN, vector<int>(colsN, 0));
    vector<vector<bool>> slowedHere(rowsN, vector<bool>(colsN, false));
    for (const auto& e : game.getEnemies()) {
        enemyCount[e.getPos().first][e.getPos().second]++;
        if (e.isSlowed()) slowedHere[e.getPos().first][e.getPos().second] = true;
    }

    // Newest chain pulse per cell, -1 where no chain fired
    vector<vector<int>> chainAge(rowsN, vector<int>(colsN, -1));
    for (const auto& s : game.getSlows()) {
        int& age = chainAge[s.from.first][s.from.second];
        if (age < 0 || s.age < age) age = s.age;
    }

    // Newest shot per cell (lowest age), -1 where nothing was fired / hit
    vector<vector<int>> muzzleAge(rowsN, vector<int>(colsN, -1));
    vector<vector<int>> hitAge(rowsN, vector<int>(colsN, -1));
    for (const auto& a : game.getAttacks()) {
        int& muzzle = muzzleAge[a.from.first][a.from.second];
        if (muzzle < 0 || a.age < muzzle) muzzle = a.age;
        int& hit = hitAge[a.to.first][a.to.second];
        if (hit < 0 || a.age < hit) hit = a.age;
    }

    // Every enemy's path to the core: step number along the path per cell, -1 where no path runs.
    // Where paths overlap, the smallest step number is kept.
    static const int stepDr[5] = {0, -1, 1, 0, 0};
    static const int stepDc[5] = {0, 0, 0, -1, 1};
    vector<vector<int>> pathStep(rowsN, vector<int>(colsN, -1));
    for (const auto& e : game.getEnemies()) {
        vector<int> path = game.enemyFindPath(e);
        int r = e.getPos().first;
        int c = e.getPos().second;
        for (int k = 0; k < (int)path.size(); k++) {
            r += stepDr[path[k]];
            c += stepDc[path[k]];
            int& step = pathStep[r][c];
            if (step < 0 || k < step) step = k;
        }
    }

    // Newest maze shift per cell, -1 where nothing changed
    vector<vector<int>> shiftAge(rowsN, vector<int>(colsN, -1));
    vector<vector<bool>> shiftOpened(rowsN, vector<bool>(colsN, false));
    for (const auto& s : game.getShifts()) {
        int& age = shiftAge[s.cell.first][s.cell.second];
        if (age < 0 || s.age < age) {
            age = s.age;
            shiftOpened[s.cell.first][s.cell.second] = s.opened;
        }
    }

    auto isWall = [&](int r, int c) {
        // Turrets sit on walls, so treat them as walls when joining the wall lines
        return r >= 0 && r < rowsN && c >= 0 && c < colsN &&
               (maze[r][c] == Game::WALL || maze[r][c] == Game::TURRET || maze[r][c] == Game::CHAIN);
    };

    // Box-drawing glyph for a wall, indexed by which neighbours are walls:
    // bit 1 = up, 2 = down, 4 = left, 8 = right
    static const string wallGlyph[16] = {
        "■", "╹", "╻", "┃", "╸", "┛", "┓", "┫",
        "╺", "┗", "┏", "┣", "━", "┻", "┳", "╋",
    };

    const Color floorBg  = Color::RGB(18, 18, 28);
    const Color wallFg   = Color::RGB(90, 140, 255);
    const Color coreBg   = Color::RGB(70, 55, 0);
    const Color coreFg   = Color::RGB(255, 210, 60);
    const Color spawnBg  = Color::RGB(70, 10, 20);
    const Color spawnFg  = Color::RGB(255, 80, 90);
    const Color enemyFg  = Color::RGB(80, 255, 120);
    const Color turretFg = Color::RGB(255, 140, 40);
    const Color turretBg = Color::RGB(60, 30, 10);
    const Color chainFg  = Color::RGB(120, 220, 255);
    const Color chainBg  = Color::RGB(10, 35, 55);

    Elements rows;
    for (int i = 0; i < rowsN; i++) {
        Elements cells;
        for (int j = 0; j < colsN; j++) {
            int cell = maze[i][j];

            // Work out the glyph and colours first, then style the cell once,
            // so the attack effect can override the colours
            string glyph = "  ";
            Color fg = wallFg;
            Color bg = floorBg;
            bool isBold = false;

            if (enemyCount[i][j] > 0) {
                // Enemies are drawn on top of whatever cell they stand on
                int k = enemyCount[i][j];
                glyph = k == 1 ? (slowedHere[i][j] ? "●~" : "● ") : (k < 10 ? "●" + to_string(k) : "●+");
                fg = enemyFg;
                bg = cell == Game::CORE ? coreBg : cell == Game::SPAWN ? spawnBg : floorBg;
                isBold = true;
            } else {
                switch (cell) {
                case Game::WALL: {
                    int mask = (isWall(i - 1, j) ? 1 : 0) | (isWall(i + 1, j) ? 2 : 0) |
                               (isWall(i, j - 1) ? 4 : 0) | (isWall(i, j + 1) ? 8 : 0);
                    // Second character continues the line to the right neighbour
                    glyph = wallGlyph[mask] + (mask & 8 ? "━" : " ");
                    break;
                }
                case Game::CORE:
                    fg = coreFg;
                    bg = coreBg;
                    if (make_pair(i, j) == core) {
                        glyph = "◆ ";
                        isBold = true;
                    } else {
                        glyph = "··";
                    }
                    break;
                case Game::SPAWN:
                    glyph = "◎ ";
                    fg = spawnFg;
                    bg = spawnBg;
                    isBold = true;
                    break;
                case Game::TURRET:
                    glyph = "▲ ";
                    fg = turretFg;
                    bg = turretBg;
                    isBold = true;
                    break;
                case Game::CHAIN:
                    glyph = "∞ ";
                    fg = chainFg;
                    bg = chainBg;
                    isBold = true;
                    break;
                default:
                    break;
                }
            }

            // Path dots go under every other effect.
            renderPathEffect(glyph, fg, cell, pathStep[i][j], game.getTick());
            // Shift first, so combat effects stay visible on top of it.
            // Slow next, so a turret hit still flashes red on a slowed enemy
            renderShiftEffect(glyph, fg, bg, isBold, shiftAge[i][j], shiftOpened[i][j]);
            renderSlowEffect(fg, bg, chainAge[i][j], slowedHere[i][j], game.getTick());
            renderAttackEffect(fg, bg, muzzleAge[i][j], hitAge[i][j]);
            renderBlueprint(glyph, fg, bg, isBold, maze, i, j, preview);
            Element e = text(glyph) | color(fg) | bgcolor(bg);
            if (isBold) e = e | bold;
            cells.push_back(e);
        }
        rows.push_back(hbox(std::move(cells)));
    }

    // Title bar doubles as a status line (it sits in the border, so it takes no extra rows)
    auto title = hbox({
        text(" MAZE ") | bold | color(Color::White),
        text("│ level: ") | color(Color::GrayLight),
        text(to_string(game.getLevel() + 1)) | bold | color(Color::White),
        text(" │ core: ") | color(Color::GrayLight),
        text(to_string(game.getCoreHealth()) + "/" + to_string(CORE_HEALTH)) | bold | color(spawnFg),
        text(" │ enemies: ") | color(Color::GrayLight),
        text(to_string(game.getEnemies().size())) | bold | color(enemyFg),
        text(" │ money: ") | color(Color::GrayLight),
        text("$" + to_string(game.getMoney())) | bold | color(coreFg),
        text(" ") ,
    });
    return window(title, vbox(std::move(rows)) | reflect(mazeBox)) | color(wallFg);
}

// Map a mouse position to a maze cell. Returns false when the mouse is off the maze.
bool mouseToCell(const ftxui::Box& mazeBox, const ftxui::Mouse& mouse, int rowsN, int colsN, int& r, int& c) {
    if (!mazeBox.Contain(mouse.x, mouse.y)) return false;
    r = mouse.y - mazeBox.y_min;
    c = (mouse.x - mazeBox.x_min) / 2; // each cell is 2 characters wide
    return r >= 0 && r < rowsN && c >= 0 && c < colsN;
}

// Button click: toggle one placing mode, and switch the other one off
struct TogglePlacing {
    bool& mode;
    bool& other;
    void operator()() const {
        mode = !mode;
        if (mode) other = false;
    }
};

// Look of an item button: shows the item's cost, is highlighted while placing it,
// and is greyed out with a red price when the player can't afford it
struct ItemButtonLook {
    string label;      // e.g. " ▲ TURRET "
    string action;     // e.g. " place turret "
    const bool& placing;
    const int& money;  // the player's money, refreshed by the UI on every frame
    int cost;
    ftxui::Color activeFg;
    ftxui::Color activeBg;
    ftxui::Element operator()(const ftxui::EntryState& s) const {
        using namespace ftxui;
        const bool affordable = money >= cost;
        auto price = text(" $" + to_string(cost) + " ") | center;
        if (!affordable) price = text(" need $" + to_string(cost) + " ") | color(Color::RGB(255, 90, 90)) | center;
        auto box = vbox({
            text(label) | bold | center,
            price,
            text(!affordable ? " no money " : placing ? " click walls " : action) | center,
        }) | border;
        if (!affordable) box = box | dim;
        else if (placing) box = box | color(activeFg) | bgcolor(activeBg);
        if (s.focused) box = box | inverted;
        return box;
    }
};

int main() {
    using namespace ftxui;

    Game game(21, 41, 30);
    game.generateMaze();

    // The UI draws a snapshot of the game, so it never waits on a game tick
    mutex snapshotMutex;
    shared_ptr<const Game> snapshot = make_shared<Game>(game);

    // Fullscreen interactive screen: redraws at the right size whenever the terminal is resized
    auto screen = ScreenInteractive::Fullscreen();

    // Turret placement: the UI thread only queues requests; the game thread applies them,
    // so the game state is only ever changed by one thread.
    bool placingTurret = false;            // UI thread only
    bool placingChain = false;             // UI thread only
    vector<pair<int, int>> pendingTurrets; // guarded by snapshotMutex
    vector<pair<int, int>> pendingChains;  // guarded by snapshotMutex
    Box mazeBox;                           // filled in by render() on every frame
    pair<int, int> hoverCell = {-1, -1};   // UI thread only: maze cell under the mouse

    int shownMoney = game.getMoney();      // UI thread only: money in the snapshot being drawn

    ButtonOption turretOpt;
    turretOpt.transform = ItemButtonLook{" ▲ TURRET ", " place turret ", placingTurret, shownMoney,
                                         game.getTurretCost(), Color::RGB(255, 140, 40), Color::RGB(60, 30, 10)};
    auto turretButton = Button("Turret", TogglePlacing{placingTurret, placingChain}, turretOpt);

    ButtonOption chainOpt;
    chainOpt.transform = ItemButtonLook{" ∞ CHAIN ", " place chain ", placingChain, shownMoney,
                                        game.getChainCost(), Color::RGB(120, 220, 255), Color::RGB(10, 35, 55)};
    auto chainButton = Button("Chain", TogglePlacing{placingChain, placingTurret}, chainOpt);

    auto buttons = Container::Vertical({turretButton, chainButton});

    auto ui = Renderer(buttons, [&] {
        shared_ptr<const Game> current;
        {
            lock_guard<mutex> lock(snapshotMutex);
            current = snapshot;
        }
        shownMoney = current->getMoney(); // read by the buttons' looks below
        BuildPreview preview;
        preview.kind = placingTurret ? Game::TURRET : placingChain ? Game::CHAIN : Game::SPACE;
        preview.cell = hoverCell;
        preview.affordable = current->canAfford(preview.kind);

        Element status = text(placingTurret ? "Placing: TURRET" : placingChain ? "Placing: CHAIN" : "Placing: OFF") | dim | center;
        if (!preview.affordable) status = text("Not enough money!") | bold | color(Color::RGB(255, 90, 90)) | center;
        if (current->isGameOver()) status = text("GAME OVER - core destroyed") | bold | color(Color::RGB(255, 60, 60)) | center;
        if (current->isWon()) status = text("YOU WIN - all levels cleared!") | bold | color(Color::RGB(90, 255, 120)) | center;
        auto sidePanel = vbox({
            hbox({text("Money: "), text("$" + to_string(shownMoney)) | bold | color(Color::RGB(255, 210, 60))}) | center,
            turretButton->Render(),
            chainButton->Render(),
            status,
        });
        return vbox({
            hbox({
                render(*current, mazeBox, preview),
                text(" "),
                sidePanel,
            }) | center,
            text("q: quit   esc / right click: stop placing") | dim | center,
        }) | center;
    });

    ui = CatchEvent(ui, [&](Event e) {
        if (e.is_mouse()) {
            lock_guard<mutex> lock(snapshotMutex); // the game thread swaps the snapshot
            const auto& maze = snapshot->getMaze();

            // Track the hovered cell for the blueprint (doesn't consume the event)
            int r = -1, c = -1;
            if (mouseToCell(mazeBox, e.mouse(), (int)maze.size(), (int)maze[0].size(), r, c))
                hoverCell = {r, c};
            else
                hoverCell = {-1, -1};

            const bool placing = placingTurret || placingChain;
            const bool pressed = e.mouse().motion == Mouse::Pressed;

            // Right click stops placing
            if (placing && pressed && e.mouse().button == Mouse::Right) {
                placingTurret = false;
                placingChain = false;
                return true;
            }

            // Click on a wall while placing mode is on: queue a turret / chain there.
            // Placing mode stays on, so the player can keep building the same item.
            if (placing && pressed && e.mouse().button == Mouse::Left && hoverCell.first >= 0) {
                const int kind = placingTurret ? Game::TURRET : Game::CHAIN;
                if (maze[r][c] == Game::WALL && snapshot->canAfford(kind)) {
                    if (placingTurret) pendingTurrets.push_back({r, c});
                    else pendingChains.push_back({r, c});
                }
                return true;
            }
        }
        if (e == Event::Escape && (placingTurret || placingChain)) {
            placingTurret = false;
            placingChain = false;
            return true;
        }
        // Press q or Esc to quit (Ctrl+C also works)
        if (e == Event::Character('q') || e == Event::Escape) {
            screen.Exit();
            return true;
        }
        return false;
    });

    // Game thread: run ticks and publish a new snapshot after each one
    atomic<bool> running = true;
    thread gameThread([&] {
        while (running) {
            vector<pair<int, int>> toPlace;
            vector<pair<int, int>> chainsToPlace;
            {
                lock_guard<mutex> lock(snapshotMutex);
                toPlace.swap(pendingTurrets);
                chainsToPlace.swap(pendingChains);
            }
            for (auto [r, c] : toPlace) game.placeTurret(r, c);
            for (auto [r, c] : chainsToPlace) game.placeChain(r, c);
            game.loop();
            auto next = make_shared<Game>(game);
            {
                lock_guard<mutex> lock(snapshotMutex);
                snapshot = next;
            }
            screen.PostEvent(Event::Custom); // ask the UI to redraw
        }
    });

    screen.Loop(ui);

    running = false;
    gameThread.join();
    return 0;
}
