// Shifting Maze: a raylib front end for the game in game.h.
// The game runs on its own thread (Game::loop() waits 100 ms per tick) and publishes a
// snapshot after every tick; the window draws the newest snapshot at 60 FPS and tweens
// between ticks (see Scene in render.h). Input never touches the game directly: it queues
// orders that the game thread applies at the start of its next tick.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "raylib.h"
#include "raymath.h"
#include "game.h"
#include "render.h"

using namespace std;

const int MAZE_ROWS = 41;
const int MAZE_COLS = 41;
const int START_MONEY = 30;

// SESSION_
// One upgrade request from the UI, applied by the game thread
struct UpgradeOrder {
    pair<int, int> cell;
    int upgrade; // Game::UPGRADE_SNIPER, UPGRADE_LMG or UPGRADE_FENCE
};

// One move request (an item dragged to another wall), applied by the game thread
struct MoveOrder {
    pair<int, int> from;
    pair<int, int> to;
};

// A running game: owns the Game and the thread that ticks it.
// Only the game thread changes the Game; the UI reads snapshots and queues orders.
class GameSession {
public:
    explicit GameSession(bool infinite) : game(MAZE_ROWS, MAZE_COLS, START_MONEY, infinite) {
        game.generateMaze();
        snapshot = make_shared<Game>(game);
        worker = thread(&GameSession::run, this);
    }
    ~GameSession() { stop(); }
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;

    shared_ptr<const Game> latest() {
        lock_guard<mutex> lock(m);
        return snapshot;
    }
    // orderBuild / breakItem / upgradeItem re-check money and the cell on the game thread,
    // so stale or repeated clicks can't overspend or refund twice
    void orderBuild(int kind, pair<int, int> cell) {
        lock_guard<mutex> lock(m);
        BuildJob job;
        job.kind = kind;
        job.cell = cell;
        pendingOrders.push_back(job);
    }
    void orderBreak(pair<int, int> cell) {
        lock_guard<mutex> lock(m);
        pendingBreaks.push_back(cell);
    }
    void orderUpgrade(pair<int, int> cell, int upgrade) {
        lock_guard<mutex> lock(m);
        pendingUpgrades.push_back({cell, upgrade});
    }
    void orderMove(pair<int, int> from, pair<int, int> to) {
        lock_guard<mutex> lock(m);
        pendingMoves.push_back({from, to});
    }
    void orderExpandCap() {
        lock_guard<mutex> lock(m);
        pendingCapExpands++;
    }
    void stop() {
        running = false;
        if (worker.joinable()) worker.join();
    }
    // The level reached (1-based); stops the game first, so reading `game` is safe
    int levelReached() {
        stop();
        return game.getLevel() + 1;
    }

private:
    Game game;
    mutex m;
    shared_ptr<const Game> snapshot;      // guarded by m
    vector<BuildJob> pendingOrders;       // guarded by m
    vector<pair<int, int>> pendingBreaks; // guarded by m
    vector<UpgradeOrder> pendingUpgrades; // guarded by m
    vector<MoveOrder> pendingMoves;       // guarded by m
    int pendingCapExpands = 0;            // guarded by m
    atomic<bool> running{true};
    thread worker;

    // Game thread: apply the queued orders, run a tick, publish a new snapshot
    void run() {
        while (running) {
            vector<BuildJob> orders;
            vector<pair<int, int>> breaks;
            vector<UpgradeOrder> upgrades;
            vector<MoveOrder> moves;
            int capExpands = 0;
            {
                lock_guard<mutex> lock(m);
                orders.swap(pendingOrders);
                breaks.swap(pendingBreaks);
                upgrades.swap(pendingUpgrades);
                moves.swap(pendingMoves);
                capExpands = pendingCapExpands;
                pendingCapExpands = 0;
            }
            for (int i = 0; i < capExpands; i++) game.expandCap();
            for (const UpgradeOrder& u : upgrades) game.upgradeItem(u.cell.first, u.cell.second, u.upgrade);
            for (const MoveOrder& mv : moves) game.moveItem(mv.from.first, mv.from.second, mv.to.first, mv.to.second);
            for (const pair<int, int>& cell : breaks) game.breakItem(cell.first, cell.second);
            for (const BuildJob& job : orders) game.orderBuild(job.kind, job.cell.first, job.cell.second);
            game.loop();
            shared_ptr<const Game> next = make_shared<Game>(game);
            lock_guard<mutex> lock(m);
            snapshot = next;
        }
    }
};

// HIGHSCORE_
// The best infinity-mode score (highest level reached) is kept in a text file
// in the working directory, holding a single number.
const string HIGHSCORE_FILE = "infinity_highscore.txt";

// Read the saved high score. A missing or unreadable file counts as 0 (no score yet).
int loadHighScore() {
    ifstream in(HIGHSCORE_FILE);
    int best = 0;
    if (!(in >> best) || best < 0) return 0;
    return best;
}

// Overwrite the file with a new high score. Returns false if it couldn't be written.
bool saveHighScore(int score) {
    ofstream out(HIGHSCORE_FILE);
    if (!out) return false;
    out << score << '\n';
    return (bool)out;
}

// INPUT_
// The mouse for one frame. A click is handed to the first widget that takes it,
// and `blocked` hides the mouse from everything under an open dialog.
struct Pointer {
    Vector2 pos = {0, 0};
    bool left = false;  // left button went down this frame
    bool right = false; // right button went down this frame
    bool leftUp = false; // left button was let go this frame
    bool blocked = false;
    bool hand = false;  // something clickable is under the mouse: show the hand cursor

    bool over(Rectangle r) const { return !blocked && CheckCollisionPointRec(pos, r); }
    bool clicked(Rectangle r) {
        if (!left || !over(r)) return false;
        left = false;
        return true;
    }
};

Pointer readPointer() {
    Pointer p;
    p.pos = GetMousePosition();
    p.left = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    p.right = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    p.leftUp = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    return p;
}

// Eases from 0 to 1 while a widget is hovered / selected, and back
struct HoverAnim {
    float v = 0.0f;
    void step(bool on, float dt) { v += ((on ? 1.0f : 0.0f) - v) * min(1.0f, dt * 14.0f); }
};

// Which build tool is active: at most one of the three
struct Modes {
    bool turret = false;
    bool chain = false;
    bool breaking = false;
    bool any() const { return turret || chain || breaking; }
    void clear() { turret = chain = breaking = false; }
    void toggle(bool& mode) {
        const bool on = !mode;
        clear();
        mode = on;
    }
};

