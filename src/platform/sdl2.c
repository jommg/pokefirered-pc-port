#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <SDL3/SDL.h>

#include "global.h"
#include "platform.h"
#include "gba/defines.h"
#include "gba/m4a_internal.h"
#include "cgb_audio.h"
#include "gba/flash_internal.h"
#include "platform/dma.h"
#include "platform/framedraw.h"

extern IntrFunc gIntrTable[];

SDL_Thread *mainLoopThread;
SDL_Window *sdlWindow;
SDL_Renderer *sdlRenderer;
SDL_Texture *sdlTexture;
SDL_Semaphore *vBlankSemaphore;
SDL_AtomicInt isFrameAvailable;
SDL_Gamepad *sdlGamepad = NULL;
bool speedUp = false;
unsigned int videoScale = 1;
bool videoScaleChanged = false;
bool isRunning = true;
bool paused = false;
double simTime = 0;
double lastGameTime = 0;
double curGameTime = 0;
double fixedTimestep = 1.0 / 60.0;
double timeScale = 1.0;
#define TIME_SPEED 3.0

static SDL_AudioStream *audioStream = NULL;
static SDL_AudioDeviceID audioDeviceID = 0;

extern void AgbMain(void);
extern void DoSoftReset(void);

int DoMain(void *param);
void ProcessEvents(void);
void VDraw(SDL_Texture *texture);

static void ReadSaveFile(char *path);
static void StoreSaveFile(char *path);



