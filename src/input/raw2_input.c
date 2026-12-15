#include "raw2_input.h"
#include "dualsense.h"

#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PADS XBOX_MAX_CONTROLLERS
#define XINPUT_PADS 4           /* 0 to 3 are XInput, the rest DualSense */
#define CONTROLLERS RAW2_CONTROLLERS
#define RETRY_MS 1000           /* asking XInput about an absent pad is slow */

static Raw2InputSettings s_set;
static int      s_configured;
static int      s_port_of[CONTROLLERS];      /* port each controller is on, -1 none */
static int      s_old_port[CONTROLLERS];     /* port it had last, -1 never */
static uint64_t s_retry[CONTROLLERS];        /* when to ask about an absent one again */
static InputRaw s_raw[CONTROLLERS];
static DWORD    s_packet;
static SRWLOCK  s_lock = SRWLOCK_INIT;

/* ---- XInput --------------------------------------------------------------- */

static int xinput_get(int index, InputRaw *out)
{
    static const struct { WORD bit; int src; } map[] = {
        { XINPUT_GAMEPAD_A, INPUT_SRC_SOUTH }, { XINPUT_GAMEPAD_B, INPUT_SRC_EAST },
        { XINPUT_GAMEPAD_X, INPUT_SRC_WEST }, { XINPUT_GAMEPAD_Y, INPUT_SRC_NORTH },
        { XINPUT_GAMEPAD_BACK, INPUT_SRC_BACK }, { XINPUT_GAMEPAD_START, INPUT_SRC_START },
        { XINPUT_GAMEPAD_LEFT_THUMB, INPUT_SRC_LEFT_STICK_CLICK },
        { XINPUT_GAMEPAD_RIGHT_THUMB, INPUT_SRC_RIGHT_STICK_CLICK },
        { XINPUT_GAMEPAD_LEFT_SHOULDER, INPUT_SRC_LEFT_SHOULDER },
        { XINPUT_GAMEPAD_RIGHT_SHOULDER, INPUT_SRC_RIGHT_SHOULDER },
        { XINPUT_GAMEPAD_DPAD_UP, INPUT_SRC_DPAD_UP }, { XINPUT_GAMEPAD_DPAD_DOWN, INPUT_SRC_DPAD_DOWN },
        { XINPUT_GAMEPAD_DPAD_LEFT, INPUT_SRC_DPAD_LEFT }, { XINPUT_GAMEPAD_DPAD_RIGHT, INPUT_SRC_DPAD_RIGHT },
    };
    XINPUT_STATE st;
    size_t i;

    if (XInputGetState((DWORD)index, &st) != ERROR_SUCCESS)
        return 1;
    memset(out, 0, sizeof *out);
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (st.Gamepad.wButtons & map[i].bit)
            out->src[map[i].src] = 32767;
    out->src[INPUT_SRC_LEFT_TRIGGER] = (int16_t)(st.Gamepad.bLeftTrigger * 32767 / 255);
    out->src[INPUT_SRC_RIGHT_TRIGGER] = (int16_t)(st.Gamepad.bRightTrigger * 32767 / 255);
    out->lx = st.Gamepad.sThumbLX; out->ly = st.Gamepad.sThumbLY;
    out->rx = st.Gamepad.sThumbRX; out->ry = st.Gamepad.sThumbRY;
    return 0;
}

static int xinput_set(int index, uint16_t left, uint16_t right)
{
    XINPUT_VIBRATION v;
    v.wLeftMotorSpeed = left;
    v.wRightMotorSpeed = right;
    return XInputSetState((DWORD)index, &v) != ERROR_SUCCESS;
}

static uint64_t tick_ms(void) { return GetTickCount64(); }

static int real_get(int i, InputRaw *out)
{
    return i < XINPUT_PADS ? xinput_get(i, out) : dualsense_get(i - XINPUT_PADS, out);
}

static int real_set(int i, uint16_t left, uint16_t right)
{
    return i < XINPUT_PADS ? xinput_set(i, left, right) : dualsense_set(i - XINPUT_PADS, left, right);
}

