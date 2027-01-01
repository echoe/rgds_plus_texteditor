// Dual-screen text editor for the Anbernic RG DS Plus (SDL2 + stb_truetype).
#include <SDL.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <climits>
#include <cstdlib>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
using std::string; using std::vector;

static int W, H; static vector<Uint32> fb;
static stbtt_fontinfo font; static vector<unsigned char> fontData;
static SDL_Rect page, kb;

static void fill(SDL_Rect r, Uint32 c) {
    for (int y = std::max(0, r.y); y < std::min(H, r.y + r.h); y++)
        for (int x = std::max(0, r.x); x < std::min(W, r.x + r.w); x++) fb[y * W + x] = c;
}
static int advance(int px) { int a, l; stbtt_GetCodepointHMetrics(&font, 'M', &a, &l); return std::max(1, (int)(a * stbtt_ScaleForPixelHeight(&font, px) + .5f)); }
static void glyph(int x, int y, int cp, int px, Uint32 col) {
    float s = stbtt_ScaleForPixelHeight(&font, px); int w, h, ox, oy, asc, d, g;
    stbtt_GetFontVMetrics(&font, &asc, &d, &g);
    unsigned char* b = stbtt_GetCodepointBitmap(&font, s, s, cp, &w, &h, &ox, &oy);
    if (!b) return;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int X = x + ox + i, Y = y + (int)(asc * s) + oy + j, a = b[j * w + i];
        if (X < 0 || Y < 0 || X >= W || Y >= H || !a) continue;
        Uint32 bg = fb[Y * W + X], out = 0xFF000000u;
        for (int k = 0; k < 24; k += 8) out |= ((((col >> k) & 255) * a + ((bg >> k) & 255) * (255 - a)) / 255) << k;
        fb[Y * W + X] = out;
    }
    stbtt_FreeBitmap(b, nullptr);
}
// UTF-8 helpers: positions are byte offsets that always sit on a character boundary.
static size_t nextp(const string& s, size_t p) { if (p < s.size()) p++; while (p < s.size() && (s[p] & 0xC0) == 0x80) p++; return p; }
static size_t prevp(const string& s, size_t p) { if (p) p--; while (p && (s[p] & 0xC0) == 0x80) p--; return p; }
static int decode(const string& s, size_t p) {
    unsigned char c = s[p]; int n = (int)(nextp(s, p) - p);
    int cp = n == 1 ? c : c & (0x7F >> n);
    for (int i = 1; i < n; i++) cp = (cp << 6) | (s[p + i] & 0x3F);
    return cp;
}
static void label(int x, int y, const string& s, int px, Uint32 col) { int a = advance(px); for (size_t p = 0; p < s.size(); p = nextp(s, p), x += a) glyph(x, y, decode(s, p), px, col); }

static string dir, path, text, msg;
static size_t cur = 0; static int top = 0, fontPx = 28, shift = 0, sym = 0;
static bool dirty = false, picking = false, naming = false, swapped = false, run = true;
static string nameBuf; static vector<string> files; static int sel = 0;
static Uint32 lastEdit = 0;
struct Snap { string t; size_t c; }; static vector<Snap> undo;
struct Row { size_t a, b; }; static vector<Row> rows;

