/*
** main.cpp
**
** This file is part of mkxp.
**
** Copyright (C) 2013 - 2021 Amaryllis Kulla <ancurio@mapleshrine.eu>
**
** mkxp is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 2 of the License, or
** (at your option) any later version.
**
** mkxp is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with mkxp.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef MKXPZ_BUILD_XCODE
#include "icon.png.xxd"
#endif

#include <alc.h>
#include <alext.h>

#include <SDL.h>
#include <SDL_image.h>
#ifndef MKXPZ_SNDFILE
#include <SDL_sound.h>
#endif
#include <SDL_ttf.h>

#include <assert.h>
#ifdef __SWITCH__
#include <sys/stat.h>
#include "nx_gamefs.h"
#include "font.h"
extern "C" void nx_cpu_boost(int on);

/* Game picker: the entries of sdmc:/mkxp/games in a list (D-pad, A to start,
 * + to quit), the last one played selected first (sdmc:/mkxp/native/last.txt).
 * One game: started without asking. Returns its index, -1 to quit. Drawn
 * with SDL's renderer in its own window, closed before mkxp-z opens its own. */
static int nxPickGame(char **names, size_t count)
{
    if (count <= 1)
        return count == 1 ? 0 : -1;

    int sel = 0;
    if (FILE *f = fopen("sdmc:/mkxp/native/last.txt", "rb")) {
        char last[512] = {0};
        if (fgets(last, sizeof(last), f)) {
            last[strcspn(last, "\r\n")] = 0;
            for (size_t i = 0; i < count; i++)
                if (!strcmp(names[i], last))
                    sel = (int)i;
        }
        fclose(f);
    }

    SDL_Window *w = SDL_CreateWindow("mkxp-z", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                     1920, 1080, SDL_WINDOW_FULLSCREEN);
    SDL_Renderer *r = w ? SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (!r) {
        fprintf(stderr, "[nx] picker: no window/renderer (%s), first game\n", SDL_GetError());
        if (w)
            SDL_DestroyWindow(w);
        return sel;
    }
    int W = 1920, H = 1080;
    SDL_GetRendererOutputSize(r, &W, &H);
    TTF_Init();
    TTF_Font *font = SharedFontState::openBundled(H / 22);
    TTF_Font *big = SharedFontState::openBundled(H / 14);

    std::vector<SDL_Joystick *> pads;
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_Joystick *j = SDL_JoystickOpen(i))
            pads.push_back(j);

    auto text = [&](TTF_Font *f, const std::string &s, int x, int y, SDL_Color c, bool center) {
        if (!f || s.empty())
            return;
        SDL_Surface *surf = TTF_RenderUTF8_Blended(f, s.c_str(), c);
        if (!surf)
            return;
        SDL_Texture *t = SDL_CreateTextureFromSurface(r, surf);
        SDL_Rect d = {center ? x - surf->w / 2 : x, y, surf->w, surf->h};
        SDL_FreeSurface(surf);
        if (t) {
            SDL_RenderCopy(r, t, nullptr, &d);
            SDL_DestroyTexture(t);
        }
    };
    auto label = [](const char *name) {
        std::string s = name;
        size_t dot = s.rfind('.');
        if (dot != std::string::npos && (s.compare(dot, std::string::npos, ".mkxpz") == 0 ||
                                         s.compare(dot, std::string::npos, ".zip") == 0))
            s.erase(dot);
        return s;
    };

    /* SDL's Switch joystick buttons, as the libretro frontend uses them */
    enum { NX_A = 0, NX_B = 1, NX_PLUS = 10, NX_DUP = 13, NX_DDOWN = 15 };
    const int lineH = H / 14;
    const int listTop = H / 4;
    const int visible = (H - listTop - H / 8) / lineH;
    int result = -2;
    while (result == -2) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT)
                result = -1;
            else if (e.type == SDL_JOYBUTTONDOWN) {
                switch (e.jbutton.button) {
                case NX_DUP: sel = (sel + (int)count - 1) % (int)count; break;
                case NX_DDOWN: sel = (sel + 1) % (int)count; break;
                case NX_A: result = sel; break;
                case NX_PLUS: result = -1; break;
                }
            }
        }
        SDL_SetRenderDrawColor(r, 16, 18, 28, 255);
        SDL_RenderClear(r);
        text(big, "mkxp-z NX", W / 2, H / 12, {255, 255, 255, 255}, true);
        int first = sel - visible / 2;
        if (first > (int)count - visible)
            first = (int)count - visible;
        if (first < 0)
            first = 0;
        for (int i = first; i < (int)count && i < first + visible; i++) {
            int y = listTop + (i - first) * lineH;
            if (i == sel) {
                SDL_Rect hl = {W / 6, y - lineH / 8, W * 2 / 3, lineH};
                SDL_SetRenderDrawColor(r, 60, 90, 170, 255);
                SDL_RenderFillRect(r, &hl);
            }
            text(font, label(names[i]), W / 2, y, {235, 235, 235, 255}, true);
        }
        text(font, "A : jouer      + : quitter", W / 2, H - H / 10, {170, 170, 190, 255}, true);
        SDL_RenderPresent(r);
    }

    for (SDL_Joystick *j : pads)
        SDL_JoystickClose(j);
    if (font)
        TTF_CloseFont(font);
    if (big)
        TTF_CloseFont(big);
    TTF_Quit();
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(w);

    if (result >= 0) {
        if (FILE *f = fopen("sdmc:/mkxp/native/last.txt", "wb")) {
            fprintf(f, "%s\n", names[result]);
            fclose(f);
        }
    }
    return result;
}
#endif
#include <string.h>
#include <string>
#include <unistd.h>
#include <regex>

