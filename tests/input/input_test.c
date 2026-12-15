/*
 *   raw2_input_test                 a window showing what each player is pressing
 *   raw2_input_test --check <dir>   automatic checks with made-up controllers
 *   raw2_input_test --shot <file>   a picture of the window, with made-up input
 *
 * In the window, the triggers of a controller drive its rumble motors.
 */
#include "raw2_input.h"
#include "dualsense.h"
#include "usb_gamepad.h"

#include <SDL3/SDL.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *recomp_lookup(ULONG a) { (void)a; return NULL; }
void *recomp_lookup_manual(ULONG a) { (void)a; return NULL; }

/* ---- made-up controllers --------------------------------------------------- */

static struct { int here, asked; InputRaw raw; uint16_t left, right; } s_fake[RAW2_CONTROLLERS];
static uint64_t s_now = 1;
static int fake_get(int i, InputRaw *o) { s_fake[i].asked++; if (!s_fake[i].here) return 1; *o = s_fake[i].raw; return 0; }
static int fake_set(int i, uint16_t l, uint16_t r) { if (!s_fake[i].here) return 1; s_fake[i].left = l; s_fake[i].right = r; return 0; }
static uint64_t fake_clock(void) { return s_now; }
static const Raw2PadSource k_fake = { fake_get, fake_set, fake_clock };

static int s_failed, s_run;
static void check(int ok, const char *what) { s_run++; s_failed += !ok; printf("%s  %s\n", ok ? "PASS" : "FAIL", what); }

static XBOX_GAMEPAD pad(int port)
{
    XBOX_INPUT_STATE st;
    xbox_InputGetState((DWORD)port, &st);
    return st.Gamepad;
}
static void look(void) { s_now += 1001; xbox_InputInit(); pad(0); pad(1); pad(2); pad(3); }
static void key(int vk, int down, uint32_t scan) { raw2_input_window_message(down ? WM_KEYDOWN : WM_KEYUP, (uintptr_t)vk, (intptr_t)(scan << 16)); }

static void fresh(Raw2InputSettings *s)
{
    memset(s_fake, 0, sizeof s_fake);
    raw2_input_defaults(s);
    raw2_input_configure(s);
    raw2_input_set_source(&k_fake);
    raw2_input_window_message(WM_KILLFOCUS, 0, 0);
}

/* ---- a made-up DualSense, seen by the real code --------------------------- */

static volatile LONG s_rumble_left = -1, s_rumble_right = -1;
static bool SDLCALL virtual_rumble(void *u, Uint16 l, Uint16 r) { (void)u; s_rumble_left = l; s_rumble_right = r; return true; }

static SDL_JoystickID plug_in(Uint16 vendor, Uint16 product)
{
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = vendor;
    d.product_id = product;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.Rumble = virtual_rumble;
    return SDL_AttachVirtualJoystick(&d);
}

static int slots_used(void)
{
    InputRaw r;
    int i, used = 0;
    for (i = 0; i < DUALSENSE_MAX; i++) used |= (dualsense_get(i, &r) == 0) << i;
    return used;
}

