#include "render.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <queue>

#include "embedded_files.h"
#include "raymath.h"
#include "rlgl.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/html5.h>
#endif

using namespace std;

namespace {

const float TICK_SECONDS = 0.1f; // GameSession (main.cpp) ticks the game every 100 ms
const float PI_F = 3.14159265f;
const float CORE_HURT_SECONDS = 1.0f; // how long the core shows its hurt picture after a hit

// How big items and enemies are drawn on the map, relative to a maze cell
const float ITEM_SCALE = 1.5f;        // turrets and chains (the build buttons keep their own size)
const float ENEMY_RADIUS = 0.64f;     // an enemy alone in its cell
const float ENEMY_RADIUS_SHARED = 0.30f; // an enemy sharing its cell with others

// Step directions used by Game::enemyFindPath (index 0 = stay)
const int STEP_DR[5] = {0, -1, 1, 0, 0};
const int STEP_DC[5] = {0, 0, 0, -1, 1};

Font boldFont;
Font regularFont;
bool boldLoaded = false;
bool regularLoaded = false;

Texture2D coreAliveTex;
Texture2D coreDeadTex;
Texture2D coreHurtTex;
bool coreAliveLoaded = false;
bool coreDeadLoaded = false;
bool coreHurtLoaded = false;

// Same order as theme::spawnColors
const char* const ENEMY_IMAGE_FILES[4] = {
    "enemy_green.png",
    "enemy_white.png",
    "enemy_brown.png",
    "enemy_violet.png",
};
Texture2D enemyTex[4];
bool enemyLoaded[4] = {false, false, false, false};

// Close to white: the paper the drawing sits on
bool isBackground(Color p) {
    return p.a < 16 || (p.r > 235 && p.g > 235 && p.b > 235);
}

// Make the white paper round the drawing transparent (flood fill from the edges, so white
// inside the drawing stays), then crop the picture to what is left
void cutOutBackground(Image& img) {
    ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    Color* px = (Color*)img.data;
    const int w = img.width;
    const int h = img.height;
    vector<bool> seen((size_t)w * h, false);
    queue<int> todo;
    for (int x = 0; x < w; x++) { todo.push(x); todo.push((h - 1) * w + x); }
    for (int y = 0; y < h; y++) { todo.push(y * w); todo.push(y * w + w - 1); }
    while (!todo.empty()) {
        const int i = todo.front();
        todo.pop();
        if (seen[i] || !isBackground(px[i])) continue;
        seen[i] = true;
        px[i].a = 0;
        const int x = i % w;
        const int y = i / w;
        if (x > 0) todo.push(i - 1);
        if (x < w - 1) todo.push(i + 1);
        if (y > 0) todo.push(i - w);
        if (y < h - 1) todo.push(i + w);
    }
    const Rectangle box = GetImageAlphaBorder(img, 0.05f);
    if (box.width > 0 && box.height > 0) ImageCrop(&img, box);
}

// Load a picture (core or enemy) from the PNG bytes compiled into the executable
bool loadPictureTexture(const char* file, Texture2D& tex) {
    int size = 0;
    const unsigned char* data = findEmbeddedFile(file, size);
    if (data == nullptr) return false;
    Image img = LoadImageFromMemory(".png", data, size);
    if (img.data == nullptr) return false;
    cutOutBackground(img);
    tex = LoadTextureFromImage(img);
    UnloadImage(img);
    // Drawn far smaller than the file: mipmaps keep it smooth
    GenTextureMipmaps(&tex);
    SetTextureFilter(tex, TEXTURE_FILTER_TRILINEAR);
    return true;
}

// Load a font compiled into the executable (src/font), at a large size with mipmaps so it
// stays sharp when scaled down. Falls back to raylib's default font if it can't be loaded.
Font loadEmbeddedFont(const char* file, bool& loaded) {
    loaded = false;
    int size = 0;
    const unsigned char* data = findEmbeddedFile(file, size);
    if (data == nullptr) return GetFontDefault();
    Font f = LoadFontFromMemory(".ttf", data, size, 72, nullptr, 0);
    if (f.texture.id == 0) return GetFontDefault();
    GenTextureMipmaps(&f.texture);
    SetTextureFilter(f.texture, TEXTURE_FILTER_TRILINEAR);
    loaded = true;
    return f;
}

Font pickFont(bool bold) {
    if (bold && boldLoaded) return boldFont;
    if (regularLoaded) return regularFont;
    if (boldLoaded) return boldFont;
    return GetFontDefault();
}

float spacingFor(float size, bool bold) {
    const bool loaded = bold ? (boldLoaded || regularLoaded) : (regularLoaded || boldLoaded);
    return loaded ? size * 0.01f : size / 10.0f;
}

bool isWallLike(int cell) {
    return cell == Game::WALL || cell == Game::TURRET || cell == Game::CHAIN;
}

// Small integer hash, for flicker that is random-looking but stable within a tick
uint32_t hash3(int a, int b, int c) {
    uint32_t h = (uint32_t)a * 73856093u ^ (uint32_t)b * 19349663u ^ (uint32_t)c * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float hashUnit(uint32_t h) { return (h & 0xFFFF) / 65535.0f; }

float easeOut(float t) {
    t = Clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

float roundnessFor(Rectangle r, float radius) {
    const float side = min(r.width, r.height);
    return side <= 0 ? 0.0f : Clamp(radius * 2.0f / side, 0.0f, 1.0f);
}

// Jagged lightning from a to b; the same seed gives the same bolt
void drawBolt(Vector2 a, Vector2 b, int segments, float jitter, uint32_t seed, float thick, Color col) {
    const Vector2 d = Vector2Subtract(b, a);
    const float len = Vector2Length(d);
    if (len < 0.001f) return;
    const Vector2 perp = {-d.y / len, d.x / len};
    Vector2 last = a;
    for (int i = 1; i <= segments; i++) {
        const float t = (float)i / segments;
        Vector2 p = Vector2Add(a, Vector2Scale(d, t));
        if (i < segments) {
            const float off = (hashUnit(hash3((int)seed, i, 7)) - 0.5f) * 2.0f * jitter;
            p = Vector2Add(p, Vector2Scale(perp, off));
        }
        DrawLineEx(last, p, thick, col);
        last = p;
    }
}

// Dashed ring: `dashes` arcs evenly spaced, rotated by `rotation` degrees
void drawDashedRing(Vector2 c, float inner, float outer, int dashes, float rotation, Color col) {
    const float step = 360.0f / dashes;
    for (int i = 0; i < dashes; i++) {
        const float s = rotation + i * step;
        DrawRing(c, inner, outer, s, s + step * 0.55f, 6, col);
    }
}

void drawCross(Vector2 c, float half, float thick, Color col) {
    DrawLineEx({c.x - half, c.y - half}, {c.x + half, c.y + half}, thick, col);
    DrawLineEx({c.x - half, c.y + half}, {c.x + half, c.y - half}, thick, col);
}

Rectangle cellRect(const BoardLayout& L, int r, int c, float inset) {
    return {L.maze.x + c * L.cell + inset, L.maze.y + r * L.cell + inset,
            L.cell - 2 * inset, L.cell - 2 * inset};
}

// Remove-if predicates for the particle and floater lists
struct ParticleDead {
    bool operator()(const Particle& p) const { return p.life <= 0.0f; }
};
struct FloaterDead {
    bool operator()(const Floater& f) const { return f.life <= 0.0f; }
};

} // namespace

// COLOUR_
Color mix(Color a, Color b, float t) {
    t = Clamp(t, 0.0f, 1.0f);
    return {(unsigned char)(a.r + (b.r - a.r) * t), (unsigned char)(a.g + (b.g - a.g) * t),
            (unsigned char)(a.b + (b.b - a.b) * t), (unsigned char)(a.a + (b.a - a.a) * t)};
}

Color spawnColor(int spawn) {
    return theme::spawnColors[((spawn % 4) + 4) % 4];
}

Color fade(Color c, float alpha) {
    c.a = (unsigned char)(c.a * Clamp(alpha, 0.0f, 1.0f));
    return c;
}

// FONT_
void loadFonts() {
    boldFont = loadEmbeddedFont("Inter-Bold.ttf", boldLoaded);
    regularFont = loadEmbeddedFont("Inter-Regular.ttf", regularLoaded);
}

void unloadFonts() {
    if (boldLoaded) UnloadFont(boldFont);
    if (regularLoaded) UnloadFont(regularFont);
    boldLoaded = regularLoaded = false;
}

// CORE_IMAGE_
void loadCoreImages() {
    coreAliveLoaded = loadPictureTexture("core_alive.png", coreAliveTex);
    coreDeadLoaded = loadPictureTexture("core_game_over.png", coreDeadTex);
    coreHurtLoaded = loadPictureTexture("core_hurt.png", coreHurtTex);
}

void unloadCoreImages() {
    if (coreAliveLoaded) UnloadTexture(coreAliveTex);
    if (coreDeadLoaded) UnloadTexture(coreDeadTex);
    if (coreHurtLoaded) UnloadTexture(coreHurtTex);
    coreAliveLoaded = coreDeadLoaded = coreHurtLoaded = false;
}

bool hasCoreImage() {
    return coreAliveLoaded;
}

bool drawCoreImage(Vector2 c, float size, bool dead, Color tint, bool hurt) {
    const bool useDead = dead && coreDeadLoaded;
    const bool useHurt = !dead && hurt && coreHurtLoaded;
    if (!useDead && !useHurt && !coreAliveLoaded) return false;
    const Texture2D& tex = useDead ? coreDeadTex : useHurt ? coreHurtTex : coreAliveTex;
    const float k = size / (float)max(tex.width, tex.height);
    const float w = tex.width * k;
    const float h = tex.height * k;
    DrawTexturePro(tex, {0, 0, (float)tex.width, (float)tex.height}, {c.x - w / 2, c.y - h / 2, w, h}, {0, 0}, 0.0f, tint);
    return true;
}

// ENEMY_IMAGE_
void loadEnemyImages() {
    for (int i = 0; i < 4; i++) enemyLoaded[i] = loadPictureTexture(ENEMY_IMAGE_FILES[i], enemyTex[i]);
}

void unloadEnemyImages() {
    for (int i = 0; i < 4; i++) {
        if (enemyLoaded[i]) UnloadTexture(enemyTex[i]);
        enemyLoaded[i] = false;
    }
}

bool drawEnemyImage(int spawn, Vector2 c, float size, bool flip, Color tint) {
    const int i = ((spawn % 4) + 4) % 4;
    if (!enemyLoaded[i]) return false;
    const Texture2D& tex = enemyTex[i];
    const float k = size / (float)max(tex.width, tex.height);
    const float w = tex.width * k;
    const float h = tex.height * k;
    // A negative source width mirrors the picture
    const Rectangle src = {0, 0, flip ? -(float)tex.width : (float)tex.width, (float)tex.height};
    DrawTexturePro(tex, src, {c.x - w / 2, c.y - h / 2, w, h}, {0, 0}, 0.0f, tint);
    return true;
}

Vector2 measureText(const string& s, float size, bool bold) {
    return MeasureTextEx(pickFont(bold), s.c_str(), size, spacingFor(size, bold));
}

void drawText(const string& s, Vector2 topLeft, float size, Color c, bool bold) {
    DrawTextEx(pickFont(bold), s.c_str(), {roundf(topLeft.x), roundf(topLeft.y)}, size, spacingFor(size, bold), c);
}

void drawTextCentered(const string& s, Vector2 center, float size, Color c, bool bold) {
    const Vector2 m = measureText(s, size, bold);
    drawText(s, {center.x - m.x / 2, center.y - m.y / 2}, size, c, bold);
}

void drawTextRight(const string& s, Vector2 topRight, float size, Color c, bool bold) {
    const Vector2 m = measureText(s, size, bold);
    drawText(s, {topRight.x - m.x, topRight.y}, size, c, bold);
}

// VIEW_
namespace {
float viewScaleNow = 1.0f;
bool viewPortraitNow = false;
// Most phones have a devicePixelRatio of 2 to 3; past 2 the extra sharpness isn't worth
// the fill rate on a weak phone
const float MAX_DEVICE_PIXEL_RATIO = 2.0f;
}

void updateView() {
    float cssW = (float)GetScreenWidth();
    float cssH = (float)GetScreenHeight();
    float dpr = 1.0f;
#ifdef __EMSCRIPTEN__
    // The page stretches the canvas over the whole browser window (web/shell.html);
    // give it one pixel per device pixel, so text and lines are sharp on a phone
    double w = 0.0;
    double h = 0.0;
    emscripten_get_element_css_size("#canvas", &w, &h);
    if (w > 0.0 && h > 0.0) {
        cssW = (float)w;
        cssH = (float)h;
        dpr = min((float)emscripten_get_device_pixel_ratio(), MAX_DEVICE_PIXEL_RATIO);
        dpr = max(dpr, 1.0f);
        const int pw = (int)lroundf(cssW * dpr);
        const int ph = (int)lroundf(cssH * dpr);
        if (pw != GetScreenWidth() || ph != GetScreenHeight()) SetWindowSize(pw, ph);
        // The pixel ratio actually used: the canvas may not have taken the exact size
        dpr = (float)GetScreenWidth() / cssW;
    }
#endif
    viewScaleNow = min(1.0f, min(cssW / VIEW_MIN_W, cssH / VIEW_MIN_H)) * dpr;
    if (viewScaleNow <= 0.0f) viewScaleNow = 1.0f;
    viewPortraitNow = cssH > cssW;
}

float viewWidth() { return GetScreenWidth() / viewScaleNow; }
float viewHeight() { return GetScreenHeight() / viewScaleNow; }
float viewScale() { return viewScaleNow; }
bool viewIsPortrait() { return viewPortraitNow; }

void beginView() {
    // Not BeginMode2D: it resets the matrix, which would drop raylib's own HighDPI scaling
    rlPushMatrix();
    rlScalef(viewScaleNow, viewScaleNow, 1.0f);
}

void endView() {
    rlPopMatrix();
}

Vector2 screenToView(Vector2 p) {
    return {p.x / viewScaleNow, p.y / viewScaleNow};
}

void beginViewScissor(Rectangle r) {
    const float s = viewScaleNow;
    BeginScissorMode((int)floorf(r.x * s), (int)floorf(r.y * s), (int)ceilf(r.width * s), (int)ceilf(r.height * s));
}

void drawRotateCard(float time) {
    const float W = viewWidth();
    const float H = viewHeight();
    drawBackground(time);
    // A phone outline that tips over onto its side, pauses, and stands back up
    const float cycle = fmodf(time, 3.0f);
    const float t = Clamp((cycle - 0.6f) / 0.9f, 0.0f, 1.0f);
    const float ease = t * t * (3.0f - 2.0f * t);
    const float angle = -90.0f * ease;
    const Vector2 c = {W / 2, H * 0.40f};
    const float pw = min(W * 0.28f, 260.0f);
    const float ph = pw * 1.9f;
    drawGlow(c, ph * 0.8f, theme::gold, 0.18f);
    DrawRectanglePro({c.x, c.y, pw, ph}, {pw / 2, ph / 2}, angle, fade(theme::gold, 0.9f));
    DrawRectanglePro({c.x, c.y, pw - 20, ph - 20}, {(pw - 20) / 2, (ph - 20) / 2}, angle, theme::bg1);
    const float size = min(W / 10.0f, 64.0f);
    drawTextCentered("TURN YOUR DEVICE", {W / 2, H * 0.40f + ph * 0.5f + size}, size, theme::textHi);
    drawTextCentered("Shifting Maze is played in landscape", {W / 2, H * 0.40f + ph * 0.5f + size * 2.0f},
                     size * 0.55f, theme::textMid, false);
}

// WIDGET_
void drawBackground(float time) {
    const int W = (int)ceilf(viewWidth());
    const int H = (int)ceilf(viewHeight());
    DrawRectangleGradientV(0, 0, W, H, theme::bg1, theme::bg0);
    // Soft coloured light in two corners
    DrawCircleGradient(W / 5, H / 8, W * 0.55f, fade(theme::wallGlow, 0.10f), fade(theme::wallGlow, 0.0f));
    DrawCircleGradient(W * 4 / 5, H, W * 0.45f, fade(theme::magenta, 0.06f), fade(theme::magenta, 0.0f));
    // A faint grid drifting slowly down
    const float gap = 48.0f;
    const float off = fmodf(time * 6.0f, gap);
    const Color line = fade(theme::wallCore, 0.035f);
    for (float x = 0; x < W; x += gap) DrawLineV({x, 0}, {x, (float)H}, line);
    for (float y = off - gap; y < H; y += gap) DrawLineV({0, y}, {(float)W, y}, line);
}

void drawPanel(Rectangle r, Color fill, Color edge, float radius) {
    const float rn = roundnessFor(r, radius);
    // drop shadow
    DrawRectangleRounded({r.x + 3, r.y + 5, r.width, r.height}, rn, 8, fade(BLACK, 0.35f));
    DrawRectangleRounded(r, rn, 8, fill);
    DrawRectangleRoundedLinesEx(r, rn, 8, 1.5f, edge);
}

void drawGlow(Vector2 c, float radius, Color col, float strength) {
    if (strength <= 0.0f || radius <= 0.0f) return;
    BeginBlendMode(BLEND_ADDITIVE);
    DrawCircleGradient((int)c.x, (int)c.y, radius, fade(col, strength), fade(col, 0.0f));
    EndBlendMode();
}

void drawBar(Rectangle r, float frac, Color fill, Color back) {
    frac = Clamp(frac, 0.0f, 1.0f);
    DrawRectangleRounded(r, 1.0f, 8, back);
    if (frac > 0.0f) {
        Rectangle f = r;
        f.width = max(r.height, r.width * frac);
        DrawRectangleRounded(f, 1.0f, 8, fill);
        DrawRectangleRounded({f.x + 2, f.y + 1, f.width - 4, f.height * 0.35f}, 1.0f, 8, fade(WHITE, 0.18f));
    }
}

// ICON_
void drawTurretIcon(Vector2 c, float cs, const string& name, float angleDeg, float recoil, float alpha) {
    const bool sniper = name == itemType[2];
    const bool lmg = name == itemType[3];
    const Color accent = sniper ? theme::sniper : lmg ? theme::lmg : theme::orange;
    const Color metal = mix({215, 222, 240, 255}, accent, 0.25f);

    DrawPoly(c, 8, cs * 0.46f, 22.5f, fade(mix(theme::bg0, accent, 0.22f), alpha));
    DrawPolyLinesEx(c, 8, cs * 0.46f, 22.5f, max(1.5f, cs * 0.06f), fade(accent, alpha * 0.95f));

    float len = (sniper ? 0.66f : lmg ? 0.42f : 0.48f) * cs;
    len -= recoil * cs * 0.14f;
    const float w = (sniper ? 0.09f : lmg ? 0.075f : 0.15f) * cs;
    const float rad = angleDeg * DEG2RAD;
    const Vector2 perp = {-sinf(rad), cosf(rad)};
    const int barrels = lmg ? 3 : 1;
    for (int k = 0; k < barrels; k++) {
        const float shift = lmg ? (k - 1) * cs * 0.12f : 0.0f;
        const Vector2 base = Vector2Add(c, Vector2Scale(perp, shift));
        DrawRectanglePro({base.x, base.y, len, w}, {0, w / 2}, angleDeg, fade(metal, alpha));
    }
    if (sniper) { // muzzle brake
        const Vector2 tip = {c.x + cosf(rad) * len, c.y + sinf(rad) * len};
        DrawCircleV(tip, w * 0.9f, fade(metal, alpha));
    }
    DrawCircleV(c, cs * 0.22f, fade(accent, alpha));
    DrawCircleV(c, cs * 0.11f, fade(mix(accent, WHITE, 0.6f), alpha));
    if (sniper) DrawRing(c, cs * 0.28f, cs * 0.33f, 0, 360, 24, fade(accent, alpha));
}

void drawChainIcon(Vector2 c, float cs, const string& name, float time, int tick, float alpha) {
    const bool fence = name == itemType[4];
    const Color accent = fence ? theme::yellow : theme::cyan;
    DrawPoly(c, 6, cs * 0.46f, 0, fade(mix(theme::bg0, accent, 0.16f), alpha));
    DrawPolyLinesEx(c, 6, cs * 0.46f, 0, max(1.5f, cs * 0.06f), fade(accent, alpha * 0.95f));
    if (!fence) {
        // Two interlocking chain links, slowly turning
        const float rot = time * 0.8f;
        const Vector2 d = {cosf(rot) * cs * 0.11f, sinf(rot) * cs * 0.11f};
        DrawRing(Vector2Subtract(c, d), cs * 0.10f, cs * 0.165f, 0, 360, 20, fade(accent, alpha));
        DrawRing(Vector2Add(c, d), cs * 0.10f, cs * 0.165f, 0, 360, 20, fade(mix(accent, WHITE, 0.35f), alpha));
    } else {
        // A charged core with lightning arms that re-strike every tick
        DrawCircleV(c, cs * 0.15f, fade(accent, alpha));
        DrawCircleV(c, cs * 0.07f, fade(WHITE, alpha));
        for (int k = 0; k < 3; k++) {
            const float a = (k * 120.0f + hashUnit(hash3(tick, k, 3)) * 60.0f) * DEG2RAD;
            const Vector2 tip = {c.x + cosf(a) * cs * 0.40f, c.y + sinf(a) * cs * 0.40f};
            drawBolt(c, tip, 3, cs * 0.08f, hash3(tick, k, 11), max(1.0f, cs * 0.045f), fade(accent, alpha));
        }
    }
}

void drawBreakIcon(Vector2 c, float cs, Color col) {
    DrawRing(c, cs * 0.30f, cs * 0.38f, 0, 360, 24, col);
    drawCross(c, cs * 0.17f, max(2.0f, cs * 0.09f), col);
}

// LAYOUT_
BoardLayout fitBoard(Rectangle area, int rows, int cols, float padding) {
    BoardLayout L;
    L.cell = floorf(min((area.width - 2 * padding) / cols, (area.height - 2 * padding) / rows));
    L.cell = max(L.cell, 6.0f);
    const float w = L.cell * cols;
    const float h = L.cell * rows;
    L.maze = {floorf(area.x + (area.width - w) / 2), floorf(area.y + (area.height - h) / 2), w, h};
    return L;
}

Vector2 gridToScreen(const BoardLayout& L, float row, float col) {
    return {L.maze.x + (col + 0.5f) * L.cell, L.maze.y + (row + 0.5f) * L.cell};
}

bool screenToCell(const BoardLayout& L, Vector2 p, int rows, int cols, int& r, int& c) {
    if (!CheckCollisionPointRec(p, L.maze)) return false;
    r = (int)((p.y - L.maze.y) / L.cell);
    c = (int)((p.x - L.maze.x) / L.cell);
    return r >= 0 && r < rows && c >= 0 && c < cols;
}

int previewRange(int kind) {
    return kind == Game::TURRET ? TURRET_RANGE : kind == Game::CHAIN ? CHAIN_RANGE : 0;
}

// SCENE_ update
float Scene::rand01() {
    return uniform_real_distribution<float>(0.0f, 1.0f)(rng);
}

float Scene::tickFrac(double now) const {
    return Clamp((float)((now - tickStart) / TICK_SECONDS), 0.0f, 1.0f);
}

// Linear, so an enemy walking a straight corridor moves at one steady speed
Vector2 Scene::glidePos(const EnemyGlide& g, double now) {
    const Vector2 to = {(float)g.cell.second, (float)g.cell.first};
    if (g.duration <= 0.0f) return to;
    const float k = Clamp((float)((now - g.start) / g.duration), 0.0f, 1.0f);
    return Vector2Lerp(g.from, to, k);
}

Vector2 Scene::enemyPos(const Enemy& e, double now) const {
    const auto it = enemyGlide.find(e.getId());
    if (it != enemyGlide.end()) return glidePos(it->second, now);
    const auto p = e.getPos();
    return {(float)p.second, (float)p.first};
}

void Scene::update(const shared_ptr<const Game>& latest, double now) {
    if (!latest || latest == cur) return;
    const bool first = !cur;
    prev = first ? latest : cur;
    cur = latest;
    tickStart = now;
    if (first) {
        particles.clear();
        floaters.clear();
        aimNow.clear();
        aimTarget.clear();
        enemyGlide.clear();
        if (showBanners) {
            bannerText = cur->isInfinite() ? "INFINITY - LEVEL 1" : "LEVEL 1";
            bannerSub = "defend the core";
            bannerColor = theme::gold;
            bannerLeft = 2.4f;
        }
    }
    onNewTick();
}

void Scene::onNewTick() {
    matchEnemies();
    computePaths();
    const auto pos = cur->getPlayer().getPos();
    const auto before = prev->getPlayer().getPos();
    playerFrom = {(float)before.second, (float)before.first};
    if (abs(pos.first - before.first) > 1 || abs(pos.second - before.second) > 1)
        playerFrom = {(float)pos.second, (float)pos.first}; // teleported (new game): don't glide
    if (prev != cur) detectChanges();
}

// Pair every enemy of `cur` with itself in `prev` (by id), and start a new glide for
// each one that stepped into another cell this tick.
// Enemies of `prev` that are gone have died or reached the core.
void Scene::matchEnemies() {
    const auto& now = cur->getEnemies();
    const auto& before = prev->getEnemies();
    enemyFresh.assign(now.size(), false);
    vector<bool> used(before.size(), prev == cur);

    // Every enemy has a unique id, so an enemy is matched with itself even when several share a cell
    map<int, int> beforeById; // id -> index in `before`
    for (size_t j = 0; j < before.size(); j++) beforeById[before[j].getId()] = (int)j;

    map<int, EnemyGlide> glides; // rebuilt every tick, so enemies that are gone are dropped
    for (size_t i = 0; i < now.size(); i++) {
        const auto p = now[i].getPos();
        const int id = now[i].getId();
        const auto it = prev != cur ? beforeById.find(id) : beforeById.end();
        if (it != beforeById.end()) used[it->second] = true;
        else enemyFresh[i] = prev != cur;

        EnemyGlide g;
        g.cell = p;
        g.from = {(float)p.second, (float)p.first};
        g.start = tickStart;
        const auto old = enemyGlide.find(id);
        if (!enemyFresh[i] && old != enemyGlide.end()) {
            const auto q = old->second.cell;
            const int dist = abs(p.first - q.first) + abs(p.second - q.second);
            if (dist == 0) {
                g = old->second; // same cell: keep finishing the step already under way
            } else if (dist == 1) {
                // Walk on from where it is drawn now (it may still be finishing its last step),
                // taking as long as the game waits before its next step
                g.from = glidePos(old->second, tickStart);
                g.duration = TICK_SECONDS * (float)max(1, now[i].getSpeed());
            }
            // Further than one cell (a new game reusing the id): appear there without gliding
        }
        glides[id] = g;
    }

    // Enemies that are gone: next to the core room means they got in, otherwise they were killed
    const auto& maze = cur->getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    for (size_t j = 0; j < before.size(); j++) {
        if (used[j]) continue;
        const auto q = before[j].getPos();
        bool atCore = false;
        for (int d = 0; d < 5; d++) {
            const int r = q.first + STEP_DR[d];
            const int c = q.second + STEP_DC[d];
            if (r >= 0 && r < rowsN && c >= 0 && c < colsN && maze[r][c] == Game::CORE) atCore = true;
        }
        const Vector2 at = enemyPos(before[j], tickStart); // where it was drawn as it went
        if (atCore && cur->getCoreHealth() < prev->getCoreHealth()) {
            burst(at, 10, theme::red, 2.5f, 0.5f, 0.07f, true);
        } else {
            burst(at, 16, spawnColor(before[j].getSpawn()), 3.5f, 0.6f, 0.08f, true);
            burst(at, 6, WHITE, 1.5f, 0.3f, 0.06f, true);
            floaters.push_back({{at.x, at.y - 0.3f}, "+$" + to_string(before[j].getReward()), theme::gold, 0.9f, 0.9f});
        }
    }
    enemyGlide = std::move(glides);
}

// Every enemy's planned path: step number along it per cell (smallest wins where paths overlap),
// and the direction each enemy will step next, so its eyes can look that way
void Scene::computePaths() {
    const auto& maze = cur->getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    pathStep.assign(rowsN, vector<int>(colsN, -1));
    pathSpawn.assign(rowsN, vector<int>(colsN, 0));
    const auto& es = cur->getEnemies();
    enemyDir.assign(es.size(), {0, 1});
    for (size_t i = 0; i < es.size(); i++) {
        const vector<int> path = cur->enemyFindPath(es[i]);
        int r = es[i].getPos().first;
        int c = es[i].getPos().second;
        if (!path.empty()) enemyDir[i] = {(float)STEP_DC[path[0]], (float)STEP_DR[path[0]]};
        for (int k = 0; k < (int)path.size(); k++) {
            r += STEP_DR[path[k]];
            c += STEP_DC[path[k]];
            if (r < 0 || r >= rowsN || c < 0 || c >= colsN) break;
            int& step = pathStep[r][c];
            if (step < 0 || k < step) {
                step = k;
                pathSpawn[r][c] = es[i].getSpawn();
            }
        }
    }
}

// Turn what changed between the two snapshots into effects
void Scene::detectChanges() {
    const auto& maze = cur->getMaze();
    const auto& old = prev->getMaze();

    if (cur->getLevel() != prev->getLevel() && showBanners) {
        bannerText = (cur->isInfinite() ? "INFINITY - LEVEL " : "LEVEL ") + to_string(cur->getLevel() + 1);
        bannerSub = to_string(cur->levelEnemyCount()) + " enemies from " +
                    to_string(cur->levelSpawnPoints() + 1) + (cur->levelSpawnPoints() == 0 ? " spawn" : " spawns");
        bannerColor = cur->isInfinite() ? theme::magenta : theme::gold;
        bannerLeft = 2.6f;
    }

    if (cur->getCoreHealth() < prev->getCoreHealth()) {
        coreFlash = 1.0f;
        coreHurt = CORE_HURT_SECONDS;
        shake = 1.0f;
        const auto core = cur->getCore();
        burst({(float)core.second, (float)core.first}, 24, theme::red, 4.0f, 0.7f, 0.09f, true);
    }

    // Built, broken and upgraded items
    if (old.size() == maze.size() && old[0].size() == maze[0].size()) {
        for (int i = 0; i < (int)maze.size(); i++) {
            for (int j = 0; j < (int)maze[i].size(); j++) {
                const Vector2 at = {(float)j, (float)i};
                const bool isItem = maze[i][j] == Game::TURRET || maze[i][j] == Game::CHAIN;
                const bool wasItem = old[i][j] == Game::TURRET || old[i][j] == Game::CHAIN;
                if (isItem && !wasItem) {
                    burst(at, 18, maze[i][j] == Game::TURRET ? theme::orange : theme::cyan, 3.0f, 0.7f, 0.07f, true);
                    burst(at, 10, theme::blueprint, 1.5f, 0.5f, 0.10f, true);
                } else if (wasItem && !isItem) {
                    burst(at, 14, {170, 170, 190, 255}, 2.5f, 0.6f, 0.08f, false);
                    burst(at, 8, theme::red, 2.0f, 0.4f, 0.06f, true);
                } else if (isItem) {
                    const Item* a = cur->itemAt(i, j);
                    const Item* b = prev->itemAt(i, j);
                    if (a && b && a->getName() != b->getName()) {
                        burst(at, 26, theme::gold, 3.5f, 0.9f, 0.08f, true);
                        floaters.push_back({{at.x, at.y - 0.4f}, "UPGRADED", theme::gold, 1.2f, 1.2f});
                    }
                }
            }
        }
    }

    // New shots: aim the turret and throw sparks at the target
    for (const auto& a : cur->getAttacks()) {
        if (a.age != 0) continue;
        const float ang = atan2f((float)(a.to.first - a.from.first), (float)(a.to.second - a.from.second)) * RAD2DEG;
        aimTarget[a.from] = ang;
        if (aimNow.find(a.from) == aimNow.end()) aimNow[a.from] = ang;
        const Item* item = cur->itemAt(a.from.first, a.from.second);
        const string name = item ? item->getName() : itemType[0];
        const Color col = name == itemType[4] ? theme::yellow : name == itemType[2] ? theme::sniper
                        : name == itemType[3] ? theme::lmg : theme::orange;
        burst({(float)a.to.second, (float)a.to.first}, name == itemType[2] ? 10 : 3, col, 2.5f, 0.3f, 0.05f, true);
    }

    // Walls knocked down by a maze shift crumble into dust
    for (const auto& s : cur->getShifts()) {
        if (s.age != 0) continue;
        const Vector2 at = {(float)s.cell.second, (float)s.cell.first};
        if (s.opened) burst(at, 10, theme::wallCore, 1.8f, 0.6f, 0.07f, true);
        else burst(at, 8, theme::magenta, 1.2f, 0.4f, 0.06f, true);
    }
}

void Scene::burst(Vector2 at, int count, Color col, float speed, float life, float size, bool glow) {
    for (int i = 0; i < count; i++) {
        const float a = rand01() * 2.0f * PI_F;
        const float s = speed * (0.3f + 0.7f * rand01());
        const float l = life * (0.6f + 0.4f * rand01());
        particles.push_back({at, {cosf(a) * s, sinf(a) * s}, l, l, size * (0.6f + 0.8f * rand01()), col, glow});
    }
}

void Scene::step(float dt) {
    const float drag = powf(0.05f, dt);
    for (Particle& p : particles) {
        p.pos = Vector2Add(p.pos, Vector2Scale(p.vel, dt));
        p.vel = Vector2Scale(p.vel, drag);
        p.life -= dt;
    }
    particles.erase(remove_if(particles.begin(), particles.end(), ParticleDead{}), particles.end());
    for (Floater& f : floaters) {
        f.pos.y -= 0.9f * dt;
        f.life -= dt;
    }
    floaters.erase(remove_if(floaters.begin(), floaters.end(), FloaterDead{}), floaters.end());

    // Turrets swing round to their last target along the shortest way
    for (auto& entry : aimTarget) {
        float& now = aimNow[entry.first];
        float diff = fmodf(entry.second - now + 540.0f, 360.0f) - 180.0f;
        now += diff * min(1.0f, dt * 16.0f);
    }

    coreFlash = max(0.0f, coreFlash - dt * 2.0f);
    coreHurt = max(0.0f, coreHurt - dt);
    shake = max(0.0f, shake - dt * 3.0f);
    bannerLeft = max(0.0f, bannerLeft - dt);
}

// SCENE_ draw
void Scene::draw(const BoardLayout& layout, const BuildPreview& preview, double now, bool showPaths, bool inset) const {
    if (!cur) return;
    BoardLayout L = layout;
    if (shake > 0.0f && !inset) { // a hit on the core shakes the board
        const float s = shake * shake * L.cell * 0.18f;
        L.maze.x += sinf((float)now * 90.0f) * s;
        L.maze.y += cosf((float)now * 77.0f) * s;
    }
    const float frac = tickFrac(now);

    drawFloor(L, preview, now);
    if (showPaths) drawPaths(L, frac);
    drawWalls(L, frac);
    drawCoreAndSpawns(L, now);
    drawSlowPulses(L, frac);
    drawItems(L, frac, now);
    drawBuilderUnder(L, frac, now);
    drawEnemies(L, frac, now);
    drawShots(L, frac, now);
    drawOrigin(L, now);
    drawBuilder(L, frac, now);
    drawCorePicture(L, now);
    drawPreview(L, preview, now);
    drawParticles(L);
    if (!inset) drawBanner(L);
}

// LOUPE_
void drawBoardLoupe(const Scene& scene, const BoardLayout& L, Vector2 finger, const BuildPreview& preview,
                    double now, Rectangle bounds) {
    const shared_ptr<const Game>& g = scene.current();
    if (!g) return;
    const float size = 260.0f;    // the loupe is a size x size square
    const float half = size / 2;
    const float above = 190.0f;   // distance from the finger up to the loupe's centre
    const float edge = 8.0f;      // gap kept to the bounds
    const float zoom = max(2.0f, 60.0f / L.cell); // a cell is drawn about 60 pixels wide

    Vector2 c = {finger.x, finger.y - above};
    if (c.y - half < bounds.y + edge) {
        // No room above the finger: put the loupe beside it, on the side with more room
        c.y = finger.y;
        const bool right = finger.x + 60.0f + size <= bounds.x + bounds.width - edge;
        c.x = right ? finger.x + 60.0f + half : finger.x - 60.0f - half;
    }
    c.x = Clamp(c.x, bounds.x + half + edge, bounds.x + bounds.width - half - edge);
    c.y = Clamp(c.y, bounds.y + half + edge, bounds.y + bounds.height - half - edge);
    const Rectangle box = {c.x - half, c.y - half, size, size};

    // The board scaled up round the finger, so the finger's point sits at the loupe's centre
    BoardLayout Z;
    Z.cell = L.cell * zoom;
    Z.maze = {c.x - (finger.x - L.maze.x) * zoom, c.y - (finger.y - L.maze.y) * zoom,
              L.maze.width * zoom, L.maze.height * zoom};

    DrawRectangleRounded({box.x + 4, box.y + 10, size, size}, 0.08f, 8, fade(BLACK, 0.45f)); // shadow
    beginViewScissor(box);
    DrawRectangleRec(box, theme::bg0);
    scene.draw(Z, preview, now, true, true);
    EndScissorMode();

    // A ring round the cell that a lift of the finger acts on
    const auto& maze = g->getMaze();
    int r = -1;
    int col = -1;
    if (screenToCell(L, finger, (int)maze.size(), (int)maze[0].size(), r, col)) {
        const Vector2 cc = gridToScreen(Z, (float)r, (float)col);
        const float ring = Z.cell + 8.0f;
        DrawRectangleRoundedLinesEx({cc.x - ring / 2, cc.y - ring / 2, ring, ring}, 0.25f, 6, 3.0f, fade(WHITE, 0.95f));
    }
    DrawRectangleRoundedLinesEx(box, 0.08f, 8, 3.0f, theme::blueprint);
}

void Scene::drawFloor(const BoardLayout& L, const BuildPreview& preview, double now) const {
    const auto& maze = cur->getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    const float cs = L.cell;

    // The board itself, with a soft blue rim
    const float pad = cs * 0.6f;
    const Rectangle frame = {L.maze.x - pad, L.maze.y - pad, L.maze.width + 2 * pad, L.maze.height + 2 * pad};
    drawPanel(frame, theme::board, theme::boardEdge, cs * 0.7f);
    DrawRectangleRoundedLinesEx({frame.x - 3, frame.y - 3, frame.width + 6, frame.height + 6},
                                roundnessFor(frame, cs * 0.8f), 8, 2.0f, fade(theme::wallGlow, 0.18f));

    // Floor texture: a tiny dot in every open cell
    const Color dot = fade(theme::wallCore, 0.07f);
    for (int i = 0; i < rowsN; i++)
        for (int j = 0; j < colsN; j++)
            if (maze[i][j] == Game::SPACE) DrawCircleV(gridToScreen(L, (float)i, (float)j), max(1.0f, cs * 0.04f), dot);

    // Core room tiles and spawn pads
    const float pulse = 0.5f + 0.5f * sinf((float)now * 2.5f);
    for (int i = 0; i < rowsN; i++) {
        for (int j = 0; j < colsN; j++) {
            if (maze[i][j] == Game::CORE) {
                const Rectangle r = cellRect(L, i, j, cs * 0.06f);
                DrawRectangleRounded(r, 0.3f, 4, fade(theme::gold, 0.07f + 0.04f * pulse));
                DrawRectangleRoundedLinesEx(r, 0.3f, 4, 1.0f, fade(theme::gold, 0.18f));
            } else if (maze[i][j] == Game::SPAWN) {
                const auto& spawns = cur->getSpawns();
                int idx = 0;
                for (int k = 0; k < (int)spawns.size(); k++)
                    if (spawns[k].first == i && spawns[k].second == j) idx = k;
                DrawRectangleRounded(cellRect(L, i, j, cs * 0.04f), 0.4f, 4, fade(spawnColor(idx), 0.14f));
            }
        }
    }

    // Blueprint: tint the floor the new item would cover
    if (preview.kind != Game::SPACE && preview.cell.first >= 0 && preview.buildable && preview.affordable) {
        // A dragged item shows its own range (an upgrade may reach further than a plain item)
        const Item* moved = preview.moving.first >= 0 ? cur->itemAt(preview.moving.first, preview.moving.second) : nullptr;
        const int range = moved ? moved->getRange() : previewRange(preview.kind);
        const Color tint = preview.kind == Game::TURRET ? theme::orange : theme::cyan;
        for (int i = 0; i < rowsN; i++) {
            for (int j = 0; j < colsN; j++) {
                const int d = abs(i - preview.cell.first) + abs(j - preview.cell.second);
                if (d == 0 || d > range || maze[i][j] != Game::SPACE) continue;
                const float a = 0.16f + 0.10f * (1.0f - (float)d / (range + 1));
                const Rectangle cr = cellRect(L, i, j, cs * 0.10f);
                DrawRectangleRounded(cr, 0.3f, 4, fade(tint, a + 0.05f * pulse));
                DrawRectangleRoundedLinesEx(cr, 0.3f, 4, 1.0f, fade(tint, 0.25f));
            }
        }
    }
}

// Walls are drawn as glowing neon pipes: a node on every wall cell, joined to its wall neighbours.
void Scene::drawWalls(const BoardLayout& L, float frac) const {
    const auto& maze = cur->getMaze();
    const int rowsN = (int)maze.size();
    const int colsN = (int)maze[0].size();
    const float cs = L.cell;

    // How far along each cell's shift animation is (0..1), -1 = no shift
    vector<vector<float>> shiftK(rowsN, vector<float>(colsN, -1.0f));
    vector<vector<bool>> opened(rowsN, vector<bool>(colsN, false));
    for (const auto& s : cur->getShifts()) {
        const float k = (s.age + frac) / SHIFT_EFFECT_TICKS;
        float& cell = shiftK[s.cell.first][s.cell.second];
        if (cell < 0 || k < cell) {
            cell = k;
            opened[s.cell.first][s.cell.second] = s.opened;
        }
    }

    // Three passes: wide soft glow, solid body, bright core line
    const float widths[3] = {0.78f, 0.42f, 0.12f};
    for (int pass = 0; pass < 3; pass++) {
        const float t = cs * widths[pass];
        if (pass == 0) BeginBlendMode(BLEND_ADDITIVE);
        for (int i = 0; i < rowsN; i++) {
            for (int j = 0; j < colsN; j++) {
                if (!isWallLike(maze[i][j])) continue;
                Color col = pass == 0 ? fade(theme::wallGlow, 0.13f) : pass == 1 ? theme::wallBody : fade(theme::wallCore, 0.85f);
                float scale = 1.0f;
                const float k = shiftK[i][j];
                if (k >= 0.0f && k < 1.0f && !opened[i][j]) {
                    // A newly risen wall flashes magenta and grows into place
                    const Color hot = pass == 2 ? WHITE : theme::magenta;
                    col = mix(fade(hot, pass == 0 ? 0.5f : 1.0f), col, easeOut(k));
                    scale = 0.4f + 0.6f * easeOut(min(1.0f, k * 2.5f));
                }
                const Vector2 c = gridToScreen(L, (float)i, (float)j);
                const float tt = t * scale;
                if (j + 1 < colsN && isWallLike(maze[i][j + 1]))
                    DrawRectangleRec({c.x, c.y - tt / 2, cs, tt}, col);
                if (i + 1 < rowsN && isWallLike(maze[i + 1][j]))
                    DrawRectangleRec({c.x - tt / 2, c.y, tt, cs}, col);
                DrawRectangleRounded({c.x - tt / 2, c.y - tt / 2, tt, tt}, pass == 1 ? 0.45f : 1.0f, 4, col);
            }
        }
        if (pass == 0) EndBlendMode();
    }

    // Walls that were knocked down crumble: a shrinking, fading ghost
    for (int i = 0; i < rowsN; i++) {
        for (int j = 0; j < colsN; j++) {
            const float k = shiftK[i][j];
            if (k < 0.0f || k >= 1.0f || !opened[i][j] || isWallLike(maze[i][j])) continue;
            const Vector2 c = gridToScreen(L, (float)i, (float)j);
            const float s = cs * 0.5f * (1.0f - easeOut(k));
            DrawRectangleRounded({c.x - s / 2, c.y - s / 2, s, s}, 0.4f, 4, fade(mix(WHITE, theme::wallCore, k), 1.0f - k));
            drawGlow(c, cs * 0.8f, theme::wallGlow, 0.4f * (1.0f - k));
        }
    }
}

void Scene::drawCoreAndSpawns(const BoardLayout& L, double now) const {
    const auto& maze = cur->getMaze();
    const float cs = L.cell;
    const float t = (float)now;

    // Spawn portals: a dark hole with arcs in the corner's colour spinning round it
    const auto& spawns = cur->getSpawns();
    for (int idx = 0; idx < (int)spawns.size(); idx++) {
        const int i = spawns[idx].first;
        const int j = spawns[idx].second;
        if (maze[i][j] != Game::SPAWN) continue;
        const Color col = spawnColor(idx);
        const Vector2 c = gridToScreen(L, (float)i, (float)j);
        drawGlow(c, cs * 1.3f, col, 0.35f + 0.1f * sinf(t * 3.0f + i));
        DrawCircleV(c, cs * 0.34f, mix(theme::bg0, col, 0.12f));
        for (int k = 0; k < 3; k++) {
            const float s = t * 140.0f + k * 120.0f;
            DrawRing(c, cs * 0.34f, cs * 0.44f, s, s + 70.0f, 10, col);
            const float s2 = -t * 90.0f + k * 120.0f;
            DrawRing(c, cs * 0.20f, cs * 0.25f, s2, s2 + 50.0f, 8, fade(col, 0.7f));
        }
    }

    // The core: a spinning gem with a health ring round it
    const auto core = cur->getCore();
    const Vector2 c = gridToScreen(L, (float)core.first, (float)core.second);
    const float hp = (float)cur->getCoreHealth() / CORE_HEALTH;
    const Color ringCol = hp > 0.5f ? theme::gold : hp > 0.25f ? theme::orange : theme::red;
    drawGlow(c, cs * 2.2f, theme::gold, 0.30f + 0.08f * sinf(t * 2.5f));
    drawGlow(c, cs * 2.0f, theme::red, 0.7f * coreFlash);
    // With the picture, the health ring runs round the edge of the core room so it stays clear of it
    const bool picture = hasCoreImage();
    const float ringR = picture ? cs * coreRoomCells() * 0.5f - cs * 0.12f : cs * 1.05f;
    DrawRing(c, ringR, ringR + cs * 0.12f, 0, 360, 64, fade(ringCol, 0.18f));
    DrawRing(c, ringR, ringR + cs * 0.12f, -90.0f, -90.0f + 360.0f * hp, 64, ringCol);
    if (picture) return; // drawn later by drawCorePicture, on top of everything on the board

    // No picture loaded: a spinning gem
    const float rot = t * 35.0f;
    const float pulse = 1.0f + 0.05f * sinf(t * 4.0f) + 0.25f * coreFlash;

    DrawPoly(c, 4, cs * 0.70f * pulse, rot, fade(mix(theme::gold, theme::bg0, 0.55f), 1.0f));
    DrawPoly(c, 4, cs * 0.56f * pulse, rot, mix(theme::gold, theme::red, coreFlash));
    DrawPolyLinesEx(c, 4, cs * 0.56f * pulse, rot, 2.0f, fade(WHITE, 0.6f));
    DrawPoly(c, 4, cs * 0.26f * pulse, -rot * 1.6f, fade(WHITE, 0.85f));
}

float Scene::coreRoomCells() const {
    const auto& maze = cur->getMaze();
    const auto core = cur->getCore();
    int n = 0;
    for (int j = 0; j < (int)maze[core.first].size(); j++)
        if (maze[core.first][j] == Game::CORE) n++;
    return (float)max(n, 1);
}

// The core's picture, filling the core room. Drawn after the builder and the enemies so they never cover it.
void Scene::drawCorePicture(const BoardLayout& L, double now) const {
    const auto core = cur->getCore();
    const Vector2 c = gridToScreen(L, (float)core.first, (float)core.second);
    const float cs = L.cell;
    const float t = (float)now;
    const bool dead = cur->isGameOver();
    const float bob = dead ? 0.0f : cs * 0.06f * sinf(t * 2.5f);
    const float size = cs * (coreRoomCells() - 0.6f) * (1.0f + 0.08f * coreFlash);
    const Color tint = mix(WHITE, {255, 120, 120, 255}, coreFlash);
    drawCoreImage({c.x, c.y + bob}, size, dead, tint, coreHurt > 0.0f);
}

void Scene::drawPaths(const BoardLayout& L, float frac) const {
    const auto& maze = cur->getMaze();
    const float phase = cur->getTick() + frac;
    const float r = max(1.5f, L.cell * 0.075f);
    for (int i = 0; i < (int)maze.size(); i++) {
        for (int j = 0; j < (int)maze[i].size(); j++) {
            const int s = pathStep[i][j];
            if (s < 0 || maze[i][j] != Game::SPACE) continue;
            // dots march towards the core
            const float wave = 0.5f + 0.5f * cosf((s - phase) * PI_F / 2.0f);
            const Color col = mix(spawnColor(pathSpawn[i][j]), theme::board, 0.15f);
            DrawCircleV(gridToScreen(L, (float)i, (float)j), r, fade(col, 0.22f + 0.45f * wave * wave));
        }
    }
}

void Scene::drawItems(const BoardLayout& L, float frac, double now) const {
    const auto& maze = cur->getMaze();
    const float ics = L.cell * ITEM_SCALE; // size the items are drawn at

    // Newest muzzle flash per turret
    map<pair<int, int>, int> muzzle;
    for (const auto& a : cur->getAttacks()) {
        auto it = muzzle.find(a.from);
        if (it == muzzle.end() || a.age < it->second) muzzle[a.from] = a.age;
    }

    for (int i = 0; i < (int)maze.size(); i++) {
        for (int j = 0; j < (int)maze[i].size(); j++) {
            const int cell = maze[i][j];
            if (cell != Game::TURRET && cell != Game::CHAIN) continue;
            const Vector2 c = gridToScreen(L, (float)i, (float)j);
            const Item* item = cur->itemAt(i, j);
            if (cell == Game::TURRET) {
                const string name = item ? item->getName() : itemType[0];
                auto aim = aimNow.find({i, j});
                const float ang = aim == aimNow.end() ? -90.0f : aim->second;
                auto m = muzzle.find({i, j});
                const float recoil = (m != muzzle.end() && m->second == 0) ? 1.0f - frac : 0.0f;
                drawGlow(c, ics * 0.9f, theme::orange, 0.18f + 0.4f * recoil);
                drawTurretIcon(c, ics, name, ang, recoil, 1.0f);
                if (recoil > 0.0f) {
                    const float len = ics * (name == itemType[2] ? 0.72f : 0.52f);
                    const Vector2 tip = {c.x + cosf(ang * DEG2RAD) * len, c.y + sinf(ang * DEG2RAD) * len};
                    drawGlow(tip, ics * 0.55f, theme::yellow, recoil);
                }
            } else {
                const string name = item ? item->getName() : itemType[1];
                drawGlow(c, ics * 0.9f, name == itemType[4] ? theme::yellow : theme::cyan, 0.2f);
                drawChainIcon(c, ics, name, (float)now, cur->getTick(), 1.0f);
            }
            // Move cooldown: a ring around the item that empties as it recharges
            const int wait = cur->getMoveCooldown(i, j);
            if (wait > 0) {
                const float left = Clamp((wait - frac) / MOVE_COOLDOWN, 0.0f, 1.0f);
                DrawRing(c, ics * 0.46f, ics * 0.54f, -90.0f, -90.0f + 360.0f * left, 24, fade(theme::blueprint, 0.85f));
            }
        }
    }
}

// A chain that slowed someone sends out a ripple the size of its reach
void Scene::drawSlowPulses(const BoardLayout& L, float frac) const {
    BeginBlendMode(BLEND_ADDITIVE);
    for (const auto& s : cur->getSlows()) {
        const float k = (s.age + frac) / SLOW_EFFECT_TICKS;
        if (k >= 1.0f) continue;
        const Item* item = cur->itemAt(s.from.first, s.from.second);
        const bool fence = item && item->getName() == itemType[4];
        const float range = (float)(fence ? FENCE_RANGE : CHAIN_RANGE);
        const Vector2 c = gridToScreen(L, (float)s.from.first, (float)s.from.second);
        const float rad = L.cell * (0.4f + easeOut(k) * range);
        DrawRing(c, rad - max(1.5f, L.cell * 0.08f), rad, 0, 360, 48, fade(fence ? theme::yellow : theme::cyan, 0.35f * (1.0f - k)));
    }
    EndBlendMode();
}

// Under the enemies: the builder's fading trail, its flight line and its queued build sites
void Scene::drawBuilderUnder(const BoardLayout& L, float frac, double now) const {
    const Player& player = cur->getPlayer();
    const float cs = L.cell;
    const float t = (float)now;

    const auto& trail = player.getTrail();
    for (int k = (int)trail.size() - 1; k >= 0; k--) {
        const float a = 1.0f - (k + frac) / (PLAYER_TRAIL + 1);
        const Vector2 c = gridToScreen(L, (float)trail[k].first, (float)trail[k].second);
        DrawCircleV(c, cs * (0.24f - 0.03f * k), fade(theme::purple, 0.35f * a));
    }

    // Flight line: a faint line to the site with bright dots marching along it
    const auto& flight = player.getFlight();
    const int from = player.getFlightIdx();
    if (from < (int)flight.size()) {
        const auto pos = player.getPos();
        const Vector2 a = Vector2Lerp(gridToScreen(L, playerFrom.y, playerFrom.x), gridToScreen(L, (float)pos.first, (float)pos.second), frac);
        const Vector2 b = gridToScreen(L, (float)flight.back().first, (float)flight.back().second);
        DrawLineEx(a, b, max(1.0f, cs * 0.05f), fade(theme::yellow, 0.25f));
        for (int k = from; k < (int)flight.size(); k++) {
            const float wave = 0.5f + 0.5f * cosf(((k - from) - (cur->getTick() + frac)) * 2.0f * PI_F / 3.0f);
            const Vector2 c = gridToScreen(L, (float)flight[k].first, (float)flight[k].second);
            DrawCircleV(c, cs * (0.06f + 0.05f * wave), fade(theme::yellow, 0.35f + 0.65f * wave));
        }
    }

    // Build sites: a ghost of the item inside a spinning blueprint ring
    const auto& jobs = player.getJobs();
    for (int k = 0; k < (int)jobs.size(); k++) {
        const Vector2 c = gridToScreen(L, (float)jobs[k].cell.first, (float)jobs[k].cell.second);
        const bool current = k == 0;
        if (jobs[k].kind == Game::TURRET) drawTurretIcon(c, cs * ITEM_SCALE, itemType[0], -90.0f, 0.0f, 0.45f);
        else drawChainIcon(c, cs * ITEM_SCALE, itemType[1], t, cur->getTick(), 0.45f);
        drawDashedRing(c, cs * ITEM_SCALE * 0.50f, cs * ITEM_SCALE * 0.56f, 8, t * (current ? 120.0f : 40.0f), fade(theme::blueprint, current ? 0.95f : 0.6f));
        if (current && !player.isFlying()) {
            const float p = Clamp((player.getBuildProgress() + frac) / BUILD_TICKS, 0.0f, 1.0f);
            DrawRing(c, cs * ITEM_SCALE * 0.60f, cs * ITEM_SCALE * 0.70f, -90.0f, -90.0f + 360.0f * p, 32, theme::gold);
        }
    }
}

void Scene::drawEnemies(const BoardLayout& L, float frac, double now) const {
    const auto& es = cur->getEnemies();
    const float cs = L.cell;
    const float t = (float)now;
    const float e = easeOut(frac);
    const float maxHp = (float)max(1, cur->levelHealth());

    // Enemies sharing a cell are spread around its centre
    map<pair<int, int>, int> countAt;
    vector<int> slot(es.size(), 0);
    for (size_t i = 0; i < es.size(); i++) slot[i] = countAt[es[i].getPos()]++;

    // Cells that were hit this tick flash white
    map<pair<int, int>, bool> hitNow;
    for (const auto& a : cur->getAttacks())
        if (a.age == 0) hitNow[a.to] = true;

    vector<Vector2> where(es.size());
    vector<float> radius(es.size());
    for (size_t i = 0; i < es.size(); i++) {
        const auto p = es[i].getPos();
        const int n = countAt[p];
        const Vector2 g = enemyPos(es[i], now);
        Vector2 s = gridToScreen(L, g.y, g.x);
        if (n > 1) {
            const float a = 2.0f * PI_F * slot[i] / n + 0.6f;
            s = Vector2Add(s, {cosf(a) * cs * 0.2f, sinf(a) * cs * 0.2f});
        }
        float r = cs * (n > 1 ? ENEMY_RADIUS_SHARED : ENEMY_RADIUS);
        r *= 1.0f + 0.05f * sinf(t * 7.0f + i * 1.7f); // a little breathing
        if (enemyFresh[i]) r *= e;                     // pops out of the portal
        where[i] = s;
        radius[i] = r;
    }

    // Glow first, in one additive batch
    BeginBlendMode(BLEND_ADDITIVE);
    for (size_t i = 0; i < es.size(); i++) {
        const Color g = es[i].isSlowed() ? theme::cyan : spawnColor(es[i].getSpawn());
        DrawCircleGradient((int)where[i].x, (int)where[i].y, radius[i] * 2.4f, fade(g, 0.28f), fade(g, 0.0f));
    }
    EndBlendMode();

    for (size_t i = 0; i < es.size(); i++) {
        const Vector2 c = where[i];
        const float r = radius[i];
        if (r <= 0.5f) continue;
        const bool slowed = es[i].isSlowed();
        const Color team = spawnColor(es[i].getSpawn());
        const Color body = slowed ? mix(team, Color{120, 205, 255, 255}, 0.55f) : team;
        const Vector2 dir = enemyDir[i];

        // The pictures face left: mirror them while the enemy walks right.
        // A slowed enemy is tinted icy blue.
        const float spriteSize = r * 2.6f;
        const bool flip = dir.x > 0.1f;
        const Color tint = slowed ? Color{150, 215, 255, 255} : WHITE;
        if (!drawEnemyImage(es[i].getSpawn(), c, spriteSize, flip, tint)) {
            DrawCircleV(c, r, mix(body, theme::bg0, 0.6f));
            DrawCircleV(c, r * 0.84f, body);
            DrawCircleV({c.x - r * 0.25f, c.y - r * 0.3f}, r * 0.32f, fade(WHITE, 0.25f));

            // Eyes look where it is going next
            const Vector2 perp = {-dir.y, dir.x};
            for (int side = -1; side <= 1; side += 2) {
                const Vector2 eye = Vector2Add(c, Vector2Add(Vector2Scale(dir, r * 0.30f), Vector2Scale(perp, side * r * 0.30f)));
                DrawCircleV(eye, r * 0.20f, {245, 255, 245, 255});
                DrawCircleV(Vector2Add(eye, Vector2Scale(dir, r * 0.08f)), r * 0.10f, {10, 30, 20, 255});
            }
        }

        // Frost: a slow spinning dashed ring
        if (slowed) drawDashedRing(c, r * 1.12f, r * 1.26f, 6, t * 60.0f, fade({190, 240, 255, 255}, 0.9f));

        // Health ring once it has taken damage
        const float hp = es[i].getHealth() / maxHp;
        if (hp < 0.999f) {
            const Color hc = hp > 0.6f ? theme::green : hp > 0.3f ? theme::yellow : theme::red;
            const float w = max(1.5f, cs * 0.06f);
            DrawRing(c, r + w * 0.6f, r + w * 1.6f, 0, 360, 24, fade(BLACK, 0.5f));
            DrawRing(c, r + w * 0.6f, r + w * 1.6f, -90.0f, -90.0f + 360.0f * Clamp(hp, 0.0f, 1.0f), 24, hc);
        }

        if (hitNow.count(es[i].getPos())) {
            // Flash the picture's own shape white, or a circle without one
            BeginBlendMode(BLEND_ADDITIVE);
            const Color flash = fade(WHITE, 0.7f * (1.0f - frac));
            if (!drawEnemyImage(es[i].getSpawn(), c, spriteSize, flip, flash)) DrawCircleV(c, r * 0.9f, flash);
            EndBlendMode();
        }
    }

    // A count badge on crowded cells
    for (const auto& entry : countAt) {
        if (entry.second < 4) continue;
        const Vector2 c = gridToScreen(L, (float)entry.first.first, (float)entry.first.second);
        const Vector2 b = {c.x + cs * 0.32f, c.y - cs * 0.32f};
        DrawCircleV(b, cs * 0.22f, theme::red);
        drawTextCentered(to_string(entry.second), b, cs * 0.32f, WHITE);
    }
}

void Scene::drawShots(const BoardLayout& L, float frac, double now) const {
    const float cs = L.cell;
    // Shots land on the enemy where it is drawn, which may still be gliding into the cell that was hit
    map<pair<int, int>, Vector2> drawnAt; // hit cell -> {col, row} of an enemy in it
    for (const auto& en : cur->getEnemies()) drawnAt.emplace(en.getPos(), enemyPos(en, now));
    BeginBlendMode(BLEND_ADDITIVE);
    for (const auto& a : cur->getAttacks()) {
        const float k = (a.age + frac) / ATTACK_EFFECT_TICKS;
        if (k >= 1.0f) continue;
        const float alpha = 1.0f - k;
        const Item* item = cur->itemAt(a.from.first, a.from.second);
        const string name = item ? item->getName() : itemType[0];
        const Vector2 A0 = gridToScreen(L, (float)a.from.first, (float)a.from.second);
        const auto target = drawnAt.find(a.to);
        const Vector2 B = target != drawnAt.end() ? gridToScreen(L, target->second.y, target->second.x)
                                                  : gridToScreen(L, (float)a.to.first, (float)a.to.second);
        const Vector2 dir = Vector2Normalize(Vector2Subtract(B, A0));
        const Vector2 A = Vector2Add(A0, Vector2Scale(dir, cs * 0.45f));

        if (name == itemType[4]) { // electric fence: forked lightning
            const uint32_t seed = hash3(a.to.first * 64 + a.to.second, cur->getTick(), a.from.first * 64 + a.from.second);
            drawBolt(A0, B, 6, cs * 0.3f, seed, cs * 0.16f, fade(theme::yellow, 0.25f * alpha));
            drawBolt(A0, B, 6, cs * 0.3f, seed, max(1.0f, cs * 0.05f), fade(WHITE, alpha));
        } else if (name == itemType[2]) { // sniper: a heavy beam
            DrawLineEx(A, B, cs * 0.32f * alpha, fade(theme::sniper, 0.35f * alpha));
            DrawLineEx(A, B, max(1.5f, cs * 0.09f * alpha), fade(WHITE, alpha));
        } else if (name == itemType[3]) { // LMG: tracers racing to the target
            const float h = min(1.0f, (a.age + frac) * 2.5f);
            const Vector2 head = Vector2Lerp(A, B, h);
            const Vector2 tail = Vector2Lerp(A, B, max(0.0f, h - 0.35f));
            DrawLineEx(tail, head, max(1.5f, cs * 0.07f), fade(theme::lmg, alpha));
            DrawLineEx(A, B, 1.0f, fade(theme::lmg, 0.15f * alpha));
        } else { // turret
            DrawLineEx(A, B, cs * 0.20f * alpha, fade(theme::orange, 0.25f * alpha));
            DrawLineEx(A, B, max(1.5f, cs * 0.06f), fade(mix(theme::orange, WHITE, 0.5f), alpha));
        }
        const Color hit = name == itemType[4] ? theme::yellow : name == itemType[2] ? theme::sniper : theme::orange;
        DrawCircleGradient((int)B.x, (int)B.y, cs * 0.55f * (1.0f - k * 0.5f), fade(hit, 0.6f * alpha), fade(hit, 0.0f));
    }
    EndBlendMode();
}

// While the maze shifts, the Origin Shift root is a pulsing magenta beacon
void Scene::drawOrigin(const BoardLayout& L, double now) const {
    if (!cur->isShifting()) return;
    const auto o = cur->getOrigin();
    if (o.first < 0) return;
    const Vector2 c = gridToScreen(L, (float)o.first, (float)o.second);
    const float t = (float)now;
    drawGlow(c, L.cell * 2.0f, theme::magenta, 0.6f);
    for (int k = 0; k < 2; k++) {
        const float p = fmodf(t * 1.5f + k * 0.5f, 1.0f);
        const float r = L.cell * (0.3f + p * 1.2f);
        DrawRing(c, r - 2.0f, r, 0, 360, 32, fade(theme::magenta, 1.0f - p));
    }
    DrawPoly(c, 4, L.cell * 0.28f, t * 200.0f, WHITE);
}

void Scene::drawBuilder(const BoardLayout& L, float frac, double now) const {
    const Player& player = cur->getPlayer();
    const auto pos = player.getPos();
    const float cs = L.cell;
    const float t = (float)now;
    const Vector2 c = Vector2Lerp(gridToScreen(L, playerFrom.y, playerFrom.x), gridToScreen(L, (float)pos.first, (float)pos.second), frac);
    const bool building = !player.getJobs().empty() && !player.isFlying();
    const float hover = sinf(t * 5.0f) * cs * 0.05f;

    // Shadow on the ground, the drone floats above it
    DrawEllipse((int)c.x, (int)(c.y + cs * 0.28f), cs * 0.24f, cs * 0.09f, fade(BLACK, 0.45f));
    const Vector2 d = {c.x, c.y - cs * 0.06f + hover};
    drawGlow(d, cs * 1.2f, theme::purple, 0.55f);
    DrawCircleV(d, cs * 0.30f, mix(theme::purple, theme::bg0, 0.45f));
    DrawCircleV(d, cs * 0.24f, theme::purple);
    DrawPoly(d, 4, cs * 0.22f, t * 120.0f, fade(WHITE, 0.95f));
    DrawPoly(d, 4, cs * 0.13f, t * 120.0f + 45.0f, {255, 240, 255, 255});
    if (building) {
        const float s = t * 420.0f;
        DrawRing(d, cs * 0.36f, cs * 0.43f, s, s + 110.0f, 12, theme::gold);
        DrawRing(d, cs * 0.36f, cs * 0.43f, s + 180.0f, s + 290.0f, 12, theme::gold);
    }
}

void Scene::drawPreview(const BoardLayout& L, const BuildPreview& preview, double now) const {
    const auto& maze = cur->getMaze();
    const float cs = L.cell;
    const float t = (float)now;
    const float pulse = 0.5f + 0.5f * sinf(t * 6.0f);

    // Upgrade dialog open: the item it is for gets a gold frame
    if (preview.upgrading.first >= 0) {
        const auto u = preview.upgrading;
        const Rectangle r = cellRect(L, u.first, u.second, -cs * 0.12f);
        drawGlow(gridToScreen(L, (float)u.first, (float)u.second), cs * 1.4f, theme::gold, 0.4f + 0.3f * pulse);
        DrawRectangleRoundedLinesEx(r, 0.35f, 6, 2.5f, fade(theme::gold, 0.6f + 0.4f * pulse));
    }

    // Dragging an item: its current cell gets a dashed-looking blueprint frame
    if (preview.moving.first >= 0) {
        const auto mv = preview.moving;
        DrawRectangleRoundedLinesEx(cellRect(L, mv.first, mv.second, -cs * 0.1f), 0.35f, 6, 2.0f,
                                    fade(theme::blueprint, 0.5f + 0.4f * pulse));
        if (preview.cell == mv) return; // still over its own cell: nothing to drop yet
    }

    if (preview.cell.first < 0) return;
    const int r = preview.cell.first;
    const int c = preview.cell.second;
    const Vector2 center = gridToScreen(L, (float)r, (float)c);
    const int cell = maze[r][c];

    if (preview.breaking) {
        if (cell == Game::TURRET || cell == Game::CHAIN) {
            DrawRectangleRounded(cellRect(L, r, c, -cs * 0.05f), 0.35f, 6, fade(theme::red, 0.35f + 0.15f * pulse));
            drawCross(center, cs * 0.28f, max(2.5f, cs * 0.1f), fade(WHITE, 0.95f));
            DrawRectangleRoundedLinesEx(cellRect(L, r, c, -cs * 0.05f), 0.35f, 6, 2.0f, theme::red);
        } else {
            drawCross(center, cs * 0.18f, max(1.5f, cs * 0.06f), fade(theme::red, 0.6f));
        }
        return;
    }

    if (preview.kind == Game::SPACE) {
        // Nothing to place: hint that a plain turret / chain can be clicked for an upgrade
        if (preview.upgrading.first < 0 && cur->canUpgrade(r, c)) {
            DrawRectangleRoundedLinesEx(cellRect(L, r, c, -cs * 0.1f), 0.35f, 6, 2.0f, fade(theme::gold, 0.5f + 0.4f * pulse));
            drawTextCentered("UPGRADE", {center.x, center.y - cs * 0.85f}, max(11.0f, cs * 0.42f), theme::gold);
        }
        return;
    }

    const Rectangle box = cellRect(L, r, c, -cs * 0.08f);
    if (preview.buildable && preview.affordable) {
        DrawRectangleRounded(box, 0.35f, 6, fade(theme::blueprint, 0.25f));
        // A dragged item keeps its look (Sniper / LMG / Electric Fence); a new build is plain
        const Item* moved = preview.moving.first >= 0 ? cur->itemAt(preview.moving.first, preview.moving.second) : nullptr;
        if (preview.kind == Game::TURRET) drawTurretIcon(center, cs * ITEM_SCALE, moved ? moved->getName() : itemType[0], -90.0f, 0.0f, 0.75f);
        else drawChainIcon(center, cs * ITEM_SCALE, moved ? moved->getName() : itemType[1], t, cur->getTick(), 0.75f);
        DrawRectangleRoundedLinesEx(box, 0.35f, 6, 2.0f, fade(theme::blueprint, 0.6f + 0.4f * pulse));
    } else {
        DrawRectangleRounded(box, 0.35f, 6, fade(theme::red, 0.30f));
        DrawRectangleRoundedLinesEx(box, 0.35f, 6, 2.0f, theme::red);
        if (preview.buildable) drawTextCentered("$", center, cs * 0.7f, WHITE);
        else drawCross(center, cs * 0.22f, max(2.0f, cs * 0.08f), WHITE);
    }
}

void Scene::drawParticles(const BoardLayout& L) const {
    BeginBlendMode(BLEND_ADDITIVE);
    for (const Particle& p : particles) {
        if (!p.glow) continue;
        const float k = p.life / p.maxLife;
        DrawCircleV(gridToScreen(L, p.pos.y, p.pos.x), p.size * L.cell * (0.4f + 0.6f * k), fade(p.color, k));
    }
    EndBlendMode();
    for (const Particle& p : particles) {
        if (p.glow) continue;
        const float k = p.life / p.maxLife;
        const Vector2 c = gridToScreen(L, p.pos.y, p.pos.x);
        const float s = p.size * L.cell * 1.4f;
        DrawRectangleV({c.x - s / 2, c.y - s / 2}, {s, s}, fade(p.color, k));
    }
    for (const Floater& f : floaters) {
        const float k = f.life / f.maxLife;
        const Vector2 c = gridToScreen(L, f.pos.y, f.pos.x);
        const float size = max(14.0f, L.cell * 0.72f);
        drawTextCentered(f.text, {c.x + 1, c.y + 2}, size, fade(BLACK, 0.6f * k));
        drawTextCentered(f.text, c, size, fade(f.color, min(1.0f, k * 2.0f)));
    }
}

// "LEVEL 2" card that slides in over the board when a level starts
void Scene::drawBanner(const BoardLayout& L) const {
    if (bannerLeft <= 0.0f) return;
    const float in = Clamp((2.6f - bannerLeft) * 4.0f, 0.0f, 1.0f);
    const float out = Clamp(bannerLeft * 2.5f, 0.0f, 1.0f);
    const float a = min(in, out);
    const float h = L.cell * 3.4f;
    const float y = L.maze.y + L.maze.height * 0.22f - (1.0f - easeOut(in)) * L.cell;
    const Rectangle band = {L.maze.x, y, L.maze.width, h};
    DrawRectangleGradientH((int)band.x, (int)band.y, (int)(band.width / 2), (int)band.height, fade(theme::bg0, 0.0f), fade(theme::bg0, 0.85f * a));
    DrawRectangleGradientH((int)(band.x + band.width / 2), (int)band.y, (int)(band.width / 2) + 1, (int)band.height, fade(theme::bg0, 0.85f * a), fade(theme::bg0, 0.0f));
    const float cx = band.x + band.width / 2;
    DrawLineEx({cx - band.width * 0.25f, y}, {cx + band.width * 0.25f, y}, 2.0f, fade(bannerColor, 0.6f * a));
    DrawLineEx({cx - band.width * 0.25f, y + h}, {cx + band.width * 0.25f, y + h}, 2.0f, fade(bannerColor, 0.6f * a));
    drawTextCentered(bannerText, {cx, y + h * 0.40f}, L.cell * 1.5f, fade(bannerColor, a));
    drawTextCentered(bannerSub, {cx, y + h * 0.78f}, L.cell * 0.7f, fade(theme::textMid, a), false);
}