#include "binding.h"
#include "sharedstate.h"
#include "eventthread.h"
#include "util/debugwriter.h"
#include "util/exception.h"
#include "display/gl/gl-debug.h"
#include "display/gl/gl-fun.h"

#include "filesystem/filesystem.h"

#include "system/system.h"

#if defined(__WIN32__)
#include "resource.h"
#include <Winsock2.h>
#include "util/win-consoleutils.h"

// Try to work around buggy GL drivers that tend to be in Optimus laptops
// by forcing MKXP to use the dedicated card instead of the integrated one
#include <windows.h>
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

#ifdef MKXPZ_STEAM
#include "steamshim_child.h"
#endif

#ifdef MKXPZ_BUILD_XCODE
#include <Availability.h>
#include "TouchBar.h"
#if !defined(__MAC_10_15) || __MAC_OS_X_VERSION_MAX_ALLOWED < __MAC_10_15
#define MKXPZ_INIT_GL_LATER
#endif
#endif

#ifndef MKXPZ_INIT_GL_LATER
#define GLINIT_SHOWERROR(s) showInitError(s)
#else
#define GLINIT_SHOWERROR(s) rgssThreadError(threadData, s)
#endif

static void rgssThreadError(RGSSThreadData *rtData, const std::string &msg);
static void showInitError(const std::string &msg);

static inline const char *glGetStringInt(GLenum name) {
  return (const char *)gl.GetString(name);
}

static void printGLInfo() {
    const std::string renderer(glGetStringInt(GL_RENDERER));
    const std::string version(glGetStringInt(GL_VERSION));
    std::regex rgx("ANGLE \\((.+), ANGLE Metal Renderer: (.+), Version (.+)\\)");
        
    std::smatch matches;
    if (std::regex_search(renderer, matches, rgx)) {
        
        Debug() << "Backend           :" << "Metal";
        Debug() << "Metal Device      :" << matches[2] << "(" + matches[1].str() + ")";
        Debug() << "Renderer Version  :" << matches[3].str();
        
    std::smatch vmatches;
        if (std::regex_search(version, vmatches, std::regex("\\(ANGLE (.+) git hash: .+\\)"))) {
            Debug() << "ANGLE Version     :" << vmatches[1].str();
        }
        return;
    }
    
  Debug() << "Backend      :" << "OpenGL";
  Debug() << "GL Vendor    :" << glGetStringInt(GL_VENDOR);
  Debug() << "GL Renderer  :" << renderer;
  Debug() << "GL Version   :" << version;
  Debug() << "GLSL Version :" << glGetStringInt(GL_SHADING_LANGUAGE_VERSION);
}

