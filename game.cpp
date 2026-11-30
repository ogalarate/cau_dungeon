// ============================================================================
//  CAU CAMPUS QUEST - gameplay core
//  --------------------------------------------------------------------------
//  Everything that is *game logic* lives here: the campus map, the collision
//  map, the building/room/area/quest tables, the avatar state machine and all
//  the rules (walking, entering and leaving buildings, stairs, floors, talking
//  to NPCs, looking at landmarks, finishing quests).
//
//  The HTML/JS layer only does three things:
//     * sends input (held keys + "interact") into cau_update / cau_interact
//     * reads the state through the cau_* getters
//     * paints that state on a <canvas> (sprites, tiles, HUD text)
//
//  Build (see build.sh):
//     emcc src/game.cpp -O2 -sSINGLE_FILE=1 -sMODULARIZE=1 ... -o build/cau.js
//  Native smoke test:
//     g++ -O2 -std=c++17 src/game.cpp -o build/cau_test && ./build/cau_test
// ============================================================================

#include <cmath>
#include <cstdint>
#include <queue>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define API extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define API extern "C"
#endif

namespace {

// ---------------------------------------------------------------------------
// constants
// ---------------------------------------------------------------------------
constexpr int T  = 32;   // world pixels per tile
constexpr int WW = 157;  // map width  in tiles
constexpr int WH = 253;  // map height in tiles
constexpr int IW = 704;  // interior width in pixels
constexpr int FH = 130;  // interior floor height in pixels

// ---------------------------------------------------------------------------
// world tables
// ---------------------------------------------------------------------------
struct Part  { int x, y, w, h; };
struct Room  { std::string name; int x; };
struct Spot  { int x, y; };                 // one tile on the map

struct Building {
  std::string id, name, color;
  int  facade = 0;            // palette index handed to the renderer
  bool locked = false;
  std::vector<Part> parts;    // footprint rectangles (tiles)
  int  doorX = 0, doorY = 0;  // tile where "E: enter" appears
  int  side  = 0;             // -1 door on the west wall, +1 east wall
  bool basement = false;      // entrance is on the south face instead
  std::vector<std::vector<Room>> floors;
};

struct Npc   { double x, y; std::string color, text; };
struct Area  { std::string name; double x, y, r; std::string desc; };
// kind 'b' = a room inside a building, 'a' = a spot on the campus
struct Quest { char kind; std::string owner, name, title, hint; };

std::vector<uint8_t>  tiles(WW * WH);    // terrain id per tile (renderer reads this)
std::vector<uint8_t>  solid(WW * WH);    // 1 = cannot walk
std::vector<uint8_t>  fence(WW * WH);    // 1 = fence / road edge
std::vector<Building> buildings;
std::vector<Npc>      npcs;
std::vector<Area>     areas;
std::vector<Quest>    quests;
std::vector<Spot>     lamps, benches, trees;   // decorations that block the avatar

// ---------------------------------------------------------------------------
// avatar state
// ---------------------------------------------------------------------------
struct State {
  bool   inside = false;
  double x = 128 * T, y = 31 * T;   // world position in pixels
  int    dir = 1;
  int    quest = 0;
  int    bindex = -1;               // building index while inside
  int    floor = 0;
  double ix = 70, iy = 0;           // interior position (x, floor offset)
  double time = 32;
  bool   stairsLatch = false;
  std::string prompt, toast;
  double toastT = 0, endTimer = -1;
  int    action = 0, arg = -1;      // pending interaction, executed by cau_interact()
  int    targetKind = 0, targetIdx = -1;
} S;

// pending action codes
enum { A_NONE = 0, A_ENTER = 1, A_EXIT = 2, A_TALK = 3, A_LOOK = 4, A_ROOM = 5 };

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------
void toast(const std::string& text, double seconds = 2.8) {
  S.toast = text;
  S.toastT = seconds;
}

int floorY(const Building& b, int floor) {          // same formula as the renderer
  return (int)(b.floors.size() - floor) * FH - 16;
}

bool canStand(double px, double py) {               // avatar hit box vs. solid map
  if (px < 0 || py < 0 || px >= WW * T || py >= WH * T) return false;
  auto at = [](double x, double y) {
    return solid[((int)(y / T)) * WW + (int)(x / T)] != 0;
  };
  return !at(px - 6, py + 4) && !at(px + 6, py + 4) &&
         !at(px - 6, py + 13) && !at(px + 6, py + 13);
}

int findBuilding(const std::string& id) {
  for (size_t i = 0; i < buildings.size(); ++i)
    if (buildings[i].id == id) return (int)i;
  return -1;
}

int findArea(const std::string& name) {
  for (size_t i = 0; i < areas.size(); ++i)
    if (areas[i].name == name) return (int)i;
  return -1;
}

// ---------------------------------------------------------------------------
// map construction - the campus footprint, roads, buildings and fence
// ---------------------------------------------------------------------------
void rect(int id, int x, int y, int w, int h, int solidFlag = -1) {
  for (int j = y; j < y + h; ++j)
    for (int i = x; i < x + w; ++i)
      if (i >= 0 && j >= 0 && i < WW && j < WH) {
        tiles[j * WW + i] = (uint8_t)id;
        if (solidFlag >= 0) solid[j * WW + i] = (uint8_t)solidFlag;
      }
}

void road(int id, int x0, int y0, int x1, int y1, int w) {
  const int n = (int)std::hypot((double)(x1 - x0), (double)(y1 - y0));
  for (int k = 0; k <= n; ++k) {
    const double fx = x0 + (double)(x1 - x0) * k / n;
    const double fy = y0 + (double)(y1 - y0) * k / n;
    rect(id, (int)std::lround(fx - w / 2.0), (int)std::lround(fy - w / 2.0), w, w);
  }
}

// campus boundary polygon (traced from the satellite screenshot)
bool insideCampus(double x, double y) {
  static const double PG[4][2] = { {17, 4}, {132, 4}, {127, 169}, {3, 248} };
  bool c = false;
  for (int i = 0, j = 3; i < 4; j = i++) {
    const double ax = PG[i][0], ay = PG[i][1], bx = PG[j][0], by = PG[j][1];
    if (((ay > y) != (by > y)) && x < (bx - ax) * (y - ay) / (by - ay) + ax) c = !c;
  }
  return c;
}

// ---------------------------------------------------------------------------
// decorations - trees, hedges, benches and lamp posts
//
// The renderer draws these objects from the very same rules (see the JS block
// "decorations"), so what you SEE standing in front of the avatar is exactly
// what BLOCKS the avatar. Nothing is drawn that you can walk through, and
// nothing invisible blocks you.
// ---------------------------------------------------------------------------
uint32_t tileHash(int x, int y) {                   // cheap stable per-tile random number
  return ((uint32_t)x * 73856093u) ^ ((uint32_t)y * 19349663u);
}

// rows where an E-W path crosses the main avenue: keep trees and lamps off them
bool crossesPath(int y) {
  static const int R[4][2] = { {83, 89}, {92, 97}, {123, 128}, {132, 139} };
  for (const auto& r : R)
    if (y >= r[0] - 1 && y <= r[1] + 1) return true;
  return false;
}

// a lawn tile that touches paving / path / plaza gets a hedge (1 tile in 9 stays open)
bool isHedge(int x, int y) {
  if (x < 1 || y < 1 || x >= WW - 1 || y >= WH - 1) return false;
  if (tiles[y * WW + x] != 4) return false;
  auto edge = [](int tx, int ty) {
    const int id = tiles[ty * WW + tx];
    return id == 0 || id == 2 || id == 3;
  };
  const bool touches = edge(x - 1, y) || edge(x + 1, y) || edge(x, y - 1) || edge(x, y + 1);
  return touches && (x * 7 + y * 3) % 9 != 0;
}

// can a lamp / bench / tree stand here? (open ground, not next to a door, an NPC or the spawn)
bool freeGround(int x, int y, const std::vector<Spot>& keepClear) {
  if (x <= 0 || y <= 0 || x >= WW - 1 || y >= WH - 1) return false;
  const int id = tiles[y * WW + x];
  if (!(id == 0 || id == 2 || id == 3 || id == 4)) return false;
  if (solid[y * WW + x] || fence[y * WW + x]) return false;
  for (const Spot& k : keepClear)
    if (std::hypot((double)(x - k.x), (double)(y - k.y)) <= 2.0) return false;
  return true;
}

void place(std::vector<Spot>& list, int x, int y, const std::vector<Spot>& keepClear) {
  if (!freeGround(x, y, keepClear)) return;
  list.push_back({x, y});
  solid[y * WW + x] = 1;
}

void decorate() {
  lamps.clear(); benches.clear(); trees.clear();

  // spots that must stay free: the spawn, every door and every NPC
  std::vector<Spot> keepClear = { {128, 31} };
  for (const Building& b : buildings) keepClear.push_back({b.doorX, b.doorY});
  for (const Npc& n : npcs) keepClear.push_back({(int)n.x, (int)n.y});

  // 1. hedges
  for (int y = 1; y < WH - 1; ++y)
    for (int x = 1; x < WW - 1; ++x)
      if (isHedge(x, y)) solid[y * WW + x] = 1;

  // 2. lamp posts: along the main avenue, around the plaza and at the gates
  static const int LAMP_FIXED[][2] = {
    {55, 168}, {81, 168}, {68, 168}, {55, 186}, {81, 186}, {68, 188},
    {129, 28}, {129, 34}, {125, 123}, {125, 129}
  };
  for (const auto& p : LAMP_FIXED) place(lamps, p[0], p[1], keepClear);
  for (int y = 14; y < 158; y += 8) {
    if (crossesPath(y)) continue;
    place(lamps, 60, y, keepClear);
    place(lamps, 65, y, keepClear);
  }

  // 3. benches
  static const int BENCH_FIXED[][2] = {
    {28, 96}, {40, 96}, {28, 116}, {40, 116}, {76, 10}, {90, 10}, {104, 10},
    {56, 150}, {68, 150}, {50, 172}, {86, 172}, {50, 182}, {86, 182}
  };
  for (const auto& p : BENCH_FIXED) place(benches, p[0], p[1], keepClear);

  // 4. trees: a double row along the avenue + scattered on the lawns
  for (int y = 16; y < 158; y += 8) {
    if (crossesPath(y) || crossesPath(y + 4)) continue;
    place(trees, 60, y, keepClear);
    place(trees, 66, y + 4, keepClear);
  }
  for (int y = 1; y < WH - 1; ++y)
    for (int x = 1; x < WW - 1; ++x)
      if (tiles[y * WW + x] == 4 && tileHash(x, y) % 9 == 3) place(trees, x, y, keepClear);

  // 5. people are solid too
  for (const Npc& n : npcs) solid[(int)n.y * WW + (int)n.x] = 1;
}

void buildWorld() {
  // --- terrain ---
  for (int y = 0; y < WH; ++y)
    for (int x = 0; x < WW; ++x)
      tiles[y * WW + x] = insideCampus(x + 0.5, y + 0.5) ? 0 : 11;

  // --- roads and surfaces (ids match the renderer's tile palette) ---
  rect(1, 134, 0, 17, 178);
  rect(2, 141, 0, 3, 172);
  road(1, 0, 253, 140, 176, 12);
  rect(1, 134, 166, 18, 14);
  rect(2, 18, 5, 98, 3);
  rect(1, 116, 5, 5, 166);
  rect(2, 61, 12, 4, 146);
  rect(2, 56, 28, 5, 3);
  rect(2, 65, 33, 51, 3);
  rect(2, 121, 30, 10, 3);
  rect(2, 37, 38, 3, 14);
  rect(2, 36, 52, 4, 35);
  rect(2, 16, 44, 3, 44);
  rect(2, 16, 84, 49, 5);
  rect(2, 65, 93, 51, 4);
  rect(2, 65, 124, 51, 4);
  rect(1, 116, 124, 19, 4);
  rect(2, 16, 133, 49, 6);
  rect(2, 26, 139, 3, 17);

  rect(4, 25, 92, 20, 28);
  rect(4, 70, 8, 46, 5);
  for (int y = 156; y < 226; ++y)
    for (int x = 7; x < 46; ++x)
      if (insideCampus(x + 0.5, y + 2.5)) tiles[y * WW + x] = 5;

  rect(6, 71, 36, 18, 18);
  rect(7, 89, 36, 15, 18);
  rect(12, 104, 36, 6, 18);
  rect(13, 110, 36, 6, 18);
  rect(1, 90, 52, 3, 41);
  rect(8, 93, 52, 23, 35);
  for (int y = 158; y < 200; ++y)
    for (int x = 46; x < 118; ++x)
      if (insideCampus(x + 0.5, y + 3.5)) tiles[y * WW + x] = 3;
  rect(9, 59, 171, 4, 4);
  rect(9, 76, 171, 4, 4);

  // --- buildings are solid ground for the avatar ---
  for (const Building& b : buildings)
    for (const Part& p : b.parts) rect(10, p.x, p.y, p.w, p.h, 1);

  // --- campus fence + gates (gates stay walkable) ---
  static const int FP[5][2] = { {17, 4}, {132, 4}, {127, 169}, {3, 248}, {17, 4} };
  static const int GT[3][3] = { {131, 31, 3}, {46, 221, 3}, {131, 126, 3} };
  for (int k = 0; k < 4; ++k) {
    const int ax = FP[k][0], ay = FP[k][1], bx = FP[k + 1][0], by = FP[k + 1][1];
    const int n = (int)std::hypot((double)(bx - ax), (double)(by - ay));
    for (int i = 0; i <= n; ++i) {
      const int x = (int)std::lround(ax + (double)(bx - ax) * i / n);
      const int y = (int)std::lround(ay + (double)(by - ay) * i / n);
      bool gate = false;
      for (int g = 0; g < 3; ++g)
        if (std::abs(x - GT[g][0]) <= GT[g][2] && std::abs(y - GT[g][1]) <= GT[g][2]) gate = true;
      if (gate || x < 0 || y < 0 || x >= WW || y >= WH) continue;
      fence[y * WW + x] = 1;
      solid[y * WW + x] = 1;
    }
  }

  // --- plaza fountains: the water basins are solid (you cannot walk through water) ---
  for (int f = 0; f < 2; ++f) {
    const int fx = f ? 76 : 59;
    for (int j = 0; j < 4; ++j)
      for (int i = 0; i < 4; ++i) {
        tiles[(171 + j) * WW + fx + i] = 3;
        solid[(171 + j) * WW + fx + i] = 1;
      }
  }

  // --- trees, hedges, benches, lamps, NPCs ---
  decorate();

  // --- everything outside the fence is closed, except a doorstep behind each gate ---
  for (int y = 0; y < WH; ++y)
    for (int x = 0; x < WW; ++x) {
      if (insideCampus(x + 0.5, y + 0.5)) continue;
      bool doorstep = false;
      for (int g = 0; g < 3; ++g)
        if (std::hypot((double)(x - GT[g][0]), (double)(y - GT[g][1])) <= 5.0) doorstep = true;
      if (!doorstep) solid[y * WW + x] = 1;
    }
}

// ---------------------------------------------------------------------------
// building / area / quest tables
// ---------------------------------------------------------------------------
void addRooms(Building& b, std::vector<std::vector<Room>> f) { b.floors = f; }

void buildTables() {
  auto B = [](const char* id, const char* name, const char* color, int facade) {
    Building b;
    b.id = id; b.name = name; b.color = color; b.facade = facade;
    b.basement = false; b.side = 0; b.locked = false;
    return b;
  };

  // Dormitory - the cream building with blue ribbon windows
  { Building b = B("dorm", "Dormitory", "#ded9c7", 0);
    b.parts = { {70, 14, 46, 18} }; b.doorX = 93; b.doorY = 32;
    addRooms(b, { { {"Dorm Reception", 220}, {"Laundry", 480} },
                  { {"Dorm Rooms (placeholder)", 350} } }); buildings.push_back(b); }

  // Edvent Hall
  { Building b = B("edv", "Edvent Hall", "#f0efe7", 7);
    b.parts = { {40, 43, 15, 41} }; b.doorX = 47; b.doorY = 84;
    addRooms(b, { { {"Events Hall", 350} }, { {"FabLab", 350} } }); buildings.push_back(b); }

  // Sports Hall
  { Building b = B("sport", "Sports Hall", "#dfe6ea", 6);
    b.parts = { {69, 52, 21, 41} }; b.doorX = 79; b.doorY = 93;
    addRooms(b, { { {"Reception", 120}, {"Table Tennis", 250}, {"Table Soccer", 370},
                   {"Indoor Volleyball", 500}, {"Swimming Pool", 630} },
                  { {"Gym", 350} } }); buildings.push_back(b); }

  // Library / Cafeteria / Chill Zone
  { Building b = B("lib", "Library, Cafeteria & Chill Zone", "#ece3cf", 4);
    b.parts = { {68, 98, 45, 26} }; b.doorX = 90; b.doorY = 124;
    addRooms(b, { { {"Cafeteria", 180}, {"Chill Zone", 420}, {"Library Entrance", 600} },
                  { {"Library", 300}, {"Study Rooms", 520} } }); buildings.push_back(b); }

  // A Block (entrance on the south face)
  { Building b = B("a", "A Block", "#f2efe7", 1);
    b.parts = { {13, 89, 11, 44}, {13, 123, 47, 10} }; b.doorX = 17; b.doorY = 88; b.basement = true;
    addRooms(b, { { {"A Block Reception (placeholder)", 250}, {"A-101", 420} },
                  { {"A-201", 300} } }); buildings.push_back(b); }

  // B Block
  { Building b = B("b", "B Block", "#f2efe7", 1);
    b.parts = { {45, 89, 15, 44} }; b.doorX = 52; b.doorY = 88; b.basement = true;
    addRooms(b, { { {"B-101 (placeholder)", 300} }, { {"B-201", 300} } }); buildings.push_back(b); }

  // Biomedical Devices Lab (side entrance, west)
  { Building b = B("bio", "Biomedical Devices Lab", "#dbe0dc", 2);
    b.parts = { {19, 43, 18, 9}, {19, 43, 8, 15} }; b.doorX = 18; b.doorY = 50; b.side = -1;
    addRooms(b, { { {"Lab (placeholder)", 350} } }); buildings.push_back(b); }

  // CAU Records (side entrance, east)
  { Building b = B("rec", "CAU Records", "#e6e3ee", 3);
    b.parts = { {30, 53, 6, 5} }; b.doorX = 36; b.doorY = 55; b.side = 1;
    addRooms(b, { { {"Music Studio", 350} } }); buildings.push_back(b); }

  // Technical Building - locked until its interior is designed
  { Building b = B("tech", "Technical Building (med students)", "#e0d8c4", 8);
    b.parts = { {21, 21, 35, 17} }; b.doorX = 56; b.doorY = 29; b.side = 1; b.locked = true;
    addRooms(b, { {} }); buildings.push_back(b); }

  // Healthcare Building
  { Building b = B("med", "Healthcare Building", "#e4eeea", 5);
    b.parts = { {79, 128, 31, 29} }; b.doorX = 94; b.doorY = 157;
    addRooms(b, { { {"Reception (placeholder)", 250}, {"Doctors Office (placeholder)", 450} } });
    buildings.push_back(b); }

  // landmarks the quest line sends you to
  areas = {
    { "CAU Logo Plaza", 68, 177, 10, "The CAU logo with two small fountains. A favourite photo spot." },
    { "Football pitch", 106, 70, 16, "The football pitch. The road beside it lets match crews cross." },
    { "Sports courts", 95, 45, 18, "Tennis, padel, basketball and volleyball courts." },
    { "Parking & south gate", 40, 222, 9, "Car entrance and parking." },
    { "East gate (dorm gate)", 128, 31, 6, "Officially the dorm gate, but non-residents use it too." },
    { "East entrance", 127, 126, 6, "A second entrance from the east avenue, between the library and the healthcare building." }
  };

  npcs = {
    { 126.5, 34, "#d96b6b", "This is the dorm gate, but everybody uses it to get in. Welcome!" },
    { 72, 180, "#6bb3d9", "See the big CAU logo and the fountains? Great spot for photos." },
    { 57.5, 70, "#d9c46b", "The Edvent Hall is on your left. Its 2nd floor is the FabLab." }
  };

  quests = {
    { 'b', "lib",   "Library",        "Find the Library",            "Library complex, 2nd floor" },
    { 'b', "lib",   "Cafeteria",      "Get lunch at the Cafeteria",  "Library complex, 1st floor" },
    { 'b', "edv",   "FabLab",         "Visit the FabLab",            "Edvent Hall, 2nd floor" },
    { 'b', "sport", "Gym",            "Try the Gym",                 "Sports Hall, 2nd floor" },
    { 'b', "sport", "Swimming Pool",  "See the Swimming Pool",       "Sports Hall, 1st floor" },
    { 'a', "",      "CAU Logo Plaza", "Take a photo at the CAU logo","South-east plaza, by the fountains" }
  };
}

// ---------------------------------------------------------------------------
// rules
// ---------------------------------------------------------------------------
void completeQuest() {
  S.quest++;
  if (S.quest >= (int)quests.size()) S.endTimer = 3.2;   // "you know the campus" toast
}

void updateTargets() {
  S.targetKind = 0; S.targetIdx = -1;
  if (S.quest >= (int)quests.size()) return;
  const Quest& q = quests[S.quest];
  if (q.kind == 'b') {
    const int bi = findBuilding(q.owner);
    if (bi >= 0) { S.targetKind = 1; S.targetIdx = bi; }
  } else {
    const int ai = findArea(q.name);
    if (ai >= 0) { S.targetKind = 2; S.targetIdx = ai; }
  }
}

void updateGame(double dt, bool kUp, bool kDown, bool kLeft, bool kRight, bool kRun) {
  S.time += dt;
  if (S.toastT > 0) { S.toastT -= dt; if (S.toastT <= 0) S.toast.clear(); }
  if (S.endTimer > 0) { S.endTimer -= dt; if (S.endTimer <= 0) { toast("🏆 You know the campus!", 4); S.endTimer = -1; } }

  S.prompt.clear();
  S.action = A_NONE; S.arg = -1;

  const int mv = (kRight ? 1 : 0) - (kLeft ? 1 : 0);
  if (mv) S.dir = mv;

  if (!S.inside) {
    // ---- walking on campus ----
    const double speed = (kRun ? 215.0 : 125.0) * dt;
    double dx = mv, dy = (kDown ? 1 : 0) - (kUp ? 1 : 0);
    const double len = std::hypot(dx, dy);
    if (len > 0) { dx = dx / len * speed; dy = dy / len * speed; }
    if (canStand(S.x + dx, S.y)) S.x += dx;
    if (canStand(S.x, S.y + dy)) S.y += dy;

    // nearest building door
    for (size_t i = 0; i < buildings.size(); ++i) {
      const Building& b = buildings[i];
      const double px = b.doorX * T + T / 2.0, py = b.doorY * T + T / 2.0;
      if (std::hypot(S.x - px, S.y - py) < 56) {
        S.prompt = b.locked ? ("🔒 " + b.name + " (coming soon)") : ("E: enter " + b.name);
        S.action = A_ENTER; S.arg = (int)i;
      }
    }
    // people to talk to
    for (size_t i = 0; i < npcs.size(); ++i) {
      if (std::hypot(S.x - npcs[i].x * T, S.y - npcs[i].y * T) < 50) {
        S.prompt = "E: talk"; S.action = A_TALK; S.arg = (int)i;
      }
    }
    // landmarks to look at
    for (size_t i = 0; i < areas.size(); ++i) {
      const Area& a = areas[i];
      if (std::hypot(S.x - a.x * T, S.y - a.y * T) < a.r * T * 0.6) {
        if (S.prompt.empty()) S.prompt = "E: look around";
        if (S.action == A_NONE) { S.action = A_LOOK; S.arg = (int)i; }
      }
    }
  } else {
    // ---- walking around inside a building ----
    const Building& b = buildings[S.bindex];
    S.ix = std::max(20.0, std::min((double)IW - 20.0, S.ix + mv * 140.0 * dt));
    S.iy += (floorY(b, S.floor) - S.iy) * std::min(1.0, dt * 10.0);

    if (S.floor == 0 && S.ix < 50) { S.prompt = "E: exit " + b.name; S.action = A_EXIT; }

    if (std::abs(S.ix - 110) < 34) {
      if (kUp && S.floor + 1 < (int)b.floors.size() && !S.stairsLatch) { S.floor++; S.stairsLatch = true; }
      else if (kDown && S.floor > 0 && !S.stairsLatch) { S.floor--; S.stairsLatch = true; }
      if (!kUp && !kDown) S.stairsLatch = false;
      if (b.floors.size() > 1) S.prompt = "↑ / ↓: stairs";
    }

    const std::vector<Room>& rooms = b.floors[S.floor];
    for (size_t k = 0; k < rooms.size(); ++k) {
      if (std::abs(S.ix - rooms[k].x) < 30) {
        S.prompt = "E: " + rooms[k].name;
        S.action = A_ROOM; S.arg = (int)k;
      }
    }
  }
  updateTargets();
}

// runs whatever interaction the last update offered
void interact() {
  switch (S.action) {
    case A_ENTER: {
      const Building& b = buildings[S.arg];
      if (b.locked) { toast("🔒 " + b.name + ": accessibility details coming soon."); return; }
      S.inside = true; S.bindex = S.arg; S.floor = 0;
      S.ix = 70; S.iy = floorY(b, 0);
      toast(b.name);
      break;
    }
    case A_EXIT: {
      const Building& b = buildings[S.bindex];
      S.inside = false;
      S.x = b.doorX * T + T / 2.0;
      S.y = b.doorY * T + (b.side ? T / 2.0 : (b.basement ? -T : T + 6));
      break;
    }
    case A_TALK:
      toast("💬 " + npcs[S.arg].text, 4.5);
      break;
    case A_LOOK: {
      const Area& a = areas[S.arg];
      toast("📍 " + a.name + ": " + a.desc, 4);
      if (S.quest < (int)quests.size()) {
        const Quest& q = quests[S.quest];
        if (q.kind == 'a' && q.name == a.name) {
          toast("✅ " + q.title + " — done!", 3.2);
          completeQuest();
        }
      }
      break;
    }
    case A_ROOM: {
      const Building& b = buildings[S.bindex];
      const Room& r = b.floors[S.floor][S.arg];
      if (S.quest < (int)quests.size()) {
        const Quest& q = quests[S.quest];
        if (q.kind == 'b' && q.owner == b.id && q.name == r.name) {
          toast("✅ " + q.title + " — done!", 3.2);
          completeQuest();
          break;
        }
      }
      toast("🚪 " + r.name + " (floor " + std::to_string(S.floor + 1) + ")");
      break;
    }
    default: break;
  }
  updateTargets();          // the quest may have just changed
}

void reset() {
  S = State();
  updateTargets();
}

}  // namespace

