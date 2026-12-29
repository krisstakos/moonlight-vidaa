/* SPDX-License-Identifier: GPL-3.0-or-later
 * Mouse mode: hold Start alone for 0.8 s to switch it on or off.
 * Left stick moves, A/B/X click left/right/middle, D-pad or right stick scrolls.
 * The game sees a released controller while it is on. Needs Limelight.h first. */
#include <math.h>
#define MOUSE_HOLD_MS 800
#define MOUSE_STEP_MS 8
struct pad_state { unsigned mask, flags, lt, rt; short lx, ly, rx, ry; };
static struct {
    struct pad_state pad;
    int on, armed, wait_release, buttons;  // armed: Start is held alone and may still toggle
    double held_since, last_step, x, y, scroll, speed;
} mouse = {.speed = 1};
static void mouse_buttons(int wanted) {
    static const int which[] = {BUTTON_LEFT, BUTTON_RIGHT, BUTTON_MIDDLE};
    for (int i = 0; i < 3; i++) if ((wanted ^ mouse.buttons) & (1 << i))
        LiSendMouseButtonEvent(wanted & (1 << i) ? BUTTON_ACTION_PRESS : BUTTON_ACTION_RELEASE, which[i]);
    mouse.buttons = wanted;
}
static void mouse_forward(const struct pad_state *p) { LiSendMultiControllerEvent(0, p->mask, p->flags, p->lt, p->rt, p->lx, p->ly, p->rx, p->ry); }
/* A new controller state arrived. */
static void mouse_pad(const struct pad_state *p, double now) {
    int start = p->mask && p->flags & PLAY_FLAG, alone = start && !(p->flags & ~PLAY_FLAG);
    int was = mouse.pad.mask && mouse.pad.flags & PLAY_FLAG;
    if (start && !was) { mouse.held_since = now; mouse.armed = alone; }
    if (!alone) mouse.armed = 0;
    if (!start) mouse.wait_release = 0;
    mouse.pad = *p;
    if (!p->mask && mouse.on) { mouse_buttons(0); mouse.on = 0; }
    if (mouse.on) { mouse_buttons((p->flags & A_FLAG ? 1 : 0) | (p->flags & B_FLAG ? 2 : 0) | (p->flags & X_FLAG ? 4 : 0)); return; }
    struct pad_state out = *p;
    if (mouse.wait_release) out.flags &= ~PLAY_FLAG; // The press that left mouse mode is not for the game.
    mouse_forward(&out);
}
static double mouse_curve(int value) { double v = value / 32767.0; return v * fabs(v); }
#define MOUSE_TOP_SPEED 0.6 // Pixels per ms at full stick; half stick is an eighth of it.
static double mouse_move(int value) { double v = value / 32767.0; return v * v * v * MOUSE_TOP_SPEED * mouse.speed; }
/* Call often. Returns how long the caller may wait. */
static int mouse_tick(double now) {
    if (mouse.armed && now - mouse.held_since >= MOUSE_HOLD_MS) {
        mouse.armed = 0; mouse.on = !mouse.on; mouse.wait_release = 1;
        mouse.x = mouse.y = mouse.scroll = 0; mouse.last_step = now; mouse_buttons(0);
        struct pad_state idle = {.mask = mouse.pad.mask}; mouse_forward(&idle);
    }
    if (!mouse.on) return mouse.armed ? 20 : 50;
    double ms = now - mouse.last_step; if (ms < MOUSE_STEP_MS) return MOUSE_STEP_MS;
    if (ms > 50) ms = 50; // No jump after a stall.
    mouse.last_step = now;
    mouse.x += mouse_move(mouse.pad.lx) * ms; mouse.y -= mouse_move(mouse.pad.ly) * ms;
    int dx = (int)mouse.x, dy = (int)mouse.y;
    if (dx || dy) { LiSendMouseMoveEvent((short)dx, (short)dy); mouse.x -= dx; mouse.y -= dy; }
    double turn = mouse_curve(mouse.pad.ry); if (mouse.pad.flags & UP_FLAG) turn = 0.6; if (mouse.pad.flags & DOWN_FLAG) turn = -0.6;
    if (!turn) mouse.scroll = 0;
    mouse.scroll += turn * 120 * 15 * ms / 1000; // 120 is one wheel notch.
    int amount = (int)mouse.scroll;
    if (amount >= 30 || amount <= -30) { LiSendHighResScrollEvent((short)amount); mouse.scroll -= amount; }
    return MOUSE_STEP_MS;
}
