#include "dualsense.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#define POLL_NS        SDL_MS_TO_NS(2)
#define RUMBLE_MS      10000        /* SDL stops the motors after this long */
#define RUMBLE_AGAIN   5000

typedef struct {
    /* the thread's own */
    SDL_Gamepad   *pad;
    SDL_JoystickID id;
    char           serial[64];      /* kept after it leaves, to know it again */
    uint16_t       sent_left, sent_right;
    uint64_t       sent_at;
    /* shared, under s_lock */
    int            here;
    InputRaw       raw;
    uint16_t       left, right;
} Slot;

static Slot           s_slot[DUALSENSE_MAX];
static SDL_SpinLock   s_lock;
static SDL_Thread    *s_thread;
static SDL_AtomicInt  s_quit;

static int is_dualsense(SDL_JoystickID id)
{
    Uint16 product = SDL_GetGamepadProductForID(id);
    return SDL_GetGamepadVendorForID(id) == 0x054C && (product == 0x0CE6 || product == 0x0DF2);
}

static void read_pad(SDL_Gamepad *pad, InputRaw *out)
{
    static const struct { SDL_GamepadButton button; int src; } map[] = {
        { SDL_GAMEPAD_BUTTON_SOUTH, INPUT_SRC_SOUTH }, { SDL_GAMEPAD_BUTTON_EAST, INPUT_SRC_EAST },
        { SDL_GAMEPAD_BUTTON_WEST, INPUT_SRC_WEST }, { SDL_GAMEPAD_BUTTON_NORTH, INPUT_SRC_NORTH },
        { SDL_GAMEPAD_BUTTON_BACK, INPUT_SRC_BACK }, { SDL_GAMEPAD_BUTTON_START, INPUT_SRC_START },
        { SDL_GAMEPAD_BUTTON_GUIDE, INPUT_SRC_GUIDE },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK, INPUT_SRC_LEFT_STICK_CLICK },
        { SDL_GAMEPAD_BUTTON_RIGHT_STICK, INPUT_SRC_RIGHT_STICK_CLICK },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, INPUT_SRC_LEFT_SHOULDER },
        { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, INPUT_SRC_RIGHT_SHOULDER },
        { SDL_GAMEPAD_BUTTON_DPAD_UP, INPUT_SRC_DPAD_UP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, INPUT_SRC_DPAD_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, INPUT_SRC_DPAD_LEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, INPUT_SRC_DPAD_RIGHT },
        { SDL_GAMEPAD_BUTTON_MISC1, INPUT_SRC_MISC1 }, { SDL_GAMEPAD_BUTTON_TOUCHPAD, INPUT_SRC_TOUCHPAD },
        { SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, INPUT_SRC_PADDLE1 }, { SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, INPUT_SRC_PADDLE2 },
        { SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, INPUT_SRC_PADDLE3 }, { SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, INPUT_SRC_PADDLE4 },
    };
    size_t i;

    memset(out, 0, sizeof *out);
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (SDL_GetGamepadButton(pad, map[i].button))
            out->src[map[i].src] = 32767;
    out->src[INPUT_SRC_LEFT_TRIGGER] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    out->src[INPUT_SRC_RIGHT_TRIGGER] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    out->lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    out->rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
    /* SDL's sticks count downwards. ~y is -y - 1, which cannot overflow. */
    out->ly = (int16_t)~SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    out->ry = (int16_t)~SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY);
}

