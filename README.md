# CAU Campus Quest — C++ gameplay build

This version sends movement, collision, building entry, stairs, NPC and landmark interactions, and quest progress to `game.cpp`, compiled to WebAssembly. The HTML/JavaScript still handles the browser, keyboard/touch input, Canvas drawing, and interface. That is normal for a C++ game running in a web browser.

## Play it

The compiled browser files are included in `build/`, so Emscripten is not needed just to play.

1. Open a terminal in this folder.
2. Start a local web server:

   ```bash
   python3 -m http.server 8000
   ```

3. Open <http://localhost:8000> in your browser.
4. To stop the server, return to the terminal and press `Ctrl+C`.

Use **WASD** or the arrow keys to move, **Shift** to run, **E** to interact, and **M** to open the map. The on-screen controls work on touch screens.

## Rebuild after changing `game.cpp`

Install and activate the Emscripten SDK first. Then run:

```bash
./build.sh
```

The script replaces `build/cau.js` and `build/cau.wasm`. Refresh the browser page after rebuilding.

## Deploy to Render

Create a **Static Site** for this folder. The prebuilt `build/` files are included, so the static site does not need to compile C++. Set the publish directory to the project folder (`.`) and leave the build command empty. The browser loads `index.html`, which loads the generated JavaScript loader and WebAssembly file from `build/`.

If you change `game.cpp`, rebuild with Emscripten before deploying the updated files.