static const Raw2PadSource k_real = { real_get, real_set, tick_ms };
static Raw2PadSource s_src = { real_get, real_set, tick_ms };

const char *raw2_input_controller_name(int i, char *buf, int size)
{
    if (i < XINPUT_PADS)
        snprintf(buf, (size_t)size, "controller %d", i + 1);
    else
        snprintf(buf, (size_t)size, "DualSense %d", i - XINPUT_PADS + 1);
    return buf;
}

/* A stick pushed one way can stand in for a button. */
static void fill_stick_directions(InputRaw *r)
{
    static const int first[2] = { INPUT_SRC_LSTICK_UP, INPUT_SRC_RSTICK_UP };
    int i;
    for (i = 0; i < 2; i++) {
        int x = i ? r->rx : r->lx, y = i ? r->ry : r->ly, *v, d[4];
        int k;
        d[0] = y; d[1] = -y; d[2] = -x; d[3] = x;      /* up down left right */
        for (k = 0, v = d; k < 4; k++, v++)
            r->src[first[i] + k] = (int16_t)(*v < 0 ? 0 : *v > 32767 ? 32767 : *v);
    }
}

/* ---- settings --------------------------------------------------------------- */

void raw2_input_defaults(Raw2InputSettings *s)
{
    memset(s, 0, sizeof *s);
    s->keyboard = 1;
    s->ports = PADS;
    s->dualsense = 1;
    s->rumble = 100;
    xbox_InputKeyboardBindings(&s->keys);
    xbox_InputMap_PadMapDefaults(&s->pad);
    /* The title has a deadzone of its own; this only hides a drifting stick. */
    s->pad.deadzone_left = s->pad.deadzone_right = 8;
}

static int read_text(const char *ini, const char *section, const char *key, char *buf, int size)
{
    GetPrivateProfileStringA(section, key, "\x01", buf, (DWORD)size, ini);
    return buf[0] != 1;
}

static int read_int(const char *ini, const char *section, const char *key, int lo, int hi, int keep)
{
    char b[32], *end;
    long v;
    if (!read_text(ini, section, key, b, sizeof b))
        return keep;
    v = strtol(b, &end, 10);
    if (end == b || *end)
        return keep;
    return v < lo ? lo : v > hi ? hi : (int)v;
}

static const char *const k_sticks[] = { "left", "right", "none" };

static uint8_t read_stick(const char *ini, const char *key, uint8_t keep)
{
    char b[32];
    int i;
    if (read_text(ini, "controller", key, b, sizeof b))
        for (i = 0; i < 3; i++)
            if (!_stricmp(b, k_sticks[i]))
                return (uint8_t)i;
    return keep;
}

void raw2_input_load(Raw2InputSettings *s, const char *ini)
{
    char b[256];
    int i;

    s->keyboard = read_int(ini, "controls", "keyboard", 0, 1, s->keyboard);
    s->keyboard_own_port = read_int(ini, "controls", "keyboard_own_port", 0, 1, s->keyboard_own_port);
    s->ports = read_int(ini, "controls", "controllers", 1, PADS, s->ports);
    s->dualsense = read_int(ini, "controls", "dualsense", 0, 1, s->dualsense);
    s->rumble = read_int(ini, "controls", "rumble", 0, 100, s->rumble);
    for (i = 0; i < INPUT_CONTROL_COUNT; i++)
        if (read_text(ini, "keyboard", xbox_InputMap_ControlName(i), b, sizeof b)) {
            InputBindings t = s->keys;
            if (xbox_InputMap_BindingsParse(&t, i, b) != 0)
                fprintf(stderr, "[INPUT] raw2.ini [keyboard] %s: unknown key in \"%s\"\n",
                        xbox_InputMap_ControlName(i), b);
            /* Only typos: better the old key than none at all. */
            if (t.count[i] || !b[0] || !_stricmp(b, "none"))
                s->keys = t;
        }
    for (i = 0; i < INPUT_PAD_CONTROL_COUNT; i++)
        if (read_text(ini, "controller", xbox_InputMap_ControlName(i), b, sizeof b)) {
            int src = xbox_InputMap_SourceFromName(b);
            if (src >= 0)
                s->pad.source[i] = (uint8_t)src;
            else
                fprintf(stderr, "[INPUT] raw2.ini [controller] %s: unknown button \"%s\"\n",
                        xbox_InputMap_ControlName(i), b);
        }
    s->pad.left_stick = read_stick(ini, "left_stick", s->pad.left_stick);
    s->pad.right_stick = read_stick(ini, "right_stick", s->pad.right_stick);
    s->pad.deadzone_left = (uint8_t)read_int(ini, "controller", "left_deadzone", 0, 95, s->pad.deadzone_left);
    s->pad.deadzone_right = (uint8_t)read_int(ini, "controller", "right_deadzone", 0, 95, s->pad.deadzone_right);
    s->pad.trigger_threshold = (uint8_t)read_int(ini, "controller", "trigger_deadzone", 0, 95, s->pad.trigger_threshold);
}