// ===========================================================================
//  C API used by the renderer / input layer
// ===========================================================================
API void cau_init() {
  buildTables();
  buildWorld();
  reset();
}

API void cau_update(double dt, int kUp, int kDown, int kLeft, int kRight, int kRun) {
  updateGame(dt, kUp != 0, kDown != 0, kLeft != 0, kRight != 0, kRun != 0);
}

API void cau_interact() { interact(); }

// --- map data -------------------------------------------------------------
API int          cau_w() { return WW; }
API int          cau_h() { return WH; }
API int          cau_tileSize() { return T; }
API const uint8_t* cau_tiles() { return tiles.data(); }
API const uint8_t* cau_fence() { return fence.data(); }
API int cau_tile(int x, int y) {
  return (x >= 0 && y >= 0 && x < WW && y < WH) ? tiles[y * WW + x] : 11;
}
API int cau_fenceAt(int x, int y) {
  return (x >= 0 && y >= 0 && x < WW && y < WH) ? fence[y * WW + x] : 0;
}
API int cau_solidAt(int x, int y) {                  // 1 = blocks the avatar
  return (x >= 0 && y >= 0 && x < WW && y < WH) ? solid[y * WW + x] : 1;
}
API int cau_hedgeAt(int x, int y) { return isHedge(x, y) ? 1 : 0; }

