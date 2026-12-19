// Shifting Maze: a raylib front end for the game in game.h.
// GameSession ticks the game every 100 ms on the main thread (no threads, so it also runs
// in a browser) and publishes a snapshot after every tick; the window draws the newest
// snapshot at 60 FPS and tweens between ticks (see Scene in render.h). Input never touches
// the game directly: it queues orders that are applied at the start of the next tick.

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "raylib.h"
#include "raymath.h"
#include "game.h"
#include "render.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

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

// Seconds between two game ticks
const double TICK_SECONDS = 0.1;
// If the ticks fall further behind than this (the window or browser tab was asleep),
// skip the missed ones instead of running them all at once
const double MAX_TICK_LAG = 0.5;

// A running game: owns the Game and ticks it every TICK_SECONDS from update().
// The UI reads the snapshot published after each tick and queues orders, which
// are applied at the start of the next tick.
class GameSession {
public:
    explicit GameSession(bool infinite) : game(MAZE_ROWS, MAZE_COLS, START_MONEY, infinite) {
        game.generateMaze();
        snapshot = make_shared<Game>(game);
    }
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;

    // Call once per frame: runs the ticks that are due by `now` (GetTime())
    void update(double now) {
        if (nextTick < 0.0) nextTick = now + TICK_SECONDS; // the first frame starts the clock
        if (now - nextTick > MAX_TICK_LAG) nextTick = now;
        while (now >= nextTick) {
            tick();
            nextTick += TICK_SECONDS;
        }
    }

    shared_ptr<const Game> latest() const { return snapshot; }
    // orderBuild / breakItem / upgradeItem re-check money and the cell when the tick applies them,
    // so stale or repeated clicks can't overspend or refund twice
    void orderBuild(int kind, pair<int, int> cell) {
        BuildJob job;
        job.kind = kind;
        job.cell = cell;
        pendingOrders.push_back(job);
    }
    void orderBreak(pair<int, int> cell) { pendingBreaks.push_back(cell); }
    void orderUpgrade(pair<int, int> cell, int upgrade) { pendingUpgrades.push_back({cell, upgrade}); }
    void orderMove(pair<int, int> from, pair<int, int> to) { pendingMoves.push_back({from, to}); }
    void orderExpandCap() { pendingCapExpands++; }
    // The level reached (1-based)
    int levelReached() const { return game.getLevel() + 1; }

private:
    Game game;
    shared_ptr<const Game> snapshot;
    vector<BuildJob> pendingOrders;
    vector<pair<int, int>> pendingBreaks;
    vector<UpgradeOrder> pendingUpgrades;
    vector<MoveOrder> pendingMoves;
    int pendingCapExpands = 0;
    double nextTick = -1.0; // GetTime() of the next tick, -1 until the first update()

    // Apply the queued orders, run a tick, publish a new snapshot
    void tick() {
        for (int i = 0; i < pendingCapExpands; i++) game.expandCap();
        for (const UpgradeOrder& u : pendingUpgrades) game.upgradeItem(u.cell.first, u.cell.second, u.upgrade);
        for (const MoveOrder& mv : pendingMoves) game.moveItem(mv.from.first, mv.from.second, mv.to.first, mv.to.second);
        for (const pair<int, int>& cell : pendingBreaks) game.breakItem(cell.first, cell.second);
        for (const BuildJob& job : pendingOrders) game.orderBuild(job.kind, job.cell.first, job.cell.second);
        pendingCapExpands = 0;
        pendingUpgrades.clear();
        pendingMoves.clear();
        pendingBreaks.clear();
        pendingOrders.clear();
        game.loop();
        snapshot = make_shared<Game>(game);
    }
};

// HIGHSCORE_
// The best infinity-mode score (highest level reached) is kept in a text file in the
// working directory, holding a single number. In a browser it is kept in the page's
// localStorage instead, so it survives a reload.
const string HIGHSCORE_FILE = "infinity_highscore.txt";

#ifdef __EMSCRIPTEN__
EM_JS(int, webLoadHighScore, (), {
    try {
        var best = parseInt(window.localStorage.getItem("shiftingMaze.best"), 10);
        return best > 0 ? best : 0;
    } catch (e) {
        return 0;
    }
});

// A phone or tablet: the main pointer is a finger, so start in touch mode before the first tap
EM_JS(int, webPrefersTouch, (), {
    try {
        return window.matchMedia("(pointer: coarse)").matches ? 1 : 0;
    } catch (e) {
        return 0;
    }
});

// Touches are read straight from the browser. raylib 5.5's own touch state is unreliable on
// the web: Emscripten's GLFW layer also listens to touchmove and writes a stale mouse position
// into touch point 0 while a finger slides, and a touchcancel leaves a finger "held" forever.
// Each touch is kept from touchstart until it ends; one that starts and ends between two
// frames is still reported for one frame, so a quick tap is never lost.
EM_JS(void, webTouchInstall, (), {
    if (Module.smTouches) return;
    var state = {list: []};
    Module.smTouches = state;
    var canvas = Module.canvas || document.getElementById("canvas");
    function findTouch(id) {
        for (var i = 0; i < state.list.length; i++) {
            if (state.list[i].id === id) return state.list[i];
        }
        return null;
    }
    // Position as a fraction of the canvas (0..1)
    function place(entry, touch) {
        var rect = canvas.getBoundingClientRect();
        entry.x = rect.width > 0 ? (touch.clientX - rect.left) / rect.width : 0;
        entry.y = rect.height > 0 ? (touch.clientY - rect.top) / rect.height : 0;
    }
    function onTouchStart(event) {
        for (var i = 0; i < event.changedTouches.length; i++) {
            var touch = event.changedTouches[i];
            var entry = findTouch(touch.identifier);
            if (!entry) {
                entry = {id: touch.identifier, x: 0, y: 0, ended: false, seen: false};
                state.list.push(entry);
            }
            entry.ended = false;
            place(entry, touch);
        }
    }
    function onTouchMove(event) {
        for (var i = 0; i < event.changedTouches.length; i++) {
            var entry = findTouch(event.changedTouches[i].identifier);
            if (entry) place(entry, event.changedTouches[i]);
        }
    }
    function onTouchEnd(event) {
        for (var i = 0; i < event.changedTouches.length; i++) {
            var entry = findTouch(event.changedTouches[i].identifier);
            if (entry) {
                place(entry, event.changedTouches[i]);
                entry.ended = true;
            }
        }
    }
    var options = {passive: false, capture: true};
    canvas.addEventListener("touchstart", onTouchStart, options);
    canvas.addEventListener("touchmove", onTouchMove, options);
    canvas.addEventListener("touchend", onTouchEnd, options);
    canvas.addEventListener("touchcancel", onTouchEnd, options);
});

