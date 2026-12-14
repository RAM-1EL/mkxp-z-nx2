/* mkxp-z NX native: the game selection screen, shown at every launch.
 *
 * Lists the entries of sdmc:/mkxp/games (folders with Game.ini, .mkxpz,
 * .zip) as a carousel of covers over a blurred copy of the selected one.
 * Left/right (D-pad, left stick; up/down too) move, L/R jump five games, A
 * plays, Y shows the game's next possible cover, + quits. The last game
 * played is selected first (sdmc:/mkxp/system/nx2/last.txt).
 *
 * Covers, first found:
 *   1. the image chosen with Y (sdmc:/mkxp/system/nx2/covers/<game>.pick);
 *   2. a capture of the game's own screen (covers/<game>.png), taken by
 *      switch/nx_keys.rb at the first A press on the title screen, or from
 *      the in-game key menu ("Use this screen as the game's cover");
 *   3. the best image of the game's Graphics/Titles (see score()): many games
 *      keep Pokémon Essentials' sample images there (credits, near-black
 *      splashes, a sample title.png), recognised by their pixels, and compose
 *      their real title screen from several layers.
 * Archives are read by a worker thread (the screen never waits for one), and
 * the result is kept in sdmc:/mkxp/system/nx2/thumbs/<game>.png/.txt, keyed
 * by the game file's size and date: instant from the second launch.
 *
 * Included once by src/main.cpp (Switch only). Drawn with SDL's renderer in
 * its own window, closed before mkxp-z opens its own; the worker is stopped
 * and its PhysFS mounts removed before the game is mounted. Writes only to
 * the SD card (sdmc:/mkxp/system/nx2). */
#pragma once

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <physfs.h>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "font.h"

namespace nxpicker {

static const char *const THUMBS = "sdmc:/mkxp/system/nx2/thumbs";
static const char *const COVERS = "sdmc:/mkxp/system/nx2/covers";
enum { TW = 512, TH = 384, BLW = 32, BLH = 24, RADIUS = 20 };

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