// WIDGETS_
void drawKeyBadge(Vector2 topRight, const string& key, float alpha) {
    const Rectangle r = {topRight.x - 22, topRight.y, 22, 20};
    DrawRectangleRounded(r, 0.4f, 6, fade(theme::bg0, 0.7f * alpha));
    DrawRectangleRoundedLinesEx(r, 0.4f, 6, 1.0f, fade(theme::textLo, alpha));
    drawTextCentered(key, {r.x + r.width / 2, r.y + r.height / 2}, 14, fade(theme::textMid, alpha));
}

// A build tool button: icon, name, price and a one-line hint. It lights up in the tool's
// colour while active, and greys out with a red price when the player can't afford it.
// Returns true when clicked.
// `lockedHint` says why the button is greyed out (no money, item cap reached).
bool buildButton(Rectangle r, int kind, const string& title, const string& hint, int cost, bool active,
                 bool affordable, const string& lockedHint, const string& key, HoverAnim& anim, Pointer& ptr,
                 float dt, float time) {
    const bool hovered = ptr.over(r);
    anim.step(hovered || active, dt);
    if (hovered) ptr.hand = true;
    const Color accent = kind == Game::TURRET ? theme::orange : kind == Game::CHAIN ? theme::cyan : theme::red;
    const float a = affordable || active ? 1.0f : 0.45f;

    Color fill = mix(theme::panel, accent, 0.06f + 0.10f * anim.v);
    if (active) fill = mix(theme::panel, accent, 0.26f);
    const Color edge = active ? accent : mix(theme::panelEdge, accent, 0.6f * anim.v);
    if (active) drawGlow({r.x + r.width / 2, r.y + r.height / 2}, r.width * 0.6f, accent, 0.18f);
    drawPanel(r, fill, edge, 12);
    if (active) DrawRectangleRounded({r.x + 6, r.y + 12, 4, r.height - 24}, 1.0f, 4, accent);

    const Vector2 iconC = {r.x + 40, r.y + r.height / 2};
    DrawCircleV(iconC, 26, fade(theme::bg0, 0.6f));
    if (kind == Game::TURRET) drawTurretIcon(iconC, 44, itemType[0], active ? time * 90.0f : -90.0f, 0.0f, a);
    else if (kind == Game::CHAIN) drawChainIcon(iconC, 44, itemType[1], time, (int)(time * 10), a);
    else drawBreakIcon(iconC, 44, fade(accent, a));

    // While idle, the hint line says in a few words what the item does
    string idleHint = "click a wall";
    if (kind == -1) idleHint = "refund " + to_string(BREAK_REFUND_PERCENT) + "%";
    else if (kind == Game::TURRET) idleHint = "shoots enemies in range";
    else if (kind == Game::CHAIN) idleHint = "slows enemies in range";

    drawText(title, {r.x + 76, r.y + 13}, 21, fade(theme::textHi, a));
    drawText(active ? hint : (affordable ? idleHint : lockedHint),
             {r.x + 76, r.y + 39}, 15, active ? accent : fade(affordable ? theme::textLo : theme::red, a), false);
    if (cost > 0) drawTextRight("$" + to_string(cost), {r.x + r.width - 14, r.y + 36}, 22,
                                affordable ? theme::gold : fade(theme::red, 0.9f));
    drawKeyBadge({r.x + r.width - 10, r.y + 9}, key, a);
    return ptr.clicked(r);
}

// Tooltip shown while a Turret / Chain build button is hovered: what the item does,
// its stats and what it can be upgraded to. It is drawn to the left of `anchor`
// (the button), over the edge of the board.
void drawItemTooltip(Rectangle anchor, int kind) {
    const bool turret = kind == Game::TURRET;
    const Color accent = turret ? theme::orange : theme::cyan;
    const string title = turret ? "TURRET" : "CHAIN";
    vector<string> lines;
    if (turret) {
        lines.push_back("Built on a wall, it shoots every");
        lines.push_back("enemy in range at the same time.");
        lines.push_back("");
        lines.push_back("range " + to_string(TURRET_RANGE) + "  |  damage " + to_string(TURRET_DAMAGE) +
                        "  |  reload " + to_string(TURRET_COOLDOWN) + " tick");
        lines.push_back("");
        lines.push_back("Upgrades: Sniper (long range, big");
        lines.push_back("hits) or LMG (fast bursts).");
    } else {
        lines.push_back("Built on a wall, it slows every");
        lines.push_back("enemy in range. Deals no damage,");
        lines.push_back("so pair it with turrets.");
        lines.push_back("");
        lines.push_back("range " + to_string(CHAIN_RANGE) + "  |  slow " + to_string(CHAIN_SLOW));
        lines.push_back("");
        lines.push_back("Upgrade: Electric Fence (stronger");
        lines.push_back("slow + shocks enemies).");
    }

    const float pad = 14;
    const float lineH = 19;
    float w = measureText(title, 20).x;
    for (const string& line : lines) w = max(w, measureText(line, 15, false).x);
    w += 2 * pad;
    const float h = pad + 26 + lines.size() * lineH + pad - 4;
    const Rectangle box = {anchor.x - w - 12, anchor.y, w, h};
    drawPanel(box, {22, 24, 44, 245}, fade(accent, 0.7f), 12);
    drawText(title, {box.x + pad, box.y + pad - 2}, 20, accent);
    float y = box.y + pad + 26;
    for (const string& line : lines) {
        drawText(line, {box.x + pad, y}, 15, theme::textMid, false);
        y += lineH;
    }
}

// A plain text button (dialog cancel, game over "menu")
bool textButton(Rectangle r, const string& label, Color accent, HoverAnim& anim, Pointer& ptr, float dt) {
    const bool hovered = ptr.over(r);
    anim.step(hovered, dt);
    if (hovered) ptr.hand = true;
    drawPanel(r, mix(theme::panel, accent, 0.08f + 0.22f * anim.v), mix(theme::panelEdge, accent, anim.v), 10);
    drawTextCentered(label, {r.x + r.width / 2, r.y + r.height / 2}, 19, mix(theme::textMid, theme::textHi, anim.v));
    return ptr.clicked(r);
}

void drawLabel(const string& s, Vector2 at) {
    drawText(s, at, 13, theme::textLo);
}

// GAMEUI_
// What the status line under the build buttons says, most important first
struct StatusLine {
    string text;
    Color color;
};

// Time left on an item's move cooldown, e.g. "3.2s"
string moveWait(const Game& g, pair<int, int> cell) {
    const int tenths = g.getMoveCooldown(cell.first, cell.second); // one tick is 100 ms
    return to_string(tenths / 10) + "." + to_string(tenths % 10) + "s";
}

