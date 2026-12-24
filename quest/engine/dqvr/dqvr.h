/* Descent Quest: OpenXR for D1X-Rebirth on Meta Quest.
 *
 * A small C API that Rebirth calls from a few places (all marked
 * "Descent Quest" in Rebirth's sources):
 *   - dqvr_init() once the OpenGL ES 3 context exists (gr.cpp);
 *   - dqvr_begin_frame() / dqvr_bind_eye() / dqvr_end_frame() around the
 *     per-eye render_frame() calls (gamerend.cpp);
 *   - dqvr_eye_view() inside render_frame() to place the camera (render.cpp).
 *
 * Coordinates handed to Rebirth are in Descent's axes, relative to the ship:
 * x right, y up, z forward, in metres. Rebirth converts metres to world
 * units with dqvr_units_per_meter().
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Start OpenXR. Call with the game's GL context current. Returns 1 if VR is
 * available (the session may still be starting), 0 if not (flat mode).
 */
int dqvr_init(void);

/* 1 while frames should be submitted to the headset. */
int dqvr_session_running(void);
/* The headset's news (hidden, quitting, ...), handled wherever the game is:
 * called each time the game would show a frame, menus too (dqvr_begin_frame
 * also does it, but only the game's view calls that: quit on the level's
 * end screen, the news waited and the music played on). */
void dqvr_poll_events(void);

/* Start a VR frame: waits for the headset, locates the eyes and acquires the
 * eye images. Returns 1 if the caller should render both eyes and then call
 * dqvr_end_frame(); 0 if not (the frame has already been finished).
 */
int dqvr_begin_frame(void);

/* Bind eye 0 (left) or 1 (right) as the render target, set the viewport to
 * the whole eye image and clear it.
 */
void dqvr_bind_eye(int eye);

/* The eye's pose relative to the ship, in Descent axes and metres:
 *   position[3]  eye position (head tracking plus half the IPD)
 *   rvec/uvec/fvec[3]  the eye's right, up and forward directions
 * and its field of view as tangents of the half-angles:
 *   tan_left (negative), tan_right, tan_down (negative), tan_up.
 */
struct dqvr_eye_view_t
{
	float position[3];
	float rvec[3], uvec[3], fvec[3];
	float tan_left, tan_right, tan_down, tan_up;
};
void dqvr_eye_view(int eye, struct dqvr_eye_view_t *view);

/* Re-apply the eye viewport (Rebirth resets it when it starts a 3D frame). */
void dqvr_apply_eye_viewport(int eye);

/* After Rebirth has started a 3D frame for this eye: set the eye viewport and
 * load the GL projection for the eye's field of view. Rebirth must scale its
 * view space by *scale_x and *scale_y (its Window_scale), so that its own
 * projection and visibility culling cover the same field of view.
 */
void dqvr_setup_eye_projection(int eye, float *scale_x, float *scale_y);

/* Finish the frame: release the eye images and submit them. */
void dqvr_end_frame(void);

/* World units per metre for head movement and eye separation (a setting). */
float dqvr_units_per_meter(void);

/* Controls (build 104, Options > Controls; playtest: "re-mappable controls
 * (these should be saved when the game is exited and reopened) and there
 * should be an option to reset"): the controller's buttons, and what each
 * does in flight, each action on one button of its own. The sticks (moving
 * and turning) and the menu button (the game's menu) stay as they are, as do
 * the buttons on the menus (the trigger points, A selects, B goes back).
 * The automap opens on a button held (AUTOMAP_HOLD_SECONDS), one whose own
 * action is a single press (its press then counts as it is let go). */
#define DQVR_BUTTON_A 0
#define DQVR_BUTTON_B 1
#define DQVR_BUTTON_X 2
#define DQVR_BUTTON_Y 3
#define DQVR_BUTTON_LEFT_TRIGGER 4
#define DQVR_BUTTON_RIGHT_TRIGGER 5
#define DQVR_BUTTON_LEFT_GRIP 6
#define DQVR_BUTTON_RIGHT_GRIP 7
#define DQVR_BUTTON_LEFT_STICK 8	/* pressed in */
#define DQVR_BUTTON_RIGHT_STICK 9
#define DQVR_BUTTONS 10
#define DQVR_DO_FIRE_PRIMARY 0	/* held */
#define DQVR_DO_FIRE_SECONDARY 1
#define DQVR_DO_NEXT_PRIMARY 2	/* a single press */
#define DQVR_DO_NEXT_SECONDARY 3
#define DQVR_DO_ROLL_LEFT 4	/* held (the grips: by how hard) */
#define DQVR_DO_ROLL_RIGHT 5
#define DQVR_DO_SLIDE_UP 6
#define DQVR_DO_SLIDE_DOWN 7
#define DQVR_DO_FLARE 8	/* a single press */
#define DQVR_DO_BOMB 9
#define DQVR_DOS 10

/* Settings, kept in dxx-reality.ini in the game's user directory. The
 * defaults suit VR; the in-game menu will change them later.
 */