    /* Scaled into d */
    void drawRect(TTF_Font *f, const std::string &s, SDL_Rect d, SDL_Color c, Uint8 alpha)
    {
        if (!f || s.empty())
            return;
        draw(f, s, -100000, -100000, c, 0, 0); // cached, off screen
        char key[64];
        snprintf(key, sizeof(key), "%p/%02x%02x%02x/", (void *)f, c.r, c.g, c.b);
        auto it = cache.find(key + s);
        if (it == cache.end() || !it->second.first)
            return;
        SDL_SetTextureScaleMode(it->second.first, SDL_ScaleModeLinear);
        SDL_SetTextureAlphaMod(it->second.first, alpha);
        SDL_RenderCopy(r, it->second.first, nullptr, &d);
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

static bool fileExists(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

static std::string readText(const std::string &p)
{
    std::string s;
    if (FILE *f = fopen(p.c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            s.append(buf, n);
        fclose(f);
    }
    return s;
}

static bool writeText(const std::string &p, const std::string &s)
{
    FILE *f = fopen(p.c_str(), "wb");
    if (!f)
        return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    return fclose(f) == 0 && ok;
}

static std::string firstLine(const std::string &s)
{
    std::string l = s.substr(0, s.find('\n'));
    while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
        l.pop_back();
    return l;
}

/* ------------------------------------------------------------ images -- */

static SDL_Surface *toRGBA(SDL_Surface *s)
{
    if (!s)
        return nullptr;
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(s);
    return c;
}

static inline Uint8 *pixel(SDL_Surface *s, int x, int y)
{
    return (Uint8 *)s->pixels + y * s->pitch + x * 4;
}

/* FNV-1a of the RGB of a 16x12 grid of pixels: the same picture gives the
 * same value whatever its PNG encoding (switch/tools: Essentials' samples) */
static Uint32 signature(SDL_Surface *s)
{
    Uint32 h = 2166136261u;
    for (int sy = 0; sy < 12; sy++)
        for (int sx = 0; sx < 16; sx++) {
            Uint8 *p = pixel(s, (2 * sx + 1) * s->w / 32, (2 * sy + 1) * s->h / 24);
            for (int k = 0; k < 3; k++)
                h = (h ^ p[k]) * 16777619u;
        }
    return h;
}

/* Pokémon Essentials' sample credits, splash and title images */
static bool stockImage(Uint32 sig)
{
    static const Uint32 stock[] = {0xc157809d, 0x43b8bead, 0xae44c30d, 0x20e0d2c5,
                                   0x86598983, 0xda9941c8, 0x40515af0, 0xcbc36665};
    for (Uint32 v : stock)
        if (v == sig)
            return true;
    return false;
}

/* dw x dh copy of the centre of src at dw:dh (crop), each pixel the average
 * of the source pixels it covers, alpha laid over black: opaque */
static SDL_Surface *coverScale(SDL_Surface *src, int dw, int dh)
{
    SDL_Surface *d = SDL_CreateRGBSurfaceWithFormat(0, dw, dh, 32, SDL_PIXELFORMAT_RGBA32);
    if (!d)
        return nullptr;
    double sa = (double)src->w / src->h, da = (double)dw / dh;
    double cw = src->w, ch = src->h;
    if (sa > da)
        cw = ch * da;
    else
        ch = cw / da;
    double cx = (src->w - cw) / 2, cy = (src->h - ch) / 2;
    for (int y = 0; y < dh; y++) {
        int y0 = (int)(cy + y * ch / dh), y1 = std::max(y0 + 1, (int)(cy + (y + 1) * ch / dh));
        y1 = std::min(y1, src->h);
        for (int x = 0; x < dw; x++) {
            int x0 = (int)(cx + x * cw / dw), x1 = std::max(x0 + 1, (int)(cx + (x + 1) * cw / dw));
            x1 = std::min(x1, src->w);
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    Uint8 *p = pixel(src, xx, yy);
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    n++;
                }
            Uint8 *o = pixel(d, x, y);
            n = n ? n * 255 : 1;
            o[0] = (Uint8)(r / n);
            o[1] = (Uint8)(g / n);
            o[2] = (Uint8)(b / n);
            o[3] = 255;
        }
    }
    return d;
}

/* Rounded corners, anti-aliased, in the alpha channel */
static void roundCorners(SDL_Surface *s, int rad)
{
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            float dx = x < rad ? rad - x - 0.5f : x >= s->w - rad ? x - (s->w - rad) + 0.5f : 0;
            float dy = y < rad ? rad - y - 0.5f : y >= s->h - rad ? y - (s->h - rad) + 0.5f : 0;
            if (dx <= 0 || dy <= 0)
                continue;
            float cov = rad + 0.5f - std::sqrt(dx * dx + dy * dy);
            cov = std::min(1.f, std::max(0.f, cov));
            Uint8 *p = pixel(s, x, y);
            p[3] = (Uint8)(p[3] * cov);
        }
}

/* Mean brightness and contrast (0-255) of an opaque thumbnail */
static void stats(SDL_Surface *s, float &mean, float &dev)
{
    double sum = 0, sq = 0;
    int n = 0;
    for (int y = 0; y < s->h; y += 4)
        for (int x = 0; x < s->w; x += 4) {
            Uint8 *p = pixel(s, x, y);
            double l = 0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2];
            sum += l;
            sq += l * l;
            n++;
        }
    mean = (float)(sum / n);
    dev = (float)std::sqrt(std::max(0.0, sq / n - (sum / n) * (sum / n)));
}

/* Share of (nearly) transparent pixels */
static float transparency(SDL_Surface *s)
{
    int t = 0, n = 0;
    for (int y = 0; y < s->h; y += 4)
        for (int x = 0; x < s->w; x += 4, n++)
            if (pixel(s, x, y)[3] < 128)
                t++;
    return n ? (float)t / n : 0.f;
}

/* --------------------------------------------------------- the worker -- */

struct Cand {
    std::string path; // in the game, from its root
    int depth = 0;
    float score = 0;
};

/* Words of the game's name (ReforgedBronze: "reforged", "bronze") */
static std::vector<std::string> nameWords(const std::string &base, const std::string &title)
{
    std::vector<std::string> out;
    auto add = [&out](std::string w) {
        w = lower(w);
        if (w.size() >= 4 && w != "pokemon" && w != "pokémon" && w != "version" &&
            std::find(out.begin(), out.end(), w) == out.end())
            out.push_back(w);
    };
    std::string cur;
    for (size_t i = 0; i < base.size(); i++) {
        char c = base[i];
        bool letter = isalpha((unsigned char)c);
        if (!letter || (isupper((unsigned char)c) && !cur.empty() && islower((unsigned char)cur.back()))) {
            add(cur);
            cur.clear();
        }
        if (letter)
            cur += c;
    }
    add(cur);
    cur.clear();
    for (char c : title) {
        if (isalpha((unsigned char)c))
            cur += c;
        else {
            add(cur);
            cur.clear();
        }
    }
    add(cur);
    return out;
}

static bool has(const std::string &s, const char *w)
{
    return s.find(w) != std::string::npos;
}

/* What a file's name and place say about it being the title screen */
static float nameScore(const Cand &c, const std::vector<std::string> &words)
{
    std::string n = lower(c.path);
    std::string file = n.substr(n.rfind('/') + 1);
    float s = -15.f * c.depth;
    if (has(file, "title"))
        s += 40;
    if (has(file, "gametitle") || has(file, "titlescreen") || has(file, "title screen") || has(file, "title_screen"))
        s += 20;
    for (const std::string &w : words)
        if (has(file, w.c_str()))
            s += 30;
    if (has(file, "background") || has(file, "_bg") || has(file, "backdrop") || has(file, "panorama"))
        s += 5;
    if (has(file, "intro"))
        s -= 10;
    if (has(file, "logo"))
        s -= 20;
    if (has(file, "backup") || has(file, "original") || has(file, "spare") || has(file, "_old") || has(file, "alt"))
        s -= 15;
    if (has(file, "credit") || has(file, "start") || has(file, "press") || has(file, "enter"))
        s -= 80;
    for (const char *w : {"effect", "particle", "shine", "bars", "cloud", "plane", "ring", "silhouette", "overlay",
                          "sparkle", "glow", "light", "frame", "cursor", "arrow", "button"})
        if (has(file, w))
            s -= 40;
    return s;
}

static void listImages(const std::string &dir, const std::string &rel, int depth, int maxDepth, bool titleOnly,
                       std::vector<Cand> &out)
{
    char **list = PHYSFS_enumerateFiles(dir.c_str());
    if (!list)
        return;
    for (char **i = list; *i && out.size() < 400; i++) {
        std::string full = dir + "/" + *i, r = rel + "/" + *i;
        PHYSFS_Stat st;
        if (!PHYSFS_stat(full.c_str(), &st))
            continue;
        if (st.filetype == PHYSFS_FILETYPE_DIRECTORY) {
            if (depth < maxDepth)
                listImages(full, r, depth + 1, maxDepth, titleOnly, out);
            continue;
        }
        std::string n = lower(*i);
        bool img = n.size() > 4 && (n.compare(n.size() - 4, 4, ".png") == 0 || n.compare(n.size() - 4, 4, ".jpg") == 0);
        if (img && (!titleOnly || has(n, "title")))
            out.push_back({r, depth, 0});
    }
    PHYSFS_freeList(list);
}

static SDL_Surface *loadFromGame(const std::string &mp, const std::string &path)
{
    std::vector<char> data;
    if (!readAll(mp + path, data))
        return nullptr;
    SDL_RWops *rw = SDL_RWFromConstMem(data.data(), (int)data.size());
    return rw ? toRGBA(IMG_Load_RW(rw, 1)) : nullptr;
}

/* Score of an image as a cover; thumb gets its TW x TH copy */
static float imageScore(SDL_Surface *s, SDL_Surface *&thumb)
{
    thumb = nullptr;
    if (s->w < 256 || s->h < 180)
        return -100;
    float ar = (float)s->w / s->h, sc = 0;
    if (ar < 1.15f || ar > 2.0f)
        sc -= 60;
    if (stockImage(signature(s)))
        return -200;
    if (transparency(s) > 0.3f)
        sc -= 60;
    thumb = coverScale(s, TW, TH);
    if (!thumb)
        return -100;
    float mean, dev;
    stats(thumb, mean, dev);
    if (mean < 25)
        sc -= 70;
    else if (mean < 45)
        sc -= 20;
    if (dev < 10)
        sc -= 50;
    return sc + std::min(dev, 70.f) / 2;
}

struct Result {
    int idx = -1;
    std::string title;
    SDL_Surface *thumb = nullptr; // TW x TH, rounded corners
    SDL_Surface *blur = nullptr;  // BLW x BLH
    std::vector<std::string> cands;
    std::string cur;
};

struct Shared {
    const char *argv0 = nullptr;
    std::vector<std::string> files, bases;
    SDL_mutex *mtx = nullptr;
    std::vector<Result> done;
    std::vector<int> again; // games to load again (Y)
    std::atomic<int> sel{0};
    std::atomic<bool> quit{false};
};

struct Cache {
    std::string key, title, autoPick, thumb;
    std::vector<std::string> cands;
};

static Cache readCache(const std::string &base)
{
    Cache c;
    std::string s = readText(std::string(THUMBS) + "/" + base + ".txt");
    size_t pos = 0;
    while (pos < s.size()) {
        size_t end = s.find('\n', pos);
        std::string l = s.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? s.size() : end + 1;
        size_t eq = l.find('=');
        if (eq == std::string::npos)
            continue;
        std::string k = l.substr(0, eq), v = l.substr(eq + 1);
        if (k == "key")
            c.key = v;
        else if (k == "title")
            c.title = v;
        else if (k == "auto")
            c.autoPick = v;
        else if (k == "thumb")
            c.thumb = v;
        else if (k == "cand")
            c.cands.push_back(v);
    }
    return c;
}

static void writeCache(const std::string &base, const Cache &c)
{
    std::string s = "key=" + c.key + "\ntitle=" + c.title + "\nauto=" + c.autoPick + "\nthumb=" + c.thumb + "\n";
    for (const std::string &v : c.cands)
        s += "cand=" + v + "\n";
    writeText(std::string(THUMBS) + "/" + base + ".txt", s);
}

static std::string statKey(const std::string &path)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return "";
    char k[64];
    snprintf(k, sizeof(k), "v1:%lld:%lld", (long long)st.st_size, (long long)st.st_mtime);
    return k;
}