StatusLine statusFor(const Game& g, const Modes& modes, const BuildPreview& preview) {
    if (g.isWon()) return {"VICTORY - all levels cleared!", theme::green};
    if (g.isGameOver()) return {"GAME OVER - the core fell", theme::red};
    if (preview.moving.first >= 0) {
        if (g.getMoveCooldown(preview.moving.first, preview.moving.second) > 0)
            return {"Item recharging - " + moveWait(g, preview.moving), theme::red};
        if (preview.cell.first < 0 || preview.cell == preview.moving) return {"Drag onto a wall to move (free)", theme::blueprint};
        if (g.nearSpawn(preview.cell.first, preview.cell.second)) return {"Too close to a spawn!", theme::red};
        if (!preview.buildable) return {"Can only move onto a wall", theme::red};
        return {"Release to move here - free", theme::blueprint};
    }
    if (preview.kind != Game::SPACE && !g.hasItemRoom()) return {"Item cap reached - expand it [4]", theme::red};
    if (preview.kind != Game::SPACE && !preview.affordable) return {"Not enough money!", theme::red};
    if (preview.kind != Game::SPACE && preview.cell.first >= 0 && g.nearSpawn(preview.cell.first, preview.cell.second))
        return {"Too close to a spawn!", theme::red};
    if (modes.breaking) {
        int refund = 0;
        if (preview.cell.first >= 0) refund = g.refundOf(g.getMaze()[preview.cell.first][preview.cell.second]);
        if (refund > 0) return {"Break for +$" + to_string(refund), theme::gold};
        return {"Click an item to break it", {255, 130, 130, 255}};
    }
    if (modes.turret) return {"Placing turrets - click walls", theme::orange};
    if (modes.chain) return {"Placing chains - click walls", theme::cyan};
    if (preview.cell.first >= 0 && g.getMoveCooldown(preview.cell.first, preview.cell.second) > 0)
        return {"This item can move in " + moveWait(g, preview.cell), theme::textLo};
    return {"Pick a tool, click an item to upgrade, or drag it to move", theme::textLo};
}

void drawTopBar(Rectangle bar, const Game& g, float time) {
    // Logo: a small spinning gem, the name and the mode
    const Vector2 gem = {bar.x + 22, bar.y + bar.height / 2};
    drawGlow(gem, 30, theme::gold, 0.35f);
    DrawPoly(gem, 4, 13, time * 35.0f, theme::gold);
    DrawPoly(gem, 4, 6, -time * 50.0f, fade(WHITE, 0.9f));
    drawText("SHIFTING", {bar.x + 46, bar.y + bar.height / 2 - 15}, 28, theme::textHi);
    const float w = measureText("SHIFTING ", 28).x;
    drawText("MAZE", {bar.x + 46 + w, bar.y + bar.height / 2 - 15}, 28, theme::gold);
    const float x0 = bar.x + 46 + w + measureText("MAZE", 28).x + 16;
    const Color modeCol = g.isInfinite() ? theme::magenta : theme::blueprint;
    const string mode = g.isInfinite() ? "INFINITY" : "STORY";
    const float mw = measureText(mode, 14).x + 20;
    const Rectangle chip = {x0, bar.y + bar.height / 2 - 12, mw, 24};
    DrawRectangleRounded(chip, 1.0f, 8, fade(modeCol, 0.18f));
    DrawRectangleRoundedLinesEx(chip, 1.0f, 8, 1.0f, fade(modeCol, 0.7f));
    drawTextCentered(mode, {chip.x + chip.width / 2, chip.y + chip.height / 2}, 14, modeCol);

    // Right side: a blinking warning while the maze rewires itself
    if (g.isShifting()) {
        const float blink = 0.55f + 0.45f * sinf(time * 10.0f);
        const string s = "MAZE SHIFTING";
        const float sw = measureText(s, 17).x + 40;
        const Rectangle r = {bar.x + bar.width - sw, bar.y + bar.height / 2 - 16, sw, 32};
        drawGlow({r.x + r.width / 2, r.y + r.height / 2}, sw * 0.7f, theme::magenta, 0.25f * blink);
        DrawRectangleRounded(r, 1.0f, 8, fade(theme::magenta, 0.22f * blink));
        DrawRectangleRoundedLinesEx(r, 1.0f, 8, 1.5f, fade(theme::magenta, blink));
        DrawPoly({r.x + 17, r.y + 16}, 4, 6, time * 200.0f, theme::magenta);
        drawText(s, {r.x + 29, r.y + 6}, 17, fade(WHITE, 0.6f + 0.4f * blink));
    }
}

struct PanelResult {
    bool toggleTurret = false;
    bool toggleChain = false;
    bool toggleBreak = false;
    bool expandCap = false;
};

// Item cap card: items on the map (built + queued) against the cap, and a button
// that buys ITEM_CAP_STEP more slots for a fee that grows with each purchase.
// Returns true when the expand button is clicked.
bool capCard(Rectangle r, const Game& g, HoverAnim& anim, Pointer& ptr, float dt) {
    drawPanel(r, theme::panel, theme::panelEdge);
    const int count = g.itemCount();
    const int cap = g.itemCap();
    const Color col = count >= cap ? theme::red : count * 5 >= cap * 4 ? theme::orange : theme::textHi;
    drawLabel("ITEMS", {r.x + 16, r.y + 8});
    drawText(to_string(count) + " / " + to_string(cap), {r.x + 16, r.y + 22}, 20, col);

    const Rectangle btn = {r.x + r.width - 150, r.y + 7, 140, r.height - 14};
    if (g.capMaxed()) {
        drawPanel(btn, fade(theme::bg0, 0.5f), theme::panelEdge, 10);
        drawTextCentered("MAX CAP", {btn.x + btn.width / 2, btn.y + btn.height / 2}, 16, theme::textLo);
        return false;
    }
    const bool affordable = g.canExpandCap();
    const bool hovered = ptr.over(btn);
    anim.step(hovered, dt);
    if (hovered) ptr.hand = true;
    const float a = affordable ? 1.0f : 0.45f;
    drawPanel(btn, mix(theme::panel, theme::gold, 0.06f + 0.18f * anim.v * a), mix(theme::panelEdge, theme::gold, 0.6f * anim.v * a), 10);
    drawText("+" + to_string(ITEM_CAP_STEP), {btn.x + 12, btn.y + btn.height / 2 - 10}, 18, fade(theme::textHi, a));
    drawTextRight("$" + to_string(g.capExpandCost()), {btn.x + btn.width - 34, btn.y + btn.height / 2 - 10}, 18,
                  affordable ? theme::gold : fade(theme::red, 0.9f));
    drawKeyBadge({btn.x + btn.width - 8, btn.y + btn.height / 2 - 10}, "4", a);
    return ptr.clicked(btn) && affordable;
}