int main(int argc, char **argv)
{
#ifdef _WIN32
    AllocConsole();
    AttachConsole(GetCurrentProcessId());
    freopen("CON", "w", stdout);
#endif

    ReadSaveFile("pokefirered.sav");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD))
    {
        SDL_Log("SDL could not initialize! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }

    sdlWindow = SDL_CreateWindow("pokefirered", 0, 0, SDL_WINDOW_FULLSCREEN);
    if (sdlWindow == NULL)
    {
        printf("Window could not be created! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }

    sdlRenderer = SDL_CreateRenderer(sdlWindow, NULL);
    if (sdlRenderer == NULL)
    {
        SDL_Log("Renderer could not be created! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }
    if (!SDL_SetRenderVSync(sdlRenderer, 1))
        SDL_Log("VSync no disponible: %s", SDL_GetError());

    SDL_SetRenderDrawColor(sdlRenderer, 0, 0, 0, 255);
    SDL_RenderClear(sdlRenderer);
    SDL_SetRenderLogicalPresentation(sdlRenderer,
                                     DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                     SDL_LOGICAL_PRESENTATION_DISABLED);

    /* SDL3: ABGR1555 can be remapped differently per-driver (causes the shear
       / colour-shift on camera scroll).  Use XRGB8888 and expand in VDraw. */
    sdlTexture = SDL_CreateTexture(sdlRenderer,
                                   SDL_PIXELFORMAT_XRGB8888,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   DISPLAY_WIDTH, DISPLAY_HEIGHT);
    if (sdlTexture == NULL)
    {
        SDL_Log("Texture could not be created! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetTextureScaleMode(sdlTexture, SDL_SCALEMODE_NEAREST);

    simTime = curGameTime = lastGameTime = (double)SDL_GetPerformanceCounter();

    isFrameAvailable.value = 0;
    /* SDL3: SDL_CreateSemaphore signature unchanged */
    vBlankSemaphore = SDL_CreateSemaphore(0);

    /* SDL3 audio: open a device, create a stream, bind it */
    SDL_AudioSpec want;
    SDL_zero(want);
    want.freq     = 42048;
    want.format   = SDL_AUDIO_F32;      /* SDL3: AUDIO_F32 → SDL_AUDIO_F32 */
    want.channels = 2;

    cgb_audio_init(want.freq);

    audioDeviceID = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want);
    if (audioDeviceID == 0)
    {
        SDL_Log("Failed to open audio: %s", SDL_GetError());
    }
    else
    {
        audioStream = SDL_CreateAudioStream(&want, &want);
        if (!audioStream || !SDL_BindAudioStream(audioDeviceID, audioStream))
            SDL_Log("Failed to bind audio stream: %s", SDL_GetError());
        /* SDL3: audio starts unpaused on a new device — resume explicitly */
        SDL_ResumeAudioDevice(audioDeviceID);
    }

    VDraw(sdlTexture);
    mainLoopThread = SDL_CreateThread(DoMain, "AgbMain", NULL);

    double accumulator = 0.0;
    double fpsTimer = 0;
    int frameCount = 0;
    while (isRunning)
    {
        ProcessEvents();

        if (!paused)
        {
            curGameTime = (double)SDL_GetPerformanceCounter();
            double deltaTime = (curGameTime - lastGameTime) / (double)SDL_GetPerformanceFrequency();
            lastGameTime = curGameTime;

            fpsTimer += deltaTime;
            frameCount++;
            if (fpsTimer >= 1.0)
            {
                char title[64];
                snprintf(title, sizeof(title), "pokefirered | FPS: %.2f", (double)frameCount / fpsTimer);
                SDL_SetWindowTitle(sdlWindow, title);
                fpsTimer   = 0;
                frameCount = 0;
            }

            {
                double dt = fixedTimestep / timeScale;
                if (deltaTime > dt * 10) deltaTime = dt;
                accumulator += deltaTime;

                bool rendered = false;
                while (accumulator >= dt)
                {
                    if (SDL_GetAtomicInt(&isFrameAvailable))
                    {
                        SDL_SetAtomicInt(&isFrameAvailable, 0);

                        REG_DISPSTAT |= INTR_FLAG_VBLANK;
                        RunDMAs(DMA_HBLANK);
                        if (REG_DISPSTAT & DISPSTAT_VBLANK_INTR)
                            gIntrTable[4]();
                        REG_DISPSTAT &= ~INTR_FLAG_VBLANK;

                        SDL_SignalSemaphore(vBlankSemaphore);
                        accumulator -= dt;
                        rendered = true;
                    }
                    else break; 
                }
                if (rendered)
                    VDraw(sdlTexture);
            }

            SDL_RenderClear(sdlRenderer);
            {
                int ww, wh;
                SDL_GetWindowSize(sdlWindow, &ww, &wh);
                int scale = ww / DISPLAY_WIDTH;
                if (wh / DISPLAY_HEIGHT < scale) scale = wh / DISPLAY_HEIGHT;
                if (scale < 1) scale = 1;
                SDL_FRect dst;
                dst.w = (float)(DISPLAY_WIDTH  * scale);
                dst.h = (float)(DISPLAY_HEIGHT * scale);
                dst.x = (float)((ww - (int)dst.w) / 2);
                dst.y = (float)((wh - (int)dst.h) / 2);
                SDL_RenderTexture(sdlRenderer, sdlTexture, NULL, &dst);
            }
        }

        if (videoScaleChanged)
        {
            SDL_SetWindowSize(sdlWindow, DISPLAY_WIDTH * videoScale, DISPLAY_HEIGHT * videoScale);
            videoScaleChanged = false;
        }

        SDL_RenderPresent(sdlRenderer);

        if (speedUp)
        {
            double targetFrameTime = fixedTimestep / timeScale; /* ej: x2 → 8.3ms */
            double elapsed = (SDL_GetPerformanceCounter() - (Uint64)curGameTime)
                             / (double)SDL_GetPerformanceFrequency();
            double sleepSecs = targetFrameTime - elapsed;
            if (sleepSecs > 0.001)
                SDL_DelayNS((Uint64)(sleepSecs * 1e9));
        }
    }

    SDL_DestroyWindow(sdlWindow);
    SDL_Quit();
    return 0;
}

static void ReadSaveFile(char *path)
{
    FILE *savefile = fopen(path, "r+b");
    if (savefile == NULL)
        savefile = fopen(path, "w+b");

    fseek(savefile, 0, SEEK_END);
    int fileSize = ftell(savefile);
    fseek(savefile, 0, SEEK_SET);

    int bytesToRead = (fileSize < (int)sizeof(FLASH_BASE)) ? fileSize : (int)sizeof(FLASH_BASE);
    int bytesRead   = fread(FLASH_BASE, 1, bytesToRead, savefile);

    for (int i = bytesRead; i < (int)sizeof(FLASH_BASE); i++)
        FLASH_BASE[i] = 0xFF;

    fclose(savefile);
}

static void StoreSaveFile(char *path)
{
    FILE *savefile = fopen(path, "r+b");
    if (savefile != NULL)
    {
        fseek(savefile, 0, SEEK_SET);
        fwrite(FLASH_BASE, 1, sizeof(FLASH_BASE), savefile);
        fclose(savefile);
    }
    else
    {
        SDL_Log("Error opening save file for writing.\n");
    }
}

void Platform_StoreSaveFile(void)
{
    StoreSaveFile("pokefirered.sav");
}

void Platform_ReadFlash(u16 sectorNum, u32 offset, u8 *dest, u32 size)
{
    FILE *savefile = fopen("pokefirered.sav", "r+b");
    if (savefile == NULL) 
    {
        SDL_Log("Error opening save file.\n");
        return;
    }
    if (fseek(savefile, (sectorNum << gFlash->sector.shift) + offset, SEEK_SET)) 
    { 
        fclose(savefile);
        return;
    }
    if (fread(dest, 1, size, savefile) != size)
    {
        fclose(savefile);
        return;
    }
    fclose(savefile);
}

void Platform_QueueAudio(float *audioBuffer, s32 samplesPerFrame)
{
    if (audioStream)
        SDL_PutAudioStreamData(audioStream, audioBuffer, samplesPerFrame);
}


// Key mappings
#define KEY_A_BUTTON      SDLK_Z
#define KEY_B_BUTTON      SDLK_X
#define KEY_START_BUTTON  SDLK_RETURN
#define KEY_SELECT_BUTTON SDLK_BACKSLASH
#define KEY_L_BUTTON      SDLK_A
#define KEY_R_BUTTON      SDLK_S
#define KEY_DPAD_UP       SDLK_UP
#define KEY_DPAD_DOWN     SDLK_DOWN
#define KEY_DPAD_LEFT     SDLK_LEFT
#define KEY_DPAD_RIGHT    SDLK_RIGHT

#define HANDLE_KEYUP(key) \
case KEY_##key:  keys &= ~key; break;

#define HANDLE_KEYDOWN(key) \
case KEY_##key:  keys |= key; break;

static u16 keys;

void ProcessEvents(void)
{
    SDL_Event event;

    while (SDL_PollEvent(&event))
    {
        switch (event.type)
        {
        case SDL_EVENT_QUIT:
            isRunning = false;
            break;
        case SDL_EVENT_KEY_UP: 
            switch (event.key.key)
            {
            HANDLE_KEYUP(A_BUTTON)
            HANDLE_KEYUP(B_BUTTON)
            HANDLE_KEYUP(START_BUTTON)
            HANDLE_KEYUP(SELECT_BUTTON)
            HANDLE_KEYUP(L_BUTTON)
            HANDLE_KEYUP(R_BUTTON)
            HANDLE_KEYUP(DPAD_UP)
            HANDLE_KEYUP(DPAD_DOWN)
            HANDLE_KEYUP(DPAD_LEFT)
            HANDLE_KEYUP(DPAD_RIGHT)
            case SDLK_SPACE:
                if (speedUp)
                {
                    speedUp   = false;
                    timeScale = 1.0;
                    SDL_SetRenderVSync(sdlRenderer, 1);
                    if (audioStream) SDL_ClearAudioStream(audioStream);
                    if (audioDeviceID) SDL_ResumeAudioDevice(audioDeviceID);
                }
                break;
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            switch (event.key.key)
            {
            HANDLE_KEYDOWN(A_BUTTON)
            HANDLE_KEYDOWN(B_BUTTON)
            HANDLE_KEYDOWN(START_BUTTON)
            HANDLE_KEYDOWN(SELECT_BUTTON)
            HANDLE_KEYDOWN(L_BUTTON)
            HANDLE_KEYDOWN(R_BUTTON)
            HANDLE_KEYDOWN(DPAD_UP)
            HANDLE_KEYDOWN(DPAD_DOWN)
            HANDLE_KEYDOWN(DPAD_LEFT)
            HANDLE_KEYDOWN(DPAD_RIGHT)
            case SDLK_R:
                if (event.key.mod & (SDL_KMOD_LCTRL | SDL_KMOD_RCTRL))
                    DoSoftReset();
                break;
            case SDLK_P:
                if (event.key.mod & (SDL_KMOD_LCTRL | SDL_KMOD_RCTRL))
                    paused = !paused;
                break;
            case SDLK_SPACE:
                if (!speedUp)
                {
                    speedUp   = true;
                    timeScale = TIME_SPEED;
                    SDL_SetRenderVSync(sdlRenderer, 0);
                    if (audioDeviceID) SDL_PauseAudioDevice(audioDeviceID);
                }
                break;
            }
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (!sdlGamepad)
            {
                sdlGamepad = SDL_OpenGamepad(event.gdevice.which);
                if (sdlGamepad)
                    SDL_Log("Gamepad conectado: %s", SDL_GetGamepadName(sdlGamepad));
            }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (sdlGamepad &&
                SDL_GetGamepadID(sdlGamepad) == event.gdevice.which)
            {
                SDL_CloseGamepad(sdlGamepad);
                sdlGamepad = NULL;
                SDL_Log("Gamepad desconectado");
            }
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:   /* SDL3: SDL_WINDOWEVENT_SIZE_CHANGED → SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED */
        {
            unsigned int w = (unsigned int)event.window.data1;
            unsigned int h = (unsigned int)event.window.data2;

            videoScale = 0;
            if (w / DISPLAY_WIDTH > videoScale)  videoScale = w / DISPLAY_WIDTH;
            if (h / DISPLAY_HEIGHT > videoScale)  videoScale = h / DISPLAY_HEIGHT;
            if (videoScale < 1)                   videoScale = 1;

            videoScaleChanged = true;
            break;
        }
        }
    }
}

#define STICK_THRESHOLD 16384  /* ~50% de SDL_JOYSTICK_AXIS_MAX (32767) */

u16 GetGamepadKeys(void)
{
    if (!sdlGamepad) return 0;

    u16 gkeys = 0;

    /* Botones digitales — SDL_Gamepad usa nombres semánticos independientes
       del fabricante, así funciona con Xbox, PS, Switch, etc.            */
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_SOUTH))         gkeys |= A_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_EAST))          gkeys |= B_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_START))         gkeys |= START_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_BACK))          gkeys |= SELECT_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) gkeys |= L_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))gkeys |= R_BUTTON;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_DPAD_UP))       gkeys |= DPAD_UP;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN))     gkeys |= DPAD_DOWN;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))     gkeys |= DPAD_LEFT;
    if (SDL_GetGamepadButton(sdlGamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))    gkeys |= DPAD_RIGHT;

    /* Stick analógico izquierdo como D-pad */
    Sint16 lx = SDL_GetGamepadAxis(sdlGamepad, SDL_GAMEPAD_AXIS_LEFTX);
    Sint16 ly = SDL_GetGamepadAxis(sdlGamepad, SDL_GAMEPAD_AXIS_LEFTY);
    if (lx < -STICK_THRESHOLD) gkeys |= DPAD_LEFT;
    if (lx >  STICK_THRESHOLD) gkeys |= DPAD_RIGHT;
    if (ly < -STICK_THRESHOLD) gkeys |= DPAD_UP;
    if (ly >  STICK_THRESHOLD) gkeys |= DPAD_DOWN;

    /* Trigger derecho → speedup (igual que antes con XInput) */
    Sint16 rt = SDL_GetGamepadAxis(sdlGamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    double oldTimeScale = timeScale;
    timeScale = (rt > 0x4000 || speedUp) ? TIME_SPEED : 1.0;
    if (oldTimeScale != timeScale)
    {
        if (timeScale > 1.0)
        {
            SDL_SetRenderVSync(sdlRenderer, 0);
            SDL_PauseAudioDevice(audioDeviceID);
        }
        else
        {
            SDL_SetRenderVSync(sdlRenderer, 1);
            if (audioStream) SDL_ClearAudioStream(audioStream);
            SDL_ResumeAudioDevice(audioDeviceID);
        }
    }

    return gkeys;
}