// Writes this frame's touches into `out` as x, y pairs (fractions of the canvas) and returns
// how many there are, oldest first
EM_JS(int, webTouchPoll, (float* out, int maxTouches), {
    var state = Module.smTouches;
    if (!state) return 0;
    var kept = [];
    var count = 0;
    for (var i = 0; i < state.list.length; i++) {
        var entry = state.list[i];
        if (!entry.ended || !entry.seen) {
            if (count < maxTouches) {
                HEAPF32[(out >> 2) + count * 2] = entry.x;
                HEAPF32[(out >> 2) + count * 2 + 1] = entry.y;
                count++;
            }
            entry.seen = true;
        }
        if (!entry.ended) kept.push(entry);
    }
    state.list = kept;
    return count;
});

EM_JS(int, webSaveHighScore, (int score), {
    try {
        window.localStorage.setItem("shiftingMaze.best", String(score));
        return 1;
    } catch (e) {
        return 0;
    }
});
#endif

// Read the saved high score. A missing or unreadable record counts as 0 (no score yet).
int loadHighScore() {
#ifdef __EMSCRIPTEN__
    return webLoadHighScore();
#else
    ifstream in(HIGHSCORE_FILE);
    int best = 0;
    if (!(in >> best) || best < 0) return 0;
    return best;
#endif
}

// Overwrite the record with a new high score. Returns false if it couldn't be written.
bool saveHighScore(int score) {
#ifdef __EMSCRIPTEN__
    return webSaveHighScore(score) != 0;
#else
    ofstream out(HIGHSCORE_FILE);
    if (!out) return false;
    out << score << '\n';
    return (bool)out;
#endif
}

// INPUT_
// The mouse or finger for one frame, in layout pixels (see VIEW_ in render.h). A click is
// handed to the first widget that takes it, and `blocked` hides the pointer from everything
// under an open dialog.
// With a mouse a button acts when it is pressed. With a finger it acts when the finger is
// lifted over it, if the touch also started on it, so sliding off a button cancels the tap.
struct Pointer {
    Vector2 pos = {0, 0};
    Vector2 pressPos = {0, 0}; // where the current (or just ended) press started
    bool left = false;   // left button / finger went down this frame
    bool right = false;  // right button went down this frame, or a quick two-finger tap ended
    bool leftUp = false; // left button / finger was let go this frame
    bool down = false;   // left button / finger is held
    bool touch = false;  // the player is using a touch screen
    bool gesture = false; // a second finger joined this touch (pinch zoom): no taps until all are lifted
    bool blocked = false;
    bool hand = false;   // something clickable is under the mouse: show the hand cursor

    bool over(Rectangle r) const { return !blocked && CheckCollisionPointRec(pos, r); }
    bool clicked(Rectangle r) {
        bool& act = touch ? leftUp : left;
        if (!act || !over(r) || (touch && gesture)) return false;
        if (touch && !CheckCollisionPointRec(pressPos, r)) return false;
        act = false;
        return true;
    }
    // A click or tap that both started and ended outside r (closes dialogs)
    bool tappedOutside(Rectangle r) const {
        if (touch) return leftUp && !gesture && !CheckCollisionPointRec(pos, r) && !CheckCollisionPointRec(pressPos, r);
        return left && !CheckCollisionPointRec(pos, r);
    }
};

// The fingers on the screen this frame (screen pixels, like GetTouchPosition), read once a
// frame by pollTouches()
const int MAX_TOUCHES = 10;
struct TouchFrame {
    int count = 0;
    Vector2 pos[MAX_TOUCHES];
};
TouchFrame touchFrame;

void pollTouches() {
#ifdef __EMSCRIPTEN__
    float raw[MAX_TOUCHES * 2];
    touchFrame.count = webTouchPoll(raw, MAX_TOUCHES);
    for (int i = 0; i < touchFrame.count; i++)
        touchFrame.pos[i] = {raw[i * 2] * GetScreenWidth(), raw[i * 2 + 1] * GetScreenHeight()};
#else
    touchFrame.count = min(GetTouchPointCount(), MAX_TOUCHES);
    for (int i = 0; i < touchFrame.count; i++) touchFrame.pos[i] = GetTouchPosition(i);
#endif
}

int touchCount() {
    return touchFrame.count;
}

Vector2 touchPos(int i) {
    return touchFrame.pos[i];
}

// Where touch mode is kept between frames
struct InputTracker {
    bool touchMode = false;      // the last input came from a finger
    bool fingerWasDown = false;  // a finger was down last frame
    bool multiTouch = false;     // two fingers have been down since the screen was last clear
    double lastTouch = -100.0;   // GetTime() a finger was last seen
    Vector2 finger = {0, 0};     // last finger position (layout pixels)
    Vector2 pressPos = {0, 0};   // where the current press started
    Vector2 lastMouse = {0, 0};  // mouse position last frame (screen pixels)
    double pressTime = 0.0;      // GetTime() the first finger of this touch went down
    bool twoFingerStarted = false; // the second finger's start positions are recorded
    Vector2 twoStart[2] = {{0, 0}, {0, 0}}; // where the two fingers were when both were down
    bool twoMoved = false;       // the two fingers moved too far to count as a tap
};
InputTracker inputTracker;

// How long after the last touch a moving mouse switches back from touch mode. Browsers
// may send a made-up mouse move after a tap, which must not count.
const double TOUCH_MODE_HOLD = 1.0;
// A two-finger tap (acts like a right click): both fingers lifted this soon after the first
// went down, and neither moved further than this (layout pixels)
const double TWO_FINGER_TAP_TIME = 0.5;
const float TWO_FINGER_TAP_SLOP = 30.0f;