struct dqvr_settings_t
{
	float units_per_meter;	/* world scale: smaller makes the mine look bigger */
	int head_steering;	/* 0: the sticks turn the ship; 1: the ship follows your gaze (from
				 * build 122 always 0: not offered, dxx-reality.ini's line ignored) */
	int reticle;	/* gunsight: 0 none, 1 Descent's own, 2 a small plus */
	float reticle_size;	/* Descent's reticle, as a fraction of its size in the original's view */
	float reticle_opacity;	/* 0..1 */
	int ship_wiggle;	/* Descent's idle bobbing */
	int turn_roll;	/* Descent's banking into turns */
	float auto_level;	/* the ship levels itself, gently: 0 off, else its top speed as a fraction of Descent's own */
	int haze;	/* distance haze */
	float haze_distance;	/* metres: how quickly things fade into the haze */
	float haze_strength;	/* 0..1: how far they fade at most */
	int colored_light;	/* lasers, flares and explosions light the walls in colour */
	float dynamic_light;	/* strength of that light (1 = Descent's own) */
	int anti_aliasing;	/* samples per pixel: 0 (off), 2 or 4 (takes effect on restart) */
	int hud;	/* cockpit gauges and messages on panels */
	int haptics;	/* controller vibration */
	int haptic_shots;	/* a light tap per shot of the guns (the most frequent vibration) */
	int cockpit;	/* 1: Descent's full cockpit, in 3D; 0: just its status bar, as a dashboard panel */
	float turn_smoothing;	/* seconds for turning and rolling to build up and die away (0: instant) */
	float turn_speed;	/* fraction of Descent's full turning and rolling rate */
	float cockpit_eye_height;	/* metres your eyes sit above (+) or below (-) the cockpit's own eye point */
	float dashboard_distance;	/* metres from your eyes to the dashboard's top edge */
	float glass_tint;	/* how much the canopy glass shows (0 = clear, 1 = opaque) */
	float glass_glare;	/* how strongly its diagonal glare streaks show, on top of the tint */
	float cockpit_eye_forward;	/* metres your eyes sit ahead (+) of the cockpit's own eye point */
	float roll_speed;	/* rolling (grips) as a fraction of the turning rate */
	float roll_smoothing;	/* seconds for rolling to build up and die away */
	float impact_spin;	/* how much hits, blasts and force fields turn the ship (1 = Descent's own) */
	int seat_auto;	/* the seat is where your head settles after you put the headset on (and after recentring) */
	int anisotropic_filtering;	/* textures at a slant stay sharp: 0/1 off, else the most samples (2..16) */
	float glow;	/* a soft glow round what gives off light: lights, lava, screens, shots, explosions (0 off, 1 as designed) */
	float object_light;	/* robots and other objects lit this many times the light the walls around them show (0: Descent's own) */
	int texture_upscale;	/* small textures enlarged smoothly when loaded: 1 (off), 2 or 4 times; takes effect on restart */
	int foveation;	/* fixed foveated rendering: 0 off, 1 low, 2 medium, 3 high; takes effect on restart */
	int pixel_lighting;	/* light from lasers, flares, explosions and the ship lights walls per pixel, not per corner */
	float bump;	/* relief on rock and metal walls: 0 off, 1 as designed, up to 2 (needs pixel_lighting) */
	float shine;	/* shine on metal walls: 0 off, 1 as designed, up to 2 (needs pixel_lighting) */
	float corners;	/* shading where walls meet in inside corners: 0 off, 1 as designed, up to 2 (needs pixel_lighting) */
	float particles;	/* sparks, embers, motes and shot trails: 0 off, 1 as designed, up to 2 */
	int surface_motion;	/* lava shimmers and its heat swells (1) */
	float edges;	/* edges softened over about 2 cm, as real corners are: 0 off, 1 as designed, up to 2 */
	int test_all_weapons;	/* testing (the Testing menu): every new ship has every weapon (build 42's loadout); not saved (build 108) */
	int cockpit_model;	/* the 3D cockpit: from build 122 always 2, the cockpit model (the final one in the
				 * app, or a cockpit.glb beside descent.hog in its place); not saved, no menu */
	float door_lights;	/* how strongly the keyed doors' coloured lights colour what's round them (build 84):
				 * 0 not at all (their strips still glow), 1 as designed, up to 2 */
	float cloak_cockpit;	/* how opaque the 3D cockpit is while you're cloaked (build 86): 0.5 half seen
				 * through, 1 not at all */
	/* The steady frame rate (build 90): when the GPU gets busy, the least
	 * noticeable detail is eased off, gradually, and eased back when it
	 * isn't (dqvr.cpp, "steady frame rate"). */
	int steady;	/* 1 on, 0 off (everything always as set) */
	float steady_aim;	/* the GPU time a frame it aims to stay under, ms (90 Hz allows 11.1) */
	float steady_lights;	/* how far the fainter, farther lights may be dimmed (0 never .. 1 down to 15% of them) */
	float steady_relief;	/* how near relief and shine may draw in (0 never .. 1 to about 11 m) */
	int steady_foveation;	/* how many steps foveation may go up (0..2, not past high) */
	float level_warmup;	/* a level's first seconds held in the dark at most, while its textures are finished (0 off) */
	int weapon_boxes;	/* the cockpit's weapon screens (build 95, Testing; build 108, Gameplay): 0 Descent's,
				 * 1 mirrored (each weapon in the other screen, mirrored), 3 flipped (the screens swapped,
				 * each as Descent's); 2 (mirrored 2, the pictures facing as Descent's) gone in build 108 */
	float invulnerable_glow;	/* while invulnerable, the force field round the ship and its sparkles
					 * (build 97, the modelled cockpits): 0 none, 1 as designed, up to 2 */
	int original_look;	/* (build 103, the Graphics menu) 1: Descent's own look (every enhancement off,
				 * as the look switch's second), the game starting in it; 0: ours */
	int control[DQVR_DOS];	/* (build 104, Options > Controls) each action's button (DQVR_BUTTON_*) */
	int automap_button;	/* held, the automap (a button whose action is a single press) */
	int spatial_sound;	/* (build 105, Sound & music) 1: sounds heard from where they are (Steam
				 * Audio's HRTF, dqaudio); 0: as Descent pans them (stereo) */
	int music_recorded;	/* (build 107, Sound & music) 1: a music pack's recordings, if there;
				 * 0: the game's own music on the synthesizer (dqmusic) */
	float screen_glare;	/* (build 113, Graphics > Cockpit) the dashboard screens' glass: its sheen and
				 * glare streaks, 0 none, 1 as designed, up to 2; apart from the windows' */
	int test_any_level;	/* (build 113, the Testing menu) New Game offers every level of the mission,
				 * not only those reached; not saved (off at each start) */
	int dev_mode;	/* (build 120, Gameplay's "Dev mode (spoilers)") the Testing menu, now
			 * "Dev mode (spoilers)", is in Options; from build 121 the pilot's
			 * (Rebirth's pilot file), set as each pilot is read; not saved here */
	int menu_art;	/* (build 143, Graphics > Menus and fonts) the menus' and briefings' pictures and
			 * the fonts: 0 the high-resolution pack's when it is there, else (build 144) as 1;
			 * 1 Descent's originals as they are; 2 the originals with the pictures upscaled
			 * (dqart.h; build 145: the fonts as they are); from the next start */
	int resolution;	/* (build 147, Graphics > Quality) the eye images' size as a percentage of the
			 * size the headset recommends: 100 (as before), 90, 85 or 80; from the next start */
};
const struct dqvr_settings_t *dqvr_settings(void);

/* How strongly the surface being drawn gives off light (0..1): lava, light
 * panels, screens. Rebirth sets it around each wall it draws; the glow uses
 * it. Up to DQVR_EMISSIVE_LIGHT: coloured lights (the keyed doors', robots'
 * red panels: build 82), glowing twice as strongly as a wall at 1, as
 * sprites can (their saturated colours read darker than white lights to the
 * glow's brightness measure). */
#define DQVR_EMISSIVE_LIGHT 1.25f
void dqvr_set_emissive(float strength);

