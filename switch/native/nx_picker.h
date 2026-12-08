/* mkxp-z NX native: the game selection screen, shown at every launch.
 *
 * Lists the entries of sdmc:/mkxp/games (folders with Game.ini, .mkxpz,
 * .zip) as cards; the selected one shows its title screen (an image of
 * Graphics/Titles/, read through PhysFS from the archive or folder), its
 * name from Game.ini, and whether a save exists. D-pad or left stick to
 * move (held: repeats), A to play, + to quit. The last game played is
 * selected first (sdmc:/mkxp/system/nx2/last.txt).
 *
 * Included once by src/main.cpp (Switch only). Drawn with SDL's renderer in
 * its own window, closed before mkxp-z opens its own; PhysFS mounts made for
 * the previews are removed before the game is mounted. */
#pragma once

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <physfs.h>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "font.h"

namespace nxpicker {

struct Game {
    std::string file;   // entry in sdmc:/mkxp/games
    std::string title;  // Game.ini Title, or the file name
    std::string kind;   // "Archive .mkxpz", "Dossier"...
    bool save = false;
    bool loaded = false;
    SDL_Texture *preview = nullptr;
    int pw = 0, ph = 0;
};

static bool validUtf8(const std::string &s)
{
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 4;
        if (n == 4 || i + n >= s.size() + (n == 0))
            return false;
        for (size_t k = 1; k <= n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80)
                return false;
        i += n + 1;
    }
    return true;
}

/* Game.ini written by RPG Maker XP on Windows: Windows-1252 ("Pok\xe9mon").
 * Each byte as its Unicode character, in UTF-8 (0x80-0x9F through the
 * Windows-1252 table; undefined ones become '?'). */