// The side panel: stats, build tools, status line, the builder, and the infinity record
PanelResult drawSidePanel(Rectangle area, const Game& g, const Modes& modes, const StatusLine& status,
                          int highScore, HoverAnim* anims, Pointer& ptr, float dt, float time) {
    PanelResult res;
    float y = area.y;
    const float x = area.x;
    const float w = area.width;

    // Stats card
    const Rectangle stats = {x, y, w, 158};
    drawPanel(stats, theme::panel, theme::panelEdge);
    drawLabel("MONEY", {x + 18, y + 14});
    drawText("$" + to_string(g.getMoney()), {x + 18, y + 28}, 38, theme::gold);
    const string lvl = g.isInfinite() ? to_string(g.getLevel() + 1) : to_string(g.getLevel() + 1) + " / 3";
    drawLabel("LEVEL", {x + w * 0.52f, y + 14});
    drawText(lvl, {x + w * 0.52f, y + 30}, 24, theme::textHi);
    drawLabel("ENEMIES", {x + w * 0.76f, y + 14});
    drawText(to_string(g.getEnemies().size()), {x + w * 0.76f, y + 30}, 24, theme::green);

    const float hp = (float)g.getCoreHealth() / CORE_HEALTH;
    const Color hpCol = hp > 0.5f ? theme::gold : hp > 0.25f ? theme::orange : theme::red;
    drawLabel("CORE INTEGRITY", {x + 18, y + 90});
    drawTextRight(to_string(g.getCoreHealth()) + " / " + to_string(CORE_HEALTH), {x + w - 18, y + 86}, 17, hpCol);
    drawBar({x + 18, y + 114, w - 36, 14}, hp, hpCol, fade(theme::bg0, 0.8f));
    if (hp <= 0.25f && hp > 0.0f) // low core: the bar pulses red
        DrawRectangleRoundedLinesEx({x + 16, y + 112, w - 32, 18}, 1.0f, 8, 2.0f, fade(theme::red, 0.5f + 0.5f * sinf(time * 8.0f)));
    y += stats.height + 14;

    // Build tools
    drawLabel("BUILD", {x + 4, y});
    y += 20;
    const float bh = 60;
    const bool room = g.hasItemRoom();
    const string locked = room ? "not enough money" : "item cap reached";
    const Rectangle turretBtn = {x, y, w, bh};
    res.toggleTurret = buildButton(turretBtn, Game::TURRET, "Turret", "click walls to build", g.getTurretCost(),
                                   modes.turret, room && g.canAfford(Game::TURRET), locked, "1", anims[0], ptr, dt, time);
    y += bh + 8;
    const Rectangle chainBtn = {x, y, w, bh};
    res.toggleChain = buildButton(chainBtn, Game::CHAIN, "Chain", "click walls to build", g.getChainCost(),
                                  modes.chain, room && g.canAfford(Game::CHAIN), locked, "2", anims[1], ptr, dt, time);
    y += bh + 8;
    if (ptr.over(turretBtn)) drawItemTooltip(turretBtn, Game::TURRET);
    else if (ptr.over(chainBtn)) drawItemTooltip(chainBtn, Game::CHAIN);
    res.toggleBreak = buildButton({x, y, w, bh}, -1, "Break", "click items to remove", 0,
                                  modes.breaking, true, "", "3", anims[2], ptr, dt, time);
    y += bh + 8;
    res.expandCap = capCard({x, y, w, 48}, g, anims[3], ptr, dt);
    y += 48 + 12;

    // Status line
    const Rectangle st = {x, y, w, 38};
    DrawRectangleRounded(st, 1.0f, 8, fade(status.color, 0.10f));
    DrawRectangleRoundedLinesEx(st, 1.0f, 8, 1.0f, fade(status.color, 0.45f));
    drawTextCentered(status.text, {st.x + st.width / 2, st.y + st.height / 2}, 16, status.color);
    y += st.height + 14;

    // Builder card
    const Player& player = g.getPlayer();
    const Rectangle bc = {x, y, w, 76};
    drawPanel(bc, theme::panel, theme::panelEdge);
    const Vector2 dc = {x + 36, y + 38};
    drawGlow(dc, 34, theme::purple, 0.4f);
    DrawCircleV(dc, 15, theme::purple);
    DrawPoly(dc, 4, 13, time * 120.0f, fade(WHITE, 0.95f));
    DrawPoly(dc, 4, 7, time * 120.0f + 45.0f, {255, 240, 255, 255});
    drawLabel("BUILDER DRONE", {x + 66, y + 14});
    const auto& jobs = player.getJobs();
    string what = "idle";
    Color whatCol = theme::textMid;
    if (!jobs.empty() && player.isFlying()) {
        what = "flying to site";
        whatCol = theme::yellow;
    } else if (!jobs.empty()) {
        what = "building";
        whatCol = theme::gold;
    }
    drawText(what, {x + 66, y + 30}, 20, whatCol);
    if (!jobs.empty() && !player.isFlying())
        drawBar({x + 66, y + 56, w - 150, 8}, (float)player.getBuildProgress() / BUILD_TICKS, theme::gold, fade(theme::bg0, 0.8f));
    drawLabel("QUEUE", {x + w - 64, y + 14});
    drawText(to_string(jobs.size()), {x + w - 64, y + 30}, 24, jobs.empty() ? theme::textLo : theme::textHi);
    y += bc.height + 14;

    // Infinity record
    if (g.isInfinite()) {
        const int level = g.getLevel() + 1;
        const Rectangle ic = {x, y, w, 64};
        const bool best = level > highScore;
        drawPanel(ic, mix(theme::panel, theme::magenta, 0.08f), fade(theme::magenta, 0.5f));
        drawLabel("INFINITY RUN", {x + 18, y + 12});
        drawText("Level " + to_string(level), {x + 18, y + 28}, 22, theme::magenta);
        if (best) drawTextRight("NEW BEST!", {x + w - 18, y + 26}, 22, mix(theme::green, WHITE, 0.3f + 0.3f * sinf(time * 6.0f)));
        else drawTextRight("best: level " + to_string(highScore), {x + w - 18, y + 30}, 17, theme::textLo, false);
    }
    return res;
}

