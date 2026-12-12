#include "game.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <queue>
#include <random>
#include <stack>
#include <thread>
using namespace std;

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

// Straight flight line from `from` to `to` (Bresenham), one cell per step, diagonals allowed.
// It never looks at the maze: that is what lets the player fly over (phase through) walls.
// The returned cells exclude `from` and end with `to`.
vector<pair<int, int>> planFlight(pair<int, int> from, pair<int, int> to){
    vector<pair<int, int>> cells;
    int r = from.first, c = from.second;
    const int dRow = -abs(to.first - r);   // negative, as in the classic Bresenham form
    const int dCol = abs(to.second - c);
    const int stepR = r < to.first ? 1 : -1;
    const int stepC = c < to.second ? 1 : -1;
    int err = dCol + dRow;
    while (r != to.first || c != to.second) {
        int e2 = 2 * err;
        if (e2 >= dRow) { err += dRow; c += stepC; }
        if (e2 <= dCol) { err += dCol; r += stepR; }
        cells.push_back({r, c});
    }
    return cells;
}

bool Player::hasJobAt(int r, int c) const{
    for (const BuildJob& job : jobs)
        if (job.cell.first == r && job.cell.second == c) return true;
    return false;
}

bool Player::update(int tick, BuildJob& done){
    bool moved = false;
    bool finished = false;
    if (!jobs.empty()) {
        const pair<int, int> site = jobs.front().cell;
        if (getPos() != site) {
            if (flight.empty()) { // new job: plan the whole flight once
                flight = planFlight(getPos(), site);
                flightIdx = 0;
            }
            if (tick % getSpeed() == 0 && flightIdx < (int)flight.size()) {
                trail.push_front(getPos());
                if ((int)trail.size() > PLAYER_TRAIL) trail.pop_back();
                move(flight[flightIdx].first - x, flight[flightIdx].second - y);
                flightIdx++;
                moved = true;
            }
        } else if (++buildProgress >= BUILD_TICKS) {
            done = jobs.front();
            jobs.pop_front();
            flight.clear();
            flightIdx = 0;
            buildProgress = 0;
            finished = true;
        }
    }
    // The trail fades away while the player is not flying
    if (!moved && !trail.empty()) trail.pop_back();
    return finished;
}