Pointer readPointer() {
    InputTracker& t = inputTracker;
    const double now = GetTime();
    pollTouches();
    const int fingers = touchCount();
    const bool finger = fingers > 0;
    // The gesture flag lasts through the frame the last finger is lifted, so that lift
    // isn't taken for a tap
    if (!finger && !t.fingerWasDown) {
        t.multiTouch = false;
        t.twoFingerStarted = false;
        t.twoMoved = false;
    }
    if (fingers >= 2) {
        t.multiTouch = true;
        const Vector2 a = screenToView(touchPos(0));
        const Vector2 b = screenToView(touchPos(1));
        if (!t.twoFingerStarted) {
            t.twoFingerStarted = true;
            t.twoStart[0] = a;
            t.twoStart[1] = b;
        } else if (Vector2Distance(a, t.twoStart[0]) > TWO_FINGER_TAP_SLOP ||
                   Vector2Distance(b, t.twoStart[1]) > TWO_FINGER_TAP_SLOP) {
            t.twoMoved = true;
        }
    }
    const Vector2 mouse = GetMousePosition();
    if (finger) {
        t.touchMode = true;
        t.lastTouch = now;
    } else if (t.touchMode && now - t.lastTouch > TOUCH_MODE_HOLD &&
               (mouse.x != t.lastMouse.x || mouse.y != t.lastMouse.y)) {
        t.touchMode = false;
    }
    t.lastMouse = mouse;

    Pointer p;
    p.touch = t.touchMode;
    if (p.touch) {
        if (finger) t.finger = screenToView(touchPos(0));
        p.down = finger;
        p.left = finger && !t.fingerWasDown;
        p.leftUp = !finger && t.fingerWasDown;
        if (p.left) {
            t.pressPos = t.finger;
            t.pressTime = now;
        }
        // A quick two-finger tap that didn't pinch or pan counts as a right click
        p.right = p.leftUp && t.twoFingerStarted && !t.twoMoved && now - t.pressTime <= TWO_FINGER_TAP_TIME;
        // With no finger on the screen nothing is "hovered": far off-screen
        p.pos = finger || p.leftUp ? t.finger : Vector2{-100000.0f, -100000.0f};
    } else {
        p.pos = screenToView(mouse);
        p.left = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        p.right = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
        p.leftUp = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
        p.down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
        if (p.left) t.pressPos = p.pos;
    }
    t.fingerWasDown = finger;
    p.pressPos = t.pressPos;
    p.gesture = p.touch && t.multiTouch;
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
    string idleHint = ptr.touch ? "tap a wall" : "click a wall";
    if (kind == -1) idleHint = "refund " + to_string(BREAK_REFUND_PERCENT) + "%";
    else if (kind == Game::TURRET) idleHint = "shoots enemies in range";
    else if (kind == Game::CHAIN) idleHint = "slows enemies in range";

    drawText(title, {r.x + 76, r.y + 13}, 21, fade(theme::textHi, a));
    drawText(active ? hint : (affordable ? idleHint : lockedHint),
             {r.x + 76, r.y + 39}, 15, active ? accent : fade(affordable ? theme::textLo : theme::red, a), false);
    if (cost > 0) drawTextRight("$" + to_string(cost), {r.x + r.width - 14, r.y + 36}, 22,
                                affordable ? theme::gold : fade(theme::red, 0.9f));
    if (!ptr.touch) drawKeyBadge({r.x + r.width - 10, r.y + 9}, key, a);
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

// `touch`: the player uses a touch screen. `picked`: the item being moved was picked with the
// dialog's Move button (the next click / tap on a wall moves it) rather than dragged.
StatusLine statusFor(const Game& g, const Modes& modes, const BuildPreview& preview, bool touch, bool picked) {
    const string tap = touch ? "Tap" : "Click";
    const string tapLower = touch ? "tap" : "click";
    if (g.isWon()) return {"VICTORY - all levels cleared!", theme::green};
    if (g.isGameOver()) return {"GAME OVER - the core fell", theme::red};
    if (preview.moving.first >= 0) {
        if (g.getMoveCooldown(preview.moving.first, preview.moving.second) > 0)
            return {"Item recharging - " + moveWait(g, preview.moving), theme::red};
        if (preview.cell.first < 0 || preview.cell == preview.moving)
            return {picked ? tap + " a wall to move it (free)" : "Drag onto a wall to move (free)", theme::blueprint};
        if (g.nearSpawn(preview.cell.first, preview.cell.second)) return {"Too close to a spawn!", theme::red};
        if (!preview.buildable) return {"Can only move onto a wall", theme::red};
        if (picked && !touch) return {"Click to move here - free", theme::blueprint};
        return {touch ? "Lift to move here - free" : "Release to move here - free", theme::blueprint};
    }
    if (preview.kind != Game::SPACE && !g.hasItemRoom())
        return {touch ? "Item cap reached - expand it" : "Item cap reached - expand it [4]", theme::red};
    if (preview.kind != Game::SPACE && !preview.affordable) return {"Not enough money!", theme::red};
    if (preview.kind != Game::SPACE && preview.cell.first >= 0 && g.nearSpawn(preview.cell.first, preview.cell.second))
        return {"Too close to a spawn!", theme::red};
    if (modes.breaking) {
        int refund = 0;
        if (preview.cell.first >= 0) refund = g.refundOf(g.getMaze()[preview.cell.first][preview.cell.second]);
        if (refund > 0) return {"Break for +$" + to_string(refund), theme::gold};
        return {tap + " an item to break it", {255, 130, 130, 255}};
    }
    if (modes.turret) return {"Placing turrets - " + tapLower + " walls", theme::orange};
    if (modes.chain) return {"Placing chains - " + tapLower + " walls", theme::cyan};
    if (preview.cell.first >= 0 && g.getMoveCooldown(preview.cell.first, preview.cell.second) > 0)
        return {"This item can move in " + moveWait(g, preview.cell), theme::textLo};
    if (touch) return {"Pick a tool, tap an item to upgrade, or drag it to move", theme::textLo};
    return {"Pick a tool, click an item to upgrade, or drag it to move", theme::textLo};
}

// `rightInset`: width kept free at the right end of the bar for buttons
void drawTopBar(Rectangle bar, const Game& g, float time, float rightInset) {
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
        const Rectangle r = {bar.x + bar.width - rightInset - sw, bar.y + bar.height / 2 - 16, sw, 32};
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
    drawTextRight("$" + to_string(g.capExpandCost()), {btn.x + btn.width - (ptr.touch ? 12 : 34), btn.y + btn.height / 2 - 10}, 18,
                  affordable ? theme::gold : fade(theme::red, 0.9f));
    if (!ptr.touch) drawKeyBadge({btn.x + btn.width - 8, btn.y + btn.height / 2 - 10}, "4", a);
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
    const string buildHint = ptr.touch ? "tap walls to build" : "click walls to build";
    res.toggleTurret = buildButton(turretBtn, Game::TURRET, "Turret", buildHint, g.getTurretCost(),
                                   modes.turret, room && g.canAfford(Game::TURRET), locked, "1", anims[0], ptr, dt, time);
    y += bh + 8;
    const Rectangle chainBtn = {x, y, w, bh};
    res.toggleChain = buildButton(chainBtn, Game::CHAIN, "Chain", buildHint, g.getChainCost(),
                                  modes.chain, room && g.canAfford(Game::CHAIN), locked, "2", anims[1], ptr, dt, time);
    y += bh + 8;
    if (ptr.over(turretBtn)) drawItemTooltip(turretBtn, Game::TURRET);
    else if (ptr.over(chainBtn)) drawItemTooltip(chainBtn, Game::CHAIN);
    res.toggleBreak = buildButton({x, y, w, bh}, -1, "Break", ptr.touch ? "tap items to remove" : "click items to remove", 0,
                                  modes.breaking, true, "", "3", anims[2], ptr, dt, time);
    y += bh + 8;
    res.expandCap = capCard({x, y, w, 48}, g, anims[3], ptr, dt);
    y += 48 + 12;

    // Status line
    const Rectangle st = {x, y, w, 38};
    DrawRectangleRounded(st, 1.0f, 8, fade(status.color, 0.10f));
    DrawRectangleRoundedLinesEx(st, 1.0f, 8, 1.0f, fade(status.color, 0.45f));
    // The longest messages are shrunk to fit the line
    float statusSize = 16.0f;
    while (statusSize > 11.0f && measureText(status.text, statusSize).x > st.width - 20) statusSize -= 0.5f;
    drawTextCentered(status.text, {st.x + st.width / 2, st.y + st.height / 2}, statusSize, status.color);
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
// The item dialog's state: which item it is for. It offers the item's upgrades (if it has
// not been upgraded yet) and a Move button, which picks the item up so that the next
// click / tap on a wall moves it there.
struct UpgradeDialog {
    bool open = false;
    pair<int, int> cell = {-1, -1};
    bool forTurret = false;
    bool moveRequested = false; // set when Move is pressed; runGame picks the item up
    HoverAnim cards[2];
    HoverAnim cancel;
    HoverAnim move;
};

void openItemDialog(UpgradeDialog& d, pair<int, int> cell, bool forTurret) {
    d.open = true;
    d.cell = cell;
    d.forTurret = forTurret;
    d.moveRequested = false;
    d.cards[0] = d.cards[1] = HoverAnim{};
    d.cancel = d.move = HoverAnim{};
}

// Upper-case copy of a string (item names in the dialog title)
string upperCase(string s) {
    for (char& ch : s)
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    return s;
}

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

// Draw the dialog and handle its clicks. Esc, right click, Cancel or a click / tap outside close it.
void runUpgradeDialog(UpgradeDialog& d, const Game& g, GameSession& session, Pointer& ptr, float dt, float time) {
    const float W = viewWidth();
    const float H = viewHeight();
    DrawRectangleRec({0, 0, W, H}, fade(theme::bg0, 0.6f));

    const bool upgradable = g.canUpgrade(d.cell.first, d.cell.second);
    vector<UpgradeChoice> choices;
    if (upgradable && d.forTurret) {
        choices.push_back({Game::UPGRADE_SNIPER, "SNIPER",
                           {"range " + to_string(SNIPER_RANGE) + "  |  damage " + to_string(SNIPER_DAMAGE),
                            "reload " + to_string(SNIPER_COOLDOWN) + " ticks", "hits the toughest", "enemy in range"}});
        choices.push_back({Game::UPGRADE_LMG, "LMG",
                           {"range " + to_string(LMG_RANGE) + "  |  damage " + to_string(LMG_DAMAGE) + " x " + to_string(LMG_BULLETS),
                            "reload " + to_string(LMG_COOLDOWN) + " tick", "sprays the closest", "enemies in range"}});
    } else if (upgradable) {
        choices.push_back({Game::UPGRADE_FENCE, "ELECTRIC FENCE",
                           {"range " + to_string(FENCE_RANGE) + "  |  slow " + to_string(FENCE_SLOW) + " (chain " + to_string(CHAIN_SLOW) + ")",
                            "shock " + to_string(FENCE_DAMAGE) + " every tick", "slows and shocks", "every enemy in range"}});
    }

    const float cardW = 250;
    const float cardH = 270;
    const float gap = 22;
    const float n = (float)choices.size();
    const float cardsW = choices.empty() ? 0.0f : n * cardW + (n - 1) * gap;
    const float dw = max(cardsW + 64, 460.0f);
    const float dh = choices.empty() ? 230.0f : cardH + 210;
    const Rectangle box = {(W - dw) / 2, (H - dh) / 2, dw, dh};
    drawGlow({box.x + box.width / 2, box.y + box.height / 2}, dw * 0.8f, theme::gold, 0.10f);
    drawPanel(box, {22, 24, 44, 250}, fade(theme::gold, 0.6f), 18);

    const Item* item = g.itemAt(d.cell.first, d.cell.second);
    const string where = "at (" + to_string(d.cell.first) + ", " + to_string(d.cell.second) + ")";
    string title = d.forTurret ? "UPGRADE TURRET" : "UPGRADE CHAIN";
    if (!upgradable) title = item != nullptr ? upperCase(item->getName()) : (d.forTurret ? "TURRET" : "CHAIN");
    drawTextCentered(title, {box.x + dw / 2, box.y + 36}, 30, theme::gold);
    drawTextCentered(upgradable ? where + "  -  choose one, it can't be undone" : where + "  -  fully upgraded",
                     {box.x + dw / 2, box.y + 68}, 15, theme::textLo, false);

    const float cardsX = box.x + (dw - cardsW) / 2;
    for (size_t i = 0; i < choices.size(); i++) {
        const Rectangle r = {cardsX + i * (cardW + gap), box.y + 96, cardW, cardH};
        const int cost = g.upgradeCostOf(choices[i].upgrade);
        if (upgradeCard(r, choices[i], cost, g.getMoney() >= cost, d.cards[i], ptr, dt, time)) {
            session.orderUpgrade(d.cell, choices[i].upgrade);
            d.open = false;
        }
    }

    // Move (free, but the item must have recharged since its last move) and Cancel
    const float by = box.y + dh - 92;
    const Rectangle move = {box.x + dw / 2 - 150, by, 140, 40};
    const Rectangle cancel = {box.x + dw / 2 + 10, by, 140, 40};
    if (g.getMoveCooldown(d.cell.first, d.cell.second) > 0) {
        drawPanel(move, fade(theme::bg0, 0.5f), theme::panelEdge, 10);
        drawTextCentered("Move in " + moveWait(g, d.cell), {move.x + move.width / 2, move.y + move.height / 2}, 16, theme::textLo);
    } else if (textButton(move, "Move", theme::blueprint, d.move, ptr, dt)) {
        d.moveRequested = true;
        d.open = false;
    }
    if (textButton(cancel, "Cancel", theme::red, d.cancel, ptr, dt)) d.open = false;
    drawTextCentered(ptr.touch ? "tap outside or Cancel to close" : "Esc / right click / click outside: cancel",
                     {box.x + dw / 2, box.y + dh - 30}, 14, theme::textLo, false);

    if (ptr.right || ptr.tappedOutside(box)) d.open = false;
    // The item may have been broken since the dialog opened
    const int kind = g.getMaze()[d.cell.first][d.cell.second];
    if (kind != Game::TURRET && kind != Game::CHAIN) d.open = false;
}

// Game over / victory card. Returns true when "Back to menu" is clicked.
bool runEndCard(const Game& g, int highScore, HoverAnim& anim, Pointer& ptr, float dt, float time, float shown) {
    const float W = viewWidth();
    const float H = viewHeight();
    const float a = Clamp(shown * 2.0f, 0.0f, 1.0f);
    DrawRectangleRec({0, 0, W, H}, fade(theme::bg0, 0.55f * a));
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
    const float W = viewWidth();
    const float H = viewHeight();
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

// BOARDCAM_
// Zoom and pan of the game board. Zoom 1 shows the whole maze (as fitBoard lays it out);
// zooming in makes the cells bigger, which a finger needs on a phone. `center` is the maze
// point, in cells (x = column, y = row), shown at the middle of the board area.
// Touch: two fingers pinch to zoom and drag to pan. Mouse: the wheel zooms round the
// cursor and dragging with the middle button pans.
struct BoardCamera {
    float zoom = 1.0f;
    Vector2 center = {-1.0f, -1.0f}; // x < 0: not set yet (the middle of the maze)
    bool pinching = false;
    int pinchFingers = 0;            // fingers when the pinch (re)started
    float pinchStartDist = 1.0f;     // distance between the first two fingers then
    float pinchStartZoom = 1.0f;
    Vector2 pinchAnchor = {0, 0};    // maze point (cells) under the fingers' midpoint then
    bool panning = false;            // a middle-button drag is under way
};

// The most zoomed in: a cell about 60 layout pixels wide
const float ZOOM_CELL_PIXELS = 60.0f;
// Wheel zoom per notch
const float WHEEL_ZOOM_STEP = 1.2f;

float maxBoardZoom(const BoardLayout& base) {
    return max(1.0f, ZOOM_CELL_PIXELS / base.cell);
}

Vector2 rectCenter(Rectangle r) {
    return {r.x + r.width / 2, r.y + r.height / 2};
}

// One axis of the centre: the middle when the whole maze fits, else kept so the maze
// (plus a cell of margin) covers the board area
float clampCenterAxis(float c, float visibleCells, int cells) {
    if (visibleCells >= cells) return cells / 2.0f;
    const float margin = 1.0f;
    return Clamp(c, visibleCells / 2 - margin, cells - visibleCells / 2 + margin);
}

void clampCamera(BoardCamera& cam, const BoardLayout& base, Rectangle area, int rows, int cols) {
    cam.zoom = Clamp(cam.zoom, 1.0f, maxBoardZoom(base));
    if (cam.center.x < 0.0f) cam.center = {cols / 2.0f, rows / 2.0f};
    const float cell = base.cell * cam.zoom;
    cam.center.x = clampCenterAxis(cam.center.x, area.width / cell, cols);
    cam.center.y = clampCenterAxis(cam.center.y, area.height / cell, rows);
}

// The board as the camera shows it, in place of `base`
BoardLayout cameraLayout(const BoardCamera& cam, const BoardLayout& base, Rectangle area, int rows, int cols) {
    BoardLayout z;
    z.cell = base.cell * cam.zoom;
    const Vector2 ac = rectCenter(area);
    z.maze = {ac.x - cam.center.x * z.cell, ac.y - cam.center.y * z.cell, cols * z.cell, rows * z.cell};
    return z;
}

// A layout pixel as a maze point, in cells
Vector2 screenToMaze(const BoardLayout& z, Vector2 p) {
    return {(p.x - z.maze.x) / z.cell, (p.y - z.maze.y) / z.cell};
}

// Zoom to `zoom`, keeping the maze point `anchor` (cells) at the layout pixel `at`
void zoomAround(BoardCamera& cam, const BoardLayout& base, Rectangle area, int rows, int cols,
                float zoom, Vector2 anchor, Vector2 at) {
    cam.zoom = Clamp(zoom, 1.0f, maxBoardZoom(base));
    const float cell = base.cell * cam.zoom;
    const Vector2 ac = rectCenter(area);
    cam.center = {anchor.x - (at.x - ac.x) / cell, anchor.y - (at.y - ac.y) / cell};
    clampCamera(cam, base, area, rows, cols);
}

// Pinch, wheel and middle-drag input for one frame. `blocked`: a dialog or the end card is up.
void updateBoardCamera(BoardCamera& cam, const BoardLayout& base, Rectangle area, int rows, int cols,
                       const Pointer& ptr, bool blocked) {
    clampCamera(cam, base, area, rows, cols);
    const BoardLayout z = cameraLayout(cam, base, area, rows, cols);

    // Two fingers: the board point under their midpoint stays under it while the spread
    // between them scales the zoom. A finger joining or leaving restarts the pinch from here.
    const int fingers = touchCount();
    if (fingers >= 2 && !blocked) {
        const Vector2 a = screenToView(touchPos(0));
        const Vector2 b = screenToView(touchPos(1));
        const Vector2 mid = {(a.x + b.x) / 2, (a.y + b.y) / 2};
        const float dist = max(Vector2Distance(a, b), 1.0f);
        if (!cam.pinching && !CheckCollisionPointRec(mid, area)) return; // a pinch starts on the board
        if (!cam.pinching || cam.pinchFingers != fingers) {
            cam.pinching = true;
            cam.pinchFingers = fingers;
            cam.pinchStartDist = dist;
            cam.pinchStartZoom = cam.zoom;
            cam.pinchAnchor = screenToMaze(z, mid);
        }
        zoomAround(cam, base, area, rows, cols, cam.pinchStartZoom * dist / cam.pinchStartDist, cam.pinchAnchor, mid);
        return;
    }
    cam.pinching = false;
    if (ptr.touch) return;

    // Mouse wheel over the board: zoom round the cursor
    const float wheel = GetMouseWheelMove();
    if (wheel != 0.0f && !blocked && CheckCollisionPointRec(ptr.pos, area))
        zoomAround(cam, base, area, rows, cols, cam.zoom * powf(WHEEL_ZOOM_STEP, wheel), screenToMaze(z, ptr.pos), ptr.pos);

    // Middle-button drag: pan
    if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE) && !blocked && CheckCollisionPointRec(ptr.pos, area)) cam.panning = true;
    if (!IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) cam.panning = false;
    if (cam.panning) {
        const Vector2 d = GetMouseDelta();
        const float cell = base.cell * cam.zoom * viewScale(); // screen pixels per cell
        cam.center.x -= d.x / cell;
        cam.center.y -= d.y / cell;
        clampCamera(cam, base, area, rows, cols);
    }
}

// A hint line under the board, shrunk if it would be wider than `maxWidth`
void drawHintLine(const string& text, Vector2 center, float maxWidth) {
    float size = 15.0f;
    while (size > 10.0f && measureText(text, size, false).x > maxWidth) size -= 0.5f;
    drawTextCentered(text, center, size, theme::textLo, false);
}

// While the screen is upright (a phone held portrait), draw only the "turn your device"
// card. Returns true when it did: the frame is done.
bool drawPortraitFrame(float time) {
    if (!viewIsPortrait()) return false;
    BeginDrawing();
    ClearBackground(theme::bg0);
    beginView();
    drawRotateCard(time);
    endView();
    EndDrawing();
    return true;
}

bool isItem(int cell) {
    return cell == Game::TURRET || cell == Game::CHAIN;
}

const pair<int, int> NO_CELL = {-1, -1};

// Play one game (story or infinity) until the player goes back to the menu.
// Returns the score: the level reached (1-based). `quit` is set when the window is closed.
int runGame(bool infinite, int highScore, bool& quit) {
    GameSession session(infinite);
    Scene scene;
    Modes modes;
    UpgradeDialog dialog;
    HoverAnim panelAnims[4];
    HoverAnim endAnim;
    HoverAnim menuAnim;
    HoverAnim cancelAnim;
    HoverAnim fitAnim;
    BoardCamera camera;
    float endShown = 0.0f;
    // With a mouse, pressing on an item starts a drag. Letting go on another wall moves it
    // there for free; letting go on the same cell (a plain click) opens the item dialog instead.
    pair<int, int> dragFrom = NO_CELL;
    bool dragged = false; // the mouse has left dragFrom since the press
    // An item picked up with the dialog's Move button: the next click / tap on a wall moves it
    pair<int, int> picked = NO_CELL;

    while (true) {
        if (WindowShouldClose()) {
            quit = true;
            break;
        }
        const float dt = GetFrameTime();
        const double now = GetTime();
        const float time = (float)now;
        updateView();
        // A phone held upright shows the "turn your device" card, and the game waits
        if (drawPortraitFrame(time)) continue;
        session.update(now);
        const shared_ptr<const Game> g = session.latest();
        scene.update(g, now);
        scene.step(dt);
        const auto& maze = g->getMaze();
        const int rowsN = (int)maze.size();
        const int colsN = (int)maze[0].size();
        const GameLayout L = layoutGame(rowsN, colsN);
        const bool ended = g->isGameOver() || g->isWon();
        endShown = ended ? endShown + dt : 0.0f;

        // A picked-up item is dropped by a tool, the end of the game, or the item disappearing
        if (picked.first >= 0 && (modes.any() || ended || !isItem(maze[picked.first][picked.second]))) picked = NO_CELL;

        // Keyboard
        bool toMenu = false;
        if (dialog.open) {
            if (IsKeyPressed(KEY_ESCAPE)) dialog.open = false;
        } else {
            if (IsKeyPressed(KEY_ESCAPE)) {
                if (modes.any() || picked.first >= 0) {
                    modes.clear();
                    picked = NO_CELL;
                } else {
                    toMenu = true;
                }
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

        // Pointer on the maze (blocked while a dialog or the end card is up)
        const bool dialogWasOpen = dialog.open;
        Pointer ptr = readPointer();
        Pointer gamePtr = ptr;
        gamePtr.blocked = dialog.open || ended;
        if (gamePtr.blocked) gamePtr.left = gamePtr.right = gamePtr.leftUp = false;

        // Zoom / pan, then the board as the camera shows it. The zoomed maze can reach under
        // the top bar and the panel, so only the board area counts as "on the board".
        updateBoardCamera(camera, L.board, L.boardArea, rowsN, colsN, gamePtr, gamePtr.blocked);
        const BoardLayout board = cameraLayout(camera, L.board, L.boardArea, rowsN, colsN);
        pair<int, int> hover = NO_CELL;
        int r = -1, c = -1;
        if (!gamePtr.blocked && !gamePtr.gesture && CheckCollisionPointRec(gamePtr.pos, L.boardArea) &&
            screenToCell(board, gamePtr.pos, rowsN, colsN, r, c))
            hover = {r, c};
        // A touch only acts on the board if it started there (not on a button next to it)
        const bool pressOnBoard = CheckCollisionPointRec(gamePtr.pressPos, L.boardArea) &&
                                  CheckCollisionPointRec(gamePtr.pressPos, board.maze);

        if (gamePtr.right && (modes.any() || picked.first >= 0)) {
            modes.clear();
            picked = NO_CELL;
            gamePtr.right = false;
        }
        // Moves the picked-up item to the clicked / tapped cell, if it may go there
        const bool canDropPicked = picked.first >= 0 && hover.first >= 0 && hover != picked && g->canBuildAt(r, c) &&
                                   g->getMoveCooldown(picked.first, picked.second) == 0;
        if (gamePtr.touch) {
            // Touch: the finger aims (the blueprint shows under it); lifting it acts on that cell.
            // A pinch (a second finger) cancels the tap.
            // Pressing on an item (with no tool or picked-up item) starts a drag, handled below
            if (gamePtr.left && !gamePtr.gesture && hover.first >= 0 && pressOnBoard && !modes.any() &&
                picked.first < 0 && isItem(maze[r][c])) {
                dragFrom = hover;
                dragged = false;
                gamePtr.left = false;
            }
            if (gamePtr.leftUp && !gamePtr.gesture && hover.first >= 0 && pressOnBoard && dragFrom.first < 0) {
                if (picked.first >= 0) {
                    if (canDropPicked) {
                        session.orderMove(picked, hover);
                        picked = NO_CELL;
                    }
                } else if (modes.breaking) {
                    if (isItem(maze[r][c])) session.orderBreak(hover);
                } else if (modes.turret || modes.chain) {
                    const int kind = modes.turret ? Game::TURRET : Game::CHAIN;
                    if (g->canBuildAt(r, c) && g->canAfford(kind) && g->hasItemRoom()) session.orderBuild(kind, hover);
                } else if (isItem(maze[r][c])) {
                    openItemDialog(dialog, hover, maze[r][c] == Game::TURRET);
                }
                gamePtr.leftUp = false;
            }
        } else if (gamePtr.left && hover.first >= 0) {
            if (picked.first >= 0) {
                if (canDropPicked) {
                    session.orderMove(picked, hover);
                    picked = NO_CELL;
                }
                gamePtr.left = false;
            } else if (modes.breaking) {
                // Break mode stays on, so the player can keep breaking items
                if (isItem(maze[r][c])) session.orderBreak(hover);
                gamePtr.left = false;
            } else if (modes.turret || modes.chain) {
                // Placing stays on, so the player can keep ordering the same item
                const int kind = modes.turret ? Game::TURRET : Game::CHAIN;
                if (g->canBuildAt(r, c) && g->canAfford(kind) && g->hasItemRoom()) session.orderBuild(kind, hover);
                gamePtr.left = false;
            } else if (isItem(maze[r][c])) {
                dragFrom = hover;
                dragged = false;
                gamePtr.left = false;
            }
        }

        // Dragging an item with the mouse or a finger. It is called off by a tool, a right click,
        // a dialog / end card, a second finger (pinch), or the item disappearing (a tick may have
        // changed the maze).
        if (dragFrom.first >= 0) {
            const int kindFrom = maze[dragFrom.first][dragFrom.second];
            if (gamePtr.blocked || modes.any() || gamePtr.right || gamePtr.gesture || !isItem(kindFrom)) {
                dragFrom = NO_CELL;
                gamePtr.right = false;
            } else {
                if (hover.first >= 0 && hover != dragFrom) dragged = true;
                if (gamePtr.leftUp) {
                    if (!dragged) {
                        // A plain tap always opens the dialog (it has the Move button); a click
                        // only when there is an upgrade to buy
                        if (gamePtr.touch || g->canUpgrade(dragFrom.first, dragFrom.second))
                            openItemDialog(dialog, dragFrom, kindFrom == Game::TURRET);
                    } else if (hover.first >= 0 && hover != dragFrom && g->canBuildAt(r, c) &&
                               g->getMoveCooldown(dragFrom.first, dragFrom.second) == 0) {
                        session.orderMove(dragFrom, hover);
                    }
                    dragFrom = NO_CELL;
                    gamePtr.leftUp = false;
                } else if (!gamePtr.down) {
                    dragFrom = NO_CELL; // the release happened while the window lost focus
                }
            }
        }
        const bool moving = dragFrom.first >= 0 && dragged;
        const pair<int, int> movingFrom = moving ? dragFrom : picked;
        if (hover.first >= 0 && !modes.any() && (isItem(maze[r][c]) || picked.first >= 0)) gamePtr.hand = true;
        if (ended) modes.clear();

        BuildPreview preview;
        preview.kind = modes.turret ? Game::TURRET : modes.chain ? Game::CHAIN : Game::SPACE;
        preview.cell = hover;
        preview.affordable = g->canAfford(preview.kind) && g->hasItemRoom();
        preview.buildable = hover.first >= 0 && g->canBuildAt(hover.first, hover.second);
        preview.breaking = modes.breaking;
        if (dialog.open) preview.upgrading = dialog.cell;
        if (movingFrom.first >= 0) {
            // A move costs nothing, so it is always "affordable"
            preview.kind = maze[movingFrom.first][movingFrom.second];
            preview.affordable = true;
            preview.moving = movingFrom;
            if (g->getMoveCooldown(movingFrom.first, movingFrom.second) > 0) preview.buildable = false; // drawn as a red "can't drop here" cell
        }

        BeginDrawing();
        ClearBackground(theme::bg0);
        beginView();
        drawBackground(time);
        // The board, cut to its area when zoomed in; the level banner spans the whole board area
        beginViewScissor(L.boardArea);
        scene.draw(board, preview, now, true, false);
        EndScissorMode();
        scene.drawBanner(L.board);

        // Top bar: Menu at its right end; while a tool or a move is on, Cancel next to it;
        // while zoomed in, Zoom out next to that
        const float btnH = 38;
        const float btnY = L.topBar.y + L.topBar.height / 2 - btnH / 2;
        const Rectangle menuBtn = {L.topBar.x + L.topBar.width - 110, btnY, 110, btnH};
        const bool cancellable = modes.any() || picked.first >= 0;
        const Rectangle cancelBtn = {menuBtn.x - 12 - 170, btnY, 170, btnH};
        const bool zoomed = camera.zoom > 1.01f;
        const float fitX = (cancellable ? cancelBtn.x : menuBtn.x) - 12 - 140;
        const Rectangle fitBtn = {fitX, btnY, 140, btnH};
        drawTopBar(L.topBar, *g, time, L.topBar.x + L.topBar.width - (zoomed ? fitBtn.x : cancellable ? cancelBtn.x : menuBtn.x) + 16);
        if (textButton(menuBtn, "Menu", theme::textMid, menuAnim, gamePtr, dt)) toMenu = true;
        if (cancellable && textButton(cancelBtn, picked.first >= 0 ? "Cancel move" : "Cancel tool", theme::red, cancelAnim, gamePtr, dt)) {
            modes.clear();
            picked = NO_CELL;
        }
        if (zoomed && textButton(fitBtn, "Zoom out", theme::blueprint, fitAnim, gamePtr, dt)) {
            camera.zoom = 1.0f;
            camera.center = {-1.0f, -1.0f};
        }

        const PanelResult pr = drawSidePanel(L.panel, *g, modes, statusFor(*g, modes, preview, gamePtr.touch, picked.first >= 0),
                                             highScore, panelAnims, gamePtr, dt, time);
        if (pr.toggleTurret) modes.toggle(modes.turret);
        if (pr.toggleChain) modes.toggle(modes.chain);
        if (pr.toggleBreak) modes.toggle(modes.breaking);
        if (pr.expandCap) session.orderExpandCap();
        const Vector2 hintAt = {L.boardArea.x + L.boardArea.width / 2, viewHeight() - 18};
        if (gamePtr.touch)
            drawHintLine("two fingers: zoom / pan    tap a wall to build    tap an item: upgrade    drag an item: move    two-finger tap or Cancel: stop",
                         hintAt, L.boardArea.width);
        else
            drawHintLine("[1] turret   [2] chain   [3] break   [4] expand cap    click an item: upgrade    drag an item: move    "
                         "wheel: zoom    middle drag: pan    right click / Esc: cancel    Q: menu",
                         hintAt, L.boardArea.width);

        bool hand = gamePtr.hand;
        if (dialog.open) {
            ptr.hand = false;
            // The click / tap that opened the dialog must not also count as one outside it
            if (!dialogWasOpen) ptr.left = ptr.right = ptr.leftUp = false;
            runUpgradeDialog(dialog, *g, session, ptr, dt, time);
            if (dialog.moveRequested) {
                dialog.moveRequested = false;
                modes.clear();
                picked = dialog.cell;
            }
            hand = ptr.hand;
        } else if (ended) {
            ptr.hand = false;
            if (runEndCard(*g, highScore, endAnim, ptr, dt, time, endShown)) toMenu = true;
            hand = ptr.hand;
        }
        endView();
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
#ifdef __EMSCRIPTEN__
const int MENU_ITEMS = 2; // a web page can't close its own tab: no QUIT button
#else
const int MENU_ITEMS = 3;
#endif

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

        updateView();
        demo->update(now);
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
        if (drawPortraitFrame(time)) continue;

        // Skip the keyboard on the first frame: the Q / Esc that left a game is still
        // "pressed" here (raylib only polls input at EndDrawing), and would quit the app.
        if (!firstFrame) {
            if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W)) selected = (selected + MENU_ITEMS - 1) % MENU_ITEMS;
            if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) selected = (selected + 1) % MENU_ITEMS;
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) return selected;
            if (MENU_ITEMS > MENU_QUIT && (IsKeyPressed(KEY_Q) || IsKeyPressed(KEY_ESCAPE))) return MENU_QUIT;
        }
        firstFrame = false;

        const float W = viewWidth();
        const float H = viewHeight();
        const auto& maze = g->getMaze();
        const BoardLayout board = fitBoard({0, 0, W, H}, (int)maze.size(), (int)maze[0].size(), 40);

        BeginDrawing();
        ClearBackground(theme::bg0);
        beginView();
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
        // The mouse selects what it moves over; a finger selects what it presses
        for (int i = 0; i < MENU_ITEMS; i++)
            if (CheckCollisionPointRec(ptr.pos, rects[i]) && (ptr.down || Vector2Length(GetMouseDelta()) > 0.0f)) selected = i;
        int choice = -1;
        if (menuButton(rects[0], "STORY MODE", "3 levels  -  clear them all to win", theme::gold, selected == 0, anims[0], ptr, dt)) choice = MENU_STORY;
        if (menuButton(rects[1], "INFINITY MODE", bestText, theme::magenta, selected == 1, anims[1], ptr, dt)) choice = MENU_INFINITY;
        if (MENU_ITEMS > MENU_QUIT &&
            menuButton(rects[2], "QUIT", "leave the game", theme::red, selected == 2, anims[2], ptr, dt)) choice = MENU_QUIT;

        string hint = "Up / Down or mouse: choose     Enter / click: start";
        if (MENU_ITEMS > MENU_QUIT) hint += "     Q: quit";
        if (ptr.touch) hint = "tap a mode to start";
        drawTextCentered(hint, {W / 2, H - 34}, 16, theme::textLo, false);
        endView();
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
#ifdef __EMSCRIPTEN__
    // In a browser updateView() sizes the canvas to the page; raylib's own resizing and
    // HighDPI handling would fight it. WindowShouldClose() paces the frames there.
    SetConfigFlags(FLAG_MSAA_4X_HINT);
    InitWindow(1440, 900, "Shifting Maze");
#else
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | FLAG_WINDOW_HIGHDPI);
    InitWindow(1440, 900, "Shifting Maze");
    SetWindowMinSize(640, 420); // smaller windows than the layout needs are drawn scaled down
    SetTargetFPS(60);
#endif
    SetExitKey(KEY_NULL); // Esc is handled by the game (cancel / back to the menu)
#ifdef __EMSCRIPTEN__
    inputTracker.touchMode = webPrefersTouch() != 0;
    webTouchInstall();
#endif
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
                cerr << "Could not save the high score" << endl;
        }
    }

    unloadEnemyImages();
    unloadCoreImages();
    unloadFonts();
    CloseWindow();
    return 0;
}