/* Sprites (shots, explosions): around each one Rebirth draws, a mode, with
 * how many world units nearer it is drawn in depth only (so that a fireball
 * on a wall isn't cut off flat by it); DQVR_SPRITE_NONE after. A sprite
 * glows by its own opacity, more strongly than walls can, and textures
 * loaded meanwhile are enlarged as sprites (smoothly, in the background; the
 * large explosions too). A soft sprite (energy shots) is the same, its
 * textures also made hazy, a little translucent, and more so towards their
 * rims. A glow sprite (the shockwave rings; also, set while loading it, the
 * energy centre's field) has thin bright line work: its outlines are
 * smoothed rather than enlarged pixel by pixel, soft-edged, a little
 * translucent. Plain sprites (explosions, flashes) feather towards their
 * edges, each frame by its own outline; misty ones (spreadfire's blue
 * blasts) more, and are a little translucent throughout. Rings (the
 * shockwaves) are glow sprites whose bright lightning stays crisp, white and
 * opaque. Sprites drawn nearer don't write depth. (3 is dqgl's veil, for
 * dqfx's soot.) */
#define DQVR_SPRITE_NONE 0
#define DQVR_SPRITE 1
#define DQVR_SPRITE_SOFT 2
#define DQVR_SPRITE_GLOW 4
#define DQVR_SPRITE_MISTY 5
#define DQVR_SPRITE_RING 6
void dqvr_set_sprite(int mode, float pull);
/* Energy shots' models (object.cpp) are translucent by a finer step than
 * Rebirth's fade levels give: while set (above 0), models drawn faded take
 * this opacity instead (ogl.cpp); 0 after. */
void dqvr_set_model_alpha(float alpha);
float dqvr_model_alpha(void);

/* Animation frames in between (in VR, not Descent's own look): around
 * drawing a frame of an animation, the next frame's texture, how far the
 * time has gone towards it (0..1), and whether to follow how its pixels move
 * (1: spinning powerups, the hostage) or cross-fade (0: explosions, shots,
 * lava). Texture 0 after. dqvr_keep_frames: on while the frames of an
 * animation whose motion is followed are loaded (their pixels are kept to
 * work it out); dqvr_prepare_frame_motion: work out the motion between two
 * such frames now (in the background), before it is first needed. */
void dqvr_set_next_frame(unsigned int texture, float progress, int motion);
void dqvr_keep_frames(int on);
void dqvr_prepare_frame_motion(unsigned int from, unsigned int to);

/* Softened edges: the colours of what is across the edges last set
 * (dqvr_set_edges), red, green and blue each, in place of their textures'
 * averages (red below 0: none, the texture is only a little blurred there;
 * below -1.5: the texture as it is, only the light eases: models). */
void dqvr_set_edge_colours(const float *rgb);
/* Softened edges: what the light of the wall about to be drawn is multiplied
 * by as drawn, red, green and blue (the reactor's flashing, Descent's
 * flash_scale), so that the lights across its edges (dqvr_set_edges, which
 * puts it back to 1) are dimmed with it. */
void dqvr_set_edge_tint(float r, float g, float b);
/* Whether Rebirth's first pass draws the solid walls near to far (then the
 * see-through ones far to near; render_mine, render.cpp): 1, except in the
 * right eye while the effects probe measures what that saves. */
int dqvr_walls_near_first(void);
/* Whether the eye being drawn goes without particles and halos (dqfx), while
 * the effects probe prices them. */
int dqvr_probe_no_particles(void);
/* Sprite volume, around drawing a sprite (0 after): how far it stands out
 * towards the eyes at its middle, in its shape's radii, as each eye sees it
 * (it is still drawn flat; what shows depth is each eye seeing it a little
 * differently), and its shape: a sphere (1: the orbs) or a dome over its
 * outline (0: explosions). */
void dqvr_set_volume(float strength, int sphere);
/* Feathered edges, around drawing a sprite (0 after): over how many of its
 * texels its opacity eases in from its outline (the orbs, the energy). */
void dqvr_set_feather(float texels);
/* A round picture, around drawing it (radii 0 after): its outline is the
 * ellipse with that centre and radii (as fractions of the picture across
 * and down), drawn smooth rather than along its pixels' steps (the planet
 * outside the mine), eased in over soft (a fraction of the radius) or a
 * pixel and a half, whichever is wider. */
void dqvr_set_disc(float cx, float cy, float rx, float ry, float soft);
/* The view outside the mine (the exit sequence), before its eye's
 * projection is set up (0 after): a thin fog over the surface in place of
 * the mine's haze. */
void dqvr_set_outside(int on);
/* With dqvr_set_disc, a sphere seen whole (the planet): darker at its limb
 * (limb: how much, where it faces away), with a halo of its outline's
 * colour round it (its air: strength at the outline, gone width beyond, as
 * fractions of the radius). 0 0 0 after. */
void dqvr_set_disc_glow(float width, float strength, float limb);
/* Around loading a picture seen large (the planet, 64 pixels across much of
 * the sky): remastered at 8x, its shapes given clean outlines rather than
 * its pixels magnified (dqgl's remaster_picture), in the background. */
void dqvr_set_picture(int on);
/* Around drawing the sky (the planet, the stars): no haze or fog, as if
 * infinitely far. */
void dqvr_set_sky(int on);

/* Surfaces that give off light and move, around the wall drawn: lava
 * shimmers and its hottest parts swell (setting surface_motion). 0 after.
 * Veins (build 104): the robot makers' purple veins are lit fully, whatever
 * the light round them (their purple texels, picked out by colour; the rock
 * round them as lit), and glow. */
#define DQVR_SURFACE_LAVA 1
#define DQVR_SURFACE_VEINS 2
void dqvr_set_surface(int surface);
/* (Build 110) The veins' own light: how far towards fully lit (0..1; their
 * robot maker asleep, a little, awake, about half), for the wall drawn next. */
void dqvr_set_surface_strength(float strength);

/* Particles (dqfx.cpp; setting particles). Positions, directions and sizes
 * in Descent's world space and units.
 *   explosion: size its radius; normal (or null): the wall it is against,
 *     which they fly away from; color: the explosion's colour; style:
 *     sparks (thrown out, cooling through its colour; SPARKS_LIGHT, an
 *     energy shot's hit: 40% fewer, flying 40% less far), or for a billowing
 *     fireball, slow burning cinders, and (FIREBALL_SOOT: a robot's death,
 *     a missile's blast) a little dark soot as it burns down (seconds: how
 *     long it burns).
 *   trail: a frame's faint glowing wake behind a missile (pos: its tail,
 *     velocity per second, its radius, the colour of its lit end).
 *   surface: a wall in view, once a frame: embers off lava; corners: 4
 *     points; normal: into the room; eye: where the viewer is.
 *   frame: once a frame, before drawing, with the frame's game time.
 *   draw: at the end of each eye's world: the eye's position and rows
 *     (right, up, forward) in the world, and Rebirth's field-of-view scaling.
 *   clear: a new level. */