static SDL_GLContext initGL(SDL_Window *win, Config &conf,
                            RGSSThreadData *threadData);

#ifdef __SWITCH__
extern "C" void *__aarch64_read_tp(void);
extern "C" void nx_mark(const char *what);
/* Preload scripts embedded by switch/native/Makefile. */
extern "C" unsigned char nx_compat_rb[], nx_trace_rb[], win32_wrap_rb[], kgl2_wrap_rb[];
extern "C" unsigned int nx_compat_rb_len, nx_trace_rb_len, win32_wrap_rb_len, kgl2_wrap_rb_len;
#endif

int rgssThreadFun(void *userdata) {
  RGSSThreadData *threadData = static_cast<RGSSThreadData *>(userdata);

#ifdef __SWITCH__
  /* YJIT's Rust code, built for Linux, reads the thread pointer from
   * tpidr_el0; libounce keeps it elsewhere (-mtp=soft). */
  {
    void *tp = __aarch64_read_tp();
    __asm__ volatile("msr tpidr_el0, %0" ::"r"(tp));
  }
#endif

#ifdef MKXPZ_INIT_GL_LATER
  threadData->glContext =
      initGL(threadData->window, threadData->config, threadData);
  if (!threadData->glContext)
    return 0;
#else
  SDL_GL_MakeCurrent(threadData->window, threadData->glContext);
#endif

  /* Setup AL context */
  static const ALCint attrs[] = {
    /* HRTF is explicitly disabled here because it results in poor-quality audio
     * when enabled (see https://github.com/mkxp-z/mkxp-z/issues/341). By
     * default, it's enabled when OpenAL Soft detects that the user is using
     * headphones for audio drivers that support detecting if the user is using
     * headphones, and disabled regardless of whether or not the user is using
     * headphones if the audio driver does not support this detection. The HRTF
     * is required for positional audio support, so we'll need to find a way
     * around the audio quality issues and inconsistent detection of whether or
     * not the user is using headphones once we have positional audio support. */
    ALC_HRTF_SOFT, ALC_FALSE,
    0
  };
  ALCcontext *alcCtx = alcCreateContext(threadData->alcDev, attrs);

  if (!alcCtx) {
    rgssThreadError(threadData, "Error creating OpenAL context");
    return 0;
  }

  alcMakeContextCurrent(alcCtx);

#ifdef __SWITCH__
  nx_mark("rgss thread: AL context ready");
#endif
  Exception exc;
  SharedState::initInstance(exc, threadData);
#ifdef __SWITCH__
  nx_mark(exc.is_error() ? "shared state failed" : "shared state ready");
#endif
  if (exc.is_error()) {
    rgssThreadError(threadData, exc.msg);
    alcDestroyContext(alcCtx);

    return 0;
  }

  /* Start script execution */
  scriptBinding->execute();

  threadData->rqTermAck.set();
  threadData->ethread->requestTerminate();

  SharedState::finiInstance();

  alcDestroyContext(alcCtx);

  return 0;
}

static void printRgssVersion(int ver) {
  const char *const makers[] = {"", "XP", "VX", "VX Ace"};

  char buf[128];
  snprintf(buf, sizeof(buf), "RGSS version %d (RPG Maker %s)", ver,
           makers[ver]);

  Debug() << buf;
}