static void run_dualsense_checks(void)
{
    SDL_JoystickID id, other;
    SDL_Joystick *j;
    InputRaw r;
    int before, slot, i;

    dualsense_start();
    for (i = 0; i < 500 && !SDL_WasInit(SDL_INIT_GAMEPAD); i++) Sleep(10);
    check(SDL_WasInit(SDL_INIT_GAMEPAD) != 0, "DualSense support starts");
    Sleep(300);
    before = slots_used();                 /* a real one may be plugged in */
    other = plug_in(0x045E, 0x028E);
    Sleep(200);
    check(other && slots_used() == before, "an Xbox controller is left to XInput");
    SDL_DetachVirtualJoystick(other);
    id = plug_in(0x054C, 0x0CE6);
    Sleep(200);
    for (slot = 0; slot < DUALSENSE_MAX && !((slots_used() & ~before) >> slot & 1); slot++) ;
    check(slot < DUALSENSE_MAX, "a DualSense plugged in is found");
    if (slot == DUALSENSE_MAX) { dualsense_stop(); return; }

    j = SDL_OpenJoystick(id);
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
    SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_TOUCHPAD, true);
    Sleep(100);
    dualsense_get(slot, &r);
    check(r.src[INPUT_SRC_SOUTH] == 32767 && r.src[INPUT_SRC_TOUCHPAD] == 32767 && r.src[INPUT_SRC_EAST] == 0, "Cross and the touchpad read as pressed, Circle does not");
    check(r.src[INPUT_SRC_LEFT_TRIGGER] == 0 && r.src[INPUT_SRC_RIGHT_TRIGGER] == 32767, "L2 at rest, R2 all the way in");
    check(r.ly == 32767 && r.rx == 32767, "sticks: up is up, right is right");
    dualsense_set(slot, 40000, 20000);
    Sleep(100);
    check(s_rumble_left == 40000 && s_rumble_right == 20000, "rumble reaches it");
    SDL_CloseJoystick(j);
    SDL_DetachVirtualJoystick(id);
    Sleep(200);
    check(slots_used() == before, "unplugging it is noticed");
    id = plug_in(0x054C, 0x0DF2);
    Sleep(200);
    check((slots_used() & ~before) != 0, "a DualSense Edge is found too");
    for (slot = 0; slot < DUALSENSE_MAX && !((slots_used() & ~before) >> slot & 1); slot++) ;
    dualsense_set(slot, 30000, 30000);
    Sleep(100);
    dualsense_stop();
    check(s_rumble_left == 0 && s_rumble_right == 0 && slots_used() == 0, "stopping stops the motors");
}