static std::string iniTitle(const std::string &mp)
{
    std::vector<char> data;
    std::string ini = findCI(mp, "Game.ini");
    if (ini.empty() || !readAll(mp + "/" + ini, data))
        return "";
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
            return validUtf8(t) ? t : cp1252ToUtf8(t);
        }
    }
    return "";
}

/* Reads a game's title and cover (see the top of this file) */
static Result loadGame(Shared &sh, int idx)
{
    Result r;
    r.idx = idx;
    const std::string &base = sh.bases[idx];
    std::string path = "sdmc:/mkxp/games/" + sh.files[idx];
    std::string key = statKey(path);
    Cache c = readCache(base);
    bool valid = !key.empty() && c.key == key;
    std::string capPath = std::string(COVERS) + "/" + base + ".png";
    bool capture = fileExists(capPath);
    std::string pick = firstLine(readText(std::string(COVERS) + "/" + base + ".pick"));
    std::string target = !pick.empty() ? pick : capture ? "@capture" : "@auto";

    SDL_Surface *thumb = nullptr;
    if (target == "@capture") {
        if (SDL_Surface *s = toRGBA(IMG_Load(capPath.c_str()))) {
            for (int y = 0; y < s->h; y++) // a screen capture: opaque
                for (int x = 0; x < s->w; x++)
                    pixel(s, x, y)[3] = 255;
            thumb = coverScale(s, TW, TH);
            SDL_FreeSurface(s);
        }
        if (!thumb)
            target = "@auto";
    }
    std::string want = target == "@capture" ? "" : target == "@auto" ? (valid ? c.autoPick : "") : target;
    if (!thumb && valid && !want.empty() && want == c.thumb)
        thumb = toRGBA(IMG_Load((std::string(THUMBS) + "/" + base + ".png").c_str()));

    bool needMount = !valid || (!thumb && !want.empty());
    if (needMount && !sh.quit) {
        const std::string mp = "/nxpicker";
        if (PHYSFS_mount(path.c_str(), mp.c_str(), 0)) {
            SDL_Surface *best = nullptr;
            if (!valid) {
                c = Cache();
                c.key = key;
                c.title = iniTitle(mp);
                std::vector<Cand> cands;
                std::string gfx = findCI(mp, "Graphics");
                if (!gfx.empty()) {
                    std::string titles = findCI(mp + "/" + gfx, "Titles");
                    if (!titles.empty())
                        listImages(mp + "/" + gfx + "/" + titles, "/" + gfx + "/" + titles, 0, 2, false, cands);
                    std::string pics = findCI(mp + "/" + gfx, "Pictures");
                    if (!pics.empty())
                        listImages(mp + "/" + gfx + "/" + pics, "/" + gfx + "/" + pics, 0, 0, true, cands);
                }
                std::vector<std::string> words = nameWords(base, c.title);
                for (Cand &cd : cands)
                    cd.score = nameScore(cd, words);
                std::stable_sort(cands.begin(), cands.end(),
                                 [](const Cand &a, const Cand &b) { return a.score > b.score; });
                /* Decode the most likely ones only (Infinity has 136 images) */
                std::vector<Cand> scored;
                float bestScore = -1e9f;
                for (size_t i = 0; i < cands.size() && i < 8 && !sh.quit; i++) {
                    if (cands[i].score <= -60)
                        break;
                    SDL_Surface *s = loadFromGame(mp, cands[i].path), *t = nullptr;
                    if (!s)
                        continue;
                    cands[i].score += imageScore(s, t);
                    SDL_FreeSurface(s);
                    if (cands[i].score > -60)
                        scored.push_back(cands[i]);
                    if (t && cands[i].score > bestScore && cands[i].score > 15) {
                        if (best)
                            SDL_FreeSurface(best);
                        best = t;
                        bestScore = cands[i].score;
                        c.autoPick = cands[i].path;
                    } else if (t)
                        SDL_FreeSurface(t);
                }
                std::stable_sort(scored.begin(), scored.end(),
                                 [](const Cand &a, const Cand &b) { return a.score > b.score; });
                for (const Cand &cd : scored)
                    c.cands.push_back(cd.path);
                fprintf(stderr, "[picker] %s: cover %s (%d candidates)\n", base.c_str(),
                        c.autoPick.empty() ? "none" : c.autoPick.c_str(), (int)c.cands.size());
                if (target == "@auto")
                    want = c.autoPick;
            }
            if (!thumb && !want.empty()) {
                if (best && want == c.autoPick) {
                    thumb = best;
                    best = nullptr;
                } else if (SDL_Surface *s = loadFromGame(mp, want)) {
                    thumb = coverScale(s, TW, TH);
                    SDL_FreeSurface(s);
                }
                if (thumb) {
                    c.thumb = want;
                    IMG_SavePNG(thumb, (std::string(THUMBS) + "/" + base + ".png").c_str());
                }
            }
            if (best)
                SDL_FreeSurface(best);
            PHYSFS_unmount(path.c_str());
            writeCache(base, c);
        } else {
            fprintf(stderr, "[picker] %s: not readable (%s)\n", sh.files[idx].c_str(),
                    PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode()));
        }
    }

    r.title = c.title;
    if (capture)
        r.cands.push_back("@capture");
    for (const std::string &v : c.cands)
        r.cands.push_back(v);
    r.cur = target == "@auto" ? c.autoPick : target;
    if (thumb) {
        r.blur = coverScale(thumb, BLW, BLH);
        roundCorners(thumb, RADIUS);
        r.thumb = thumb;
    }
    return r;
}