u16 Platform_GetKeyInput(void)
{
    u16 gamepadKeys = GetGamepadKeys();
    return (gamepadKeys != 0) ? gamepadKeys : keys;
}

void VDraw(SDL_Texture *texture)
{
    /* DrawFrame produce píxeles GBA BGR555 (15-bit, little-endian u16).
       La textura ahora es XRGB8888, así que expandimos cada píxel.
       Esto elimina la distorsión que causaba ABGR1555 en SDL3:
         bits 4-0  → R  (5 bits → 8 bits: << 3)
         bits 9-5  → G  (5 bits → 8 bits: << 3)
         bits 14-10→ B  (5 bits → 8 bits: << 3)           */
    static uint16_t src[DISPLAY_WIDTH * DISPLAY_HEIGHT];
    static uint32_t dst[DISPLAY_WIDTH * DISPLAY_HEIGHT];

    memset(src, 0, sizeof(src));
    DrawFrame(src);

    for (int i = 0; i < DISPLAY_WIDTH * DISPLAY_HEIGHT; i++)
    {
        uint16_t px = src[i];
        uint8_t  r  = (px & 0x001F) << 3;
        uint8_t  g  = (px & 0x03E0) >> 2;
        uint8_t  b  = (px & 0x7C00) >> 7;
        dst[i] = (uint32_t)((r << 16) | (g << 8) | b);
    }

    SDL_UpdateTexture(texture, NULL, dst, DISPLAY_WIDTH * sizeof(uint32_t));
    REG_VCOUNT = 161;
}

int DoMain(void *data)
{
    AgbMain();
    return 0; /* SDL3 thread functions must return int */
}

void VBlankIntrWait(void)
{
    SDL_SetAtomicInt(&isFrameAvailable, 1);
    SDL_WaitSemaphore(vBlankSemaphore);
}