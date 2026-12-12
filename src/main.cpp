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
#include <deque>
#include <fstream>
#include "game.h"
using namespace std;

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

// Draw the Origin Shift on one cell while a maze shift is playing:
// the origin itself is a pulsing magenta marker.
// Like the other effects, it changes the glyph and colours before they are applied.
void renderOriginEffect(string& glyph, ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                        const Game& game, int i, int j) {
    using namespace ftxui;
    if (!game.isShifting()) return;
    const bool hasEnemy = glyph.rfind("●", 0) == 0;

    if (game.getOrigin() == make_pair(i, j)) {
        static const Color pulseBg[2] = { Color::RGB(230, 70, 230), Color::RGB(140, 40, 170) };
        if (!hasEnemy) {
            glyph = "◉ ";
            fg = Color::RGB(255, 255, 255);
        }
        bg = pulseBg[game.getTick() % 2];
        isBold = true;
    }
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
    bool buildable = false;         // the hovered cell is a wall that isn't near a spawn point
    bool breaking = false;          // true in break mode: the hovered item is marked for removal
    pair<int, int> upgrading = {-1, -1}; // turret whose upgrade dialog is open, {-1, -1} if none
};

// Mark the turret whose upgrade dialog is open with a blinking gold background,
// keeping its glyph. Like the other effects, it changes the colours before they are applied.
void renderUpgradeSelection(ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                            int i, int j, const BuildPreview& preview, int tick) {
    using namespace ftxui;
    if (preview.upgrading != make_pair(i, j)) return;
    fg = Color::RGB(40, 25, 0);
    bg = tick % 4 < 2 ? Color::RGB(255, 210, 60) : Color::RGB(200, 150, 30);
    isBold = true;
}

// Draw the break-mode marker on the hovered cell: a turret or chain keeps its glyph
// on a red background (it is what will be removed); any other cell gets a red cross.
// Like the other effects, it changes the colours before they are applied.
void renderBreakPreview(string& glyph, ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                        const vector<vector<int>>& maze, int i, int j, const BuildPreview& preview) {
    using namespace ftxui;
    if (!preview.breaking || preview.cell != make_pair(i, j)) return;
    const int cell = maze[i][j];
    if (cell == Game::TURRET || cell == Game::CHAIN) {
        glyph = cell == Game::TURRET ? "▲ " : "∞ ";
        fg = Color::RGB(255, 230, 230);
        bg = Color::RGB(170, 30, 40);
    } else {
        glyph = "✕ ";
        fg = Color::RGB(255, 90, 90);
        bg = Color::RGB(70, 15, 20);
    }
    isBold = true;
}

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
    const bool valid = preview.buildable;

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

// What the builder looks like on one cell, gathered by render() from game.getPlayer()
struct PlayerCellInfo {
    int flightStep = -1;     // step along the planned flight still ahead, -1 = not on it
    int trailAge = -1;       // 0 = just left this cell, -1 = not on the trail
    int siteKind = -1;       // Game::TURRET / Game::CHAIN if a build is queued here, else -1
    bool currentSite = false;// the site the player is working on right now
    bool isPlayer = false;   // the player is on this cell
};

// Walls and the items built on them: a cell the player can only fly over
bool isWallLike(int cell) {
    return cell == Game::WALL || cell == Game::TURRET || cell == Game::CHAIN;
}