// --- decorations (lamp posts, benches, trees) ------------------------------
API int cau_lampCount()  { return (int)lamps.size(); }
API int cau_lampX(int i) { return lamps[i].x; }
API int cau_lampY(int i) { return lamps[i].y; }
API int cau_benchCount()  { return (int)benches.size(); }
API int cau_benchX(int i) { return benches[i].x; }
API int cau_benchY(int i) { return benches[i].y; }
API int cau_treeCount()  { return (int)trees.size(); }
API int cau_treeX(int i) { return trees[i].x; }
API int cau_treeY(int i) { return trees[i].y; }

// --- avatar state ---------------------------------------------------------
API int    cau_inside()     { return S.inside ? 1 : 0; }
API double cau_x()          { return S.x; }
API double cau_y()          { return S.y; }
API int    cau_dir()        { return S.dir; }
API double cau_time()       { return S.time; }
API int    cau_bindex()     { return S.bindex; }
API int    cau_floor()      { return S.floor; }
API double cau_ix()         { return S.ix; }
API double cau_iy()         { return S.iy; }
API const char* cau_prompt(){ return S.prompt.c_str(); }
API const char* cau_toast() { return S.toastT > 0 ? S.toast.c_str() : ""; }

// --- quest state ----------------------------------------------------------
API int cau_quest()        { return S.quest; }
API int cau_questTotal()   { return (int)quests.size(); }
API const char* cau_questTitle() { return S.quest < (int)quests.size() ? quests[S.quest].title.c_str() : ""; }
API const char* cau_questHint()  { return S.quest < (int)quests.size() ? quests[S.quest].hint.c_str()  : ""; }
API const char* cau_questName()  { return S.quest < (int)quests.size() ? quests[S.quest].name.c_str()  : ""; }
API int cau_targetKind()   { return S.targetKind; }          // 0 none, 1 building, 2 area
API int cau_targetIndex()  { return S.targetIdx; }