static void run_checks(const char *dir)
{
    Raw2InputSettings s, t;
    XBOX_GAMEPAD g;
    XBOX_VIBRATION v = { 40000, 20000 };
    uint8_t rep[32];
    char ini[MAX_PATH], line[128];
    FILE *f = NULL;
    int i, ok;

    fresh(&s);
    look();
    check(xbox_InputIsConnected(0) && !xbox_InputIsConnected(1), "no controllers: the keyboard is player 1, nobody else is there");

    for (i = 0; i < 4; i++) { s_fake[i].here = 1; s_fake[i].raw.src[INPUT_SRC_SOUTH + i] = 32767; }
    look();
    ok = 1;
    for (i = 0; i < 4; i++) {
        int b;
        g = pad(i);
        for (b = 0; b < 4; b++) ok &= g.bAnalogButtons[b] == (b == i ? 255 : 0);
    }
    check(ok, "four controllers reach four players, each with its own buttons");

    fresh(&s);
    s_fake[2].here = 1;
    look();
    check(raw2_input_controller_on_port(0) == 2, "a lone controller is player 1 whatever Windows numbers it");
    s_fake[0].here = 1;
    look();
    check(raw2_input_controller_on_port(0) == 2 && raw2_input_controller_on_port(1) == 0, "a controller plugged in later does not push anyone off their port");
    s_fake[2].here = 0;
    look();
    check(raw2_input_controller_on_port(0) == -1 && raw2_input_controller_on_port(1) == 0, "unplugging player 1 leaves player 2 alone");
    s_fake[2].here = 1;
    look();
    check(raw2_input_controller_on_port(0) == 2, "plugged back in, it is player 1 again");
    s_fake[2].here = 0; look();
    s_fake[3].here = 1; look();
    s_fake[2].here = 1; look();
    check(raw2_input_controller_on_port(0) == 3 && raw2_input_controller_on_port(2) == 2, "a replacement takes the empty port, the old one moves on");

    fresh(&s);
    s_fake[5].here = 1;
    s_fake[5].raw.ly = 32767;
    s.pad.source[INPUT_A] = INPUT_SRC_LSTICK_UP;
    raw2_input_configure(&s);
    look();
    check(raw2_input_controller_on_port(0) == 5 && pad(0).bAnalogButtons[XBOX_BUTTON_A] == 255, "a DualSense is player 1 too, and a stick direction can be a button");
    s_fake[0].here = s_fake[1].here = s_fake[2].here = s_fake[3].here = 1;
    look();
    check(raw2_input_controller_on_port(0) == 5 && raw2_input_controller_on_port(3) == 2, "five controllers: the first four play");

    fresh(&s);
    look();
    s_fake[1].asked = 0;
    for (i = 0; i < 500; i++) { s_now++; pad(1); }
    check(s_fake[1].asked <= 1, "an absent controller is asked about once a second, not every frame");

    fresh(&s);
    s_fake[0].here = s_fake[1].here = 1;
    look();
    xbox_InputSetState(1, &v);
    check(s_fake[1].left == 40000 && s_fake[1].right == 20000 && s_fake[0].left == 0, "rumble goes to that player only");
    s.rumble = 50;
    raw2_input_configure(&s);
    check(s_fake[1].left == 0 && s_fake[1].right == 0, "changing settings stops the motors");
    look();
    xbox_InputSetState(0, &v);
    check(s_fake[0].left == 20000, "rumble strength");
    raw2_input_stop_rumble();
    check(s_fake[0].left == 0, "motors are stopped on exit");

    fresh(&s);
    s_fake[0].here = 1;
    s_fake[0].raw.lx = 1500;
    s_fake[0].raw.ry = -32768;
    s_fake[0].raw.src[INPUT_SRC_RIGHT_TRIGGER] = 32767;
    look();
    g = pad(0);
    check(g.sThumbLX == 0 && g.sThumbRY <= -32767 && g.bAnalogButtons[XBOX_BUTTON_RTRIGGER] == 255, "a drifting stick reads centred, full deflection stays full");

    fresh(&s);
    key('Z', 1, 0x2C); key('W', 1, 0x11); key(VK_RETURN, 1, 0x1C);
    g = pad(0);
    check(g.bAnalogButtons[XBOX_BUTTON_A] == 255 && g.sThumbLY == 32767 && g.wButtons == XBOX_GAMEPAD_START, "keyboard: Z is A, W is stick up, Enter is Start");
    check(!xbox_InputIsConnected(1), "the keyboard is player 1 only");
    s_fake[0].here = 1;
    s_fake[0].raw.src[INPUT_SRC_EAST] = 32767;
    look();
    g = pad(0);
    check(g.bAnalogButtons[XBOX_BUTTON_A] == 255 && g.bAnalogButtons[XBOX_BUTTON_B] == 255, "keyboard and controller 1 work together");
    raw2_input_window_message(WM_KILLFOCUS, 0, 0);
    g = pad(0);
    check(g.bAnalogButtons[XBOX_BUTTON_A] == 0 && g.sThumbLY == 0, "leaving the window releases every key");
    key(VK_SHIFT, 1, 0x2A); key(VK_SHIFT, 1, 0x36); key(VK_SHIFT, 0, 0x36);
    check(pad(0).wButtons == XBOX_GAMEPAD_LEFT_THUMB, "letting go of one Shift keeps the other held");
    key(VK_SHIFT, 0, 0x2A);
    check(pad(0).wButtons == 0, "and releasing both releases it");

    fresh(&s);
    s.keyboard_own_port = 1;
    raw2_input_configure(&s);
    s_fake[0].here = 1;
    look();
    check(raw2_input_controller_on_port(1) == 0 && xbox_InputIsConnected(0), "keyboard_own_port: keyboard is player 1, controller is player 2");
    s.keyboard = 0;
    raw2_input_configure(&s);
    look();
    key('Z', 1, 0x2C);
    check(raw2_input_controller_on_port(0) == 0 && pad(0).bAnalogButtons[XBOX_BUTTON_A] == 0, "keyboard off: the controller is player 1");

    /* The report the title's own driver receives. */
    fresh(&s);
    s_fake[0].here = s_fake[1].here = 1;
    s_fake[1].raw.src[INPUT_SRC_NORTH] = 32767;
    s_fake[1].raw.src[INPUT_SRC_DPAD_LEFT] = 32767;
    s_fake[1].raw.lx = 32767;
    look();
    memset(rep, 0, sizeof rep);
    ok = usb_gamepad_report(1, rep, sizeof rep) == 20;
    check(ok && rep[2] == XBOX_GAMEPAD_DPAD_LEFT && rep[4 + XBOX_BUTTON_Y] == 255 && (rep[12] | rep[13] << 8) == 32767, "the toolkit's USB gamepad 2 reports player 2's input");

    /* raw2.ini */
    snprintf(ini, sizeof ini, "%s\\input_test.ini", dir);
    remove(ini);
    raw2_input_defaults(&s);
    check(raw2_input_write_missing(&s, ini), "a first raw2.ini is written");
    memset(&t, 0, sizeof t);
    raw2_input_defaults(&t);
    memset(&t.keys, 0, sizeof t.keys);
    memset(t.pad.source, 0, sizeof t.pad.source);
    raw2_input_load(&t, ini);
    check(!memcmp(t.keys.key, s.keys.key, sizeof s.keys.key) && !memcmp(&t.pad, &s.pad, sizeof s.pad), "and reads back the same");
    remove(ini);
    if (!fopen_s(&f, ini, "wb") && f) {
        fputs("[controls]\r\ndualsense=0\r\nrumble=900\r\ncontrollers=2\r\nkeyboard=maybe\r\n[keyboard]\r\na=Space, Mouse1\r\nb=none\r\nx=wobble\r\n"
              "[controller]\r\nblack=right_shoulder\r\ny=wobble\r\nleft_deadzone=20\r\n", f);
        fclose(f);
    }
    raw2_input_defaults(&t);
    raw2_input_load(&t, ini);
    check(t.rumble == 100 && t.ports == 2 && t.dualsense == 0 && t.keyboard == 1 && t.pad.deadzone_left == 20, "numbers are clamped, nonsense ignored");
    check(t.keys.count[INPUT_B] == 0 && t.keys.key[INPUT_X][0] == 'C' && t.pad.source[INPUT_BLACK] == INPUT_SRC_RIGHT_SHOULDER
          && t.pad.source[INPUT_Y] == INPUT_SRC_NORTH, "none clears a key, a misspelt one keeps the default");
    fresh(&s);
    raw2_input_configure(&t);
    key('Z', 1, 0x2C);
    ok = pad(0).bAnalogButtons[XBOX_BUTTON_A] == 0;
    raw2_input_window_message(WM_LBUTTONDOWN, 0, 0);
    check(ok && pad(0).bAnalogButtons[XBOX_BUTTON_A] == 255, "rebound keys work, mouse buttons too");
    raw2_input_write_missing(&t, ini);
    ok = 0;
    if (!fopen_s(&f, ini, "rb") && f) {
        while (fgets(line, sizeof line, f)) ok += line[0] == '[';
        fclose(f);
    }
    check(ok == 3, "sections that exist are not written twice");
    remove(ini);
}