#define DQVR_FX_SPARKS 0
#define DQVR_FX_FIREBALL 1
#define DQVR_FX_FIREBALL_SOOT 2
#define DQVR_FX_SPARKS_LIGHT 3
#define DQVR_FX_EMBERS 1
void dqvr_fx_explosion(const float pos[3], float size, const float color[3], const float *normal, int style, float seconds);
void dqvr_fx_trail(const float pos[3], const float vel[3], float size, const float color[3]);
/* A soft glow round something that gives off light (a flare), added on and
 * flickering a little like an ember: given each frame it is drawn (key: one
 * per thing; a thing drawn twice in a frame keeps one), size its half width,
 * colour and strength (alpha). */
void dqvr_fx_halo(int key, const float pos[3], float size, const float color[4]);
/* (Build 113) The light at the end of the exit tunnel: the opening's four
 * corners (Descent's world space and units), its middle, the way out (a
 * unit vector), (build 115) how strongly its light blooms (0..1: in sight
 * and near) and (build 118) how far the haze has come in (0..1); given in
 * each eye's world while the ship flies the tunnel, before the mine is
 * drawn. dqvr_fx_draw draws the light and its bloom. */
void dqvr_fx_exit_light(const float corners[12], const float centre[3], const float out[3], float glare, float haze_in);
/* (Build 118) Around drawing the mine and its particles in each eye while
 * the ship flies the tunnel (after dqvr_fx_exit_light): on, the daylight
 * haze in the tunnel's last stretch, over everything drawn until off (dqgl),
 * and the opening filled with it; the eye and view as dqvr_fx_draw's. */
void dqvr_fx_exit_haze(int on, const float eye[3], const float view[9], float scale_x, float scale_y);
/* The same along a line (a flare's length): a soft glow from one end to the
 * other, size its half width. */
void dqvr_fx_halo_line(int key, const float from[3], const float to[3], float size, const float color[4]);
/* After either: the walls near it (at most 4; planes facing into the room:
 * normal, then offset, so that normal . point + offset is the distance into
 * the room), which it fades out towards rather than being cut off by. */
void dqvr_fx_halo_walls(int key, int n, const float *planes);
void dqvr_fx_surface(int kind, const float corners[12], const float normal[3], const float eye[3]);
void dqvr_fx_frame(float seconds);
/* Particles stay in the mine: around adding them, the segment they are in
 * (-1 after: not followed); and, once, how to tell the segment a point is in
 * after moving from one (through open sides only), or -1 where it went
 * through a wall, grate or closed door (the particle is gone). */
void dqvr_fx_set_segment(int segment);
void dqvr_fx_set_where(int (*segment_after_move)(int segment, const float p[3]));
/* Around drawing the view outside the mine (the exit sequence's surface):
 * the particles in the mine (followed through its segments) are not drawn,
 * but for those in the segment at its mouth (`mouth`, seen through the
 * exit: the big explosion's there); they go on moving, and are drawn again
 * once the view is back inside. */
void dqvr_fx_set_outside(int on, int mouth);
void dqvr_fx_draw(const float eye[3], const float view[9], float scale_x, float scale_y);
void dqvr_fx_clear(void);

/* Per-pixel dynamic lighting (setting pixel_lighting). Rebirth lists this
 * eye's dynamic lights, at most DQVR_MAX_PIXEL_LIGHTS, 8 floats each:
 * position in the eye's space as handed to GL (x right, y up, z backwards;
 * true distances, without Rebirth's field-of-view scaling), reach, colour
 * (Rebirth's emission, r g b), and how much the light shows bump-mapped
 * relief (0..1), plus 2 for a dim light (falls off with a quarter of the
 * distance squared, not with the distance). Then, around
 * each wall it draws without dynamic light at its corners, it sets the
 * lighting on with the most a channel may reach (Descent saturates at 1,
 * 0.93 with its alpha effects), and back to 0 after. */
#define DQVR_MAX_PIXEL_LIGHTS 64
/* wanted: how many there were before the most were taken (for the perf
 * line: the most in a frame, and the most left out). */
void dqvr_set_pixel_lights(int count, const float *lights, int wanted);
/* Softened edges (setting edges): around each wall Rebirth draws, the walls
 * across its edges, at most 4: for each, a plane (4 floats: the unit normal,
 * facing into the air in front of that wall, square to the edge, and the
 * offset), in the eye's space as for the pixel lights, so that the plane
 * runs through the edge; that wall's static light at the edge (0..1, or -1
 * unknown; at its start, if dqvr_set_edge_ends follows); its OpenGL texture
 * (0 unknown); and how far from the edge the softening reaches (world
 * units). Within that, the wall's light eases half way towards the other's
 * (its texture stays as it is: build 69), and its facing turns towards the
 * two walls' average (bump mapped walls), as if the edge were slightly
 * rounded. 0 walls after. */
void dqvr_set_edges(int count, const float *planes, const float *lights, const unsigned *textures, float reach);
/* Softened edges, after dqvr_set_edges: for each of those walls, where along
 * the edge (4 floats, in the eye's space as the planes: 0 at the edge's
 * start, the point its light given there is for, 1 at its end) and its
 * light at the end (Descent's walls are lit at their corners, the light in
 * between drawn from one to the other: the other wall's light all along the
 * edge, not just its average, so that this wall eases towards its light as
 * drawn there). Until set, the same light all along (models). */
void dqvr_set_edge_ends(const float *lines, const float *end_lights);
/* Seams with the walls carrying straight on from the one about to be drawn
 * (the same texture, mapped differently): for each, a plane through the
 * edge square to the wall (distance along it from the edge, positive into
 * it) and the next wall's mapping (u, v: a plane each in this eye's GL
 * space); the texture is blended with the next wall's, as that maps it,
 * half and half at the edge, none reach (eye units) in. Only while the
 * texture `texture` (GL name) is bound: the base texture, not an overlay
 * drawn after it. 0 after. */
void dqvr_set_seams(int count, const float *planes, const float *maps, float reach, unsigned texture);
void dqvr_set_pixel_lighting(float most);
/* While drawing an object: lights within radius of this point (its own, at
 * its centre) are left out. Radius 0 after. */
void dqvr_set_pixel_light_exclusion(float x, float y, float z, float radius);
/* A model shown on its own (build 102: a briefing's robot, polyobj.cpp's
 * draw_model_picture) lit per pixel as robots are in flight, by two lights
 * of a studio's (a key light above and to the left, in front; a cool rim
 * light behind and to the right): Rebirth's view scaled by scale_x,
 * scale_y (1 / its Window_scale) and the model's middle `distance` ahead
 * (Rebirth's view space, as scaled). End before drawing anything else. */
void dqvr_model_picture_begin(float scale_x, float scale_y, float distance);
void dqvr_model_picture_end(void);
/* The level's "up" (world +y) in this eye's space, as the lights above. */
void dqvr_set_world_up(float x, float y, float z);