static std::string cp1252ToUtf8(const std::string &s)
{
    static const unsigned short hi[32] = {
        0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
        0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
    std::string out;
    for (unsigned char c : s) {
        unsigned cp = c < 0x80 ? c : c < 0xA0 ? hi[c - 0x80] : c;
        if (!cp)
            cp = '?';
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

static std::string lower(std::string s)
{
    for (char &c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

/* The entry of dir named name, ignoring case ("" if none) */
static std::string findCI(const std::string &dir, const std::string &name)
{
    std::string found;
    char **list = PHYSFS_enumerateFiles(dir.c_str());
    if (!list)
        return found;
    std::string want = lower(name);
    for (char **i = list; *i; i++)
        if (lower(*i) == want) {
            found = *i;
            break;
        }
    PHYSFS_freeList(list);
    return found;
}

static bool readAll(const std::string &path, std::vector<char> &out)
{
    PHYSFS_File *f = PHYSFS_openRead(path.c_str());
    if (!f)
        return false;
    PHYSFS_sint64 len = PHYSFS_fileLength(f);
    bool ok = len > 0 && len < 32 * 1024 * 1024;
    if (ok) {
        out.resize((size_t)len);
        ok = PHYSFS_readBytes(f, out.data(), (PHYSFS_uint64)len) == len;
    }
    PHYSFS_close(f);
    return ok;
}

static std::string baseName(const std::string &file)
{
    std::string s = file;
    size_t dot = s.rfind('.');
    if (dot != std::string::npos && (lower(s.substr(dot)) == ".mkxpz" || lower(s.substr(dot)) == ".zip"))
        s.erase(dot);
    return s;
}

/* Reads Game.ini's title and a title-screen image of the game. */
static void loadInfo(SDL_Renderer *r, const char *argv0, Game &g)
{
    g.loaded = true;
    std::string path = "sdmc:/mkxp/games/" + g.file;
    if (!PHYSFS_isInit() && !PHYSFS_init(argv0))
        return;
    const std::string mp = "/nxpicker";
    if (!PHYSFS_mount(path.c_str(), mp.c_str(), 0)) {
        fprintf(stderr, "[picker] %s: not readable (%s)\n", g.file.c_str(),
                PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
        return;
    }

    std::vector<char> data;
    std::string ini = findCI(mp, "Game.ini");
    if (!ini.empty() && readAll(mp + "/" + ini, data)) {
        std::string text(data.begin(), data.end());
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            pos = end == std::string::npos ? text.size() : end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (lower(line.substr(0, 6)) == "title=") {
                std::string t = line.substr(6);
                if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB)
                    t.erase(0, 3);
                if (!t.empty())
                    g.title = validUtf8(t) ? t : cp1252ToUtf8(t);
                break;
            }
        }
    }

    /* A title-screen image: Graphics/Titles/title*, else the first image */
    std::string gfx = findCI(mp, "Graphics");
    std::string titles = gfx.empty() ? "" : findCI(mp + "/" + gfx, "Titles");
    if (!titles.empty()) {
        std::string dir = mp + "/" + gfx + "/" + titles;
        std::string pick, first;
        char **list = PHYSFS_enumerateFiles(dir.c_str());
        if (list) {
            for (char **i = list; *i; i++) {
                std::string n = lower(*i);
                bool img = n.size() > 4 && (n.compare(n.size() - 4, 4, ".png") == 0 ||
                                            n.compare(n.size() - 4, 4, ".jpg") == 0);
                if (!img)
                    continue;
                if (first.empty() || *i < first)
                    first = *i;
                if (n.compare(0, 5, "title") == 0 && (pick.empty() || *i < pick))
                    pick = *i;
            }
            PHYSFS_freeList(list);
        }
        if (pick.empty())
            pick = first;
        if (!pick.empty() && readAll(dir + "/" + pick, data)) {
            SDL_RWops *rw = SDL_RWFromConstMem(data.data(), (int)data.size());
            SDL_Surface *s = rw ? IMG_Load_RW(rw, 1) : nullptr;
            if (s) {
                g.preview = SDL_CreateTextureFromSurface(r, s);
                g.pw = s->w;
                g.ph = s->h;
                SDL_FreeSurface(s);
            }
        }
    }
    PHYSFS_unmount(path.c_str());
}

static void fillRound(SDL_Renderer *r, SDL_Rect a, int rad)
{
    if (rad * 2 > a.h)
        rad = a.h / 2;
    for (int y = 0; y < a.h; y++) {
        int inset = 0;
        int dy = y < rad ? rad - y : (y >= a.h - rad ? y - (a.h - rad) + 1 : 0);
        if (dy > 0) {
            double d = (double)rad - std::sqrt((double)rad * rad - (double)(dy - 0.5) * (dy - 0.5));
            inset = (int)(d + 0.5);
        }
        SDL_RenderDrawLine(r, a.x + inset, a.y + y, a.x + a.w - 1 - inset, a.y + y);
    }
}

struct Text {
    SDL_Renderer *r;
    std::map<std::string, std::pair<SDL_Texture *, SDL_Point>> cache;

    SDL_Point size(TTF_Font *f, const std::string &s)
    {
        SDL_Point p = {0, 0};
        if (f && !s.empty())
            TTF_SizeUTF8(f, s.c_str(), &p.x, &p.y);
        return p;
    }

    /* align: 0 left, 1 center, 2 right */
    void draw(TTF_Font *f, const std::string &s, int x, int y, SDL_Color c, int align = 0, Uint8 alpha = 255,
              int maxw = 0)
    {
        if (!f || s.empty())
            return;
        char key[64];
        snprintf(key, sizeof(key), "%p/%02x%02x%02x/", (void *)f, c.r, c.g, c.b);
        std::string k = key + s;
        auto it = cache.find(k);
        if (it == cache.end()) {
            SDL_Surface *surf = TTF_RenderUTF8_Blended(f, s.c_str(), c);
            if (!surf)
                return;
            SDL_Texture *t = SDL_CreateTextureFromSurface(r, surf);
            it = cache.emplace(k, std::make_pair(t, SDL_Point{surf->w, surf->h})).first;
            SDL_FreeSurface(surf);
        }
        SDL_Texture *t = it->second.first;
        if (!t)
            return;
        int w = it->second.second.x, h = it->second.second.y;
        SDL_Rect src = {0, 0, w, h};
        if (maxw > 0 && w > maxw)
            src.w = w = maxw;
        SDL_Rect d = {align == 1 ? x - w / 2 : align == 2 ? x - w : x, y, w, h};
        SDL_SetTextureAlphaMod(t, alpha);
        SDL_RenderCopy(r, t, &src, &d);
    }

    void clear()
    {
        for (auto &e : cache)
            if (e.second.first)
                SDL_DestroyTexture(e.second.first);
        cache.clear();
    }

    ~Text() { clear(); }
};

/* A round button glyph with a letter, then its label; returns the end x */
static int hint(SDL_Renderer *r, Text &tx, TTF_Font *f, int x, int y, int d, const char *key, const char *label,
                SDL_Color bg)
{
    SDL_SetRenderDrawColor(r, bg.r, bg.g, bg.b, 255);
    fillRound(r, {x, y, d, d}, d / 2);
    SDL_Point ks = tx.size(f, key);
    tx.draw(f, key, x + d / 2, y + (d - ks.y) / 2, {255, 255, 255, 255}, 1);
    tx.draw(f, label, x + d + d / 3, y + (d - tx.size(f, label).y) / 2, {200, 204, 222, 255});
    return x + d + d / 3 + tx.size(f, label).x;
}

} // namespace nxpicker

/* Returns the index of the game to play, -1 to quit. */
static int nxPickGame(const char *argv0, char **names, size_t count)
{
    using namespace nxpicker;
    if (count == 0)
        return -1;

    std::vector<Game> games(count);
    int sel = 0;
    char last[512] = {0};
    if (FILE *f = fopen("sdmc:/mkxp/system/nx2/last.txt", "rb")) {
        if (fgets(last, sizeof(last), f))
            last[strcspn(last, "\r\n")] = 0;
        fclose(f);
    }
    for (size_t i = 0; i < count; i++) {
        Game &g = games[i];
        g.file = names[i];
        g.title = baseName(g.file);
        std::string ext = lower(g.file.substr(g.file.find_last_of('.') == std::string::npos ? g.file.size()
                                                                                             : g.file.find_last_of('.')));
        g.kind = ext == ".mkxpz" ? "Archive .mkxpz" : ext == ".zip" ? "Archive .zip" : "Dossier";
        if (g.kind != "Dossier") {
            std::string saves = "sdmc:/mkxp/saves/" + baseName(g.file);
            if (DIR *d = opendir(saves.c_str())) {
                struct dirent *e;
                while ((e = readdir(d)))
                    if (e->d_name[0] != '.') {
                        g.save = true;
                        break;
                    }
                closedir(d);
            }
        }
        if (!strcmp(names[i], last))
            sel = (int)i;
    }

    SDL_Window *w = SDL_CreateWindow("mkxp-z", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 1920, 1080,
                                     SDL_WINDOW_FULLSCREEN);
    SDL_Renderer *r = w ? SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (!r) {
        fprintf(stderr, "[picker] no window/renderer (%s): last game\n", SDL_GetError());
        if (w)
            SDL_DestroyWindow(w);
        return sel;
    }
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    int W = 1920, H = 1080;
    SDL_GetRendererOutputSize(r, &W, &H);
    const float S = H / 1080.f; // layout is in 1080p units
    auto px = [S](float v) { return (int)lroundf(v * S); };

    TTF_Init();
    TTF_Font *fBig = SharedFontState::openBundled(px(64));
    TTF_Font *fItem = SharedFontState::openBundled(px(38));
    TTF_Font *fSmall = SharedFontState::openBundled(px(28));
    TTF_Font *fHuge = SharedFontState::openBundled(px(220));
    if (fBig)
        TTF_SetFontStyle(fBig, TTF_STYLE_BOLD);
    if (fItem)
        TTF_SetFontStyle(fItem, TTF_STYLE_BOLD);
    Text tx{r, {}};

    /* Background: a vertical gradient, drawn once */
    SDL_Texture *bg = nullptr;
    if (SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 4, H, 32, SDL_PIXELFORMAT_RGBA32)) {
        for (int y = 0; y < H; y++) {
            float t = (float)y / (H - 1);
            Uint8 cr = (Uint8)(14 + t * 26), cg = (Uint8)(16 + t * 8), cb = (Uint8)(34 + t * 40);
            Uint32 c = SDL_MapRGBA(s->format, cr, cg, cb, 255);
            Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
            for (int x = 0; x < 4; x++)
                row[x] = c;
        }
        bg = SDL_CreateTextureFromSurface(r, s);
        SDL_FreeSurface(s);
    }

    std::vector<SDL_Joystick *> pads;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_Joystick *j = SDL_JoystickOpen(i))
            pads.push_back(j);

    /* SDL's Switch joystick buttons, as the libretro frontend uses them */
    enum { NX_A = 0, NX_PLUS = 10, NX_DUP = 13, NX_DDOWN = 15 };
    const SDL_Color accent = {98, 128, 255, 255};
    const int cardX = px(90), cardW = px(640), cardH = px(96), cardGap = px(18), listTop = px(230);
    const int listBottom = H - px(150);
    const int visible = std::max(1, (listBottom - listTop) / (cardH + cardGap));
    const int prevX = px(810), prevW = W - prevX - px(90);
    const int prevY = px(150);
    int prevH = prevW * 3 / 4;
    if (prevY + prevH > H - px(200))
        prevH = H - px(200) - prevY;

    float hlY = (float)sel, scroll = 0.f;
    int heldDir = 0;
    Uint32 heldSince = 0, lastRepeat = 0;
    Uint32 start = SDL_GetTicks(), launchAt = 0;
    int result = -2;
    bool needLoad = true;

    while (true) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT)
                result = -1;
            else if (e.type == SDL_JOYBUTTONDOWN && !launchAt) {
                if (e.jbutton.button == NX_A) {
                    result = sel;
                    launchAt = SDL_GetTicks();
                } else if (e.jbutton.button == NX_PLUS) {
                    result = -1;
                    launchAt = SDL_GetTicks();
                }
            }
        }
        if (result == -1 && !launchAt)
            break;

        /* Up/down from the D-pad or the left stick, repeating while held */
        int dir = 0;
        for (SDL_Joystick *j : pads) {
            if (SDL_JoystickGetButton(j, NX_DUP))
                dir = -1;
            else if (SDL_JoystickGetButton(j, NX_DDOWN))
                dir = 1;
            else if (SDL_JoystickNumAxes(j) > 1) {
                Sint16 a = SDL_JoystickGetAxis(j, 1);
                if (a < -20000)
                    dir = -1;
                else if (a > 20000)
                    dir = 1;
            }
            if (dir)
                break;
        }
        Uint32 now = SDL_GetTicks();
        if (!launchAt && dir) {
            bool move = false;
            if (dir != heldDir) {
                move = true;
                heldSince = lastRepeat = now;
            } else if (now - heldSince > 380 && now - lastRepeat > 90) {
                move = true;
                lastRepeat = now;
            }
            if (move && count > 1) {
                sel = (sel + dir + (int)count) % (int)count;
                needLoad = !games[sel].loaded;
            }
        }
        heldDir = dir;

        /* Smooth highlight and scrolling */
        hlY += (sel - hlY) * 0.25f;
        float wantScroll = std::min(std::max(0.f, sel - (visible - 1) / 2.f), std::max(0.f, (float)count - visible));
        scroll += (wantScroll - scroll) * 0.25f;

        SDL_SetRenderDrawColor(r, 14, 16, 34, 255);
        SDL_RenderClear(r);
        if (bg)
            SDL_RenderCopy(r, bg, nullptr, nullptr);
        /* Soft accent glow behind the preview */
        SDL_SetRenderDrawColor(r, accent.r, accent.g, accent.b, 18);
        fillRound(r, {prevX - px(30), prevY - px(30), prevW + px(60), prevH + px(60)}, px(40));

        tx.draw(fBig, "mkxp-z NX2", cardX, px(70), {255, 255, 255, 255});
        tx.draw(fSmall, count > 1 ? "Choisis un jeu" : "Ton jeu", cardX, px(150), {150, 158, 196, 255});

        /* Cards */
        SDL_Rect clip = {0, listTop - px(10), prevX - px(20), listBottom - listTop + px(20)};
        SDL_RenderSetClipRect(r, &clip);
        float hy = listTop + (hlY - scroll) * (cardH + cardGap);
        SDL_SetRenderDrawColor(r, accent.r, accent.g, accent.b, 255);
        fillRound(r, {cardX - px(8), (int)hy - px(6), cardW + px(16), cardH + px(12)}, px(22));
        for (int i = 0; i < (int)count; i++) {
            float y = listTop + (i - scroll) * (cardH + cardGap);
            if (y < listTop - cardH - cardGap || y > listBottom)
                continue;
            if (i != sel) {
                SDL_SetRenderDrawColor(r, 255, 255, 255, 16);
                fillRound(r, {cardX, (int)y, cardW, cardH}, px(18));
            }
            const Game &g = games[i];
            SDL_Color c = i == sel ? SDL_Color{255, 255, 255, 255} : SDL_Color{210, 214, 232, 255};
            tx.draw(fItem, g.title, cardX + px(30), (int)y + px(12), c, 0, 255, cardW - px(60));
            tx.draw(fSmall, g.kind + (g.save ? "  •  sauvegarde" : ""), cardX + px(30), (int)y + px(56),
                    i == sel ? SDL_Color{225, 232, 255, 255} : SDL_Color{140, 146, 180, 255});
        }
        SDL_RenderSetClipRect(r, nullptr);

        /* Preview of the selected game */
        Game &g = games[sel];
        SDL_Rect box = {prevX, prevY, prevW, prevH};
        SDL_SetRenderDrawColor(r, 8, 9, 20, 255);
        fillRound(r, box, px(14));
        if (g.preview) {
            float k = std::min((float)prevW / g.pw, (float)prevH / g.ph);
            SDL_Rect d = {prevX + (prevW - (int)(g.pw * k)) / 2, prevY + (prevH - (int)(g.ph * k)) / 2,
                          (int)(g.pw * k), (int)(g.ph * k)};
            SDL_SetTextureScaleMode(g.preview, SDL_ScaleModeLinear);
            SDL_RenderCopy(r, g.preview, nullptr, &d);
        } else {
            std::string initial = g.title.empty() ? "?" : g.title.substr(0, 1);
            SDL_Point is = tx.size(fHuge, initial);
            tx.draw(fHuge, initial, prevX + prevW / 2, prevY + (prevH - is.y) / 2, {60, 68, 110, 255}, 1);
            if (!g.loaded)
                tx.draw(fSmall, "Chargement...", prevX + prevW / 2, prevY + prevH - px(70), {150, 158, 196, 255}, 1);
        }
        tx.draw(fItem, g.title, prevX, prevY + prevH + px(28), {255, 255, 255, 255}, 0, 255, prevW);
        tx.draw(fSmall, g.save ? "Sauvegarde trouvée : tu reprendras ta partie" : g.kind, prevX,
                prevY + prevH + px(80), {150, 158, 196, 255});

        /* Button hints */
        int hx = cardX, hy2 = H - px(100), d = px(52);
        hx = hint(r, tx, fSmall, hx, hy2, d, "A", "Jouer", {58, 170, 110, 255}) + px(50);
        hint(r, tx, fSmall, hx, hy2, d, "+", "Quitter", {90, 96, 130, 255});

        /* Fade in at start, fade out on launch */
        int fade = 0;
        Uint32 t = SDL_GetTicks();
        if (t - start < 300)
            fade = 255 - (int)((t - start) * 255 / 300);
        if (launchAt)
            fade = std::min(255, (int)((t - launchAt) * 255 / 250));
        if (fade > 0) {
            SDL_SetRenderDrawColor(r, 0, 0, 0, (Uint8)fade);
            SDL_RenderFillRect(r, nullptr);
        }
        SDL_RenderPresent(r);

        if (launchAt && t - launchAt >= 260)
            break;
        /* Load the selected game's info after a frame showed the selection */
        if (needLoad && !games[sel].loaded) {
            loadInfo(r, argv0, games[sel]);
            needLoad = false;
        }
    }

    for (Game &gm : games)
        if (gm.preview)
            SDL_DestroyTexture(gm.preview);
    if (bg)
        SDL_DestroyTexture(bg);
    tx.clear();
    for (SDL_Joystick *j : pads)
        SDL_JoystickClose(j);
    for (TTF_Font *f : {fBig, fItem, fSmall, fHuge})
        if (f)
            TTF_CloseFont(f);
    TTF_Quit();
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(w);

    if (result >= 0)
        if (FILE *f = fopen("sdmc:/mkxp/system/nx2/last.txt", "wb")) {
            fprintf(f, "%s\n", names[result]);
            fclose(f);
        }
    return result;
}