Enemy::Enemy(int health, int r, int c, int speed, int reward, int spawn): Character(health, r, c, speed){
    this->reward = reward;
    this->spawn = spawn;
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

Item::Item(string name, int r, int c, int attackDist){
    this->name = name;
    this->x = r;
    this->y = c;
    this->attackDist = attackDist;
}

// Manhattan distance from the item to the enemy
int Item::distTo(const Enemy& target) const{
    return abs(x - target.getPos().first) + abs(y - target.getPos().second);
}

bool Item::inRange(const Enemy& target) const{
    return distTo(target) <= attackDist;
}

vector<int> Item::act(vector<Enemy>& enemies){
    vector<int> hit;
    for (int j = 0; j < (int)enemies.size(); j++)
        if (attack(enemies[j])) hit.push_back(j);
    return hit;
}

Turret::Turret(string name, int r, int c, int attackDist, int damage, int attackCoolDown)
    : Item(name, r, c, attackDist), damage(damage), attackCoolDown(max(1, attackCoolDown)) {}

bool Turret::attack(Enemy& target) const{
    if (!inRange(target)) return false;
    target.hurt(damage);
    return true;
}

vector<int> Turret::pickTargets(const vector<Enemy>& enemies) const{
    vector<int> targets;
    for (int j = 0; j < (int)enemies.size(); j++)
        if (inRange(enemies[j])) targets.push_back(j);
    return targets;
}

// Wait out the cooldown, then fire one volley at pickTargets().
// The cooldown only restarts when something was actually hit,
// so a turret with no enemy in range is ready the moment one walks in.
vector<int> Turret::act(vector<Enemy>& enemies){
    if (coolDownLeft > 0) {
        coolDownLeft--;
        return {};
    }
    vector<int> targets = pickTargets(enemies);
    for (int j : targets) attack(enemies[j]);
    if (!targets.empty()) coolDownLeft = attackCoolDown - 1;
    return targets;
}

vector<int> Sniper::pickTargets(const vector<Enemy>& enemies) const{
    int best = -1;
    for (int j = 0; j < (int)enemies.size(); j++) {
        if (!inRange(enemies[j])) continue;
        if (best < 0 || enemies[j].getHealth() > enemies[best].getHealth() ||
            (enemies[j].getHealth() == enemies[best].getHealth() && distTo(enemies[j]) < distTo(enemies[best])))
            best = j;
    }
    if (best < 0) return {};
    return {best};
}

LMG::LMG(string name, int r, int c, int attackDist, int damage, int attackCoolDown, int bullets)
    : Turret(name, r, c, attackDist, damage, attackCoolDown), bullets(max(1, bullets)) {}

vector<int> LMG::pickTargets(const vector<Enemy>& enemies) const{
    // {distance, index}: sorting the pairs puts the closest enemies first
    vector<pair<int, int>> inRangeByDist;
    for (int j = 0; j < (int)enemies.size(); j++)
        if (inRange(enemies[j])) inRangeByDist.push_back({distTo(enemies[j]), j});
    if (inRangeByDist.empty()) return {};
    sort(inRangeByDist.begin(), inRangeByDist.end());

    vector<int> targets;
    for (int b = 0; b < bullets; b++)
        targets.push_back(inRangeByDist[b % inRangeByDist.size()].second);
    return targets;
}

// Slow the target if it is in range. Returns true if it was slowed.
bool Chain::attack(Enemy& target) const{
    if (abs(x - target.getPos().first) + abs(y - target.getPos().second) > attackDist) return false;
    target.slow(slowAmount);
    return true;
}

// Slow and shock the target if it is in range. Returns true if it was hit.
bool ElectricFence::attack(Enemy& target) const{
    if (!inRange(target)) return false;
    target.slow(slowAmount);
    target.hurt(damage);
    return true;
}

// GAME_
Game::Game(int n, int m, int money, bool infinite) : player(0, 0) {
    this->infinite = infinite;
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
    parent.assign(n, vector<pair<int, int>>(m, {-1, -1}));
    origin = {-1, -1};
    shiftStepsLeft = 0;
    if (n < 3 || m < 3) return; // too small for any passage

    static mt19937 rng(random_device{}());

    const int dr[4] = {-2, 2, 0, 0};
    const int dc[4] = {0, 0, -2, 2};

    // Iterative randomized DFS (explicit stack avoids recursion depth limits).
    // The DFS tree is exactly the maze, so it also becomes the Origin Shift tree:
    // every cell points back to the cell it was carved from, and the start is the origin.
    stack<pair<int, int>> st;
    maze[1][1] = SPACE;
    origin = {1, 1};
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
        parent[nr][nc] = {r, c};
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
    player = Player(cr, cc); // the builder starts on the core

    // Spawns: the four corner cells (the "tips") of the maze.
    spawns = {{1, 1}, {1, m - 2}, {n - 2, 1}, {n - 2, m - 2}};
    for (auto [r, c] : spawns)
        maze[r][c] = SPAWN;
}


// True if an enemy is standing on (r, c)
bool Game::enemyAt(int r, int c) const{
    for (const Enemy& e : enemies)
        if (e.getPos().first == r && e.getPos().second == c) return true;
    return false;
}

// True if the slot (r, c) between two cells may be (or already is) an open passage.
// Turrets and chains are never removed, and a wall the player is about to build on is kept.
bool Game::canOpen(int r, int c) const{
    if (maze[r][c] == SPACE) return true;
    return maze[r][c] == WALL && !player.hasJobAt(r, c);
}

// Shifts the maze with the "Origin Shift" algorithm.
// The maze is a tree: every cell points to a parent cell next to it, and the passages
// are exactly the links between a cell and its parent. One cell, the origin, has no parent.
// One Origin Shift step moves the origin to a random neighbour N:
//   - the old origin now points to N        -> the wall between them is knocked down
//   - N's link to its old parent is dropped -> that passage is walled up
//   - N becomes the new origin
// After every step the passages still form a tree that covers every cell, so the maze
// stays a perfect maze and every spawn (and every enemy) can still reach the core.
//
// shiftMaze() only starts a shift: loop() then plays one step every ORIGIN_SHIFT_DELAY
// ticks, so the origin can be seen walking through the maze and rewiring it.
// Every shift starts from a maze cell next to a random enemy
// (or from a random cell when there are no enemies).
void Game::shiftMaze(){
    if (origin.first < 0) return; // no maze yet
    static mt19937 rng(random_device{}());

    // Maze cells sit on odd coordinates 1, 3, ..., up to n - 2 (and m - 2)
    int r = 2 * uniform_int_distribution<int>(0, (n - 3) / 2)(rng) + 1;
    int c = 2 * uniform_int_distribution<int>(0, (m - 3) / 2)(rng) + 1;

    if (!enemies.empty()) {
        const Enemy& e = enemies[uniform_int_distribution<int>(0, (int)enemies.size() - 1)(rng)];
        // The enemy's own cell: if it stands in a passage (an even coordinate),
        // snap to the cell just before it
        int er = e.getPos().first, ec = e.getPos().second;
        if (er % 2 == 0) er--;
        if (ec % 2 == 0) ec--;

        // A neighbouring cell of the enemy's cell, picked at random
        const int stepR[4] = {-2, 2, 0, 0};
        const int stepC[4] = {0, 0, -2, 2};
        vector<pair<int, int>> next;
        for (int d = 0; d < 4; d++) {
            const int nr = er + stepR[d], nc = ec + stepC[d];
            if (nr > 0 && nr < n - 1 && nc > 0 && nc < m - 1 && maze[nr][nc] == SPACE) next.push_back({nr, nc});
        }
        if (next.empty()) next.push_back({er, ec}); // tiny maze: start on the enemy itself
        const pair<int, int> pick = next[uniform_int_distribution<int>(0, (int)next.size() - 1)(rng)];
        r = pick.first;
        c = pick.second;
    }
    rerootAt({r, c});

    shiftStepsLeft = ORIGIN_SHIFT_STEPS;
}

// Makes `cell` the new origin without changing any wall: walks the parent chain
// from `cell` up to the old origin and reverses every link on the way.
// The passages stay exactly the same, so the maze is untouched.
void Game::rerootAt(pair<int, int> cell){
    pair<int, int> prev = {-1, -1}; // what the current cell will point to
    pair<int, int> cur = cell;
    while (cur.first >= 0) {        // stops after the old origin (its parent is {-1, -1})
        const pair<int, int> next = parent[cur.first][cur.second];
        parent[cur.first][cur.second] = prev;
        prev = cur;
        cur = next;
    }
    origin = cell;
}

// One Origin Shift step. Returns false if the origin couldn't move this time
// (every move would open a turret / chain or close a passage with an enemy in it).
bool Game::originShiftStep(){
    static mt19937 rng(random_device{}());

    const int stepR[4] = {-2, 2, 0, 0};
    const int stepC[4] = {0, 0, -2, 2};
    // Initially at (1, 1)
    const int r = origin.first;
    const int c = origin.second;

    // Neighbouring cells the origin may move to
    vector<pair<int, int>> options;
    for (int d = 0; d < 4; d++) {
        const int nr = r + stepR[d], nc = c + stepC[d];

        if (nr <= 0 || nr >= n - 1 || nc <= 0 || nc >= m - 1) continue;
        if (!canOpen(r + stepR[d] / 2, c + stepC[d] / 2)) continue;

        // The passage N -> its old parent will close: never shut an enemy into a wall
        const pair<int, int> p = parent[nr][nc];
        if (p != origin) {
            const int wr = (nr + p.first) / 2, wc = (nc + p.second) / 2;
            if (maze[wr][wc] == SPACE && enemyAt(wr, wc)) continue;
        }
        options.push_back({nr, nc});
    }
    if (options.empty()) return false;

    const pair<int, int> next = options[uniform_int_distribution<int>(0, (int)options.size() - 1)(rng)];
    const int nr = next.first, nc = next.second;

    // Old origin -> next: open the wall between them
    const int openR = (r + nr) / 2, openC = (c + nc) / 2;
    if (maze[openR][openC] == WALL) {
        maze[openR][openC] = SPACE;
        animateShift({openR, openC}, true);
    }

    // next -> its old parent: close that passage (the core room's floor always stays open)
    const pair<int, int> p = parent[nr][nc];
    if (p != origin) {
        const int closeR = (nr + p.first) / 2, closeC = (nc + p.second) / 2;
        if (maze[closeR][closeC] == SPACE) {
            maze[closeR][closeC] = WALL;
            animateShift({closeR, closeC}, false);
        }
    }

    parent[r][c] = next;
    parent[nr][nc] = {-1, -1};
    origin = next;
    return true;
}

void Game::spawnEnemy(){
    static mt19937 rng(random_device{}());
    uniform_int_distribution<int> pick(0, levelSpawnPoints());  // inclusive: 0, 1, 2 or 3
    int idx = pick(rng);
    int r = spawns[idx].first;
    int c = spawns[idx].second;
    Enemy enemy(levelHealth(), r, c, levelSpeed(), levelReward(), idx);
    enemy.setId(nextEnemyId++);
    this->enemies.push_back(enemy);
}

// Levels past the story table (only reached in infinity mode), 0 inside the story levels
int extraLevels(int level){
    return max(0, level - 2);
}

int Game::levelSpawnPoints() const{
    return level < 3 ? LEVEL_SPAWN_POINT[level] : 3;
}

int Game::levelEnemyCount() const{
    if (level < 3) return LEVEL_ENEMIES_COUNT[level];
    return LEVEL_ENEMIES_COUNT[2] + INFINITY_EXTRA_ENEMIES * extraLevels(level);
}

int Game::levelSpeed() const{
    return level < 3 ? LEVEL_SPEED[level] : INFINITY_MIN_SPEED;
}

// Health grows by INFINITY_HEALTH_GROWTH percent per level past the story
int Game::levelHealth() const{
    if (level < 3) return LEVEL_HEALTH[level];
    long long health = LEVEL_HEALTH[2];
    for (int k = 0; k < extraLevels(level) && health < INT_MAX / 2; k++)
        health = health * (100 + INFINITY_HEALTH_GROWTH) / 100;
    return (int)min<long long>(health, INT_MAX / 2);
}

int Game::levelSpawnRate() const{
    return max(INFINITY_MIN_SPAWN_RATE, LEVEL_SPAWN_RATE - 2 * extraLevels(level));
}

// Tougher enemies are worth more, so the player can keep building
int Game::levelReward() const{
    return 1 + extraLevels(level) / 2;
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


// Every spawn point is kept clear of items in a square of SPAWN_SAFE_RADIUS around it
bool Game::nearSpawn(int r, int c) const{
    for (const pair<int, int>& s : spawns)
        if (abs(r - s.first) <= SPAWN_SAFE_RADIUS && abs(c - s.second) <= SPAWN_SAFE_RADIUS)
            return true;
    return false;
}

// Turrets and chains can only be built on wall blocks away from the spawn points
bool Game::canBuildAt(int r, int c) const{
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    return maze[r][c] == WALL && !nearSpawn(r, c);
}

// Put a turret or chain on a wall block, without charging for it.
bool Game::buildAt(int kind, int r, int c){
    if (!canBuildAt(r, c)) return false;
    if (kind == TURRET) {
        maze[r][c] = TURRET;
        items.push_back(make_shared<Turret>(itemType[0], r, c, TURRET_RANGE, TURRET_DAMAGE, TURRET_COOLDOWN)); // Polymorphism
        return true;
    }
    if (kind == CHAIN) {
        maze[r][c] = CHAIN;
        items.push_back(make_shared<Chain>(itemType[1], r, c, CHAIN_RANGE, CHAIN_SLOW)); // Polymorphism
        return true;
    }
    return false;
}

// OLD: Build a turret right away (no builder)
bool Game::placeTurret(int r, int c){
    if (!canAfford(TURRET) || !hasItemRoom() || !buildAt(TURRET, r, c)) return false;
    money -= TURRET_COST;
    return true;
}

// OLD: Build a chain right away (no builder)
bool Game::placeChain(int r, int c){
    if (!canAfford(CHAIN) || !hasItemRoom() || !buildAt(CHAIN, r, c)) return false;
    money -= CHAIN_COST;
    return true;
}

// Queue a build for the player. The money is taken now, so the player can't
// queue more than it can pay for; it is refunded if the build fails later.
bool Game::orderBuild(int kind, int r, int c){
    if (kind != TURRET && kind != CHAIN) return false;
    if (!canBuildAt(r, c) || player.hasJobAt(r, c) || !canAfford(kind) || !hasItemRoom()) return false;
    money -= costOf(kind);
    BuildJob job;
    job.kind = kind;
    job.cell = {r, c};
    player.order(job);
    return true;
}

// Expand the item cap by ITEM_CAP_STEP slots. The fee grows with every expansion
// (10, 20, ..., 100) and the cap can be expanded ITEM_CAP_MAX_EXPANSIONS times.
bool Game::expandCap(){
    if (!canExpandCap()) return false;
    money -= capExpandCost();
    capExpansions++;
    return true;
}

// Break a built turret or chain: it is removed at once, its cell turns back into
// a plain wall (which can be built on again) and BREAK_REFUND_PERCENT of its cost is refunded.
bool Game::breakItem(int r, int c){
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    const int kind = maze[r][c];
    if (kind != TURRET && kind != CHAIN) return false;

    const pair<int, int> cell = {r, c};
    for (int i = 0; i < (int)items.size(); i++){
        if (items[i]->getPos() == cell){
            items.erase(items.begin() + i);
            break;
        }
    }
    // A broken chain stops glowing right away; turret shots fade out on their own
    for (int i = 0; i < (int)slows.size(); ){
        if (slows[i].from == cell) slows.erase(slows.begin() + i);
        else i++;
    }

    maze[r][c] = WALL;
    moveCooldowns.erase(cell); // a new item built here starts free to move
    money += refundOf(kind);
    return true;
}

// Move a turret or chain to another wall block. It keeps its upgrade and cooldown and
// costs nothing: the old cell turns back into a plain wall, the new one takes the item.
// Moving starts the item's own MOVE_COOLDOWN, during which that item can't be moved again.
bool Game::moveItem(int fromR, int fromC, int toR, int toC){
    if (getMoveCooldown(fromR, fromC) > 0) return false;
    if (fromR < 0 || fromR >= n || fromC < 0 || fromC >= m) return false;
    const int kind = maze[fromR][fromC];
    if (kind != TURRET && kind != CHAIN) return false;
    if (!canBuildAt(toR, toC) || player.hasJobAt(toR, toC)) return false;

    const pair<int, int> from = {fromR, fromC};
    for (int i = 0; i < (int)items.size(); i++){
        if (items[i]->getPos() == from){
            // A new object: snapshots still holding the old one are untouched
            shared_ptr<Item> moved = items[i]->clone();
            moved->setPos(toR, toC);
            items[i] = moved;
            break;
        }
    }
    // The chain's glow stays behind with the old cell otherwise
    for (int i = 0; i < (int)slows.size(); ){
        if (slows[i].from == from) slows.erase(slows.begin() + i);
        else i++;
    }
    maze[fromR][fromC] = WALL;
    maze[toR][toC] = kind;
    moveCooldowns.erase(from);
    moveCooldowns[{toR, toC}] = MOVE_COOLDOWN; // the cooldown travels with the item
    return true;
}

int Game::getMoveCooldown(int r, int c) const{
    auto it = moveCooldowns.find({r, c});
    return it == moveCooldowns.end() ? 0 : it->second;
}

const Item* Game::itemAt(int r, int c) const{
    const pair<int, int> cell = {r, c};
    for (const shared_ptr<Item>& item : items)
        if (item->getPos() == cell) return item.get();
    return nullptr;
}

int Game::upgradeCostOf(int upgrade) const{
    if (upgrade == UPGRADE_SNIPER) return SNIPER_COST;
    if (upgrade == UPGRADE_LMG) return LMG_COST;
    if (upgrade == UPGRADE_FENCE) return FENCE_COST;
    return 0;
}

// A plain turret or a plain chain stands on (r, c): each item can be upgraded once
bool Game::canUpgrade(int r, int c) const{
    if (r < 0 || r >= n || c < 0 || c >= m) return false;
    if (maze[r][c] != TURRET && maze[r][c] != CHAIN) return false;
    const Item* item = itemAt(r, c);
    return item != nullptr && (item->getName() == itemType[0] || item->getName() == itemType[1]);
}

// Turrets upgrade to Sniper / LMG, chains to Electric Fence
bool Game::canUpgradeTo(int r, int c, int upgrade) const{
    if (!canUpgrade(r, c)) return false;
    if (maze[r][c] == TURRET) return upgrade == UPGRADE_SNIPER || upgrade == UPGRADE_LMG;
    return upgrade == UPGRADE_FENCE;
}

// Replace a plain turret / chain with its upgrade. The maze cell keeps its kind (TURRET or
// CHAIN, so pathing / breaking work unchanged); only the item object changes.
bool Game::upgradeItem(int r, int c, int upgrade){
    if (!canUpgradeTo(r, c, upgrade)) return false;
    const int cost = upgradeCostOf(upgrade);
    if (money < cost) return false;

    shared_ptr<Item> upgraded;
    if (upgrade == UPGRADE_SNIPER)
        upgraded = make_shared<Sniper>(itemType[2], r, c, SNIPER_RANGE, SNIPER_DAMAGE, SNIPER_COOLDOWN);
    else if (upgrade == UPGRADE_LMG)
        upgraded = make_shared<LMG>(itemType[3], r, c, LMG_RANGE, LMG_DAMAGE, LMG_COOLDOWN, LMG_BULLETS);
    else
        upgraded = make_shared<ElectricFence>(itemType[4], r, c, FENCE_RANGE, FENCE_SLOW, FENCE_DAMAGE);

    const pair<int, int> cell = {r, c};
    for (int i = 0; i < (int)items.size(); i++){
        if (items[i]->getPos() == cell){
            items[i] = upgraded; // a new object: snapshots still holding the old one are untouched
            money -= cost;
            return true;
        }
    }
    return false;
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

// Maze shift animation: record a passage that an Origin Shift step knocked down (opened)
// or walled up; render() draws it rising / crumbling for a few ticks.
void Game::animateShift(pair<int, int> cell, bool opened){
    shifts.push_back({cell, opened, 0});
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
    if (infinite || level < 2){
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
    // Count every item's move cooldown down, forgetting the ones that are done
    for (auto it = moveCooldowns.begin(); it != moveCooldowns.end(); ){
        if (--it->second <= 0) it = moveCooldowns.erase(it);
        else ++it;
    }
    ageAttacks();
    ageSlows();
    ageShifts();
    // Enemy spawn rate
    if (tick % levelSpawnRate() == 0 && spawnedEnemyCnt < levelEnemyCount()){
        spawnEnemy();
        spawnedEnemyCnt++;
    }

    for (int i = 0; i < (int)enemies.size(); i++){
        enemies[i].clearSlow(); // Reset slowness, chains re-apply it below while in range
    }
    
    for (int i = 0; i < (int)items.size(); i++){
        // Each item decides who it hits: turrets / snipers / LMGs shoot (with their
        // cooldowns and targeting), chains slow everyone in range, fences slow and shock
        vector<int> hit = items[i]->act(enemies);
        const string& name = items[i]->getName();
        const bool slows = name == itemType[1] || name == itemType[4];   // Chain, ElectricFence
        const bool damages = name != itemType[1];                        // everything but a plain chain
        for (int j : hit){
            if (slows) animateSlow(*items[i]);                  // Slowness animation
            if (damages) animateAttack(*items[i], enemies[j]);  // Attack / shock animation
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
    if (spawnedEnemyCnt >= levelEnemyCount() && enemies.empty()){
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

    // The builder flies / builds; refund the order if its wall is gone
    BuildJob done;
    if (player.update(tick, done) && !buildAt(done.kind, done.cell.first, done.cell.second))
        money += costOf(done.kind);

    // Every MAZE_SHIFT_PERIOD ticks a maze shift starts; it then plays out one
    // Origin Shift step at a time, so the origin can be watched rewiring the maze
    if (tick % MAZE_SHIFT_PERIOD == 0 && tick != 0) shiftMaze();
    if (shiftStepsLeft > 0 && tick % ORIGIN_SHIFT_DELAY == 0) {
        originShiftStep();
        shiftStepsLeft--;
    }
    tick = (tick + 1) % TICK_CYCLE;
}