static int workerMain(void *ud)
{
    Shared &sh = *(Shared *)ud;
    int n = (int)sh.files.size();
    std::vector<char> started(n, 0);
    while (!sh.quit) {
        int idx = -1;
        SDL_LockMutex(sh.mtx);
        if (!sh.again.empty()) {
            idx = sh.again.front();
            sh.again.erase(sh.again.begin());
        }
        SDL_UnlockMutex(sh.mtx);
        if (idx < 0) {
            /* The selected game first, then outwards */
            int s = sh.sel;
            for (int d = 0; d < n && idx < 0; d++)
                for (int i : {s + d, s - d})
                    if (i >= 0 && i < n && !started[i]) {
                        idx = i;
                        break;
                    }
        }
        if (idx < 0) {
            SDL_Delay(20);
            continue;
        }
        started[idx] = 1;
        Result r = loadGame(sh, idx);
        SDL_LockMutex(sh.mtx);
        sh.done.push_back(r);
        SDL_UnlockMutex(sh.mtx);
    }
    return 0;
}

/* ----------------------------------------------------------- drawing -- */

/* A white shape as a texture, from an alpha function */
template <typename F> static SDL_Texture *shapeTexture(SDL_Renderer *r, int w, int h, F alpha)
{
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s)
        return nullptr;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            Uint8 *p = pixel(s, x, y);
            p[0] = p[1] = p[2] = 255;
            p[3] = (Uint8)std::min(255.f, std::max(0.f, alpha(x + 0.5f, y + 0.5f)));
        }
    SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
    SDL_FreeSurface(s);
    if (t) {
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    }
    return t;
}

/* Signed distance to a rounded rectangle (negative inside) */
static float roundRectDist(float x, float y, float w, float h, float rad)
{
    float qx = std::fabs(x - w / 2) - (w / 2 - rad), qy = std::fabs(y - h / 2) - (h / 2 - rad);
    float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - rad;
}

static SDL_Color hashColor(const std::string &s)
{
    Uint32 h = 2166136261u;
    for (unsigned char c : s)
        h = (h ^ c) * 16777619u;
    float hue = (h % 360) / 60.f;
    float x = 1 - std::fabs(std::fmod(hue, 2.f) - 1);
    float rr = 0, gg = 0, bb = 0;
    switch ((int)hue) {
    case 0: rr = 1, gg = x; break;
    case 1: rr = x, gg = 1; break;
    case 2: gg = 1, bb = x; break;
    case 3: gg = x, bb = 1; break;
    case 4: rr = x, bb = 1; break;
    default: rr = 1, bb = x; break;
    }
    return {(Uint8)(50 + rr * 90), (Uint8)(50 + gg * 90), (Uint8)(70 + bb * 90), 255};
}