static string bdir; static bool backedUp = false; static Uint32 armed = 0;
static string parent(const string& p) { size_t i = p.rfind('/'); return i == 0 || i == string::npos ? "/" : p.substr(0, i); }
static string join(const string& d, const string& n) { return (d == "/" ? "" : d) + "/" + n; }
static string real(const string& p) { char b[PATH_MAX]; return realpath(p.c_str(), b) ? string(b) : p; }
static bool inNotes() { return path.compare(0, dir.size() + 1, dir + "/") == 0; }
static bool writeFile(const string& to, const string& data, const struct stat* st, mode_t mode) {
    string tmp = to + ".tmp"; FILE* f = fopen(tmp.c_str(), "wb");
    bool ok = f && fwrite(data.data(), 1, data.size(), f) == data.size();
    if (f) { ok = fflush(f) == 0 && ok; fsync(fileno(f)); ok = fclose(f) == 0 && ok; }
    if (ok) {   // keep owner and permissions; FAT/exFAT cards may refuse, which is harmless
        if (st && chown(tmp.c_str(), st->st_uid, st->st_gid)) {}
        chmod(tmp.c_str(), mode);
        ok = rename(tmp.c_str(), to.c_str()) == 0;
    }
    if (!ok) remove(tmp.c_str());
    return ok;
}
static bool save() {
    if (path.empty()) return false;
    struct stat st; bool old = stat(path.c_str(), &st) == 0;
    mode_t mode = old ? (st.st_mode & 07777) : (path.size() > 3 && path.substr(path.size() - 3) == ".sh" ? 0755 : 0644);
    if (old && !inNotes() && !backedUp) {   // one .bak of the file as it was before editing
        string was; char buf[4096]; size_t n; FILE* f = fopen(path.c_str(), "rb"); bool ok = f;
        if (f) { while ((n = fread(buf, 1, sizeof buf, f)) > 0) was.append(buf, n); ok = !ferror(f); fclose(f); }
        if (!ok || !writeFile(path + ".bak", was, &st, mode)) { msg = "Backup failed, NOT saved"; lastEdit = SDL_GetTicks(); return false; }
        backedUp = true;
    }
    bool ok = writeFile(path, text, old ? &st : nullptr, mode);
    if (ok) { dirty = false; armed = 0; msg = "Saved"; } else { msg = "SAVE FAILED"; lastEdit = SDL_GetTicks(); }
    return ok;
}
// Call before leaving a file. Notes are saved; other files are only saved by Save.
static bool leave() {
    if (!dirty) return true;
    if (inNotes()) return save();
    if (armed && SDL_GetTicks() - armed < 4000) { dirty = false; return true; }
    armed = SDL_GetTicks(); msg = "UNSAVED: Save, or repeat to discard"; return false;
}
static bool load(const string& p) {
    struct stat st;
    if (stat(p.c_str(), &st) || !S_ISREG(st.st_mode)) { msg = "Cannot open"; return false; }
    FILE* f = fopen(p.c_str(), "rb"); if (!f) { msg = "Cannot open"; return false; }
    string t; char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && t.size() <= 1000000) t.append(buf, n);
    bool bad = ferror(f) || t.size() > 1000000 || t.find('\0') != string::npos; fclose(f);
    if (bad) { msg = "Not a text file, or over 1 MB"; return false; }
    text = t; path = real(p); cur = 0; top = 0; dirty = backedUp = false; armed = 0; undo.clear(); msg.clear(); return true;
}
static void newFile() {
    string where = picking ? bdir : dir;
    if (!leave()) return;
    struct stat st; int i = 1; string p;
    do p = join(where, "note-" + std::to_string(i++) + ".txt"); while (stat(p.c_str(), &st) == 0);
    path = p; text.clear(); cur = 0; top = 0; undo.clear(); dirty = backedUp = picking = false; msg = "New file";
}
static void browse(const string& d) {
    DIR* h = opendir(d.c_str()); if (!h) { msg = "Cannot open folder"; return; }
    vector<string> ds, fs; struct stat st;
    while (dirent* e = readdir(h)) {
        string n = e->d_name; if (n == "." || n == "..") continue;
        if (!stat(join(d, n).c_str(), &st) && S_ISDIR(st.st_mode)) ds.push_back(n + "/"); else fs.push_back(n);
    }
    closedir(h); std::sort(ds.begin(), ds.end()); std::sort(fs.begin(), fs.end());
    files = {"../"}; files.insert(files.end(), ds.begin(), ds.end()); files.insert(files.end(), fs.begin(), fs.end());
    bdir = d; sel = 0; picking = true; msg.clear();
}
static void openSel() {
    if (sel >= (int)files.size()) return;
    string n = files[sel];
    if (n == "../") browse(parent(bdir));
    else if (n.back() == '/') browse(join(bdir, n.substr(0, n.size() - 1)));
    else if (leave() && load(join(bdir, n))) picking = false;
}