static int has_section(const char *ini, const char *name)
{
    char b[8];
    return GetPrivateProfileSectionA(name, b, sizeof b, ini) != 0;
}

int raw2_input_write_missing(const Raw2InputSettings *s, const char *ini)
{
    int controls = has_section(ini, "controls"), keys = has_section(ini, "keyboard");
    int pad = has_section(ini, "controller"), i, ok;
    char b[256];
    FILE *f = NULL;

    if (controls && keys && pad)
        return 1;
    if (fopen_s(&f, ini, "ab") || !f)
        return 0;
    if (!controls)
        fprintf(f, "\r\n[controls]\r\n; the keyboard plays as player 1\r\nkeyboard=%d\r\n"
                   "; 1 = controllers start at player 2 instead of sharing player 1\r\nkeyboard_own_port=%d\r\n"
                   "; controllers the game sees plugged in, 1 to 4\r\ncontrollers=%d\r\n"
                   "; 0 = leave DualSense controllers to Steam Input or DS4Windows\r\ndualsense=%d\r\n"
                   "; 0 to 100\r\nrumble=%d\r\n",
                s->keyboard, s->keyboard_own_port, s->ports, s->dualsense, s->rumble);
    if (!keys) {
        fprintf(f, "\r\n[keyboard]\r\n; up to four keys each, separated by commas; none = no key\r\n");
        for (i = 0; i < INPUT_CONTROL_COUNT; i++)
            fprintf(f, "%s=%s\r\n", xbox_InputMap_ControlName(i),
                    xbox_InputMap_BindingsFormat(&s->keys, i, b, sizeof b));
    }
    if (!pad) {
        fprintf(f, "\r\n[controller]\r\n; which button does what: south east west north are A B X Y\r\n");
        for (i = 0; i < INPUT_PAD_CONTROL_COUNT; i++)
            fprintf(f, "%s=%s\r\n", xbox_InputMap_ControlName(i), xbox_InputMap_SourceName(s->pad.source[i]));
        fprintf(f, "; left, right or none\r\nleft_stick=%s\r\nright_stick=%s\r\n"
                   "; percent\r\nleft_deadzone=%d\r\nright_deadzone=%d\r\ntrigger_deadzone=%d\r\n",
                k_sticks[s->pad.left_stick], k_sticks[s->pad.right_stick],
                s->pad.deadzone_left, s->pad.deadzone_right, s->pad.trigger_threshold);
    }
    ok = !ferror(f);
    return fclose(f) == 0 && ok;
}

/* ---- ports --------------------------------------------------------------- */

static void forget_pads(void)
{
    int i;
    for (i = 0; i < CONTROLLERS; i++) {
        s_port_of[i] = s_old_port[i] = -1;
        s_retry[i] = 0;
    }
}

static void configure_locked(const Raw2InputSettings *s)
{
    s_set = *s;
    s_configured = 1;
    forget_pads();
}

static void ready_locked(void)
{
    Raw2InputSettings s;
    if (s_configured)
        return;
    raw2_input_defaults(&s);
    configure_locked(&s);
}

static int pad_on(int port)
{
    int i;
    for (i = 0; i < CONTROLLERS; i++)
        if (s_port_of[i] == port)
            return i;
    return -1;
}

