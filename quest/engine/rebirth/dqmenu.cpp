/* Descent Quest: the menus in VR, on Rebirth's side (build 72).
 *
 * Built with Rebirth's own sources (SConstruct), for each game. See
 * dqmenu.h; the panel, the pointer and the controllers' buttons are dqvr's
 * (quest/engine/dqvr).
 *
 * The pointer is Rebirth's mouse: where it meets the panel is where the
 * mouse is (in the virtual screen's pixels), and the pointing hand's trigger
 * is its left button, so Rebirth's own mouse handling clicks items, drags
 * sliders, and picks from lists; menus also highlight the item under it
 * (newmenu.cpp). The controllers' buttons arrive as keys: Escape, Enter and
 * the arrows. While a name is typed (a pilot's, a saved game's, a high
 * score's) a keyboard is drawn on a second panel, below the first, in
 * Descent's menu box and fonts; pointing at a key and pulling the trigger
 * types it (Rebirth gets the key, as from a real keyboard: lower case only,
 * as Rebirth takes keys with SDL 2).
 *
 * Build 102: one menu box at a time (a menu under another shows only its
 * background picture), a raised bevel round the boxes and keys, and a line
 * reminding of the controls on a strip under the panel.
 */
#if defined(DXX_DESCENTQUEST)
#include <SDL.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include <vector>
#include <cmath>

#include "quest/engine/rebirth/dqmenu.h"
#include "dqvr.h"
#include "gr.h"
#include "gamefont.h"
#include "key.h"
#include "mouse.h"
#include "newmenu.h"
#include "text.h"
#include "timer.h"
#include "game.h"
#include "playsave.h"