static void snapshot() { undo.push_back({text, cur}); if (undo.size() > 100) undo.erase(undo.begin()); }
static void changed() { dirty = true; armed = 0; lastEdit = SDL_GetTicks(); msg.clear(); }
static void insert(const string& s) {
    if (naming) { for (char c : s) if (c != '/' && c != '\n' && nameBuf.size() < 60) nameBuf += c; return; }
    if (picking || text.size() > 1000000) return;
    snapshot(); text.insert(cur, s); cur += s.size(); changed();
}
static void backspace() {
    if (naming) { if (!nameBuf.empty()) nameBuf.erase(prevp(nameBuf, nameBuf.size())); return; }
    if (picking) { browse(parent(bdir)); return; }
    if (!cur) return;
    snapshot(); size_t p = prevp(text, cur); text.erase(p, cur - p); cur = p; changed();
}
static void finishName() {
    naming = false; struct stat st; string p = join(parent(path), nameBuf);
    if (nameBuf.empty() || nameBuf == "." || nameBuf == "..") { msg = "Bad name"; return; }
    if (p == path) return;
    if (stat(p.c_str(), &st) == 0) { msg = "That name already exists"; return; }
    if (stat(path.c_str(), &st) != 0) { path = p; save(); }
    else if (rename(path.c_str(), p.c_str()) == 0) { path = p; msg = "Renamed"; }
    else msg = "Rename failed";
}
static void enter() { if (naming) finishName(); else if (picking) openSel(); else insert("\n"); }

static void wrap() {
    int a = advance(fontPx), cols = std::max(1, (page.w - 16) / a), n = 0; rows.clear(); size_t start = 0;
    for (size_t p = 0; p < text.size(); p = nextp(text, p)) {
        if (text[p] == '\n') { rows.push_back({start, p}); start = p + 1; n = 0; continue; }
        if (n == cols) { rows.push_back({start, p}); start = p; n = 0; }
        n++;
    }
    rows.push_back({start, text.size()});
}
static int curRow() { int r = 0; for (int i = 0; i < (int)rows.size(); i++) if (rows[i].a <= cur) r = i; return r; }
static int colOf(int r, size_t p) { int n = 0; for (size_t i = rows[r].a; i < p; i = nextp(text, i)) n++; return n; }
static size_t atCol(int r, int c) { size_t p = rows[r].a; while (c-- > 0 && p < rows[r].b) p = nextp(text, p); return p; }
static void vmove(int d) {
    if (picking) { sel = std::max(0, std::min((int)files.size() - 1, sel + d)); return; }
    wrap(); int r = curRow(), t = std::max(0, std::min((int)rows.size() - 1, r + d));
    cur = atCol(t, colOf(r, cur));
}