// --- building table (read by the renderer) --------------------------------
API int         cau_bcount()            { return (int)buildings.size(); }
API const char* cau_bid(int i)          { return buildings[i].id.c_str(); }
API const char* cau_bname(int i)        { return buildings[i].name.c_str(); }
API const char* cau_bcolor(int i)       { return buildings[i].color.c_str(); }
API int         cau_bfacade(int i)      { return buildings[i].facade; }
API int         cau_blockedB(int i)     { return buildings[i].locked ? 1 : 0; }
API int         cau_bparts(int i)       { return (int)buildings[i].parts.size(); }
API int         cau_bpart(int i, int k, int field) {
  const Part& p = buildings[i].parts[k];
  return field == 0 ? p.x : field == 1 ? p.y : field == 2 ? p.w : p.h;
}
API int cau_bdoorX(int i) { return buildings[i].doorX; }
API int cau_bdoorY(int i) { return buildings[i].doorY; }
API int cau_bside(int i)  { return buildings[i].side; }       // -1 west, +1 east, 0 none
API int cau_bbasement(int i) { return buildings[i].basement ? 1 : 0; }
API int cau_bfloors(int i) { return (int)buildings[i].floors.size(); }
API int cau_brooms(int i, int f) { return (int)buildings[i].floors[f].size(); }
API const char* cau_broomName(int i, int f, int k) { return buildings[i].floors[f][k].name.c_str(); }
API int cau_broomX(int i, int f, int k) { return buildings[i].floors[f][k].x; }