// UPGRADE_
// The upgrade dialog's state: which item it is for
struct UpgradeDialog {
    bool open = false;
    pair<int, int> cell = {-1, -1};
    bool forTurret = false;
    HoverAnim cards[2];
    HoverAnim cancel;
};

struct UpgradeChoice {
    int upgrade;
    string name;
    vector<string> stats;
};

// One upgrade card. Returns true when clicked.
bool upgradeCard(Rectangle r, const UpgradeChoice& choice, int cost, bool affordable,
                 HoverAnim& anim, Pointer& ptr, float dt, float time) {
    const bool hovered = ptr.over(r);
    anim.step(hovered && affordable, dt);
    if (hovered && affordable) ptr.hand = true;
    const bool fence = choice.upgrade == Game::UPGRADE_FENCE;
    const Color accent = fence ? theme::yellow : choice.upgrade == Game::UPGRADE_SNIPER ? theme::sniper : theme::lmg;
    const float a = affordable ? 1.0f : 0.45f;
    Rectangle rr = r;
    rr.y -= 6.0f * anim.v; // lifts when hovered
    if (anim.v > 0.01f) drawGlow({rr.x + rr.width / 2, rr.y + rr.height / 2}, rr.width * 0.75f, accent, 0.22f * anim.v);
    drawPanel(rr, mix(theme::panel, accent, 0.05f + 0.12f * anim.v), fade(mix(theme::panelEdge, accent, 0.4f + 0.6f * anim.v), a), 14);

    const Vector2 ic = {rr.x + rr.width / 2, rr.y + 56};
    DrawCircleV(ic, 40, fade(theme::bg0, 0.7f));
    drawGlow(ic, 60, accent, 0.25f * a);
    if (fence) drawChainIcon(ic, 70, itemType[4], time, (int)(time * 10), a);
    else drawTurretIcon(ic, 70, choice.upgrade == Game::UPGRADE_SNIPER ? itemType[2] : itemType[3], -90.0f + sinf(time * 1.5f) * 25.0f, 0.0f, a);

    drawTextCentered(choice.name, {ic.x, rr.y + 118}, 22, fade(accent, a));
    float ly = rr.y + 140;
    for (const string& line : choice.stats) {
        drawTextCentered(line, {ic.x, ly}, 15, fade(theme::textMid, a), false);
        ly += 19;
    }
    const Rectangle price = {rr.x + 20, rr.y + rr.height - 44, rr.width - 40, 30};
    DrawRectangleRounded(price, 1.0f, 8, fade(affordable ? theme::gold : theme::red, 0.14f));
    drawTextCentered(affordable ? "$" + to_string(cost) : "need $" + to_string(cost),
                     {price.x + price.width / 2, price.y + price.height / 2}, 18, affordable ? theme::gold : theme::red);
    return affordable && ptr.clicked(r);
}

// Draw the dialog and handle its clicks. Esc, right click, Cancel or a click outside close it.
void runUpgradeDialog(UpgradeDialog& d, const Game& g, GameSession& session, Pointer& ptr, float dt, float time) {
    const int W = GetScreenWidth();
    const int H = GetScreenHeight();
    DrawRectangle(0, 0, W, H, fade(theme::bg0, 0.6f));

    vector<UpgradeChoice> choices;
    if (d.forTurret) {
        choices.push_back({Game::UPGRADE_SNIPER, "SNIPER",
                           {"range " + to_string(SNIPER_RANGE) + "  |  damage " + to_string(SNIPER_DAMAGE),
                            "reload " + to_string(SNIPER_COOLDOWN) + " ticks", "hits the toughest", "enemy in range"}});
        choices.push_back({Game::UPGRADE_LMG, "LMG",
                           {"range " + to_string(LMG_RANGE) + "  |  damage " + to_string(LMG_DAMAGE) + " x " + to_string(LMG_BULLETS),
                            "reload " + to_string(LMG_COOLDOWN) + " tick", "sprays the closest", "enemies in range"}});
    } else {
        choices.push_back({Game::UPGRADE_FENCE, "ELECTRIC FENCE",
                           {"range " + to_string(FENCE_RANGE) + "  |  slow " + to_string(FENCE_SLOW) + " (chain " + to_string(CHAIN_SLOW) + ")",
                            "shock " + to_string(FENCE_DAMAGE) + " every tick", "slows and shocks", "every enemy in range"}});
    }

    const float cardW = 250;
    const float cardH = 270;
    const float gap = 22;
    const float dw = choices.size() * cardW + (choices.size() - 1) * gap + 64;
    const float dh = cardH + 210;
    const Rectangle box = {(W - dw) / 2, (H - dh) / 2, dw, dh};
    drawGlow({box.x + box.width / 2, box.y + box.height / 2}, dw * 0.8f, theme::gold, 0.10f);
    drawPanel(box, {22, 24, 44, 250}, fade(theme::gold, 0.6f), 18);

    drawTextCentered(d.forTurret ? "UPGRADE TURRET" : "UPGRADE CHAIN", {box.x + dw / 2, box.y + 36}, 30, theme::gold);
    drawTextCentered("at (" + to_string(d.cell.first) + ", " + to_string(d.cell.second) + ")  -  choose one, it can't be undone",
                     {box.x + dw / 2, box.y + 68}, 15, theme::textLo, false);

    for (size_t i = 0; i < choices.size(); i++) {
        const Rectangle r = {box.x + 32 + i * (cardW + gap), box.y + 96, cardW, cardH};
        const int cost = g.upgradeCostOf(choices[i].upgrade);
        if (upgradeCard(r, choices[i], cost, g.getMoney() >= cost, d.cards[i], ptr, dt, time)) {
            session.orderUpgrade(d.cell, choices[i].upgrade);
            d.open = false;
        }
    }
    const Rectangle cancel = {box.x + dw / 2 - 70, box.y + dh - 92, 140, 40};
    if (textButton(cancel, "Cancel", theme::red, d.cancel, ptr, dt)) d.open = false;
    drawTextCentered("Esc / right click / click outside: cancel", {box.x + dw / 2, box.y + dh - 30}, 14, theme::textLo, false);

    if (ptr.right || (ptr.left && !CheckCollisionPointRec(ptr.pos, box))) d.open = false;
    // The item may have been broken or upgraded since the dialog opened
    if (!g.canUpgrade(d.cell.first, d.cell.second)) d.open = false;
}

