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
const string itemType[] = {"", "", "", ""};

class Character {
protected:
    string name;
    int health;
    int x;
    int y;
public:

};

class Player : public Character {
private:


public:

};

class Enemy : public Character {
public:
    Enemy(int r, int c);
    void move(int dr, int dc);  // move by an offset of dir
    pair<int, int> getPos() const;
    bool hurt(int damage); // 1 Alive, 0 Dead
};

Enemy::Enemy(int r, int c){
    this->x = r;
    this->y = c;
}

void Enemy::move(int dr, int dc){
    this->x += dr;
    this->y += dc;
}

pair<int, int> Enemy::getPos() const{
    return {this->x, this->y};
}

bool Enemy::hurt(int damage){
    if (this->health - damage <= 0) return false;
    this->health -= damage;
    return true;
}



class Item {
protected:
    string name;
    int x;
    int y;
    int attackDist;

public:
    Item(int r, int c);

    virtual void attack() const;

};

Item::Item(int r, int c){
    this->x = r;
    this->y = c;
}

class Turret : public Item {
private:
    int damage;


public:

    void attack(Enemy& target) const;
};

void Turret::attack(Enemy& target) const{
    if (abs(x - target.getPos().first) + abs(y - target.getPos().second) > attackDist) return;
    target.hurt(damage);
}

class Game {
private:
    const int dr[5] = {0, -1, 1, 0, 0};
    const int dc[5] = {0, 0, 0, -1, 1};
    vector<vector<int>> maze; // 0 Space, 1 Wall, 2 Core, 3 Spawn
    int n;
    int m;
    pair<int, int> core;               // centre cell of the core room
    vector<pair<int, int>> spawns;     // the four corner spawn points
    vector<Enemy> enemies;
    int tick = 0; // Game tick, use to control enemy flow
public:
    enum Cell { SPACE = 0, WALL = 1, CORE = 2, SPAWN = 3 };

    Game(int n, int m);
    void generateMaze();
    const vector<vector<int>>& getMaze() const { return maze; }
    pair<int, int> getCore() const { return core; }
    const vector<pair<int, int>>& getSpawns() const { return spawns; }
    const vector<Enemy>& getEnemies() const { return enemies; }
    void spawnEnemy();
    int enemyFindPath(const Enemy& enemy) const;

    void loop();
};

Game::Game(int n, int m){
    this->maze.resize(n);
    for (int i = 0; i < n; i++){
        maze[i].resize(m);
    }
    this->n = n;
    this->m = m;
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

void Game::spawnEnemy(){
    static mt19937 rng(random_device{}());
    static uniform_int_distribution<int> pick(0, 3);  // inclusive: 0, 1, 2 or 3
    int idx = pick(rng);
    int r = spawns[idx].first;
    int c = spawns[idx].second;
    this->enemies.push_back(Enemy(r, c));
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
// Return direction of the first step: 1: UP, 2: DOWN, 3:LEFT, 4:RIGHT
// Returns 0 if the enemy is already on the core centre or no path exists.
int Game::enemyFindPath(const Enemy& enemy) const{
    int sr = enemy.getPos().first;
    int sc = enemy.getPos().second;
    const int gr = core.first, gc = core.second;
    if (sr == gr && sc == gc) return 0;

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
            // Walk back from the goal to find the first step out of the start
            int dir = 0;
            while (r != sr || c != sc) {
                dir = parentDir[r][c];
                r -= dr[dir];
                c -= dc[dir];
            }
            return dir;
        }

        for (int d = 1; d <= 4; d++) {
            int nr = r + dr[d], nc = c + dc[d];
            if (nr < 0 || nr >= n || nc < 0 || nc >= m) continue;
            if (maze[nr][nc] == WALL || visited[nr][nc]) continue;
            int ng = cost + 1;
            if (ng < g[nr][nc]) {
                g[nr][nc] = ng;
                parentDir[nr][nc] = d;
                open.push({ng + h(nr, nc, gr, gc), ng, nr, nc});
            }
        }
    }
    return 0; // unreachable
}