// --- NPC table ------------------------------------------------------------
API int    cau_ncount()   { return (int)npcs.size(); }
API double cau_nx(int i)  { return npcs[i].x * T; }
API double cau_ny(int i)  { return npcs[i].y * T; }
API const char* cau_ncolor(int i) { return npcs[i].color.c_str(); }

// --- area table -----------------------------------------------------------
API int    cau_acount()   { return (int)areas.size(); }
API double cau_ax(int i)  { return areas[i].x * T; }
API double cau_ay(int i)  { return areas[i].y * T; }
API double cau_ar(int i)  { return areas[i].r * T * 0.6; }

// ===========================================================================
//  native smoke test (not part of the web build)
// ===========================================================================
#ifndef __EMSCRIPTEN__
#include <cstdio>

static int fails = 0;
static void check(const char* what, bool ok) {
  std::printf("%s  %s\n", ok ? "[ok]" : "[FAIL]", what);
  if (!ok) fails++;
}

// flood fill over the walkable map (8 px cells) starting from the spawn point
static std::vector<uint8_t> floodFromSpawn() {
  const int CW = WW * T / 8, CH = WH * T / 8;
  std::vector<uint8_t> seen((size_t)CW * CH, 0);
  std::queue<std::pair<int, int>> q;
  const int sx = (int)(128 * T) / 8, sy = (int)(31 * T) / 8;
  seen[(size_t)sy * CW + sx] = 1;
  q.push({sx, sy});
  const int DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
  while (!q.empty()) {
    const auto [cx, cy] = q.front(); q.pop();
    for (int k = 0; k < 4; ++k) {
      const int nx = cx + DX[k], ny = cy + DY[k];
      if (nx < 0 || ny < 0 || nx >= CW || ny >= CH || seen[(size_t)ny * CW + nx]) continue;
      if (!canStand(nx * 8.0 + 4, ny * 8.0 + 4)) continue;
      seen[(size_t)ny * CW + nx] = 1;
      q.push({nx, ny});
    }
  }
  return seen;
}