// Game over / victory card. Returns true when "Back to menu" is clicked.
bool runEndCard(const Game& g, int highScore, HoverAnim& anim, Pointer& ptr, float dt, float time, float shown) {
    const int W = GetScreenWidth();
    const int H = GetScreenHeight();
    const float a = Clamp(shown * 2.0f, 0.0f, 1.0f);
    DrawRectangle(0, 0, W, H, fade(theme::bg0, 0.55f * a));
    const bool won = g.isWon();
    const Color accent = won ? theme::green : theme::red;
    const float boxH = g.isInfinite() ? 300.0f : 250.0f; // infinity adds the record line
    const Rectangle box = {W / 2.0f - 260, H / 2.0f - boxH / 2 + (1.0f - a) * 30, 520, boxH};
    drawGlow({box.x + 260, box.y + boxH / 2}, 420, accent, 0.18f * a);
    // The fallen core sits on top of the card when the game is lost
    if (!won) drawCoreImage({box.x + 260, box.y - 70}, 190, true, fade(WHITE, a));
    drawPanel(box, fade({22, 24, 44, 250}, a), fade(accent, 0.7f * a), 18);
    drawTextCentered(won ? "VICTORY" : "CORE DESTROYED", {box.x + 260, box.y + 64}, 46, fade(accent, a));
    string sub = won ? "all three levels cleared" : "the enemies broke through";
    if (g.isInfinite()) sub = "you reached level " + to_string(g.getLevel() + 1);
    drawTextCentered(sub, {box.x + 260, box.y + 112}, 20, fade(theme::textMid, a), false);
    if (g.isInfinite()) {
        const bool best = g.getLevel() + 1 > highScore;
        drawTextCentered(best ? "NEW BEST!" : "best: level " + to_string(highScore), {box.x + 260, box.y + 150},
                         best ? 26.0f : 18.0f, fade(best ? mix(theme::green, WHITE, 0.3f + 0.3f * sinf(time * 6.0f)) : theme::textLo, a));
    }
    const Rectangle btn = {box.x + 160, box.y + boxH - 90, 200, 46};
    return textButton(btn, "Back to menu", accent, anim, ptr, dt);
}

// Screen areas of the game screen, from the window size
struct GameLayout {
    Rectangle topBar;
    Rectangle boardArea;
    Rectangle panel;
    BoardLayout board;
};

GameLayout layoutGame(int rows, int cols) {
    const float W = (float)GetScreenWidth();
    const float H = (float)GetScreenHeight();
    const float margin = 22;
    const float panelW = 320;
    const float topH = 62;
    const float hintH = 30;
    GameLayout L;
    L.topBar = {margin, 0, W - 2 * margin, topH};
    L.boardArea = {margin, topH, W - panelW - 3 * margin, H - topH - hintH};
    L.panel = {W - panelW - margin, topH + 4, panelW, H - topH - hintH};
    L.board = fitBoard(L.boardArea, rows, cols, 22);
    return L;
}

// Play one game (story or infinity) until the player goes back to the menu.
// Returns the score: the level reached (1-based). `quit` is set when the window is closed.
int runGame(bool infinite, int highScore, bool& quit) {
    GameSession session(infinite);
    Scene scene;
    Modes modes;
    UpgradeDialog dialog;
    HoverAnim panelAnims[4];
    HoverAnim endAnim;
    float endShown = 0.0f;
    // Pressing on an item starts a drag. Letting go on another wall moves it there for free;
    // letting go on the same cell (a plain click) opens the upgrade dialog instead.
    pair<int, int> dragFrom = {-1, -1};
    bool dragged = false; // the mouse has left dragFrom since the press

    while (true) {
        if (WindowShouldClose()) {
            quit = true;
            break;
        }
        const float dt = GetFrameTime();
        const double now = GetTime();
        const float time = (float)now;
        const shared_ptr<const Game> g = session.latest();
        scene.update(g, now);
        scene.step(dt);
        const auto& maze = g->getMaze();
        const int rowsN = (int)maze.size();
        const int colsN = (int)maze[0].size();
        const GameLayout L = layoutGame(rowsN, colsN);
        const bool ended = g->isGameOver() || g->isWon();
        endShown = ended ? endShown + dt : 0.0f;

        // Keyboard
        bool toMenu = false;
        if (dialog.open) {
            if (IsKeyPressed(KEY_ESCAPE)) dialog.open = false;
        } else {
            if (IsKeyPressed(KEY_ESCAPE)) {
                if (modes.any()) modes.clear();
                else toMenu = true;
            }
            if (IsKeyPressed(KEY_Q)) toMenu = true;
            if (!ended) {
                if (IsKeyPressed(KEY_ONE)) modes.toggle(modes.turret);
                if (IsKeyPressed(KEY_TWO)) modes.toggle(modes.chain);
                if (IsKeyPressed(KEY_THREE)) modes.toggle(modes.breaking);
                if (IsKeyPressed(KEY_FOUR) && g->canExpandCap()) session.orderExpandCap();
            }
        }
        if (toMenu) break;

        // Mouse on the maze (blocked while a dialog or the end card is up)
        const bool dialogWasOpen = dialog.open;
        Pointer ptr = readPointer();
        Pointer gamePtr = ptr;
        gamePtr.blocked = dialog.open || ended;
        if (gamePtr.blocked) gamePtr.left = gamePtr.right = false;

        pair<int, int> hover = {-1, -1};
        int r = -1, c = -1;
        if (!gamePtr.blocked && screenToCell(L.board, gamePtr.pos, rowsN, colsN, r, c)) hover = {r, c};

        if (gamePtr.right && modes.any()) {
            modes.clear();
            gamePtr.right = false;
        }
        if (gamePtr.left && hover.first >= 0) {
            if (modes.breaking) {
                // Break mode stays on, so the player can keep breaking items
                if (maze[r][c] == Game::TURRET || maze[r][c] == Game::CHAIN) session.orderBreak(hover);
                gamePtr.left = false;
            } else if (modes.turret || modes.chain) {
                // Placing stays on, so the player can keep ordering the same item
                const int kind = modes.turret ? Game::TURRET : Game::CHAIN;
                if (g->canBuildAt(r, c) && g->canAfford(kind) && g->hasItemRoom()) session.orderBuild(kind, hover);
                gamePtr.left = false;
            } else if (maze[r][c] == Game::TURRET || maze[r][c] == Game::CHAIN) {
                dragFrom = hover;
                dragged = false;
                gamePtr.left = false;
            }
        }

        // Dragging an item. It is called off by a tool, a right click, a dialog / end card,
        // or the item disappearing (the game thread may have changed the maze).
        if (dragFrom.first >= 0) {
            const int kindFrom = maze[dragFrom.first][dragFrom.second];
            if (gamePtr.blocked || modes.any() || gamePtr.right || (kindFrom != Game::TURRET && kindFrom != Game::CHAIN)) {
                dragFrom = {-1, -1};
                gamePtr.right = false;
            } else {
                if (hover.first >= 0 && hover != dragFrom) dragged = true;
                if (gamePtr.leftUp) {
                    if (!dragged) {
                        if (g->canUpgrade(dragFrom.first, dragFrom.second)) {
                            dialog.open = true;
                            dialog.cell = dragFrom;
                            dialog.forTurret = kindFrom == Game::TURRET;
                            dialog.cards[0] = dialog.cards[1] = HoverAnim{};
                        }
                    } else if (hover.first >= 0 && hover != dragFrom && g->canBuildAt(r, c) &&
                               g->getMoveCooldown(dragFrom.first, dragFrom.second) == 0) {
                        session.orderMove(dragFrom, hover);
                    }
                    dragFrom = {-1, -1};
                } else if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                    dragFrom = {-1, -1}; // the release happened while the window lost focus
                }
            }
        }
        const bool moving = dragFrom.first >= 0 && dragged;
        if (hover.first >= 0 && !modes.any() && (maze[r][c] == Game::TURRET || maze[r][c] == Game::CHAIN)) gamePtr.hand = true;
        if (ended) modes.clear();

        BuildPreview preview;
        preview.kind = modes.turret ? Game::TURRET : modes.chain ? Game::CHAIN : Game::SPACE;
        preview.cell = hover;
        preview.affordable = g->canAfford(preview.kind) && g->hasItemRoom();
        preview.buildable = hover.first >= 0 && g->canBuildAt(hover.first, hover.second);
        preview.breaking = modes.breaking;
        if (dialog.open) preview.upgrading = dialog.cell;
        if (moving) {
            // A move costs nothing, so it is always "affordable"
            preview.kind = maze[dragFrom.first][dragFrom.second];
            preview.affordable = true;
            preview.moving = dragFrom;
            if (g->getMoveCooldown(dragFrom.first, dragFrom.second) > 0) preview.buildable = false; // drawn as a red "can't drop here" cell
        }

        BeginDrawing();
        ClearBackground(theme::bg0);
        drawBackground(time);
        scene.draw(L.board, preview, now);
        drawTopBar(L.topBar, *g, time);
        const PanelResult pr = drawSidePanel(L.panel, *g, modes, statusFor(*g, modes, preview), highScore,
                                             panelAnims, gamePtr, dt, time);
        if (pr.toggleTurret) modes.toggle(modes.turret);
        if (pr.toggleChain) modes.toggle(modes.chain);
        if (pr.toggleBreak) modes.toggle(modes.breaking);
        if (pr.expandCap) session.orderExpandCap();
        drawTextCentered("[1] turret    [2] chain    [3] break    [4] expand cap    click an item: upgrade    drag an item: move (free)    "
                         "right click / Esc: cancel    Q: menu",
                         {L.boardArea.x + L.boardArea.width / 2, (float)GetScreenHeight() - 18}, 15, theme::textLo, false);

        bool hand = gamePtr.hand;
        if (dialog.open) {
            ptr.hand = false;
            // The click that opened the dialog must not also count as a click outside it
            if (!dialogWasOpen) ptr.left = ptr.right = false;
            runUpgradeDialog(dialog, *g, session, ptr, dt, time);
            hand = ptr.hand;
        } else if (ended) {
            ptr.hand = false;
            if (runEndCard(*g, highScore, endAnim, ptr, dt, time, endShown)) toMenu = true;
            hand = ptr.hand;
        }
        if (moving && !dialog.open && !ended) SetMouseCursor(MOUSE_CURSOR_RESIZE_ALL);
        else SetMouseCursor(hand ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT);
        EndDrawing();
        if (toMenu) break;
    }
    SetMouseCursor(MOUSE_CURSOR_DEFAULT);
    return session.levelReached();
}

