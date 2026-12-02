# CAU Campus Quest

Explore a pixel-art version of the Central Asian University campus, visit buildings, talk to people, and complete campus quests.

## Play online

[Play CAU Campus Quest](https://cau-dungeon2026.onrender.com/)

## How to play

- **Move:** WASD or arrow keys
- **Run:** Shift
- **Interact:** E
- **Open the map:** M
- **Skip ahead two hours:** T
- **Touch screens:** Use the on-screen buttons

Follow the quest and hint in the top-left corner. Walk near a person, building, or landmark and press **E** when an interaction prompt appears.

## Run it on your computer

1. Download and extract this repository.
2. Open a terminal in the folder containing `index.html`.
3. Start a local web server:

   **Windows**
   ```bash
   py -m http.server 8000
   ```

   **macOS or Linux**
   ```bash
   python3 -m http.server 8000
   ```

4. Open <http://localhost:8000> in your browser.
5. To stop the server, return to the terminal and press **Ctrl+C**.

The game needs to be opened through a local web server so the browser can load its WebAssembly files.

## About the project
## Team
- [@ogalarate](https://github.com/ogalarate) — 260373 Lead Programmer
- [@difoldik](https://github.com/difoldik) — 260356 Documentation and Presentation Lead
- [umurodov686-commits](https://github.com/umurodov686-commits) — 260353 Content and Data Lead, Tester

The gameplay rules are written in C++ and compiled to WebAssembly. The browser page uses JavaScript for controls, drawing, and the interface.

This is a prototype, and some building interiors are simplified.
