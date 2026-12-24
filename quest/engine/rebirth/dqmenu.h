/* Descent Quest: the menus in VR, on Rebirth's side (build 72).
 *
 * The controllers point at the panel the menus are shown on (dqvr): here
 * their pointer becomes Rebirth's mouse and their buttons its keys, a
 * keyboard is drawn while a name is typed, and the VR menus are made (the
 * Testing menu, the Graphics page). Rebirth calls these from a few places marked "Descent
 * Quest" (event.cpp, gr.cpp, newmenu.cpp, menu.cpp, mouse.cpp, titles.cpp).
 */
#pragma once

#if defined(DXX_DESCENTQUEST)
#include "window.h"

namespace dcx {

/* Each event poll (event.cpp): the controllers' keys, and the pointer as the
 * mouse (or on the keyboard, typing). */
window_event_result descentquest_vr_events();

/* A menu with a name being typed was drawn this frame (newmenu.cpp): the
 * keyboard is shown with it. */
void descentquest_note_typing();

/* A screen with nothing to choose was drawn this frame (newmenu.cpp: the
 * score at the end of a level): no pointer, and any button goes on. */
void descentquest_note_passive();

/* A briefing's page was drawn this frame (titles.cpp): passive, and the
 * controls' reminder says B skips it (build 102). */
void descentquest_note_briefing();

/* The credits were drawn this frame (build 107): passive, and the
 * controls' reminder under the panel says any button goes back. */
void descentquest_note_credits();

/* A list whose entries can be deleted was drawn this frame (build 107: the
 * pilots, the saved games): the reminder adds "Hold grip: delete" (the grip
 * held sends Ctrl-D, Rebirth's delete). */
void descentquest_note_deletable();

/* (Build 107) A menu item given this text (the pointer itself) is drawn
 * centred (newmenu.cpp): New Game's "Start". */
const char *descentquest_centered_text();

/* (Build 107) A menu text given this text (the pointer itself) is drawn
 * greyed (newmenu.cpp, with DescentQuest_text_dim): Sound & music's
 * "Recorded (not available)". */
const char *descentquest_unavailable_text();
/* (Build 143) As that, Graphics' "High-res (not available)"; and whether a
 * text is either (newmenu.cpp draws it greyed). */
const char *descentquest_unavailable_hires_text();
bool descentquest_is_unavailable_text(const char *text);
extern float DescentQuest_text_dim;

/* A loading screen was drawn (gamerend.cpp's boxed message: "Prepare for
 * Descent...", the pause): no pointer and no reminder (build 102). */
void descentquest_note_loading();

/* Whether a window has another shown above it (build 102): a menu under
 * another draws only its background picture, so one menu box is seen at a
 * time (newmenu.cpp, the Graphics page). */
bool descentquest_menu_covered(window &w);

/* A raised bevel round a box (build 102): lit along its top and left edges,
 * shaded along its bottom and right, fading inwards over `width` pixels
 * (newmenu.cpp's menu box, the keyboard's keys, the Graphics page). */
void descentquest_bevel(grs_canvas &canvas, int x1, int y1, int x2, int y2, int width, bool pressed = false);

/* Just before a frame is shown (gr.cpp): the keyboard, if a name is being
 * typed; else the controls' reminder under the panel (build 102). */
void descentquest_draw_vr_overlays();

/* The pointer moved to x, y on the virtual screen: Rebirth's mouse there
 * (mouse.cpp). */
window_event_result descentquest_mouse_to(int x, int y);

/* The Testing menu (menu.cpp's Options): what is temporary, for testing. */
void descentquest_testing_menu();

/* The Graphics page (menu.cpp's Options; build 74): dxx-reality.ini's
 * graphics settings, as sliders and switches, each with a reset, and a
 * reset for all; on the panel as the other menus (build 102: in flight it
 * was shown smaller and lower, over the game's view). */
void descentquest_graphics_menu();
/* (Build 103) The Graphics menu: first a simple screen (the look: ours or
 * Descent's own; the view: the 3D cockpit, the flat HUD or none), its
 * "Effects..." the tabbed page above. */
void descentquest_graphics_details();

/* The Controls page (build 104; menu.cpp's Options): what each controller
 * button does in flight, each changed by choosing it and pressing the new
 * button (dqvr's controls, saved in dxx-reality.ini), and a reset. */
void descentquest_controls_menu();

/* The menu boxes' bevel as drawn (newmenu.cpp's nm_draw_background; build
 * 105): what the Effects page keeps clear. */
int descentquest_menu_bevel();

/* The end of the shareware (build 150; gameseq.cpp's DoEndGame, after the
 * shareware's own ending): what the full game adds and how to get it. */
void descentquest_shareware_completed();

}
#endif