namespace dcx {

namespace {

// --- Keys --------------------------------------------------------------------

window_event_result key_event(const SDL_Keycode sym, const SDL_Scancode code, const bool down)
{
	/* Build 131 (playtest: after typing a new pilot's name, "the keyboard
	 * started typing different things than the buttons I was pressing ...
	 * no matter what I did (saved games naming, etc)"). A key pressed puts
	 * its character in Rebirth's queue of typed characters (key_handler),
	 * and a box being typed in takes one out (key_ascii) for each key. One
	 * not taken (a name box already full: a pilot's name is at most 8
	 * characters; the D of the delete shortcut, Ctrl-D) stayed queued:
	 * Rebirth empties the queue as each poll's first real key comes in
	 * (event.cpp), and the headset never sends a real key. From then on each
	 * key typed came out as one pressed before it, in every box, until the
	 * game was restarted. So the queue is emptied as each key here is
	 * pressed: what it types is its own character. */
	if (down)
	{
		int left_over = 0;
		while (key_ascii() != 255)
			++left_over;
		unicode_frame_buffer = {};
		if (left_over)
		{
			char line[96];
			std::snprintf(line, sizeof(line), "keyboard: %d typed character(s) not taken by the last box, dropped", left_over);
			dqvr_log(line);
		}
	}
	SDL_KeyboardEvent e{};
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
	e.state = down ? SDL_PRESSED : SDL_RELEASED;
	e.repeat = 0;
	e.keysym.sym = sym;
	e.keysym.scancode = code;
	e.keysym.mod = KMOD_NONE;
	return key_handler(&e);
}

// A key pressed and let go.
window_event_result press_key(const SDL_Keycode sym, const SDL_Scancode code)
{
	const auto r = key_event(sym, code, true);
	return std::max(r, key_event(sym, code, false));
}

window_event_result press_dqvr_key(const int key)
{
	switch (key)
	{
		case DQVR_KEY_ESCAPE:
			return press_key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
		case DQVR_KEY_ENTER:
			return press_key(SDLK_RETURN, SDL_SCANCODE_RETURN);
		case DQVR_KEY_UP:
			return press_key(SDLK_UP, SDL_SCANCODE_UP);
		case DQVR_KEY_DOWN:
			return press_key(SDLK_DOWN, SDL_SCANCODE_DOWN);
		case DQVR_KEY_LEFT:
			return press_key(SDLK_LEFT, SDL_SCANCODE_LEFT);
		case DQVR_KEY_RIGHT:
			return press_key(SDLK_RIGHT, SDL_SCANCODE_RIGHT);
		case DQVR_KEY_DELETE:
		{
			/* (Build 107) Ctrl-D, Rebirth's delete in the pilots' list and
			 * (ours, state.cpp) the saved games': Ctrl held round the D. */
			auto r = key_event(SDLK_LCTRL, SDL_SCANCODE_LCTRL, true);
			r = std::max(press_key(SDLK_d, SDL_SCANCODE_D), r);
			return std::max(key_event(SDLK_LCTRL, SDL_SCANCODE_LCTRL, false), r);
		}
		default:
			return window_event_result::ignored;
	}
}

window_event_result mouse_button(const bool down)
{
	SDL_MouseButtonEvent e{};
	e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
	e.button = SDL_BUTTON_LEFT;
	e.state = down ? SDL_PRESSED : SDL_RELEASED;
	e.clicks = 1;
	return mouse_button_handler(&e);
}

// --- The keyboard ------------------------------------------------------------

// In the keyboard's own pixels (DQVR_KEYBOARD_WIDTH x DQVR_KEYBOARD_HEIGHT):
// digits and Backspace; three rows of letters (staggered as a keyboard's
// are); Cancel (Escape), Space and Done (Enter).
struct Key
{
	const char *label;
	SDL_Keycode sym;
	SDL_Scancode code;
	int x, y, w;
};
constexpr int KB_KEY_W = 80, KB_KEY_H = 54, KB_GAP = 6, KB_ROW_STEP = KB_KEY_H + 8, KB_TOP = 12;

std::vector<Key> make_keys()
{
	std::vector<Key> keys;
	const auto row = [&keys](const char *const chars, int x, const int y) {
		for (const char *c = chars; *c; ++c)
		{
			static char labels[128][2];
			const unsigned char ch = static_cast<unsigned char>(*c);
			labels[ch][0] = *c;
			labels[ch][1] = 0;
			const SDL_Keycode sym = static_cast<SDL_Keycode>(ch);
			SDL_Scancode code = SDL_GetScancodeFromKey(sym);
			keys.push_back({labels[ch], sym, code, x, y, KB_KEY_W});
			x += KB_KEY_W + KB_GAP;
		}
		return x;
	};
	const int x0 = (DQVR_KEYBOARD_WIDTH - (10 * KB_KEY_W + 10 * KB_GAP + 130)) / 2;
	const int after_digits = row("1234567890", x0, KB_TOP);
	keys.push_back({"Back", SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE, after_digits, KB_TOP, 130});
	const int letters = (DQVR_KEYBOARD_WIDTH - (10 * KB_KEY_W + 9 * KB_GAP)) / 2;
	row("qwertyuiop", letters, KB_TOP + KB_ROW_STEP);
	row("asdfghjkl-", letters + 20, KB_TOP + 2 * KB_ROW_STEP);
	row("zxcvbnm.", letters + 40, KB_TOP + 3 * KB_ROW_STEP);
	const int y = KB_TOP + 4 * KB_ROW_STEP, wide = 200, space = 420;
	const int x = (DQVR_KEYBOARD_WIDTH - (2 * wide + space + 2 * KB_GAP)) / 2;
	keys.push_back({"Cancel", SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, x, y, wide});
	keys.push_back({"Space", SDLK_SPACE, SDL_SCANCODE_SPACE, x + wide + KB_GAP, y, space});
	keys.push_back({"Done", SDLK_RETURN, SDL_SCANCODE_RETURN, x + wide + space + 2 * KB_GAP, y, wide});
	return keys;
}

const std::vector<Key> &keys()
{
	static const std::vector<Key> k = make_keys();
	return k;
}

int key_at(const float x, const float y)
{
	const auto &k = keys();
	for (std::size_t i = 0; i < k.size(); ++i)
		if (x >= k[i].x && x < k[i].x + k[i].w && y >= k[i].y && y < k[i].y + KB_KEY_H)
			return static_cast<int>(i);
	return -1;
}

bool typing_this_frame = false;	// a menu with a name being typed was drawn
bool passive_this_frame = false;	// a screen with nothing to choose was drawn (the score)
int hover_key = -1;	// the key pointed at
bool key_held = false;	// the trigger, pulled on a key, not yet let go

// The controls' reminder for the screen drawn this frame (build 102): a
// menu's unless a screen says otherwise.
enum class hint_kind : uint8_t
{
	menu,	// point and click, the sticks, A, B
	passive,	// a title screen, the score: any button
	briefing,	// a briefing: next, or skip it
	graphics,	// the Graphics page: sliders too
	credits,	// the credits: any button goes back (build 107)
	deletable,	// a menu whose entries can be deleted (build 107)
	none,	// loading: nothing to do
};
hint_kind hint_this_frame = hint_kind::menu;

gr_fade_level fade_for(const float alpha)
{
	return gr_fade_level{static_cast<uint8_t>(std::clamp(std::lround((1 - alpha) * (GR_FADE_LEVELS - 1)), 0L, static_cast<long>(GR_FADE_LEVELS - 1)))};
}

// The reminder: each button's name (lighter) and what it does (dimmer), in
// Descent's small font, across the strip's middle, quiet greys.
void draw_hint(const hint_kind kind)
{
	struct pair
	{
		const char *button, *action;
	};
	static constexpr pair menu[] = {{"Trigger:", "choose"}, {"Stick:", "move"}, {"A:", "select"}, {"B:", "back"}};
	static constexpr pair briefing[] = {{"Trigger or A:", "next"}, {"B:", "skip"}};
	static constexpr pair graphics[] = {{"Trigger:", "choose, or drag a slider"}, {"Stick:", "move, and left or right to change"}, {"B:", "back"}};
	/* (Build 107; playtest: the credits' "press any button" "overlaps the
	 * screen rather than sitting below it as it should") Under the panel. */
	static constexpr pair credits[] = {{"Any button:", "back to the menu"}};
	/* (Build 107; playtest: delete pilots and saved games "maybe a long
	 * press of something, and it's mentioned in the control instructions on
	 * the bottom") */
	static constexpr pair deletable[] = {{"Trigger:", "choose"}, {"Stick:", "move"}, {"A:", "select"}, {"B:", "back"}, {"Hold grip:", "delete"}};
	const pair *pairs = menu;
	int count = static_cast<int>(std::size(menu));
	switch (kind)
	{
		case hint_kind::none:
		case hint_kind::passive:	// (build 103, playtest: not on the title screens; nor the other screens where any button goes on)
			return;
		case hint_kind::briefing:
			pairs = briefing;
			count = static_cast<int>(std::size(briefing));
			break;
		case hint_kind::graphics:
			pairs = graphics;
			count = static_cast<int>(std::size(graphics));
			break;
		case hint_kind::credits:
			pairs = credits;
			count = static_cast<int>(std::size(credits));
			break;
		case hint_kind::deletable:
			pairs = deletable;
			count = static_cast<int>(std::size(deletable));
			break;
		case hint_kind::menu:
			break;
	}
	if (!dqvr_hint_begin())
		return;
	auto &canvas = grd_curscreen->sc_canvas;
	const grs_font &font = *GAME_FONT;
	const int space = static_cast<int>(gr_get_string_size(font, " ").width), gap = 6 * space;
	int total = 0;
	for (int i = 0; i < count; ++i)
		total += static_cast<int>(gr_get_string_size(font, pairs[i].button).width + gr_get_string_size(font, pairs[i].action).width) + space + (i ? gap : 0);
	int x = (DQVR_KEYBOARD_WIDTH - total) / 2;
	const int y = (DQVR_HINT_HEIGHT - static_cast<int>(gr_get_string_size(font, "Ag").height)) / 2;
	for (int i = 0; i < count; ++i)
	{
		if (i)
			x += gap;
		// (Build 103) White and mid grey: dqvr shows their brightness in its
		// own grey (HINT_COLOUR), whatever the palette.
		gr_set_fontcolor(canvas, BM_XRGB(31, 31, 31), TRANSPARENCY_COLOR);
		gr_string(canvas, font, x, y, pairs[i].button);
		x += static_cast<int>(gr_get_string_size(font, pairs[i].button).width) + space;
		gr_set_fontcolor(canvas, BM_XRGB(18, 18, 18), TRANSPARENCY_COLOR);
		gr_string(canvas, font, x, y, pairs[i].action);
		x += static_cast<int>(gr_get_string_size(font, pairs[i].action).width);
	}
	dqvr_hint_end();
}

void draw_keyboard()
{
	auto &canvas = grd_curscreen->sc_canvas;
	nm_draw_background(canvas, 0, 0, DQVR_KEYBOARD_WIDTH - 1, DQVR_KEYBOARD_HEIGHT - 1);
	const auto &k = keys();
	for (std::size_t i = 0; i < k.size(); ++i)
	{
		const bool hover = static_cast<int>(i) == hover_key;
		const bool pressed = hover && key_held;
		const int x1 = k[i].x, y1 = k[i].y, x2 = k[i].x + k[i].w - 1, y2 = k[i].y + KB_KEY_H - 1;
		gr_settransblend(canvas, gr_fade_level{static_cast<uint8_t>(pressed ? 6 : hover ? 12 : 18)}, gr_blend::normal);
		gr_urect(canvas, x1, y1, x2, y2, pressed ? BM_XRGB(20, 20, 31) : hover ? BM_XRGB(10, 10, 20) : BM_XRGB(0, 0, 3));
		gr_settransblend(canvas, GR_FADE_OFF, gr_blend::normal);
		gr_ubox(canvas, x1, y1, x2, y2, hover ? BM_XRGB(28, 28, 31) : BM_XRGB(9, 9, 13));
		descentquest_bevel(canvas, x1 + 1, y1 + 1, x2 - 1, y2 - 1, 4, pressed);	// (build 102) raised; pressed, sunk
		const grs_font &font = hover ? *MEDIUM2_FONT : *MEDIUM1_FONT;
		const auto size = gr_get_string_size(font, k[i].label);
		gr_string(canvas, font, x1 + (k[i].w - static_cast<int>(size.width)) / 2, y1 + (KB_KEY_H - static_cast<int>(size.height)) / 2, k[i].label);
	}
}

}

// --- Each event poll -----------------------------------------------------------

window_event_result descentquest_vr_events()
{
	window_event_result result = window_event_result::ignored;
	static bool mouse_held = false;	// a click begun on the screen, not yet let go
	static bool trigger_was_down = false;
	static int last_x = INT_MIN, last_y = INT_MIN;
	/* Build 104 (playtest: "Credits in the menu don't work"): a click can open
	 * a window that runs the events itself until it closes (the credits:
	 * event_process_all; every blocking menu: run_blocking_newmenu, as New
	 * Game's level and Load Game's list), which comes back here while this
	 * poll is handing out that click: the trigger, not yet marked let go,
	 * was let go again, and the credits closed on that second mouse-up at
	 * once. The state is now updated before each event is sent, so a poll
	 * inside a poll sees the click done. (Build 104 also sent nothing from a
	 * poll inside a poll: that left every blocking menu without the
	 * controllers, New Game and Load Game stuck; build 105 takes it out.) */
	bool active = false;
	for (int key; (key = dqvr_next_key()) != 0;)
	{
		result = std::max(press_dqvr_key(key), result);
		active = true;
	}
	dqvr_pointer_t p;
	if (!dqvr_pointer(&p))
	{
		// The game's view: the controllers fly the ship.
		if (mouse_held)
			result = std::max(mouse_button(false), result);
		mouse_held = key_held = trigger_was_down = false;
		hover_key = -1;
		last_x = last_y = INT_MIN;
		if (active)
			keyd_time_when_last_pressed = timer_query();
		return result;
	}
	if (p.on == DQVR_POINTER_SCREEN)
	{
		const int x = static_cast<int>(std::lround(p.x)), y = static_cast<int>(std::lround(p.y));
		if (x != last_x || y != last_y)
		{
			last_x = x;
			last_y = y;
			result = std::max(descentquest_mouse_to(x, y), result);
			active = true;
		}
	}
	hover_key = p.on == DQVR_POINTER_KEYBOARD ? key_at(p.x, p.y) : -1;
	const bool down = p.down != 0;
	if (down && !trigger_was_down)
	{
		trigger_was_down = true;
		// Pulled: a click on the screen, or a key on the keyboard.
		if (p.on == DQVR_POINTER_SCREEN)
		{
			mouse_held = true;
			result = std::max(mouse_button(true), result);
		}
		else if (p.on == DQVR_POINTER_KEYBOARD && hover_key >= 0)
		{
			const auto &k = keys()[hover_key];
			key_held = true;
			result = std::max(press_key(k.sym, k.code), result);
			dqvr_pointer_tick();
		}
		active = true;
	}
	else if (!down && trigger_was_down)
	{
		trigger_was_down = false;
		const bool was_held = mouse_held;
		mouse_held = key_held = false;
		if (was_held)
			result = std::max(mouse_button(false), result);
		active = true;
	}
	// (No "trigger_was_down = down" after: each edge set it before sending
	// its event, and a poll inside one of those may have moved it on.)
	// Pointing counts as using the menus: the main menu's demo waits.
	if (active)
		keyd_time_when_last_pressed = timer_query();
	return result;
}

void descentquest_note_typing()
{
	typing_this_frame = true;
}

void descentquest_note_passive()
{
	passive_this_frame = true;
	hint_this_frame = hint_kind::passive;
}

float DescentQuest_text_dim = 1;	/* (build 107, font.cpp) */

const char *descentquest_unavailable_text()
{
	static const char text[] = "Recorded (not available)";
	return text;
}

const char *descentquest_unavailable_hires_text()
{
	static const char text[] = "High-res (not available)";
	return text;
}

bool descentquest_is_unavailable_text(const char *const text)
{
	return text == descentquest_unavailable_text() || text == descentquest_unavailable_hires_text();
}

const char *descentquest_centered_text()
{
	static const char start[] = "Start";
	return start;
}

void descentquest_note_credits()
{
	passive_this_frame = true;
	hint_this_frame = hint_kind::credits;
}

void descentquest_note_deletable()
{
	if (hint_this_frame == hint_kind::menu)
		hint_this_frame = hint_kind::deletable;
}

void descentquest_note_briefing()
{
	passive_this_frame = true;
	hint_this_frame = hint_kind::briefing;
}

void descentquest_note_loading()
{
	passive_this_frame = true;
	hint_this_frame = hint_kind::none;
	dqvr_note_loading_screen();	/* (build 120: kept up while the level warms up) */
}

bool descentquest_menu_covered(window &w)
{
	for (window *above = window_get_next(w); above; above = window_get_next(*above))
		if (above->is_visible())
			return true;
	return false;
}

void descentquest_bevel(grs_canvas &canvas, const int x1, const int y1, const int x2, const int y2, int width, const bool pressed)
{
	width = std::min(width, std::min(x2 - x1, y2 - y1) / 2);
	const color_palette_index light = BM_XRGB(31, 31, 31), dark = BM_XRGB(0, 0, 0);
	for (int k = 0; k < width; ++k)
	{
		// Strongest at the edge, gone at `width` in: the lit edges fainter
		// than the shaded (light from the upper left, a raised box). Build
		// 103 (playtest: "i could not see it much if at all"): stronger, the
		// lit edge 0.45 (from 0.24) easing in, the shaded 0.75 (from 0.55).
		const float t = 1 - static_cast<float>(k) / width;
		const float lit = 0.45f * std::pow(t, 1.5f), shade = 0.75f * std::pow(t, 1.2f);
		gr_settransblend(canvas, fade_for(pressed ? shade : lit), gr_blend::normal);
		gr_urect(canvas, x1 + k, y1 + k, x2 - k - 1, y1 + k, pressed ? dark : light);	// top
		gr_urect(canvas, x1 + k, y1 + k + 1, x1 + k, y2 - k - 1, pressed ? dark : light);	// left
		gr_settransblend(canvas, fade_for(pressed ? lit : shade), gr_blend::normal);
		gr_urect(canvas, x1 + k, y2 - k, x2 - k, y2 - k, pressed ? light : dark);	// bottom
		gr_urect(canvas, x2 - k, y1 + k, x2 - k, y2 - k - 1, pressed ? light : dark);	// right
	}
	gr_settransblend(canvas, GR_FADE_OFF, gr_blend::normal);
}

void descentquest_draw_vr_overlays()
{
	dqvr_set_screen_passive(passive_this_frame);
	passive_this_frame = false;
	const bool typing = typing_this_frame;
	typing_this_frame = false;
	const hint_kind hint = hint_this_frame;
	hint_this_frame = hint_kind::menu;
	if (!typing)
	{
		hover_key = -1;
		draw_hint(hint);
		return;
	}
	if (!dqvr_keyboard_begin())
		return;
	draw_keyboard();
	dqvr_keyboard_end();
}

// --- The Testing menu ----------------------------------------------------------

// What is there only for testing, to be taken out (playtest, build 72): the
// loadout with every weapon (build 42's), and the effects probe (until build
// 72, the menu button held 3 s). From build 95 also: cloaked and invulnerable
// at will (until turned off; not saved), and the weapon screens' layout (from
// build 108 in Gameplay, menu.cpp). The every-weapon loadout isn't saved from
// build 108 either (playtest: off unless turned on). Build 113: every level
// in New Game (menu.cpp's level slider), off at each start too.
// Build 120 (playtest: "keep the testing menu in the final game, but hide
// it"): titled "Dev mode (spoilers)", and in Options only with dev mode on
// (Gameplay's tick, after a warning: menu.cpp). The effects probe's line
// gone (its code kept, dqvr_request_probe; no button starts it); a tick for
// the split view (ours left, Descent's right) instead, which the left menu
// button held 3 s went through until now (no longer).
namespace {

struct testing_menu_items
{
	enum
	{
		any_level,	/* (build 130: first; playtest: "more logical") */
		all_weapons,
		all_keys,
		cloak,
		invulnerable,
		cloak_30,
		invulnerable_30,
		split,
		blank,
		screenshot_note,
		count
	};
	std::array<newmenu_item, count> m;
	testing_menu_items()
	{
		nm_set_item_checkbox(m[any_level], "Every level in New Game", dqvr_settings()->test_any_level);
		nm_set_item_checkbox(m[all_weapons], "Every weapon on new ships", dqvr_settings()->test_all_weapons);
		/* Build 129 (playtest: "a toggle for 'Grant all keycards' - if
		 * toggled on, you have all the access cards already"; game.cpp).
		 * Build 130: "Every access card", as the lines beside it. */
		nm_set_item_checkbox(m[all_keys], "Every access card", dqvr_test_all_keys());
		nm_set_item_checkbox(m[cloak], "Cloaked (until turned off)", dqvr_test_cloak());
		nm_set_item_checkbox(m[invulnerable], "Invulnerable (until turned off)", dqvr_test_invulnerable());
		/* Build 98: one of each as a pickup gives it, 30 s, running out as
		 * it would (the blink, the end); build 99: starting 3 s after the
		 * menu is left, so its start is seen (game.cpp). */
		nm_set_item_menu(m[cloak_30], "Cloak for 30 s (3 s after leaving)");
		nm_set_item_menu(m[invulnerable_30], "Invulnerable for 30 s (3 s after leaving)");
		/* Build 125 (playtest: should say "Remastered on the left, original
		 * on the right"): as short as the menu's width allows. */
		nm_set_item_checkbox(m[split], "Split: Remastered left, original right", dqvr_split_view());
		/* Build 128 (playtest: with screenshots only in dev mode, "add a
		 * sentence in the dev mode menu to say that holding the menu button
		 * for [x] seconds captures screenshot"; dqvr.cpp, track_menu). */
		nm_set_item_text(m[blank], "");
		nm_set_item_text(m[screenshot_note], "Screenshot: hold the menu button 1 s");
	}
};

/* Build 127: the ticks kept in the pilot's file as they change (playsave.cpp
 * puts them back as the pilot is read). */
void save_dev_toggles()
{
	const auto toggles = static_cast<uint8_t>(dqvr_dev_toggles());
	if (PlayerCfg.DescentQuestDevToggles == toggles)
		return;
	PlayerCfg.DescentQuestDevToggles = toggles;
	write_player_file();
}

struct testing_menu : testing_menu_items, newmenu
{
	testing_menu(grs_canvas &src) :
		newmenu(menu_title{nullptr}, menu_subtitle{"Dev mode (spoilers)"}, menu_filename{nullptr}, tiny_mode_flag::normal, tab_processing_flag::ignore, adjusted_citem::create(m, 0), src)
	{
	}
	virtual window_event_result event_handler(const d_event &event) override;
};

window_event_result testing_menu::event_handler(const d_event &event)
{
	switch (event.type)
	{
		case event_type::newmenu_changed:
		{
			const auto citem = static_cast<const d_change_event &>(event).citem;
			if (citem == all_weapons)
				dqvr_set_test_all_weapons(m[all_weapons].value);
			else if (citem == all_keys)
				dqvr_set_test_all_keys(m[all_keys].value);
			else if (citem == any_level)
				dqvr_set_test_any_level(m[any_level].value);
			else if (citem == cloak)
				dqvr_set_test_cloak(m[cloak].value);
			else if (citem == invulnerable)
				dqvr_set_test_invulnerable(m[invulnerable].value);
			else if (citem == split)
				dqvr_set_split_view(m[split].value);
			save_dev_toggles();
			break;
		}
		case event_type::newmenu_selected:
			if (const auto citem = static_cast<const d_select_event &>(event).citem; citem == cloak_30 || citem == invulnerable_30)
			{
				// Its "until turned off" line off (else it would be renewed).
				const bool is_cloak = citem == cloak_30;
				auto &held = m[is_cloak ? cloak : invulnerable];
				held.value = 0;
				(is_cloak ? dqvr_set_test_cloak : dqvr_set_test_invulnerable)(0);
				save_dev_toggles();
				dqvr_request_test_power(is_cloak ? DQVR_TEST_CLOAK : DQVR_TEST_INVULNERABLE);
				return window_event_result::handled;	// stay in the menu: given as the game goes on
			}
			return window_event_result::handled;	// stay in the menu
		case event_type::window_close:
			dqvr_set_test_all_weapons(m[all_weapons].value);
			dqvr_set_test_all_keys(m[all_keys].value);
			dqvr_set_test_any_level(m[any_level].value);
			dqvr_set_test_cloak(m[cloak].value);
			dqvr_set_test_invulnerable(m[invulnerable].value);
			save_dev_toggles();
			break;
		default:
			break;
	}
	return newmenu::event_handler(event);
}

}

void descentquest_testing_menu()
{
	auto menu = window_create<testing_menu>(grd_curscreen->sc_canvas);
	(void)menu;
}

// --- The Graphics page -----------------------------------------------------------

// dxx-reality.ini's graphics settings (playtest, build 72's plan): sliders
// where a setting has a range, switches where it is on or off, each row with
// a reset to its default, and a reset for all; changes take effect as they
// are made (dqvr_settings_changed), except those marked, when the game next
// starts. On the panel, as the other menus (build 102: until then, in
// flight it was shown over the game's view, low and smaller, so what it
// changes could be seen; playtesting didn't find it there). In Descent's
// menu box, fonts and check boxes, on six tabs; its own window rather than
// a newmenu, which has no room for a value and a reset on a row (and whose
// slider glyphs grow a step at a time: 21 steps would not fit).
namespace {

template <typename T>
T to_field(const float v)
{
	if constexpr (std::is_integral_v<T>)
		return static_cast<T>(std::lround(v));
	else
		return v;
}

#define DQ_FIELD(F)	\
	[](const dqvr_settings_t &s) { return static_cast<float>(s.F); },	\
	[](dqvr_settings_t &s, const float v) { s.F = to_field<decltype(s.F)>(v); }

enum class takes_effect : uint8_t
{
	now,
	on_restart,
	relief,	// now, unless relief and shine were both off as the game started (their maps aren't made then)
};

struct graphics_row
{
	const char *label;
	float (*get)(const dqvr_settings_t &);
	void (*set)(dqvr_settings_t &, float);
	// A switch (step 0, no choices), a slider from lo to hi by step, or a
	// choice of values (choices, names).
	float lo, hi, step;
	const float *choices;
	uint8_t nchoices;
	const char *const *names;
	const char *format;	// its value shown (times scale); for 0, zero_name if any
	float scale;
	const char *zero_name;
	takes_effect when;
};

constexpr float aa_values[] = {0, 2, 4};
constexpr const char *aa_names[] = {"Off", "2x", "4x"};
constexpr float aniso_values[] = {0, 2, 4, 8, 16};
constexpr const char *aniso_names[] = {"Off", "2x", "4x", "8x", "16x"};
constexpr float upscale_values[] = {1, 2, 4};
constexpr const char *upscale_names[] = {"Off", "2x", "4x"};
constexpr float foveation_values[] = {0, 1, 2, 3};
constexpr const char *foveation_names[] = {"Off", "Low", "Medium", "High"};
/* (Build 147) The eye images' size, a share of the headset's recommended
 * size: lower is softer and lighter on the GPU (for Quest 2's frame rate,
 * or a steadier one on Quest 3). */
constexpr float resolution_values[] = {80, 85, 90, 100};
constexpr const char *resolution_names[] = {"80%", "85%", "90%", "100%"};

const graphics_row lighting_rows[] = {
	{"Light per pixel", DQ_FIELD(pixel_lighting), 0, 1, 0, nullptr, 0, nullptr, nullptr, 1, nullptr, takes_effect::now},
	{"Colored light", DQ_FIELD(colored_light), 0, 1, 0, nullptr, 0, nullptr, nullptr, 1, nullptr, takes_effect::now},
	{"Shot lighting", DQ_FIELD(dynamic_light), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
	{"Robot lighting", DQ_FIELD(object_light), 0, 3, 0.25f, nullptr, 0, nullptr, "%.2f", 1, "Descent's", takes_effect::now},
	{"Glow", DQ_FIELD(glow), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
	{"Door lights", DQ_FIELD(door_lights), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
};
const graphics_row surface_rows[] = {
	{"Relief", DQ_FIELD(bump), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::relief},
	{"Shine", DQ_FIELD(shine), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::relief},
	{"Corner shading", DQ_FIELD(corners), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
	{"Softened edges", DQ_FIELD(edges), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
	{"Particles", DQ_FIELD(particles), 0, 2, 0.1f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
	{"Lava shimmer", DQ_FIELD(surface_motion), 0, 1, 0, nullptr, 0, nullptr, nullptr, 1, nullptr, takes_effect::now},
};
/* (Build 111: no World scale; the cockpit is modelled at the default.)
 * (Build 125: the gunsight's rows moved to the Graphics menu's first
 * screen, so they are there in the Original look too; this tab, View until
 * then, is the haze's.) */
const graphics_row haze_rows[] = {
	{"Haze", DQ_FIELD(haze), 0, 1, 0, nullptr, 0, nullptr, nullptr, 1, nullptr, takes_effect::now},
	{"Haze distance", DQ_FIELD(haze_distance), 10, 50, 2, nullptr, 0, nullptr, "%.0f m", 1, nullptr, takes_effect::now},
	{"Haze strength", DQ_FIELD(haze_strength), 0, 1, 0.05f, nullptr, 0, nullptr, "%.2f", 1, nullptr, takes_effect::now},
};
// (Build 103: the 3D cockpit, the flat HUD or none are chosen on the Graphics
// menu's first screen.)
// (Build 113: "Screen glare", the dashboard screens' glass, apart from the
// windows'; the windows' rows named as such, from "Glass".)
const graphics_row cockpit_rows[] = {
	{"Window tint", DQ_FIELD(glass_tint), 0, 0.1f, 0.005f, nullptr, 0, nullptr, "%.1f%%", 100, nullptr, takes_effect::now},
	{"Window glare", DQ_FIELD(glass_glare), 0, 0.1f, 0.005f, nullptr, 0, nullptr, "%.1f%%", 100, nullptr, takes_effect::now},
	{"Screen glare", DQ_FIELD(screen_glare), 0, 2, 0.1f, nullptr, 0, nullptr, "%.0f%%", 100, "Off", takes_effect::now},
	/* (Build 125, playtest: "Cloaked cockpit" named "Cloak opacity", and
	 * the force field's strength beside it.) */
	{"Cloak opacity", DQ_FIELD(cloak_cockpit), 0.1f, 1, 0.05f, nullptr, 0, nullptr, "%.0f%%", 100, nullptr, takes_effect::now},
	{"Invul. opacity", DQ_FIELD(invulnerable_glow), 0, 1.5f, 0.1f, nullptr, 0, nullptr, "%.0f%%", 100, "Off", takes_effect::now},
};
const graphics_row quality_rows[] = {
	{"Resolution", DQ_FIELD(resolution), 80, 100, 0, resolution_values, 4, resolution_names, nullptr, 1, nullptr, takes_effect::on_restart},
	{"Anti-aliasing", DQ_FIELD(anti_aliasing), 0, 4, 0, aa_values, 3, aa_names, nullptr, 1, nullptr, takes_effect::on_restart},
	{"Anisotropic", DQ_FIELD(anisotropic_filtering), 0, 16, 0, aniso_values, 5, aniso_names, nullptr, 1, nullptr, takes_effect::on_restart},
	{"Upscaling", DQ_FIELD(texture_upscale), 1, 4, 0, upscale_values, 3, upscale_names, nullptr, 1, nullptr, takes_effect::on_restart},
	/* (From build 90 the foveation changes as the game runs: now.) */
	{"Foveation", DQ_FIELD(foveation), 0, 3, 0, foveation_values, 4, foveation_names, nullptr, 1, nullptr, takes_effect::now},
};
/* The steady frame rate and a level's warm-up (build 90; dqvr.cpp, "steady
 * frame rate"): how busy the GPU may get before detail is eased, how far
 * each kind may be eased, and how long a level may be held to warm up. */
constexpr float more_foveation_values[] = {0, 1, 2};
constexpr const char *more_foveation_names[] = {"Never", "1 step", "2 steps"};
const graphics_row smooth_rows[] = {
	{"Steady 90 fps", DQ_FIELD(steady), 0, 1, 0, nullptr, 0, nullptr, nullptr, 1, nullptr, takes_effect::now},
	{"GPU aim", DQ_FIELD(steady_aim), 9, 11, 0.25f, nullptr, 0, nullptr, "%.2f ms", 1, nullptr, takes_effect::now},
	{"Dim lights", DQ_FIELD(steady_lights), 0, 1, 0.1f, nullptr, 0, nullptr, "%.0f%%", 100, "Never", takes_effect::now},
	{"Distant relief", DQ_FIELD(steady_relief), 0, 1, 0.1f, nullptr, 0, nullptr, "%.0f%%", 100, "Never", takes_effect::now},
	{"More foveation", DQ_FIELD(steady_foveation), 0, 2, 0, more_foveation_values, 3, more_foveation_names, nullptr, 1, nullptr, takes_effect::now},
	{"Level warm-up", DQ_FIELD(level_warmup), 0, 5, 0.5f, nullptr, 0, nullptr, "%.1f s", 1, "Off", takes_effect::now},
};

#undef DQ_FIELD

struct graphics_tab
{
	const char *name;
	const graphics_row *rows;
	uint8_t count;
};
const graphics_tab graphics_tabs[] = {
	{"Lighting", lighting_rows, std::size(lighting_rows)},
	{"Surfaces", surface_rows, std::size(surface_rows)},
	{"Haze", haze_rows, std::size(haze_rows)},
	{"Cockpit", cockpit_rows, std::size(cockpit_rows)},
	{"Quality", quality_rows, std::size(quality_rows)},
	{"Smooth", smooth_rows, std::size(smooth_rows)},
};
constexpr int GRAPHICS_TABS = std::size(graphics_tabs);
constexpr int GRAPHICS_MOST_ROWS = 7;

bool is_switch(const graphics_row &r)
{
	return r.step == 0 && !r.choices;
}

int row_steps(const graphics_row &r)
{
	if (r.choices)
		return r.nchoices;
	if (is_switch(r))
		return 2;
	return static_cast<int>(std::lround((r.hi - r.lo) / r.step)) + 1;
}

// The step nearest a value (a default between steps shows at the nearest).
int row_index(const graphics_row &r, const float v)
{
	if (r.choices)
	{
		int best = 0;
		for (int i = 1; i < r.nchoices; ++i)
			if (std::fabs(r.choices[i] - v) < std::fabs(r.choices[best] - v))
				best = i;
		return best;
	}
	if (is_switch(r))
		return v != 0;
	return std::clamp(static_cast<int>(std::lround((v - r.lo) / r.step)), 0, row_steps(r) - 1);
}

float row_value(const graphics_row &r, const int i)
{
	if (r.choices)
		return r.choices[std::clamp(i, 0, r.nchoices - 1)];
	if (is_switch(r))
		return i != 0;
	return r.lo + std::clamp(i, 0, row_steps(r) - 1) * r.step;
}

// Where a value lies along its slider, 0..1 (between steps for a default).
float row_fraction(const graphics_row &r, const float v)
{
	if (r.choices)
		return r.nchoices > 1 ? static_cast<float>(row_index(r, v)) / (r.nchoices - 1) : 0.0f;
	return std::clamp((v - r.lo) / (r.hi - r.lo), 0.0f, 1.0f);
}

void row_text(const graphics_row &r, const float v, char (&out)[32])
{
	if (is_switch(r))
		std::snprintf(out, sizeof(out), "%s", v != 0 ? "On" : "Off");
	else if (r.choices)
		std::snprintf(out, sizeof(out), "%s", r.names[row_index(r, v)]);
	else if (r.zero_name && v <= 0)
		std::snprintf(out, sizeof(out), "%s", r.zero_name);
	else
		std::snprintf(out, sizeof(out), r.format, v * r.scale);
}

bool at_default(const graphics_row &r)
{
	return std::fabs(r.get(*dqvr_settings_for_edit()) - r.get(*dqvr_settings_defaults())) < 1e-4f;
}

// Waiting for the game to start again: a setting that takes effect then,
// changed from what it started with.
bool waits_for_restart(const graphics_row &r)
{
	const dqvr_settings_t &start = *dqvr_settings_at_start();
	bool later = r.when == takes_effect::on_restart;
	if (r.when == takes_effect::relief)
		later = !(start.bump > 0) && !(start.shine > 0);
	return later && std::fabs(r.get(*dqvr_settings_for_edit()) - r.get(start)) > 1e-4f;
}

void put_into_effect()
{
	dqvr_settings_changed();
	// Rebirth's own copy, which kconfig refreshes only while the game runs
	// (not under a menu).
	PlayerCfg.DynLightColor = dqvr_settings_for_edit()->colored_light;
	// (Build 103) Rebirth's cockpit mode follows the 3D cockpit or flat HUD
	// at once, in flight too (as F3 would: select_cockpit); playsave.cpp
	// sets it as each level starts. Until build 102, from the next start.
	const auto mode = dqvr_settings_for_edit()->cockpit ? cockpit_mode_t::full_cockpit : cockpit_mode_t::status_bar;
	PlayerCfg.CockpitMode[0] = mode;
	if (Game_wind)
		select_cockpit(mode);
}

int text_width(const grs_font &font, const char *s)
{
	return static_cast<int>(gr_get_string_size(font, s).width);
}

int text_height(const grs_font &font)
{
	return static_cast<int>(gr_get_string_size(font, "Ag").height);
}

// What the pointer or the sticks are on.
enum class graphics_part : uint8_t
{
	none,
	tab,
	row,	// its label or its control
	reset,	// a row's reset
	reset_all,
	done,
};

// In the window's pixels (Rebirth's screen's, 1024x640), from the fonts'
// sizes (with the hires fonts, Descent's menu font is 32 pixels tall: the
// page is about 970 by 470).
struct graphics_layout
{
	int w = 0, h = 0;
	int margin = 0, line = 0, small_line = 0, row_h = 0;
	int title_y = 0, tabs_y = 0, rows_y = 0, footer_y = 0, help_y = 0;
	int label_x = 0, control_x = 0, track_w = 0, value_x = 0, star_x = 0, reset_x = 0, reset_w = 0;
	int tab_x[GRAPHICS_TABS] = {}, tab_w[GRAPHICS_TABS] = {};
	int reset_all_x = 0, reset_all_w = 0, done_x = 0, done_w = 0;
};

graphics_layout make_graphics_layout()
{
	graphics_layout L;
	const grs_font &medium = *MEDIUM1_FONT, &title = *MEDIUM3_FONT, &small = *GAME_FONT;
	L.line = text_height(medium);
	L.small_line = text_height(small);
	L.row_h = L.line * 5 / 4;
	// (Build 105; playtest: "make the settings window a little taller as the
	// title Graphics at the top overlaps a bit too much over the border")
	// clear of the box's bevel all round, by a quarter of a line.
	const int bevel = descentquest_menu_bevel();
	L.margin = std::max(L.line * 3 / 4, bevel + L.line / 4);
	int label_w = 0, value_w = 0;
	for (const auto &tab : graphics_tabs)
		for (int i = 0; i < tab.count; ++i)
		{
			const auto &r = tab.rows[i];
			label_w = std::max(label_w, text_width(medium, r.label));
			char text[32];
			for (int k = 0; k < row_steps(r); ++k)
			{
				row_text(r, row_value(r, k), text);
				value_w = std::max(value_w, text_width(medium, text));
			}
			if (r.zero_name)
				value_w = std::max(value_w, text_width(medium, r.zero_name));
		}
	L.label_x = L.margin;
	L.control_x = L.label_x + label_w + L.line * 3 / 4;
	L.track_w = L.line * 15 / 2;
	L.value_x = L.control_x + L.track_w + L.line / 2;
	L.star_x = L.value_x + value_w + 2;
	L.reset_x = L.star_x + text_width(small, " *") + L.line / 4;
	L.reset_w = text_width(small, "Reset") + L.line / 2;
	L.w = std::min(L.reset_x + L.reset_w + L.margin, static_cast<int>(SWIDTH) - 8);
	// The title, the tabs, the most rows a tab has, Reset all and Done, two
	// lines of help.
	const int space = L.line / 4;
	L.title_y = bevel + space;
	L.tabs_y = L.title_y + text_height(title) + space;
	L.rows_y = L.tabs_y + L.row_h + space;
	L.footer_y = L.rows_y + GRAPHICS_MOST_ROWS * L.row_h + space;
	L.help_y = L.footer_y + L.row_h + space;
	L.h = L.help_y + L.small_line + bevel + space;	// (build 102: the restart note; the controls are on the reminder)
	// The tabs across, evenly spread. Build 104 (playtest: "the box is not big
	// enough to fit all the tabs so the last tab sticks out"): the page as
	// wide as the tabs need (each its name and a line's room round it), and
	// if the screen is narrower than that, the room round them less.
	{
		int names = 0;
		for (int t = 0; t < GRAPHICS_TABS; ++t)
			names += text_width(medium, graphics_tabs[t].name);
		const int widest = static_cast<int>(SWIDTH) - 8;
		const int room = std::clamp((widest - 2 * L.margin - names) / GRAPHICS_TABS, L.line / 4, L.line);
		L.w = std::min(std::max(L.w, names + room * GRAPHICS_TABS + 2 * L.margin), widest);
		int total = 0;
		for (int t = 0; t < GRAPHICS_TABS; ++t)
			total += (L.tab_w[t] = text_width(medium, graphics_tabs[t].name) + room);
		const int spare = std::max(0, L.w - 2 * L.margin - total) / GRAPHICS_TABS;
		int x = L.margin + spare / 2;
		for (int t = 0; t < GRAPHICS_TABS; ++t)
		{
			L.tab_x[t] = x;
			x += L.tab_w[t] + spare;
		}
	}
	L.reset_all_w = text_width(medium, "Reset all") + L.line;
	L.done_w = text_width(medium, "Done") + 2 * L.line;
	L.reset_all_x = L.w / 2 - L.line / 2 - L.reset_all_w;
	L.done_x = L.w / 2 + L.line / 2;
	return L;
}

struct graphics_menu : window
{
	graphics_layout L;
	bool over_game;	// opened in flight: shown over the game's view
	int tab = 0;
	graphics_part focus = graphics_part::row;	// the sticks' place (and the pointer's)
	int focus_row = 0;	// the row, or the tab, focused
	bool focus_done = true;	// in the footer: Done (else Reset all)
	graphics_part hover = graphics_part::none;	// the pointer's
	int hover_index = -1;
	int dragging = -1;	// a slider's row held with the trigger
	bool changed = false;
	graphics_menu(grs_canvas &src, const graphics_layout &layout, const bool over, const int y) :
		window(src, (SWIDTH - layout.w) / 2, y, layout.w, layout.h), L(layout), over_game(over)
	{
	}
	virtual window_event_result event_handler(const d_event &event) override;
	const graphics_tab &current() const
	{
		return graphics_tabs[tab];
	}
	void set_index(int row, int index);
	void reset_row(int row);
	void reset_all();
	void draw();
	graphics_part hit(int x, int y, int &index) const;
	int slider_index_at(int row, int x) const;
	window_event_result key(int k);
	window_event_result press(graphics_part part, int index, int x);
};

void graphics_menu::set_index(const int row, const int index)
{
	const auto &r = current().rows[row];
	auto &s = *dqvr_settings_for_edit();
	const int now = row_index(r, r.get(s));
	const int next = std::clamp(index, 0, row_steps(r) - 1);
	// A value between the steps (a default) changes only when moved off it.
	if (next == now && std::fabs(r.get(s) - row_value(r, now)) < 1e-4f)
		return;
	r.set(s, row_value(r, next));
	changed = true;
	put_into_effect();
	dqvr_pointer_tick();	// a light tap a step, as a detent
}

void graphics_menu::reset_row(const int row)
{
	const auto &r = current().rows[row];
	if (at_default(r))
		return;
	r.set(*dqvr_settings_for_edit(), r.get(*dqvr_settings_defaults()));
	changed = true;
	put_into_effect();
	dqvr_pointer_tick();
}

void graphics_menu::reset_all()
{
	if (nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_YES, TXT_NO),
		menu_subtitle{"Put every graphics setting\nback to its default?"}) != 0)
		return;
	auto &s = *dqvr_settings_for_edit();
	for (const auto &t : graphics_tabs)
		for (int i = 0; i < t.count; ++i)
			t.rows[i].set(s, t.rows[i].get(*dqvr_settings_defaults()));
	changed = true;
	put_into_effect();
	dqvr_settings_save();
}

// Which step of a row's slider is nearest x (the window's pixels).
int graphics_menu::slider_index_at(const int row, const int x) const
{
	const auto &r = current().rows[row];
	const int n = row_steps(r);
	const float along = std::clamp(static_cast<float>(x - L.control_x) / L.track_w, 0.0f, 1.0f);
	return std::clamp(static_cast<int>(std::lround(along * (n - 1))), 0, n - 1);
}

graphics_part graphics_menu::hit(const int x, const int y, int &index) const
{
	index = -1;
	if (y >= L.tabs_y && y < L.tabs_y + L.row_h)
		for (int t = 0; t < GRAPHICS_TABS; ++t)
			if (x >= L.tab_x[t] && x < L.tab_x[t] + L.tab_w[t])
			{
				index = t;
				return graphics_part::tab;
			}
	if (y >= L.rows_y && y < L.rows_y + current().count * L.row_h)
	{
		index = (y - L.rows_y) / L.row_h;
		if (x >= L.reset_x && x < L.reset_x + L.reset_w)
			return graphics_part::reset;
		// The label, the control, and a little past the slider's ends (to
		// reach them easily).
		if (x >= L.label_x && x < L.value_x)
			return graphics_part::row;
		index = -1;
	}
	if (y >= L.footer_y && y < L.footer_y + L.row_h)
	{
		if (x >= L.reset_all_x && x < L.reset_all_x + L.reset_all_w)
			return graphics_part::reset_all;
		if (x >= L.done_x && x < L.done_x + L.done_w)
			return graphics_part::done;
	}
	return graphics_part::none;
}

window_event_result graphics_menu::press(const graphics_part part, const int index, const int x)
{
	switch (part)
	{
		case graphics_part::tab:
			if (index != tab)
			{
				tab = index;
				dqvr_pointer_tick();
			}
			focus = graphics_part::tab;
			focus_row = index;
			break;
		case graphics_part::row:
		{
			const auto &r = current().rows[index];
			focus = graphics_part::row;
			focus_row = index;
			if (is_switch(r))
				set_index(index, r.get(*dqvr_settings_for_edit()) != 0 ? 0 : 1);
			else if (x >= L.control_x - L.line / 2)
			{
				dragging = index;
				set_index(index, slider_index_at(index, x));
			}
			break;
		}
		case graphics_part::reset:
			reset_row(index);
			break;
		case graphics_part::reset_all:
			reset_all();
			break;
		case graphics_part::done:
			return window_event_result::close;
		default:
			break;
	}
	return window_event_result::handled;
}

// The sticks (arrow keys), A (Enter) and B (Escape).
window_event_result graphics_menu::key(const int k)
{
	const int rows = current().count;
	switch (k)
	{
		case KEY_ESC:
			return window_event_result::close;
		case KEY_UP:
			if (focus == graphics_part::row)
			{
				if (focus_row > 0)
					--focus_row;
				else
				{
					focus = graphics_part::tab;
					focus_row = tab;
				}
			}
			else if (focus == graphics_part::reset_all || focus == graphics_part::done)
			{
				focus = graphics_part::row;
				focus_row = rows - 1;
			}
			return window_event_result::handled;
		case KEY_DOWN:
			if (focus == graphics_part::tab)
			{
				focus = graphics_part::row;
				focus_row = 0;
			}
			else if (focus == graphics_part::row)
			{
				if (focus_row < rows - 1)
					++focus_row;
				else
					focus = focus_done ? graphics_part::done : graphics_part::reset_all;
			}
			return window_event_result::handled;
		case KEY_LEFT:
		case KEY_RIGHT:
		{
			const int d = k == KEY_LEFT ? -1 : 1;
			if (focus == graphics_part::tab)
			{
				tab = (tab + d + GRAPHICS_TABS) % GRAPHICS_TABS;
				focus_row = tab;
			}
			else if (focus == graphics_part::row)
			{
				const auto &r = current().rows[focus_row];
				set_index(focus_row, row_index(r, r.get(*dqvr_settings_for_edit())) + d);
			}
			else if (focus == graphics_part::reset_all || focus == graphics_part::done)
			{
				focus_done = d > 0;
				focus = focus_done ? graphics_part::done : graphics_part::reset_all;
			}
			return window_event_result::handled;
		}
		case KEY_ENTER:
		case KEY_PADENTER:
			if (focus == graphics_part::row && is_switch(current().rows[focus_row]))
				return press(graphics_part::row, focus_row, L.control_x);
			if (focus == graphics_part::reset_all || focus == graphics_part::done)
				return press(focus, -1, 0);
			return window_event_result::handled;
		default:
			return window_event_result::ignored;
	}
}

void graphics_menu::draw()
{
	auto &screen = grd_curscreen->sc_canvas;
	const int x0 = w_canv.cv_bitmap.bm_x, y0 = w_canv.cv_bitmap.bm_y;
	// Under Reset all's question (build 102): only the question shows.
	if (descentquest_menu_covered(*this))
		return;
	// Over the game: only this box hides it (the menus under it too).
	if (over_game)
		dqvr_clear_screen();
	nm_draw_background(screen, x0, y0, x0 + L.w - 1, y0 + L.h - 1);
	hint_this_frame = hint_kind::graphics;
	auto &canvas = w_canv;
	const grs_font &medium = *MEDIUM1_FONT, &lit = *MEDIUM2_FONT, &title = *MEDIUM3_FONT, &small = *GAME_FONT;
	gr_string(canvas, title, 0x8000, L.title_y, "Graphics");
	const auto frame = [&canvas](int x1, int y1, int x2, int y2, color_palette_index c) {
		gr_ubox(canvas, x1, y1, x2, y2, c);
	};
	const auto fill = [&canvas](int x1, int y1, int x2, int y2, color_palette_index c) {
		gr_urect(canvas, x1, y1, x2, y2, c);
	};
	const auto shade = [&canvas](int x1, int y1, int x2, int y2, uint8_t fade, color_palette_index c) {
		gr_settransblend(canvas, gr_fade_level{fade}, gr_blend::normal);
		gr_urect(canvas, x1, y1, x2, y2, c);
		gr_settransblend(canvas, GR_FADE_OFF, gr_blend::normal);
	};
	// Descent's menu colours: gold for what is lit (kconfig's), greys.
	const color_palette_index gold = BM_XRGB(31, 27, 6), pale = BM_XRGB(24, 24, 28), mid = BM_XRGB(15, 15, 19), dark = BM_XRGB(7, 7, 10);
	const int text_dy = (L.row_h - L.line) / 2;
	// The tabs: the one shown boxed; the one pointed at or focused, lit.
	for (int t = 0; t < GRAPHICS_TABS; ++t)
	{
		const bool shown = t == tab;
		const bool lit_tab = (hover == graphics_part::tab && hover_index == t) || (focus == graphics_part::tab && focus_row == t);
		const int x1 = L.tab_x[t], y1 = L.tabs_y, x2 = x1 + L.tab_w[t] - 1, y2 = y1 + L.row_h - 1;
		if (shown)
		{
			shade(x1, y1, x2, y2, 20, BM_XRGB(4, 4, 10));
			frame(x1, y1, x2, y2, lit_tab ? gold : pale);
			descentquest_bevel(canvas, x1 + 1, y1 + 1, x2 - 1, y2 - 1, 3);
		}
		const grs_font &tab_font = shown || lit_tab ? lit : medium;
		gr_string(canvas, tab_font, x1 + (L.tab_w[t] - text_width(tab_font, graphics_tabs[t].name)) / 2, y1 + text_dy, graphics_tabs[t].name);	// (build 104: in the middle of its box)
	}
	// The rows: label, check box or slider, value, reset.
	const auto &tabd = current();
	bool pending = false;
	gr_set_fontcolor(canvas, pale, TRANSPARENCY_COLOR);
	for (int i = 0; i < tabd.count; ++i)
	{
		const auto &r = tabd.rows[i];
		const float v = r.get(*dqvr_settings_for_edit());
		const int top = L.rows_y + i * L.row_h, y = top + text_dy, middle = top + L.row_h / 2;
		const bool row_lit = (hover == graphics_part::row && hover_index == i) || (focus == graphics_part::row && focus_row == i) || dragging == i;
		const grs_font &font = row_lit ? lit : medium;
		gr_string(canvas, font, L.label_x, y, r.label);
		if (is_switch(r))
			gr_string(canvas, font, L.control_x, y, v != 0 ? CHECKED_CHECK_BOX : NORMAL_CHECK_BOX);
		else
		{
			// A track with a mark at each step (choices) or at the default,
			// filled up to the knob.
			const int x1 = L.control_x, x2 = x1 + L.track_w - 1;
			const int knob = x1 + static_cast<int>(std::lround(row_fraction(r, v) * (L.track_w - 1)));
			fill(x1, middle - 2, x2, middle + 1, dark);
			fill(x1, middle - 2, knob, middle + 1, row_lit ? gold : mid);
			if (r.choices)
				for (int k = 0; k < r.nchoices; ++k)
				{
					const int tx = x1 + static_cast<int>(std::lround(static_cast<float>(k) / (r.nchoices - 1) * (L.track_w - 1)));
					fill(tx - 1, middle - 6, tx, middle + 5, mid);
				}
			else
			{
				const int dx = x1 + static_cast<int>(std::lround(row_fraction(r, r.get(*dqvr_settings_defaults())) * (L.track_w - 1)));
				fill(dx - 1, middle - 7, dx, middle + 6, mid);
			}
			// (Build 105; playtest: the knobs "the height of those ... but
			// square", and the same in every menu: newmenu.cpp's the same.)
			const int kh = L.line * 2 / 3, kw = kh;
			fill(knob - kw / 2, middle - kh / 2, knob + kw / 2, middle + kh / 2, row_lit ? gold : pale);
			frame(knob - kw / 2, middle - kh / 2, knob + kw / 2, middle + kh / 2, dark);
			descentquest_bevel(canvas, knob - kw / 2 + 1, middle - kh / 2 + 1, knob + kw / 2 - 1, middle + kh / 2 - 1, 2);
		}
		char text[32];
		row_text(r, v, text);
		gr_string(canvas, font, L.value_x, y, text);
		if (waits_for_restart(r))
		{
			gr_string(canvas, small, L.star_x, top + (L.row_h - L.small_line) / 2, " *");
			pending = true;
		}
		// Reset: lit when pointed at; dim at the default.
		const int rx1 = L.reset_x, ry1 = top + L.row_h / 8, rx2 = rx1 + L.reset_w - 1, ry2 = top + L.row_h - 1 - L.row_h / 8;
		const bool idle = at_default(r);
		const bool reset_lit = !idle && hover == graphics_part::reset && hover_index == i;
		if (reset_lit)
			shade(rx1, ry1, rx2, ry2, 20, BM_XRGB(4, 4, 10));
		frame(rx1, ry1, rx2, ry2, idle ? dark : reset_lit ? gold : mid);
		if (!idle)
			descentquest_bevel(canvas, rx1 + 1, ry1 + 1, rx2 - 1, ry2 - 1, 2);
		gr_set_fontcolor(canvas, idle ? mid : reset_lit ? gold : pale, TRANSPARENCY_COLOR);
		gr_string(canvas, small, rx1 + (L.reset_w - text_width(small, "Reset")) / 2, top + (L.row_h - L.small_line) / 2, "Reset");
		gr_set_fontcolor(canvas, pale, TRANSPARENCY_COLOR);
	}
	// Reset all, Done.
	{
		const auto button = [&](int x, int w, const char *label, bool on) {
			const int y1 = L.footer_y, y2 = y1 + L.row_h - 1;
			if (on)
				shade(x, y1, x + w - 1, y2, 20, BM_XRGB(4, 4, 10));
			frame(x, y1, x + w - 1, y2, on ? gold : mid);
			descentquest_bevel(canvas, x + 1, y1 + 1, x + w - 2, y2 - 1, 3);
			gr_string(canvas, on ? lit : medium, x + (w - text_width(medium, label)) / 2, y1 + text_dy, label);
		};
		button(L.reset_all_x, L.reset_all_w, "Reset all", hover == graphics_part::reset_all || focus == graphics_part::reset_all);
		button(L.done_x, L.done_w, "Done", hover == graphics_part::done || focus == graphics_part::done);
	}
	// (Build 102: the controls are on the reminder under the panel.)
	gr_set_fontcolor(canvas, mid, TRANSPARENCY_COLOR);
	if (pending)
		gr_string(canvas, small, 0x8000, L.help_y, "* takes effect when the game next starts");
}

window_event_result graphics_menu::event_handler(const d_event &event)
{
	switch (event.type)
	{
		case event_type::window_activated:
			dqvr_set_menu_over_game(over_game);
			break;
		case event_type::window_deactivated:
			dragging = -1;
			break;
		case event_type::mouse_moved:
		{
			const auto [mx, my, mz] = mouse_get_pos();
			(void)mz;
			const int x = mx - w_canv.cv_bitmap.bm_x, y = my - w_canv.cv_bitmap.bm_y;
			if (dragging >= 0)
			{
				set_index(dragging, slider_index_at(dragging, x));
				break;
			}
			hover = hit(x, y, hover_index);
			// Pointing at a row focuses it, as the menus highlight what is
			// pointed at.
			if (hover == graphics_part::row)
			{
				focus = graphics_part::row;
				focus_row = hover_index;
			}
			break;
		}
		case event_type::mouse_button_down:
		{
			if (event_mouse_get_button(event) != mbtn::left)
				break;
			const auto [mx, my, mz] = mouse_get_pos();
			(void)mz;
			const int x = mx - w_canv.cv_bitmap.bm_x, y = my - w_canv.cv_bitmap.bm_y;
			int index;
			const auto part = hit(x, y, index);
			return press(part, index, x);
		}
		case event_type::mouse_button_up:
			dragging = -1;
			break;
		case event_type::key_command:
			return key(event_key_get(event));
		case event_type::window_draw:
			draw();
			break;
		case event_type::window_close:
			dqvr_set_menu_over_game(0);
			if (changed)
				dqvr_settings_save();
			return window_event_result::ignored;	// handled would keep it open
		default:
			return window_event_result::ignored;
	}
	return window_event_result::handled;
}

}

// --- The Graphics menu's first screen (build 103) ---------------------------
// Playtest: "a simple screen that allows us to toggle between original
// (unaltered) graphics vs the remastered with the effects - then if effects
// are turned on we can go into the various detail tabs to set the effects.
// There should be option to toggle between 3d cockpit, flat HUD ... and no
// HUD." A newmenu, as Options: the look, the view, and the effects' page.
namespace {

struct graphics_choice_items
{
	enum
	{
		// (Build 105; playtest: "move the Edit remastered effects button to be
		// below the Look selector, with a little spacing ... when that button
		// disappears, the spacing is preserved": blank in the original look,
		// its line kept.)
		look_title,
		look_ours,
		look_original,
		blank1,
		details,
		blank2,
		view_title,
		view_cockpit,
		view_flat,
		view_none,
		// (Build 125; playtest: the gunsight's three settings "on the
		// Graphics main page below the cockpit selector", so they are there
		// in the Original look too; and every options menu with a reset to
		// the defaults.)
		blank3,
		sight_title,
		sight_descent,
		sight_small,
		sight_none,
		sight_size,
		sight_opacity,
		// (Build 143; playtest: "In the graphics menu, towards the end, with
		// appropriate spacing, add options to switch between high-res menus
		// and fonts (only if available), original, or original upscaled";
		// "it should default to upscaled if the hi res one is not
		// downloaded"; build 144: "defaults to original, and original
		// upscaled is just an option") The menus' and briefings' pictures
		// and the fonts, from the next start (dqvr_menu_art).
		blank4,
		art_title,
		art_hires,
		art_original,
		art_upscaled,
		blank5,
		reset,
		count
	};
	std::array<newmenu_item, count> m;
	std::array<ntstring<NM_MAX_TEXT_LEN>, 2> slider_text;	// (the sliders' drawn text)
	/* The sliders: Sight size 0.10 to 1.00, Sight opacity 0 to 1, by 0.05. */
	static constexpr float SIGHT_STEP = 0.05f, SIGHT_SIZE_LEAST = 0.1f;
	static constexpr int SIGHT_SIZE_STEPS = 18, SIGHT_OPACITY_STEPS = 20;
	static int size_slider(const dqvr_settings_t &s)
	{
		return std::clamp(static_cast<int>(std::lround((s.reticle_size - SIGHT_SIZE_LEAST) / SIGHT_STEP)), 0, SIGHT_SIZE_STEPS);
	}
	static int opacity_slider(const dqvr_settings_t &s)
	{
		return std::clamp(static_cast<int>(std::lround(s.reticle_opacity / SIGHT_STEP)), 0, SIGHT_OPACITY_STEPS);
	}
	// The menu's items as the settings are (after a reset too).
	void show_settings()
	{
		const auto &s = *dqvr_settings_for_edit();
		const bool original = dqvr_original_look();
		m[look_ours].value = !original;
		m[look_original].value = original;
		m[view_cockpit].value = s.hud && s.cockpit;
		m[view_flat].value = s.hud && !s.cockpit;
		m[view_none].value = !s.hud;
		m[sight_descent].value = s.reticle == 1;
		m[sight_small].value = s.reticle == 2;
		m[sight_none].value = s.reticle == 0;
		m[sight_size].value = size_slider(s);
		m[sight_opacity].value = opacity_slider(s);
		show_art();
	}
	// Menus and fonts as set (what the game shows from its next start). The
	// high-resolution pack's only when it is in the game's folder: greyed
	// otherwise, as Sound & music's recordings.
	void set_art()
	{
		if (dqvr_hires_pack_installed())
			nm_set_item_radio(m[art_hires], "High-res", 0, 3);
		else
			nm_set_item_text(m[art_hires], descentquest_unavailable_hires_text());
		nm_set_item_radio(m[art_original], "Original", 0, 3);
		nm_set_item_radio(m[art_upscaled], "Original, upscaled", 0, 3);
		show_art();
	}
	void show_art()
	{
		const int shown = dqvr_menu_art_for(dqvr_settings_for_edit()->menu_art);
		if (m[art_hires].type == nm_type::radio)
			m[art_hires].value = shown == 0;
		m[art_original].value = shown == 1;
		m[art_upscaled].value = shown == 2;
	}
	graphics_choice_items()
	{
		const auto &s = *dqvr_settings_for_edit();
		const bool original = dqvr_original_look();
		// (Build 104, playtest: under Look "just say Remastered, not 'with our
		// effects'. And 'Original' without the rest. For Cockpit say
		// 'Remastered 3D cockpit', Flat HUD (remove the rest) and 'No HUD
		// (gunsight only)'. The Effects button at the bottom should be 'Edit
		// Remaster Effects...' and not be visible at all if the original
		// mode is selected.")
		nm_set_item_text(m[look_title], "Look");
		nm_set_item_radio(m[look_ours], "Remastered", !original, 0);
		nm_set_item_radio(m[look_original], "Original", original, 0);
		nm_set_item_text(m[blank1], "");
		nm_set_item_text(m[view_title], "Cockpit");
		nm_set_item_radio(m[view_cockpit], "Remastered 3D cockpit", s.hud && s.cockpit, 1);
		nm_set_item_radio(m[view_flat], "Flat HUD", s.hud && !s.cockpit, 1);
		nm_set_item_radio(m[view_none], "No HUD (gunsight only)", !s.hud, 1);
		nm_set_item_text(m[blank3], "");
		nm_set_item_text(m[sight_title], "Gunsight");
		nm_set_item_radio(m[sight_descent], "Descent's", s.reticle == 1, 2);
		nm_set_item_radio(m[sight_small], "Small +", s.reticle == 2, 2);
		nm_set_item_radio(m[sight_none], "None", s.reticle == 0, 2);
		nm_set_item_slider(m[sight_size], "Sight size", size_slider(s), 0, SIGHT_SIZE_STEPS, slider_text[0]);
		nm_set_item_slider(m[sight_opacity], "Sight opacity", opacity_slider(s), 0, SIGHT_OPACITY_STEPS, slider_text[1]);
		nm_set_item_text(m[blank4], "");
		nm_set_item_text(m[art_title], "Menus and fonts");
		set_art();
		nm_set_item_text(m[blank5], "");
		nm_set_item_menu(m[reset], "Reset to defaults");
		nm_set_item_text(m[blank2], "");
		// Laid out with it shown (the box keeps its size).
		nm_set_item_menu(m[details], DETAILS);
	}
	static constexpr const char *DETAILS = "Edit Remaster Effects...";
	// The effects' page; in the original look there are none: the item is
	// blank (a text item: not chosen, nor stopped on).
	void set_details()
	{
		if (dqvr_original_look())
			nm_set_item_text(m[details], "");
		else
			nm_set_item_menu(m[details], DETAILS);
	}
};

struct graphics_choice_menu : graphics_choice_items, newmenu
{
	graphics_choice_menu(grs_canvas &src) :
		newmenu(menu_title{nullptr}, menu_subtitle{"Graphics"}, menu_filename{nullptr}, tiny_mode_flag::normal, tab_processing_flag::ignore,
			adjusted_citem::create(m, dqvr_original_look() ? look_original : look_ours), src)
	{
		set_details();
	}
	virtual window_event_result event_handler(const d_event &event) override;
};

// (Build 143) Said once a change to Menus and fonts differs from what is
// shown now: the pack's files are opened, and the fonts loaded, as the game
// starts.
void note_menu_art_from_next_start()
{
	if (dqvr_menu_art_for(dqvr_settings_for_edit()->menu_art) != dqvr_menu_art())
		nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_OK),
			menu_subtitle{"The menus and fonts change\nthe next time DXX-Reality starts."});
}

window_event_result graphics_choice_menu::event_handler(const d_event &event)
{
	switch (event.type)
	{
		case event_type::newmenu_changed:
		{
			const auto citem = static_cast<const d_change_event &>(event).citem;
			if (citem == look_ours || citem == look_original)
			{
				dqvr_set_original_look(m[look_original].value);
				set_details();
			}
			else if (citem == view_cockpit || citem == view_flat || citem == view_none)
			{
				auto &s = *dqvr_settings_for_edit();
				s.hud = !m[view_none].value;
				if (s.hud)
					s.cockpit = m[view_cockpit].value;
				put_into_effect();
				dqvr_settings_save();
			}
			else if (citem == sight_descent || citem == sight_small || citem == sight_none || citem == sight_size || citem == sight_opacity)
			{
				auto &s = *dqvr_settings_for_edit();
				s.reticle = m[sight_small].value ? 2 : m[sight_none].value ? 0 : 1;
				// (Kept as they were unless their slider moved: a value
				// between the steps, typed into the ini, stays.)
				if (citem == sight_size)
					s.reticle_size = SIGHT_SIZE_LEAST + SIGHT_STEP * m[sight_size].value;
				else if (citem == sight_opacity)
					s.reticle_opacity = SIGHT_STEP * m[sight_opacity].value;
				put_into_effect();
				dqvr_settings_save();
			}
			else if (citem == art_hires || citem == art_original || citem == art_upscaled)
			{
				// Kept as set unless what it shows changes (left at the
				// pack's while there is none, the pack is used once it is
				// copied there).
				auto &s = *dqvr_settings_for_edit();
				const int chosen = m[art_original].value ? 1 : m[art_upscaled].value ? 2 : 0;
				if (chosen != dqvr_menu_art_for(s.menu_art))
				{
					s.menu_art = chosen;
					dqvr_settings_save();
					note_menu_art_from_next_start();
				}
			}
			break;
		}
		case event_type::newmenu_selected:
		{
			const auto citem = static_cast<const d_select_event &>(event).citem;
			if (citem == details && !dqvr_original_look())
				descentquest_graphics_details();
			else if (citem == reset &&
				nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_YES, TXT_NO),
					menu_subtitle{"Put the look, cockpit, gunsight\nand menus back to their defaults?\n\n(The remaster's effects have their\nown Reset all.)"}) == 0)
			{
				const auto &d = *dqvr_settings_defaults();
				auto &s = *dqvr_settings_for_edit();
				s.hud = d.hud;
				s.cockpit = d.cockpit;
				s.reticle = d.reticle;
				s.reticle_size = d.reticle_size;
				s.reticle_opacity = d.reticle_opacity;
				s.menu_art = d.menu_art;	// (build 143)
				if (dqvr_original_look() != (d.original_look != 0))
					dqvr_set_original_look(d.original_look);
				put_into_effect();
				dqvr_settings_save();
				show_settings();
				set_details();
				note_menu_art_from_next_start();
			}
			return window_event_result::handled;	// stay in the menu
		}
		default:
			break;
	}
	return newmenu::event_handler(event);
}

}

void descentquest_graphics_menu()
{
	auto menu = window_create<graphics_choice_menu>(grd_curscreen->sc_canvas);
	(void)menu;
}

// --- The Controls page (build 104) --------------------------------------------
// Playtest: "in options we need to add a menu for Controls, with re-mappable
// controls (these should be saved when the game is exited and reopened in
// the final version) and there should be an option to reset." Each action
// in flight with its button; choosing one waits for a button to be pressed
// (dqvr_capture_*): the action takes it, and the action that had it takes
// the old one (each action keeps a button of its own). The automap opens
// on a button held, one whose action is a single press. The sticks and the
// menu button stay as they are (said at the bottom).
namespace {

struct controls_items
{
	enum
	{
		intro,
		first_action,
		automap = first_action + DQVR_DOS,
		blank,
		reset,
		blank2,
		fixed,
		count
	};
	std::array<newmenu_item, count> m;
	std::array<std::array<char, 64>, DQVR_DOS + 1> labels;
	controls_items()
	{
		nm_set_item_text(m[intro], "Choose one, then press its new button");
		// Laid out with the longest button's name (the box keeps its size).
		for (int i = 0; i <= DQVR_DOS; ++i)
		{
			std::snprintf(labels[i].data(), labels[i].size(), "%s\t%s", i < DQVR_DOS ? dqvr_action_name(i) : "Automap (hold)",
				dqvr_button_name(DQVR_BUTTON_RIGHT_STICK));
			nm_set_item_menu(m[first_action + i], labels[i].data());
		}
		nm_set_item_text(m[blank], "");
		nm_set_item_menu(m[reset], "Reset to defaults");
		nm_set_item_text(m[blank2], "");
		nm_set_item_text(m[fixed], "Sticks: fly and turn.  Menu button: the game's menu.");
	}
	void refresh()
	{
		const auto &s = *dqvr_settings();
		for (int i = 0; i <= DQVR_DOS; ++i)
			std::snprintf(labels[i].data(), labels[i].size(), "%s\t%s", i < DQVR_DOS ? dqvr_action_name(i) : "Automap (hold)",
				dqvr_button_name(i < DQVR_DOS ? s.control[i] : s.automap_button));
	}
};

struct controls_menu : controls_items, newmenu
{
	controls_menu(grs_canvas &src) :
		newmenu(menu_title{nullptr}, menu_subtitle{"Controls"}, menu_filename{nullptr}, tiny_mode_flag::normal, tab_processing_flag::ignore,
			adjusted_citem::create(m, first_action), src)
	{
		refresh();
	}
	virtual window_event_result event_handler(const d_event &event) override;
};

// Waiting for the button: what it is for, and how to go back.
struct capture_items
{
	std::array<newmenu_item, 4> m;
	const int action;	// DQVR_DO_*, or DQVR_DOS for the automap
	capture_items(const int a) : action(a)
	{
		nm_set_item_text(m[0], "Press the button for");
		nm_set_item_text(m[1], a < DQVR_DOS ? dqvr_action_name(a) : "Automap (hold)");
		nm_set_item_text(m[2], "");
		nm_set_item_text(m[3], "The menu button: cancel");
	}
};

struct capture_menu : capture_items, newmenu
{
	controls_menu &page;
	capture_menu(grs_canvas &src, const int a, controls_menu &p) :
		capture_items(a),
		newmenu(menu_title{nullptr}, menu_subtitle{"Controls"}, menu_filename{nullptr}, tiny_mode_flag::normal, tab_processing_flag::ignore,
			adjusted_citem::create(m, 0), src),
		page(p)
	{
		dqvr_capture_begin();
	}
	virtual window_event_result event_handler(const d_event &event) override;
};

window_event_result capture_menu::event_handler(const d_event &event)
{
	switch (event.type)
	{
		case event_type::idle:	// (not while drawing: the question below waits)
		{
			const int button = dqvr_capture_poll();
			if (button < 0)
				break;
			dqvr_capture_end();
			if (action < DQVR_DOS)
				dqvr_assign_control(action, button);
			else if (!dqvr_assign_automap(button))
				nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_OK),
					menu_subtitle{"The automap opens on a button held:\nchoose one whose action is a single press\n(next weapon, a flare or a bomb)."});
			page.refresh();
			return window_event_result::close;
		}
		case event_type::window_close:
			dqvr_capture_end();
			page.refresh();
			break;
		default:
			break;
	}
	return newmenu::event_handler(event);
}