struct Game {
    std::string file;  // entry in sdmc:/mkxp/games
    std::string base;  // without .mkxpz / .zip
    std::string title; // Game.ini Title, or the file name
    std::string kind;  // "Archive .mkxpz", "Folder"...
    bool save = false;
    bool loaded = false;
    SDL_Texture *tex = nullptr, *blur = nullptr;
    std::vector<std::string> cands;
    std::string cur;
};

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
        g.base = baseName(g.file);
        g.title = g.base;
        std::string ext = lower(g.file.substr(g.file.find_last_of('.') == std::string::npos ? g.file.size()
                                                                                             : g.file.find_last_of('.')));
        g.kind = ext == ".mkxpz" ? "Archive .mkxpz" : ext == ".zip" ? "Archive .zip" : "Folder";
        if (g.kind != "Folder") {
            std::string saves = "sdmc:/mkxp/saves/" + g.base;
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
        /* Titles known from an earlier launch show at once */
        Cache c = readCache(g.base);
        if (!c.title.empty())
            g.title = c.title;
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
    TTF_Font *fHead = SharedFontState::openBundled(px(34));
    TTF_Font *fTitle = SharedFontState::openBundled(px(60));
    TTF_Font *fTitleS = SharedFontState::openBundled(px(44));
    TTF_Font *fSmall = SharedFontState::openBundled(px(28));
    TTF_Font *fHuge = SharedFontState::openBundled(px(170));
    for (TTF_Font *f : {fHead, fTitle, fTitleS, fHuge})
        if (f)
            TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    Text tx{r, {}};

    /* The worker reads the archives */
    mkdir("sdmc:/mkxp/system/nx2", 0777);
    mkdir(THUMBS, 0777);
    mkdir(COVERS, 0777);
    if (!PHYSFS_isInit())
        PHYSFS_init(argv0);
    Shared sh;
    sh.argv0 = argv0;
    for (Game &g : games) {
        sh.files.push_back(g.file);
        sh.bases.push_back(g.base);
    }
    sh.sel = sel;
    sh.mtx = SDL_CreateMutex();
    SDL_Thread *worker = sh.mtx ? SDL_CreateThread(workerMain, "picker", &sh) : nullptr;

    /* Shapes, drawn once */
    const int tileW = px(TW), tileH = px(TH);
    const int rad = px(RADIUS * 1.0f);
    SDL_Texture *tileTex = shapeTexture(r, tileW, tileH, [&](float x, float y) {
        return (0.5f - roundRectDist(x, y, (float)tileW, (float)tileH, (float)rad)) * 255;
    });
    const int ringPad = px(9), ringW = tileW + 2 * ringPad, ringH = tileH + 2 * ringPad;
    const float ringT = std::max(2.f, (float)px(5));
    SDL_Texture *ringTex = shapeTexture(r, ringW, ringH, [&](float x, float y) {
        float d = roundRectDist(x, y, (float)ringW, (float)ringH, (float)(rad + ringPad));
        return (0.5f - std::fabs(d + ringT / 2) + ringT / 2) * 255;
    });
    const int shPad = px(60), shW = tileW + 2 * shPad, shH = tileH + 2 * shPad;
    SDL_Texture *shadowTex = shapeTexture(r, shW / 2, shH / 2, [&](float x, float y) {
        float d = roundRectDist(x * 2, y * 2 - px(14), (float)shW, (float)shH, (float)(rad + shPad / 2)) + shPad / 2;
        float t = std::max(0.f, 1 - std::max(0.f, d) / (shPad * 0.9f));
        return t * t * 150;
    });
    const int dotD = px(52);
    SDL_Texture *dotTex = shapeTexture(r, dotD, dotD, [&](float x, float y) {
        return (0.5f - roundRectDist(x, y, (float)dotD, (float)dotD, dotD / 2.f)) * 255;
    });
    std::map<int, SDL_Texture *> pills;
    auto pill = [&](int pw, int ph) {
        auto it = pills.find(pw * 10000 + ph);
        if (it != pills.end())
            return it->second;
        SDL_Texture *t = shapeTexture(r, pw, ph, [&](float x, float y) {
            return (0.5f - roundRectDist(x, y, (float)pw, (float)ph, ph / 2.f)) * 255;
        });
        pills[pw * 10000 + ph] = t;
        return t;
    };
    /* Default background: a dark blue gradient */
    SDL_Texture *defBg = nullptr;
    if (SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 4, 64, 32, SDL_PIXELFORMAT_RGBA32)) {
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 4; x++) {
                float t = y / 63.f;
                Uint8 *p = pixel(s, x, y);
                p[0] = (Uint8)(20 + t * 30);
                p[1] = (Uint8)(24 + t * 12);
                p[2] = (Uint8)(52 + t * 46);
                p[3] = 255;
            }
        defBg = SDL_CreateTextureFromSurface(r, s);
        SDL_SetTextureScaleMode(defBg, SDL_ScaleModeLinear);
        SDL_FreeSurface(s);
    }
    /* Darkening towards the bottom, for the text */
    SDL_Texture *shade = shapeTexture(r, 4, 64, [](float, float y) {
        float t = y / 64.f;
        return 70 + t * t * 150;
    });
    if (shade)
        SDL_SetTextureColorMod(shade, 0, 0, 0);

    std::vector<SDL_Joystick *> pads;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_Joystick *j = SDL_JoystickOpen(i))
            pads.push_back(j);

    /* SDL2's Switch joystick button numbers */
    enum { NX_A = 0, NX_B, NX_X, NX_Y, NX_LSTICK, NX_RSTICK, NX_L, NX_R, NX_ZL, NX_ZR, NX_PLUS, NX_MINUS,
           NX_DLEFT, NX_DUP, NX_DRIGHT, NX_DDOWN };

    const int N = (int)count;
    float scroll = (float)sel;
    SDL_Texture *bgCur = nullptr, *bgPrev = nullptr;
    float bgMix = 1.f;
    int heldDir = 0;
    Uint32 heldSince = 0, lastRepeat = 0;
    Uint32 start = SDL_GetTicks(), launchAt = 0, lastTick = start, toastAt = 0;
    std::string toast;
    int result = -2;

    auto changeSel = [&](int to) {
        to = std::max(0, std::min(N - 1, to));
        if (to != sel) {
            sel = to;
            sh.sel = sel;
        }
    };

    /* Touch: tap a cover to select it, tap the selected one to play; drag
     * sideways to scroll (one game per tile step). Same layout as the
     * carousel drawn below. Idea from the mkxp-z-nx Switch port. */
    const float tSmall = 0.66f, tGap = px(46), tCy = px(455);
    const float tStep1 = tileW / 2.f + tGap + tileW * tSmall / 2.f, tStep2 = tileW * tSmall + tGap;
    auto tileAt = [&](float x, float y) {
        int best = -1;
        float bestD = 1e9f;
        for (int i = std::max(0, (int)scroll - 4); i <= std::min(N - 1, (int)scroll + 5); i++) {
            float d = i - scroll, ad = std::fabs(d), kk = std::min(ad, 1.f);
            float off = ad <= 1 ? ad * tStep1 : tStep1 + (ad - 1) * tStep2;
            float cx = W / 2.f + (d < 0 ? -off : off);
            float sc = 1 - (1 - tSmall) * kk;
            if (std::fabs(x - cx) <= tileW * sc / 2 && std::fabs(y - tCy) <= tileH * sc / 2 && ad < bestD) {
                best = i;
                bestD = ad;
            }
        }
        return best;
    };
    bool touching = false, dragged = false;
    float touchX0 = 0, touchY0 = 0;
    int touchSel0 = 0;
    const float touchSlop = px(28);

    while (true) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT)
                result = -1;
            else if (e.type == SDL_FINGERDOWN && !launchAt && !touching) {
                touching = true;
                dragged = false;
                touchX0 = e.tfinger.x * W;
                touchY0 = e.tfinger.y * H;
                touchSel0 = sel;
            } else if (e.type == SDL_FINGERMOTION && touching && !launchAt) {
                float dx = e.tfinger.x * W - touchX0;
                if (!dragged && std::fabs(dx) > touchSlop)
                    dragged = true;
                if (dragged)
                    changeSel(touchSel0 - (int)lroundf(dx / tStep2));
            } else if (e.type == SDL_FINGERUP && touching) {
                touching = false;
                if (!dragged && !launchAt) {
                    int t = tileAt(e.tfinger.x * W, e.tfinger.y * H);
                    if (t >= 0 && t == sel && std::fabs(scroll - sel) < 0.2f) {
                        result = sel;
                        launchAt = SDL_GetTicks();
                    } else if (t >= 0) {
                        changeSel(t);
                    }
                }
            }
            else if (e.type == SDL_JOYBUTTONDOWN && !launchAt) {
                int b = e.jbutton.button;
                if (b == NX_A) {
                    result = sel;
                    launchAt = SDL_GetTicks();
                } else if (b == NX_PLUS) {
                    result = -1;
                    launchAt = SDL_GetTicks();
                } else if (b == NX_L || b == NX_ZL) {
                    changeSel(sel - 5);
                } else if (b == NX_R || b == NX_ZR) {
                    changeSel(sel + 5);
                } else if (b == NX_Y) {
                    Game &g = games[sel];
                    if (g.loaded && g.cands.size() > 1) {
                        size_t k = std::find(g.cands.begin(), g.cands.end(), g.cur) - g.cands.begin();
                        k = k >= g.cands.size() ? 0 : (k + 1) % g.cands.size();
                        g.cur = g.cands[k];
                        writeText(std::string(COVERS) + "/" + g.base + ".pick", g.cur + "\n");
                        SDL_LockMutex(sh.mtx);
                        sh.again.push_back(sel);
                        SDL_UnlockMutex(sh.mtx);
                        char buf[64];
                        snprintf(buf, sizeof(buf), "Image %d / %d", (int)k + 1, (int)g.cands.size());
                        toast = g.cur == "@capture" ? std::string(buf) + ": in-game capture" : buf;
                    } else {
                        toast = g.loaded ? "No other image: start the game, its title screen will be captured"
                                         : "Loading...";
                    }
                    toastAt = SDL_GetTicks();
                }
            }
        }
        if (result == -1 && !launchAt)
            break;

        /* Left/right (up/down too) from the D-pad or the left stick,
         * repeating while held, faster after a while */
        int dir = 0;
        for (SDL_Joystick *j : pads) {
            if (SDL_JoystickGetButton(j, NX_DLEFT) || SDL_JoystickGetButton(j, NX_DUP))
                dir = -1;
            else if (SDL_JoystickGetButton(j, NX_DRIGHT) || SDL_JoystickGetButton(j, NX_DDOWN))
                dir = 1;
            else if (SDL_JoystickNumAxes(j) > 1) {
                Sint16 ax = SDL_JoystickGetAxis(j, 0), ay = SDL_JoystickGetAxis(j, 1);
                if (ax < -20000 || ay < -20000)
                    dir = -1;
                else if (ax > 20000 || ay > 20000)
                    dir = 1;
            }
            if (dir)
                break;
        }
        Uint32 now = SDL_GetTicks();
        float dt = std::min(0.05f, (now - lastTick) / 1000.f);
        lastTick = now;
        if (!launchAt && dir) {
            bool move = false;
            if (dir != heldDir) {
                move = true;
                heldSince = lastRepeat = now;
            } else if (now - heldSince > 320 && now - lastRepeat > (now - heldSince > 1400 ? 55u : 110u)) {
                move = true;
                lastRepeat = now;
            }
            if (move)
                changeSel(sel + dir);
        }
        heldDir = dir;

        /* Results of the worker: a few textures per frame */
        SDL_LockMutex(sh.mtx);
        std::vector<Result> got;
        for (int k = 0; k < 2 && !sh.done.empty(); k++) {
            got.push_back(sh.done.front());
            sh.done.erase(sh.done.begin());
        }
        SDL_UnlockMutex(sh.mtx);
        for (Result &res : got) {
            Game &g = games[res.idx];
            if (g.tex)
                SDL_DestroyTexture(g.tex);
            if (g.blur && g.blur != bgCur && g.blur != bgPrev)
                SDL_DestroyTexture(g.blur);
            g.tex = g.blur = nullptr;
            if (res.thumb) {
                g.tex = SDL_CreateTextureFromSurface(r, res.thumb);
                if (g.tex) {
                    SDL_SetTextureBlendMode(g.tex, SDL_BLENDMODE_BLEND);
                    SDL_SetTextureScaleMode(g.tex, SDL_ScaleModeLinear);
                }
                SDL_FreeSurface(res.thumb);
            }
            if (res.blur) {
                g.blur = SDL_CreateTextureFromSurface(r, res.blur);
                if (g.blur)
                    SDL_SetTextureScaleMode(g.blur, SDL_ScaleModeLinear);
                SDL_FreeSurface(res.blur);
            }
            if (!res.title.empty())
                g.title = res.title;
            g.cands = res.cands;
            g.cur = res.cur;
            g.loaded = true;
        }

        /* Smooth motion, the same speed at any frame rate */
        float k = 1 - std::exp(-dt * 13);
        scroll += (sel - scroll) * k;
        if (std::fabs(sel - scroll) < 0.001f)
            scroll = (float)sel;
        SDL_Texture *wantBg = games[sel].blur ? games[sel].blur : defBg;
        if (wantBg != bgCur) {
            if (bgPrev && bgPrev != defBg) {
                bool owned = false;
                for (Game &g : games)
                    owned |= g.blur == bgPrev;
                if (!owned)
                    SDL_DestroyTexture(bgPrev);
            }
            bgPrev = bgCur;
            bgCur = wantBg;
            bgMix = 0;
        }
        bgMix = std::min(1.f, bgMix + dt * 4);

        /* Background: the selected game's cover, blurred and darkened */
        SDL_SetRenderDrawColor(r, 10, 12, 26, 255);
        SDL_RenderClear(r);
        if (bgPrev && bgMix < 1) {
            SDL_SetTextureColorMod(bgPrev, 120, 120, 130);
            SDL_SetTextureAlphaMod(bgPrev, 255);
            SDL_RenderCopy(r, bgPrev, nullptr, nullptr);
        }
        if (bgCur) {
            SDL_SetTextureBlendMode(bgCur, SDL_BLENDMODE_BLEND);
            SDL_SetTextureColorMod(bgCur, 120, 120, 130);
            SDL_SetTextureAlphaMod(bgCur, (Uint8)(bgMix * 255));
            SDL_RenderCopy(r, bgCur, nullptr, nullptr);
        }
        if (shade)
            SDL_RenderCopy(r, shade, nullptr, nullptr);

        /* Header */
        tx.draw(fHead, "mkxp-z NX2", px(80), px(52), {255, 255, 255, 235});
        char counter[32];
        snprintf(counter, sizeof(counter), "%d / %d", sel + 1, N);
        tx.draw(fSmall, counter, W - px(80), px(58), {200, 206, 230, 220}, 2);

        /* Carousel: far tiles first, the selected one last */
        const float cy = px(455);
        const float small = 0.66f, gap = px(46);
        const float step1 = tileW / 2.f + gap + tileW * small / 2.f, step2 = tileW * small + gap;
        std::vector<int> order;
        for (int i = std::max(0, (int)scroll - 4); i <= std::min(N - 1, (int)scroll + 5); i++)
            order.push_back(i);
        std::sort(order.begin(), order.end(),
                  [&](int a, int b) { return std::fabs(a - scroll) > std::fabs(b - scroll); });
        for (int i : order) {
            float d = i - scroll, ad = std::fabs(d), kk = std::min(ad, 1.f);
            float off = ad <= 1 ? ad * step1 : step1 + (ad - 1) * step2;
            float cx = W / 2.f + (d < 0 ? -off : off);
            float sc = 1 - (1 - small) * kk;
            float tw = tileW * sc, th = tileH * sc;
            if (cx + tw / 2 < 0 || cx - tw / 2 > W)
                continue;
            SDL_Rect dst = {(int)lroundf(cx - tw / 2), (int)lroundf(cy - th / 2), (int)lroundf(tw), (int)lroundf(th)};
            Uint8 lum = (Uint8)(255 - 120 * kk);
            if (shadowTex) {
                float sw = shW * sc, shh = shH * sc;
                SDL_Rect sd = {(int)(cx - sw / 2), (int)(cy - shh / 2), (int)sw, (int)shh};
                SDL_SetTextureColorMod(shadowTex, 0, 0, 0);
                SDL_RenderCopy(r, shadowTex, nullptr, &sd);
            }
            Game &g = games[i];
            if (g.tex) {
                SDL_SetTextureColorMod(g.tex, lum, lum, lum);
                SDL_RenderCopy(r, g.tex, nullptr, &dst);
            } else if (tileTex) {
                SDL_Color hc = hashColor(g.base);
                SDL_SetTextureColorMod(tileTex, hc.r * lum / 255, hc.g * lum / 255, hc.b * lum / 255);
                SDL_RenderCopy(r, tileTex, nullptr, &dst);
                std::string initial = g.title.empty() ? "?" : g.title.substr(0, 1);
                if ((unsigned char)initial[0] >= 0x80)
                    initial = "?";
                SDL_Point is = tx.size(fHuge, initial);
                /* scaled with the tile: drawn into a rect */
                float ts = sc;
                SDL_Rect td = {(int)(cx - is.x * ts / 2), (int)(cy - is.y * ts / 2), (int)(is.x * ts), (int)(is.y * ts)};
                tx.drawRect(fHuge, initial, td, {255, 255, 255, 255}, (Uint8)(g.loaded ? 150 : 70));
            }
            if (ad < 0.5f && ringTex) {
                float rw = ringW * sc, rh = ringH * sc;
                SDL_Rect rd = {(int)lroundf(cx - rw / 2), (int)lroundf(cy - rh / 2), (int)lroundf(rw), (int)lroundf(rh)};
                SDL_SetTextureAlphaMod(ringTex, (Uint8)((1 - ad * 2) * 255));
                SDL_RenderCopy(r, ringTex, nullptr, &rd);
            }
        }

        /* The selected game's name and state */
        Game &g = games[sel];
        int textY = (int)(cy + tileH / 2 + px(52));
        int maxw = W - px(200);
        TTF_Font *ft = tx.size(fTitle, g.title).x <= maxw ? fTitle : fTitleS;
        tx.draw(ft, g.title, W / 2, textY, {255, 255, 255, 255}, 1, 255, maxw);
        {
            std::string a = g.save ? "Saved game" : "New game";
            std::string b = g.kind;
            SDL_Point as = tx.size(fSmall, a), bs = tx.size(fSmall, b);
            int ph = px(46), padx = px(22), sp = px(16);
            int aw = as.x + 2 * padx, bw = bs.x + 2 * padx;
            int x0 = W / 2 - (aw + sp + bw) / 2, y0 = textY + px(92);
            SDL_Texture *pa = pill(aw, ph), *pb = pill(bw, ph);
            SDL_Color ca = g.save ? SDL_Color{52, 168, 110, 255} : SDL_Color{98, 112, 190, 255};
            if (pa) {
                SDL_Rect d = {x0, y0, aw, ph};
                SDL_SetTextureColorMod(pa, ca.r, ca.g, ca.b);
                SDL_RenderCopy(r, pa, nullptr, &d);
            }
            tx.draw(fSmall, a, x0 + padx, y0 + (ph - as.y) / 2, {255, 255, 255, 255});
            if (pb) {
                SDL_Rect d = {x0 + aw + sp, y0, bw, ph};
                SDL_SetTextureColorMod(pb, 255, 255, 255);
                SDL_SetTextureAlphaMod(pb, 40);
                SDL_RenderCopy(r, pb, nullptr, &d);
                SDL_SetTextureAlphaMod(pb, 255);
            }
            tx.draw(fSmall, b, x0 + aw + sp + padx, y0 + (ph - bs.y) / 2, {225, 230, 248, 255});
        }

        /* Button hints, centred at the bottom */
        {
            struct Hint { const char *key, *label; SDL_Color c; };
            const Hint hs[] = {{"A", "Play", {58, 170, 110, 255}},
                            {"Y", "Change image", {214, 160, 48, 255}},
                            {"L", "R  : 5 games", {90, 96, 130, 255}},
                            {"+", "Quit", {90, 96, 130, 255}}};
            int total = 0, sp = px(54);
            for (const Hint &h : hs)
                total += dotD + px(16) + tx.size(fSmall, h.label).x + sp;
            total -= sp;
            int x = W / 2 - total / 2, y = H - px(104);
            for (const Hint &h : hs) {
                if (dotTex) {
                    SDL_Rect d = {x, y, dotD, dotD};
                    SDL_SetTextureColorMod(dotTex, h.c.r, h.c.g, h.c.b);
                    SDL_RenderCopy(r, dotTex, nullptr, &d);
                }
                SDL_Point ks = tx.size(fSmall, h.key);
                tx.draw(fSmall, h.key, x + dotD / 2, y + (dotD - ks.y) / 2, {255, 255, 255, 255}, 1);
                SDL_Point ls = tx.size(fSmall, h.label);
                tx.draw(fSmall, h.label, x + dotD + px(16), y + (dotD - ls.y) / 2, {210, 214, 232, 255});
                x += dotD + px(16) + ls.x + sp;
            }
        }

        /* Message after Y */
        if (!toast.empty() && now - toastAt < 2200) {
            Uint32 age = now - toastAt;
            Uint8 a = (Uint8)(age < 1800 ? 255 : 255 - (age - 1800) * 255 / 400);
            SDL_Point ts = tx.size(fSmall, toast);
            int pw = ts.x + px(48), ph = px(56);
            SDL_Rect d = {W / 2 - pw / 2, (int)(cy - tileH / 2) - ph - px(22), pw, ph};
            if (SDL_Texture *p = pill(pw, ph)) {
                SDL_SetTextureColorMod(p, 20, 22, 40);
                SDL_SetTextureAlphaMod(p, (Uint8)(a * 0.85f));
                SDL_RenderCopy(r, p, nullptr, &d);
                SDL_SetTextureAlphaMod(p, 255);
            }
            tx.draw(fSmall, toast, W / 2, d.y + (ph - ts.y) / 2, {255, 255, 255, 255}, 1, a);
        }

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
    }

    /* Stop the worker (it ends the game it is reading), then free */
    sh.quit = true;
    if (worker)
        SDL_WaitThread(worker, nullptr);
    for (Result &res : sh.done) {
        if (res.thumb)
            SDL_FreeSurface(res.thumb);
        if (res.blur)
            SDL_FreeSurface(res.blur);
    }
    if (sh.mtx)
        SDL_DestroyMutex(sh.mtx);
    for (Game &gm : games) {
        if (gm.tex)
            SDL_DestroyTexture(gm.tex);
        if (gm.blur && gm.blur != bgPrev)
            SDL_DestroyTexture(gm.blur);
    }
    if (bgPrev && bgPrev != defBg) {
        bool owned = false;
        for (Game &gm : games)
            owned |= gm.blur == bgPrev;
        if (!owned)
            SDL_DestroyTexture(bgPrev);
    }
    for (SDL_Texture *t : {tileTex, ringTex, shadowTex, dotTex, defBg, shade})
        if (t)
            SDL_DestroyTexture(t);
    for (auto &p : pills)
        if (p.second)
            SDL_DestroyTexture(p.second);
    tx.clear();
    for (SDL_Joystick *j : pads)
        SDL_JoystickClose(j);
    for (TTF_Font *f : {fHead, fTitle, fTitleS, fSmall, fHuge})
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