static void rgssThreadError(RGSSThreadData *rtData, const std::string &msg) {
  rtData->rgssErrorMsg = msg;
  rtData->ethread->requestTerminate();
  rtData->rqTermAck.set();
}

static void showInitError(const std::string &msg) {
  Debug() << msg;
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "mkxp-z", msg.c_str(), 0);
}

static void setupWindowIcon(const Config &conf, SDL_Window *win) {
  SDL_RWops *iconSrc;

  if (conf.iconPath.empty())
#ifndef MKXPZ_BUILD_XCODE
    iconSrc = SDL_RWFromConstMem(mkxp_assets_icon_png, sizeof mkxp_assets_icon_png);
#else
    iconSrc = SDL_RWFromFile(mkxp_fs::getPathForAsset("icon", "png").c_str(), "rb");
#endif
  else
    iconSrc = SDL_RWFromFile(conf.iconPath.c_str(), "rb");

  SDL_Surface *iconImg = IMG_Load_RW(iconSrc, SDL_TRUE);

  if (iconImg) {
    SDL_SetWindowIcon(win, iconImg);
    SDL_FreeSurface(iconImg);
  }
}

int main(int argc, char *argv[]) {
#ifdef __SWITCH__
    /* Logs go to the SD card (kaiHEN only shows a generic error screen). */
    mkdir("sdmc:/mkxp", 0777);
    mkdir("sdmc:/mkxp/native", 0777);
    /* Two files: the SD card's filesystem refuses a second write handle
     * on a file already open for writing. */
    remove("sdmc:/mkxp/native/mkxp-prev.log");
    rename("sdmc:/mkxp/native/mkxp.log", "sdmc:/mkxp/native/mkxp-prev.log");
    remove("sdmc:/mkxp/native/mkxp-err-prev.log");
    rename("sdmc:/mkxp/native/mkxp-err.log", "sdmc:/mkxp/native/mkxp-err-prev.log");
    freopen("sdmc:/mkxp/native/mkxp.log", "w", stdout);
    freopen("sdmc:/mkxp/native/mkxp-err.log", "w", stderr);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    printf("mkxp-z native for Switch 2 starting (built " __DATE__ " " __TIME__ ")\n");
    fprintf(stderr, "mkxp-z native built " __DATE__ " " __TIME__ "\n");
    /* OpenAL Soft logs to stderr. */
    setenv("ALSOFT_LOGLEVEL", "2", 1);
    /* Without a driver list, OpenAL Soft keeps the backends listed before
     * "null", which openal-soft-null.patch removed: it would keep none. */
    setenv("ALSOFT_DRIVERS", "sdl2", 1);
    nx_cpu_boost(1);
#endif
#ifdef __SWITCH__
    /* SDL threads created without a size (OpenAL's mixer runs in SDL's audio
     * thread, mkxp-z's audio streams decode in theirs) get the small default
     * stack otherwise. */
    SDL_SetHint(SDL_HINT_THREAD_STACK_SIZE, "2097152");
#endif
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");

#ifdef GLES2_HEADER
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
#endif

    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");

    /* initialize SDL first */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) < 0) {
      showInitError(std::string("Error initializing SDL: ") + SDL_GetError());
      return 0;
    }

    if (!EventThread::allocUserEvents()) {
      showInitError("Error allocating SDL user events");
      return 0;
    }

#ifndef WORKDIR_CURRENT
    char dataDir[512]{};
#if defined(__linux__)
    char *tmp{};
    tmp = getenv("SRCDIR");
    if (tmp) {
      strncpy(dataDir, tmp, sizeof(dataDir));
    }
