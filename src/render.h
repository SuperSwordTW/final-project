#ifndef RENDER_H
#define RENDER_H

// Drawing for the raylib front end: colours, fonts, the item icons, the widgets,
// and Scene, which animates the game board between game ticks.

#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "raylib.h"
#include "game.h"

// THEME_
namespace theme {
const Color bg0       = {7, 9, 18, 255};       // window background, darkest
const Color bg1       = {16, 20, 40, 255};     // window background, lighter end of the gradient
const Color board     = {11, 14, 27, 255};     // maze floor
const Color boardEdge = {44, 58, 110, 255};
const Color panel     = {18, 22, 42, 235};
const Color panelEdge = {48, 60, 104, 255};
const Color wallBody  = {40, 74, 172, 255};
const Color wallCore  = {125, 175, 255, 255};
const Color wallGlow  = {60, 110, 255, 255};
const Color gold      = {255, 205, 70, 255};
const Color red       = {255, 84, 96, 255};
const Color green     = {90, 240, 140, 255};
const Color cyan      = {110, 220, 255, 255};
const Color yellow    = {255, 236, 110, 255};
const Color orange    = {255, 146, 52, 255};
const Color sniper    = {255, 96, 84, 255};
const Color lmg       = {255, 190, 60, 255};
const Color purple    = {178, 104, 255, 255};
const Color magenta   = {236, 92, 236, 255};
const Color blueprint = {80, 140, 255, 255};
const Color textHi    = {236, 240, 255, 255};
const Color textMid   = {176, 186, 214, 255};
const Color textLo    = {118, 128, 162, 255};

// One colour per corner spawn point (same order as Game::getSpawns():
// top-left, top-right, bottom-left, bottom-right); enemies and their paths use it.
// Each matches the enemy picture of that spawn (image/enemy_<colour>.png).
const Color spawnColors[4] = {
    {120, 240, 160, 255}, // green  - slime
    {230, 234, 245, 255}, // white  - ghost
    {196, 112, 100, 255}, // brown  - horned brute
    {170, 100, 245, 255}, // violet - snake
};
}

Color spawnColor(int spawn); // theme::spawnColors[spawn], wrapped into 0..3

// Colour helpers
Color mix(Color a, Color b, float t);      // t = 0 gives a, 1 gives b
Color fade(Color c, float alpha);          // multiplies the alpha by `alpha` (0..1)

// FONT_
void loadFonts();   // call once after InitWindow
void unloadFonts(); // call once before CloseWindow

// CORE_IMAGE_ pictures of the core: one while it stands, one just after it is hurt, one once it has fallen
void loadCoreImages();   // call once after InitWindow
void unloadCoreImages(); // call once before CloseWindow
// Draws the core picture centred on c, fitted in a `size` pixel square. Returns false if it isn't loaded.
// hurt picks the hurt picture (when it is loaded); dead wins over hurt.
bool drawCoreImage(Vector2 c, float size, bool dead, Color tint, bool hurt = false);
bool hasCoreImage(); // the picture of the standing core is loaded

// ENEMY_IMAGE_ one picture per spawn point, coloured like theme::spawnColors
void loadEnemyImages();   // call once after InitWindow
void unloadEnemyImages(); // call once before CloseWindow
// Draws the enemy picture of `spawn` centred on c, fitted in a `size` pixel square.
// flip mirrors it left-right. Returns false if it isn't loaded.
bool drawEnemyImage(int spawn, Vector2 c, float size, bool flip, Color tint);
Vector2 measureText(const std::string& s, float size, bool bold = true);
void drawText(const std::string& s, Vector2 topLeft, float size, Color c, bool bold = true);
void drawTextCentered(const std::string& s, Vector2 center, float size, Color c, bool bold = true);
void drawTextRight(const std::string& s, Vector2 topRight, float size, Color c, bool bold = true);