// Draw the builder on one cell. Called last, so the player is always on top.
// - flight line: marching yellow dots on floor; over walls the wall glyph is kept but
//   recoloured yellow, so the line stays visible while the maze stays readable
// - trail: a purple tint behind the player that fades out
// - build sites: a blueprint ghost of the item; the current target blinks
// - player: a bold star, with a darker "shadow" background while flying over a wall,
//   and a spinner while it is building
void renderPlayerEffect(string& glyph, ftxui::Color& fg, ftxui::Color& bg, bool& isBold,
                        int cell, const PlayerCellInfo& info, int buildProgress, int tick) {
    using namespace ftxui;
    const bool hasEnemy = glyph.rfind("●", 0) == 0;

    if (info.trailAge >= 0 && info.trailAge < PLAYER_TRAIL) {
        static const Color trailBg[PLAYER_TRAIL] = {
            Color::RGB(90, 50, 130), Color::RGB(65, 38, 95), Color::RGB(42, 28, 62), Color::RGB(28, 22, 40),
        };
        bg = trailBg[info.trailAge];
    }

    if (info.flightStep >= 0 && !hasEnemy) {
        const bool lit = (info.flightStep + tick) % 3 == 0; // dots march towards the site
        const Color lineFg = lit ? Color::RGB(255, 230, 90) : Color::RGB(170, 140, 40);
        if (glyph == "  " || glyph == "· ") glyph = "• ";
        fg = lineFg;
        if (lit) isBold = true;
    }

    if (info.siteKind >= 0 && cell == Game::WALL) {
        glyph = info.siteKind == Game::TURRET ? "▲ " : "∞ ";
        fg = info.siteKind == Game::TURRET ? Color::RGB(255, 190, 120) : Color::RGB(180, 240, 255);
        bg = (info.currentSite && tick % 2 == 0) ? Color::RGB(50, 90, 180) : Color::RGB(30, 60, 130);
        isBold = info.currentSite;
    }

    if (info.isPlayer) {
        static const string spinner[4] = {"◐ ", "◓ ", "◑ ", "◒ "};
        glyph = info.currentSite ? spinner[buildProgress % 4] : "✦ ";
        fg = Color::RGB(255, 255, 255);
        bg = isWallLike(cell) ? Color::RGB(80, 30, 110) : Color::RGB(150, 60, 200);
        isBold = true;
    }
}

// Per-cell builder info for the whole maze
vector<vector<PlayerCellInfo>> playerCells(const Player& player, int rowsN, int colsN) {
    vector<vector<PlayerCellInfo>> info(rowsN, vector<PlayerCellInfo>(colsN));
    const auto& flight = player.getFlight();
    for (int k = player.getFlightIdx(); k < (int)flight.size(); k++)
        info[flight[k].first][flight[k].second].flightStep = k - player.getFlightIdx();
    const auto& trail = player.getTrail();
    for (int k = (int)trail.size() - 1; k >= 0; k--) // newest last, so it wins
        info[trail[k].first][trail[k].second].trailAge = k;
    const auto& jobs = player.getJobs();
    for (int k = 0; k < (int)jobs.size(); k++)
        info[jobs[k].cell.first][jobs[k].cell.second].siteKind = jobs[k].kind;
    if (!jobs.empty()) info[jobs.front().cell.first][jobs.front().cell.second].currentSite = true;
    info[player.getPos().first][player.getPos().second].isPlayer = true;
    return info;
}

// Infinity mode only: the current level against the saved record, for the side panel
ftxui::Element infinityScore(const Game& game, int highScore) {
    using namespace ftxui;
    if (!game.isInfinite()) return text("");
    const int level = game.getLevel() + 1;
    const Color magenta = Color::RGB(230, 90, 230);
    Element best = level > highScore
        ? text("NEW BEST!") | bold | color(Color::RGB(90, 255, 120))
        : text("best: level " + to_string(highScore)) | dim;
    return vbox({
        separator(),
        hbox({text("∞ Level: ") | color(magenta), text(to_string(level)) | bold}) | center,
        best | center,
    });
}