#endif
#ifdef __SWITCH__
    if (!dataDir[0]) {
      char *names[256];
      size_t count = nx_game_list(names, 256);
      if (count == 0) {
        showInitError("No game found: put a game folder, .mkxpz or .zip in sdmc:/mkxp/games/");
        SDL_Quit();
        return 0;
      }
      int pick = nxPickGame(names, count);
      int rc = pick >= 0 ? nx_game_open(argv[0], names[pick], dataDir, sizeof(dataDir)) : -1;
      if (pick >= 0)
        fprintf(stderr, "[nx] game: %s\n", names[pick]);
      for (size_t i = 0; i < count; i++)
        free(names[i]);
      if (rc != 0) {
        if (pick >= 0)
          showInitError("Could not open the game");
        SDL_Quit();
        nx_cpu_boost(0);
        return 0;
      }
    }
#endif
    if (!dataDir[0]) {
        strncpy(dataDir, mkxp_fs::getDefaultGameRoot().c_str(), sizeof(dataDir));
    }
    mkxp_fs::setCurrentDirectory(dataDir);
#ifdef __SWITCH__
    /* Windows variables RPG Maker games read without checking (Essentials'
     * GifBitmap does Dir.chdir(ENV["TEMP"])). All point to the game's folder:
     * for an archive, game:/, whose writes go to its save overlay. */
    {
        static const char *const winVars[] = { "TEMP", "TMP", "TMPDIR", "APPDATA", "LOCALAPPDATA", "USERPROFILE" };
        for (const char *v : winVars)
            setenv(v, dataDir, 0);
        setenv("USERNAME", "Player", 0);
    }
#endif
#endif
    
    /* now we load the config */
    Config conf;
    conf.read(argc, argv);
#ifdef __SWITCH__
    /* Run before the game's scripts: switch/nx_compat.rb (Ruby 1.8 fixes,
     * shared with the libretro build), then win32_wrap.rb and kgl2_wrap.rb
     * from scripts/preload, which the libretro core enables by default
     * (win32_wrap.rb stands in for the Win32API calls games make). */
    {
        struct { const char *path; const unsigned char *data; unsigned int len; } pre[] = {
            {"sdmc:/mkxp/native/nx_compat.rb", nx_compat_rb, nx_compat_rb_len},
            {"sdmc:/mkxp/native/win32_wrap.rb", win32_wrap_rb, win32_wrap_rb_len},
            {"sdmc:/mkxp/native/kgl2_wrap.rb", kgl2_wrap_rb, kgl2_wrap_rb_len},
            /* switch/nx_trace.rb, what the game does (images, transitions,
             * sounds, script position) in mkxp.log: only with an empty file
             * sdmc:/mkxp/native/trace, as it slows the game down. */
            {"sdmc:/mkxp/native/nx_trace.rb", nx_trace_rb, nx_trace_rb_len},
        };
        bool trace = false;
        if (FILE *f = fopen("sdmc:/mkxp/native/trace", "rb")) {
            fclose(f);
            trace = true;
        }
        size_t at = 0;
        for (auto &p : pre) {
            if (p.data == nx_trace_rb && !trace)
                continue;
            if (FILE *f = fopen(p.path, "wb")) {
                fwrite(p.data, 1, p.len, f);
                fclose(f);
                conf.preloadScripts.insert(conf.preloadScripts.begin() + at++, p.path);
            }
        }
    }
#endif

#if defined(__WIN32__)
    // Create a debug console in debug mode
    if (conf.winConsole) {
      if (setupWindowsConsole()) {
        reopenWindowsStreams();
      } else {
        char buf[200];
        snprintf(buf, sizeof(buf), "Error allocating console: %lu",
                GetLastError());
        showInitError(std::string(buf));
      }
    }
#endif

#ifdef MKXPZ_STEAM
    if (!STEAMSHIM_init()) {
      showInitError("Failed to initialize Steamworks. The application cannot "
                    "continue launching.");
      SDL_Quit();
      return 0;
    }