static int first_port(void) { return s_set.keyboard && s_set.keyboard_own_port; }

/* Read controller i, noticing that it came or went. */
static void poll_locked(int i)
{
    uint64_t now = s_src.clock_ms();
    char name[32];
    int p;

    if (s_port_of[i] < 0 && now < s_retry[i])
        return;
    if (s_src.get(i, &s_raw[i]) != 0) {
        if (s_port_of[i] >= 0)
            fprintf(stderr, "[INPUT] %s left port %d\n", raw2_input_controller_name(i, name, sizeof name), s_port_of[i] + 1);
        s_port_of[i] = -1;
        s_retry[i] = now + RETRY_MS;
        return;
    }
    fill_stick_directions(&s_raw[i]);
    if (s_port_of[i] >= 0)
        return;
    p = s_old_port[i];
    if (p < first_port() || pad_on(p) >= 0)
        for (p = first_port(); p < PADS && pad_on(p) >= 0; p++)
            ;
    if (p >= PADS) {                     /* a fifth player: no port left */
        s_retry[i] = now + RETRY_MS;
        return;
    }
    s_port_of[i] = s_old_port[i] = p;
    fprintf(stderr, "[INPUT] %s is player %d\n", raw2_input_controller_name(i, name, sizeof name), p + 1);
}

static void poll_all_locked(void)
{
    int i;
    ready_locked();
    for (i = 0; i < CONTROLLERS; i++)
        if (s_port_of[i] < 0)
            poll_locked(i);
}

static int has_keyboard(int port) { return port == 0 && s_set.keyboard; }

/* ---- the toolkit's interface ------------------------------------------------ */

void xbox_InputInit(void)
{
    AcquireSRWLockExclusive(&s_lock);
    poll_all_locked();
    ReleaseSRWLockExclusive(&s_lock);
}