/* Bump mapping: the material of a wall texture (its OpenGL texture name),
 * which Rebirth knows from the texture's name. Organic: relief; metal:
 * milder relief and shine, with painted parts flat; INVERT where pale parts
 * are the deep ones (light mortar or grout). */
#define DQVR_MATERIAL_NONE 0
#define DQVR_MATERIAL_ORGANIC 1
#define DQVR_MATERIAL_METAL 2
#define DQVR_MATERIAL_INVERT 4
/* Metal's finish (else plated): polished shines more, tighter, and has a
 * sheen; rough shines less, broader. */
#define DQVR_MATERIAL_POLISHED 8
#define DQVR_MATERIAL_ROUGH 16
/* Lava: relief with its pale molten parts deep, which shine wet. Unpainted:
 * metal whose saturated colour isn't paint (keeps its relief and shine). */
#define DQVR_MATERIAL_LAVA 32
#define DQVR_MATERIAL_UNPAINTED 64
/* Signs and hazard stripes (build 85): painted metal plates, whose paint
 * keeps some of the relief and shine (a satin painted finish) instead of
 * going flat and dull. */
#define DQVR_MATERIAL_SIGN 128
/* Robots' hulls (build 114): metal (with DQVR_MATERIAL_METAL) whose paint
 * shines too, a little more, with a highlight from the level's light as
 * well as from moving lights. */
#define DQVR_MATERIAL_HULL 256
void dqvr_set_texture_material(unsigned texture, int material);
/* (Build 114) Nothing drawn below a plane (a, b, c, d: drawn where
 * a x + b y + c z + d >= 0, in GL's eye space as the pixel lights are: x
 * right, y up, z backwards, Descent's units), until turned off (on 0). */
void dqvr_set_clip_plane(int on, const float plane[4]);
/* (Build 114) Depth test always passed (on 1), still writing depth, or back
 * to Rebirth's own test (0): the ground outside the mine, drawn far to near,
 * leaves its depth for what is drawn after it. */
void dqvr_set_depth_always(int on);

/* Corner shading: around each wall it draws with per-pixel lighting, Rebirth
 * gives the walls this one meets in inside corners, at most 4, as planes in
 * the eye's space (as the lights): a unit normal facing into the room, then
 * the offset (the plane is where normal . p + offset = 0). Count 0 after. */
void dqvr_set_corners(int count, const float *planes);

/* Gentle auto-levelling of the player's ship (Rebirth's physics): how many
 * degrees to roll it this frame, towards level `delta_degrees` away. Eased
 * in and out, and paused while (and just after) you roll. */
float dqvr_level_roll(float delta_degrees, int rolling, float frametime);
void dqvr_set_head_steering(int on);

/* The look (the left menu button cycles it): ours; Descent's own, for
 * comparison: every enhancement off at once, as if those settings were off
 * (and dqvr_settings() says so meanwhile): enlarged textures (the originals
 * shown, unfiltered), bump mapping, shine, corner shading, softened edges,
 * per-pixel, coloured and brighter object light, haze, glow, particles,
 * lava's motion, translucent shots and their dimmer light, sprites drawn
 * nearer; split: each eye's view drawn in two halves (dqvr_eye_halves),
 * ours on the left, Descent's on the right, divided at the ship's straight
 * ahead; or split with no cockpit, HUD or gunsight (the world alone). dxx-reality.ini is unchanged;
 * each start is in our look. dqvr_classic: Descent's look is being drawn
 * (all of the view, or its right half). */
void dqvr_next_look(void);
int dqvr_classic(void);
/* The split look: how many halves each eye is drawn in (1 or 2); before each,
 * dqvr_begin_half (0 left: ours, 1 right: Descent's), which limits drawing
 * to that half of the eye's image and sets the look for it; after both,
 * dqvr_end_halves. dqvr_split_half: the half being drawn (-1 left, +1
 * right, 0 not split): Rebirth draws only the mine seen in that half, left
 * or right of dqvr_split_fraction across its canvas. */
int dqvr_eye_halves(void);
void dqvr_begin_half(int eye, int half);
void dqvr_end_halves(int eye);
int dqvr_split_half(void);
float dqvr_split_fraction(void);

/* Around loading models' textures (robots, the reactor, shots): they are
 * enlarged smoothly, without the crisp shapes kept on walls (signs). */
void dqvr_set_model_textures(int on);
/* Around loading a wall texture that repeats as rock does: its seams,
 * where it meets itself, are smoothed (Descent's rock wasn't made to
 * repeat; where it begins again its shapes break off in a line). Only
 * those whose edges differ more than its texels do inside, and not those
 * in bands along the seam. Descent's own look keeps the original. */
void dqvr_set_seamless(int on);

/* This frame's pose of an eye in the world. ship: the ship's orientation as
 * rows (right, up, forward) in world coordinates. use_body: 1 when the view
 * is the player's own ship, so that head steering can use its body frame.
 * Out: orient, the eye's rows in the world; offset, the eye's position
 * relative to the ship's centre, in world axes and metres.
 */
void dqvr_eye_world(int eye, const float ship[9], int use_body, float orient[9], float offset[3]);
/* Where sounds are heard from (dqaudio): the head's orientation (rows, world
 * axes) and its offset from the viewer's place, as last drawn. 0 if not yet. */
int dqvr_head_world(float orient[9], float offset[3]);
/* The cockpit being drawn (build 86): how far ahead of the ship's centre
 * its nose reaches, in game units (the cockpit models: their nose), so that the
 * player's own shots fired ahead stay hidden until they are past it rather
 * than coming out of the dashboard; -1: the ship's own front (the original
 * and the remastered cockpits: Rebirth has it, the ship model's); 0: no
 * cockpit is drawn. */
float dqvr_cockpit_nose(void);

/* Once a frame (build 86): whether the player is cloaked, so the 3D cockpit
 * is seen through (cloak_cockpit), fading over a third of a second. */
void dqvr_set_cloaked(int cloaked);
/* Each time Descent's ship gauge is drawn (build 100, gauges.cpp's
 * draw_player_ship): how much of the ship it shows while cloaked (0 hidden,
 * 1 shown: its cloak fade, which fades the ship out as the cloak starts and
 * flickers it in the cloak's last 3 s), so the cockpit's see-through runs
 * with it. */
void dqvr_set_cloak_gauge(float shown);
/* Once a frame (build 96): whether the player is invulnerable (as Descent's
 * ship gauge shows it: not while faking it), its seconds left (in its last
 * 4 the force field blinks, as the gauge does) and the game's time in
 * seconds (the field runs on it, so it stands still when the game does). */