#endif

    if (conf.windowTitle.empty())
      conf.windowTitle = conf.game.title;

    assert(conf.rgssVersion >= 1 && conf.rgssVersion <= 3);
    printRgssVersion(conf.rgssVersion);

    int imgFlags = IMG_INIT_PNG | IMG_INIT_JPG;
    if (IMG_Init(imgFlags) != imgFlags) {
      showInitError(std::string("Error initializing SDL_image: ") +
                    SDL_GetError());
      SDL_Quit();

#ifdef MKXPZ_STEAM
      STEAMSHIM_deinit();
#endif

      return 0;
    }

    if (TTF_Init() < 0) {
      showInitError(std::string("Error initializing SDL_ttf: ") +
                    SDL_GetError());
      IMG_Quit();
      SDL_Quit();

#ifdef MKXPZ_STEAM
      STEAMSHIM_deinit();
#endif

      return 0;
    }

#ifndef MKXPZ_SNDFILE
    if (Sound_Init() == 0) {
      showInitError(std::string("Error initializing SDL_sound: ") +
                    Sound_GetError());
      TTF_Quit();
      IMG_Quit();
      SDL_Quit();

#ifdef MKXPZ_STEAM
      STEAMSHIM_deinit();
#endif

      return 0;
    }
#endif
#if defined(__WIN32__)
    WSAData wsadata = {0};
    if (WSAStartup(0x101, &wsadata) || wsadata.wVersion != 0x101) {
      char buf[200];
      snprintf(buf, sizeof(buf), "Error initializing winsock: %08X",
               WSAGetLastError());
      showInitError(
          std::string(buf)); // Not an error worth ending the program over
    }
#endif

    SDL_Window *win;
#ifdef __SWITCH__
    /* Fill the console's screen: a window the size of the display, the game
     * scaled into it (aspect ratio kept, bilinear filtering). */
    {
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0) {
            conf.defScreenW = dm.w;
            conf.defScreenH = dm.h;
        } else {
            conf.defScreenW = 1280;
            conf.defScreenH = 720;
        }
        conf.fullscreen = true;
        conf.fixedAspectRatio = true;
        /* Scaling of the game frame, chosen by the first word of
         * sdmc:/mkxp/native/scaling.txt: sharp (default: integer upscale
         * with sharp pixels, then bilinear for the last step, as the libretro
         * build's sharp filter), linear, nearest, bicubic or lanczos. */
        char mode[32] = "sharp";
        if (FILE *f = fopen("sdmc:/mkxp/native/scaling.txt", "rb")) {
            if (fscanf(f, "%31s", mode) != 1)
                strcpy(mode, "sharp");
            fclose(f);
        }
        conf.integerScaling.active = false;
        conf.integerScaling.lastMileScaling = true;
        if (!strcmp(mode, "linear")) {
            conf.smoothScaling = 1;
        } else if (!strcmp(mode, "nearest")) {
            conf.smoothScaling = 0;
        } else if (!strcmp(mode, "bicubic")) {
            conf.smoothScaling = 2;
        } else if (!strcmp(mode, "lanczos")) {
            conf.smoothScaling = 3;
        } else {
            strcpy(mode, "sharp");
            conf.smoothScaling = 1;
            conf.integerScaling.active = true;
        }
        fprintf(stderr, "[nx] window %dx%d, scaling %s\n", conf.defScreenW, conf.defScreenH, mode);
    }
#endif
    Uint32 winFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_ALLOW_HIGHDPI;

#ifdef __SWITCH__
    /* As the libretro frontend: a fixed full-screen window. Resizable and
     * "desktop" full screen gave a surface smaller than the size mkxp-z
     * scaled for (the picture was cut and shifted). */
    winFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN;
#else
    if (conf.winResizable)
      winFlags |= SDL_WINDOW_RESIZABLE;
    if (conf.fullscreen)
      winFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
#endif
    
#ifdef GLES2_HEADER
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);

    // LoadLibrary properly initializes EGL, it won't work otherwise.
    // Doesn't completely do it though, needs a small patch to SDL