struct Key { string lab, act; SDL_Rect r; };
static vector<Key> keys;
static void layout() {
    const char* base[4] = {"1234567890-=", "qwertyuiop[]", "asdfghjkl;'`", "zxcvbnm,./\\"};
    const char* up[4]   = {"!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"~", "ZXCVBNM<>?|"};
    vector<vector<string>> rs = {{"Save", "Open", "New", "Name", "Undo", "A-", "A+", "Quit"}};
    for (int i = 0; i < 4; i++) { vector<string> r; for (const char* c = (shift || sym ? up : base)[i]; *c; c++) r.push_back(string(1, *c)); rs.push_back(r); }
    rs[4].push_back("Bksp");
    rs.push_back({"Shift", "Tab", "Space", "Enter", "Home", "End", "<", "^", "v", ">"});
    keys.clear(); int rh = kb.h / rs.size();
    for (size_t j = 0; j < rs.size(); j++) {
        float units = 0, x = 0; for (auto& s : rs[j]) units += s == "Space" ? 3 : 1;
        for (auto& s : rs[j]) { float u = s == "Space" ? 3 : 1; int x0 = kb.x + (int)(x * kb.w / units), x1 = kb.x + (int)((x + u) * kb.w / units); keys.push_back({s, s, {x0 + 2, kb.y + (int)j * rh + 2, x1 - x0 - 4, rh - 4}}); x += u; }
    }
}
static void act(const string& k) {
    if (k.size() == 1 && k != "<" && k != ">" && k != "^" && k != "v") { insert(k); if (shift == 1) shift = 0; }
    else if (k == "<" && shift) { insert("<"); } else if (k == ">" && shift) { insert(">"); }
    else if (picking && (k == "Home" || k == "End")) browse(k == "Home" ? dir : parent(parent(dir)));
    else if (picking && k == "<") browse(parent(bdir));
    else if (picking && k == ">") openSel();
    else if (k == "<") cur = prevp(text, cur); else if (k == ">") cur = nextp(text, cur);
    else if (k == "^") vmove(-1); else if (k == "v") vmove(1);
    else if (k == "Space") insert(" "); else if (k == "Tab") insert("    ");
    else if (k == "Enter") enter(); else if (k == "Bksp") backspace();
    else if (k == "Shift") shift = !shift;
    else if (k == "Home") { wrap(); cur = rows[curRow()].a; } else if (k == "End") { wrap(); cur = rows[curRow()].b; }
    else if (k == "Save") save(); else if (k == "Open") { naming = false; if (picking) picking = false; else browse(parent(path)); }
    else if (k == "New") { naming = false; newFile(); }
    else if (k == "Name") { picking = false; naming = !naming; nameBuf = path.substr(path.rfind('/') + 1); }
    else if (k == "Undo" && !undo.empty() && !picking && !naming) { text = undo.back().t; cur = undo.back().c; undo.pop_back(); changed(); }
    else if (k == "A-") fontPx = std::max(16, fontPx - 4); else if (k == "A+") fontPx = std::min(56, fontPx + 4);
    else if (k == "Swap") { swapped = !swapped; std::swap(page, kb); layout(); }
    else if (k == "Quit") { if (leave()) run = false; }
}
static void draw() {
    fill({0, 0, W, H}, 0xFF101216); wrap();
    int lh = fontPx * 5 / 4, a = advance(fontPx), vis = std::max(1, (page.h - 48) / lh), r = curRow();
    fill({page.x, page.y, page.w, 40}, 0xFF262B36);
    label(page.x + 8, page.y + 8, naming ? "Name (Enter = OK): " + nameBuf + "_" : picking ? bdir + "  " + msg : path.substr(path.rfind('/') + 1) + (dirty ? " *  " : "  ") + msg, 22, 0xFFFFD479);
    if (picking) {
        int first = std::max(0, sel - vis + 1);
        for (int i = first; i < (int)files.size() && i < first + vis; i++) {
            int y = page.y + 48 + (i - first) * lh;
            if (i == sel) fill({page.x, y, page.w, lh}, 0xFF34507A);
            label(page.x + 8, y, files[i], fontPx, 0xFFE8E8E8);
        }
    } else {
        if (r < top) top = r; if (r >= top + vis) top = r - vis + 1;
        for (int i = top; i < (int)rows.size() && i < top + vis; i++) {
            int y = page.y + 48 + (i - top) * lh, x = page.x + 8;
            if (i == r) fill({x + colOf(r, cur) * a, y, 3, lh}, 0xFF6CB6FF);
            for (size_t p = rows[i].a; p < rows[i].b; p = nextp(text, p), x += a) if ((unsigned char)text[p] > 32) glyph(x, y, decode(text, p), fontPx, 0xFFE8E8E8);
        }
    }
    for (auto& k : keys) {
        fill(k.r, k.lab == "Shift" && shift ? 0xFF34507A : 0xFF2C313C);
        int px = std::min(k.r.h / 2, k.lab.size() > 2 ? 22 : 34);
        label(k.r.x + (k.r.w - (int)k.lab.size() * advance(px)) / 2, k.r.y + (k.r.h - px) / 2, k.lab, px, 0xFFFFFFFF);
    }
}
static void tap(int x, int y) {
    SDL_Point pt{x, y};
    for (auto& k : keys) if (SDL_PointInRect(&pt, &k.r)) { string a = k.act; act(a); return; }
    if (!SDL_PointInRect(&pt, &page) || y < page.y + 48 || naming) return;
    int lh = fontPx * 5 / 4, line = (y - page.y - 48) / lh, vis = std::max(1, (page.h - 48) / lh);
    if (picking) { int i = std::max(0, sel - vis + 1) + line; if (i < (int)files.size()) { sel = i; openSel(); } return; }
    wrap(); int a = advance(fontPx), r = std::min((int)rows.size() - 1, top + line);
    cur = atCol(r, std::max(0, (x - page.x - 8 + a / 2) / a));
}

static void dpad(int b) {
    if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT) cur = prevp(text, cur);
    else if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) cur = nextp(text, cur);
    else vmove(b == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 1);
}