void dqvr_set_invulnerable(int invulnerable, float seconds_left, double game_seconds);
/* The ship seen from outside (build 101: the exit sequence): how strongly
 * its simplified shield shows now (0: not at all), as the cockpit's force
 * field does: pulsing, its flare as it comes on, blinking in its last 4 s,
 * fading as it breaks up. */
float dqvr_ship_shield(void);

/* A level's warm-up (build 90; setting level_warmup): Rebirth calls
 * dqvr_level_loaded once a level is loaded and its textures cached (and,
 * build 100, the cloak and the force field are taken off at once there: the
 * game has just taken them off), and
 * while dqvr_level_warming returns 1 it draws the level but doesn't run
 * it (no time passes): the view stays dark while the textures enlarged in
 * the background are finished and put in place, then opens. */
void dqvr_level_loaded(void);
int dqvr_level_warming(void);
/* The view isn't the ship's (the exit sequence watching from outside; until
 * build 110 also looking back at it in the tunnel): no cockpit, HUD or
 * gunsight, as in the split look with no cockpit. Set before each eye is
 * drawn. */
void dqvr_set_world_only(int on);

/* After an eye's scene: end the haze, draw the HUD panels, the gunsight and
 * any screen flash, and let the GPU discard the eye's depth buffer.
 */
void dqvr_finish_eye(int eye);

/* Head steering, once per game frame. ship as above; turn and roll are stick
 * and button inputs in -1..1 (+ = right) that turn and roll your body.
 * Out (-1..1): pitch (+ = nose down), heading (+ = right), bank (+ = left)
 * to steer the ship towards where you are looking.
 */
void dqvr_head_steering(const float ship[9], float turn, float roll, float frametime, float out[3]);

/* The body frame (rows in the world). Returns 0 if there is none. */
int dqvr_body_frame(float body[9]);

/* Forget the body frame (new level, respawn); it restarts from the ship. */
void dqvr_reset_body(void);

/* The virtual screen that Rebirth draws its HUD (and later its menus) on.
 * 16:10, like Descent's 320x200, so that its pixels stay square.
 */
#define DQVR_SCREEN_WIDTH 1024
#define DQVR_SCREEN_HEIGHT 640

/* Draw Rebirth's HUD into the virtual screen's texture: call begin before
 * drawing it, end after. begin returns 0 (draw as usual) when VR is not
 * running or the HUD is off. The panels show the texture from the frame
 * before, so the HUD can be drawn after the eyes.
 */
int dqvr_hud_begin(int width, int height);
void dqvr_hud_end(void);
/* (Build 120) Round the text the game writes over its view (gamerend.cpp):
 * on, each line written (font.cpp's gr_string: the text, and where in the
 * virtual screen, pixels, y down) is checked against what the cockpit's glass
 * shows, and a line not wholly shown there is logged once. */
void dqvr_hud_texts(int on);
/* (Build 120) The screen Rebirth is drawing is the loading box ("Prepare for
 * Descent..."): it is kept up over the dark view while the level that follows
 * warms up. */
void dqvr_note_loading_screen(void);
void dqvr_hud_text(const char *text, int x, int y, int w, int h);
/* (Build 121) A line being written over the view (pixels, y down) that no
 * cockpit or panel shows (the death view's "GAME OVER", slot 0, and "Fire to
 * continue...", slot 1; hud.cpp): shown floating in front of you instead.
 * 0 when not drawing the VR HUD (then draw as usual). */
int dqvr_float_text(int slot, int x, int y, int w, int h);

/* Where Rebirth's 3D view sits on the virtual screen (pixels, y down), with
 * its screen aspect (grd_curscreen->sc_aspect) and Render_zoom, as numbers.
 * The cockpit and reticle use the same projection as the original game.
 */
void dqvr_set_hud_view(int x, int y, int w, int h, float aspect, float zoom);

/* While on, what is drawn glows (shots, explosions): the haze dims it less. */
void dqvr_haze_glow(int on);

/* Rebirth's screen flash (0..1 per channel; negative darkens), shown at the
 * edges of the view.
 */
void dqvr_set_flash(float r, float g, float b);

/* What the gunsight shows: weapons ready to fire, homing missile locked on. */
void dqvr_set_gunsight(int primary_ready, int secondary_ready, int locked);
/* (Build 125) The side the next missile leaves from: -1 left, 1 right, 0
 * the middle (gun 7). For the small gunsight's missile lights. */
void dqvr_set_missile_side(int side);

/* The light around the ship, per channel (1 = a segment's full static
 * light): the cockpit takes a little of it, the ship's outside all of it.
 */
void dqvr_set_cockpit_light(float r, float g, float b);

/* Where the light around the ship comes from: up to 6 samples (the walls of
 * the segment it is in, or beyond them where it is open), 6 floats each: a
 * unit direction in the world, and the light from there per channel (1 = a
 * segment's full static light). The remastered cockpit's inside is lit from
 * those directions accordingly.
 */
void dqvr_set_cockpit_ambient(int count, const float *samples);

/* The player's ship's textures (the polygon model's, in order), as GL
 * texture names in Rebirth's context, for the hull outside the modelled cockpit's
 * glass; given each frame while that cockpit is chosen. */
void dqvr_set_ship_textures(int count, const unsigned *names);

/* Performance over the last ten seconds, as one line of text for the log:
 * returns 1 and fills out when a new summary is ready, else 0.
 */
int dqvr_perf_summary(char *out, int size);

/* Controller vibration. */
#define DQVR_HAND_LEFT 0
#define DQVR_HAND_RIGHT 1
#define DQVR_HAND_BOTH 2
void dqvr_haptic(int hand, float amplitude, float seconds);
/* (Build 107) The same, its cause named (a string that lasts): each cause
 * counted in the session log every 10 s ("haptics: ..."). */
void dqvr_haptic_for(int hand, float amplitude, float seconds, const char *why);

/* Touch controller state. Sticks and analogue values are -1..1 / 0..1 with a
 * dead zone applied. *_pressed is 1 only on the call where the button went
 * down. Returns 0 (and zeroes *input) when the controllers can't be read,
 * for example while the system menu has focus.
 */
struct dqvr_input_t
{
	float left_stick[2], right_stick[2];	/* x right, y forward/up */
	float left_trigger, right_trigger;
	float left_grip, right_grip;
	int a, b, x, y;
	int a_pressed, b_pressed, x_pressed, y_pressed;
	int left_stick_pressed, right_stick_pressed;
	int menu_pressed;
	/* The automap's button held AUTOMAP_HOLD_SECONDS (dqvr.cpp): the automap
	 * (build 75); automap_tapped: let go sooner (its own action's press
	 * comes with it). */
	int automap_pressed, automap_tapped;
	/* (Build 104) Each action (DQVR_DO_*) from its button (the Controls
	 * page): how far it is pressed, 0..1 (the triggers and grips by how
	 * hard; the rest 0 or 1); and a single-press action's press. */
	float action[DQVR_DOS];
	int action_pressed[DQVR_DOS];
};
int dqvr_get_input(struct dqvr_input_t *input);