DWORD xbox_InputGetState(DWORD port, XBOX_INPUT_STATE *out)
{
    int pad, found = 0, vk;

    if (port >= PADS || !out)
        return ERROR_DEVICE_NOT_CONNECTED;
    memset(out, 0, sizeof *out);
    AcquireSRWLockExclusive(&s_lock);
    ready_locked();
    /* Not before the title asks: its memory has to be reserved first, and a new
     * thread could take some of those addresses. */
    if (s_set.dualsense && s_src.get == real_get)
        dualsense_start();
    poll_all_locked();
    pad = pad_on((int)port);
    if (pad >= 0)
        poll_locked(pad);
    if (pad >= 0 && s_port_of[pad] == (int)port) {
        xbox_InputMap_PadMap(&s_set.pad, &s_raw[pad], &out->Gamepad);
        found = 1;
    }
    if (has_keyboard((int)port)) {
        uint8_t down[INPUT_KEY_COUNT];
        XBOX_GAMEPAD kb;
        for (vk = 0; vk < INPUT_KEY_COUNT; vk++)
            down[vk] = (uint8_t)xbox_FramebufferKeyDown(vk);
        memset(&kb, 0, sizeof kb);
        xbox_InputMap_KeysResolve(&s_set.keys, down, &kb);
        xbox_InputMap_PadMerge(&out->Gamepad, &kb);
        found = 1;
    }
    out->dwPacketNumber = ++s_packet;     /* a title may skip a repeated number */
    ReleaseSRWLockExclusive(&s_lock);
    return found ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD xbox_InputSetState(DWORD port, const XBOX_VIBRATION *v)
{
    int pad, rc = 1, keyboard;

    if (port >= PADS || !v)
        return ERROR_DEVICE_NOT_CONNECTED;
    AcquireSRWLockExclusive(&s_lock);
    ready_locked();
    pad = pad_on((int)port);
    keyboard = has_keyboard((int)port);
    if (pad >= 0)
        rc = s_src.set(pad, (uint16_t)(v->wLeftMotorSpeed * s_set.rumble / 100),
                       (uint16_t)(v->wRightMotorSpeed * s_set.rumble / 100));
    ReleaseSRWLockExclusive(&s_lock);
    return rc == 0 || keyboard ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

BOOL xbox_InputIsConnected(DWORD port)
{
    XBOX_INPUT_STATE st;
    return xbox_InputGetState(port, &st) == ERROR_SUCCESS;
}

DWORD xbox_InputGetCapabilities(DWORD port, DWORD flags, XBOX_INPUT_CAPABILITIES *caps)
{
    (void)flags;
    if (!caps || !xbox_InputIsConnected(port))
        return ERROR_DEVICE_NOT_CONNECTED;
    memset(caps, 0, sizeof *caps);
    caps->Type = 1;                       /* gamepad */
    caps->SubType = 1;
    return ERROR_SUCCESS;
}

/* ---- the rest --------------------------------------------------------------- */

void raw2_input_configure(const Raw2InputSettings *s)
{
    raw2_input_stop_rumble();
    AcquireSRWLockExclusive(&s_lock);
    configure_locked(s);
    if (!s->dualsense)
        dualsense_stop();
    ReleaseSRWLockExclusive(&s_lock);
}

void raw2_input_set_source(const Raw2PadSource *source)
{
    AcquireSRWLockExclusive(&s_lock);
    s_src = source ? *source : k_real;
    forget_pads();
    ReleaseSRWLockExclusive(&s_lock);
}

int raw2_input_controller_on_port(int port)
{
    int pad;
    AcquireSRWLockShared(&s_lock);
    pad = s_configured ? pad_on(port) : -1;
    ReleaseSRWLockShared(&s_lock);
    return pad;
}

void raw2_input_stop_rumble(void)
{
    int i;
    AcquireSRWLockExclusive(&s_lock);
    for (i = 0; s_configured && i < CONTROLLERS; i++)
        if (s_port_of[i] >= 0)
            s_src.set(i, 0, 0);
    ReleaseSRWLockExclusive(&s_lock);
}

void raw2_input_shutdown(void)
{
    raw2_input_stop_rumble();
    AcquireSRWLockExclusive(&s_lock);
    s_set.dualsense = 0;                  /* a late poll must not start it again */
    dualsense_stop();
    ReleaseSRWLockExclusive(&s_lock);
}

void raw2_input_window_message(unsigned msg, uintptr_t wparam, intptr_t lparam)
{
    int down = 0, vk;

    switch (msg) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
        down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        vk = xbox_InputWin32SideVk((int)wparam, (uint32_t)lparam);
        if (vk) {
            /* The other Shift may still be held: then Shift as such is too. */
            int other = vk ^ 1;           /* left and right codes are a pair */
            xbox_InputKeySet(vk, down);
            down = down || xbox_FramebufferKeyDown(other);
        }
        xbox_InputKeySet((int)wparam, down);
        break;
    case WM_KILLFOCUS:
        xbox_InputKeysClear();
        break;
    default:
        vk = xbox_InputWin32MouseVk(msg, (uint32_t)wparam, &down);
        if (vk)
            xbox_InputKeySet(vk, down);
    }
}

static void set_default_env(const char *name, const char *value)
{
    if (!getenv(name))
        _putenv_s(name, value);
}

void raw2_input_install(const char *game_dir)
{
    Raw2InputSettings s;
    char ini[MAX_PATH], n[2] = { 0, 0 };
    int i;

    snprintf(ini, sizeof ini, "%s\\..\\raw2.ini", game_dir);
    raw2_input_defaults(&s);
    raw2_input_load(&s, ini);
    if (!raw2_input_write_missing(&s, ini))
        fprintf(stderr, "[INPUT] could not write %s\n", ini);
    raw2_input_configure(&s);
    atexit(raw2_input_shutdown);

    /* The title finds its pads through the toolkit's USB controller. They stay
     * plugged in: one whose real controller is missing just reads as idle. */
    /* With the keyboard on a port of its own the controllers start at port 2. */
    i = s.ports + (s.keyboard && s.keyboard_own_port);
    n[0] = (char)('0' + (i < PADS ? i : PADS));
    set_default_env("RECOMP_USB", "1");
    set_default_env("RECOMP_USB_PADS", n);
    xbox_InputInit();
}