// MENU_
enum MenuChoice { MENU_STORY = 0, MENU_INFINITY = 1, MENU_QUIT = 2 };

// The menu backdrop is a live infinity game; this autopilot gives it something to watch
// by ordering turrets and chains near the core and upgrading them now and then
void demoAutopilot(GameSession& session, const Game& g, mt19937& rng) {
    const auto& maze = g.getMaze();
    const auto core = g.getCore();
    uniform_int_distribution<int> rowD(0, (int)maze.size() - 1);
    uniform_int_distribution<int> colD(0, (int)maze[0].size() - 1);
    for (int attempt = 0; attempt < 60; attempt++) {
        const int r = rowD(rng);
        const int c = colD(rng);
        const int d = abs(r - core.first) + abs(c - core.second);
        if (g.canUpgrade(r, c) && g.getMoney() >= 15 && rng() % 4 == 0) {
            const int up = maze[r][c] == Game::CHAIN ? Game::UPGRADE_FENCE
                         : rng() % 2 ? Game::UPGRADE_SNIPER : Game::UPGRADE_LMG;
            session.orderUpgrade({r, c}, up);
            return;
        }
        if (!g.hasItemRoom()) {
            if (g.canExpandCap()) session.orderExpandCap();
            return;
        }
        if (d < 3 || d > 12 || !g.canBuildAt(r, c) || g.getPlayer().hasJobAt(r, c)) continue;
        const int kind = rng() % 3 == 0 ? Game::CHAIN : Game::TURRET;
        if (g.canAfford(kind)) session.orderBuild(kind, {r, c});
        return;
    }
}

// A big menu button: title and description, lit up in its own colour while selected
bool menuButton(Rectangle r, const string& title, const string& desc, Color accent, bool selected,
                HoverAnim& anim, Pointer& ptr, float dt) {
    anim.step(selected, dt);
    const float v = anim.v;
    Rectangle rr = r;
    rr.x += 10.0f * v;
    if (v > 0.01f) drawGlow({rr.x + rr.width / 2, rr.y + rr.height / 2}, rr.width * 0.6f, accent, 0.2f * v);
    drawPanel(rr, mix(theme::panel, accent, 0.04f + 0.20f * v), mix(theme::panelEdge, accent, v), 16);
    DrawRectangleRounded({rr.x + 8, rr.y + 14, 5, rr.height - 28}, 1.0f, 4, fade(accent, 0.3f + 0.7f * v));
    DrawPoly({rr.x + 34, rr.y + rr.height / 2}, 3, 9 * v + 0.01f, 0, fade(accent, v));
    drawText(title, {rr.x + 32 + 22 * v, rr.y + 15}, 30, mix(theme::textMid, accent, v));
    drawText(desc, {rr.x + 33 + 22 * v, rr.y + 52}, 17, mix(theme::textLo, theme::textHi, v * 0.8f), false);
    if (ptr.over(r)) ptr.hand = true;
    return ptr.clicked(r);
}