// VIEW_
// The screens are laid out in "layout pixels" and need at least VIEW_MIN_W x VIEW_MIN_H of
// them. On a smaller screen (a phone, a small window) the whole frame is drawn scaled down to
// fit, at full resolution so it stays sharp. In a browser the canvas is also sized to the
// device's real pixels (CSS size x devicePixelRatio).
const float VIEW_MIN_W = 1100.0f;
const float VIEW_MIN_H = 760.0f;
void updateView();              // once per frame, before reading input or drawing
float viewWidth();              // screen size in layout pixels
float viewHeight();
float viewScale();              // screen pixels per layout pixel
bool viewIsPortrait();          // the screen is taller than wide (a phone held upright)
void beginView();               // after BeginDrawing: draw in layout pixels from here on
void endView();                 // before EndDrawing
Vector2 screenToView(Vector2 p);         // a mouse / touch position in layout pixels
void beginViewScissor(Rectangle r);      // BeginScissorMode for a rectangle in layout pixels
void drawRotateCard(float time);         // full screen "turn your device sideways" card

// WIDGET_
void drawBackground(float time);                                  // full-window gradient and drifting grid
void drawPanel(Rectangle r, Color fill, Color edge, float radius = 12.0f);
void drawGlow(Vector2 c, float radius, Color col, float strength); // soft additive halo
void drawBar(Rectangle r, float frac, Color fill, Color back);    // rounded progress bar

// Item icons, centred on c and sized for a cell of `cs` pixels. Also used by the buttons.
void drawTurretIcon(Vector2 c, float cs, const std::string& name, float angleDeg, float recoil, float alpha);
void drawChainIcon(Vector2 c, float cs, const std::string& name, float time, int tick, float alpha);
void drawBreakIcon(Vector2 c, float cs, Color col);

// What the player is about to build and where the mouse is: drawn as a blueprint by Scene
struct BuildPreview {
    int kind = Game::SPACE;              // Game::TURRET, Game::CHAIN, or Game::SPACE when not placing
    std::pair<int, int> cell = {-1, -1}; // hovered maze cell, {-1, -1} when the mouse is off the maze
    bool affordable = true;              // false when the player hasn't got enough money for the item
    bool buildable = false;              // the hovered cell is a wall that isn't near a spawn point
    bool breaking = false;               // break mode: the hovered item is marked for removal
    std::pair<int, int> upgrading = {-1, -1}; // item whose upgrade dialog is open, {-1, -1} if none
    std::pair<int, int> moving = {-1, -1};    // item being dragged to a new cell, {-1, -1} if none
};

// Where the maze sits on the window
struct BoardLayout {
    Rectangle maze = {0, 0, 0, 0}; // pixel area of the maze cells
    float cell = 16.0f;            // pixel size of one cell
};
BoardLayout fitBoard(Rectangle area, int rows, int cols, float padding);
Vector2 gridToScreen(const BoardLayout& L, float row, float col); // centre of a (fractional) cell
// Map a pixel to a maze cell. Returns false when it is off the maze.
bool screenToCell(const BoardLayout& L, Vector2 p, int rows, int cols, int& r, int& c);

// Range of the item a blueprint would build (Manhattan distance)
int previewRange(int kind);

// A spark / dust / debris particle, in maze cell units so it follows the board on resize
struct Particle {
    Vector2 pos;   // {col, row}
    Vector2 vel;   // cells per second
    float life;    // seconds left
    float maxLife;
    float size;    // radius in cells
    Color color;
    bool glow;     // drawn additively
};

// Floating text, e.g. "+$2" where an enemy died
struct Floater {
    Vector2 pos; // {col, row}
    std::string text;
    Color color;
    float life;
    float maxLife;
};

// The animated game board. It keeps the two latest game snapshots and tweens between
// them, so enemies glide smoothly from cell to cell, and it turns snapshot changes (kills,
// shots, builds, a core hit, a new level) into particles and banners.
class Scene {
public:
    // Call every frame with the newest snapshot; `now` is GetTime()
    void update(const std::shared_ptr<const Game>& latest, double now);
    // Advance particles and other frame-based animation
    void step(float dt);
    // Draw the board. showPaths draws the enemies' planned paths. inset is for a second,
    // magnified copy of the board (the touch loupe): no level banner and no screen shake.
    void draw(const BoardLayout& L, const BuildPreview& preview, double now, bool showPaths = true,
              bool inset = false) const;
    const std::shared_ptr<const Game>& current() const { return cur; }
    void setBanners(bool on) { showBanners = on; } // the menu backdrop turns the level banners off

private:
    bool showBanners = true;
    std::shared_ptr<const Game> cur;  // newest snapshot
    std::shared_ptr<const Game> prev; // the one before it, tweened from
    double tickStart = 0.0;           // when `cur` arrived

