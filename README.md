# Shifting Maze

Defend the core while the maze rewires itself. Build turrets and chains on the maze walls,
upgrade them, and move them around as the enemies' paths change.

**Play in the browser:** https://superswordtw.github.io/final-project/
(phones and tablets work too; play them in landscape)

## Controls

| | Mouse and keyboard | Touch |
|---|---|---|
| Pick a tool | click Turret / Chain / Break, or keys `1` `2` `3` | tap Turret / Chain / Break |
| Zoom and pan the board | mouse wheel to zoom, drag with the middle button to pan | pinch with two fingers to zoom, drag with two fingers to pan |
| Back to the whole maze | **Zoom out** | **Zoom out** |
| Build or break | click a wall / an item | tap a wall / an item (it acts when you lift your finger) |
| Upgrade or move an item | click it (or drag it onto another wall to move it) | tap it, then pick an upgrade or **Move** |
| Expand the item cap | `+5` button or key `4` | `+5` button |
| Stop the tool | right click, `Esc`, or **Cancel** | tap the tool again, or **Cancel** |
| Back to the menu | `Q` or **Menu** | **Menu** |

## Building

The game is C++17 with [raylib](https://www.raylib.com/) 5.5, which CMake downloads by itself.
The pictures in `src/image` and the fonts in `src/font` are compiled into the program.

### Desktop

```sh
cmake -B build
cmake --build build --config Release
```

### Web

Needs the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html)
(version 3.1.74 is the one the GitHub workflow uses):

```sh
emcmake cmake -B build-web
cmake --build build-web
python -m http.server -d build-web 8000
```

Then open http://localhost:8000. The page has to be served over HTTP: opening `index.html`
straight from disk doesn't work.

## Hosting

Every push to `main` runs [.github/workflows/pages.yml](.github/workflows/pages.yml), which builds
the web version and publishes it on GitHub Pages. To turn it on once: on GitHub go to
**Settings → Pages → Build and deployment** and set **Source** to **GitHub Actions**.

The site is just three static files (`index.html`, `index.js`, `index.wasm`), so it can also be
uploaded to any static host, such as itch.io (as an HTML game) or Netlify.

## Credits

Font: [Inter](https://rsms.me/inter/) by Rasmus Andersson, under the SIL Open Font License
(`src/font/OFL.txt`).