// Show the menu until the player picks something. Returns a MenuChoice.
int runMenu(int highScore) {
    unique_ptr<GameSession> demo = make_unique<GameSession>(true);
    Scene scene;
    scene.setBanners(false);
    mt19937 rng(random_device{}());
    float nextOrder = 0.5f;
    int selected = 0;
    HoverAnim anims[3];
    bool firstFrame = true;
    const string bestText = highScore > 0 ? "endless levels  -  best: level " + to_string(highScore) : "endless levels  -  no record yet";

    while (!WindowShouldClose()) {
        const float dt = GetFrameTime();
        const double now = GetTime();
        const float time = (float)now;

        shared_ptr<const Game> g = demo->latest();
        if (g->isGameOver() || g->getLevel() >= 6) { // start a fresh backdrop
            demo = make_unique<GameSession>(true);
            scene = Scene();
            scene.setBanners(false);
            g = demo->latest();
        }
        scene.update(g, now);
        scene.step(dt);
        nextOrder -= dt;
        if (nextOrder <= 0.0f) {
            demoAutopilot(*demo, *g, rng);
            nextOrder = 0.8f;
        }

        // Skip the keyboard on the first frame: the Q / Esc that left a game is still
        // "pressed" here (raylib only polls input at EndDrawing), and would quit the app.
        if (!firstFrame) {
            if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W)) selected = (selected + 2) % 3;
            if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) selected = (selected + 1) % 3;
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) return selected;
            if (IsKeyPressed(KEY_Q) || IsKeyPressed(KEY_ESCAPE)) return MENU_QUIT;
        }
        firstFrame = false;

        const float W = (float)GetScreenWidth();
        const float H = (float)GetScreenHeight();
        const auto& maze = g->getMaze();
        const BoardLayout board = fitBoard({0, 0, W, H}, (int)maze.size(), (int)maze[0].size(), 40);

        BeginDrawing();
        ClearBackground(theme::bg0);
        drawBackground(time);
        scene.draw(board, BuildPreview{}, now, false);
        // Dim the backdrop, darker towards the middle column where the menu sits
        DrawRectangle(0, 0, (int)W, (int)H, fade(theme::bg0, 0.55f));
        DrawRectangleGradientH(0, 0, (int)(W / 2), (int)H, fade(theme::bg0, 0.0f), fade(theme::bg0, 0.6f));
        DrawRectangleGradientH((int)(W / 2), 0, (int)(W / 2) + 1, (int)H, fade(theme::bg0, 0.6f), fade(theme::bg0, 0.0f));

        // Title
        const float ty = H * 0.17f;
        const float tsize = min(96.0f, W / 12.0f);
        const float w1 = measureText("SHIFTING ", tsize).x;
        const float w2 = measureText("MAZE", tsize).x;
        const float tx = W / 2 - (w1 + w2) / 2;
        drawGlow({W / 2, ty + tsize / 2}, (w1 + w2) * 0.65f, theme::wallGlow, 0.25f);
        drawText("SHIFTING ", {tx + 3, ty + 5}, tsize, fade(BLACK, 0.5f));
        drawText("MAZE", {tx + w1 + 3, ty + 5}, tsize, fade(BLACK, 0.5f));
        drawText("SHIFTING ", {tx, ty}, tsize, theme::textHi);
        drawText("MAZE", {tx + w1, ty}, tsize, theme::gold);
        const Vector2 gem = {W / 2, ty - 26};
        drawGlow(gem, 50, theme::gold, 0.5f);
        DrawPoly(gem, 4, 16, time * 40.0f, theme::gold);
        DrawPoly(gem, 4, 7, -time * 60.0f, WHITE);
        drawTextCentered("defend the core while the maze rewires itself", {W / 2, ty + tsize + 18}, 22, theme::textMid, false);

        // Buttons
        Pointer ptr = readPointer();
        const float bw = 500;
        const float bh = 92;
        const float by = H * 0.43f;
        const Rectangle rects[3] = {
            {W / 2 - bw / 2, by, bw, bh},
            {W / 2 - bw / 2, by + bh + 18, bw, bh},
            {W / 2 - bw / 2, by + 2 * (bh + 18), bw, bh},
        };
        for (int i = 0; i < 3; i++)
            if (CheckCollisionPointRec(ptr.pos, rects[i]) && Vector2Length(GetMouseDelta()) > 0.0f) selected = i;
        int choice = -1;
        if (menuButton(rects[0], "STORY MODE", "3 levels  -  clear them all to win", theme::gold, selected == 0, anims[0], ptr, dt)) choice = MENU_STORY;
        if (menuButton(rects[1], "INFINITY MODE", bestText, theme::magenta, selected == 1, anims[1], ptr, dt)) choice = MENU_INFINITY;
        if (menuButton(rects[2], "QUIT", "leave the game", theme::red, selected == 2, anims[2], ptr, dt)) choice = MENU_QUIT;

        drawTextCentered("Up / Down or mouse: choose     Enter / click: start     Q: quit",
                         {W / 2, H - 34}, 16, theme::textLo, false);
        SetMouseCursor(ptr.hand ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT);
        EndDrawing();
        if (choice >= 0) {
            SetMouseCursor(MOUSE_CURSOR_DEFAULT);
            return choice;
        }
    }
    return MENU_QUIT;
}

int main() {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | FLAG_WINDOW_HIGHDPI);
    InitWindow(1440, 900, "Shifting Maze");
    SetWindowMinSize(1100, 760);
    SetExitKey(KEY_NULL); // Esc is handled by the game (cancel / back to the menu)
    SetTargetFPS(60);
    loadFonts();
    loadCoreImages();
    loadEnemyImages();

    int highScore = loadHighScore();

    // Menu -> game -> back to the menu, until the player quits or closes the window.
    // After an infinity game, a better score is written to the high score file.
    bool quit = false;
    while (!quit) {
        const int choice = runMenu(highScore);
        if (choice == MENU_QUIT) break;
        const bool infinite = choice == MENU_INFINITY;
        const int score = runGame(infinite, highScore, quit);
        if (infinite && score > highScore) {
            highScore = score;
            if (!saveHighScore(highScore))
                cerr << "Could not save the high score to " << HIGHSCORE_FILE << endl;
        }
    }

    unloadEnemyImages();
    unloadCoreImages();
    unloadFonts();
    CloseWindow();
    return 0;
}
