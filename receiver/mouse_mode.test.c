#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "Limelight.h"
static int mx, my, scrolls, wheel, pads, last_flags, last_lx; static char log_[256];
int LiSendMouseMoveEvent(short x, short y) { mx += x; my += y; return 0; }
int LiSendMouseButtonEvent(char a, int b) { sprintf(log_ + strlen(log_), "%c%d ", a == BUTTON_ACTION_PRESS ? '+' : '-', b); return 0; }
int LiSendHighResScrollEvent(short v) { wheel += v; scrolls++; return 0; }
int LiSendMultiControllerEvent(short n, short m, int f, unsigned char l, unsigned char r, short lx, short ly, short rx, short ry) { (void)n; (void)m; (void)l; (void)r; (void)ly; (void)rx; (void)ry; pads++; last_flags = f; last_lx = lx; return 0; }
#include "mouse_mode.h"
static double t;
static void pad(unsigned f, short lx, short ly, short ry) { struct pad_state s = {1, f, 0, 0, lx, ly, 0, ry}; mouse_pad(&s, t); }
static void run(double ms) { for (double e = t + ms; t < e; t += 4) mouse_tick(t); }
int main(void) {
    pad(A_FLAG, 100, 0, 0); assert(pads == 1 && last_flags == A_FLAG && last_lx == 100);
    pad(PLAY_FLAG, 0, 0, 0); assert(last_flags == PLAY_FLAG); run(300); pad(0, 0, 0, 0); run(1000); assert(!mouse.on);           // short press reaches the game
    pad(PLAY_FLAG | A_FLAG, 0, 0, 0); run(2000); assert(!mouse.on); pad(0, 0, 0, 0);                                            // combination does not toggle
    pad(A_FLAG, 0, 0, 0); pad(A_FLAG | PLAY_FLAG, 0, 0, 0); pad(PLAY_FLAG, 0, 0, 0); run(2000); assert(!mouse.on); pad(0, 0, 0, 0);
    pad(PLAY_FLAG, 0, 0, 0); run(900); assert(mouse.on && last_flags == 0); run(3000); assert(mouse.on);                         // holding on does not flip back
    pad(0, 0, 0, 0); int before = pads; pad(0, 32767, 0, 0); run(1000); assert(mx > 560 && mx < 640 && !my); pad(0, 0, 32767, 0); run(500); assert(my < -270 && my > -330);
    pad(0, 16384, 0, 0); int x = mx; run(1000); assert(mx > x + 60 && mx < x + 90); pad(0, 6000, 0, 0); x = mx; run(1000); assert(mx > x + 1 && mx < x + 10);                                             // slow and exact near the middle
    pad(A_FLAG, 0, 0, 0); pad(A_FLAG | B_FLAG, 0, 0, 0); pad(0, 0, 0, 0); assert(!strcmp(log_, "+1 +3 -1 -3 "));
    pad(UP_FLAG, 0, 0, 0); run(1000); assert(wheel > 900 && wheel < 1200); pad(0, 0, 0, -32767); wheel = 0; run(1000); assert(wheel < -1600);
    pad(0, 0, 0, 0); assert(pads == before);                                                                                     // the game got nothing meanwhile
    pad(PLAY_FLAG, 0, 0, 0); run(900); assert(!mouse.on && last_flags == 0); pad(PLAY_FLAG, 50, 0, 0); assert(last_flags == 0 && last_lx == 50); // this Start stays hidden
    pad(0, 0, 0, 0); pad(PLAY_FLAG, 0, 0, 0); assert(last_flags == PLAY_FLAG); pad(0, 0, 0, 0);
    pad(PLAY_FLAG, 0, 0, 0); run(900); pad(0, 0, 0, 0); pad(A_FLAG, 0, 0, 0); log_[0] = 0; struct pad_state gone = {0}; mouse_pad(&gone, t); assert(!mouse.on && !strcmp(log_, "-1 ")); // unplugged: click released
    mouse.speed = 1.5; pad(0, 0, 0, 0); pad(PLAY_FLAG, 0, 0, 0); run(900); pad(0, 32767, 0, 0); mx = 0; run(1000); assert(mx > 840 && mx < 960);
    puts("mouse mode: all checks passed"); return 0;
}