int main(int argc, char** argv) {
    bool native = argc > 1 && string(argv[1]) == "--native";
    dir = getenv("TE_DIR") ? getenv("TE_DIR") : "notes"; mkdir(dir.c_str(), 0755); dir = real(dir);
    FILE* f = fopen("font.ttf", "rb"); if (!f) { puts("font.ttf missing"); return 1; }
    int c; while ((c = fgetc(f)) != EOF) fontData.push_back(c); fclose(f);
    if (fontData.empty() || !stbtt_InitFont(&font, fontData.data(), 0)) { puts("bad font"); return 1; }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) { puts(SDL_GetError()); return 1; }
    int ww = 1024, wh = 1536; SDL_Rect db;
    if (native && !SDL_GetDisplayBounds(0, &db)) { ww = db.w; wh = db.h; }
    SDL_Window* win = SDL_CreateWindow("Text Editor", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, ww, wh, SDL_WINDOW_SHOWN);
    SDL_Renderer* ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : nullptr;
    if (!ren) { puts(SDL_GetError()); return 1; }
    SDL_GetRendererOutputSize(ren, &W, &H); fb.assign((size_t)W * H, 0);
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    if (W >= H * 18 / 10) { page = {0, 0, W / 2, H}; kb = {W / 2, 0, W / 2, H}; } else { page = {0, 0, W, H / 2}; kb = {0, H / 2, W, H / 2}; }
    if (getenv("TE_SWAP")) std::swap(page, kb);
    printf("driver %s, output %dx%d\n", SDL_GetCurrentVideoDriver(), W, H); fflush(stdout);
    if (const char* db2 = getenv("TE_GCDB")) SDL_GameControllerAddMappingsFromFile(db2);
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);
    if (argc > 2) { if (!load(argv[2])) newFile(); } else { browse(dir); picking = false; size_t i = 0; while (i < files.size() && files[i].back() == '/') i++; if (i == files.size() || !load(join(dir, files[i]))) newFile(); }
    layout(); SDL_StartTextInput();
    int held = -1; Uint32 nextRep = 0;   // d-pad auto-repeat
    while (run) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { if (dirty) { if (inNotes()) save(); else writeFile(path + ".unsaved", text, nullptr, 0644); } run = false; }
            else if (e.type == SDL_CONTROLLERBUTTONUP && e.cbutton.button == held) held = -1;
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED) held = -1;
            else if (e.type == SDL_FINGERDOWN) tap((int)(e.tfinger.x * W), (int)(e.tfinger.y * H));
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.which != SDL_TOUCH_MOUSEID) tap(e.button.x, e.button.y);
            else if (e.type == SDL_TEXTINPUT) insert(e.text.text);
            else if (e.type == SDL_KEYDOWN) {
                SDL_Keycode k = e.key.keysym.sym;
                if (e.key.keysym.mod & KMOD_CTRL) { if (k == SDLK_s) save(); if (k == SDLK_z) act("Undo"); }
                else if (k == SDLK_RETURN) enter(); else if (k == SDLK_BACKSPACE) backspace();
                else if (k == SDLK_LEFT) act("<"); else if (k == SDLK_RIGHT) cur = nextp(text, cur);
                else if (k == SDLK_UP) vmove(-1); else if (k == SDLK_DOWN) vmove(1);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) switch (e.cbutton.button) {
                case SDL_CONTROLLER_BUTTON_DPAD_LEFT: case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                case SDL_CONTROLLER_BUTTON_DPAD_UP: case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                    held = e.cbutton.button; nextRep = SDL_GetTicks() + 350; dpad(held); break;
                case SDL_CONTROLLER_BUTTON_A: enter(); break;
                case SDL_CONTROLLER_BUTTON_B: if (naming) naming = false; else backspace(); break;
                case SDL_CONTROLLER_BUTTON_X: insert(" "); break;
                case SDL_CONTROLLER_BUTTON_Y: act("Shift"); break;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: vmove(-8); break;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: vmove(8); break;
                case SDL_CONTROLLER_BUTTON_START: save(); break;
                case SDL_CONTROLLER_BUTTON_BACK: act("Swap"); break;
            }
            layout();
        }
        if (held >= 0 && SDL_TICKS_PASSED(SDL_GetTicks(), nextRep)) { dpad(held); nextRep = SDL_GetTicks() + 60; }
        if (dirty && inNotes() && SDL_GetTicks() - lastEdit > 3000) save();
        draw();
        SDL_UpdateTexture(tex, nullptr, fb.data(), W * 4); SDL_RenderCopy(ren, tex, nullptr, nullptr); SDL_RenderPresent(ren);
        SDL_Delay(33);
    }
    SDL_Quit(); return 0;
}