    // An enemy walks one cell every getSpeed() ticks. It glides there at a steady pace over
    // that whole time, so it arrives just as its next step starts and never stops in between.
    struct EnemyGlide {
        Vector2 from = {0, 0};          // where it was drawn when the step started ({col, row})
        std::pair<int, int> cell;       // the cell it is walking into (row, col)
        double start = 0.0;             // when the step started (GetTime())
        float duration = 0.0f;          // seconds the step takes, 0 = standing still
    };
    std::map<int, EnemyGlide> enemyGlide; // enemy id -> its current step
    std::vector<bool> enemyFresh;     // per enemy of `cur`: it has just spawned
    std::vector<Vector2> enemyDir;    // per enemy of `cur`: direction of its next step
    std::vector<std::vector<int>> pathStep; // step number along an enemy path per cell, -1 = none
    std::vector<std::vector<int>> pathSpawn; // spawn index of the enemy whose path owns the cell
    Vector2 playerFrom = {0, 0};

    std::map<std::pair<int, int>, float> aimTarget; // turret cell -> angle of its last shot
    std::map<std::pair<int, int>, float> aimNow;    // turret cell -> angle drawn (eases to the target)

    std::vector<Particle> particles;
    std::vector<Floater> floaters;
    float coreFlash = 0.0f;  // 1 right after an enemy reaches the core, fades to 0
    float coreHurt = 0.0f;   // seconds left showing the hurt picture of the core
    float shake = 0.0f;      // board shake strength
    float bannerLeft = 0.0f; // seconds the level banner stays up
    std::string bannerText;
    std::string bannerSub;
    Color bannerColor = WHITE;
    std::mt19937 rng{12345};

    float tickFrac(double now) const;
    static Vector2 glidePos(const EnemyGlide& g, double now); // {col, row} at time `now`
    Vector2 enemyPos(const Enemy& e, double now) const;      // where an enemy of `cur` is drawn ({col, row})
    void onNewTick();
    void matchEnemies();
    void computePaths();
    void detectChanges();
    void burst(Vector2 at, int count, Color col, float speed, float life, float size, bool glow);
    float rand01();

    void drawFloor(const BoardLayout& L, const BuildPreview& preview, double now) const;
    void drawWalls(const BoardLayout& L, float frac) const;
    void drawCoreAndSpawns(const BoardLayout& L, double now) const;
    void drawCorePicture(const BoardLayout& L, double now) const; // drawn above the builder and enemies
    float coreRoomCells() const; // width of the core room in cells
    void drawPaths(const BoardLayout& L, float frac) const;
    void drawItems(const BoardLayout& L, float frac, double now) const;
    void drawSlowPulses(const BoardLayout& L, float frac) const;
    void drawBuilderUnder(const BoardLayout& L, float frac, double now) const;
    void drawEnemies(const BoardLayout& L, float frac, double now) const;
    void drawShots(const BoardLayout& L, float frac, double now) const;
    void drawOrigin(const BoardLayout& L, double now) const;
    void drawBuilder(const BoardLayout& L, float frac, double now) const;
    void drawPreview(const BoardLayout& L, const BuildPreview& preview, double now) const;
    void drawParticles(const BoardLayout& L) const;
    void drawBanner(const BoardLayout& L) const;
};

// LOUPE_
// The magnifier shown while a finger is held on the board: a zoomed copy of the board round
// the finger, drawn above it (or beside it near the top edge) so the finger doesn't hide the
// cell it aims at. `bounds` is the area the loupe must stay inside (layout pixels).
void drawBoardLoupe(const Scene& scene, const BoardLayout& L, Vector2 finger, const BuildPreview& preview,
                    double now, Rectangle bounds);

#endif // RENDER_H
