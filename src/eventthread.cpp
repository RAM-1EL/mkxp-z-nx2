/*
 ** eventthread.cpp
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

#include "eventthread.h"

#include <SDL_events.h>
#include <SDL_messagebox.h>
#include <SDL_timer.h>
#include <SDL_thread.h>
#include <SDL_touch.h>
#include <SDL_rect.h>

#include <al.h>
#include <alc.h>
#include <alext.h>
#include <cmath>

#include "sharedstate.h"
#include "graphics.h"

#ifndef MKXPZ_BUILD_XCODE
#include "settingsmenu.h"
#include "gamecontrollerdb.txt.xxd"
#else
#include "system/system.h"
#include "filesystem/filesystem.h"
#include "TouchBar.h"
#endif

#include "al-util.h"
#include "debugwriter.h"

#ifndef __APPLE__
#include "util/string-util.h"
#endif

#include <string.h>

typedef void (ALC_APIENTRY *LPALCDEVICEPAUSESOFT) (ALCdevice *device);
typedef void (ALC_APIENTRY *LPALCDEVICERESUMESOFT) (ALCdevice *device);

#define AL_DEVICE_PAUSE_FUN \
AL_FUN(DevicePause, LPALCDEVICEPAUSESOFT) \
AL_FUN(DeviceResume, LPALCDEVICERESUMESOFT)

#ifdef __SWITCH__
/* mkxp-z NX2: config.ini's button-to-key mapping ([keys], nx2_sd.c) and the
 * button that opens the key menu (switch/nx_keys.rb). A mapped button drives
 * the keyboard key instead of the controller button. */
#include <atomic>
#include <mutex>
#include <strings.h>
#include "nx2_sd.h"

struct NxBind { bool axis; int idx; SDL_Scancode sc; bool down; };
static NxBind nxBinds[32];
static size_t nxBindCount;
static NxBind nxMenu = { false, -1, SDL_SCANCODE_UNKNOWN, false };
static std::atomic<int> nxMenuRequests(0);

static const struct { const char *name; bool axis; int idx; } nxButtons[] = {
    { "A", false, SDL_CONTROLLER_BUTTON_A }, { "B", false, SDL_CONTROLLER_BUTTON_B },
    { "X", false, SDL_CONTROLLER_BUTTON_X }, { "Y", false, SDL_CONTROLLER_BUTTON_Y },
    { "L", false, SDL_CONTROLLER_BUTTON_LEFTSHOULDER },
    { "R", false, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER },
    { "ZL", true, SDL_CONTROLLER_AXIS_TRIGGERLEFT },
    { "ZR", true, SDL_CONTROLLER_AXIS_TRIGGERRIGHT },
    { "PLUS", false, SDL_CONTROLLER_BUTTON_START },
    { "MINUS", false, SDL_CONTROLLER_BUTTON_BACK },
    { "LSTICK", false, SDL_CONTROLLER_BUTTON_LEFTSTICK },
    { "RSTICK", false, SDL_CONTROLLER_BUTTON_RIGHTSTICK },
    { "UP", false, SDL_CONTROLLER_BUTTON_DPAD_UP },
    { "DOWN", false, SDL_CONTROLLER_BUTTON_DPAD_DOWN },
    { "LEFT", false, SDL_CONTROLLER_BUTTON_DPAD_LEFT },
    { "RIGHT", false, SDL_CONTROLLER_BUTTON_DPAD_RIGHT },
};
#define NX_BUTTON_COUNT (sizeof nxButtons / sizeof nxButtons[0])

static bool nxButtonFromName(const char *n, bool &axis, int &idx)
{
    for (size_t i = 0; i < NX_BUTTON_COUNT; i++)
        if (!strcasecmp(n, nxButtons[i].name)) {
            axis = nxButtons[i].axis;
            idx = nxButtons[i].idx;
            return true;
        }
    return false;
}

static const char *nxButtonName(bool axis, int idx)
{
    for (size_t i = 0; i < NX_BUTTON_COUNT; i++)
        if (nxButtons[i].axis == axis && nxButtons[i].idx == idx)
            return nxButtons[i].name;
    return NULL;
}

/* nxBinds is changed from the RGSS thread (key menu) */
static std::mutex nxBindLock;
/* Key menu's "assign": the next button press is reported, not passed on */
static std::atomic<bool> nxCapturing(false);
static std::atomic<const char *> nxCaptured(nullptr);