/* The Controls page (build 104; dqmenu.cpp). Names, for the page and the
 * settings file; each action's button, and the automap's; an action given a
 * button trades buttons with the action that had it (the automap stays on
 * its button if the action now there is a single press, else follows the
 * one it was with); the automap given a button only if that button's
 * action is a single press (returns 0 otherwise); the defaults again. Each
 * saved at once. */
const char *dqvr_button_name(int button);
const char *dqvr_action_name(int action);
int dqvr_action_is_held(int action);
void dqvr_assign_control(int action, int button);
int dqvr_assign_automap(int button);
void dqvr_reset_controls(void);
/* Waiting for a button to give an action (the Controls page): while on, the
 * controllers don't point or press keys on the menus, but the menu button
 * still goes back (Escape); each button counts once let go first. Poll:
 * the button pressed (DQVR_BUTTON_*), -1 none yet. */
void dqvr_capture_begin(void);
int dqvr_capture_poll(void);
void dqvr_capture_end(void);

/* --- Menus in VR (build 72) ------------------------------------------------
 * Menus, title screens, briefings and every screen other than the game's
 * view are shown on a panel ahead of the seat, 4:3 as on Descent's monitors,
 * drawn at twice the virtual screen's size. The controllers point at it: a
 * ray from the hand whose trigger was pulled last, a dot where it meets the
 * panel; the trigger clicks, B or Y goes back (Escape), A or X is Enter, the
 * sticks are the arrow keys. A tap of the left menu button is Escape
 * everywhere (in flight: the game's menu); held a second and let go, a
 * screenshot; held 3 s, the look for comparison. While a name is typed, a
 * keyboard is shown on a second panel, below. */

/* Where the pointer is: on (DQVR_POINTER_*), where on that panel: the
 * screen in the virtual screen's pixels (DQVR_SCREEN_WIDTH x
 * DQVR_SCREEN_HEIGHT), the keyboard in its own (DQVR_KEYBOARD_WIDTH x
 * DQVR_KEYBOARD_HEIGHT); whether its trigger is held. */
#define DQVR_POINTER_NONE 0
#define DQVR_POINTER_SCREEN 1
#define DQVR_POINTER_KEYBOARD 2
#define DQVR_KEYBOARD_WIDTH DQVR_SCREEN_WIDTH
#define DQVR_KEYBOARD_HEIGHT (DQVR_SCREEN_HEIGHT / 2)
struct dqvr_pointer_t
{
	int on;
	float x, y;
	int down;
};
/* Returns 1 with the pointer's state as last read (on a screen shown on the
 * panel), 0 when there is none (the game's view). */
int dqvr_pointer(struct dqvr_pointer_t *pointer);
/* The screen just drawn has nothing to point at (the score at the end of a
 * level): no ray, and a trigger pulled is Enter, as A, B, X and Y are keys,
 * so any button goes on. Given each frame (dqmenu.cpp). */
void dqvr_set_screen_passive(int passive);

/* A line in the session log (dxx-reality.log), timestamped. */
void dqvr_log(const char *line);

/* Keys from the controllers' buttons, in the order pressed: each a press
 * and its release; 0 when there are no more. */
#define DQVR_KEY_ESCAPE 1
#define DQVR_KEY_ENTER 2
#define DQVR_KEY_UP 3
#define DQVR_KEY_DOWN 4
#define DQVR_KEY_LEFT 5
#define DQVR_KEY_RIGHT 6
#define DQVR_KEY_DELETE 7	/* a grip held in the menus (build 107): Ctrl-D, delete */
int dqvr_next_key(void);

/* The keyboard's panel: Rebirth draws it, each frame it is wanted, between
 * these, into the top half of its virtual screen's coordinates (0..
 * DQVR_KEYBOARD_WIDTH, 0..DQVR_KEYBOARD_HEIGHT), which land in the
 * keyboard's own image. dqvr_keyboard_begin returns 0 if it can't be shown
 * (then don't draw). Called just before the frame is shown. */
int dqvr_keyboard_begin(void);
void dqvr_keyboard_end(void);

/* The controls' reminder (build 102): a line of small text on a strip of its
 * own just under the menus' panel. Rebirth draws it, each frame a screen is
 * shown without the keyboard, between these, into the top DQVR_HINT_HEIGHT
 * rows of the keyboard's coordinates (cleared black first). dqvr_hint_begin
 * returns 0 if it can't be shown (the game's view was drawn this frame, or
 * no panel): then don't draw. */
#define DQVR_HINT_HEIGHT 32
int dqvr_hint_begin(void);
void dqvr_hint_end(void);

/* A short tick in the hand that points (a key typed, an item chosen). */
void dqvr_pointer_tick(void);

/* 2D art about to be loaded (dqgl): DQVR_FLAT_GLYPHS around a font's sheet
 * (enlarged with smooth, crisp outlines), DQVR_FLAT_PICTURE around a
 * picture's 2D blit (enlarged smooth and lightly sharpened, if it loads
 * while the menus' screen is drawn); DQVR_FLAT_NONE after. */
#define DQVR_FLAT_NONE 0
#define DQVR_FLAT_PICTURE 1
#define DQVR_FLAT_GLYPHS 2
void dqvr_set_flat_art(int mode);
/* Text drawn brighter (build 100): Rebirth's strings in one colour have it
 * multiplied by this (1 as ever); the briefings set 1.15 while they draw
 * their lettering (playtest: "sometimes hard to read against the
 * background"). */
void dqvr_set_text_gain(float gain);
float dqvr_text_gain(void);

/* The effects probe (the Testing menu): starts once the game's view is
 * drawn again. */
void dqvr_request_probe(void);
/* The Testing menu's switch: every new ship has every weapon (not saved). */
void dqvr_set_test_all_weapons(int on);
/* The Testing menu's switch (build 113): New Game offers every level (not saved). */
void dqvr_set_test_any_level(int on);
/* (Build 120) Dev mode (Gameplay's "Dev mode (spoilers)", saved): the Testing
 * menu, now "Dev mode (spoilers)", in Options. Turned off, what it had turned
 * on goes off too (every weapon, every level, cloak and invulnerability at
 * will, the split view). */
int dqvr_dev_mode(void);
void dqvr_set_dev_mode(int on);
/* (Build 120) Dev mode's split view: each eye's view in two halves, ours on
 * the left and Descent's own on the right (not saved). Until build 120 the
 * left menu button held 3 s went through the looks; no longer. */