// One game tick: wait a bit, spawn an enemy every few ticks,
// then move every enemy one step towards the core.
void Game::loop(){
    this_thread::sleep_for(chrono::milliseconds(100));
    if (tick % 10 == 0) spawnEnemy();
    tick = (tick + 1) % 10; // wrap around so it never overflows
    for (int i = 0; i < (int)enemies.size(); i++){
        int dir = enemyFindPath(enemies[i]);
        enemies[i].move(dr[dir], dc[dir]);
    }

    // Enemies that reached the core centre are removed
    enemies.erase(remove_if(enemies.begin(), enemies.end(), [this](const Enemy& e){
        return e.getPos() == core;
    }), enemies.end());
}



// Draw the maze with the enemies on top of it
ftxui::Element render(const Game& game) {
    using namespace ftxui;
    const auto& maze = game.getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    const auto core = game.getCore();

    // Count enemies per cell so stacked enemies can show a number
    vector<vector<int>> enemyCount(rowsN, vector<int>(colsN, 0));
    for (const auto& e : game.getEnemies())
        enemyCount[e.getPos().first][e.getPos().second]++;

    auto isWall = [&](int r, int c) {
        return r >= 0 && r < rowsN && c >= 0 && c < colsN && maze[r][c] == Game::WALL;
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

    Elements rows;
    for (int i = 0; i < rowsN; i++) {
        Elements cells;
        for (int j = 0; j < colsN; j++) {
            int cell = maze[i][j];

            // Enemies are drawn on top of whatever cell they stand on
            if (enemyCount[i][j] > 0) {
                int k = enemyCount[i][j];
                string glyph = k == 1 ? "● " : (k < 10 ? "●" + to_string(k) : "●+");
                Color bg = cell == Game::CORE ? coreBg : cell == Game::SPAWN ? spawnBg : floorBg;
                cells.push_back(text(glyph) | bold | color(enemyFg) | bgcolor(bg));
                continue;
            }

            switch (cell) {
            case Game::WALL: {
                int mask = (isWall(i - 1, j) ? 1 : 0) | (isWall(i + 1, j) ? 2 : 0) |
                           (isWall(i, j - 1) ? 4 : 0) | (isWall(i, j + 1) ? 8 : 0);
                // Second character continues the line to the right neighbour
                string glyph = wallGlyph[mask] + (mask & 8 ? "━" : " ");
                cells.push_back(text(glyph) | color(wallFg) | bgcolor(floorBg));
                break;
            }
            case Game::CORE:
                if (make_pair(i, j) == core)
                    cells.push_back(text("◆ ") | bold | color(coreFg) | bgcolor(coreBg));
                else
                    cells.push_back(text("··") | color(coreFg) | bgcolor(coreBg));
                break;
            case Game::SPAWN:
                cells.push_back(text("◎ ") | bold | color(spawnFg) | bgcolor(spawnBg));
                break;
            default:
                cells.push_back(text("  ") | bgcolor(floorBg));
            }
        }
        rows.push_back(hbox(std::move(cells)));
    }

    // Title bar doubles as a status line (it sits in the border, so it takes no extra rows)
    auto title = hbox({
        text(" MAZE ") | bold | color(Color::White),
        text("│ enemies: ") | color(Color::GrayLight),
        text(to_string(game.getEnemies().size())) | bold | color(enemyFg),
        text(" ") ,
    });
    return window(title, vbox(std::move(rows))) | color(wallFg);
}

int main() {
    using namespace ftxui;

    Game game(41, 61);
    game.generateMaze();

    // The UI draws a snapshot of the game, so it never waits on a game tick
    mutex snapshotMutex;
    shared_ptr<const Game> snapshot = make_shared<Game>(game);

    // Fullscreen interactive screen: redraws at the right size whenever the terminal is resized
    auto screen = ScreenInteractive::Fullscreen();

    auto ui = Renderer([&] {
        shared_ptr<const Game> current;
        {
            lock_guard<mutex> lock(snapshotMutex);
            current = snapshot;
        }
        return vbox({
            render(*current) | center,
            text("q: quit") | dim | center,
        }) | center;
    });

    // Press q or Esc to quit (Ctrl+C also works)
    ui = CatchEvent(ui, [&](Event e) {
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