static void nxBindsInit()
{
    const char *menu = nx2_options()->menu;
    if (menu[0] && !nxButtonFromName(menu, nxMenu.axis, nxMenu.idx))
        Debug() << "[nx2] unknown menu button" << menu;
    for (size_t i = 0; i < nx2_keymap_count() && nxBindCount < 32; i++) {
        NxBind b = { false, -1, SDL_SCANCODE_UNKNOWN, false };
        const char *btn = nx2_keymap_button(i), *key = nx2_keymap_key(i);
        if (!nxButtonFromName(btn, b.axis, b.idx)) {
            Debug() << "[nx2] unknown button" << btn;
            continue;
        }
        b.sc = SDL_GetScancodeFromName(key);
        if (b.sc == SDL_SCANCODE_UNKNOWN) {
            Debug() << "[nx2] unknown key" << key;
            continue;
        }
        /* The mapping wins over the menu button */
        if (b.axis == nxMenu.axis && b.idx == nxMenu.idx)
            nxMenu.idx = -1;
        nxBinds[nxBindCount++] = b;
        Debug() << "[nx2]" << btn << "->" << SDL_GetScancodeName(b.sc);
    }
}

/* Handles a button or trigger change; true when NX2 took it. */
static bool nxBindEvent(bool axis, int idx, bool down, uint8_t *keys)
{
    if (down && nxCapturing) {
        const char *name = nxButtonName(axis, idx);
        /* A, B and the D-pad stay with the menu (B cancels) */
        bool menuOwn = !axis && (idx == SDL_CONTROLLER_BUTTON_A || idx == SDL_CONTROLLER_BUTTON_B ||
                                 idx == SDL_CONTROLLER_BUTTON_DPAD_UP || idx == SDL_CONTROLLER_BUTTON_DPAD_DOWN ||
                                 idx == SDL_CONTROLLER_BUTTON_DPAD_LEFT || idx == SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
        bool isMenu = nxMenu.idx >= 0 && nxMenu.axis == axis && nxMenu.idx == idx;
        if (name && !menuOwn && !isMenu) {
            nxCaptured = name;
            nxCapturing = false;
            return true;
        }
    }
    std::lock_guard<std::mutex> lock(nxBindLock);
    for (size_t i = 0; i < nxBindCount; i++) {
        NxBind &b = nxBinds[i];
        if (b.axis != axis || b.idx != idx)
            continue;
        if (b.down != down) {
            b.down = down;
            keys[b.sc] = down;
        }
        return true;
    }
    if (nxMenu.idx >= 0 && nxMenu.axis == axis && nxMenu.idx == idx) {
        if (down && !nxMenu.down)
            nxMenuRequests++;
        nxMenu.down = down;
        return true;
    }
    return false;
}

extern "C" void nx2_capture_start(void)
{
    nxCaptured = nullptr;
    nxCapturing = true;
}

extern "C" void nx2_capture_stop(void)
{
    nxCapturing = false;
}

extern "C" const char *nx2_capture_take(void)
{
    return nxCaptured.exchange(nullptr);
}

/* Changes one button of the live mapping (key NULL or "": removed). */
extern "C" int nx2_bind_live(const char *button, const char *key)
{
    bool axis;
    int idx;
    if (!nxButtonFromName(button, axis, idx))
        return -1;
    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
    if (key && key[0]) {
        sc = SDL_GetScancodeFromName(key);
        if (sc == SDL_SCANCODE_UNKNOWN)
            return -1;
    }
    std::lock_guard<std::mutex> lock(nxBindLock);
    size_t i = 0;
    while (i < nxBindCount && !(nxBinds[i].axis == axis && nxBinds[i].idx == idx))
        i++;
    if (i < nxBindCount) {
        if (nxBinds[i].down)
            EventThread::keyStates[nxBinds[i].sc] = false;
        if (sc == SDL_SCANCODE_UNKNOWN) {
            nxBinds[i] = nxBinds[--nxBindCount];
        } else {
            nxBinds[i].sc = sc;
            nxBinds[i].down = false;
        }
    } else if (sc != SDL_SCANCODE_UNKNOWN && nxBindCount < 32) {
        nxBinds[nxBindCount++] = { axis, idx, sc, false };
    }
    /* The mapping wins over the menu button */
    const char *menu = nx2_options()->menu;
    bool maxis;
    int midx;
    if (menu[0] && nxButtonFromName(menu, maxis, midx)) {
        bool taken = false;
        for (size_t j = 0; j < nxBindCount; j++)
            taken |= nxBinds[j].axis == maxis && nxBinds[j].idx == midx;
        nxMenu.axis = maxis;
        nxMenu.idx = taken ? -1 : midx;
    }
    return 0;
}

extern "C" int nx2_menu_take(void)
{
    return nxMenuRequests.exchange(0) > 0;
}
#endif

struct ALCFunctions
{
#define AL_FUN(name, type) type name;
    AL_DEVICE_PAUSE_FUN
#undef AL_FUN
} static alc;

static void
initALCFunctions(ALCdevice *alcDev)
{
    if (!strstr(alcGetString(alcDev, ALC_EXTENSIONS), "ALC_SOFT_pause_device"))
        return;
    
    Debug() << "ALC_SOFT_pause_device present";
    
#define AL_FUN(name, type) alc. name = (type) alcGetProcAddress(alcDev, "alc" #name "SOFT");
    AL_DEVICE_PAUSE_FUN;
#undef AL_FUN
}

#define HAVE_ALC_DEVICE_PAUSE alc.DevicePause

uint8_t EventThread::keyStates[];
EventThread::ControllerState EventThread::controllerState;
EventThread::MouseState EventThread::mouseState;
EventThread::TouchState EventThread::touchState;
SDL_atomic_t EventThread::verticalScrollDistance;

/* User event codes */
enum
{
    REQUEST_SETFULLSCREEN = 0,
    REQUEST_WINRESIZE,
    REQUEST_WINREPOSITION,
    REQUEST_WINRENAME,
    REQUEST_WINCENTER,
    REQUEST_MESSAGEBOX,
    REQUEST_SETCURSORVISIBLE,
    
    REQUEST_TEXTMODE,
    
    REQUEST_SETTINGS,
    
    UPDATE_FPS,
    UPDATE_SCREEN_RECT,
    
    EVENT_COUNT
};

static uint32_t usrIdStart;

bool EventThread::allocUserEvents()
{
    usrIdStart = SDL_RegisterEvents(EVENT_COUNT);
    
    if (usrIdStart == (uint32_t) -1)
        return false;
    
    return true;
}

EventThread::EventThread()
: ctrl(0),
fullscreen(false),
showCursor(false)
{
    textInputLock = SDL_CreateMutex();
}

EventThread::~EventThread()
{
    SDL_DestroyMutex(textInputLock);
}

SDL_TimerID hideCursorTimerID = 0;
Uint32 cursorTimerCallback(Uint32 interval, void* param)
{
	EventThread *ethread = static_cast<EventThread*>(param);
	hideCursorTimerID = 0;
	ethread->requestShowCursor(ethread->getShowCursor());
	return 0;
}
void EventThread::cursorTimer()
{
	SDL_RemoveTimer(hideCursorTimerID);
	hideCursorTimerID = SDL_AddTimer(500, cursorTimerCallback, this);
}

void EventThread::process(RGSSThreadData &rtData)
{
    SDL_Event event;
    SDL_Window *win = rtData.window;
    UnidirMessage<Vec2i> &windowSizeMsg = rtData.windowSizeMsg;
    UnidirMessage<Vec2i> &drawableSizeMsg = rtData.drawableSizeMsg;
    
    initALCFunctions(rtData.alcDev);
#ifdef __SWITCH__
    nxBindsInit();
#endif
    
    // XXX this function breaks input focus on OSX
#ifndef __APPLE__
    SDL_SetEventFilter(eventFilter, &rtData);
#endif
    
    fullscreen = rtData.config.fullscreen;
    int toggleFSMod = rtData.config.anyAltToggleFS ? KMOD_ALT : KMOD_LALT;
    
    bool displayingFPS = rtData.config.displayFPS;
    
    if (displayingFPS || rtData.config.printFPS)
        fps.sendUpdates.set();

    bool cursorInWindow = false;
    /* Will be updated eventually */
    SDL_Rect gameScreen = { 0, 0, 0, 0 };
    
    /* SDL doesn't send an initial FOCUS_GAINED event */
    bool windowFocused = true;
    
    bool terminate = false;
    
#ifdef MKXPZ_BUILD_XCODE
    SDL_GameControllerAddMappingsFromFile(mkxp_fs::getPathForAsset("gamecontrollerdb", "txt").c_str());
#else
    SDL_GameControllerAddMappingsFromRW(
        SDL_RWFromConstMem(mkxp_assets_gamecontrollerdb_txt, sizeof mkxp_assets_gamecontrollerdb_txt),
    1);
#endif
    
    SDL_JoystickUpdate();
    if (SDL_NumJoysticks() > 0 && SDL_IsGameController(0)) {
            ctrl = SDL_GameControllerOpen(0);
    }
    
    char buffer[128];
    
    char pendingTitle[128];
    bool havePendingTitle = false;
    
    bool resetting = false;
    
    int winW, winH;
    int i, rc;
    
    SDL_DisplayMode dm = {0};
    
    SDL_GetWindowSize(win, &winW, &winH);
    
    // Just in case it's started when the window is opened
    // for some dumb reason
    SDL_StopTextInput();
    
    textInputBuffer.clear();
#ifndef MKXPZ_BUILD_XCODE
    SettingsMenu *sMenu = 0;
#else
    // Will always be 0
    void *sMenu = 0;
#endif
    
    while (true)
    {
        if (!SDL_WaitEvent(&event))
        {
            Debug() << "EventThread: Event error";
            break;
        }
#ifndef MKXPZ_BUILD_XCODE
        if (sMenu && sMenu->onEvent(event))
        {
            if (sMenu->destroyReq())
            {
                delete sMenu;
                sMenu = 0;
                
                updateCursorState(cursorInWindow && windowFocused, gameScreen);
            }
            
            continue;
        }
#endif
        
        /* Preselect and discard unwanted events here */
        switch (event.type)
        {
            case SDL_MOUSEBUTTONDOWN :
            case SDL_MOUSEBUTTONUP :
            case SDL_MOUSEMOTION :
                if (event.button.which == SDL_TOUCH_MOUSEID)
                    continue;
                break;
                
            case SDL_FINGERDOWN :
            case SDL_FINGERUP :
            case SDL_FINGERMOTION :
                if (event.tfinger.fingerId >= MAX_FINGERS)
                    continue;
                break;
        }
        
        /* Now process the rest */
        switch (event.type)
        {
            case SDL_WINDOWEVENT :
                switch (event.window.event)
                {
                    case SDL_WINDOWEVENT_SIZE_CHANGED :
                        winW = event.window.data1;
                        winH = event.window.data2;
                        
                        int drwW, drwH;
                        SDL_GL_GetDrawableSize(win, &drwW, &drwH);
                        
                        windowSizeMsg.post(Vec2i(winW, winH));
                        drawableSizeMsg.post(Vec2i(drwW, drwH));
                        resetInputStates();
                        break;
                        
                    case SDL_WINDOWEVENT_ENTER :
                        cursorInWindow = true;
                        mouseState.inWindow = true;
                        updateCursorState(cursorInWindow && windowFocused && !sMenu, gameScreen);
                        
                        break;
                        
                    case SDL_WINDOWEVENT_LEAVE :
                        cursorInWindow = false;
                        mouseState.inWindow = false;
                        updateCursorState(cursorInWindow && windowFocused && !sMenu, gameScreen);
                        
                        break;
                        
                    case SDL_WINDOWEVENT_CLOSE :
                        terminate = true;
                        
                        break;
                        
                    case SDL_WINDOWEVENT_FOCUS_GAINED :
                        windowFocused = true;
                        updateCursorState(cursorInWindow && windowFocused && !sMenu, gameScreen);
                        
                        break;
                        
                    case SDL_WINDOWEVENT_FOCUS_LOST :
                        windowFocused = false;
                        updateCursorState(cursorInWindow && windowFocused && !sMenu, gameScreen);
                        resetInputStates();
                        
                        break;
                }
                break;
                
            case SDL_TEXTINPUT :
                lockText(true);
                if (textInputBuffer.size() < 512) {
                    textInputBuffer += event.text.text;
                }
                lockText(false);
                break;
                
            case SDL_QUIT :
                terminate = true;
                Debug() << "EventThread termination requested";
                
                break;
                
            case SDL_KEYDOWN :
                if (event.key.keysym.scancode == SDL_SCANCODE_RETURN &&
                    (event.key.keysym.mod & toggleFSMod))
                {
                    setFullscreen(win, !fullscreen);
                    if (!fullscreen && havePendingTitle)
                    {
                        SDL_SetWindowTitle(win, pendingTitle);
                        pendingTitle[0] = '\0';
                        havePendingTitle = false;
                    }
                    
                    break;
                }
                
#ifdef __SWITCH__
                /* The settings menu opens a second window, which the Switch
                 * cannot (crash): F1 always goes to the game. */
                if (false)
#else
                if (event.key.keysym.scancode == SDL_SCANCODE_F1 && rtData.config.enableSettings)
#endif
                {
                    // Do not open settings menu until initializing shared state.
                    // Opening before initializing shared state will crash (segmentation fault).
                    if (!shState)
                    {
                        break;
                    }

#ifndef MKXPZ_BUILD_XCODE
                    if (!sMenu)
                    {
                        sMenu = new SettingsMenu(rtData);
                        updateCursorState(false, gameScreen);
                    }
                    
                    sMenu->raise();
#else
                    openSettingsWindow();
#endif
                }
                
                if (event.key.keysym.scancode == SDL_SCANCODE_F2)
                {
                    if (!displayingFPS)
                    {
                        
                        fps.sendUpdates.set();
                        displayingFPS = true;
                    }
                    else
                    {
                        displayingFPS = false;
                        
                        if (!rtData.config.printFPS)
                            fps.sendUpdates.clear();
                        
                        if (fullscreen)
                        {
                            /* Prevent fullscreen flicker */
                            strncpy(pendingTitle, rtData.config.windowTitle.c_str(),
                                    sizeof(pendingTitle));
                            havePendingTitle = true;
                            
                            break;
                        }
                        
                        SDL_SetWindowTitle(win, rtData.config.windowTitle.c_str());
                    }
                    
                    break;
                }
                
                if (event.key.keysym.scancode == SDL_SCANCODE_F12)
                {
                    if (!rtData.config.enableReset)
                        break;
                    
                    if (resetting)
                        break;
#ifdef __SWITCH__
                    /* As Game.exe on Windows for Essentials games: start
                     * again in the same game (nx2_sd.h); in-process reset
                     * only when hbloader cannot. */
                    if (nx2_restart() == 0) {
                        resetting = true;
                        SDL_Event q;
                        SDL_zero(q);
                        q.type = SDL_QUIT;
                        SDL_PushEvent(&q);
                        break;
                    }
#endif
                    
                    resetting = true;
                    rtData.rqResetFinish.clear();
                    rtData.rqReset.set();
                    break;
                }
                
                keyStates[event.key.keysym.scancode] = true;
                break;
                
            case SDL_KEYUP :
                if (event.key.keysym.scancode == SDL_SCANCODE_F12)
                {
                    if (!rtData.config.enableReset)
                        break;
                    
                    resetting = false;
                    rtData.rqResetFinish.set();
                    break;
                }
                
                keyStates[event.key.keysym.scancode] = false;
                break;
                
            case SDL_CONTROLLERBUTTONDOWN:
#ifdef __SWITCH__
                if (nxBindEvent(false, event.cbutton.button, true, keyStates))
                    break;
#endif
                controllerState.buttons[event.cbutton.button] = true;
                break;
                
            case SDL_CONTROLLERBUTTONUP:
#ifdef __SWITCH__
                if (nxBindEvent(false, event.cbutton.button, false, keyStates))
                    break;
#endif
                controllerState.buttons[event.cbutton.button] = false;
                break;
                
            case SDL_CONTROLLERAXISMOTION:
#ifdef __SWITCH__
                if ((event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ||
                     event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) &&
                    nxBindEvent(true, event.caxis.axis, event.caxis.value > 16384, keyStates))
                    break;
#endif
                controllerState.axes[event.caxis.axis] = event.caxis.value;
                break;
                
            case SDL_CONTROLLERDEVICEADDED:
                if (event.cdevice.which > 0)
                    break;
                
                ctrl = SDL_GameControllerOpen(0);
                break;
                
            case SDL_CONTROLLERDEVICEREMOVED:
                resetInputStates();
                ctrl = 0;
                break;
                
            case SDL_MOUSEBUTTONDOWN :
                mouseState.buttons[event.button.button] = true;
                break;
                
            case SDL_MOUSEBUTTONUP :
                mouseState.buttons[event.button.button] = false;
                break;
                
            case SDL_MOUSEMOTION :
                mouseState.x = event.motion.x;
                mouseState.y = event.motion.y;
                cursorTimer();
                updateCursorState(cursorInWindow, gameScreen);
                break;
                
            case SDL_MOUSEWHEEL :
                /* Only consider vertical scrolling for now */
                SDL_AtomicAdd(&verticalScrollDistance, event.wheel.y);
                
            case SDL_FINGERDOWN :
                i = event.tfinger.fingerId;
                touchState.fingers[i].down = true;
                
            case SDL_FINGERMOTION :
                i = event.tfinger.fingerId;
                touchState.fingers[i].x = event.tfinger.x * winW;
                touchState.fingers[i].y = event.tfinger.y * winH;
                break;
                
            case SDL_FINGERUP :
                i = event.tfinger.fingerId;
                memset(&touchState.fingers[i], 0, sizeof(touchState.fingers[0]));
                break;
                
            default :
                /* Handle user events */
                switch(event.type - usrIdStart)
                {
                    case REQUEST_SETFULLSCREEN :
                        setFullscreen(win, static_cast<bool>(event.user.code));
                        break;
                        
                    case REQUEST_WINRESIZE :
#ifdef __SWITCH__
                        /* The window stays the size of the screen: the game's
                         * Graphics.resize_screen only changes its resolution,
                         * scaled into the window. Re-send the window size so
                         * Graphics recomputes that scaling. */
                        {
                            int drwW, drwH;
                            SDL_GetWindowSize(win, &winW, &winH);
                            SDL_GL_GetDrawableSize(win, &drwW, &drwH);
                            fprintf(stderr, "[nx] window resize request %dx%d: kept %dx%d\n",
                                    event.window.data1, event.window.data2, winW, winH);
                            windowSizeMsg.post(Vec2i(winW, winH));
                            drawableSizeMsg.post(Vec2i(drwW, drwH));
                        }
#else
                        SDL_SetWindowSize(win, event.window.data1, event.window.data2);
#endif
                        rtData.rqWindowAdjust.clear();
                        break;
                        
                    case REQUEST_WINREPOSITION :
                        SDL_SetWindowPosition(win, event.window.data1, event.window.data2);
                        rtData.rqWindowAdjust.clear();
                        break;
                        
                    case REQUEST_WINCENTER :
                        rc = SDL_GetDesktopDisplayMode(SDL_GetWindowDisplayIndex(win), &dm);
                        if (!rc)
                            SDL_SetWindowPosition(win,
                                                  (dm.w / 2) - (winW / 2),
                                                  (dm.h / 2) - (winH / 2));
                        rtData.rqWindowAdjust.clear();
                        break;
                        
                    case REQUEST_WINRENAME :
                        rtData.config.windowTitle = (const char*)event.user.data1;
                        SDL_SetWindowTitle(win, rtData.config.windowTitle.c_str());
                        break;
                        
                    case REQUEST_TEXTMODE :
                        if (event.user.code)
                        {
                            {
                                const SDL_Rect rect = {0, 0, 1, 1};
                                SDL_SetTextInputRect(&rect);
                            }
                            SDL_StartTextInput();
                            lockText(true);
                            textInputBuffer.clear();
                            lockText(false);
                        }
                        else
                        {
                            SDL_StopTextInput();
                            lockText(true);
                            textInputBuffer.clear();
                            lockText(false);
                        }
                        break;
                        
                    case REQUEST_MESSAGEBOX :
                    {
#ifndef __APPLE__
                        // Try to format the message with additional newlines
                        std::string message = copyWithNewlines((const char*) event.user.data1,
                                                               70);
                        SDL_ShowSimpleMessageBox(event.user.code,
                                                 rtData.config.windowTitle.c_str(),
                                                 message.c_str(), win);
#else
                        SDL_ShowSimpleMessageBox(event.user.code,
                                                 rtData.config.windowTitle.c_str(),
                                                 (const char*)event.user.data1, win);
#endif
                        free(event.user.data1);
                        msgBoxDone.set();
                        break;
                    }
                    case REQUEST_SETCURSORVISIBLE :
                        showCursor = event.user.code;
                        updateCursorState(cursorInWindow, gameScreen);
                        break;
                        
                    case REQUEST_SETTINGS :
#ifndef MKXPZ_BUILD_XCODE
                        if (!sMenu)
                        {
                            sMenu = new SettingsMenu(rtData);
                            updateCursorState(false, gameScreen);
                        }
                        
                        sMenu->raise();
#else
                        openSettingsWindow();
#endif
                        break;
                        
                    case UPDATE_FPS :
                        if (rtData.config.printFPS)
                            Debug() << "FPS:" << event.user.code;
                        
                        if (!fps.sendUpdates)
                            break;
                        
                        snprintf(buffer, sizeof(buffer), "%s - %d FPS",
                                 rtData.config.windowTitle.c_str(), event.user.code);
                        
                        /* Updating the window title in fullscreen
                         * mode seems to cause flickering */
                        if (fullscreen)
                        {
                            strncpy(pendingTitle, buffer, sizeof(pendingTitle));
                            havePendingTitle = true;
                            
                            break;
                        }
                        
                        SDL_SetWindowTitle(win, buffer);
                        break;
                        
                    case UPDATE_SCREEN_RECT :
                        gameScreen.x = event.user.windowID;
                        gameScreen.y = event.user.code;
                        gameScreen.w = reinterpret_cast<intptr_t>(event.user.data1);
                        gameScreen.h = reinterpret_cast<intptr_t>(event.user.data2);
                        updateCursorState(cursorInWindow, gameScreen);
                        
                        break;
                }
        }
        
        if (terminate)
            break;
    }
    
    /* Just in case */
    rtData.syncPoint.resumeThreads();
    
    if (SDL_GameControllerGetAttached(ctrl))
        SDL_GameControllerClose(ctrl);
    
#ifndef MKXPZ_BUILD_XCODE
    delete sMenu;
#endif
}

int EventThread::eventFilter(void *data, SDL_Event *event)
{
    RGSSThreadData &rtData = *static_cast<RGSSThreadData*>(data);
    
    switch (event->type)
    {
        case SDL_APP_WILLENTERBACKGROUND :
            Debug() << "SDL_APP_WILLENTERBACKGROUND";
            
            if (HAVE_ALC_DEVICE_PAUSE)
                alc.DevicePause(rtData.alcDev);
            
            rtData.syncPoint.haltThreads();
            
            return 0;
            
        case SDL_APP_DIDENTERBACKGROUND :
            Debug() << "SDL_APP_DIDENTERBACKGROUND";
            return 0;
            
        case SDL_APP_WILLENTERFOREGROUND :
            Debug() << "SDL_APP_WILLENTERFOREGROUND";
            return 0;
            
        case SDL_APP_DIDENTERFOREGROUND :
            Debug() << "SDL_APP_DIDENTERFOREGROUND";
            
            if (HAVE_ALC_DEVICE_PAUSE)
                alc.DeviceResume(rtData.alcDev);
            
            rtData.syncPoint.resumeThreads();
            
            return 0;
            
        case SDL_APP_TERMINATING :
            Debug() << "SDL_APP_TERMINATING";
            return 0;
            
        case SDL_APP_LOWMEMORY :
            Debug() << "SDL_APP_LOWMEMORY";
            return 0;
            
            //	case SDL_RENDER_TARGETS_RESET :
            //		Debug() << "****** SDL_RENDER_TARGETS_RESET";
            //		return 0;
            
            //	case SDL_RENDER_DEVICE_RESET :
            //		Debug() << "****** SDL_RENDER_DEVICE_RESET";
            //		return 0;
    }
    
    return 1;
}

void EventThread::cleanup()
{
    SDL_Event event;
    
    while (SDL_PollEvent(&event))
        if ((event.type - usrIdStart) == REQUEST_MESSAGEBOX)
            free(event.user.data1);
}

void EventThread::resetInputStates()
{
    memset(&keyStates, 0, sizeof(keyStates));
    memset(&controllerState, 0, sizeof(controllerState));
    memset(&mouseState.buttons, 0, sizeof(mouseState.buttons));
    memset(&touchState, 0, sizeof(touchState));
}

void EventThread::setFullscreen(SDL_Window *win, bool mode)
{
#ifdef __SWITCH__
    /* Always full screen on the console */
    (void)win;
    fullscreen = true;
    return;
#endif
    SDL_SetWindowFullscreen
    (win, mode ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    fullscreen = mode;
}

void EventThread::updateCursorState(bool inWindow,
                                    const SDL_Rect &screen)
{
    SDL_Point pos = { mouseState.x, mouseState.y };
    bool inScreen = inWindow && SDL_PointInRect(&pos, &screen);
    
    if (inScreen)
        SDL_ShowCursor(showCursor || hideCursorTimerID ? SDL_TRUE : SDL_FALSE);
    else
        SDL_ShowCursor(SDL_TRUE);
}

void EventThread::requestTerminate()
{
    SDL_Event event;
    event.type = SDL_QUIT;
    SDL_PushEvent(&event);
}

void EventThread::requestFullscreenMode(bool mode)
{
    if (mode == fullscreen)
        return;
    
    SDL_Event event;
    event.type = usrIdStart + REQUEST_SETFULLSCREEN;
    event.user.code = static_cast<Sint32>(mode);
    SDL_PushEvent(&event);
}

void EventThread::requestWindowResize(int width, int height)
{
    shState->rtData().rqWindowAdjust.set();
    SDL_Event event;
    event.type = usrIdStart + REQUEST_WINRESIZE;
    event.window.data1 = width;
    event.window.data2 = height;
    SDL_PushEvent(&event);
}

void EventThread::requestWindowReposition(int x, int y)
{
    shState->rtData().rqWindowAdjust.set();
    SDL_Event event;
    event.type = usrIdStart + REQUEST_WINREPOSITION;
    event.window.data1 = x;
    event.window.data2 = y;
    SDL_PushEvent(&event);
}

void EventThread::requestWindowCenter()
{
    shState->rtData().rqWindowAdjust.set();
    SDL_Event event;
    event.type = usrIdStart + REQUEST_WINCENTER;
    SDL_PushEvent(&event);
}

void EventThread::requestWindowRename(const char *title)
{
    SDL_Event event;
    event.type = usrIdStart + REQUEST_WINRENAME;
    event.user.data1 = (void*)title;
    SDL_PushEvent(&event);
}

void EventThread::requestShowCursor(bool mode)
{
    SDL_Event event;
    event.type = usrIdStart + REQUEST_SETCURSORVISIBLE;
    event.user.code = mode;
    SDL_PushEvent(&event);
}

void EventThread::requestTextInputMode(bool mode)
{
    SDL_Event event;
    event.type = usrIdStart + REQUEST_TEXTMODE;
    event.user.code = mode;
    SDL_PushEvent(&event);
}

void EventThread::requestSettingsMenu()
{
    SDL_Event event;
    event.type = usrIdStart + REQUEST_SETTINGS;
    SDL_PushEvent(&event);
}

void EventThread::showMessageBox(const char *body, int flags)
{
#ifdef __SWITCH__
    /* Message boxes (script errors included) also go to the SD card log. */
    fprintf(stderr, "[msgbox] %s\n", body);
#endif
    msgBoxDone.clear();
    
    // mkxp has already been asked to quit.
    // Don't break things if the window wants to close
    if (shState->rtData().rqTerm)
        return;
    
    SDL_Event event;
    event.user.code = flags;
    event.user.data1 = strdup(body);
    event.type = usrIdStart + REQUEST_MESSAGEBOX;
    SDL_PushEvent(&event);
    
    /* Keep repainting screen while box is open */
    try{
        shState->graphics().repaintWait(msgBoxDone);
    }catch(...){}
    /* Prevent endless loops */
    resetInputStates();
}

bool EventThread::getFullscreen() const
{
    return fullscreen;
}

bool EventThread::getShowCursor() const
{
    return showCursor;
}

bool EventThread::getControllerConnected() const
{
    return ctrl != 0;
}

SDL_GameController *EventThread::controller() const
{
    return ctrl;
}

void EventThread::notifyFrame()
{
#ifdef MKXPZ_BUILD_XCODE
    uint32_t frames = round(shState->graphics().averageFrameRate());
    updateTouchBarFPSDisplay(frames);
#endif
    if (!fps.sendUpdates)
        return;
    
    SDL_Event event;
#ifdef MKXPZ_BUILD_XCODE
    event.user.code = frames;
#else
    event.user.code = round(shState->graphics().averageFrameRate());
#endif
    event.user.type = usrIdStart + UPDATE_FPS;
    SDL_PushEvent(&event);
}

void EventThread::notifyGameScreenChange(const SDL_Rect &screen)
{
    /* We have to get a bit hacky here to fit the rectangle
     * data into the user event struct */
    SDL_Event event;
    event.type = usrIdStart + UPDATE_SCREEN_RECT;
    event.user.windowID = screen.x;
    event.user.code = screen.y;
    event.user.data1 = reinterpret_cast<void*>(screen.w);
    event.user.data2 = reinterpret_cast<void*>(screen.h);
    SDL_PushEvent(&event);
}

void EventThread::lockText(bool lock)
{
    lock ? SDL_LockMutex(textInputLock) : SDL_UnlockMutex(textInputLock);
}

void SyncPoint::haltThreads()
{
    if (mainSync.locked)
        return;
    
    /* Lock the reply sync first to avoid races */
    reply.lock();
    
    /* Lock main sync and sleep until RGSS thread
     * reports back */
    mainSync.lock();
    reply.waitForUnlock();
    
    /* Now that the RGSS thread is asleep, we can
     * safely put the other threads to sleep as well
     * without causing deadlocks */
    secondSync.lock();
}

void SyncPoint::resumeThreads()
{
    if (!mainSync.locked)
        return;
    
    mainSync.unlock(false);
    secondSync.unlock(true);
}

bool SyncPoint::mainSyncLocked()
{
    return mainSync.locked;
}

void SyncPoint::waitMainSync()
{
    reply.unlock(false);
    mainSync.waitForUnlock();
}

void SyncPoint::passSecondarySync()
{
    if (!secondSync.locked)
        return;
    
    secondSync.waitForUnlock();
}

SyncPoint::Util::Util()
{
    mut = SDL_CreateMutex();
    cond = SDL_CreateCond();
}

SyncPoint::Util::~Util()
{
    SDL_DestroyCond(cond);
    SDL_DestroyMutex(mut);
}

void SyncPoint::Util::lock()
{
    locked.set();
}

void SyncPoint::Util::unlock(bool multi)
{
    locked.clear();
    
    if (multi)
        SDL_CondBroadcast(cond);
    else
        SDL_CondSignal(cond);
}

void SyncPoint::Util::waitForUnlock()
{
    SDL_LockMutex(mut);
    
    while (locked)
        SDL_CondWait(cond, mut);
    
    SDL_UnlockMutex(mut);
}