// One line describing what the builder is doing, for the side panel
ftxui::Element playerStatus(const Player& player) {
    using namespace ftxui;
    const Color purple = Color::RGB(200, 130, 255);
    const auto& jobs = player.getJobs();
    string what;
    if (jobs.empty()) what = "idle";
    else if (player.isFlying())
        what = "flying -> (" + to_string(jobs.front().cell.first) + "," + to_string(jobs.front().cell.second) + ")";
    else what = "building " + to_string(player.getBuildProgress()) + "/" + to_string(BUILD_TICKS);
    return vbox({
        hbox({text("✦ Builder: ") | color(purple), text(what) | bold}) | center,
        text("queue: " + to_string(jobs.size())) | dim | center,
    });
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

    const vector<vector<PlayerCellInfo>> playerInfo = playerCells(game.getPlayer(), rowsN, colsN);
    const int buildProgress = game.getPlayer().getBuildProgress();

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
                case Game::TURRET: {
                    // Upgraded turrets get their own glyph: ⌖ sniper scope, ≡ LMG barrels
                    const Item* item = game.itemAt(i, j);
                    const string name = item ? item->getName() : itemType[0];
                    glyph = name == itemType[2] ? "⌖ " : name == itemType[3] ? "≡ " : "▲ ";
                    fg = turretFg;
                    bg = turretBg;
                    isBold = true;
                    break;
                }
                case Game::CHAIN: {
                    // An Electric Fence crackles: its bolt glyph flickers every other tick
                    const Item* item = game.itemAt(i, j);
                    const bool fence = item && item->getName() == itemType[4];
                    glyph = fence ? (game.getTick() % 2 == 0 ? "ϟ " : "ϟ·") : "∞ ";
                    fg = fence ? Color::RGB(255, 240, 120) : chainFg;
                    bg = chainBg;
                    isBold = true;
                    break;
                }
                default:
                    break;
                }
            }

            // Path dots go under every other effect.
            renderPathEffect(glyph, fg, cell, pathStep[i][j], game.getTick());
            // Shift first, so combat effects stay visible on top of it.
            // Slow next, so a turret hit still flashes red on a slowed enemy
            renderShiftEffect(glyph, fg, bg, isBold, shiftAge[i][j], shiftOpened[i][j]);
            renderOriginEffect(glyph, fg, bg, isBold, game, i, j);
            renderSlowEffect(fg, bg, chainAge[i][j], slowedHere[i][j], game.getTick());
            renderAttackEffect(fg, bg, muzzleAge[i][j], hitAge[i][j]);
            renderBlueprint(glyph, fg, bg, isBold, maze, i, j, preview);
            renderBreakPreview(glyph, fg, bg, isBold, maze, i, j, preview);
            renderUpgradeSelection(fg, bg, isBold, i, j, preview, game.getTick());
            renderPlayerEffect(glyph, fg, bg, isBold, cell, playerInfo[i][j], buildProgress, game.getTick());
            Element e = text(glyph) | color(fg) | bgcolor(bg);
            if (isBold) e = e | bold;
            cells.push_back(e);
        }
        rows.push_back(hbox(std::move(cells)));
    }

    // Title bar doubles as a status line (it sits in the border, so it takes no extra rows)
    auto title = hbox({
        text(game.isInfinite() ? " MAZE ∞ " : " MAZE ") | bold | color(Color::White),
        text("│ level: ") | color(Color::GrayLight),
        text(to_string(game.getLevel() + 1)) | bold | color(Color::White),
        text(" │ core: ") | color(Color::GrayLight),
        text(to_string(game.getCoreHealth()) + "/" + to_string(CORE_HEALTH)) | bold | color(spawnFg),
        text(" │ enemies: ") | color(Color::GrayLight),
        text(to_string(game.getEnemies().size())) | bold | color(enemyFg),
        text(" │ money: ") | color(Color::GrayLight),
        text("$" + to_string(game.getMoney())) | bold | color(coreFg),
        game.isShifting() ? text(" │ ◉ MAZE SHIFTING") | bold | color(Color::RGB(230, 90, 230)) : text(""),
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

// Button click: toggle one mode (turret / chain / break), and switch the other two off
struct TogglePlacing {
    bool& mode;
    bool& otherA;
    bool& otherB;
    void operator()() const {
        mode = !mode;
        if (mode) {
            otherA = false;
            otherB = false;
        }
    }
};

// Look of the break button: shows the refund rate, and is highlighted red while breaking
struct BreakButtonLook {
    const bool& breaking;
    ftxui::Element operator()(const ftxui::EntryState& s) const {
        using namespace ftxui;
        auto box = vbox({
            text(" ✕ BREAK ") | bold | center,
            text(" refund " + to_string(BREAK_REFUND_PERCENT) + "% ") | center,
            text(breaking ? " click items " : " break item ") | center,
        }) | border;
        if (breaking) box = box | color(Color::RGB(255, 120, 120)) | bgcolor(Color::RGB(70, 15, 20));
        if (s.focused) box = box | inverted;
        return box;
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

// One upgrade request from the UI thread, applied by the game thread
struct UpgradeOrder {
    pair<int, int> cell;
    int upgrade; // Game::UPGRADE_SNIPER, UPGRADE_LMG or UPGRADE_FENCE
};

// Look of an upgrade choice in the upgrade dialog: name, stats and price,
// greyed out with a red price when the player can't afford it
struct UpgradeButtonLook {
    string label;           // e.g. " ⌖ SNIPER "
    vector<string> stats;   // one line each
    const int& money;       // the player's money, refreshed by the UI on every frame
    int cost;
    ftxui::Color fg;
    ftxui::Color bg;
    ftxui::Element operator()(const ftxui::EntryState& s) const {
        using namespace ftxui;
        const bool affordable = money >= cost;
        Elements lines;
        lines.push_back(text(label) | bold | center);
        lines.push_back(separator());
        for (const string& line : stats) lines.push_back(text(" " + line + " "));
        lines.push_back(separator());
        if (affordable) lines.push_back(text(" $" + to_string(cost) + " ") | bold | color(Color::RGB(255, 210, 60)) | center);
        else lines.push_back(text(" need $" + to_string(cost) + " ") | color(Color::RGB(255, 90, 90)) | center);
        auto box = vbox(std::move(lines)) | border;
        if (!affordable) box = box | dim;
        else box = box | color(fg) | bgcolor(bg);
        if (s.focused || s.active) box = box | inverted;
        return box;
    }
};

// Look of the dialog's cancel button
struct CancelButtonLook {
    ftxui::Element operator()(const ftxui::EntryState& s) const {
        using namespace ftxui;
        auto box = text(" Cancel ") | center | border;
        if (s.focused || s.active) box = box | inverted;
        return box;
    }
};

// Upgrade button click: queue the upgrade for the game thread and close the dialog.
// The game thread re-checks money and the turret, so a stale click can't overspend.
struct RequestUpgrade {
    int upgrade;
    const pair<int, int>& cell;
    const int& money;
    int cost;
    vector<UpgradeOrder>& pending;
    mutex& pendingMutex;
    bool& show;
    void operator()() const {
        if (money < cost) return; // keep the dialog open, the price is shown in red
        {
            lock_guard<mutex> lock(pendingMutex);
            pending.push_back({cell, upgrade});
        }
        show = false;
    }
};

// Cancel button click: close the dialog without upgrading
struct CloseDialog {
    bool& show;
    void operator()() const { show = false; }
};

// The upgrade dialog's frame: title, the upgrade choices for the clicked item
// (Sniper / LMG for a turret, Electric Fence for a chain), cancel, and a hint line
struct UpgradeDialogLook {
    ftxui::Component sniperButton;
    ftxui::Component lmgButton;
    ftxui::Component fenceButton;
    ftxui::Component cancelButton;
    const pair<int, int>& cell;
    const bool& forTurret; // true: the dialog is for a turret, false: for a chain
    ftxui::Box& dialogBox; // filled in on every frame, so clicks outside can close the dialog
    ftxui::Element operator()() const {
        using namespace ftxui;
        const Color gold = Color::RGB(255, 210, 60);
        Element choices = forTurret ? hbox({sniperButton->Render(), text(" "), lmgButton->Render()})
                                    : fenceButton->Render();
        return vbox({
            text(forTurret ? " UPGRADE TURRET " : " UPGRADE CHAIN ") | bold | color(gold) | center,
            text("at (" + to_string(cell.first) + ", " + to_string(cell.second) + ") - choose one, it can't be undone") | dim | center,
            separator(),
            choices | center,
            cancelButton->Render() | center,
            text("esc / right click / click outside: cancel") | dim | center,
        }) | borderDouble | color(Color::RGB(255, 230, 150)) | bgcolor(Color::RGB(25, 22, 35)) | reflect(dialogBox);
    }
};

// Keys and clicks for the open upgrade dialog: Esc, right click,
// or a left click outside the dialog close it. Everything else goes to its buttons.
struct UpgradeDialogEvents {
    bool& show;
    const ftxui::Box& dialogBox;
    bool operator()(ftxui::Event e) const {
        using namespace ftxui;
        if (e == Event::Escape) {
            show = false;
            return true;
        }
        if (e.is_mouse() && e.mouse().motion == Mouse::Pressed) {
            const bool outside = !dialogBox.Contain(e.mouse().x, e.mouse().y);
            if (e.mouse().button == Mouse::Right || (e.mouse().button == Mouse::Left && outside)) {
                show = false;
                return true;
            }
        }
        return false;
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

// MENU_
enum MenuChoice { MENU_NONE = -1, MENU_STORY = 0, MENU_INFINITY = 1, MENU_QUIT = 2 };

// Menu button click: remember the choice and close the menu
struct ChooseMenu {
    int& choice;
    int value;
    ftxui::ScreenInteractive& screen;
    void operator()() const {
        choice = value;
        screen.Exit();
    }
};

// Look of a menu button: a wide box with a title and a one-line description,
// lit up in its own colour while it is focused (keyboard) or hovered (mouse)
struct MenuButtonLook {
    string title;
    string description;
    ftxui::Color fg;
    ftxui::Color bg;
    ftxui::Element operator()(const ftxui::EntryState& s) const {
        using namespace ftxui;
        const bool lit = s.focused || s.active;
        auto box = vbox({
            text((lit ? "▶ " : "  ") + title + (lit ? " ◀" : "  ")) | bold | center,
            text(description) | center | (lit ? nothing : dim),
        }) | size(WIDTH, EQUAL, 46) | border;
        if (lit) box = box | color(fg) | bgcolor(bg);
        else box = box | color(Color::GrayLight);
        return box;
    }
};

// The menu screen: title, the three buttons and a key hint
struct MenuLook {
    ftxui::Component buttons;
    ftxui::Element operator()() const {
        using namespace ftxui;
        const Color wallFg = Color::RGB(90, 140, 255);
        const Color gold = Color::RGB(255, 210, 60);
        auto title = vbox({
            text("┏━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━┓") | color(wallFg),
            hbox({text("┃") | color(wallFg), text("    ◆  S H I F T I N G   M A Z E  ◆    ") | bold | color(gold),
                  text("┃") | color(wallFg)}),
            text("┗━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━┛") | color(wallFg),
        });
        return vbox({
            title | center,
            text("defend the core while the maze rewires itself") | dim | center,
            text(""),
            buttons->Render() | center,
            text(""),
            text("↑/↓ or mouse: choose   enter / click: start   q: quit") | dim | center,
        }) | center | bgcolor(Color::RGB(18, 18, 28));
    }
};

// q / Esc on the menu quits the game
struct MenuEvents {
    int& choice;
    ftxui::ScreenInteractive& screen;
    bool operator()(ftxui::Event e) const {
        using namespace ftxui;
        if (e == Event::Character('q') || e == Event::Escape) {
            choice = MENU_QUIT;
            screen.Exit();
            return true;
        }
        return false;
    }
};

// Show the menu until the player picks something. Returns a MenuChoice.
int runMenu(ftxui::ScreenInteractive& screen, int highScore) {
    using namespace ftxui;
    int choice = MENU_NONE;
    const string bestText = highScore > 0 ? "best: level " + to_string(highScore) : "no record yet";

    ButtonOption storyOpt;
    storyOpt.transform = MenuButtonLook{"STORY MODE", "3 levels - clear them all to win",
                                        Color::RGB(255, 210, 60), Color::RGB(70, 55, 0)};
    ButtonOption infinityOpt;
    infinityOpt.transform = MenuButtonLook{"∞ INFINITY MODE", "endless levels - " + bestText,
                                           Color::RGB(230, 90, 230), Color::RGB(60, 20, 70)};
    ButtonOption quitOpt;
    quitOpt.transform = MenuButtonLook{"QUIT", "leave the game",
                                       Color::RGB(255, 90, 90), Color::RGB(70, 15, 20)};

    auto buttons = Container::Vertical({
        Button("Story", ChooseMenu{choice, MENU_STORY, screen}, storyOpt),
        Button("Infinity", ChooseMenu{choice, MENU_INFINITY, screen}, infinityOpt),
        Button("Quit", ChooseMenu{choice, MENU_QUIT, screen}, quitOpt),
    });
    auto menu = CatchEvent(Renderer(buttons, MenuLook{buttons}), MenuEvents{choice, screen});
    screen.Loop(menu);
    return choice == MENU_NONE ? MENU_QUIT : choice;
}

// Play one game (story or infinity) until the player presses q / Esc.
// Returns the score: the level reached (1-based).
// highScore is the saved infinity record, shown in the side panel.
int runGame(ftxui::ScreenInteractive& screen, bool infinite, int highScore) {
    using namespace ftxui;

    Game game(21, 41, 30, infinite);
    game.generateMaze();

    // The UI draws a snapshot of the game, so it never waits on a game tick
    mutex snapshotMutex;
    shared_ptr<const Game> snapshot = make_shared<Game>(game);

    // Turret placement: the UI thread only queues requests; the game thread applies them,
    // so the game state is only ever changed by one thread.
    bool placingTurret = false;            // UI thread only
    bool placingChain = false;             // UI thread only
    bool placingBreak = false;             // UI thread only: break mode
    vector<BuildJob> pendingOrders;        // guarded by snapshotMutex
    vector<pair<int, int>> pendingBreaks;  // guarded by snapshotMutex: cells to break
    Box mazeBox;                           // filled in by render() on every frame
    pair<int, int> hoverCell = {-1, -1};   // UI thread only: maze cell under the mouse

    int shownMoney = game.getMoney();      // UI thread only: money in the snapshot being drawn

    // Upgrade dialog: clicking a plain turret / chain opens it, the game thread applies the choice
    bool showUpgrade = false;              // UI thread only: dialog open
    pair<int, int> upgradeCell = {-1, -1}; // UI thread only: item the dialog is for
    bool upgradingTurret = false;          // UI thread only: the dialog shows turret upgrades
    bool upgradingChain = false;           // UI thread only: the dialog shows chain upgrades
    vector<UpgradeOrder> pendingUpgrades;  // guarded by snapshotMutex
    Box dialogBox;                         // filled in by the dialog on every frame

    const int sniperCost = game.upgradeCostOf(Game::UPGRADE_SNIPER);
    const int lmgCost = game.upgradeCostOf(Game::UPGRADE_LMG);

    ButtonOption sniperOpt;
    sniperOpt.transform = UpgradeButtonLook{
        " ⌖ SNIPER ",
        {"range  " + to_string(SNIPER_RANGE), "damage " + to_string(SNIPER_DAMAGE),
         "reload " + to_string(SNIPER_COOLDOWN) + " ticks", "hits the toughest", "enemy in range"},
        shownMoney, sniperCost, Color::RGB(255, 140, 40), Color::RGB(60, 30, 10)};
    auto sniperButton = Button("Sniper",
        RequestUpgrade{Game::UPGRADE_SNIPER, upgradeCell, shownMoney, sniperCost, pendingUpgrades, snapshotMutex, showUpgrade},
        sniperOpt);

    ButtonOption lmgOpt;
    lmgOpt.transform = UpgradeButtonLook{
        " ≡ LMG ",
        {"range  " + to_string(LMG_RANGE), "damage " + to_string(LMG_DAMAGE) + " x " + to_string(LMG_BULLETS),
         "reload " + to_string(LMG_COOLDOWN) + " tick", "sprays the closest", "enemies in range"},
        shownMoney, lmgCost, Color::RGB(255, 140, 40), Color::RGB(60, 30, 10)};
    auto lmgButton = Button("LMG",
        RequestUpgrade{Game::UPGRADE_LMG, upgradeCell, shownMoney, lmgCost, pendingUpgrades, snapshotMutex, showUpgrade},
        lmgOpt);

    const int fenceCost = game.upgradeCostOf(Game::UPGRADE_FENCE);
    ButtonOption fenceOpt;
    fenceOpt.transform = UpgradeButtonLook{
        " ϟ ELECTRIC FENCE ",
        {"range  " + to_string(FENCE_RANGE), "slow   " + to_string(FENCE_SLOW) + " (chain: " + to_string(CHAIN_SLOW) + ")",
         "shock  " + to_string(FENCE_DAMAGE) + " every tick", "slows and shocks", "every enemy in range"},
        shownMoney, fenceCost, Color::RGB(255, 240, 120), Color::RGB(10, 35, 55)};
    auto fenceButton = Button("Electric Fence",
        RequestUpgrade{Game::UPGRADE_FENCE, upgradeCell, shownMoney, fenceCost, pendingUpgrades, snapshotMutex, showUpgrade},
        fenceOpt);

    ButtonOption cancelOpt;
    cancelOpt.transform = CancelButtonLook{};
    auto cancelButton = Button("Cancel", CloseDialog{showUpgrade}, cancelOpt);

    // Maybe() hides the choices that don't belong to the clicked item from events too,
    // so a hidden button can never be clicked or focused
    auto upgradeDialog = Renderer(
        Container::Vertical({
            Container::Horizontal({Maybe(sniperButton, &upgradingTurret), Maybe(lmgButton, &upgradingTurret)}),
            Maybe(fenceButton, &upgradingChain),
            cancelButton,
        }),
        UpgradeDialogLook{sniperButton, lmgButton, fenceButton, cancelButton, upgradeCell, upgradingTurret, dialogBox});
    upgradeDialog = CatchEvent(upgradeDialog, UpgradeDialogEvents{showUpgrade, dialogBox});

    ButtonOption turretOpt;
    turretOpt.transform = ItemButtonLook{" ▲ TURRET ", " place turret ", placingTurret, shownMoney,
                                         game.getTurretCost(), Color::RGB(255, 140, 40), Color::RGB(60, 30, 10)};
    auto turretButton = Button("Turret", TogglePlacing{placingTurret, placingChain, placingBreak}, turretOpt);

    ButtonOption chainOpt;
    chainOpt.transform = ItemButtonLook{" ∞ CHAIN ", " place chain ", placingChain, shownMoney,
                                        game.getChainCost(), Color::RGB(120, 220, 255), Color::RGB(10, 35, 55)};
    auto chainButton = Button("Chain", TogglePlacing{placingChain, placingTurret, placingBreak}, chainOpt);

    ButtonOption breakOpt;
    breakOpt.transform = BreakButtonLook{placingBreak};
    auto breakButton = Button("Break", TogglePlacing{placingBreak, placingTurret, placingChain}, breakOpt);

    auto buttons = Container::Vertical({turretButton, chainButton, breakButton});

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
        preview.buildable = hoverCell.first >= 0 && current->canBuildAt(hoverCell.first, hoverCell.second);
        preview.breaking = placingBreak;
        if (showUpgrade) preview.upgrading = upgradeCell;

        Element status = text(placingTurret ? "Placing: TURRET" : placingChain ? "Placing: CHAIN" : "Placing: OFF") | dim | center;
        if (placingBreak) {
            // Show the refund for the hovered item, if the mouse is on one
            int refund = 0;
            if (hoverCell.first >= 0)
                refund = current->refundOf(current->getMaze()[hoverCell.first][hoverCell.second]);
            if (refund > 0) status = text("Break: +$" + to_string(refund)) | bold | color(Color::RGB(255, 210, 60)) | center;
            else status = text("Breaking: click an item") | color(Color::RGB(255, 120, 120)) | center;
        }
        if (preview.kind != Game::SPACE && hoverCell.first >= 0 &&
            current->nearSpawn(hoverCell.first, hoverCell.second))
            status = text("Too close to a spawn!") | bold | color(Color::RGB(255, 90, 90)) | center;
        if (!preview.affordable) status = text("Not enough money!") | bold | color(Color::RGB(255, 90, 90)) | center;
        if (current->isGameOver())
            status = text(current->isInfinite() ? "GAME OVER - reached level " + to_string(current->getLevel() + 1)
                                                : "GAME OVER - core destroyed") | bold | color(Color::RGB(255, 60, 60)) | center;
        if (current->isWon()) status = text("YOU WIN - all levels cleared!") | bold | color(Color::RGB(90, 255, 120)) | center;
        auto sidePanel = vbox({
            hbox({text("Money: "), text("$" + to_string(shownMoney)) | bold | color(Color::RGB(255, 210, 60))}) | center,
            turretButton->Render(),
            chainButton->Render(),
            breakButton->Render(),
            status,
            separator(),
            playerStatus(current->getPlayer()),
            infinityScore(*current, highScore),
        });
        return vbox({
            hbox({
                render(*current, mazeBox, preview),
                text(" "),
                sidePanel,
            }) | center,
            text("q: menu   esc / right click: stop placing / breaking   click a turret / chain: upgrade   break: 80% refund") | dim | center,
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

            const bool placing = placingTurret || placingChain || placingBreak;
            const bool pressed = e.mouse().motion == Mouse::Pressed;

            // Right click stops placing / breaking
            if (placing && pressed && e.mouse().button == Mouse::Right) {
                placingTurret = false;
                placingChain = false;
                placingBreak = false;
                return true;
            }

            // Click on a turret / chain while break mode is on: break it right away.
            // Break mode stays on, so the player can keep breaking items.
            if (placingBreak && pressed && e.mouse().button == Mouse::Left && hoverCell.first >= 0) {
                if (maze[r][c] == Game::TURRET || maze[r][c] == Game::CHAIN)
                    pendingBreaks.push_back({r, c});
                return true;
            }

            // Click on a wall while placing mode is on: order a turret / chain there,
            // the builder flies over and builds it. Placing mode stays on, so the
            // player can keep ordering the same item.
            if (placing && pressed && e.mouse().button == Mouse::Left && hoverCell.first >= 0) {
                const int kind = placingTurret ? Game::TURRET : Game::CHAIN;
                if (snapshot->canBuildAt(r, c) && snapshot->canAfford(kind)) {
                    BuildJob job;
                    job.kind = kind;
                    job.cell = {r, c};
                    pendingOrders.push_back(job);
                }
                return true;
            }

            // Click on a plain turret / chain while no mode is on: open the upgrade dialog for it
            if (!placing && pressed && e.mouse().button == Mouse::Left && hoverCell.first >= 0 &&
                snapshot->canUpgrade(r, c)) {
                upgradeCell = {r, c};
                upgradingTurret = maze[r][c] == Game::TURRET;
                upgradingChain = !upgradingTurret;
                showUpgrade = true;
                return true;
            }
        }
        if (e == Event::Escape && (placingTurret || placingChain || placingBreak)) {
            placingTurret = false;
            placingChain = false;
            placingBreak = false;
            return true;
        }
        // Press q or Esc to go back to the menu (Ctrl+C quits)
        if (e == Event::Character('q') || e == Event::Escape) {
            screen.Exit();
            return true;
        }
        return false;
    });

    // The upgrade dialog sits on top of the game; while it is open it gets every event,
    // so map clicks and 'q' don't reach the game underneath
    ui = Modal(ui, upgradeDialog, &showUpgrade);

    // Game thread: run ticks and publish a new snapshot after each one
    atomic<bool> running = true;
    thread gameThread([&] {
        while (running) {
            vector<BuildJob> orders;
            vector<pair<int, int>> breaks;
            vector<UpgradeOrder> upgrades;
            {
                lock_guard<mutex> lock(snapshotMutex);
                orders.swap(pendingOrders);
                breaks.swap(pendingBreaks);
                upgrades.swap(pendingUpgrades);
            }
            // upgradeItem re-checks money and that the item is still a plain turret / chain
            for (const UpgradeOrder& u : upgrades) game.upgradeItem(u.cell.first, u.cell.second, u.upgrade);
            // breakItem re-checks the cell, so a double click can't refund twice
            for (const pair<int, int>& cell : breaks) game.breakItem(cell.first, cell.second);
            // orderBuild re-checks money, so rapid clicks can't overspend
            for (const BuildJob& job : orders) game.orderBuild(job.kind, job.cell.first, job.cell.second);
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
    return game.getLevel() + 1; // the game thread has stopped, so reading `game` is safe
}

int main() {
    // Fullscreen interactive screen: redraws at the right size whenever the terminal is resized
    auto screen = ftxui::ScreenInteractive::Fullscreen();

    int highScore = loadHighScore();

    // Menu -> game -> back to the menu, until the player quits from the menu.
    // After an infinity game, a better score is written to the high score file.
    for (int choice = runMenu(screen, highScore); choice != MENU_QUIT; choice = runMenu(screen, highScore)) {
        const bool infinite = choice == MENU_INFINITY;
        const int score = runGame(screen, infinite, highScore);
        if (infinite && score > highScore) {
            highScore = score;
            if (!saveHighScore(highScore))
                cerr << "Could not save the high score to " << HIGHSCORE_FILE << endl;
        }
    }
    return 0;
}