// can the avatar get within `radius` pixels of (px, py)?
static bool canReach(const std::vector<uint8_t>& seen, double px, double py, double radius) {
  const int CW = WW * T / 8, CH = WH * T / 8;
  const int r = (int)(radius / 8) + 1;
  for (int dy = -r; dy <= r; ++dy)
    for (int dx = -r; dx <= r; ++dx) {
      const int cx = (int)(px / 8) + dx, cy = (int)(py / 8) + dy;
      if (cx < 0 || cy < 0 || cx >= CW || cy >= CH || !seen[(size_t)cy * CW + cx]) continue;
      if (std::hypot(cx * 8.0 + 4 - px, cy * 8.0 + 4 - py) < radius) return true;
    }
  return false;
}

int main() {
  cau_init();

  check("spawn tile is walkable", canStand(128 * T, 31 * T));
  check("dormitory footprint is solid", !canStand(93 * T, 20 * T));
  check("quest 0 targets a building", cau_targetKind() == 1);
  check("quest 0 target is the library", buildings[cau_targetIndex()].id == "lib");

  // --- what you see is what blocks you ---
  check("lamp posts exist", lamps.size() > 20);
  check("benches exist", benches.size() >= 8);
  check("trees exist", trees.size() > 40);
  check("every lamp blocks the avatar", [] { for (auto& p : lamps) if (!solid[p.y * WW + p.x]) return false; return true; }());
  check("every tree blocks the avatar",  [] { for (auto& p : trees) if (!solid[p.y * WW + p.x]) return false; return true; }());
  check("every bench blocks the avatar", [] { for (auto& p : benches) if (!solid[p.y * WW + p.x]) return false; return true; }());
  check("fountain basin blocks the avatar", !canStand(61 * T, 172 * T) && !canStand(78 * T, 173 * T));
  check("hedges block the avatar", [] { int n = 0; for (int y = 1; y < WH - 1; ++y) for (int x = 1; x < WW - 1; ++x) if (isHedge(x, y)) { ++n; if (!solid[y * WW + x]) return false; } return n > 100; }());
  check("NPCs block the avatar", !canStand(72 * T, 180 * T + 2));
  check("outside the fence is closed", !canStand(5 * T, 120 * T) && !canStand(150 * T, 100 * T));
  check("east gate is still open", canStand(131 * T + 16, 31 * T + 4));
  check("south gate is still open", canStand(46 * T + 16, 221 * T + 4));

  // --- nothing important may be walled in ---
  {
    const std::vector<uint8_t> seen = floodFromSpawn();
    for (const Building& b : buildings) {
      const bool ok = canReach(seen, b.doorX * T + T / 2.0, b.doorY * T + T / 2.0, 55);
      check(("door reachable: " + b.id).c_str(), ok);
    }
    for (const Area& a : areas)
      check(("area reachable: " + a.name).c_str(), canReach(seen, a.x * T, a.y * T, a.r * T * 0.6 - 1));
    for (size_t i = 0; i < npcs.size(); ++i)
      check(("npc reachable: #" + std::to_string(i)).c_str(), canReach(seen, npcs[i].x * T, npcs[i].y * T, 49));
  }

  const double x0 = S.x;
  updateGame(1.0, false, false, true, false, false);   // walk left for 1 s
  check("walking moves the avatar", S.x < x0);

  // walk up to the dorm door and enter
  S.x = 93 * T + T / 2.0; S.y = 32 * T + T / 2.0;
  updateGame(0.016, false, false, false, false, false);
  check("dorm offers an enter prompt", S.prompt.rfind("E: enter", 0) == 0);
  interact();
  check("avatar is inside the dormitory", S.inside && buildings[S.bindex].id == "dorm");
  check("interior starts on floor 1", S.floor == 0);

  // stairs: walk to the stairs column and press up
  S.ix = 110; updateGame(0.016, true, false, false, false, false);
  check("stairs go up to floor 2", S.floor == 1);

  // exit
  S.floor = 0; S.ix = 30; updateGame(0.016, false, false, false, false, false);
  check("exit prompt at the door", S.prompt.rfind("E: exit", 0) == 0);
  interact();
  check("back outside after exit", !S.inside);

  // quest line: Library (floor 2) then Cafeteria (floor 1) of the same building
  const int lib = findBuilding("lib");
  check("library index found", lib >= 0);
  S.x = buildings[lib].doorX * T + T / 2.0;
  S.y = buildings[lib].doorY * T + T / 2.0;
  updateGame(0.016, false, false, false, false, false);
  interact();
  check("inside the library", S.inside && S.bindex == lib);
  S.floor = 1; S.ix = 300; updateGame(0.016, false, false, false, false, false);
  check("library room offered on floor 2", S.prompt == "E: Library");
  interact();
  check("quest advanced to the Cafeteria", cau_quest() == 1);
  S.floor = 0; S.ix = 180; updateGame(0.016, false, false, false, false, false);
  check("cafeteria prompt offered", S.prompt == "E: Cafeteria");
  interact();
  check("quest advanced past the Cafeteria", cau_quest() == 2);
  check("next target is the Edvent Hall",
        cau_targetKind() == 1 && buildings[cau_targetIndex()].id == "edv");

  // locked building refuses entry
  const int tech = findBuilding("tech");
  S.inside = false;
  S.x = buildings[tech].doorX * T + T / 2.0;
  S.y = buildings[tech].doorY * T + T / 2.0;
  updateGame(0.016, false, false, false, false, false);
  interact();
  check("technical building stays locked", !S.inside);

  // the last quest (the CAU logo plaza) completes the chain
  S.quest = (int)quests.size() - 1;
  S.x = 68 * T; S.y = 177 * T;
  updateGame(0.016, false, false, false, false, false);
  interact();
  check("all quests complete", cau_quest() == (int)quests.size());
  check("no target once finished", cau_targetKind() == 0);

  std::printf(fails ? "\n%d CHECK(S) FAILED\n" : "\nall checks passed\n", fails);
  return fails ? 1 : 0;
}
#endif