int dqvr_split_view(void);
void dqvr_set_split_view(int on);
/* The version shown on the title screen (build 113): "DXX-Reality v1.0" in a
 * release build, else "DXX-Reality Test Build N" (N the CI run's number). */
const char *dqvr_version_text(void);
/* The Graphics menu's first choice (build 103): Descent's own look (1) or
 * ours (0), at once and saved (original_look). */
/* A saved game's picture (build 104; state.cpp): the view ahead in flight,
 * as last seen (a few frames before the menu), width x height RGB, rows from
 * the top (at most 400 x 200). 0 if there is none (nothing flown yet). */
int dqvr_view_thumbnail(unsigned char *rgb, int width, int height);
int dqvr_original_look(void);
void dqvr_set_original_look(int on);

/* The weapon screens (dqvr_settings_t's weapon_boxes; Gameplay), saved;
 * and the Testing menu's cloak and invulnerability (build 95): on, they stay
 * on in flight (game.cpp renews them before they would run out), and end as
 * they are turned off; not saved (off as the game starts). */
void dqvr_set_weapon_boxes(int layout);
int dqvr_test_cloak(void);
int dqvr_test_invulnerable(void);
void dqvr_set_test_cloak(int on);
/* (Build 129) The dev mode menu's "Every access card" ("Grant all keycards"
 * until build 130): while on, the ship
 * has all three access cards (game.cpp gives them, and keeps those really
 * picked up apart, to go back to when it is turned off). */
int dqvr_test_all_keys(void);
void dqvr_set_test_all_keys(int on);
void dqvr_set_test_invulnerable(int on);
/* The Testing menu's "for 30 s" (build 98): a cloak or invulnerability as a
 * pickup gives it, to run out as it would; asked for by the menu, taken
 * (once) by game.cpp in flight. */
enum
{
	DQVR_TEST_CLOAK = 1,
	DQVR_TEST_INVULNERABLE = 2,
};
void dqvr_request_test_power(int which);
int dqvr_take_test_powers(void);
/* The dev mode menu's ticks, the pilot's (build 127; playtest: they "all get
 * turned off/reset whenever I change pilot profiles or quit and restart the
 * game"): kept in the pilot's .plx with dev mode (playsave.cpp), put into
 * effect as the pilot is read (only with dev mode on); dqvr_dev_toggles
 * says which are on now. Turning dev mode off still turns them all off. */
enum
{
	DQVR_DEV_ALL_WEAPONS = 1,
	DQVR_DEV_ANY_LEVEL = 2,
	DQVR_DEV_CLOAK = 4,
	DQVR_DEV_INVULNERABLE = 8,
	DQVR_DEV_SPLIT_VIEW = 16,
	DQVR_DEV_ALL_KEYS = 32,	/* (build 129) */
};
int dqvr_dev_toggles(void);
void dqvr_set_dev_toggles(int toggles);
/* (Build 122: one 3D cockpit, the model; no choice of cockpit, so no
 * dqvr_set_cockpit_model, dqvr_cockpit_choices or dqvr_cockpit_name.) */

/* The Graphics page (quest/engine/rebirth/dqmenu.cpp, build 74).
 * dqvr_settings_for_edit: our settings (not the comparison look's), to
 * change in place; then dqvr_settings_changed puts what changed into effect
 * (what is read as it is drawn takes effect at once; anti-aliasing,
 * anisotropic filtering, texture enlarging, foveation and the 3D cockpit
 * when the game next starts), and dqvr_settings_save writes
 * dxx-reality.ini. dqvr_settings_defaults: the defaults;
 * dqvr_settings_at_start: the settings the game started with. */
struct dqvr_settings_t *dqvr_settings_for_edit(void);
const struct dqvr_settings_t *dqvr_settings_defaults(void);
const struct dqvr_settings_t *dqvr_settings_at_start(void);
void dqvr_settings_changed(void);
void dqvr_settings_save(void);
/* (Build 143, Graphics > Menus and fonts) dqvr_hires_pack_installed: the
 * high-resolution pack (d1xr-hires.dxa) is in the game's folder.
 * dqvr_menu_art: the menus' pictures and fonts since the game started (the
 * setting menu_art as it was then, the pack being there or not): 0 the
 * pack's, 1 Descent's originals as they are, 2 the originals upscaled; the
 * pack is left unopened (physfsx.cpp) unless 0. dqvr_menu_art_for: what a
 * setting gives, with the pack there or not. */
int dqvr_hires_pack_installed(void);
int dqvr_menu_art(void);
int dqvr_menu_art_for(int setting);
/* (Build 144) Android ending the app while the game can't end its own way
 * (a menu's own loop running: inferno.cpp's quit): noted in the session log
 * and launches.log ("closed: ...", `why` after it), then the process ends at
 * once, as Android would end it 10 s later. Doesn't return. */
void dqvr_end_now(const char *why);
/* A menu over the game (the Graphics page opened in flight): while on, the
 * game's view is drawn under the menus (Rebirth's game window draws its
 * frame though a menu is in front: game.cpp), the menus' picture of the
 * last frame on the panel in it, over the cockpit, and the pointer is read
 * in the game's frames. The menu clears its picture see-through first
 * (dqvr_clear_screen), so only its own box hides the game. */
void dqvr_set_menu_over_game(int on);
int dqvr_menu_over_game(void);
void dqvr_clear_screen(void);

/* --- The automap in VR (build 75) -------------------------------------------
 * Rebirth's automap (quest/engine/rebirth/dqautomap.inc, part of
 * automap.cpp) draws its frame, title, help and the level's name into the
 * menus' picture, then hands the map here: a model in front of you, in
 * stereo, with that picture on a screen behind it. Each frame:
 * dqvr_automap_begin with the view (Rebirth's units and axes) begins the
 * headset's frame and gives your head's place in the world (between your
 * eyes); 0 if no frame was begun (draw nothing). dqvr_automap_draw draws the
 * lines and dots (the world's coordinates) in both eyes and ends the frame. */
struct dqvr_automap_view_t
{
	float target[3];	/* the point the view turns about */
	float rvec[3], uvec[3], fvec[3];	/* the view's axes */
	float distance;	/* the view's camera from the target */
};
struct dqvr_automap_line_t
{
	float from[3], to[3];
	float rgb[3];	/* 0..1, as Descent's palette (gamma-encoded) */
	float width;	/* pixels */
};
struct dqvr_automap_disc_t
{
	float centre[3];
	float radius;
	float rgb[3];
};
int dqvr_automap_begin(const struct dqvr_automap_view_t *view, float head[3]);
void dqvr_automap_draw(const struct dqvr_automap_line_t *lines, int line_count, const struct dqvr_automap_disc_t *discs, int disc_count);

#ifdef __cplusplus
}
#endif