static void open_new(void)
{
    int n = 0, i, k;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);

    for (i = 0; ids && i < n; i++) {
        SDL_Gamepad *pad;
        const char *serial;
        int slot = -1;

        for (k = 0; k < DUALSENSE_MAX; k++)
            if (s_slot[k].pad && s_slot[k].id == ids[i])
                break;
        if (k < DUALSENSE_MAX || !is_dualsense(ids[i]))
            continue;
        for (k = 0; k < DUALSENSE_MAX && s_slot[k].pad; k++)
            ;
        if (k == DUALSENSE_MAX)
            break;
        pad = SDL_OpenGamepad(ids[i]);
        if (!pad)
            continue;
        serial = SDL_GetGamepadSerial(pad);
        if (!serial)
            serial = "";
        /* Its old slot, else one nobody has used, else any. */
        for (k = 0; k < DUALSENSE_MAX && slot < 0; k++)
            if (!s_slot[k].pad && serial[0] && !strcmp(s_slot[k].serial, serial))
                slot = k;
        for (k = 0; k < DUALSENSE_MAX && slot < 0; k++)
            if (!s_slot[k].pad && !s_slot[k].serial[0])
                slot = k;
        for (k = 0; k < DUALSENSE_MAX && slot < 0; k++)
            if (!s_slot[k].pad)
                slot = k;
        s_slot[slot].pad = pad;
        s_slot[slot].id = ids[i];
        SDL_strlcpy(s_slot[slot].serial, serial, sizeof s_slot[slot].serial);
        s_slot[slot].sent_left = s_slot[slot].sent_right = 0;
        fprintf(stderr, "[INPUT] DualSense found (%s)\n",
                SDL_GetGamepadConnectionState(pad) == SDL_JOYSTICK_CONNECTION_WIRELESS ? "Bluetooth" : "USB");
    }
    SDL_free(ids);
}

static void update(Slot *s)
{
    InputRaw raw;
    uint16_t left, right;
    uint64_t now = SDL_GetTicks();

    if (!SDL_GamepadConnected(s->pad)) {
        SDL_CloseGamepad(s->pad);
        s->pad = NULL;
        SDL_LockSpinlock(&s_lock);
        s->here = 0;
        s->left = s->right = 0;
        SDL_UnlockSpinlock(&s_lock);
        return;
    }
    read_pad(s->pad, &raw);
    SDL_LockSpinlock(&s_lock);
    s->here = 1;
    s->raw = raw;
    left = s->left;
    right = s->right;
    SDL_UnlockSpinlock(&s_lock);
    if (left != s->sent_left || right != s->sent_right || ((left || right) && now - s->sent_at >= RUMBLE_AGAIN)) {
        SDL_RumbleGamepad(s->pad, left, right, RUMBLE_MS);
        s->sent_left = left;
        s->sent_right = right;
        s->sent_at = now;
    }
}

static int SDLCALL run(void *unused)
{
    int i;

    (void)unused;
    /* Only SDL's own PlayStation 5 driver: XInput controllers are not ours. */
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "[INPUT] no DualSense support: %s\n", SDL_GetError());
        return 1;
    }
    while (!SDL_GetAtomicInt(&s_quit)) {
        SDL_UpdateGamepads();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);      /* nobody reads them */
        open_new();
        for (i = 0; i < DUALSENSE_MAX; i++)
            if (s_slot[i].pad)
                update(&s_slot[i]);
        SDL_DelayNS(POLL_NS);
    }
    for (i = 0; i < DUALSENSE_MAX; i++)
        if (s_slot[i].pad) {
            SDL_RumbleGamepad(s_slot[i].pad, 0, 0, 0);
            SDL_CloseGamepad(s_slot[i].pad);
        }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    return 0;
}

void dualsense_start(void)
{
    if (s_thread)
        return;
    memset(s_slot, 0, sizeof s_slot);
    SDL_SetAtomicInt(&s_quit, 0);
    s_thread = SDL_CreateThread(run, "DualSense", NULL);
    if (!s_thread)
        fprintf(stderr, "[INPUT] no DualSense support: %s\n", SDL_GetError());
}

void dualsense_stop(void)
{
    if (!s_thread)
        return;
    SDL_SetAtomicInt(&s_quit, 1);
    SDL_WaitThread(s_thread, NULL);
    s_thread = NULL;
    memset(s_slot, 0, sizeof s_slot);
}

int dualsense_get(int slot, InputRaw *out)
{
    int here;
    if (slot < 0 || slot >= DUALSENSE_MAX)
        return 1;
    SDL_LockSpinlock(&s_lock);
    here = s_slot[slot].here;
    if (here)
        *out = s_slot[slot].raw;
    SDL_UnlockSpinlock(&s_lock);
    return !here;
}

int dualsense_set(int slot, uint16_t left, uint16_t right)
{
    int here;
    if (slot < 0 || slot >= DUALSENSE_MAX)
        return 1;
    SDL_LockSpinlock(&s_lock);
    here = s_slot[slot].here;
    if (here) {
        s_slot[slot].left = left;
        s_slot[slot].right = right;
    }
    SDL_UnlockSpinlock(&s_lock);
    return !here;
}