#ifdef MKXPZ_BUILD_XCODE
    SDL_setenv("ANGLE_DEFAULT_PLATFORM", (conf.preferMetalRenderer) ? "metal" : "opengl", true);
    SDL_GL_LoadLibrary("@rpath/libEGL.dylib");
#endif
#endif
    
    win = SDL_CreateWindow(conf.windowTitle.c_str(), SDL_WINDOWPOS_UNDEFINED,
                           SDL_WINDOWPOS_UNDEFINED, conf.defScreenW,
                           conf.defScreenH, winFlags);

    if (!win) {
      showInitError(std::string("Error creating window: ") + SDL_GetError());

#ifdef MKXPZ_STEAM
      STEAMSHIM_deinit();
#endif
      return 0;
    }
    
#ifdef MKXPZ_BUILD_XCODE
    {
        std::string downloadsPath = "/Users/" + mkxp_sys::getUserName() + "/Downloads";
        
        if (mkxp_fs::getCurrentDirectory().find(downloadsPath) == 0) {
            showInitError(conf.game.title +
                          " cannot run from the Downloads directory.\n\n" +
                          "Please move the application to the Applications folder (or anywhere else) " +
                          "and try again.");
#ifdef MKXPZ_STEAM
            STEAMSHIM_deinit();
#endif
            return 0;
        }
    }
#endif
    
#if defined(MKXPZ_BUILD_XCODE)
#define DEBUG_FSELECT_MSG "Select the folder from which to load game files. This is the folder containing the game's INI."
#define DEBUG_FSELECT_PROMPT "Load Game"
    if (conf.manualFolderSelect) {
        std::string dataDirStr = mkxp_fs::selectPath(win, DEBUG_FSELECT_MSG, DEBUG_FSELECT_PROMPT);
        if (!dataDirStr.empty()) {
            conf.gameFolder = dataDirStr;
            mkxp_fs::setCurrentDirectory(dataDirStr.c_str());
            Debug() << "Current directory set to" << dataDirStr;
            conf.read(argc, argv);
            conf.readGameINI();
        }
    }
#endif

    /* OSX and Windows have their own native ways of
     * dealing with icons; don't interfere with them */
#ifdef __LINUX__
    setupWindowIcon(conf, win);
#else
    (void)setupWindowIcon;
#endif