window_event_result controls_menu::event_handler(const d_event &event)
{
	switch (event.type)
	{
		case event_type::window_activated:
			refresh();
			break;
		case event_type::newmenu_selected:
		{
			const auto citem = static_cast<const d_select_event &>(event).citem;
			if (citem >= first_action && citem <= automap)
			{
				auto w = window_create<capture_menu>(grd_curscreen->sc_canvas, citem - first_action, *this);
				(void)w;
			}
			else if (citem == reset &&
				nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_YES, TXT_NO),
					menu_subtitle{"Put every button\nback to its default?"}) == 0)	// (build 125: asked first, as on the Graphics page)
			{
				dqvr_reset_controls();
				refresh();
			}
			return window_event_result::handled;	// stay in the menu
		}
		default:
			break;
	}
	return newmenu::event_handler(event);
}

}

void descentquest_controls_menu()
{
	auto menu = window_create<controls_menu>(grd_curscreen->sc_canvas);
	(void)menu;
}

void descentquest_graphics_details()
{
	const auto layout = make_graphics_layout();
	// In the middle, as the other menus, in flight too (build 102). Shown over
	// the game's view (low and smaller, at the bottom of the screen) from
	// build 74, playtesting didn't find it there ("when I would click on it I
	// wasn't seeing any options"): the panel being looked at went and the
	// page came up below the middle of the view, over the cockpit.
	const bool over_game = false;
	const int y = over_game ? std::max(0, static_cast<int>(SHEIGHT) - layout.h - 4) : std::max(0, (static_cast<int>(SHEIGHT) - layout.h) / 2);
	auto menu = window_create<graphics_menu>(grd_curscreen->sc_canvas, layout, over_game, y);
	(void)menu;
}

/* Build 150 (December 20, the shareware: "At the end of level seven, provide
 * an appropriate message congratulating the player and explaining how they
 * can continue with the full game"): after the shareware's own ending, before
 * the high scores; one OK. Lines kept to the panel's width, as the other
 * messages here. */
void descentquest_shareware_completed()
{
	dqvr_log("end of the game: the shareware's last word shown");
	nm_messagebox_str(menu_title{nullptr}, nm_messagebox_tie(TXT_OK),
		menu_subtitle{"SHAREWARE LEVELS COMPLETED\n\n"
			"You've cleared the seven levels\n"
			"of the Descent shareware, first\n"
			"released on December 24, 1994.\n\n"
			"The full game has 30 levels and\n"
			"four more weapons. To keep flying,\n"
			"add your own copy of Descent\n"
			"from Steam or GOG.\n\n"
			"How: dxx-reality.net"});
}

}
#endif