/* ---- the window ---------------------------------------------------------------- */

static void bar(HDC dc, int x, int y, int v, COLORREF c)
{
    RECT r = { x, y, x + 102, y + 14 }, q = { x + 1, y + 1, x + 1 + v * 100 / 255, y + 13 };
    HBRUSH b = CreateSolidBrush(c);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(GRAY_BRUSH));
    FillRect(dc, &q, b);
    DeleteObject(b);
}

static void stick(HDC dc, int x, int y, int sx, int sy)
{
    int px = x + 35 + sx * 30 / 32768, py = y + 35 - sy * 30 / 32768;
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, x, y, x + 70, y + 70);
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    Ellipse(dc, px - 5, py - 5, px + 6, py + 6);
}

static void paint(HDC dc, int w, int h)
{
    static const char *const face[] = { "A", "B", "X", "Y", "Black", "White" };
    static const char *const digital[] = { "Up", "Down", "Left", "Right", "Start", "Back", "L3", "R3" };
    RECT all = { 0, 0, w, h };
    char b[128], name[32];
    int p, i;

    FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SelectObject(dc, GetStockObject(WHITE_PEN));
    SetBkMode(dc, TRANSPARENT);
    for (p = 0; p < 4; p++) {
        XBOX_INPUT_STATE st;
        int x = 16 + p % 2 * 440, y = 12 + p / 2 * 190, there, c;
        XBOX_VIBRATION v;
        there = xbox_InputGetState((DWORD)p, &st) == 0;
        c = raw2_input_controller_on_port(p);
        if (c >= 0) snprintf(b, sizeof b, "Player %d: %s%s", p + 1, raw2_input_controller_name(c, name, sizeof name), p == 0 ? " and keyboard" : "");
        else snprintf(b, sizeof b, "Player %d: %s", p + 1, there ? "keyboard" : "nothing plugged in");
        SetTextColor(dc, there ? RGB(120, 220, 120) : RGB(130, 130, 130));
        TextOutA(dc, x, y, b, (int)strlen(b));
        if (!there) continue;
        for (i = 0; i < 6; i++) {
            SetTextColor(dc, st.Gamepad.bAnalogButtons[i] ? RGB(255, 210, 60) : RGB(90, 90, 90));
            TextOutA(dc, x + i * 45, y + 24, face[i], (int)strlen(face[i]));
        }
        for (i = 0; i < 8; i++) {
            SetTextColor(dc, st.Gamepad.wButtons & (1 << i) ? RGB(255, 210, 60) : RGB(90, 90, 90));
            TextOutA(dc, x + i * 45, y + 44, digital[i], (int)strlen(digital[i]));
        }
        stick(dc, x, y + 72, st.Gamepad.sThumbLX, st.Gamepad.sThumbLY);
        stick(dc, x + 90, y + 72, st.Gamepad.sThumbRX, st.Gamepad.sThumbRY);
        bar(dc, x + 185, y + 80, st.Gamepad.bAnalogButtons[XBOX_BUTTON_LTRIGGER], RGB(80, 150, 240));
        bar(dc, x + 185, y + 110, st.Gamepad.bAnalogButtons[XBOX_BUTTON_RTRIGGER], RGB(80, 150, 240));
        v.wLeftMotorSpeed = (WORD)(st.Gamepad.bAnalogButtons[XBOX_BUTTON_LTRIGGER] * 257);
        v.wRightMotorSpeed = (WORD)(st.Gamepad.bAnalogButtons[XBOX_BUTTON_RTRIGGER] * 257);
        xbox_InputSetState((DWORD)p, &v);
    }
    SetTextColor(dc, RGB(170, 170, 170));
    snprintf(b, sizeof b, "Triggers drive the rumble motors. Keys: Z X C V = A B X Y, WASD = left stick, arrows = D-pad, Enter = Start");
    TextOutA(dc, 16, h - 26, b, (int)strlen(b));
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    raw2_input_window_message(m, w, l);
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_TIMER) { InvalidateRect(h, NULL, FALSE); return 0; }
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT r;
        HDC dc = BeginPaint(h, &ps), mem = CreateCompatibleDC(dc);
        HBITMAP bmp;
        GetClientRect(h, &r);
        bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
        SelectObject(mem, bmp);
        paint(mem, r.right, r.bottom);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        DeleteDC(mem);
        DeleteObject(bmp);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static int show(void)
{
    WNDCLASSA wc = { 0 };
    RECT r = { 0, 0, 880, 420 };
    MSG m;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "Raw2InputTest";
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetTimer(CreateWindowA(wc.lpszClassName, "WWE RAW 2 Recompiled: controls test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL), 1, 16, NULL);
    while (GetMessageA(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }
    raw2_input_shutdown();
    return 0;
}

static int shot(const char *path)
{
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), 880, -420, 1, 32, BI_RGB } };
    BITMAPFILEHEADER fh = { 0x4D42, 54 + 880 * 420 * 4, 0, 0, 54 };
    void *px;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &px, NULL, 0);
    FILE *f = NULL;
    Raw2InputSettings s;

    fresh(&s);
    s_fake[0].here = s_fake[1].here = 1;
    s_fake[1].raw.lx = 22000; s_fake[1].raw.ly = 18000;
    s_fake[1].raw.src[INPUT_SRC_EAST] = 32767;
    s_fake[1].raw.src[INPUT_SRC_RIGHT_TRIGGER] = 20000;
    look();
    key('Z', 1, 0x2C); key('A', 1, 0x1E);
    SelectObject(dc, bmp);
    paint(dc, 880, 420);
    GdiFlush();
    if (fopen_s(&f, path, "wb") || !f) return 1;
    fwrite(&fh, 1, 14, f); fwrite(&bi.bmiHeader, 1, 40, f); fwrite(px, 1, 880 * 420 * 4, f);
    return fclose(f);
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "--shot")) return shot(argv[2]);
    if (argc > 1 && !strcmp(argv[1], "--check")) {
        run_checks(argc > 2 ? argv[2] : ".");
        run_dualsense_checks();
        printf("%d of %d checks passed\n", s_run - s_failed, s_run);
        return s_failed != 0;
    }
    return show();
}