#ifdef __SWITCH__
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
      Debug() << "SDL audio init failed:" << SDL_GetError();
    else
      Debug() << "SDL audio driver:" << (SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none")
              << "devices:" << SDL_GetNumAudioDevices(0);
#endif
    ALCdevice *alcDev = alcOpenDevice(0);
#ifdef __SWITCH__
    if (!alcDev)
      Debug() << "alcOpenDevice failed, alc error" << alcGetError(nullptr) << "SDL:" << SDL_GetError();
#endif

    if (!alcDev) {
      showInitError("Could not detect an available audio device.");
      SDL_DestroyWindow(win);
      TTF_Quit();
      IMG_Quit();
      SDL_Quit();

#ifdef MKXPZ_STEAM
      STEAMSHIM_deinit();
#endif
      return 0;
    }

    SDL_DisplayMode mode;
    SDL_GetDisplayMode(0, 0, &mode);

    /* Can't sync to display refresh rate if its value is unknown */
    if (!mode.refresh_rate)
      conf.syncToRefreshrate = false;

    EventThread eventThread;

#ifndef MKXPZ_INIT_GL_LATER
    SDL_GLContext glCtx = initGL(win, conf, 0);
#else
    SDL_GLContext glCtx = NULL;
#endif

    RGSSThreadData rtData(&eventThread, argv[0], win, alcDev, mode.refresh_rate,
                          mkxp_sys::getScalingFactor(), conf, glCtx);

    int winW, winH, drwW, drwH;
    SDL_GetWindowSize(win, &winW, &winH);
    rtData.windowSizeMsg.post(Vec2i(winW, winH));
    
    SDL_GL_GetDrawableSize(win, &drwW, &drwH);
    rtData.drawableSizeMsg.post(Vec2i(drwW, drwH));
#ifdef __SWITCH__
    fprintf(stderr, "[nx] window %dx%d, drawable %dx%d\n", winW, winH, drwW, drwH);
#endif

    /* Load and post key bindings */
    rtData.bindingUpdateMsg.post(loadBindings(conf));
    
#ifdef MKXPZ_BUILD_XCODE
    // Create Touch Bar
    initTouchBar(win, conf);
#endif

    /* Start RGSS thread */
#ifdef __SWITCH__
    /* Ruby needs a big stack (the default thread stack is far too small). */
    SDL_Thread *rgssThread = SDL_CreateThreadWithStackSize(rgssThreadFun, "rgss", 16 * 1024 * 1024, &rtData);
#else
    SDL_Thread *rgssThread = SDL_CreateThread(rgssThreadFun, "rgss", &rtData);
#endif

    /* Start event processing */
    eventThread.process(rtData);

    /* Request RGSS thread to stop */
    rtData.rqTerm.set();

    /* Wait for RGSS thread response */
    for (int i = 0; i < 1000; ++i) {
      /* We can stop waiting when the request was ack'd */
      if (rtData.rqTermAck) {
        Debug() << "RGSS thread ack'd request after" << i * 10 << "ms";
        break;
      }

      /* Give RGSS thread some time to respond */
      SDL_Delay(10);
    }

    /* If RGSS thread ack'd request, wait for it to shutdown,
     * otherwise abandon hope and just end the process as is. */
    if (rtData.rqTermAck)
      SDL_WaitThread(rgssThread, 0);
    else
      SDL_ShowSimpleMessageBox(
          SDL_MESSAGEBOX_ERROR, conf.game.title.c_str(),
          std::string("The RGSS script seems to be stuck. "+conf.game.title+" will now force quit.").c_str(),
          win);

    if (!rtData.rgssErrorMsg.empty()) {
      Debug() << rtData.rgssErrorMsg;
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, conf.game.title.c_str(),
                               rtData.rgssErrorMsg.c_str(), win);
    }

    if (rtData.glContext)
      SDL_GL_DeleteContext(rtData.glContext);

    /* Clean up any remainin events */
    eventThread.cleanup();

    Debug() << "Shutting down.";

    alcCloseDevice(alcDev);
    SDL_DestroyWindow(win);

#if defined(__WIN32__)
    if (wsadata.wVersion)
      WSACleanup();
#endif

#ifdef MKXPZ_STEAM
    STEAMSHIM_deinit();
#endif
#ifndef MKXPZ_SNDFILE
    Sound_Quit();
#endif
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
#ifdef __SWITCH__
    nx_cpu_boost(0);
#endif

    return 0;
}

static SDL_GLContext initGL(SDL_Window *win, Config &conf,
                            RGSSThreadData *threadData) {
  SDL_GLContext glCtx{};

  /* Setup GL context. Must be done in main thread since macOS 10.15 */
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    
  if (conf.debugMode)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);

  glCtx = SDL_GL_CreateContext(win);

  if (!glCtx) {
    GLINIT_SHOWERROR(std::string("Could not create OpenGL context: ") + SDL_GetError());
    return 0;
  }

  Exception exc;
  initGLFunctions(exc);
  if (exc.is_error()) {
    GLINIT_SHOWERROR(exc.msg);
    SDL_GL_DeleteContext(glCtx);

    return 0;
  }

  if (!conf.enableBlitting)
    gl.BlitFramebuffer = 0;

  gl.ClearColor(0, 0, 0, 1);
  gl.Clear(GL_COLOR_BUFFER_BIT);
  SDL_GL_SwapWindow(win);

  printGLInfo();

  bool vsync = conf.vsync || conf.syncToRefreshrate;
  SDL_GL_SetSwapInterval(vsync ? 1 : 0);

  // GLDebugLogger dLogger;
  return glCtx;
}
