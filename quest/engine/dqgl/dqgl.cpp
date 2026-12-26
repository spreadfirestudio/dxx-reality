// Descent Quest: emulation of the OpenGL ES 1.1 fixed-function calls that
// D1X-Rebirth uses, on top of OpenGL ES 3.
//
// Rebirth's renderer is redirected here by quest/engine/compat/GLES/gl.h.
// This file deliberately includes the real OpenGL ES 3 header instead, so the
// dqgl_* functions below can call the real entry points.
//
// What is emulated:
//   - matrix stacks (modelview, projection, texture) and the usual matrix calls
//   - client-side vertex, color and texture-coordinate arrays, drawn with one
//     shader through the default vertex array object
//   - the current color, alpha test, texture enable and texture environment
//   - GL_GENERATE_MIPMAP (done with glGenerateMipmap after each upload)
// Everything else goes straight to OpenGL ES 3.
//
// Added for VR (not part of OpenGL ES 1):
//   - distance haze, set with dqgl_set_haze() around the 3D scene
//   - per-pixel dynamic lighting (dqgl_set_pixel_lights/_lighting): walls
//     are lit pixel by pixel from the lights near them, by Descent's rule
//   - bump mapping and shine (dqgl_set_texture_material, dqgl_set_bump):
//     each enlarged texture gets a relief map, made in the background from
//     its brightness (make_relief); walls whose texture is tagged organic or
//     metal are lit with it, metal by its finish (polished, plated, rough)
//   - corner shading (dqgl_set_corners): walls darken towards the walls
//     they meet in inside corners
//   - colours clamped to 0..1 as fixed-function OpenGL does
//   - texture upscaling (dqgl_set_texture_upscale): small textures are
//     enlarged when uploaded, smoothly or crisply by content (upscale_rgba).
//     Textures first loaded while the world is being drawn (Rebirth loads
//     robots, sprites and explosions as they come into view) are enlarged on
//     background threads instead: the original is used until the enlarged one
//     is ready, and dqgl_upload_upscaled() puts a few in place each frame, so
//     a burst of new textures doesn't stall a frame.
//   - an emissive mark (dqgl_set_mark_emissive, dqgl_set_emissive): while
//     the world is drawn, each pixel's alpha says how strongly the surface
//     there gives off light, for dqvr's glow. Blending is kept as Rebirth
//     sets it for colour; only the alpha channel's is replaced. Walls'
//     strengths are marked as 0..0.8 (WALL_EMISSIVE), leaving the top of the
//     range to sprites, which glow more strongly.
//   - sprites (dqgl_set_sprite): shots, explosions and sparks mark their
//     pixels by their own alpha (up to 1, kept at the most, so their
//     transparent parts don't unmark a light behind them). They are drawn
//     as if a little nearer than they are (so a fireball on a wall isn't cut
//     off flat by it), and their textures are enlarged smoothly, in the
//     background, the large ones too; energy shots' (soft sprites) are also
//     made hazy, translucent towards their rims. Smoke (a veil) leaves the
//     mark alone.
//   - animation frames in between (dqgl_set_next_frame): the frame drawn
//     blends into the next as the time between them passes; cross-faded, or
//     (spinning powerups) each slid along how its pixels move, worked out in
//     the background (frame_flow).

#include <GLES3/gl3.h>
#include "dqart.h"	// 2D art enlarged for the menus (build 72)
#include <EGL/egl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <sys/resource.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG_TAG "DescentQuest"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#else	// desktop test builds
#include <cstdio>
#define LOGI(...) (std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr))
#define LOGE(...) (std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr))
#endif

namespace {

// OpenGL ES 1.x enums (kept in sync with compat/GLES/gl.h).
constexpr GLenum MODELVIEW = 0x1700, PROJECTION = 0x1701, TEXTURE = 0x1702;
constexpr GLenum MATRIX_MODE = 0x0BA0, MODELVIEW_MATRIX = 0x0BA6, PROJECTION_MATRIX = 0x0BA7, TEXTURE_MATRIX = 0x0BA8;
constexpr GLenum VERTEX_ARRAY = 0x8074, COLOR_ARRAY = 0x8076, TEXTURE_COORD_ARRAY = 0x8078;
constexpr GLenum ALPHA_TEST = 0x0BC0, ALPHA_TEST_FUNC = 0x0BC1, ALPHA_TEST_REF = 0x0BC2;
constexpr GLenum LIGHTING = 0x0B50, FOG = 0x0B60, POINT_SMOOTH = 0x0B10, LINE_SMOOTH = 0x0B20;
constexpr GLenum COLOR_MATERIAL = 0x0B57, NORMALIZE = 0x0BA1, RESCALE_NORMAL = 0x803A;
constexpr GLenum TEXTURE_ENV = 0x2300, TEXTURE_ENV_MODE = 0x2200;
constexpr GLenum MODULATE = 0x2100, DECAL = 0x2101, ADD = 0x0104;
constexpr GLenum PERSPECTIVE_CORRECTION_HINT = 0x0C50, POINT_SMOOTH_HINT = 0x0C51, LINE_SMOOTH_HINT = 0x0C52, FOG_HINT = 0x0C54;
constexpr GLenum GENERATE_MIPMAP = 0x8191;

// Attribute locations in the shader.
constexpr GLuint ATTR_POS = 0, ATTR_COLOR = 1, ATTR_TEX = 2;

using Mat4 = std::array<GLfloat, 16>;  // column-major, as OpenGL expects

constexpr Mat4 identity()
{
	return {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1};
}

Mat4 multiply(const Mat4 &a, const Mat4 &b)
{
	Mat4 r{};
	for (int col = 0; col < 4; ++col)
		for (int row = 0; row < 4; ++row)
		{
			GLfloat s = 0;
			for (int k = 0; k < 4; ++k)
				s += a[k * 4 + row] * b[col * 4 + k];
			r[col * 4 + row] = s;
		}
	return r;
}

struct ClientArray
{
	bool enabled = false;
	GLint size = 4;
	GLenum type = GL_FLOAT;
	GLsizei stride = 0;
	const void *pointer = nullptr;
};

// Sprite modes (dqgl_set_sprite): none; a sprite (glows by its own alpha,
// drawn nearer, its textures enlarged as sprites); a soft sprite (the same,
// its textures also made hazy, a little translucent, and more so towards
// their rims: energy shots); a veil (smoke: the emissive mark is left as it
// is); a glow (a sprite whose textures are thin bright line work, the
// shockwave rings, the energy centre's field: its outlines smoothed rather
// than enlarged pixel by pixel, soft-edged and a little translucent; also
// for wall textures, which wrap); misty (a sprite feathered more towards
// its edges, and a little translucent: spreadfire's blue blasts; plain
// sprites are feathered a little); a ring (a glow sprite whose brightest
// line work, the shockwaves' white lightning, stays crisp, white and opaque,
// as in the original).
// Effects left out while they are measured (dqgl_set_probe; dqvr's probe:
// the right eye without each in turn). The alpha test: kept in every
// draw's program, as before build 63. Faint lights: all kept, as before
// build 64.
constexpr int DQGL_PROBE_LIGHTS = 1, DQGL_PROBE_BUMP = 2, DQGL_PROBE_CORNERS = 4, DQGL_PROBE_EDGES = 8, DQGL_PROBE_SEAMS = 16,
	DQGL_PROBE_HAZE = 32, DQGL_PROBE_ALPHA_TEST = 64, DQGL_PROBE_FAINT = 128, DQGL_PROBE_MODEL_EDGES = 256, DQGL_PROBE_LIGHT_LOOP = 512,
	DQGL_PROBE_FRAMES = 2048, DQGL_PROBE_SHAPED = 4096;
// (EDGES: walls' softened edges; MODEL_EDGES: robots' and other models';
// LIGHT_LOOP: each light worked out at every pixel, even beyond its reach,
// as before build 65; FRAMES: animations' frames not blended; SHAPED:
// explosions' and shots' volume and feathered edges off. 1024 was build
// 67's far relief fading, taken out in build 68: it saved nothing.)
constexpr int DQGL_SPRITE_NONE = 0, DQGL_SPRITE = 1, DQGL_SPRITE_SOFT = 2, DQGL_SPRITE_VEIL = 3, DQGL_SPRITE_GLOW = 4, DQGL_SPRITE_MISTY = 5,
	DQGL_SPRITE_RING = 6;
// 2D art (dqgl_set_flat_art): none, a picture, a sheet of glyphs (a font).
constexpr int DQGL_FLAT_NONE = 0, DQGL_FLAT_PICTURE = 1, DQGL_FLAT_GLYPHS = 2;
// 2D art is enlarged to at most this many texels across.
constexpr int FLAT_ART_MAX_SIZE = 4096;
constexpr size_t FLAT_PICTURES_KEPT = 4;	// (build 100) enlarged menu pictures kept for when they load again

struct State
{
	std::vector<Mat4> modelview{identity()};
	std::vector<Mat4> projection{identity()};
	std::vector<Mat4> texture{identity()};
	GLenum matrix_mode = MODELVIEW;

	ClientArray vertex, color, texcoord;
	std::array<GLfloat, 4> current_color{1, 1, 1, 1};

	bool texture_2d = false;
	bool alpha_test = false;
	GLenum alpha_func = GL_ALWAYS;
	GLfloat alpha_ref = 0;
	GLenum tex_env_mode = MODULATE;
	GLfloat point_size = 1;

	GLuint bound_texture = 0;
	std::unordered_set<GLuint> generate_mipmap;

	// Blending, tracked so the haze can fade additive effects correctly.
	bool blend = false;
	GLenum blend_src = GL_ONE, blend_dst = GL_ZERO;

	// The emissive mark in alpha (see the top of the file).
	bool mark_emissive = false;
	GLfloat emissive = 0;
	bool emissive_applied = false;	// the real blend state is set for the mark
	GLfloat emissive_applied_value = -1;
	int emissive_applied_sprite = DQGL_SPRITE_NONE;
	bool emissive_applied_classic = false;

	// Sprites (dqgl_set_sprite): drawing one (it glows by its own alpha, and
	// textures loaded now are enlarged as sprites), and how much nearer it is
	// drawn, in depth only (world units; 0: as it is).
	int sprite = DQGL_SPRITE_NONE;
	GLfloat sprite_pull = 0;
	GLfloat pull_applied = -1;
	GLfloat colour_most_applied = -1;
	// Soft clipping (dqgl_set_soft_planes): walls a glow being drawn fades
	// out towards (planes in the eye's space, facing into the room), over
	// what distance.
	std::vector<GLfloat> soft_planes;
	GLfloat softness = 0;
	int soft_applied = -1;

	// Surfaces that give off light and move (dqgl_set_surface: lava), and the
	// time their movement follows (seconds, dqgl_set_time).
	int surface = 0;
	int surface_applied = -1;
	GLfloat surface_strength = 1;	// (build 110) the veins' (dqgl_set_surface_strength)
	GLfloat time = 0;

	// Texture upscaling: the factor, and the textures enlarged by it.
	int texture_upscale = 1;
	std::unordered_set<GLuint> upscaled;
	// Sprites waiting to be enlarged in the background: their originals are
	// filtered smoothly meanwhile (Rebirth's classic filter would show their
	// pixels as crisp blocks, for a moment, where the shot first hits).
	std::unordered_set<GLuint> smooth_meanwhile;
	// Descent's own look, for comparison (dqgl_set_classic): each enlarged
	// texture's original, kept alongside it (unfiltered, as the game showed
	// its textures), drawn in its place; no relief, no sprites drawn nearer.
	bool classic = false;
	std::unordered_map<GLuint, GLuint> original;
	// Models' textures being loaded (dqgl_set_model_textures): enlarged
	// smoothly, without crisp shapes (robots' fine panel work would keep its
	// pixel steps).
	bool model_textures = false;
	// Wall textures loaded now repeat as rock does (dqgl_set_seamless):
	// their seams, where they meet themselves, are smoothed.
	bool seamless = false;
	// A picture loaded now is seen large (the planet: dqgl_set_picture):
	// remastered at 8x (remaster_picture), in the background.
	bool picture = false;
	// Drawing the sky (dqgl_set_sky: the planet, the stars): no haze.
	bool sky = false;
	// Menus and other 2D screens (build 72): drawn into the menu panel's
	// image (dqgl_set_flat_target), at a scale (dqgl_set_viewport_scale:
	// Rebirth's viewports and lines, in its screen's pixels, are multiplied
	// and moved). Fonts and pictures Rebirth marks as 2D art
	// (dqgl_set_flat_art; pictures only when first loaded there) are
	// enlarged for it, in the background (dqart.h).
	bool flat_target = false;
	int flat_art = DQGL_FLAT_NONE;
	// (Build 143, Graphics > Menus and fonts: "Original") The 2D art marked
	// above uploaded as it is, not enlarged: Descent's originals as Rebirth
	// shows them. Set once, as the game starts (dqvr), before any is loaded.
	// (Build 145: which, bits: 1 the pictures, 2 the fonts' glyphs;
	// "Original, upscaled" has the glyphs alone as they are.)
	int flat_plain = 0;
	// Pictures for the menus' panel enlarged lately (build 100), by their
	// pixels: one loaded again is put in place enlarged at once, rather than
	// shown plain until its enlargement comes back. A briefing loads its
	// background again with each page (titles.cpp's init_new_page): playtesting
	// showed the executive's picture dim with each page and come back a second
	// later (the plain picture, softer, then the sharpened one). The most
	// recent FLAT_PICTURES_KEPT (a 640x480 picture enlarged: 4.9 MB).
	struct FlatPicture
	{
		uint64_t key = 0;
		int w = 0, h = 0, f = 1;
		std::vector<unsigned char> big;
	};
	std::deque<FlatPicture> flat_pictures;
	// (Build 104) Menu pictures and glyph sheets being enlarged: by texture,
	// the upload each enlarges (dqgl_flat_pending: the panel waits for them,
	// rather than show them plain and then change).
	std::unordered_map<GLuint, uint32_t> flat_pending;
	GLfloat viewport_scale = 1;
	GLint viewport_dx = 0, viewport_dy = 0;
	int upscaled_count = 0, upscaled_crisp = 0, upscaled_background = 0;
	// Each texture's latest upload, numbered: an enlargement finished in the
	// background is used only if its texture hasn't been replaced or deleted
	// since (texture names are reused).
	std::unordered_map<GLuint, uint32_t> upload_number;
	uint32_t uploads = 0;
	// Every image put in a texture, on the main thread: Rebirth's, and the
	// enlarged ones from the background (dqgl_upload_count).
	uint32_t images_uploaded = 0;

	// Distance haze.
	bool haze = false;
	std::array<GLfloat, 3> haze_color{};
	std::array<GLfloat, 3> haze_params{};	// start, 1 / distance, strength
	std::array<GLfloat, 2> haze_scale{1, 1};
	bool haze_glow = false;	// drawing something that glows: less haze

	// Per-pixel dynamic lighting: this eye's lights (8 floats each, see
	// dqgl_set_pixel_lights), and while a wall is drawn, the most a colour
	// channel may reach (0: off).
	std::vector<GLfloat> pixel_lights;
	GLfloat pixel_most = 0;
	// While drawing an object: lights within the radius of this point (its
	// own light, at its centre) are left out (radius 0: none).
	std::array<GLfloat, 4> pixel_exclusion{0, 0, 0, 0};
	int pixel_lights_applied = -1;	// how many the program was last given

	// Bump mapping: each texture's relief map (a texture of its own, made in
	// the background) and material (DQGL_MATERIAL_*, from Rebirth), the
	// strengths (0 off), and the level's "up" in this eye's space.
	std::unordered_map<GLuint, GLuint> relief;
	std::unordered_map<GLuint, int> material;
	GLfloat bump_strength = 0, shine_strength = 0;
	// (Build 114) The clip plane (dqgl_set_clip_plane), in the eye's space.
	bool clip_on = false;
	std::array<GLfloat, 4> clip_plane{};
	// (Build 118) The daylight haze at the exit tunnel's end
	// (dqgl_set_exit_haze), in the eye's space; held off for the light's own
	// glows (dqgl_hold_exit_haze).
	bool exit_haze = false, exit_haze_held = false;
	std::array<GLfloat, 4> exit_plane{}, exit_centre{}, exit_params{}, exit_colour{};
	// Relief and shine's reach (dqgl_set_detail_distance): full nearer than
	// [0], none past [1]; unlimited until set.
	GLfloat detail_distance[2] = {1e9f, 2e9f};
	std::array<GLfloat, 3> world_up{0, 1, 0};
	bool bump_applied = false;
	int relief_count = 0;

	// Corner shading: the walls the wall about to be drawn meets in inside
	// corners (4 floats each: the plane, see dqgl_set_corners), and the
	// strength (0 off).
	std::vector<GLfloat> corner_planes;
	GLfloat corner_strength = 0;
	int corners_applied = -1;

	// Softened edges (dqgl_set_edges): the walls across the edges of the
	// wall about to be drawn (a plane, 4 floats each; their light at the
	// edge; their texture), how far the softening reaches, and each
	// texture's average colour (from its upload), for the other wall's.
	// From build 71 (dqgl_set_edge_ends) their light at each end of the
	// edge, and where along it (4 floats: 0 at its start, 1 at its end);
	// until then one light, the two ends' average, all along it.
	std::vector<GLfloat> edge_planes;
	std::array<GLfloat, 4> edge_lights{};
	std::array<GLfloat, 4> edge_end_lights{};
	std::array<GLfloat, 16> edge_lines{};
	std::array<GLuint, 4> edge_textures{};
	// Or their colours, given (dqgl_set_edge_colours; red below 0: none).
	bool edge_coloured = false;
	std::array<GLfloat, 12> edge_colours{};
	// What the wall's own light is multiplied by as drawn, red, green and
	// blue (dqgl_set_edge_tint: the reactor's flashing), for the others'.
	std::array<GLfloat, 3> edge_tint{1, 1, 1};
	GLfloat edge_reach = 0;
	int edges_applied = -1;
	std::unordered_map<GLuint, std::array<GLfloat, 3>> average;

	// Animation frames in between (dqgl_set_next_frame): the next frame of
	// the animation about to be drawn (0: none), how far the time has gone
	// towards it (0..1), and whether its motion is followed. For that, the
	// pixels of frames loaded while dqgl_keep_frames is on (originals, RGBA),
	// and the motion between pairs of them (a texture each, made in the
	// background: frame_flow; keyed by the two textures).
	GLuint next_frame = 0;
	GLfloat next_progress = 0;
	bool next_motion = false;
	bool frames_applied = false;
	bool keep_frames = false;
	struct KeptFrame
	{
		int w = 0, h = 0;
		std::vector<unsigned char> rgba;
	};
	std::unordered_map<GLuint, KeptFrame> kept_frames;
	struct FrameMotion
	{
		GLuint texture = 0;
		int w = 0, h = 0;
	};
	std::unordered_map<uint64_t, FrameMotion> frame_motion;
	std::unordered_set<uint64_t> frame_motion_pending;
	int frame_motion_count = 0;

	// Sprite volume (dqgl_set_volume): how far the sprite being drawn stands
	// out towards the eyes at its middle, in its shape's radii (0: flat), and
	// its shape (a sphere, or a dome over its outline). Per texture loaded as
	// a sprite or an animation's frame, its heights (make_heights); this
	// eye's offset from the point between the eyes (dqgl_set_eye_shift).
	GLfloat volume = 0;
	bool volume_sphere = false;
	bool volume_applied = false;
	// Feathered edges (dqgl_set_feather): over how many of its texels the
	// sprite being drawn fades in from its outline (0: as it is).
	GLfloat feather = 0;
	bool feather_applied = false;
	// A round picture (dqgl_set_disc): its outline the ellipse disc (centre,
	// radii; texture coordinates), drawn smooth, eased over disc_soft (of
	// the radius); radii 0: off.
	std::array<GLfloat, 4> disc{};
	GLfloat disc_soft = 0;
	std::array<GLfloat, 4> disc_glow{};	// dqgl_set_disc_glow: halo width, strength, limb darkening
	// Seams with walls carrying straight on, mapped differently
	// (dqgl_set_seams): planes (distance from the edge), the next walls'
	// mappings (two planes each), the reach, and the texture they are for.
	std::vector<GLfloat> seam_planes, seam_maps;
	GLfloat seam_reach = 0;
	GLuint seam_texture = 0;
	int seams_applied = -1;
	bool disc_applied = false;
	struct Heights
	{
		GLuint texture = 0;
		GLfloat dome_radius = 0, sphere_radius = 0;	// texture coordinates, across
		GLfloat texel = 0;	// one of the texture's texels, across
		GLfloat cell = 0;	// one of the heights' texels, across
	};
	std::unordered_map<GLuint, Heights> heights;
	GLfloat eye_shift[2] = {0, 0};

	// Shader program, rebuilt if the EGL context changes.
	EGLContext program_context = EGL_NO_CONTEXT;
	GLuint program = 0;
	// The same program without the alpha test (DQ_NO_DISCARD), for draws
	// whose alpha can't fail it (opaque_draw), and which one is in use. A
	// shader that can discard keeps the GPU from rejecting hidden pixels
	// before shading them (early depth test); the walls are drawn near to
	// far (render.cpp), so this lets it skip the ones already hidden.
	// 0: not made (its uniforms didn't match the full one's: see
	// ensure_program).
	GLuint program_opaque = 0;
	int program_used = -1;	// 0 the full program, 1 the one without the test, -1 none yet
	// What each program was last given of the uniforms uploaded only when
	// they change (the *_applied below, for the program in use), kept for
	// the other while one is in use.
	struct Applied
	{
		bool frames = false, volume = false, feather = false, disc = false, bump = false;
		int seams = -1, soft = -1, corners = -1, edges = -1, pixel_lights = -1, surface = -1;
		GLfloat pull = -1, colour_most = -1;
	};
	Applied applied_other;
	// Textures with no see-through texel (every alpha 255), by name, as
	// uploaded (and as enlarged).
	std::unordered_set<GLuint> opaque;
	// Effects left out, for measuring them (dqgl_set_probe, DQGL_PROBE_*).
	int probe = 0;
	GLint u_mvp = -1, u_texmat = -1, u_pointsize = -1, u_tex = -1, u_pull = -1, u_projz = -1, u_colourmost = -1;
	GLint u_texmode = -1, u_alphafunc = -1, u_alpharef = -1, u_clip = -1, u_clipplane = -1;
	GLint u_exithaze = -1, u_exitplane = -1, u_exitcentre = -1, u_exitparams = -1, u_exitcolour = -1;
	GLint u_modelview = -1, u_haze = -1, u_hazecolor = -1, u_hazeparams = -1, u_hazescale = -1;
	GLint u_plights = -1, u_plightpos = -1, u_plightcol = -1, u_plightmost = -1, u_probe = -1;
	GLint u_bump = -1, u_relief = -1, u_bumpparams = -1, u_staticdir = -1, u_finish = -1, u_worldup = -1, u_detail = -1;
	GLint u_corners = -1, u_cornerplanes = -1, u_cornerparams = -1;
	GLint u_edges = -1, u_edgeplanes = -1, u_edgelights = -1, u_edgelines = -1, u_edgereach = -1, u_edgetint = -1;
	GLint u_surface = -1, u_time = -1, u_surfacestrength = -1;
	GLint u_nexttex = -1, u_flow = -1, u_frameblend = -1, u_flowscale = -1;
	GLint u_volume = -1, u_height = -1, u_eye_shift = -1, u_feather = -1, u_disc = -1, u_discsoft = -1, u_discglow = -1;
	GLint u_seams = -1, u_seamplane = -1, u_seammap = -1, u_seamreach = -1, u_texmean = -1;
	GLint u_softplanes = -1, u_softplane = -1, u_softness = -1, u_pull_fs = -1;
};

// The most lights one draw (a wall) is lit by, the nearest and strongest.
constexpr int MAX_DRAW_LIGHTS = 8;
// choose_pixel_lights: the most the lights left out as too faint may add
// together anywhere on a wall (half a step of 8-bit colour).
constexpr float FAINT_TOTAL = 0.5f / 255;

float smoothstep01(float x)
{
	x = std::clamp(x, 0.0f, 1.0f);
	return x * x * (3 - 2 * x);
}

// Texture materials for bump mapping (as dqvr.h's DQVR_MATERIAL_*).
constexpr int DQGL_MATERIAL_ORGANIC = 1, DQGL_MATERIAL_METAL = 2, DQGL_MATERIAL_KIND = 3, DQGL_MATERIAL_INVERT = 4;
constexpr int DQGL_MATERIAL_POLISHED = 8, DQGL_MATERIAL_ROUGH = 16;
// Lava: relief with its pale molten parts deep, a wet sheen on them, no
// crevice darkening. Unpainted: metal whose saturated colour isn't paint
// (it keeps relief and shine).
constexpr int DQGL_MATERIAL_LAVA = 32, DQGL_MATERIAL_UNPAINTED = 64;
// Signs (and hazard stripes): painted plates, their paint SIGN_PAINT_FLAT
// as flat and dull as metal's (the rest of its relief and shine kept).
constexpr int DQGL_MATERIAL_SIGN = 128;
constexpr float SIGN_PAINT_FLAT = 0.6f;
// Robots' hulls (build 114): plated metal whose paint shines too (as signs'),
// a little more from moving lights, and a highlight from the level's own
// light (its guessed direction) as well, so they gleam where no flare or
// shot is near.
constexpr int DQGL_MATERIAL_HULL = 256;

// Corner shading: at the seam, light is cut by CORNER_DARKEST (at corner
// strength 1), easing off over CORNER_REACH units (about a metre).
constexpr GLfloat CORNER_DARKEST = 0.3f, CORNER_REACH = 3.6f;

State &state()
{
	static State s;
	return s;
}

std::vector<Mat4> &current_stack()
{
	auto &s = state();
	switch (s.matrix_mode)
	{
		case PROJECTION: return s.projection;
		case TEXTURE: return s.texture;
		default: return s.modelview;
	}
}

Mat4 &current_matrix()
{
	return current_stack().back();
}

void multiply_current(const Mat4 &m)
{
	auto &c = current_matrix();
	c = multiply(c, m);
}

const char *const vertex_shader_source = R"(#version 300 es
layout(location = 0) in vec4 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec4 a_tex;
uniform mat4 u_mvp;
uniform mat4 u_modelview;
uniform mat4 u_texmat;
uniform float u_pointsize;
uniform vec2 u_hazescale;
uniform float u_pull;	// drawn this much nearer, in depth only (sprites)
uniform float u_colourmost;	// the most a vertex colour may be: 1, more for lights (build 83)
uniform vec4 u_projz;	// the projection of a step towards the eye
out vec4 v_color;
out vec2 v_tex;
out highp vec3 v_eye;
void main()
{
	gl_Position = u_mvp * a_pos;
	if (u_pull > 0.0)
	{
		// The same point, nearer by u_pull (but never at the eye), gives the
		// depth; where it appears is unchanged.
		vec4 p = gl_Position + min(u_pull, 0.6 * gl_Position.w) * u_projz;
		gl_Position.z = p.z / p.w * gl_Position.w;
	}
	// Fixed-function OpenGL clamps colours to 0..1, and Rebirth gives some
	// (robots' light, especially) far above 1. Lights (marked as such: build
	// 83) may be drawn brighter than their texture: robots' red panels.
	v_color = vec4(clamp(a_color.rgb, 0.0, u_colourmost), clamp(a_color.a, 0.0, 1.0));
	v_tex = (u_texmat * a_tex).xy;
	gl_PointSize = u_pointsize;
	// Position relative to the eye, undoing Rebirth's field-of-view scaling of
	// x and y, so that the haze and the lighting depend on true distance.
	vec4 e = u_modelview * a_pos;
	v_eye = vec3(e.xy * u_hazescale, e.z) / e.w;
}
)";

// u_texmode: 0 no texture, 1 modulate, 2 replace, 3 decal, 4 add
// u_alphafunc: 0 never .. 7 always, in OpenGL's order (GL_NEVER + n)
// u_haze: 0 off, 1 blend towards the haze colour, 2 fade out (for additive
//   and darkening effects, which should vanish into the haze, not tint it)
// u_hazeparams: start distance, 1 / haze distance, strength (0..1)
const char *const fragment_shader_source = R"(#version 300 es
precision mediump float;
// The robot makers' veins' light (u_surface 2, build 104): a little more than full
// (build 110: full, and only as far towards it as u_surfacestrength).
const float VEIN_LIGHT = 1.0;
in vec4 v_color;
in highp vec2 v_tex;
in highp vec3 v_eye;
uniform sampler2D u_tex;
uniform int u_texmode;
uniform int u_alphafunc;
uniform float u_alpharef;
// (Build 114) A plane in the eye's space below which nothing is drawn, when
// u_clip is set (dqgl_set_clip_plane: the mine's exit, outside).
uniform int u_clip;
uniform highp vec4 u_clipplane;
// (Build 118) The daylight haze at the exit tunnel's end, when u_exithaze is
// set (dqgl_set_exit_haze; 2: fading what is added, as u_haze's 2).
uniform int u_exithaze;
uniform highp vec4 u_exitplane;	// the way out (unit); w: how far past the opening the eye is
uniform highp vec4 u_exitcentre;	// the opening's middle; w: 1 / its half width
uniform highp vec4 u_exitparams;	// 1 / the ramp's length, the stretch that dissolves wholly, the density at the opening, glows' share
uniform vec4 u_exitcolour;	// the daylight in it; w: how far in it is (0..1)
uniform int u_haze;
uniform vec3 u_hazecolor;
uniform highp vec3 u_hazeparams;
uniform int u_plights;
uniform highp vec4 u_plightpos[8];	// position, reach
uniform vec4 u_plightcol[8];	// colour; how much it shows relief (0..1), plus 2 if dim
uniform float u_plightmost;
// The effects probe's switches the shader reads (dqgl_set_probe: 512).
uniform int u_probe;
// Bump mapping (walls tagged organic or metal; see make_relief):
// u_bumpparams: relief depth, 1 or -1 (-1: pale is deep, as light mortar),
//   shine (0: none), 1 if paint stays flat and dull (metal).
// u_staticdir: where the level's light comes from, at this wall.
uniform int u_bump;
uniform sampler2D u_relief;
uniform vec4 u_bumpparams;
uniform vec3 u_staticdir;
// How far relief and shine reach (build 90, dqgl_set_detail_distance: when
// the GPU is busy, distant walls are drawn flat): full nearer than x,
// fading to none at y (eye-space distance, in world units).
uniform highp vec2 u_detail;
// Metal's finish: shine exponent (tighter when larger), sheen (polished
// metal reflecting the room's light: 0 for none). u_worldup: the level's up.
uniform vec3 u_finish;	// metal's highlight tightness, its sheen; a hull's highlight from the level's light (build 114)
uniform vec3 u_worldup;
// Corner shading: the walls this one meets in inside corners (planes: normal
// into the room, offset), how dark at the seam, and over what distance.
uniform int u_corners;
uniform highp vec4 u_cornerplanes[4];
uniform vec2 u_cornerparams;
// Softened edges (dqgl_set_edges): the walls across this wall's edges (a
// plane through the edge with that wall's facing, divided by the sine of the
// angle between the walls; its light at the edge's start and at its end, or
// -1, and where along the edge, 0 at its start and 1 at its end), and how
// far the softening reaches. Their light is multiplied by the tint, as this
// wall's is as drawn (the reactor's flashing).
uniform int u_edges;
uniform highp vec4 u_edgeplanes[4];
uniform vec2 u_edgelights[4];
uniform highp vec4 u_edgelines[4];
uniform highp float u_edgereach;
uniform vec3 u_edgetint;
// Moving surfaces (1: lava; build 104, 2: the robot makers' veins, their
// purple lit fully), and the time (seconds) they move by.
uniform int u_surface;
uniform highp float u_time;
// (Build 110) The veins: how far towards fully lit (their robot maker
// asleep, a little; awake, about half way).
uniform float u_surfacestrength;
// Animation frames in between (dqgl_set_next_frame): the next frame, and the
// motion between this one and it (red, green: this to the next; blue, alpha:
// the next back to this; 128 + texels x 8, scaled to texture coordinates by
// u_flowscale). u_frameblend: how far along the motion (0..1), how much of
// the next frame, 1 if the motion is followed, 1 to mix colours as they are
// (added on, not blended by opacity). All 0: off.
uniform sampler2D u_nexttex;
uniform sampler2D u_flow;
uniform vec4 u_frameblend;
uniform highp vec2 u_flowscale;
// Sprite volume (dqgl_set_volume): u_volume: how far it stands out at its
// middle (its shape's radii; 0: flat), 1 for a sphere (u_height's green)
// rather than a dome over its outline (red), and that shape's radius
// (texture coordinates, across); u_eye_shift: this eye's offset from the
// point between the eyes (eye units).
uniform vec4 u_volume;
uniform sampler2D u_height;
uniform highp vec2 u_eye_shift;
// Feathered edges (dqgl_set_feather): the opacity eases in from where the
// blurred opacity (u_height's blue) is u_feather.x, just inside the outline,
// to u_feather.y, the width further in. 0: off.
uniform vec2 u_feather;
// A round picture (dqgl_set_disc: the planet outside the mine): its outline
// is the ellipse u_disc (centre, radii; texture coordinates), whatever its
// texels' own stepped outline: opaque inside, clear outside, eased across
// over a pixel and a half, or u_discsoft (of the radius: half a texel of
// the picture) if wider (it is enlarged smoothly, and a razor's edge round
// a soft picture looks cut out). The texels' colour is good to its edge
// (clear texels take their neighbours'). Radii 0: off.
uniform highp vec4 u_disc;
uniform highp float u_discsoft;
// And as a sphere seen whole (dqgl_set_disc_glow): u_discglow.z darker at
// its limb (by how far the surface there faces away: none in the middle),
// and a halo of its own outline's colour round it (its air), u_discglow.y
// opaque at the outline, gone u_discglow.x (of the radius) beyond.
uniform vec4 u_discglow;
// Seams (dqgl_set_seams): where this wall carries straight on into another
// with the same texture mapped differently, the texture blends into the
// other's, as the other maps it (u_seammap: u and v as planes in the eye's
// space), half and half at the edge, none u_seamreach along this wall from
// it (u_seamplane: the distance from the edge). From build 69 (not lava) the
// blend keeps the texture's contrast (each one's difference from the
// texture's average colour, u_texmean, weighted, over the weights' spread:
// two unrelated pictures averaged are flatter, which showed as a smooth band
// along the seam), and the relief is blended across in the same way rather
// than flattened.
uniform int u_seams;
uniform highp vec4 u_seamplane[4];
uniform highp vec4 u_seammap[8];
uniform highp float u_seamreach;
uniform vec3 u_texmean;	// red below 0: not known (a plain blend)
// Soft clipping (dqgl_set_soft_planes): planes (the eye's space, facing
// into the room) a glow fades out towards, over u_softness, where it is
// drawn in depth (u_pull_fs nearer than where it shows): as the depth test
// sees it, so it has faded before a wall would cut it off.
uniform int u_softplanes;
uniform highp vec4 u_softplane[4];
uniform highp float u_softness;
uniform highp float u_pull_fs;
out vec4 o_color;
// Where to read a sprite with volume: a surface standing out from it by its
// height would be seen by this eye shifted from where the point between the
// eyes sees it, by the eye's offset times the height over the distance; so
// the two eyes see it at different depths across it (its outline, at height
// 0, stays where it is). From the screen-space derivatives (so called in
// uniform control flow): texture coordinates per eye unit.
highp vec2 volume_offset()
{
	highp vec2 dx = dFdx(v_eye.xy), dy = dFdy(v_eye.xy);
	highp mat2 uv_per_screen = mat2(dFdx(v_tex), dFdy(v_tex));
	vec2 heights = texture(u_height, v_tex).rg;
	highp float det = dx.x * dy.y - dy.x * dx.y;
	if (abs(det) < 1e-12)
		return vec2(0.0);
	highp mat2 to_uv = uv_per_screen * (mat2(dy.y, -dx.y, -dy.x, dx.x) / det);
	highp float across = length(vec2(to_uv[0][0], to_uv[1][0]));	// texture across per eye unit
	float h = u_volume.y > 0.5 ? heights.g : heights.r;
	highp float raise = u_volume.x * h * u_volume.z / max(across, 1e-6);
	return to_uv * (-u_eye_shift * raise / max(-v_eye.z, 0.1));
}
// The texture, at `at`; between frames of an animation, both frames, each
// slid along its motion to this moment (if followed), mixed.
vec4 frame_texel(highp vec2 at)
{
	vec4 a = texture(u_tex, at);
	if (u_frameblend.y <= 0.0 && u_frameblend.z < 0.5)
		return a;
	vec4 b;
	if (u_frameblend.z > 0.5)
	{
		vec4 f = texture(u_flow, at);
		highp vec2 there = (f.rg * 255.0 - 128.0) * u_flowscale;
		highp vec2 back = (f.ba * 255.0 - 128.0) * u_flowscale;
		// Slid within the frame (half a texel in from its edges): past
		// them, a frame that repeats would show its other side (the
		// hostage's boots above its hands).
		highp vec2 inset_a = 0.5 / vec2(textureSize(u_tex, 0)), inset_b = 0.5 / vec2(textureSize(u_nexttex, 0));
		a = texture(u_tex, clamp(at - u_frameblend.x * there, inset_a, 1.0 - inset_a));
		b = texture(u_nexttex, clamp(at - (1.0 - u_frameblend.x) * back, inset_b, 1.0 - inset_b));
	}
	else
		b = texture(u_nexttex, at);
	float k = u_frameblend.y;
	if (u_frameblend.w > 0.5)
		return mix(a, b, k);
	// By opacity, so that a clear pixel's colour doesn't tint the mix.
	float alpha = mix(a.a, b.a, k);
	vec3 rgb = mix(a.rgb * a.a, b.rgb * b.a, k);
	return vec4(alpha > 0.0 ? rgb / alpha : vec3(0.0), alpha);
}
// The same with the texture's derivatives given (so that it can be read
// only where needed: in a branch, the hardware can't work them out). Walls'
// frames aren't moved along their motion (that is for powerups).
vec4 frame_texel_grad(highp vec2 at, highp vec2 gx, highp vec2 gy)
{
	vec4 a = textureGrad(u_tex, at, gx, gy);
	if (u_frameblend.y <= 0.0)
		return a;
	vec4 b = textureGrad(u_nexttex, at, gx, gy);
	float k = u_frameblend.y;
	if (u_frameblend.w > 0.5)
		return mix(a, b, k);
	float alpha = mix(a.a, b.a, k);
	vec3 rgb = mix(a.rgb * a.a, b.rgb * b.a, k);
	return vec4(alpha > 0.0 ? rgb / alpha : vec3(0.0), alpha);
}
// Lava at `uv`: the surface shimmers (a slow wobble of half a texel or so,
// on top of its own animation), and its hottest parts swell and fade in
// slow patches, as if the heat welled up from below. Both repeat with the
// texture, so neighbouring walls match.
vec4 lava_texel(highp vec2 uv0, highp vec2 gx, highp vec2 gy, bool grad)
{
	highp float tm = u_time;
	highp vec2 uv = uv0 * 6.2831853;
	vec2 wobble = vec2(sin(tm * 0.9 + uv.y * 3.0), sin(tm * 0.7 + uv.x * 2.0));
	vec4 t = grad ? frame_texel_grad(uv0 + 0.007 * wobble, gx, gy) : frame_texel(uv0 + 0.007 * wobble);
	float hot = smoothstep(0.45, 0.85, dot(t.rgb, vec3(0.299, 0.587, 0.114)));
	float swell = 0.5 + 0.5 * sin(uv.x + tm * 1.1) * sin(uv.y - tm * 0.8);
	t.rgb *= 1.0 + 0.22 * hot * swell - 0.12 * (1.0 - hot) * (1.0 - swell);
	return t;
}
// Corner shading, by the distance to each wall this one meets in an inside
// corner (where they meet, two seams' shading multiplies).
float corner_shade()
{
	float shade = 1.0;
	for (int i = 0; i < 4; ++i)
	{
		if (i >= u_corners)
			break;
		highp float d = max(dot(u_cornerplanes[i].xyz, v_eye) + u_cornerplanes[i].w, 0.0);
		float t = 1.0 - smoothstep(0.0, u_cornerparams.y, d);
		shade *= 1.0 - u_cornerparams.x * t * t;
	}
	return shade;
}
// Dynamic light at this pixel, by Descent's rule (lighting.cpp apply_light):
// each light's colour divided by the distance (at least 4), out to its reach;
// dim lights by a quarter of the distance, squared. Per pixel, two edges of
// that rule would show, so they are softened: the "at least 4" is a smooth
// maximum (a flat disc with a rim otherwise; at most 11% dimmer, at 4 units,
// and within 1% beyond 8), and over the last fifth of the reach the light
// fades out. Dim lights reach so little that they are all "at least 4": a
// flat disc, so they fade smoothly over the whole reach instead.
// With bumps, each light lights slopes facing it more and slopes facing away
// less, by how much they turn towards it, and adds to the shine (view:
// towards the eye). How much a light does that with its own direction is its
// own (relief, 0..1): fast lights (shots, muzzle flashes) little, as their
// light sweeps across the bumps so quickly that the texture seems to swim.
// The rest of their light shows the same relief as the level's light (sdir,
// with the fine normal n), so the pattern stays put and only brightens; with
// their own direction they use the coarse normal nc (only larger shapes).
// Their shine is weaker too (half, for no relief at all: their highlights
// flicker across the bumps), in the light's colour (a green shot's highlight
// is green). The viewer's own ship's light (w + 4) gives none: from the eye,
// its highlight would sit wherever a polished wall faces you and follow your
// gaze. face: the wall's own normal.
// A coloured light that is part of the level's own light (w + 8: the keyed
// doors' lights, build 84) also turns the level's light towards its colour:
// Descent counted their light in its own, white, and a light added on top of
// a wall already lit near the most it can be shows nothing. How far within 4
// units is its relief value (its own relief then 1), less with distance as its
// light is; into tint, which the level's light is multiplied by.
vec3 pixel_light(bool bumped, vec3 n, vec3 nc, vec3 face, vec3 sdir, vec3 view, inout vec3 shine, inout vec3 tint)
{
	vec3 sum = vec3(0.0);
	for (int i = 0; i < 8; ++i)
	{
		if (i >= u_plights)
			break;
		highp vec3 to = u_plightpos[i].xyz - v_eye;
		highp float d = length(to);
		highp float reach = u_plightpos[i].w;
		float fade;
		float relief = u_plightcol[i].w;
		float glint = 1.0;
		bool tints = relief > 7.5;
		if (tints)
			relief -= 8.0;
		if (relief > 3.5)
		{
			relief -= 4.0;
			glint = 0.0;
		}
		if (relief > 1.5)
		{
			relief -= 2.0;
			d = (0.25 * d) * (0.25 * d);
			fade = 1.0 - smoothstep(0.0, reach, d);
		}
		else
			fade = clamp((reach - d) / (0.2 * reach), 0.0, 1.0);
		float tint_amount = 0.0;
		if (tints)
		{
			tint_amount = relief;
			relief = 1.0;
		}
		// Out of its reach here: it adds nothing (its light and its shine
		// are both in proportion to fade), so none of its work is done.
		// (The probe's 512: the work done all the same, as before build 65.)
		if (fade <= 0.0 && (u_probe & 512) == 0)
			continue;
		highp float near = 0.5 * (d + 4.0 + sqrt((d - 4.0) * (d - 4.0) + 1.0));
		float strength = fade / near;
		if (tint_amount > 0.0)
		{
			vec3 c = u_plightcol[i].rgb;
			c /= max(max(c.r, c.g), max(c.b, 1e-3));
			tint *= mix(vec3(1.0), c, min(tint_amount * 4.0 * strength, 0.6));
		}
		if (bumped)
		{
			vec3 l = normalize(to);
			float own = 1.0 + dot(nc - face, l);
			float level = 1.0 + 0.8 * dot(n - face, sdir);
			strength *= clamp(mix(level, own, relief), 0.0, 2.0);
			// Shine only from a light on this side of the surface (fading
			// out as it comes round to the edge). A light behind it (a
			// powerup or an explosion behind a door) lines up with the view
			// at one point, where l + view is all but nothing: the
			// highlight's direction, normalised from rounding error at
			// mediump, made a small crisp white speck there, fixed in size
			// and over the light (builds 42-52's "door artifact").
			// Only for a material that shines (u_bumpparams.z: rock and
			// other organic walls don't, and their shine comes to nothing
			// below whatever this adds): skipped, nothing changes.
			float front = u_bumpparams.z > 0.0 ? smoothstep(0.0, 0.2, dot(face, l)) : 0.0;
			if (front > 0.0)
			{
				vec3 half_way = l + view;
				half_way *= inversesqrt(max(dot(half_way, half_way), 1e-3));
				shine += front * glint * (0.5 + 0.5 * relief) * 0.4 * u_plightcol[i].rgb * (fade / near) * pow(max(dot(nc, half_way), 0.0), u_finish.x);
			}
		}
		sum += u_plightcol[i].rgb * strength;
	}
	return sum;
}
void main()
{
	vec4 lit = v_color;
	vec4 t = vec4(1.0);
	highp vec2 at = v_tex;	// where the texture (and relief) is read
	highp vec2 volume_at = u_volume.x > 0.0 ? volume_offset() : vec2(0.0);
	if (u_surface == 1 && u_texmode != 0)
	{
		highp vec2 uv = v_tex * 6.2831853;
		at = v_tex + 0.007 * vec2(sin(u_time * 0.9 + uv.y * 3.0), sin(u_time * 0.7 + uv.x * 2.0));
		t = lava_texel(v_tex, vec2(0.0), vec2(0.0), false);
	}
	else if (u_texmode != 0)
		t = frame_texel(v_tex + volume_at);
	// Seams with walls carrying on, mapped differently: blended into theirs.
	// (Lava as before build 69: a plain blend, its relief flattened.) The
	// relief is blended below, each seam's weight and mapping worked out
	// again there. (Build 69 kept them here for it, in arrays of four,
	// carried through the edges to the relief. In build 70's run everything
	// drawn with this shader was slower than in build 68's at the same
	// place, walls about a quarter, the HUD (no seams) nearly twice: the
	// shader as a whole heavier for the GPU, these the likely cause.)
	float seam_flat = 0.0;
	if (u_seams > 0 && u_texmode != 0)
	{
		highp vec3 ex = dFdx(v_eye), ey = dFdy(v_eye);
		for (int i = 0; i < 4; ++i)
		{
			if (i >= u_seams)
				break;
			highp vec3 mu = u_seammap[2 * i].xyz, mv = u_seammap[2 * i + 1].xyz;
			highp vec2 other_at = vec2(dot(mu, v_eye) + u_seammap[2 * i].w, dot(mv, v_eye) + u_seammap[2 * i + 1].w);
			highp float from_edge = dot(u_seamplane[i].xyz, v_eye) + u_seamplane[i].w;
			float k = 0.5 * (1.0 - smoothstep(0.0, u_seamreach, from_edge));
			if (k > 0.0)
			{
				// The other mapping's derivatives, from the position's.
				highp vec2 gx = vec2(dot(mu, ex), dot(mv, ex)), gy = vec2(dot(mu, ey), dot(mv, ey));
				vec4 other = u_surface == 1 ? lava_texel(other_at, gx, gy, true) : frame_texel_grad(other_at, gx, gy);
				if (u_surface == 1 || u_texmean.r < 0.0)
				{
					t = mix(t, other, k);
					seam_flat = max(seam_flat, k);
				}
				else
				{
					float spread = inversesqrt((1.0 - k) * (1.0 - k) + k * k);
					t = vec4(clamp(u_texmean + ((1.0 - k) * (t.rgb - u_texmean) + k * (other.rgb - u_texmean)) * spread, 0.0, 1.0),
						mix(t.a, other.a, k));
				}
			}
		}
	}
	if (u_feather.y > 0.0)
		t.a *= smoothstep(u_feather.x, u_feather.y, texture(u_height, v_tex + volume_at).b);
	if (u_disc.z > 0.0)
	{
		highp float d = length((v_tex - u_disc.xy) / u_disc.zw);	// 1 on the outline
		highp float width = max(1.5 * fwidth(d), u_discsoft);
		float inside = 1.0 - smoothstep(1.0 - 0.5 * width, 1.0 + 0.5 * width, d);
		t.a = inside;
		if (u_discglow.x > 0.0)
		{
			float dn = min(d, 1.0);
			float facing = sqrt(max(1.0 - dn * dn, 0.0));
			t.rgb *= 1.0 - u_discglow.z * (1.0 - sqrt(facing));
			// The colour a little inside the outline nearest this point (not
			// at it: the pictures were drawn fading to black there).
			highp vec2 rim_at = u_disc.xy + (v_tex - u_disc.xy) / max(d, 1e-4) * 0.88;
			vec3 rim = texture(u_tex, rim_at).rgb;
			float halo = u_discglow.y * (1.0 - smoothstep(1.0, 1.0 + u_discglow.x, d));
			t.rgb = mix(rim, t.rgb, inside);
			t.a = inside + (1.0 - inside) * halo;
		}
	}
	// Softened edges: near where this wall meets the next (the nearest
	// edge), its light eases towards the other wall's, to half way at the
	// seam (where the other does the same), so that the seam is a soft line
	// rather than a razor's edge. The distance is along this wall (the
	// planes are scaled for it). At least a pixel and a half wide, so that
	// distant edges don't flicker. Bump mapped walls also turn towards the
	// two walls' average facing (below), as if the edge were slightly
	// rounded. Each keeps its own texture to the edge (until build 69 its
	// colour also eased towards the other wall's average colour, and its
	// texture was blurred: a line of one flat colour along every edge, like
	// grout; models had kept theirs since builds 55 and 57).
	float edge = 0.0;
	vec3 edge_facing = vec3(0.0);
	if (u_edges > 0)
	{
		highp vec3 ex = dFdx(v_eye), ey = dFdy(v_eye);
		highp float reach = max(u_edgereach, 1.5 * max(length(ex), length(ey)));
		float other = -1.0;
		int nearest = -1;
		for (int i = 0; i < 4; ++i)
		{
			if (i >= u_edges)
				break;
			float near_edge = 1.0 - smoothstep(0.0, reach, abs(dot(u_edgeplanes[i].xyz, v_eye) + u_edgeplanes[i].w));
			if (near_edge > edge)
			{
				edge = near_edge;
				nearest = i;
			}
		}
		if (nearest >= 0)
		{
			edge_facing = normalize(u_edgeplanes[nearest].xyz);
			// The other wall's light here: from its light at one end of the
			// edge to its light at the other, as it is drawn (until build
			// 71 their average all along: brighter than both walls towards
			// the edge's darker end, a light line like grout, and darker
			// than both towards its brighter end).
			highp float along = clamp(dot(u_edgelines[nearest].xyz, v_eye) + u_edgelines[nearest].w, 0.0, 1.0);
			vec2 ends = u_edgelights[nearest];
			other = ends.x < 0.0 ? -1.0 : mix(ends.x, ends.y, float(along));
		}
		if (edge > 0.0 && other >= 0.0)
			lit.rgb = mix(lit.rgb, 0.5 * (lit.rgb + other * u_edgetint), edge);
	}
	vec3 shine = vec3(0.0);
	// Relief and shine fade out with distance when the GPU is busy (build
	// 90); at none, the flat way below (the same sums at 0: depth, crevices,
	// shine and lava's extra brightness all scale with it), and its work
	// isn't done.
	float detail = u_bump > 0 ? 1.0 - smoothstep(u_detail.x, u_detail.y, length(v_eye)) : 0.0;
	if (u_bump > 0 && detail > 0.0)
	{
		// The wall's frame from screen-space derivatives (no tangents needed):
		// its normal, facing the eye, and the directions in which the
		// texture's u and v grow.
		highp vec3 dp1 = dFdx(v_eye), dp2 = dFdy(v_eye);
		highp vec2 duv1 = dFdx(v_tex), duv2 = dFdy(v_tex);
		highp vec3 nr = normalize(cross(dp1, dp2));
		highp vec3 du = cross(dp2, nr) * duv1.x + cross(nr, dp1) * duv2.x;
		highp vec3 dv = cross(dp2, nr) * duv1.y + cross(nr, dp1) * duv2.y;
		highp float scale = inversesqrt(max(max(dot(du, du), dot(dv, dv)), 1e-24));
		vec3 face = dot(nr, v_eye) > 0.0 ? -nr : nr;
		if (edge > 0.0)
			face = normalize(mix(face, normalize(face + edge_facing), edge));
		vec3 view = normalize(-v_eye);
		vec4 r = texture(u_relief, at);
		// The same, coarser (a mip level and a half up): only the larger
		// shapes, for the moving lights.
		vec4 rc = texture(u_relief, at, 1.5);
		// 1: metal (paint stays flat and dull); signs 0.6 (their paint
		// keeps some); 0: no paint; -1: lava (no paint, and no darker
		// crevices: they are its molten parts).
		float metal = u_bumpparams.w;
		float keep = 1.0 - r.b * max(metal, 0.0);	// paint on metal stays flat
		vec2 slope = (r.rg * 255.0 - 128.0) / (127.0 * 8.0) * u_bumpparams.y;
		vec2 coarse = (rc.rg * 255.0 - 128.0) / (127.0 * 8.0) * u_bumpparams.y;
		float height = (r.a * 255.0 - 128.0) / (127.0 * 2.0) * u_bumpparams.y;
		// Near a seam blended across (lava), the relief (which follows this
		// wall's own mapping) is flattened, or its lines would show it.
		float depth = u_bumpparams.x * keep * (1.0 - 1.6 * seam_flat) * detail;
		vec3 tu = vec3(du * scale), tv = vec3(dv * scale);
		// The relief's tilt (fine and coarse), in the eye's space.
		vec3 tilt = slope.x * tu + slope.y * tv, tilt_c = coarse.x * tu + coarse.y * tv;
		// Near seams blended across (not lava), the other walls' relief as
		// they map it, blended as the colour is (its contrast kept): the
		// same on both sides at the seam, so its lines don't show it.
		// (The weight and mapping as for the colour, above.)
		highp vec2 relief_size = vec2(textureSize(u_relief, 0));
		for (int i = 0; i < 4; ++i)
		{
			if (i >= u_seams || u_surface == 1 || u_texmean.r < 0.0)
				break;
			float k = 0.5 * (1.0 - smoothstep(0.0, u_seamreach, dot(u_seamplane[i].xyz, v_eye) + u_seamplane[i].w));
			if (k <= 0.0)
				continue;
			highp vec3 mu = u_seammap[2 * i].xyz, mv = u_seammap[2 * i + 1].xyz;
			highp vec2 other_at = vec2(dot(mu, v_eye) + u_seammap[2 * i].w, dot(mv, v_eye) + u_seammap[2 * i + 1].w);
			// Its u and v grow along their planes' normals, in this wall's
			// plane (scaled as tu, tv are: the larger to 1).
			highp vec3 du_o = mu - dot(mu, nr) * nr, dv_o = mv - dot(mv, nr) * nr;
			highp float scale_o = inversesqrt(max(max(dot(du_o, du_o), dot(dv_o, dv_o)), 1e-24));
			vec3 tu_o = vec3(du_o * scale_o), tv_o = vec3(dv_o * scale_o);
			// At the mip level its steps across the screen ask for
			// (textureLod: cheaper than giving the steps, and this is read in
			// a branch). One read: its fine relief stands for its coarse too
			// (a second read cost as much again, for no difference to see).
			highp vec2 g1 = vec2(dot(mu, dp1), dot(mv, dp1)) * relief_size, g2 = vec2(dot(mu, dp2), dot(mv, dp2)) * relief_size;
			float lod = max(0.5 * log2(max(max(dot(g1, g1), dot(g2, g2)), 1e-8)), 0.0);
			vec4 ro = textureLod(u_relief, other_at, lod);
			vec2 s_o = (ro.rg * 255.0 - 128.0) / (127.0 * 8.0) * u_bumpparams.y;
			float h_o = (ro.a * 255.0 - 128.0) / (127.0 * 2.0) * u_bumpparams.y;
			float spread = inversesqrt((1.0 - k) * (1.0 - k) + k * k);
			vec3 tilt_o = s_o.x * tu_o + s_o.y * tv_o;
			tilt = ((1.0 - k) * tilt + k * tilt_o) * spread;
			tilt_c = ((1.0 - k) * tilt_c + k * tilt_o) * spread;
			height = ((1.0 - k) * height + k * h_o) * spread;
		}
		vec3 n = normalize(face - depth * tilt);
		vec3 nc = normalize(face - depth * tilt_c);
		// The level's light: slopes facing it lighter, others darker, but
		// never past what Descent itself allows (bright walls near lamps
		// would wash out).
		// Lava gives off its own light: its relief is shown as if lit from
		// low across it (so the crust stands out on a floor too).
		vec3 sdir = metal < 0.0 ? normalize(face * 0.6 + tu * 0.7 + tv * 0.4) : u_staticdir;
		// (Lava's crust may stand a little brighter than its own light.)
		vec3 most = max(lit.rgb, vec3(u_plightmost)) * (metal < 0.0 ? 1.0 + 0.25 * detail : 1.0);
		vec3 stat = min(lit.rgb * clamp(1.0 + 0.8 * dot(n - face, sdir), 0.0, 2.0), most) * corner_shade();
		vec3 tint = vec3(1.0);
		vec3 dyn = pixel_light(true, n, nc, face, sdir, view, shine, tint);
		stat *= tint;
		// Crevices a little darker, whatever the light.
		float cavity = 1.0 - 0.25 * detail * keep * step(0.0, metal) * min(u_bumpparams.x / 25.0, 1.0) * smoothstep(0.0, 0.12, -height);
		lit.rgb = min(stat + dyn * u_plightmost, most) * cavity;
		// Shine only from lights whose place is known (the level's light has
		// only a guessed direction), and at most a quarter (more for
		// polished metal, which shines more), approached gradually: a hard
		// limit flattens a strong highlight into a flat patch with sharp
		// edges.
		// (A hull, build 114: its dark paint shines too, if less.)
		float luma = dot(t.rgb, vec3(0.299, 0.587, 0.114));
		float gloss = (u_finish.z > 0.0 ? 0.45 + 0.55 * smoothstep(0.1, 0.6, luma) : smoothstep(0.25, 0.75, luma)) * keep;
		float most_shine = 0.25 * clamp(u_bumpparams.z, 1.0, 2.4);
		shine = most_shine * (vec3(1.0) - exp(-shine * (u_bumpparams.z * gloss / most_shine)));
		// Polished metal also reflects the light around it, the room's and
		// flashes nearby: more where its reflection looks up (lamps are mostly
		// overhead) and at glancing angles, so it changes as you move. Never
		// more than a share of the wall's own light, so it can't wash out.
		if (u_finish.y > 0.0)
		{
			vec3 reflected = reflect(-view, nc);
			float up = smoothstep(-0.3, 0.9, dot(reflected, u_worldup));
			float glance = pow(1.0 - max(dot(nc, view), 0.0), 3.0);
			shine += u_finish.y * gloss * (stat + dyn * u_plightmost) * (0.35 + 0.65 * up) * (0.4 + 0.6 * glance);
		}
		// Robots' hulls (build 114; playtest: "specular lighting on the robot
		// hulls ... especially on larger enemies like bosses and purple
		// hulks"): a highlight from the level's light too, in its colour
		// here, where the light's guessed direction reflects towards the eye;
		// it slides across a face as the head moves.
		if (u_finish.z > 0.0)
		{
			vec3 half_way = normalize(sdir + view);
			float facing = smoothstep(0.0, 0.25, dot(face, sdir));
			shine += u_finish.z * gloss * facing * pow(max(dot(nc, half_way), 0.0), u_finish.x) * stat;
		}
		shine *= detail;
	}
	else if (u_plights > 0)
	{
		vec3 none = vec3(0.0), tint = vec3(1.0);
		vec3 dyn = pixel_light(false, vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0), none, tint);
		vec3 most = max(lit.rgb, vec3(u_plightmost));
		lit.rgb = min(lit.rgb * corner_shade() * tint + dyn * u_plightmost, most);
	}
	else if (u_corners > 0)
		lit.rgb *= corner_shade();
	// The robot makers' veins (build 104; playtest: "make the purple veins in
	// the enemy spawning points glow"): their purple texels (red and blue,
	// no green; the rock round them grey) lit fully and a little more,
	// whatever the light round them, so they shine and the glow takes them.
	if (u_surface == 2 && u_texmode != 0)
		lit.rgb = mix(lit.rgb, vec3(VEIN_LIGHT), u_surfacestrength * smoothstep(0.06, 0.22, min(t.r, t.b) - t.g));
	vec4 c = lit;
	if (u_texmode != 0)
	{
		if (u_texmode == 1)
			c *= t;
		else if (u_texmode == 2)
			c = t;
		else if (u_texmode == 3)
			c = vec4(mix(c.rgb, t.rgb, t.a), c.a);
		else
			c = vec4(c.rgb + t.rgb, c.a * t.a);
	}
	// Shine: in its lights' colours, tinted a little by the metal's own.
	c.rgb += shine * (0.5 + 0.5 * t.rgb);
#ifdef DQ_NO_DISCARD
	// Used only where the alpha test can't fail (dqgl: opaque_draw). The
	// test's uniforms stay in use, so that both programs have the same.
	if (u_alphafunc == 99)
		c.a = u_alpharef;
	if (u_clip == 99)	// (never: the clip's uniforms kept in use; draws with it on use the other program)
		c.a = u_clipplane.w;
#else
	float a = c.a;
	bool pass = true;
	if (u_alphafunc == 0) pass = false;
	else if (u_alphafunc == 1) pass = a < u_alpharef;
	else if (u_alphafunc == 2) pass = a == u_alpharef;
	else if (u_alphafunc == 3) pass = a <= u_alpharef;
	else if (u_alphafunc == 4) pass = a > u_alpharef;
	else if (u_alphafunc == 5) pass = a != u_alpharef;
	else if (u_alphafunc == 6) pass = a >= u_alpharef;
	if (!pass)
		discard;
	if (u_clip != 0 && dot(u_clipplane.xyz, v_eye) + u_clipplane.w < 0.0)
		discard;
#endif
	if (u_softplanes > 0)
	{
		highp float depth = -v_eye.z;
		highp vec3 drawn = v_eye * (max(depth - min(u_pull_fs, 0.6 * depth), 0.0) / max(depth, 1e-4));
		float keep = 1.0;
		for (int i = 0; i < 4; ++i)
		{
			if (i >= u_softplanes)
				break;
			keep *= smoothstep(0.0, u_softness, dot(u_softplane[i].xyz, drawn) + u_softplane[i].w);
		}
		c *= keep;
	}
	if (u_haze != 0)
	{
		highp float d = max(length(v_eye) - u_hazeparams.x, 0.0);
		float h = u_hazeparams.z * (1.0 - exp(-d * u_hazeparams.y));
		if (u_haze == 1)
		{
			// The haze is lit by the light around it, a little: somewhat
			// brighter in lit areas, near black in dark ones. Mostly it
			// darkens (lit much more, it looked milky).
			float light = max(max(lit.r, lit.g), lit.b);
			c.rgb = mix(c.rgb, u_hazecolor * mix(0.5, 1.2, clamp(light, 0.0, 1.0)), h);
		}
		else
			c.rgb *= 1.0 - h;
	}
	if (u_exithaze != 0)
	{
		// (Build 118) The air of the exit tunnel's last stretch, lit by the
		// daylight coming in: thicker towards the opening (as t squared,
		// t from 0 at the ramp's start to 1 at the opening), taken along the
		// line from the eye to here; and the last stretch dissolved into it
		// wholly, so the tunnel's end is never seen as a wall. Its light:
		// brightest on the tunnel's middle line and at the opening, darker
		// towards the walls and back down the tunnel.
		highp float past = dot(u_exitplane.xyz, v_eye) + u_exitplane.w;
		float te = clamp(u_exitplane.w * u_exitparams.x + 1.0, 0.0, 1.0);
		float tp = clamp(past * u_exitparams.x + 1.0, 0.0, 1.0);
		float depth = length(v_eye) * u_exitparams.z * (te * te + te * tp + tp * tp) / 3.0;
		// Coming in (u_exitcolour.w, 0..1): the haze in its first third, its
		// light over all of it (so the opening isn't seen as a square while
		// the light is still faint: the walls round it dissolve as soon).
		float f = max(1.0 - exp(-depth), smoothstep(-u_exitparams.y, 0.0, past)) * min(u_exitcolour.w * 3.0, 1.0);
		highp vec3 rel = v_eye - u_exitcentre.xyz;
		highp vec3 across = rel - u_exitplane.xyz * dot(rel, u_exitplane.xyz);
		float r2 = dot(across, across) * u_exitcentre.w * u_exitcentre.w;
		float light = (0.3 + 0.7 * exp(-1.6 * r2)) * mix(0.15, 1.0, tp * tp) * u_exitcolour.w;
		if (u_exithaze == 1)
			c.rgb = mix(c.rgb, u_exitcolour.rgb * light, f);
		else
			c.rgb *= 1.0 - f * u_exitparams.w;
	}
	o_color = c;
}
)";

GLuint link(GLuint vs, GLuint fs)
{
	GLuint program = glCreateProgram();
	glAttachShader(program, vs);
	glAttachShader(program, fs);
	glLinkProgram(program);
	GLint ok = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		char log[1024];
		glGetProgramInfoLog(program, sizeof(log), nullptr, log);
		LOGE("dqgl: program link failed: %s", log);
		glDeleteProgram(program);
		program = 0;
	}
	return program;
}

// Whether two programs have the same active uniforms at the same locations.
bool same_uniforms(GLuint a, GLuint b)
{
	GLint count_a = 0, count_b = 0;
	glGetProgramiv(a, GL_ACTIVE_UNIFORMS, &count_a);
	glGetProgramiv(b, GL_ACTIVE_UNIFORMS, &count_b);
	if (count_a != count_b)
		return false;
	for (GLint i = 0; i < count_a; ++i)
	{
		char name[128];
		GLsizei length = 0;
		GLint size = 0;
		GLenum type = 0;
		glGetActiveUniform(a, static_cast<GLuint>(i), sizeof(name), &length, &size, &type, name);
		// Every element of an array, not just the first.
		std::string base = name;
		if (base.size() > 3 && base.compare(base.size() - 3, 3, "[0]") == 0)
			base.resize(base.size() - 3);
		for (GLint k = 0; k < size; ++k)
		{
			const std::string element = size > 1 ? base + "[" + std::to_string(k) + "]" : std::string(name);
			if (glGetUniformLocation(a, element.c_str()) != glGetUniformLocation(b, element.c_str()))
				return false;
		}
	}
	return true;
}

GLuint compile(GLenum kind, const char *source)
{
	const GLuint shader = glCreateShader(kind);
	glShaderSource(shader, 1, &source, nullptr);
	glCompileShader(shader);
	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		char log[1024];
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		LOGE("dqgl: shader compile failed: %s", log);
	}
	return shader;
}

void ensure_program()
{
	auto &s = state();
	const EGLContext context = eglGetCurrentContext();
	if (s.program && s.program_context == context)
		return;
	/* (December 16; playtest logs: 2,717 "shader compile failed" lines in a
	 * burst as Android ended the app) No context current (the app's surface
	 * gone as it ends): nothing can be compiled or drawn, so nothing is
	 * tried; a context made current again later gets its programs then. */
	if (context == EGL_NO_CONTEXT)
		return;
	const GLuint vs = compile(GL_VERTEX_SHADER, vertex_shader_source);
	const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment_shader_source);
	s.program = link(vs, fs);
	// The program without the alpha test: the same source with
	// DQ_NO_DISCARD defined (after its #version line). Its uniforms must be
	// where the full one's are, since one set of locations serves both.
	{
		std::string source = fragment_shader_source;
		source.insert(source.find('\n') + 1, "#define DQ_NO_DISCARD\n");
		const GLuint fs_opaque = compile(GL_FRAGMENT_SHADER, source.c_str());
		s.program_opaque = link(vs, fs_opaque);
		glDeleteShader(fs_opaque);
		if (s.program_opaque && !same_uniforms(s.program, s.program_opaque))
		{
			LOGE("dqgl: the program without the alpha test has its uniforms elsewhere: one program for all");
			glDeleteProgram(s.program_opaque);
			s.program_opaque = 0;
		}
		else if (s.program_opaque)
			LOGI("dqgl: a program without the alpha test for opaque draws");
	}
	s.program_used = -1;
	s.applied_other = {};
	glDeleteShader(vs);
	glDeleteShader(fs);
	s.u_mvp = glGetUniformLocation(s.program, "u_mvp");
	s.u_texmat = glGetUniformLocation(s.program, "u_texmat");
	s.u_pointsize = glGetUniformLocation(s.program, "u_pointsize");
	s.u_pull = glGetUniformLocation(s.program, "u_pull");
	s.u_colourmost = glGetUniformLocation(s.program, "u_colourmost");
	s.u_projz = glGetUniformLocation(s.program, "u_projz");
	s.u_surface = glGetUniformLocation(s.program, "u_surface");
	s.u_surfacestrength = glGetUniformLocation(s.program, "u_surfacestrength");
	s.u_time = glGetUniformLocation(s.program, "u_time");
	s.u_tex = glGetUniformLocation(s.program, "u_tex");
	s.u_texmode = glGetUniformLocation(s.program, "u_texmode");
	s.u_alphafunc = glGetUniformLocation(s.program, "u_alphafunc");
	s.u_alpharef = glGetUniformLocation(s.program, "u_alpharef");
	s.u_clip = glGetUniformLocation(s.program, "u_clip");
	s.u_clipplane = glGetUniformLocation(s.program, "u_clipplane");
	s.u_exithaze = glGetUniformLocation(s.program, "u_exithaze");
	s.u_exitplane = glGetUniformLocation(s.program, "u_exitplane");
	s.u_exitcentre = glGetUniformLocation(s.program, "u_exitcentre");
	s.u_exitparams = glGetUniformLocation(s.program, "u_exitparams");
	s.u_exitcolour = glGetUniformLocation(s.program, "u_exitcolour");
	s.u_modelview = glGetUniformLocation(s.program, "u_modelview");
	s.u_haze = glGetUniformLocation(s.program, "u_haze");
	s.u_hazecolor = glGetUniformLocation(s.program, "u_hazecolor");
	s.u_hazeparams = glGetUniformLocation(s.program, "u_hazeparams");
	s.u_hazescale = glGetUniformLocation(s.program, "u_hazescale");
	s.u_plights = glGetUniformLocation(s.program, "u_plights");
	s.u_plightpos = glGetUniformLocation(s.program, "u_plightpos");
	s.u_plightcol = glGetUniformLocation(s.program, "u_plightcol");
	s.u_plightmost = glGetUniformLocation(s.program, "u_plightmost");
	s.u_bump = glGetUniformLocation(s.program, "u_bump");
	s.u_detail = glGetUniformLocation(s.program, "u_detail");
	s.u_relief = glGetUniformLocation(s.program, "u_relief");
	s.u_bumpparams = glGetUniformLocation(s.program, "u_bumpparams");
	s.u_staticdir = glGetUniformLocation(s.program, "u_staticdir");
	s.u_finish = glGetUniformLocation(s.program, "u_finish");
	s.u_worldup = glGetUniformLocation(s.program, "u_worldup");
	s.u_corners = glGetUniformLocation(s.program, "u_corners");
	s.u_cornerplanes = glGetUniformLocation(s.program, "u_cornerplanes");
	s.u_cornerparams = glGetUniformLocation(s.program, "u_cornerparams");
	s.u_edges = glGetUniformLocation(s.program, "u_edges");
	s.u_edgeplanes = glGetUniformLocation(s.program, "u_edgeplanes");
	s.u_edgelights = glGetUniformLocation(s.program, "u_edgelights");
	s.u_edgelines = glGetUniformLocation(s.program, "u_edgelines");
	s.u_edgereach = glGetUniformLocation(s.program, "u_edgereach");
	s.u_edgetint = glGetUniformLocation(s.program, "u_edgetint");
	s.u_probe = glGetUniformLocation(s.program, "u_probe");
	s.u_nexttex = glGetUniformLocation(s.program, "u_nexttex");
	s.u_flow = glGetUniformLocation(s.program, "u_flow");
	s.u_frameblend = glGetUniformLocation(s.program, "u_frameblend");
	s.u_flowscale = glGetUniformLocation(s.program, "u_flowscale");
	s.u_volume = glGetUniformLocation(s.program, "u_volume");
	s.u_height = glGetUniformLocation(s.program, "u_height");
	s.u_eye_shift = glGetUniformLocation(s.program, "u_eye_shift");
	s.u_feather = glGetUniformLocation(s.program, "u_feather");
	s.u_disc = glGetUniformLocation(s.program, "u_disc");
	s.u_discsoft = glGetUniformLocation(s.program, "u_discsoft");
	s.u_discglow = glGetUniformLocation(s.program, "u_discglow");
	s.u_seams = glGetUniformLocation(s.program, "u_seams");
	s.u_seamplane = glGetUniformLocation(s.program, "u_seamplane");
	s.u_seammap = glGetUniformLocation(s.program, "u_seammap");
	s.u_seamreach = glGetUniformLocation(s.program, "u_seamreach");
	s.u_texmean = glGetUniformLocation(s.program, "u_texmean");
	s.u_softplanes = glGetUniformLocation(s.program, "u_softplanes");
	s.u_softplane = glGetUniformLocation(s.program, "u_softplane");
	s.u_softness = glGetUniformLocation(s.program, "u_softness");
	s.u_pull_fs = glGetUniformLocation(s.program, "u_pull_fs");
	s.frames_applied = false;
	s.volume_applied = false;
	s.feather_applied = false;
	s.disc_applied = false;
	s.seams_applied = -1;
	s.soft_applied = -1;
	s.corners_applied = -1;
	s.edges_applied = -1;
	s.pixel_lights_applied = -1;
	s.bump_applied = false;
	s.pull_applied = -1;
	s.colour_most_applied = -1;
	s.surface_applied = -1;
	s.program_context = context;
	LOGI("dqgl: fixed-function emulation ready (%s)", reinterpret_cast<const char *>(glGetString(GL_VERSION)));
}

void bind_array(GLuint location, const ClientArray &a)
{
	glEnableVertexAttribArray(location);
	glVertexAttribPointer(location, a.size, a.type, a.type != GL_FLOAT, a.stride, a.pointer);
}

int texmode_code(GLenum mode)
{
	switch (mode)
	{
		case MODULATE: return 1;
		case GL_REPLACE: return 2;
		case DECAL: return 3;
		case ADD: return 4;
		default: return 1;
	}
}

bool is_fixed_function_cap(GLenum cap)
{
	switch (cap)
	{
		case GL_TEXTURE_2D:
		case ALPHA_TEST:
		case LIGHTING:
		case FOG:
		case POINT_SMOOTH:
		case LINE_SMOOTH:
		case COLOR_MATERIAL:
		case NORMALIZE:
		case RESCALE_NORMAL:
			return true;
		default:
			return false;
	}
}

void set_cap(GLenum cap, bool on)
{
	auto &s = state();
	if (cap == GL_TEXTURE_2D)
		s.texture_2d = on;
	else if (cap == ALPHA_TEST)
		s.alpha_test = on;
	// The others (lighting, fog, smoothing...) are not used by Rebirth's
	// GLES path in a way that matters; ignore them.
}

ClientArray *client_array(GLenum array)
{
	auto &s = state();
	switch (array)
	{
		case VERTEX_ARRAY: return &s.vertex;
		case COLOR_ARRAY: return &s.color;
		case TEXTURE_COORD_ARRAY: return &s.texcoord;
		default: return nullptr;
	}
}

// --- Texture upscaling -------------------------------------------------------

// Descent's wall, robot and sprite textures are 64x64 or smaller: a texel of a
// wall is about 9 cm across in VR. When uploaded they are enlarged by the
// factor set (4), in two ways blended per texel:
//   - organic detail (rock, dirt, speckled metal) is enlarged smoothly:
//     sharpened a little at its own size (an unsharp mask), then a
//     Catmull-Rom bicubic;
//   - defined shapes (stripes, lettering, panel lines, the edges of decals
//     and doors) stay crisp: Scale2x (EPX), once per doubling, which keeps
//     every texel's colour and turns stair-steps into clean diagonals.
// A texel counts as part of a defined shape where it differs strongly from a
// neighbour (an edge) and also has several neighbours of nearly its own
// colour (a region, rather than noise). Everything wraps round (walls tile).
// Transparent texels first take the colour of their opaque neighbours, so
// smooth filtering doesn't darken edges.
// Sprites (explosions, shots: fire and glow, no defined shapes) are enlarged
// smoothly only, with softer edges; the largest explosions (padded to 256
// texels by Rebirth) twice, the rest four times.
constexpr int UPSCALE_MAX_SIZE = 64;	// larger textures (HUD art, fonts) are left alone
constexpr int SPRITE_UPSCALE_MAX_SIZE = 256;
// Soft sprites: blur (source texels), how much of the blurred colour, how
// translucent the rim gets, and how opaque they are at most (about the
// glow's full-weight 0.82, so they glow about as much as before and less
// than other sprites). Build 68 made them 15% less translucent all over (an
// opacity a becomes 1 - 0.85 (1 - a)): until then rim 0.55, opacity 0.8.
// Build 86 again (playtest: the energy shots' sprites 15% less transparent,
// lasers and fusion, models, as they are): 0.856 at most, so they glow a
// little more too (the glow takes their opacity for their strength).
constexpr float SOFT_LESS_TRANSLUCENT = 0.85f * 0.85f;	// builds 68 and 86
constexpr float SOFT_SIGMA = 0.9f, SOFT_HAZE = 0.45f, SOFT_OPACITY = 1 - SOFT_LESS_TRANSLUCENT * (1 - 0.8f);
constexpr float SOFT_RIM = SOFT_LESS_TRANSLUCENT * 0.55f * 0.8f / SOFT_OPACITY;
// Glow sprites: blur of their outlines (source texels), how much of the
// blurred colour, where the blurred opacity becomes the outline (from, full),
// and how opaque they are at most.
constexpr float GLOW_SIGMA = 0.8f, GLOW_HAZE = 0.5f, GLOW_EDGE_FROM = 0.06f, GLOW_EDGE_FULL = 0.45f, GLOW_OPACITY = 0.78f;
// Sprites (explosions) feather towards their edges: each frame's opacity is
// multiplied by its own outline blurred (sigma a fraction of the frame's
// size, at least a texel; outside it transparent), from FROM (none: about
// where the outline was, which is at half) to FULL (all), so that it fades
// in from its outline over a few texels and thin wisps stay faint; misty
// ones (DQGL_SPRITE_MISTY) over more, and a little translucent throughout.
// Not frames under FEATHER_LEAST texels across (sparks: thin streaks).
constexpr float FEATHER_SIGMA = 0.03f, FEATHER_FROM = 0.4f, FEATHER_FULL = 0.9f;
constexpr float MISTY_SIGMA = 0.07f, MISTY_FROM = 0.35f, MISTY_FULL = 1.0f, MISTY_OPACITY = 0.9f;
constexpr int FEATHER_LEAST = 34;
// Rings (DQGL_SPRITE_RING): texels as bright as FROM to FULL (luminance:
// fusion's white and pale pink lightning, the mega missile's yellow; not the
// rings themselves) count as their lightning, kept crisp and opaque.
constexpr float RING_WHITE_FROM = 0.58f, RING_WHITE_FULL = 0.7f;
constexpr float UPSCALE_SHARPEN = 0.7f, UPSCALE_SHARPEN_SIGMA = 0.55f;	// sigma in source texels
constexpr float SHAPE_CONTRAST_FROM = 30, SHAPE_CONTRAST_FULL = 60;	// brightness difference to a neighbour (0..255)
constexpr float SHAPE_SIMILAR_FROM = 2.5f, SHAPE_SIMILAR_FULL = 4.5f;	// neighbours (of 8) of nearly the same colour
constexpr int SHAPE_SAME = 24;	// "nearly the same colour": no channel differs by more (0..255)

float cubic_weight(float x)	// Catmull-Rom
{
	x = std::fabs(x);
	if (x < 1)
		return 1.5f * x * x * x - 2.5f * x * x + 1;
	if (x < 2)
		return -0.5f * x * x * x + 2.5f * x * x - 4 * x + 2;
	return 0;
}

float smooth01(float a, float b, float x)
{
	const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

// Enlarge along x (rows) or y (columns) by f, wrapping; 4 floats a texel.
std::vector<float> enlarge(const std::vector<float> &src, int w, int h, int f, bool along_x)
{
	const int ow = along_x ? w * f : w, oh = along_x ? h : h * f;
	const int n = along_x ? w : h;	// source texels along the enlarged axis
	std::vector<float> out(static_cast<size_t>(ow) * oh * 4);
	std::vector<std::array<float, 4>> weights(static_cast<size_t>(n) * f);
	std::vector<std::array<int, 4>> taps(static_cast<size_t>(n) * f);
	for (int o = 0; o < n * f; ++o)
	{
		const float u = (o + 0.5f) / f - 0.5f;
		const int i = static_cast<int>(std::floor(u));
		for (int k = 0; k < 4; ++k)
		{
			weights[o][k] = cubic_weight(u - (i - 1 + k));
			taps[o][k] = ((i - 1 + k) % n + n) % n;
		}
	}
	for (int y = 0; y < oh; ++y)
		for (int x = 0; x < ow; ++x)
		{
			const int o = along_x ? x : y;
			float v[4] = {};
			for (int k = 0; k < 4; ++k)
			{
				const int sx = along_x ? taps[o][k] : x, sy = along_x ? y : taps[o][k];
				const float *p = &src[(static_cast<size_t>(sy) * w + sx) * 4];
				const float wt = weights[o][k];
				for (int c = 0; c < 4; ++c)
					v[c] += wt * p[c];
			}
			std::memcpy(&out[(static_cast<size_t>(y) * ow + x) * 4], v, sizeof(v));
		}
	return out;
}

using Texel = std::array<unsigned char, 4>;

bool same_colour(const Texel &a, const Texel &b)
{
	for (int c = 0; c < 4; ++c)
		if (std::abs(a[c] - b[c]) > SHAPE_SAME)
			return false;
	return true;
}

// Scale2x (EPX), wrapping, with "equal" meaning nearly the same colour.
std::vector<Texel> scale2x(const std::vector<Texel> &src, int w, int h)
{
	std::vector<Texel> out(static_cast<size_t>(w) * h * 4);
	const auto at = [&](int x, int y) -> const Texel & { return src[static_cast<size_t>((y + h) % h) * w + (x + w) % w]; };
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const Texel &p = at(x, y), &a = at(x, y - 1), &b = at(x + 1, y), &c = at(x - 1, y), &d = at(x, y + 1);
			const bool ca = same_colour(c, a), ab = same_colour(a, b), dc = same_colour(d, c), bd = same_colour(b, d);
			const bool cd = same_colour(c, d), ac = ca, ba = ab, db = bd;
			Texel *o = &out[(static_cast<size_t>(y) * 2) * (w * 2) + x * 2];
			o[0] = ca && !cd && !ab ? a : p;
			o[1] = ab && !ac && !bd ? b : p;
			o[w * 2] = dc && !db && !ca ? c : p;
			o[w * 2 + 1] = bd && !ba && !dc ? d : p;
		}
	return out;
}

// A sprite's outline blurred (its opacity, outside it transparent), sigma a
// fraction of its size, for feathering.
std::vector<float> blurred_outline(const unsigned char *pixels, int w, int h, float sigma_fraction)
{
	const size_t n = static_cast<size_t>(w) * h;
	const float sigma = std::max(sigma_fraction * std::min(w, h), 1.0f);
	const int R = static_cast<int>(std::ceil(2.5f * sigma));
	std::vector<float> k(2 * R + 1);
	float sum = 0;
	for (int i = -R; i <= R; ++i)
		sum += k[i + R] = std::exp(-0.5f * i * i / (sigma * sigma));
	for (auto &v : k)
		v /= sum;
	std::vector<float> across(n), out(n);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			float v = 0;
			for (int i = -R; i <= R; ++i)
				if (x + i >= 0 && x + i < w)
					v += k[i + R] * pixels[(static_cast<size_t>(y) * w + x + i) * 4 + 3] / 255.0f;
			across[static_cast<size_t>(y) * w + x] = v;
		}
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			float v = 0;
			for (int i = -R; i <= R; ++i)
				if (y + i >= 0 && y + i < h)
					v += k[i + R] * across[static_cast<size_t>(y + i) * w + x];
			out[static_cast<size_t>(y) * w + x] = v;
		}
	return out;
}

std::vector<unsigned char> upscale_rgba(const unsigned char *pixels, int w, int h, int f, bool *crisp_any, bool sprite = false, bool soft = false, bool glow = false, int feather = 0,
	bool keep_white = false, bool smooth = false)
{
	const size_t n = static_cast<size_t>(w) * h;
	// Feathering (sprites: 1, misty: 2): the outline blurred, from the
	// original opacity.
	if (feather == 1 && std::min(w, h) < FEATHER_LEAST)
		feather = 0;
	std::vector<float> outline;
	if (feather)
		outline = blurred_outline(pixels, w, h, feather == 2 ? MISTY_SIGMA : FEATHER_SIGMA);
	std::vector<float> img(n * 4);
	bool transparent = false;
	for (size_t i = 0; i < n * 4; ++i)
		img[i] = pixels[i] / 255.0f;
	for (size_t i = 0; i < n; ++i)
		transparent |= pixels[i * 4 + 3] < 255;
	if (transparent)
	{
		// Fill transparent texels' colour from opaque neighbours, outwards.
		std::vector<unsigned char> known(n);
		for (size_t i = 0; i < n; ++i)
			known[i] = pixels[i * 4 + 3] > 0;
		for (int pass = 0; pass < 16; ++pass)
		{
			std::vector<unsigned char> next = known;
			bool changed = false;
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
				{
					const size_t i = static_cast<size_t>(y) * w + x;
					if (known[i])
						continue;
					float sum[3] = {};
					int count = 0;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							const size_t j = static_cast<size_t>((y + dy + h) % h) * w + (x + dx + w) % w;
							if (!known[j])
								continue;
							for (int c = 0; c < 3; ++c)
								sum[c] += img[j * 4 + c];
							++count;
						}
					if (count)
					{
						for (int c = 0; c < 3; ++c)
							img[i * 4 + c] = sum[c] / count;
						next[i] = 1;
						changed = true;
					}
				}
			known.swap(next);
			if (!changed)
				break;
		}
	}
	if (soft)
	{
		// A soft sprite (an energy shot): hazy (its colour a little blurred),
		// its edge feathered (its opacity blurred), and translucent towards
		// its rim (by distance from the middle of its opaque part).
		float cx = 0, cy = 0, opaque = 0, radius = 0;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				if (img[(static_cast<size_t>(y) * w + x) * 4 + 3] > 0.5f)
				{
					cx += x + 0.5f;
					cy += y + 0.5f;
					++opaque;
				}
		if (opaque > 0)
		{
			cx /= opaque;
			cy /= opaque;
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
					if (img[(static_cast<size_t>(y) * w + x) * 4 + 3] > 0.5f)
						radius = std::max(radius, std::hypot(x + 0.5f - cx, y + 0.5f - cy));
			radius += 0.5f;
			constexpr int R = 2;
			float k[2 * R + 1], sum = 0;
			for (int i = -R; i <= R; ++i)
				sum += k[i + R] = std::exp(-0.5f * i * i / (SOFT_SIGMA * SOFT_SIGMA));
			for (auto &v : k)
				v /= sum;
			std::vector<float> across(n * 4), blurred(n * 4);
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
					for (int c = 0; c < 4; ++c)
					{
						float v = 0;
						for (int i = -R; i <= R; ++i)
							v += k[i + R] * img[(static_cast<size_t>(y) * w + std::clamp(x + i, 0, w - 1)) * 4 + c];
						across[(static_cast<size_t>(y) * w + x) * 4 + c] = v;
					}
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
					for (int c = 0; c < 4; ++c)
					{
						float v = 0;
						for (int i = -R; i <= R; ++i)
							v += k[i + R] * across[(static_cast<size_t>(std::clamp(y + i, 0, h - 1)) * w + x) * 4 + c];
						blurred[(static_cast<size_t>(y) * w + x) * 4 + c] = v;
					}
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
				{
					float *p = &img[(static_cast<size_t>(y) * w + x) * 4];
					const float *b = &blurred[(static_cast<size_t>(y) * w + x) * 4];
					for (int c = 0; c < 3; ++c)
						p[c] += (b[c] - p[c]) * SOFT_HAZE;
					const float r = std::hypot(x + 0.5f - cx, y + 0.5f - cy) / radius;
					p[3] = b[3] * (1 - SOFT_RIM * smooth01(0.45f, 1.0f, r));
				}
		}
	}
	if (glow)
	{
		// A glow sprite: its colour half blurred, its opacity blurred (the
		// outline it gives, below, is the pixels' outline smoothed). Wrapping:
		// it may be a wall texture.
		constexpr int R = 2;
		float k[2 * R + 1], sum = 0;
		for (int i = -R; i <= R; ++i)
			sum += k[i + R] = std::exp(-0.5f * i * i / (GLOW_SIGMA * GLOW_SIGMA));
		for (auto &v : k)
			v /= sum;
		std::vector<float> across(n * 4), blurred(n * 4);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				for (int c = 0; c < 4; ++c)
				{
					float v = 0;
					for (int i = -R; i <= R; ++i)
						v += k[i + R] * img[(static_cast<size_t>(y) * w + (x + i + w) % w) * 4 + c];
					across[(static_cast<size_t>(y) * w + x) * 4 + c] = v;
				}
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				for (int c = 0; c < 4; ++c)
				{
					float v = 0;
					for (int i = -R; i <= R; ++i)
						v += k[i + R] * across[(static_cast<size_t>((y + i + h) % h) * w + x) * 4 + c];
					blurred[(static_cast<size_t>(y) * w + x) * 4 + c] = v;
				}
		for (size_t i = 0; i < n; ++i)
		{
			// A ring's brightest texels (its white lightning) are kept as they
			// are: not hazed, opaque.
			const float bright = keep_white && pixels[i * 4 + 3] > 0
				? smooth01(RING_WHITE_FROM, RING_WHITE_FULL, 0.299f * img[i * 4] + 0.587f * img[i * 4 + 1] + 0.114f * img[i * 4 + 2]) : 0.0f;
			for (int c = 0; c < 3; ++c)
				img[i * 4 + c] += (blurred[i * 4 + c] - img[i * 4 + c]) * GLOW_HAZE * (1 - bright);
			img[i * 4 + 3] = std::max(blurred[i * 4 + 3], bright);
		}
	}
	// Where the texture has defined shapes (see above), per source texel.
	std::vector<Texel> texels(n);
	for (size_t i = 0; i < n; ++i)
		for (int c = 0; c < 4; ++c)
			texels[i][c] = static_cast<unsigned char>(std::clamp(img[i * 4 + c], 0.0f, 1.0f) * 255 + 0.5f);
	std::vector<float> shape(n);
	bool any_shape = false;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const Texel &p = texels[static_cast<size_t>(y) * w + x];
			const float lum = 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
			float contrast = 0;
			int similar = 0;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					if (!dx && !dy)
						continue;
					const Texel &q = texels[static_cast<size_t>((y + dy + h) % h) * w + (x + dx + w) % w];
					const float diff = std::max(std::fabs(lum - (0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2])),
						static_cast<float>(std::abs(p[3] - q[3])));
					contrast = std::max(contrast, diff);
					similar += same_colour(p, q);
				}
			const float s = keep_white ? smooth01(RING_WHITE_FROM, RING_WHITE_FULL, lum / 255.0f) * (p[3] > 0 ? 1.0f : 0.0f)
				: sprite || smooth ? 0.0f
				: smooth01(SHAPE_CONTRAST_FROM, SHAPE_CONTRAST_FULL, contrast) * smooth01(SHAPE_SIMILAR_FROM, SHAPE_SIMILAR_FULL, static_cast<float>(similar));
			shape[static_cast<size_t>(y) * w + x] = s;
			any_shape |= s > 0;
		}
	// The smooth enlargement: unsharp mask at the texture's own size (not for
	// soft, glow and misty sprites, which are to be soft), then bicubic.
	if (!soft && !glow && feather != 2)
	{
		constexpr int R = 2;
		float k[2 * R + 1], sum = 0;
		for (int i = -R; i <= R; ++i)
			sum += k[i + R] = std::exp(-0.5f * i * i / (UPSCALE_SHARPEN_SIGMA * UPSCALE_SHARPEN_SIGMA));
		for (auto &v : k)
			v /= sum;
		std::vector<float> across(n * 3), blur(n * 3);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				for (int c = 0; c < 3; ++c)
				{
					float v = 0;
					for (int i = -R; i <= R; ++i)
						v += k[i + R] * img[(static_cast<size_t>(y) * w + (x + i + w) % w) * 4 + c];
					across[(static_cast<size_t>(y) * w + x) * 3 + c] = v;
				}
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				for (int c = 0; c < 3; ++c)
				{
					float v = 0;
					for (int i = -R; i <= R; ++i)
						v += k[i + R] * across[(static_cast<size_t>((y + i + h) % h) * w + x) * 3 + c];
					blur[(static_cast<size_t>(y) * w + x) * 3 + c] = v;
				}
		for (size_t i = 0; i < n; ++i)
			for (int c = 0; c < 3; ++c)
				img[i * 4 + c] += UPSCALE_SHARPEN * (img[i * 4 + c] - blur[i * 3 + c]);
	}
	const int ow = w * f, oh = h * f;
	const std::vector<float> big = enlarge(enlarge(img, w, h, f, true), ow, h, f, false);
	// The crisp enlargement, and how much of it to use per output texel (the
	// source texel's weight, softened over one source texel).
	std::vector<Texel> crisp;
	std::vector<float> weight;
	if (any_shape)
	{
		crisp = texels;
		for (int s2 = 1, cw = w, ch = h; s2 < f; s2 *= 2, cw *= 2, ch *= 2)
			crisp = scale2x(crisp, cw, ch);
		std::vector<float> spread(static_cast<size_t>(ow) * oh);
		for (int y = 0; y < oh; ++y)
			for (int x = 0; x < ow; ++x)
				spread[static_cast<size_t>(y) * ow + x] = shape[static_cast<size_t>(y / f) * w + x / f];
		weight.assign(spread.size(), 0);
		std::vector<float> across(spread.size());
		for (int y = 0; y < oh; ++y)
			for (int x = 0; x < ow; ++x)
			{
				float v = 0;
				for (int i = 0; i < f; ++i)
					v += spread[static_cast<size_t>(y) * ow + (x + i - f / 2 + ow) % ow];
				across[static_cast<size_t>(y) * ow + x] = v / f;
			}
		for (int y = 0; y < oh; ++y)
			for (int x = 0; x < ow; ++x)
			{
				float v = 0;
				for (int i = 0; i < f; ++i)
					v += across[static_cast<size_t>((y + i - f / 2 + oh) % oh) * ow + x];
				weight[static_cast<size_t>(y) * ow + x] = v / f;
			}
	}
	if (crisp_any)
		*crisp_any = any_shape;
	std::vector<unsigned char> out(static_cast<size_t>(ow) * oh * 4);
	for (size_t i = 0; i < static_cast<size_t>(ow) * oh; ++i)
	{
		float a = big[i * 4 + 3];
		if (glow)
			a = smooth01(GLOW_EDGE_FROM, GLOW_EDGE_FULL, a) * GLOW_OPACITY;
		else if (soft)
			a = std::clamp(a, 0.0f, 1.0f) * SOFT_OPACITY;
		else if (transparent)
			a = sprite ? smooth01(0.1f, 0.9f, a) : smooth01(0.25f, 0.75f, a);
		if (feather)
		{
			// The blurred outline at this output texel (bilinear; outside, 0).
			const float sx = (static_cast<float>(i % ow) + 0.5f) / f - 0.5f, sy = (static_cast<float>(i / ow) + 0.5f) / f - 0.5f;
			const int x0 = static_cast<int>(std::floor(sx)), y0 = static_cast<int>(std::floor(sy));
			const float fx = sx - x0, fy = sy - y0;
			const auto at = [&](int x, int y) {
				return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : outline[static_cast<size_t>(y) * w + x];
			};
			const float m = (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
			a *= feather == 2 ? smooth01(MISTY_FROM, MISTY_FULL, m) * MISTY_OPACITY : smooth01(FEATHER_FROM, FEATHER_FULL, m);
		}
		float v[4] = {big[i * 4], big[i * 4 + 1], big[i * 4 + 2], a};
		if (any_shape)
		{
			const float wt = weight[i];
			for (int c = 0; c < 4; ++c)
				v[c] += (crisp[i][c] / 255.0f - v[c]) * wt;
		}
		for (int c = 0; c < 4; ++c)
			out[i * 4 + c] = static_cast<unsigned char>(std::clamp(v[c], 0.0f, 1.0f) * 255 + 0.5f);
	}
	return out;
}

// A texture's pixels as RGBA (Rebirth uploads opaque textures, most walls, as
// RGB; ones with transparency as RGBA).
// Seams where a texture meets itself (rock: Descent's textures weren't made
// to repeat, and where one ends and begins again its shapes break off in a
// straight line). For each direction, how badly its two edges differ: the
// average step across the seam against the average step between neighbours
// inside (1: no worse than anywhere else). From SEAM_FROM, eased in to full
// at SEAM_FULL; above SEAM_DESIGNED the edges were drawn to differ (a border
// along one side) and are left alone. So are textures in bands along the
// seam (grimy metal with a panel across its middle, rock turning to lava at
// one side): moved, a band would land at the seam; told by how much lines
// along the seam differ in brightness, against the whole texture's spread
// (Descent 1's rock: 0.22 at most; banded: 0.29 to 0.64), from
// SEAM_BANDS_FROM to none at SEAM_BANDS_NONE. Over SEAM_BAND texels (of 64) either
// side of the seam, the texture is blended towards itself moved by half its
// size, which there is unbroken across the seam (the two sides come from
// next to each other in its middle): all of it at the seam, none at the
// band's end, eased between. The blend keeps the texture's contrast (two
// unrelated textures averaged are flatter: the difference from the average
// colour is divided by the blend's spread), so the band doesn't show as a
// soft stripe. Rock's shapes are irregular, so the moved texture fits in
// unseen; lava's large blobs ghosted, and it repeats cleanly anyway, so it
// isn't asked for (render.cpp). Measured on Descent 1's textures asked for
// (rock and what looks like it: 187): 106 changed; their seams of 1.6 to 3.4
// times the inside's step to 0.6 to 1.6; contrast within 5%.
constexpr float SEAM_FROM = 1.2f, SEAM_FULL = 1.6f, SEAM_DESIGNED = 4.0f;
constexpr float SEAM_BANDS_FROM = 0.22f, SEAM_BANDS_NONE = 0.28f;
constexpr float SEAM_BAND = 5.0f;
// Seams blended across walls (dqgl_set_seams), keeping the texture's contrast
// and relief (not lava): over this share of the reach asked for (build 69:
// the relief's blend costs, and with the contrast kept a shorter blend
// doesn't show).
constexpr float SEAM_KEPT_REACH = 0.5f;

// How much lines along the seam (columns across, rows down) differ in
// brightness, against the whole texture's spread (0: not at all).
float seam_banding(const std::vector<float> &img, int w, int h, bool across)
{
	const int lines = across ? w : h, along = across ? h : w;
	std::vector<double> mean(lines, 0.0);
	double sum = 0, sq = 0;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const size_t i = (static_cast<size_t>(y) * w + x) * 3;
			const double lum = (img[i] + img[i + 1] + img[i + 2]) / 3;
			mean[across ? x : y] += lum / along;
			sum += lum;
			sq += lum * lum;
		}
	const double n = static_cast<double>(w) * h, m = sum / n, all = sq / n - m * m;
	if (all <= 0)
		return 0;
	double between = 0;
	for (const double v : mean)
		between += (v - m) * (v - m) / lines;
	return static_cast<float>(between / all);
}

float seam_step(const std::vector<float> &img, int w, int h, bool across)
{
	double seam = 0, inside = 0;
	long seams = 0, insides = 0;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const int nx = across ? (x + 1) % w : x, ny = across ? y : (y + 1) % h;
			double step = 0;
			for (int c = 0; c < 3; ++c)
				step += std::fabs(img[(static_cast<size_t>(y) * w + x) * 3 + c] - img[(static_cast<size_t>(ny) * w + nx) * 3 + c]);
			if (across ? nx == 0 : ny == 0)
			{
				seam += step;
				++seams;
			}
			else
			{
				inside += step;
				++insides;
			}
		}
	if (!seams || !insides || inside <= 0)
		return 0;
	return static_cast<float>((seam / seams) / (inside / insides));
}

void make_seamless(std::vector<unsigned char> &rgba, int w, int h)
{
	const size_t n = static_cast<size_t>(w) * h;
	if (rgba.size() < n * 4 || w < 8 || h < 8)
		return;
	for (size_t i = 0; i < n; ++i)
		if (rgba[i * 4 + 3] < 255)
			return;	// see-through (webbing, grates): not rock
	std::vector<float> img(n * 3);
	for (size_t i = 0; i < n; ++i)
		for (int c = 0; c < 3; ++c)
			img[i * 3 + c] = rgba[i * 4 + c];
	float mean[3] = {0, 0, 0};
	for (size_t i = 0; i < n; ++i)
		for (int c = 0; c < 3; ++c)
			mean[c] += img[i * 3 + c] / n;
	for (const bool across : {true, false})
	{
		const float step = seam_step(img, w, h, across);
		if (step > SEAM_DESIGNED)
			continue;
		const float strength = smooth01(SEAM_FROM, SEAM_FULL, step) *
			(1 - smooth01(SEAM_BANDS_FROM, SEAM_BANDS_NONE, seam_banding(img, w, h, across)));
		if (strength <= 0)
			continue;
		const int size = across ? w : h;
		const float band = std::max(2.0f, SEAM_BAND * size / 64.0f);
		std::vector<float> weight(size);
		for (int i = 0; i < size; ++i)
		{
			const float d = std::min(i + 0.5f, size - 0.5f - i);	// from the seam
			weight[i] = strength * (1 - smooth01(0, band, d));
		}
		const std::vector<float> was = img;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const float k = weight[across ? x : y];
				if (k <= 0)
					continue;
				const int mx = across ? (x + w / 2) % w : x, my = across ? y : (y + h / 2) % h;
				const float spread = std::sqrt((1 - k) * (1 - k) + k * k);
				for (int c = 0; c < 3; ++c)
				{
					const float a = was[(static_cast<size_t>(y) * w + x) * 3 + c] - mean[c];
					const float b = was[(static_cast<size_t>(my) * w + mx) * 3 + c] - mean[c];
					img[(static_cast<size_t>(y) * w + x) * 3 + c] = mean[c] + ((1 - k) * a + k * b) / spread;
				}
			}
	}
	for (size_t i = 0; i < n; ++i)
		for (int c = 0; c < 3; ++c)
			rgba[i * 4 + c] = static_cast<unsigned char>(std::clamp(img[i * 3 + c] + 0.5f, 0.0f, 255.0f));
}

// A picture seen large (the planet outside the mine: 64 texels across
// half the sky): enlarged PICTURE_SCALE times, its shapes rebuilt rather
// than its pixels magnified. Enlarged smoothly (Catmull-Rom), a 64-texel
// picture is soft blocks; this keeps its shapes but gives them clean,
// natural outlines. For each texel, the darkest and the brightest colour
// round it (3x3); both enlarged smoothly with the picture; each pixel is
// placed between them (how far along from darkest to brightest), and that
// is sharpened round the middle (PICTURE_SHARP either side), so the soft
// blend between two colours becomes a smooth, defined edge along the
// interpolation's halfway line: no steps, no blur. The halfway line is
// nudged by a little value noise (PICTURE_WARP, over a few texels), so the
// edges wander as clouds and coasts do rather than following the
// interpolation's rounded blobs; where the colours round a texel hardly
// differ (an ocean, the sun's soft rings: under PICTURE_EDGE_FROM, fully
// from PICTURE_EDGE_FULL), the smooth reading is kept. Last, a faint grain
// (PICTURE_GRAIN) so that large areas aren't flat. Opacity is enlarged
// smoothly (the planet's outline is drawn as its ellipse anyway). Chosen
// from renderings of Descent 1's earth at 8x against plain smooth
// enlargement (the developer's machine; the game's files stay there).
constexpr int PICTURE_SCALE = 8;
constexpr float PICTURE_SHARP = 0.55f, PICTURE_WARP = 0.1f, PICTURE_GRAIN = 0.06f;
constexpr float PICTURE_EDGE_FROM = 0.12f, PICTURE_EDGE_FULL = 0.35f;	// colour difference (RGB, 0..1) for a defined edge

float hash_noise(int x, int y)	// 0..1, fixed per lattice point
{
	uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return static_cast<float>((h ^ (h >> 16)) & 0xffffff) / 16777215.0f;
}

float value_noise(float x, float y)
{
	const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
	float fx = x - xi, fy = y - yi;
	fx = fx * fx * (3 - 2 * fx);
	fy = fy * fy * (3 - 2 * fy);
	const float a = hash_noise(xi, yi), b = hash_noise(xi + 1, yi), c = hash_noise(xi, yi + 1), d = hash_noise(xi + 1, yi + 1);
	return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

float fractal_noise(float x, float y, int octaves)	// 0..1
{
	float sum = 0, amp = 0.5f, total = 0;
	for (int i = 0; i < octaves; ++i)
	{
		sum += amp * value_noise(x, y);
		total += amp;
		x = x * 2.1f + 5.3f;
		y = y * 2.1f + 1.7f;
		amp *= 0.5f;
	}
	return sum / total;
}

// Enlarge a picture (n floats a texel) f times, Catmull-Rom, its edges
// carried on (a picture doesn't repeat).
std::vector<float> enlarge_clamped(const std::vector<float> &src, int w, int h, int n, int f)
{
	const int bw = w * f, bh = h * f;
	std::vector<float> across(static_cast<size_t>(bw) * h * n), out(static_cast<size_t>(bw) * bh * n);
	for (int pass = 0; pass < 2; ++pass)
	{
		const int len = pass == 0 ? w : h, lines = pass == 0 ? h : bw, big = len * f;
		const std::vector<float> &from = pass == 0 ? src : across;
		std::vector<float> &to = pass == 0 ? across : out;
		const int from_stride = pass == 0 ? w : bw;
		const int to_stride = pass == 0 ? bw : bw;
		for (int line = 0; line < lines; ++line)
			for (int i = 0; i < big; ++i)
			{
				const float at = (i + 0.5f) / f - 0.5f;
				const int i0 = static_cast<int>(std::floor(at));
				const float fr = at - i0;
				for (int c = 0; c < n; ++c)
				{
					float v = 0;
					for (int k = -1; k <= 2; ++k)
					{
						const int j = std::clamp(i0 + k, 0, len - 1);
						const size_t idx = pass == 0 ? (static_cast<size_t>(line) * from_stride + j) : (static_cast<size_t>(j) * from_stride + line);
						v += from[idx * n + c] * cubic_weight(fr - k);
					}
					const size_t o = pass == 0 ? (static_cast<size_t>(line) * to_stride + i) : (static_cast<size_t>(i) * to_stride + line);
					to[o * n + c] = v;
				}
			}
	}
	return out;
}

std::vector<unsigned char> remaster_picture(const unsigned char *pixels, int w, int h, int f)
{
	const size_t n = static_cast<size_t>(w) * h;
	std::vector<float> rgb(n * 3), alpha(n);
	std::vector<unsigned char> known(n);
	for (size_t i = 0; i < n; ++i)
	{
		for (int c = 0; c < 3; ++c)
			rgb[i * 3 + c] = pixels[i * 4 + c] / 255.0f;
		alpha[i] = pixels[i * 4 + 3] / 255.0f;
		known[i] = pixels[i * 4 + 3] > 0;
	}
	// Clear texels take their opaque neighbours' colour, outwards.
	for (int pass = 0; pass < 16; ++pass)
	{
		std::vector<unsigned char> next = known;
		bool changed = false;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const size_t i = static_cast<size_t>(y) * w + x;
				if (known[i])
					continue;
				float sum[3] = {0, 0, 0};
				int count = 0;
				for (int dy = -1; dy <= 1; ++dy)
					for (int dx = -1; dx <= 1; ++dx)
					{
						const int xx = x + dx, yy = y + dy;
						if (xx < 0 || yy < 0 || xx >= w || yy >= h || !known[static_cast<size_t>(yy) * w + xx])
							continue;
						for (int c = 0; c < 3; ++c)
							sum[c] += rgb[(static_cast<size_t>(yy) * w + xx) * 3 + c];
						++count;
					}
				if (count)
				{
					for (int c = 0; c < 3; ++c)
						rgb[i * 3 + c] = sum[c] / count;
					next[i] = 1;
					changed = true;
				}
			}
		known.swap(next);
		if (!changed)
			break;
	}
	// The darkest and brightest colour round each texel.
	std::vector<float> lo(n * 3), hi(n * 3);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			float least = 1e9f, most = -1e9f;
			size_t at_lo = 0, at_hi = 0;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int xx = std::clamp(x + dx, 0, w - 1), yy = std::clamp(y + dy, 0, h - 1);
					const size_t j = static_cast<size_t>(yy) * w + xx;
					const float l = 0.3f * rgb[j * 3] + 0.59f * rgb[j * 3 + 1] + 0.11f * rgb[j * 3 + 2];
					if (l < least)
					{
						least = l;
						at_lo = j;
					}
					if (l > most)
					{
						most = l;
						at_hi = j;
					}
				}
			const size_t i = static_cast<size_t>(y) * w + x;
			for (int c = 0; c < 3; ++c)
			{
				lo[i * 3 + c] = rgb[at_lo * 3 + c];
				hi[i * 3 + c] = rgb[at_hi * 3 + c];
			}
		}
	const auto big = enlarge_clamped(rgb, w, h, 3, f), big_lo = enlarge_clamped(lo, w, h, 3, f), big_hi = enlarge_clamped(hi, w, h, 3, f);
	const auto big_alpha = enlarge_clamped(alpha, w, h, 1, f);
	const int bw = w * f, bh = h * f;
	std::vector<unsigned char> out(static_cast<size_t>(bw) * bh * 4);
	for (int y = 0; y < bh; ++y)
		for (int x = 0; x < bw; ++x)
		{
			const size_t i = static_cast<size_t>(y) * bw + x;
			const float tx = (x + 0.5f) / f, ty = (y + 0.5f) / f;	// in source texels
			float d[3], dd = 1e-4f, t = 0;
			for (int c = 0; c < 3; ++c)
			{
				d[c] = big_hi[i * 3 + c] - big_lo[i * 3 + c];
				dd += d[c] * d[c];
				t += (std::clamp(big[i * 3 + c], 0.0f, 1.0f) - big_lo[i * 3 + c]) * d[c];
			}
			t /= dd;
			t = std::clamp(t + PICTURE_WARP * (fractal_noise(tx * 0.9f, ty * 0.9f, 4) - 0.5f), 0.0f, 1.0f);
			const float sharp = smooth01(0, 1, std::clamp((t - 0.5f) / (2 * PICTURE_SHARP) + 0.5f, 0.0f, 1.0f));
			// Only where the colours round it differ markedly (cloud against
			// ocean); a gentle gradient's steps (the sun's rings) stay smooth.
			const float contrast = smooth01(PICTURE_EDGE_FROM, PICTURE_EDGE_FULL, std::sqrt(dd));
			const float grain = 1 + PICTURE_GRAIN * (fractal_noise(tx * 6, ty * 6, 3) - 0.5f) * 2;
			for (int c = 0; c < 3; ++c)
			{
				const float smooth = std::clamp(big[i * 3 + c], 0.0f, 1.0f);
				const float edge = big_lo[i * 3 + c] + d[c] * sharp;
				const float v = ((1 - contrast) * smooth + contrast * edge) * grain;
				out[i * 4 + c] = static_cast<unsigned char>(std::clamp(v * 255 + 0.5f, 0.0f, 255.0f));
			}
			out[i * 4 + 3] = static_cast<unsigned char>(std::clamp(big_alpha[i] * 255 + 0.5f, 0.0f, 255.0f));
		}
	return out;
}

std::vector<unsigned char> to_rgba(const void *pixels, int w, int h, GLenum format)
{
	const size_t n = static_cast<size_t>(w) * h;
	std::vector<unsigned char> rgba(n * 4);
	const auto *src = static_cast<const unsigned char *>(pixels);
	if (format == GL_RGBA)
		std::memcpy(rgba.data(), src, n * 4);
	else
		for (size_t i = 0; i < n; ++i)
		{
			std::memcpy(&rgba[i * 4], &src[i * 3], 3);
			rgba[i * 4 + 3] = 255;
		}
	return rgba;
}

// Relief map for bump mapping, from an enlarged texture's brightness: dark is
// deep, bright is raised. Made at half the enlarged size (the relief is
// smoothed anyway), wrapping round, as RGBA:
//   r, g: the slope across and down, per pixel of the 4x enlarged texture,
//         times RELIEF_SLOPE_SCALE, around 128;
//   b:    paint (saturated colour: stripes, signs, blood), where metal stays
//         flat and dull;
//   a:    the height itself, around 128, for shading crevices.
// Only relief counts: the large-scale shading painted into a texture (a
// brighter middle, a darker edge) is taken out first, and small speckle is
// smoothed away, so that the shading doesn't crawl as lights move.
constexpr float RELIEF_SLOPE_SCALE = 8, RELIEF_HEIGHT_SCALE = 2;
constexpr float RELIEF_BROAD_SIGMA = 6;	// source texels: shading broader than this isn't relief
constexpr float RELIEF_SMOOTH_SIGMA = 1;	// relief-map pixels (half a source texel)

void blur_wrapped(std::vector<float> &v, int w, int h, float sigma)
{
	const int r = std::max(1, static_cast<int>(std::ceil(sigma * 3)));
	std::vector<float> k(2 * r + 1);
	float sum = 0;
	for (int i = -r; i <= r; ++i)
		sum += k[i + r] = std::exp(-0.5f * i * i / (sigma * sigma));
	for (auto &x : k)
		x /= sum;
	std::vector<float> t(v.size());
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			float a = 0;
			for (int i = -r; i <= r; ++i)
				a += k[i + r] * v[y * w + ((x + i) % w + w) % w];
			t[y * w + x] = a;
		}
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			float a = 0;
			for (int i = -r; i <= r; ++i)
				a += k[i + r] * t[((y + i) % h + h) % h * w + x];
			v[y * w + x] = a;
		}
}

std::vector<unsigned char> make_relief(const unsigned char *big, int bw, int bh, int f, int *rw_out, int *rh_out)
{
	// Half the enlarged size (at least the original's).
	const int d = bw >= 2 * (bw / f) ? 2 : 1;
	const int rw = bw / d, rh = bh / d;
	const size_t n = static_cast<size_t>(rw) * rh;
	std::vector<float> lum(n), paint(n);
	for (int y = 0; y < rh; ++y)
		for (int x = 0; x < rw; ++x)
		{
			float c[3] = {0, 0, 0};
			for (int j = 0; j < d; ++j)
				for (int i = 0; i < d; ++i)
				{
					const unsigned char *p = &big[((y * d + j) * bw + x * d + i) * 4];
					for (int k = 0; k < 3; ++k)
						c[k] += p[k] / 255.0f;
				}
			for (auto &k : c)
				k /= d * d;
			lum[y * rw + x] = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
			const float mx = std::max({c[0], c[1], c[2]}), mn = std::min({c[0], c[1], c[2]});
			const float sat = (mx - mn) / std::max(mx, 1e-3f);
			paint[y * rw + x] = mx > 0.15f ? std::clamp((sat - 0.25f) / 0.2f, 0.0f, 1.0f) : 0;
		}
	// Broad shading, worked out at the original's size, then taken out.
	const int sw = bw / f, sh = bh / f, sd = rw / sw;
	std::vector<float> broad(static_cast<size_t>(sw) * sh, 0);
	for (int y = 0; y < rh; ++y)
		for (int x = 0; x < rw; ++x)
			broad[(y / sd) * sw + x / sd] += lum[y * rw + x] / (sd * sd);
	blur_wrapped(broad, sw, sh, RELIEF_BROAD_SIGMA);
	std::vector<float> height(n);
	for (int y = 0; y < rh; ++y)
		for (int x = 0; x < rw; ++x)
		{
			// Bilinear, between the centres of the original's texels.
			const float fx = (x + 0.5f) / sd - 0.5f, fy = (y + 0.5f) / sd - 0.5f;
			const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
			const float tx = fx - x0, ty = fy - y0;
			const auto at = [&](int xx, int yy) { return broad[((yy % sh + sh) % sh) * sw + (xx % sw + sw) % sw]; };
			const float b = (at(x0, y0) * (1 - tx) + at(x0 + 1, y0) * tx) * (1 - ty) + (at(x0, y0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
			height[y * rw + x] = lum[y * rw + x] - b;
		}
	blur_wrapped(height, rw, rh, RELIEF_SMOOTH_SIGMA);
	// Paint: spread a little, so that the black between yellow stripes counts too.
	{
		std::vector<float> spread(n);
		for (int y = 0; y < rh; ++y)
			for (int x = 0; x < rw; ++x)
			{
				float m = 0;
				for (int j = -2; j <= 2; ++j)
					for (int i = -2; i <= 2; ++i)
						m = std::max(m, paint[((y + j + rh) % rh) * rw + (x + i + rw) % rw]);
				spread[y * rw + x] = m;
			}
		blur_wrapped(spread, rw, rh, 1.5f);
		paint.swap(spread);
	}
	std::vector<unsigned char> out(n * 4);
	const float per_big_pixel = 1.0f / (2 * d) * (f / 4.0f);	// central difference, per pixel of a 4x enlargement
	const auto byte = [](float v) { return static_cast<unsigned char>(std::clamp(v * 127 + 128, 0.0f, 255.0f)); };
	for (int y = 0; y < rh; ++y)
		for (int x = 0; x < rw; ++x)
		{
			const auto hh = [&](int xx, int yy) { return height[((yy + rh) % rh) * rw + (xx + rw) % rw]; };
			const float gx = (hh(x + 1, y) - hh(x - 1, y)) * per_big_pixel;
			const float gy = (hh(x, y + 1) - hh(x, y - 1)) * per_big_pixel;
			unsigned char *o = &out[(static_cast<size_t>(y) * rw + x) * 4];
			o[0] = byte(gx * RELIEF_SLOPE_SCALE);
			o[1] = byte(gy * RELIEF_SLOPE_SCALE);
			o[2] = static_cast<unsigned char>(std::clamp(paint[y * rw + x] * 1.3f, 0.0f, 1.0f) * 255 + 0.5f);
			o[3] = byte(height[y * rw + x] * RELIEF_HEIGHT_SCALE);
		}
	*rw_out = rw;
	*rh_out = rh;
	return out;
}

// Puts an enlarged texture in place: into the texture bound to GL_TEXTURE_2D,
// filtered smoothly with mipmaps.
// A texture about to be enlarged: its original, kept for Descent's own look.
// The texture stays bound.
void keep_original(State &s, GLint internalformat, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *pixels)
{
	GLuint &copy = s.original[s.bound_texture];
	if (!copy)
		glGenTextures(1, &copy);
	glBindTexture(GL_TEXTURE_2D, copy);
	glTexImage2D(GL_TEXTURE_2D, 0, internalformat, w, h, 0, format, type, pixels);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glBindTexture(GL_TEXTURE_2D, s.bound_texture);
}

void forget_original(State &s, GLuint texture)
{
	if (const auto it = s.original.find(texture); it != s.original.end())
	{
		glDeleteTextures(1, &it->second);
		s.original.erase(it);
	}
}

// Whether every texel of RGBA bytes is opaque.
bool all_opaque(const unsigned char *rgba, long texels)
{
	for (long i = 0; i < texels; ++i)
		if (rgba[i * 4 + 3] != 255)
			return false;
	return true;
}

void upload_enlarged(State &s, GLuint texture, int w, int h, int f, const std::vector<unsigned char> &big, bool crisp, bool background)
{
	// Enlarged, it must still have no see-through texel to count as opaque.
	if (s.opaque.count(texture) && !all_opaque(big.data(), static_cast<long>(big.size() / 4)))
		s.opaque.erase(texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w * f, h * f, 0, GL_RGBA, GL_UNSIGNED_BYTE, big.data());
	glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	s.smooth_meanwhile.erase(texture);
	s.upscaled.insert(texture);
	++s.upscaled_count;
	s.upscaled_crisp += crisp;
	s.upscaled_background += background;
	if (s.upscaled_count == 1 || s.upscaled_count % 100 == 0 || (background && s.upscaled_background % 25 == 1))
		LOGI("dqgl: %d textures enlarged %dx so far, %d of them with crisp shapes, %d in the background",
			s.upscaled_count, f, s.upscaled_crisp, s.upscaled_background);
}

// Sprite volume: a sprite's heights, from its opacity as it loads, at most
// 64 texels across: red, a dome over its outline (each texel's distance to the
// nearest clear one, or the edge, rounded as a sphere's section: an
// explosion becomes a soft lump); green, a sphere in the middle of the box
// round what it shows, as tall as the box's shorter side (an orb; the rings
// round the invulnerability orb, outside it, stay flat). Their radii, in
// texture coordinates across. Blue, for feathering: its opacity blurred
// (FEATHER_BLUR texels), whose levels follow its outline smoothly (the dome's
// distances step with the texels, and a feather along them showed the steps:
// build 57). Tested on Mesa, a 43-texel disc seen at 8 pixels a texel: its
// outline's wobble from degree to degree, 206 pixels a turn unfeathered and
// about 300 feathered along the dome, is 97 feathered along this; a wider
// blur is smoother still, but shortens thin points (a star's spikes) more.
constexpr float FEATHER_BLUR = 0.85f;
// Feathering starts this far inside the outline (texels).
constexpr float FEATHER_FROM_EDGE = 0.0f;
struct HeightMap
{
	int w = 0, h = 0;
	std::vector<unsigned char> rgb;
	float dome_radius = 0, sphere_radius = 0;
	float texel = 0;	// one of the texture's texels, across
	float cell = 0;	// one of the heights' texels, across
};

HeightMap make_heights(const unsigned char *rgba, int w, int h)
{
	HeightMap m;
	const int step = std::max(1, (std::max(w, h) + 63) / 64);
	m.w = (w + step - 1) / step;
	m.h = (h + step - 1) / step;
	const size_t n = static_cast<size_t>(m.w) * m.h;
	std::vector<char> solid(n);
	std::vector<float> opacity(n);
	int x_lo = m.w, x_hi = -1, y_lo = m.h, y_hi = -1;
	for (int y = 0; y < m.h; ++y)
		for (int x = 0; x < m.w; ++x)
		{
			int sum = 0, count = 0;
			for (int j = y * step; j < std::min(h, (y + 1) * step); ++j)
				for (int i = x * step; i < std::min(w, (x + 1) * step); ++i, ++count)
					sum += rgba[(static_cast<size_t>(j) * w + i) * 4 + 3];
			const bool in = count && sum > count * 127;
			solid[static_cast<size_t>(y) * m.w + x] = in;
			opacity[static_cast<size_t>(y) * m.w + x] = count ? sum / (255.0f * count) : 0.0f;
			if (in)
			{
				x_lo = std::min(x_lo, x);
				x_hi = std::max(x_hi, x);
				y_lo = std::min(y_lo, y);
				y_hi = std::max(y_hi, y);
			}
		}
	m.rgb.assign(n * 3, 0);
	if (x_hi < 0)
		return m;
	// The opacity blurred (beyond the edges: clear).
	{
		const int R = static_cast<int>(std::ceil(3 * FEATHER_BLUR));
		std::vector<float> k(2 * R + 1);
		float sum = 0;
		for (int i = -R; i <= R; ++i)
			sum += k[i + R] = std::exp(-0.5f * i * i / (FEATHER_BLUR * FEATHER_BLUR));
		for (auto &v : k)
			v /= sum;
		std::vector<float> across(n);
		for (int y = 0; y < m.h; ++y)
			for (int x = 0; x < m.w; ++x)
			{
				float v = 0;
				for (int i = -R; i <= R; ++i)
					if (x + i >= 0 && x + i < m.w)
						v += k[i + R] * opacity[static_cast<size_t>(y) * m.w + x + i];
				across[static_cast<size_t>(y) * m.w + x] = v;
			}
		for (int y = 0; y < m.h; ++y)
			for (int x = 0; x < m.w; ++x)
			{
				float v = 0;
				for (int i = -R; i <= R; ++i)
					if (y + i >= 0 && y + i < m.h)
						v += k[i + R] * across[static_cast<size_t>(y + i) * m.w + x];
				m.rgb[(static_cast<size_t>(y) * m.w + x) * 3 + 2] = static_cast<unsigned char>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255));
			}
	}
	// Distance to the nearest clear texel (beyond the edge: clear), in two
	// chamfer passes.
	constexpr float FAR = 1e9f, DIAGONAL = 1.4142136f;
	std::vector<float> d(n);
	for (size_t i = 0; i < n; ++i)
		d[i] = solid[i] ? FAR : 0;
	const auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= m.w || y >= m.h ? 0.0f : d[static_cast<size_t>(y) * m.w + x]; };
	for (int y = 0; y < m.h; ++y)
		for (int x = 0; x < m.w; ++x)
		{
			float &v = d[static_cast<size_t>(y) * m.w + x];
			v = std::min({v, at(x - 1, y) + 1, at(x, y - 1) + 1, at(x - 1, y - 1) + DIAGONAL, at(x + 1, y - 1) + DIAGONAL});
		}
	for (int y = m.h - 1; y >= 0; --y)
		for (int x = m.w - 1; x >= 0; --x)
		{
			float &v = d[static_cast<size_t>(y) * m.w + x];
			v = std::min({v, at(x + 1, y) + 1, at(x, y + 1) + 1, at(x + 1, y + 1) + DIAGONAL, at(x - 1, y + 1) + DIAGONAL});
		}
	const float most = *std::max_element(d.begin(), d.end());
	const float cx = (x_lo + x_hi + 1) / 2.0f, cy = (y_lo + y_hi + 1) / 2.0f;
	const float radius = std::min(x_hi - x_lo + 1, y_hi - y_lo + 1) / 2.0f;
	for (int y = 0; y < m.h; ++y)
		for (int x = 0; x < m.w; ++x)
		{
			const size_t i = static_cast<size_t>(y) * m.w + x;
			const float r = most > 0 ? std::min(d[i] / most, 1.0f) : 0;
			const float dome = std::sqrt(std::max(0.0f, 1 - (1 - r) * (1 - r)));
			const float rho = std::hypot(x + 0.5f - cx, y + 0.5f - cy) / radius;
			const float sphere = rho < 1 ? std::sqrt(1 - rho * rho) : 0;
			m.rgb[i * 3] = static_cast<unsigned char>(std::lround(dome * 255));
			m.rgb[i * 3 + 1] = static_cast<unsigned char>(std::lround(sphere * 255));
		}
	m.dome_radius = most * step / w;
	m.sphere_radius = radius * step / w;
	m.texel = 1.0f / w;
	m.cell = static_cast<float>(step) / w;
	return m;
}

// A texture that doesn't tile (an animation's frame: a powerup's, the
// hostage's), enlarged with its edges carried on outwards (a border of copies
// of its edge texels, cut off again after), rather than wrapped round to the
// opposite side: that smoothed the hostage's fingertips, at the top of its
// frames, with its boots at the bottom.
std::vector<unsigned char> upscale_rgba_edged(const unsigned char *pixels, int w, int h, int f, bool *crisp_any, bool sprite = false,
	bool soft = false, bool glow = false, int feather = 0, bool keep_white = false, bool smooth = false)
{
	constexpr int B = 4;	// a multiple of 4, as the enlargement needs
	const int bw = w + 2 * B, bh = h + 2 * B;
	std::vector<unsigned char> padded(static_cast<size_t>(bw) * bh * 4);
	for (int y = 0; y < bh; ++y)
		for (int x = 0; x < bw; ++x)
		{
			const int sx = std::clamp(x - B, 0, w - 1), sy = std::clamp(y - B, 0, h - 1);
			std::copy_n(&pixels[(static_cast<size_t>(sy) * w + sx) * 4], 4, &padded[(static_cast<size_t>(y) * bw + x) * 4]);
		}
	const auto big = upscale_rgba(padded.data(), bw, bh, f, crisp_any, sprite, soft, glow, feather, keep_white, smooth);
	std::vector<unsigned char> out(static_cast<size_t>(w) * f * h * f * 4);
	for (int y = 0; y < h * f; ++y)
		std::copy_n(&big[(static_cast<size_t>(y + B * f) * bw * f + B * f) * 4], static_cast<size_t>(w) * f * 4, &out[static_cast<size_t>(y) * w * f * 4]);
	return out;
}

// --- Animation frames in between ---------------------------------------------
//
// Descent's animations run at 4 to 26 frames a second (most 8 to 20), each
// frame held for several of the headset's refreshes. In VR (not Descent's own
// look), the frame being drawn blends into the next as the time between them
// passes (dqgl_set_next_frame). Explosions, shots and lava cross-fade (their
// shapes are formless: nothing sharp to see twice), evenly all the time
// between frames (build 54 held each frame whole for a fifth of it either
// side, which still showed as a slight step). Spinning powerups and
// the hostage follow their motion: how each pixel moves from one frame to
// the next is worked out once per pair (frame_flow, in the background, from
// the originals kept as they are uploaded: dqgl_keep_frames), and each frame
// is slid along it towards the moment between them before they are blended,
// so a turning part is drawn once, where it is, rather than twice, half
// faded. Where the motion can't be trusted (what comes into view from
// behind, or turns away), the slide is let go of, and the pixels there
// cross-fade.

constexpr int FLOW_MAX_SIZE = 128;	// frames kept for their motion (powerups: 64 at most)
constexpr float FLOW_UNIT = 8;	// motion stored as 128 + texels x 8: 1/8 texel steps, 16 texels each way
constexpr float FLOW_REACH = 12;	// texels a pixel may move between frames
constexpr float FLOW_SMOOTHNESS = 0.02f;	// cost per texel squared of moving unlike the coarser estimate
constexpr float FLOW_TRUST_FROM = 1.0f, FLOW_TRUST_NONE = 2.5f;	// texels the two directions may disagree by
// Followed motion: both frames slide all the time between them; the next
// takes over across the middle 80% of it (build 54: 50%, a little abrupt).
constexpr float MOTION_BLEND_FROM = 0.1f, MOTION_BLEND_TO = 0.9f;
constexpr int FLOW_FINE_WINDOW = 1;	// at full detail, 3x3 windows (thin parts: a laser barrel)

struct FlowImage
{
	int w = 0, h = 0;
	std::vector<float> c;	// 4 a pixel: colour times opacity (0..1), and opacity
	float at(int x, int y, int k) const
	{
		return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : c[(static_cast<size_t>(y) * w + x) * 4 + k];
	}
};

FlowImage flow_image(const unsigned char *rgba, int w, int h)
{
	FlowImage f;
	f.w = w;
	f.h = h;
	f.c.resize(static_cast<size_t>(w) * h * 4);
	for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i)
	{
		const float a = rgba[i * 4 + 3] / 255.0f;
		for (int k = 0; k < 3; ++k)
			f.c[i * 4 + k] = rgba[i * 4 + k] / 255.0f * a;
		f.c[i * 4 + 3] = a;
	}
	return f;
}

FlowImage flow_half(const FlowImage &a)
{
	FlowImage f;
	f.w = (a.w + 1) / 2;
	f.h = (a.h + 1) / 2;
	f.c.resize(static_cast<size_t>(f.w) * f.h * 4);
	for (int y = 0; y < f.h; ++y)
		for (int x = 0; x < f.w; ++x)
			for (int k = 0; k < 4; ++k)
				f.c[(static_cast<size_t>(y) * f.w + x) * 4 + k] = 0.25f *
					(a.at(2 * x, 2 * y, k) + a.at(2 * x + 1, 2 * y, k) + a.at(2 * x, 2 * y + 1, k) + a.at(2 * x + 1, 2 * y + 1, k));
	return f;
}

// Motion in texels, 2 floats a pixel: where what is at a pixel in one frame
// is in the other.
struct FlowField
{
	int w = 0, h = 0;
	std::vector<float> d;
	float *at(int x, int y) { return &d[(static_cast<size_t>(y) * w + x) * 2]; }
	// Bilinear, clamped at the edges.
	void sample(float x, float y, float out[2]) const
	{
		x = std::clamp(x, 0.0f, static_cast<float>(w - 1));
		y = std::clamp(y, 0.0f, static_cast<float>(h - 1));
		const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
		const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
		const float fx = x - x0, fy = y - y0;
		for (int k = 0; k < 2; ++k)
		{
			const auto v = [&](int xx, int yy) { return d[(static_cast<size_t>(yy) * w + xx) * 2 + k]; };
			out[k] = (v(x0, y0) * (1 - fx) + v(x1, y0) * fx) * (1 - fy) + (v(x0, y1) * (1 - fx) + v(x1, y1) * fx) * fy;
		}
	}
};

// How unlike a's window round (x, y) (2r + 1 across) is to b's, moved by
// (dx, dy).
float flow_cost(const FlowImage &a, const FlowImage &b, int x, int y, int dx, int dy, int r)
{
	float sum = 0;
	for (int j = -r; j <= r; ++j)
		for (int i = -r; i <= r; ++i)
			for (int k = 0; k < 4; ++k)
			{
				const float e = a.at(x + i, y + j, k) - b.at(x + i + dx, y + j + dy, k);
				sum += e * e;
			}
	return sum;
}

// Each component, the middle of its 3x3 neighbourhood's.
void flow_median(FlowField &f)
{
	const FlowField src = f;
	for (int y = 0; y < f.h; ++y)
		for (int x = 0; x < f.w; ++x)
			for (int k = 0; k < 2; ++k)
			{
				float v[9];
				int n = 0;
				for (int j = -1; j <= 1; ++j)
					for (int i = -1; i <= 1; ++i)
					{
						const int xx = std::clamp(x + i, 0, f.w - 1), yy = std::clamp(y + j, 0, f.h - 1);
						v[n++] = src.d[(static_cast<size_t>(yy) * f.w + xx) * 2 + k];
					}
				std::nth_element(v, v + 4, v + 9);
				f.at(x, y)[k] = v[4];
			}
}

// A 3x3 binomial blur.
void flow_blur(FlowField &f)
{
	const FlowField src = f;
	for (int y = 0; y < f.h; ++y)
		for (int x = 0; x < f.w; ++x)
			for (int k = 0; k < 2; ++k)
			{
				float sum = 0;
				for (int j = -1; j <= 1; ++j)
					for (int i = -1; i <= 1; ++i)
					{
						const int xx = std::clamp(x + i, 0, f.w - 1), yy = std::clamp(y + j, 0, f.h - 1);
						sum += (i ? 1.0f : 2.0f) * (j ? 1.0f : 2.0f) * src.d[(static_cast<size_t>(yy) * f.w + xx) * 2 + k];
					}
				f.at(x, y)[k] = sum / 16;
			}
}

// The motion from a to b, coarse to fine: at the coarsest level a full search
// (FLOW_REACH), at each finer one a texel either way of twice the coarser
// estimate; a fraction of a texel at the finest. Where a is all but clear,
// the motion is taken from the nearest pixels that show something (what
// moves into a clear pixel is what moves next to it).
FlowField flow_one_way(const FlowImage &a0, const FlowImage &b0)
{
	std::vector<FlowImage> as{a0}, bs{b0};
	while (as.size() < 3 && as.back().w >= 8 && as.back().h >= 8)
	{
		as.push_back(flow_half(as.back()));
		bs.push_back(flow_half(bs.back()));
	}
	FlowField coarse;
	for (int level = static_cast<int>(as.size()) - 1; level >= 0; --level)
	{
		const FlowImage &a = as[level], &b = bs[level];
		const bool top = level == static_cast<int>(as.size()) - 1;
		const int radius = top ? static_cast<int>(std::ceil(FLOW_REACH / static_cast<float>(1 << level))) : 1;
		const int window = level == 0 ? FLOW_FINE_WINDOW : 2;
		FlowField f;
		f.w = a.w;
		f.h = a.h;
		f.d.assign(static_cast<size_t>(a.w) * a.h * 2, 0.0f);
		for (int y = 0; y < a.h; ++y)
			for (int x = 0; x < a.w; ++x)
			{
				// Where to look: at the coarsest level, everywhere within
				// reach; at finer ones, a texel either way of the coarser
				// estimates here and next to here (an edge's estimate may be
				// its neighbour's: a small part is lost among its
				// surroundings when coarse) and of no motion.
				float gx = 0, gy = 0;
				std::array<std::array<int, 2>, 10> around{};
				int arounds = 0;
				const auto look_round = [&](float vx, float vy) {
					const int cx = static_cast<int>(std::lround(vx)), cy = static_cast<int>(std::lround(vy));
					for (int k = 0; k < arounds; ++k)
						if (around[k][0] == cx && around[k][1] == cy)
							return;
					around[arounds++] = {cx, cy};
				};
				if (top)
					look_round(0, 0);
				else
				{
					const float *c = coarse.at(std::min(x / 2, coarse.w - 1), std::min(y / 2, coarse.h - 1));
					gx = 2 * c[0];
					gy = 2 * c[1];
					look_round(gx, gy);
					for (int j = -1; j <= 1; ++j)
						for (int i = -1; i <= 1; ++i)
							if (i || j)
							{
								const float *n = coarse.at(std::clamp(x / 2 + i, 0, coarse.w - 1), std::clamp(y / 2 + j, 0, coarse.h - 1));
								look_round(2 * n[0], 2 * n[1]);
							}
					look_round(0, 0);
				}
				// Nothing here or near it: its motion comes from its
				// neighbours' (below).
				bool empty = true;
				for (int j = -window - 1; j <= window + 1 && empty; ++j)
					for (int i = -window - 1; i <= window + 1 && empty; ++i)
						empty = a.at(x + i, y + j, 3) <= 0;
				if (empty)
				{
					f.at(x, y)[0] = gx;
					f.at(x, y)[1] = gy;
					continue;
				}
				float best = 1e30f;
				int bx = around[0][0], by = around[0][1];
				for (int k = 0; k < arounds; ++k)
					for (int dy = around[k][1] - radius; dy <= around[k][1] + radius; ++dy)
						for (int dx = around[k][0] - radius; dx <= around[k][0] + radius; ++dx)
						{
							// A little more for straying from the estimates (top:
							// from no motion), so that featureless parts keep
							// their surroundings' motion.
							const float off_x = static_cast<float>(dx - around[k][0]), off_y = static_cast<float>(dy - around[k][1]);
							const float cost = flow_cost(a, b, x, y, dx, dy, window) + FLOW_SMOOTHNESS * (off_x * off_x + off_y * off_y);
							if (cost < best)
							{
								best = cost;
								bx = dx;
								by = dy;
							}
						}
				float *out = f.at(x, y);
				out[0] = static_cast<float>(bx);
				out[1] = static_cast<float>(by);
				if (level == 0 && best > 0)
				{
					// A fraction of a texel: the bottom of a parabola through
					// the costs either side.
					const float l = flow_cost(a, b, x, y, bx - 1, by, window), r = flow_cost(a, b, x, y, bx + 1, by, window);
					const float u = flow_cost(a, b, x, y, bx, by - 1, window), d = flow_cost(a, b, x, y, bx, by + 1, window);
					const float c0 = flow_cost(a, b, x, y, bx, by, window);
					const float cxx = l - 2 * c0 + r, cyy = u - 2 * c0 + d;
					if (cxx > 1e-6f)
						out[0] += std::clamp(0.5f * (l - r) / cxx, -0.5f, 0.5f);
					if (cyy > 1e-6f)
						out[1] += std::clamp(0.5f * (u - d) / cyy, -0.5f, 0.5f);
				}
			}
		flow_median(f);
		coarse = std::move(f);
	}
	// Clear pixels take their neighbours' motion, spreading outwards.
	FlowField &f = coarse;
	std::vector<char> known(static_cast<size_t>(f.w) * f.h);
	for (int y = 0; y < f.h; ++y)
		for (int x = 0; x < f.w; ++x)
		{
			float opacity = 0;
			for (int j = -1; j <= 1; ++j)
				for (int i = -1; i <= 1; ++i)
					opacity += a0.at(x + i, y + j, 3);
			known[static_cast<size_t>(y) * f.w + x] = opacity >= 0.5f;
		}
	for (bool spread = true; spread;)
	{
		spread = false;
		std::vector<char> now = known;
		for (int y = 0; y < f.h; ++y)
			for (int x = 0; x < f.w; ++x)
			{
				if (known[static_cast<size_t>(y) * f.w + x])
					continue;
				float sum[2] = {0, 0};
				int n = 0;
				for (int j = -1; j <= 1; ++j)
					for (int i = -1; i <= 1; ++i)
					{
						const int xx = x + i, yy = y + j;
						if (xx < 0 || yy < 0 || xx >= f.w || yy >= f.h || !known[static_cast<size_t>(yy) * f.w + xx])
							continue;
						sum[0] += f.at(xx, yy)[0];
						sum[1] += f.at(xx, yy)[1];
						++n;
					}
				if (n)
				{
					f.at(x, y)[0] = sum[0] / n;
					f.at(x, y)[1] = sum[1] / n;
					now[static_cast<size_t>(y) * f.w + x] = 1;
					spread = true;
				}
			}
		known.swap(now);
	}
	return f;
}

// How the pixels of two frames (RGBA, w x h) move between them, as an RGBA
// image: red and green, frame a to b; blue and alpha, b back to a (each
// 128 + texels x FLOW_UNIT). Where the two directions don't agree (one
// pixel's way there and back doesn't come back to it), the motion fades to
// none: those pixels cross-fade.
std::vector<unsigned char> frame_flow(const unsigned char *pa, const unsigned char *pb, int w, int h)
{
	const FlowImage a = flow_image(pa, w, h), b = flow_image(pb, w, h);
	FlowField ab = flow_one_way(a, b), ba = flow_one_way(b, a);
	const auto trusted = [](FlowField &f, const FlowField &back) {
		FlowField out = f;
		for (int y = 0; y < f.h; ++y)
			for (int x = 0; x < f.w; ++x)
			{
				float *d = f.at(x, y);
				float r[2];
				back.sample(x + d[0], y + d[1], r);
				const float miss = std::hypot(d[0] + r[0], d[1] + r[1]);
				const float trust = 1.0f - smooth01(FLOW_TRUST_FROM, FLOW_TRUST_NONE, miss);
				out.at(x, y)[0] = d[0] * trust;
				out.at(x, y)[1] = d[1] * trust;
			}
		flow_blur(out);
		return out;
	};
	const FlowField ab_kept = trusted(ab, ba), ba_kept = trusted(ba, ab);
	std::vector<unsigned char> out(static_cast<size_t>(w) * h * 4);
	const auto code = [](float v) {
		return static_cast<unsigned char>(std::clamp(std::lround(128 + v * FLOW_UNIT), 0L, 255L));
	};
	for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i)
	{
		out[i * 4 + 0] = code(ab_kept.d[i * 2 + 0]);
		out[i * 4 + 1] = code(ab_kept.d[i * 2 + 1]);
		out[i * 4 + 2] = code(ba_kept.d[i * 2 + 0]);
		out[i * 4 + 3] = code(ba_kept.d[i * 2 + 1]);
	}
	return out;
}

// Enlarging in the background: two worker threads take jobs and hand back
// results, which the GL thread uploads (dqgl_upload_upscaled). The workers
// never touch GL. They live as long as the process (detached; their state is
// never freed), so quitting doesn't have to wait for them.
struct UpscaleJob
{
	GLuint texture = 0;
	uint32_t upload = 0;	// the upload it enlarges (State::upload_number)
	int w = 0, h = 0, f = 1;
	std::vector<unsigned char> pixels;	// RGBA: the original, then the enlarged
	bool enlarged = false;	// pixels are already enlarged: only the relief to make
	bool want_relief = true;	// bump mapping or shine is on
	bool sprite = false;	// enlarged as a sprite (smoothly)
	bool soft = false;	// and made hazy, translucent towards its rim
	bool glow = false;	// or its outlines smoothed, soft-edged
	int feather = 0;	// or feathered towards its edges (1), more (2: misty)
	bool keep_white = false;	// a ring: its white line work kept crisp
	bool smooth = false;	// a model's texture: enlarged smoothly, no crisp shapes
	bool own_edges = false;	// doesn't tile: enlarged with its edges carried on (upscale_rgba_edged)
	bool picture = false;	// a picture seen large (the planet): remastered (remaster_picture)
	int flat = DQGL_FLAT_NONE;	// 2D art for the menus (dqart.h): a picture or a font's glyphs
	uint64_t flat_key = 0;	// (build 100) a picture's pixels, hashed, to keep it enlarged (State::flat_pictures)
	bool crisp = false;
	std::vector<unsigned char> relief;	// relief map (make_relief), rw x rh
	int rw = 0, rh = 0;
	// Or the motion between two animation frames (frame_flow): this
	// texture's pixels to next's (both w x h); pixels become the motion.
	bool motion = false;
	GLuint next = 0;
	uint32_t next_upload = 0;
	std::vector<unsigned char> next_pixels;
};

struct Upscaler
{
	std::mutex mutex;
	std::condition_variable wake;
	std::deque<UpscaleJob> waiting, done;
	int busy = 0;	// jobs being worked on (dqgl_background_pending)
	bool started = false;
};

Upscaler &upscaler()
{
	static Upscaler *u = new Upscaler;
	return *u;
}

// What was drawn, and the time spent preparing textures, since the last
// dqgl_take_stats (for the performance log).
struct DrawStats
{
	double draws = 0, vertices = 0, lit = 0, walls = 0, models = 0, sprites = 0, shaped = 0, frames = 0, no_test = 0;
	double lights_used = 0, lights_faint = 0;	// per-pixel lights given to draws, and left out as too faint
	double uploads = 0, upload_ms = 0;
	std::atomic<long long> worker_enlarge_us{0}, worker_motion_us{0};
};
DrawStats &draw_stats()
{
	static DrawStats d;
	return d;
}
double ms_since(std::chrono::steady_clock::time_point from)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

void upscale_worker(Upscaler *u)
{
	// Below the game's own threads (build 92): enlarging is background
	// work, and a frame shouldn't wait for a core it has taken (nice 10, as
	// Android's own background threads).
	setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
	for (;;)
	{
		UpscaleJob job;
		{
			std::unique_lock<std::mutex> lock(u->mutex);
			u->wake.wait(lock, [u] { return !u->waiting.empty(); });
			job = std::move(u->waiting.front());
			u->waiting.pop_front();
			++u->busy;
		}
		const auto started = std::chrono::steady_clock::now();
		if (job.motion)
			job.pixels = frame_flow(job.pixels.data(), job.next_pixels.data(), job.w, job.h);
		else if (job.picture)
			job.pixels = remaster_picture(job.pixels.data(), job.w, job.h, job.f);
		else if (job.flat == DQGL_FLAT_GLYPHS)
			job.pixels = dqart::enlarge_glyphs(job.pixels.data(), job.w, job.h, job.f);
		else if (job.flat == DQGL_FLAT_PICTURE)
			job.pixels = dqart::enlarge_picture(job.pixels.data(), job.w, job.h, job.f);
		else if (!job.enlarged)
			job.pixels = (job.own_edges ? upscale_rgba_edged : upscale_rgba)(job.pixels.data(), job.w, job.h, job.f, &job.crisp, job.sprite, job.soft, job.glow, job.feather, job.keep_white, job.smooth);
		if (job.want_relief && !job.motion)
			job.relief = make_relief(job.pixels.data(), job.w * job.f, job.h * job.f, job.f, &job.rw, &job.rh);
		(job.motion ? draw_stats().worker_motion_us : draw_stats().worker_enlarge_us) += static_cast<long long>(ms_since(started) * 1000);
		std::lock_guard<std::mutex> lock(u->mutex);
		// (Build 115) A screen's picture or lettering put in place first.
		if (job.flat || job.picture)
			u->done.push_front(std::move(job));
		else
			u->done.push_back(std::move(job));
		--u->busy;
	}
}

void upscale_later(UpscaleJob job)
{
	Upscaler &u = upscaler();
	{
		std::lock_guard<std::mutex> lock(u.mutex);
		if (!u.started)
		{
			u.started = true;
			for (int i = 0; i < 2; ++i)
				std::thread(upscale_worker, &u).detach();
		}
		// (Build 115; playtest: the "Prepare for Descent" panel jumped a
		// little as a level loaded): a screen's picture or lettering ahead
		// of the level's textures. Behind the level's 600 or more, its box
		// waited over 4 s and changed once enlarged, while shown (the panel
		// waits for it 1.5 s at most).
		if (job.flat || job.picture)
			u.waiting.push_front(std::move(job));
		else
			u.waiting.push_back(std::move(job));
	}
	u.wake.notify_one();
}

uint64_t frame_pair(GLuint a, GLuint b)
{
	return static_cast<uint64_t>(a) << 32 | b;
}

// The motion from frame a to frame b, if it has been worked out; if not, and
// both frames' pixels were kept (the same size), it is asked for, once.
const State::FrameMotion *frame_motion(State &s, GLuint a, GLuint b)
{
	const uint64_t key = frame_pair(a, b);
	if (const auto it = s.frame_motion.find(key); it != s.frame_motion.end())
		return &it->second;
	if (s.frame_motion_pending.count(key))
		return nullptr;
	const auto ka = s.kept_frames.find(a), kb = s.kept_frames.find(b);
	if (ka == s.kept_frames.end() || kb == s.kept_frames.end() || ka->second.w != kb->second.w || ka->second.h != kb->second.h)
		return nullptr;
	UpscaleJob job;
	job.motion = true;
	job.texture = a;
	job.upload = s.upload_number[a];
	job.next = b;
	job.next_upload = s.upload_number[b];
	job.w = ka->second.w;
	job.h = ka->second.h;
	job.pixels = ka->second.rgba;
	job.next_pixels = kb->second.rgba;
	job.want_relief = false;
	s.frame_motion_pending.insert(key);
	upscale_later(std::move(job));
	return nullptr;
}

// A texture deleted or loaded again: its kept pixels and motions go.
void forget_frame(State &s, GLuint texture)
{
	s.kept_frames.erase(texture);
	if (const auto it = s.heights.find(texture); it != s.heights.end())
	{
		glDeleteTextures(1, &it->second.texture);
		s.heights.erase(it);
	}
	const auto involves = [texture](uint64_t key) {
		return static_cast<GLuint>(key >> 32) == texture || static_cast<GLuint>(key & 0xffffffffu) == texture;
	};
	for (auto it = s.frame_motion.begin(); it != s.frame_motion.end();)
		if (involves(it->first))
		{
			glDeleteTextures(1, &it->second.texture);
			it = s.frame_motion.erase(it);
		}
		else
			++it;
	for (auto it = s.frame_motion_pending.begin(); it != s.frame_motion_pending.end();)
		it = involves(*it) ? s.frame_motion_pending.erase(it) : std::next(it);
	if (s.next_frame == texture)
		s.next_frame = 0;
}

// Walls' emissive strengths are marked as 0..WALL_EMISSIVE, leaving the top of
// the range to sprites (dqvr's glow makes those glow more strongly).
constexpr GLfloat WALL_EMISSIVE = 0.8f;

// The real blend state for the emissive mark: Rebirth's blending for colour
// (or none: ONE, ZERO), and alpha replaced by the emissive strength; for a
// sprite, alpha becomes the most of what is there and the sprite's own.
void apply_emissive_blend(State &s)
{
	if (s.emissive_applied && s.emissive_applied_value == s.emissive && s.emissive_applied_sprite == s.sprite &&
		s.emissive_applied_classic == s.classic)
		return;
	if (!s.blend)
		glEnable(GL_BLEND);
	const GLenum src = s.blend ? s.blend_src : GL_ONE, dst = s.blend ? s.blend_dst : GL_ZERO;
	// Descent's own look (also its half of the split look) has no glow:
	// nothing is marked, as soot leaves the marks alone.
	if (s.sprite == DQGL_SPRITE_VEIL || s.classic)
	{
		glBlendEquation(GL_FUNC_ADD);
		glBlendFuncSeparate(src, dst, GL_ZERO, GL_ONE);
	}
	else if (s.sprite != DQGL_SPRITE_NONE)
	{
		glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
		glBlendFuncSeparate(src, dst, GL_ONE, GL_ONE);
	}
	else
	{
		glBlendEquation(GL_FUNC_ADD);
		glBlendFuncSeparate(src, dst, GL_CONSTANT_ALPHA, GL_ZERO);
		glBlendColor(0, 0, 0, s.emissive * WALL_EMISSIVE);
	}
	s.emissive_applied = true;
	s.emissive_applied_value = s.emissive;
	s.emissive_applied_sprite = s.sprite;
	s.emissive_applied_classic = s.classic;
}

}

extern "C" {

void dqgl_MatrixMode(GLenum mode)
{
	state().matrix_mode = mode;
}

void dqgl_LoadIdentity(void)
{
	current_matrix() = identity();
}

void dqgl_LoadMatrixf(const GLfloat *m)
{
	std::memcpy(current_matrix().data(), m, sizeof(Mat4));
}

void dqgl_MultMatrixf(const GLfloat *m)
{
	Mat4 t;
	std::memcpy(t.data(), m, sizeof(Mat4));
	multiply_current(t);
}

void dqgl_PushMatrix(void)
{
	auto &stack = current_stack();
	stack.push_back(stack.back());
}

void dqgl_PopMatrix(void)
{
	auto &stack = current_stack();
	if (stack.size() > 1)
		stack.pop_back();
}

void dqgl_Translatef(GLfloat x, GLfloat y, GLfloat z)
{
	Mat4 t = identity();
	t[12] = x;
	t[13] = y;
	t[14] = z;
	multiply_current(t);
}

void dqgl_Scalef(GLfloat x, GLfloat y, GLfloat z)
{
	Mat4 t = identity();
	t[0] = x;
	t[5] = y;
	t[10] = z;
	multiply_current(t);
}

void dqgl_Rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
	const GLfloat len = std::sqrt(x * x + y * y + z * z);
	if (len == 0)
		return;
	x /= len;
	y /= len;
	z /= len;
	const GLfloat r = angle * static_cast<GLfloat>(M_PI) / 180.0f;
	const GLfloat c = std::cos(r), s = std::sin(r), ic = 1 - c;
	const Mat4 t = {
		x * x * ic + c,     y * x * ic + z * s, x * z * ic - y * s, 0,
		x * y * ic - z * s, y * y * ic + c,     y * z * ic + x * s, 0,
		x * z * ic + y * s, y * z * ic - x * s, z * z * ic + c,     0,
		0,                  0,                  0,                  1,
	};
	multiply_current(t);
}

void dqgl_Orthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f)
{
	Mat4 m = identity();
	m[0] = 2 / (r - l);
	m[5] = 2 / (t - b);
	m[10] = -2 / (f - n);
	m[12] = -(r + l) / (r - l);
	m[13] = -(t + b) / (t - b);
	m[14] = -(f + n) / (f - n);
	multiply_current(m);
}

void dqgl_Frustumf(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f)
{
	Mat4 m{};
	m[0] = 2 * n / (r - l);
	m[5] = 2 * n / (t - b);
	m[8] = (r + l) / (r - l);
	m[9] = (t + b) / (t - b);
	m[10] = -(f + n) / (f - n);
	m[11] = -1;
	m[14] = -2 * f * n / (f - n);
	multiply_current(m);
}

void dqgl_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
	state().current_color = {r, g, b, a};
}

void dqgl_Color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
	state().current_color = {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}

void dqgl_VertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
	auto &a = state().vertex;
	a.size = size; a.type = type; a.stride = stride; a.pointer = pointer;
}

void dqgl_ColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
	auto &a = state().color;
	a.size = size; a.type = type; a.stride = stride; a.pointer = pointer;
}

void dqgl_TexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
	auto &a = state().texcoord;
	a.size = size; a.type = type; a.stride = stride; a.pointer = pointer;
}

void dqgl_EnableClientState(GLenum array)
{
	if (auto *a = client_array(array))
		a->enabled = true;
}

void dqgl_DisableClientState(GLenum array)
{
	if (auto *a = client_array(array))
		a->enabled = false;
}

void dqgl_AlphaFunc(GLenum func, GLfloat ref)
{
	auto &s = state();
	s.alpha_func = func;
	s.alpha_ref = ref;
}

void dqgl_TexEnvi(GLenum target, GLenum pname, GLint param)
{
	if (target == TEXTURE_ENV && pname == TEXTURE_ENV_MODE)
		state().tex_env_mode = static_cast<GLenum>(param);
}

void dqgl_TexEnvf(GLenum target, GLenum pname, GLfloat param)
{
	dqgl_TexEnvi(target, pname, static_cast<GLint>(param));
}

void dqgl_ShadeModel(GLenum)
{
	// Always smooth; Rebirth only ever asks for GL_SMOOTH.
}

void dqgl_PointSize(GLfloat size)
{
	state().point_size = size;
}

void dqgl_Enable(GLenum cap)
{
	if (is_fixed_function_cap(cap))
		set_cap(cap, true);
	else
	{
		if (cap == GL_BLEND)
		{
			state().blend = true;
			state().emissive_applied = false;
		}
		glEnable(cap);
	}
}

void dqgl_Disable(GLenum cap)
{
	if (is_fixed_function_cap(cap))
		set_cap(cap, false);
	else
	{
		if (cap == GL_BLEND)
		{
			state().blend = false;
			state().emissive_applied = false;
		}
		glDisable(cap);
	}
}

// Rebirth's blending. Into the menus' image (dqgl_set_flat_target) its
// alpha is laid over as colour is (one, one minus the source's alpha) rather
// than blended as colour is: what is drawn over the menu box keeps it
// opaque, and what is drawn over the picture cleared see-through (a menu
// over the game, dqvr_clear_screen) leaves its colour premultiplied by its
// coverage (build 74). The colour is as before.
static void apply_blend_func(const State &s)
{
	if (s.flat_target)
		glBlendFuncSeparate(s.blend_src, s.blend_dst, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	else
		glBlendFunc(s.blend_src, s.blend_dst);
}

void dqgl_BlendFunc(GLenum src, GLenum dst)
{
	auto &s = state();
	s.blend_src = src;
	s.blend_dst = dst;
	s.emissive_applied = false;
	apply_blend_func(s);
}

void dqgl_set_mark_emissive(int on)
{
	auto &s = state();
	if (s.mark_emissive && !on)
	{
		// Back to Rebirth's own blending.
		if (!s.blend)
			glDisable(GL_BLEND);
		glBlendEquation(GL_FUNC_ADD);
		apply_blend_func(s);
	}
	s.mark_emissive = on != 0;
	s.emissive_applied = false;
}

void dqgl_set_classic(int on)
{
	state().classic = on != 0;
}

void dqgl_set_model_textures(int on)
{
	state().model_textures = on != 0;
}

void dqgl_set_seamless(int on)
{
	state().seamless = on != 0;
}

void dqgl_set_disc_glow(GLfloat width, GLfloat strength, GLfloat limb)
{
	state().disc_glow = {std::max(width, 0.0f), std::clamp(strength, 0.0f, 1.0f), std::clamp(limb, 0.0f, 1.0f), 0};
}

void dqgl_set_seams(int count, const GLfloat *planes, const GLfloat *maps, GLfloat reach, GLuint texture)
{
	auto &s = state();
	count = reach > 0 && planes && maps && texture ? std::clamp(count, 0, 4) : 0;
	s.seam_planes.assign(planes, planes + count * 4);
	s.seam_maps.assign(maps, maps + count * 8);
	s.seam_reach = reach;
	s.seam_texture = count ? texture : 0;
}

void dqgl_set_flat_art(int mode)
{
	state().flat_art = mode;
}

void dqgl_set_flat_plain(int which)
{
	state().flat_plain = which & 3;
}

void dqgl_set_flat_target(int on)
{
	auto &s = state();
	if (s.flat_target == (on != 0))
		return;
	s.flat_target = on != 0;
	if (!s.mark_emissive)
		apply_blend_func(s);
}

void dqgl_set_viewport_scale(GLfloat scale, GLint dx, GLint dy)
{
	auto &s = state();
	s.viewport_scale = scale;
	s.viewport_dx = dx;
	s.viewport_dy = dy;
}

// Rebirth's viewports and line widths, in its screen's pixels: drawn into
// the menus' image (twice as large, dqgl_set_viewport_scale), multiplied.
void dqgl_Viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
	const auto &s = state();
	const GLfloat k = s.viewport_scale;
	glViewport(static_cast<GLint>(std::lround(x * k)) + s.viewport_dx, static_cast<GLint>(std::lround(y * k)) + s.viewport_dy,
		static_cast<GLsizei>(std::lround(w * k)), static_cast<GLsizei>(std::lround(h * k)));
}

void dqgl_LineWidth(GLfloat width)
{
	glLineWidth(std::max(width * state().viewport_scale, 1.0f));
}

void dqgl_set_picture(int on)
{
	state().picture = on != 0;
}

void dqgl_set_sky(int on)
{
	state().sky = on != 0;
}

void dqgl_set_emissive(GLfloat strength)
{
	// Up to 1 / WALL_EMISSIVE: a mark of 1, as strong as a sprite's (dqvr.h's
	// DQVR_EMISSIVE_LIGHT, build 82).
	state().emissive = std::clamp(strength, 0.0f, 1.0f / WALL_EMISSIVE);
}

void dqgl_set_sprite(int mode, GLfloat pull)
{
	auto &s = state();
	s.sprite = mode >= DQGL_SPRITE && mode <= DQGL_SPRITE_RING ? mode : DQGL_SPRITE_NONE;
	s.sprite_pull = s.sprite != DQGL_SPRITE_NONE && s.sprite != DQGL_SPRITE_VEIL ? std::max(pull, 0.0f) : 0.0f;
}

void dqgl_set_next_frame(GLuint next, GLfloat progress, int motion)
{
	auto &s = state();
	s.next_frame = next;
	s.next_progress = next ? progress : 0.0f;
	s.next_motion = motion != 0;
}

void dqgl_set_volume(GLfloat strength, int sphere)
{
	auto &s = state();
	s.volume = std::max(strength, 0.0f);
	s.volume_sphere = sphere != 0;
}

void dqgl_set_eye_shift(GLfloat x, GLfloat y)
{
	auto &s = state();
	s.eye_shift[0] = x;
	s.eye_shift[1] = y;
}

int dqgl_take_stats(double *out, int n)
{
	auto &d = draw_stats();
	const double values[] = {d.draws, d.vertices, d.lit, d.walls, d.models, d.sprites, d.shaped, d.frames, d.uploads, d.upload_ms,
		d.worker_enlarge_us.exchange(0) / 1000.0, d.worker_motion_us.exchange(0) / 1000.0, d.no_test, d.lights_used, d.lights_faint};
	const int m = std::min(n, static_cast<int>(sizeof(values) / sizeof(values[0])));
	for (int i = 0; i < m; ++i)
		out[i] = values[i];
	d.draws = d.vertices = d.lit = d.walls = d.models = d.sprites = d.shaped = d.frames = d.uploads = d.upload_ms = d.no_test = 0;
	d.lights_used = d.lights_faint = 0;
	return m;
}

void dqgl_set_probe(int mask)
{
	state().probe = mask;
}

// How many images have been put in textures so far (the effects probe
// leaves out frames with uploads: their GPU work lands in one eye).
unsigned dqgl_upload_count(void)
{
	return state().images_uploaded;
}

void dqgl_set_feather(GLfloat texels)
{
	state().feather = std::max(texels, 0.0f);
}

void dqgl_set_disc(GLfloat cx, GLfloat cy, GLfloat rx, GLfloat ry, GLfloat soft)
{
	auto &s = state();
	s.disc = rx > 0 && ry > 0 ? std::array<GLfloat, 4>{cx, cy, rx, ry} : std::array<GLfloat, 4>{};
	s.disc_soft = std::max(soft, 0.0f);
}

void dqgl_set_soft_planes(int count, const GLfloat *planes, GLfloat softness)
{
	auto &s = state();
	count = planes && softness > 0 ? std::clamp(count, 0, 4) : 0;
	s.soft_planes.assign(planes, planes + count * 4);
	s.softness = softness;
}

void dqgl_keep_frames(int on)
{
	state().keep_frames = on != 0;
}

void dqgl_prepare_frame_motion(GLuint a, GLuint b)
{
	if (a && b && a != b)
		frame_motion(state(), a, b);
}

void dqgl_set_surface(int surface)
{
	state().surface = surface;
}

void dqgl_set_surface_strength(GLfloat strength)
{
	state().surface_strength = std::clamp(strength, 0.0f, 1.0f);
}

void dqgl_set_time(GLfloat seconds)
{
	state().time = seconds;
}

void dqgl_set_texture_upscale(int factor)
{
	state().texture_upscale = factor >= 4 ? 4 : factor >= 2 ? 2 : 1;
}

void dqgl_set_haze(int on, const GLfloat color[3], GLfloat start, GLfloat distance, GLfloat strength,
	GLfloat scale_x, GLfloat scale_y)
{
	auto &s = state();
	// The field-of-view scaling to undo is kept even without haze: the
	// per-pixel lighting needs it too.
	s.haze_scale = {scale_x, scale_y};
	s.haze = on && distance > 0 && strength > 0;
	if (!s.haze)
		return;
	s.haze_color = {color[0], color[1], color[2]};
	s.haze_params = {start, 1 / distance, strength};
}

// (Build 114) Nothing drawn below a plane (a, b, c, d: drawn where
// a x + b y + c z + d >= 0, in the eye's space as the pixel lights are),
// until turned off: the mine's exit outside (endlevel.cpp).
void dqgl_set_clip_plane(int on, const GLfloat plane[4])
{
	auto &s = state();
	s.clip_on = on != 0 && plane;
	if (s.clip_on)
		std::copy(plane, plane + 4, s.clip_plane.begin());
}

void dqgl_set_haze_glow(int on)
{
	state().haze_glow = on != 0;
}

// (Build 118) The daylight haze at the exit tunnel's end, until turned off
// (dqfx, while the ship flies the tunnel). In the eye's space, as the pixel
// lights: plane, the way out (unit) and how far past the opening the eye is
// (negative inside); centre, the opening's middle and 1 / its half width;
// params, 1 / the ramp's length, the last stretch that dissolves wholly, the
// density at the opening (per unit), and how much of it fades what is added
// (shots, sparks); colour, its light and how far in it is (0..1).
void dqgl_set_exit_haze(int on, const GLfloat plane[4], const GLfloat centre[4], const GLfloat params[4], const GLfloat colour[4])
{
	auto &s = state();
	s.exit_haze = on != 0 && plane && centre && params && colour && colour[3] > 0;
	if (!s.exit_haze)
		return;
	std::copy(plane, plane + 4, s.exit_plane.begin());
	std::copy(centre, centre + 4, s.exit_centre.begin());
	std::copy(params, params + 4, s.exit_params.begin());
	std::copy(colour, colour + 4, s.exit_colour.begin());
}

// (Build 118) The exit haze left off what is drawn until let go (the light
// out past the opening, its bloom).
void dqgl_hold_exit_haze(int hold)
{
	state().exit_haze_held = hold != 0;
}

void dqgl_set_pixel_lights(int count, const GLfloat *lights)
{
	auto &s = state();
	s.pixel_lights.assign(lights, lights + std::max(count, 0) * 8);
}

void dqgl_set_pixel_lighting(GLfloat most)
{
	state().pixel_most = most;
}

void dqgl_set_pixel_light_exclusion(GLfloat x, GLfloat y, GLfloat z, GLfloat radius)
{
	state().pixel_exclusion = {x, y, z, radius};
}

void dqgl_set_bump(GLfloat bump, GLfloat shine)
{
	auto &s = state();
	s.bump_strength = std::max(bump, 0.0f);
	s.shine_strength = std::max(shine, 0.0f);
}

// How far relief and shine reach (build 90; dqvr's steady frame rate, when
// the GPU is busy): full nearer than `full`, none past `none` (world units
// from the eye), fading between; none <= 0: unlimited.
void dqgl_set_detail_distance(GLfloat full, GLfloat none)
{
	auto &s = state();
	if (none <= 0)
	{
		s.detail_distance[0] = 1e9f;
		s.detail_distance[1] = 2e9f;
		return;
	}
	s.detail_distance[1] = none;
	s.detail_distance[0] = std::clamp(full, 0.0f, none * 0.999f);
}

// Textures still being enlarged in the background, or enlarged and waiting
// to be put in place (dqgl_upload_upscaled) (build 90: the level's warm-up).
int dqgl_background_pending(void)
{
	Upscaler &u = upscaler();
	std::lock_guard<std::mutex> lock(u.mutex);
	return static_cast<int>(u.waiting.size() + u.done.size()) + u.busy;
}

void dqgl_set_texture_material(GLuint texture, int material)
{
	auto &s = state();
	if (material)
		s.material[texture] = material;
	else
		s.material.erase(texture);
}

void dqgl_set_world_up(GLfloat x, GLfloat y, GLfloat z)
{
	state().world_up = {x, y, z};
}

void dqgl_set_corners(int count, const GLfloat *planes)
{
	auto &s = state();
	s.corner_planes.assign(planes, planes + std::clamp(count, 0, 4) * 4);
}

void dqgl_set_edges(int count, const GLfloat *planes, const GLfloat *lights, const GLuint *textures, GLfloat reach)
{
	auto &s = state();
	count = reach > 0 && planes ? std::clamp(count, 0, 4) : 0;
	s.edge_planes.assign(planes, planes + count * 4);
	for (int i = 0; i < count; ++i)
	{
		s.edge_lights[i] = s.edge_end_lights[i] = lights ? lights[i] : -1.0f;
		s.edge_textures[i] = textures ? textures[i] : 0;
	}
	s.edge_lines.fill(0);
	s.edge_reach = reach;
	s.edge_coloured = false;
	s.edge_tint = {1, 1, 1};
}

void dqgl_set_edge_ends(const GLfloat *lines, const GLfloat *end_lights)
{
	auto &s = state();
	const size_t count = s.edge_planes.size() / 4;
	for (size_t i = 0; i < count; ++i)
	{
		s.edge_end_lights[i] = s.edge_lights[i] < 0 ? -1.0f : end_lights[i];
		std::copy(lines + i * 4, lines + i * 4 + 4, &s.edge_lines[i * 4]);
	}
}

void dqgl_set_edge_tint(GLfloat r, GLfloat g, GLfloat b)
{
	state().edge_tint = {r, g, b};
}

void dqgl_set_edge_colours(const GLfloat *rgb)
{
	auto &s = state();
	s.edge_coloured = rgb != nullptr;
	if (rgb)
		std::copy(rgb, rgb + 12, s.edge_colours.begin());
}

void dqgl_set_corner_strength(GLfloat strength)
{
	state().corner_strength = std::max(strength, 0.0f);
}

GLboolean dqgl_IsEnabled(GLenum cap)
{
	auto &s = state();
	if (cap == GL_TEXTURE_2D)
		return s.texture_2d;
	if (cap == ALPHA_TEST)
		return s.alpha_test;
	if (cap == GL_BLEND)
		return s.blend;
	if (is_fixed_function_cap(cap))
		return GL_FALSE;
	return glIsEnabled(cap);
}

void dqgl_Hint(GLenum target, GLenum mode)
{
	switch (target)
	{
		case PERSPECTIVE_CORRECTION_HINT:
		case POINT_SMOOTH_HINT:
		case LINE_SMOOTH_HINT:
		case FOG_HINT:
			return;
		default:
			glHint(target, mode);
	}
}

void dqgl_GetFloatv(GLenum pname, GLfloat *data)
{
	auto &s = state();
	switch (pname)
	{
		case MODELVIEW_MATRIX:
			std::memcpy(data, s.modelview.back().data(), sizeof(Mat4));
			return;
		case PROJECTION_MATRIX:
			std::memcpy(data, s.projection.back().data(), sizeof(Mat4));
			return;
		case TEXTURE_MATRIX:
			std::memcpy(data, s.texture.back().data(), sizeof(Mat4));
			return;
		case ALPHA_TEST_REF:
			*data = s.alpha_ref;
			return;
		default:
			glGetFloatv(pname, data);
	}
}

void dqgl_GetIntegerv(GLenum pname, GLint *data)
{
	auto &s = state();
	switch (pname)
	{
		case MATRIX_MODE:
			*data = static_cast<GLint>(s.matrix_mode);
			return;
		case ALPHA_TEST_FUNC:
			*data = static_cast<GLint>(s.alpha_func);
			return;
		default:
			glGetIntegerv(pname, data);
	}
}

void dqgl_GetBooleanv(GLenum pname, GLboolean *data)
{
	auto &s = state();
	switch (pname)
	{
		case GL_TEXTURE_2D:
			*data = s.texture_2d;
			return;
		case ALPHA_TEST:
			*data = s.alpha_test;
			return;
		default:
			// Includes GL_STEREO, which OpenGL ES 3 does not know: report false.
			if (pname == 0x0C33 /* GL_STEREO */)
			{
				*data = GL_FALSE;
				return;
			}
			glGetBooleanv(pname, data);
	}
}

} // extern "C"

namespace {

// Chooses the lights for the draw about to be made (a wall) and gives them to
// the program: those whose reach touches the box round its corners, at most
// MAX_DRAW_LIGHTS, the brightest at that box first. Returns how many.
int choose_pixel_lights(State &s, GLint first, GLsizei count)
{
	const auto &array = s.vertex;
	if (s.pixel_lights.empty() || array.type != GL_FLOAT || array.size < 2)
		return 0;
	const GLsizei stride = array.stride ? array.stride : array.size * static_cast<GLsizei>(sizeof(GLfloat));
	const auto *base = static_cast<const unsigned char *>(array.pointer);
	const Mat4 &m = s.modelview.back();
	GLfloat lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
	for (GLsizei i = first; i < first + count; ++i)
	{
		const auto *v = reinterpret_cast<const GLfloat *>(base + static_cast<size_t>(i) * stride);
		const GLfloat x = v[0], y = v[1], z = array.size > 2 ? v[2] : 0;
		GLfloat e[3];
		for (int r = 0; r < 3; ++r)
			e[r] = m[r] * x + m[4 + r] * y + m[8 + r] * z + m[12 + r];
		e[0] *= s.haze_scale[0];
		e[1] *= s.haze_scale[1];
		for (int r = 0; r < 3; ++r)
		{
			lo[r] = std::min(lo[r], e[r]);
			hi[r] = std::max(hi[r], e[r]);
		}
	}
	struct Candidate { float strength; size_t index; float most; };
	std::array<Candidate, MAX_DRAW_LIGHTS> chosen;
	int n = 0;
	for (size_t li = 0; li + 8 <= s.pixel_lights.size(); li += 8)
	{
		const GLfloat *l = &s.pixel_lights[li];
		if (const auto &x = s.pixel_exclusion; x[3] > 0)
		{
			const float dx = l[0] - x[0], dy = l[1] - x[1], dz = l[2] - x[2];
			if (dx * dx + dy * dy + dz * dz < x[3] * x[3])
				continue;
		}
		float d2 = 0;
		for (int r = 0; r < 3; ++r)
		{
			const float out = l[r] < lo[r] ? lo[r] - l[r] : l[r] > hi[r] ? l[r] - hi[r] : 0;
			d2 += out * out;
		}
		// Its flags (the shader's): +8 a coloured light that tints the
		// level's (build 84; until build 85 it was read here as dim, so a
		// door light reached only 4 x the root of its reach and ranked as
		// a dim one).
		const float w = l[7] > 7.5f ? l[7] - 8 : l[7];
		// Reach as a distance: dim lights' is in a quarter of the distance, squared.
		const bool dim = w > 1.5f;
		if (dim ? d2 >= 16 * l[3] : d2 >= l[3] * l[3])
			continue;
		const float falloff = dim ? d2 / 16 : std::sqrt(d2);
		const float strength = (l[4] + l[5] + l[6]) / std::max(falloff, 4.0f);
		// The most it can add anywhere on the wall: the shader's rule at the
		// wall's nearest point (fade towards its reach, over the smooth "at
		// least 4"), its brightest colour, the most relief and shine can
		// make of it (2 and 0.4), and the lights' scale.
		// (The shader's flags: +8 a tinting light, +4 for the viewer's own
		// light, then +2 for a dim one. The reach test above takes the viewer's as dim, as it has
		// since build 42: a wall farther than that misses the ship's light;
		// left as it is, for now, since changing it changes the picture.)
		const float flags = w > 3.5f ? w - 4 : w;
		const float d = flags > 1.5f ? d2 / 16 : std::sqrt(d2);
		const float fade = flags > 1.5f ? 1 - smoothstep01(d / l[3]) : std::clamp((l[3] - d) / (0.2f * l[3]), 0.0f, 1.0f);
		const float near = 0.5f * (d + 4 + std::sqrt((d - 4) * (d - 4) + 1));
		const float most = 2.4f * std::max({l[4], l[5], l[6]}) * fade / near * s.pixel_most;
		if (n < MAX_DRAW_LIGHTS)
			chosen[n++] = {strength, li, most};
		else
		{
			// Full: replace the weakest, if this one is stronger.
			auto weakest = std::min_element(chosen.begin(), chosen.end(),
				[](const Candidate &a, const Candidate &b) { return a.strength < b.strength; });
			if (strength > weakest->strength)
				*weakest = {strength, li, most};
		}
	}
	if (n == 0)
		return 0;
	// Lights too faint to see on this wall are left out, the faintest first,
	// while all those left out could add no more than FAINT_TOTAL anywhere on
	// it (half a step of 8-bit colour): no pixel changes by more than
	// rounding, and each light left out saves its work at every pixel.
	// (The rest keep their order: the same sums as before, to the last bit.)
	std::array<int, MAX_DRAW_LIGHTS> by_faintness;
	for (int i = 0; i < n; ++i)
		by_faintness[i] = i;
	std::sort(by_faintness.begin(), by_faintness.begin() + n, [&](int a, int b) { return chosen[a].most < chosen[b].most; });
	std::array<bool, MAX_DRAW_LIGHTS> left_out{};
	int faint = 0;
	const float budget = s.probe & DQGL_PROBE_FAINT ? -1.0f : FAINT_TOTAL;
	for (float total = 0; faint < n && total + chosen[by_faintness[faint]].most <= budget; ++faint)
	{
		total += chosen[by_faintness[faint]].most;
		left_out[by_faintness[faint]] = true;
	}
	draw_stats().lights_faint += faint;
	if (faint == n)
		return 0;
	int kept = 0;
	for (int i = 0; i < n; ++i)
		if (!left_out[i])
			chosen[kept++] = chosen[i];
	n = kept;
	draw_stats().lights_used += n;
	GLfloat pos[MAX_DRAW_LIGHTS * 4], col[MAX_DRAW_LIGHTS * 4];
	for (int i = 0; i < n; ++i)
	{
		const GLfloat *l = &s.pixel_lights[chosen[i].index];
		std::copy(l, l + 4, &pos[i * 4]);
		std::copy(l + 4, l + 8, &col[i * 4]);
	}
	glUniform4fv(s.u_plightpos, n, pos);
	glUniform4fv(s.u_plightcol, n, col);
	glUniform1f(s.u_plightmost, s.pixel_most);
	return n;
}

// Relief depths (per pixel of a 4x enlargement) and shine for the materials,
// at bump and shine 1: chosen from previews of Descent 1's own textures.
constexpr float ORGANIC_DEPTH = 25, METAL_DEPTH = 11, METAL_SHINE = 1;
// Metal finishes: polished (doors) shines 2.5 times as much, tighter, and
// reflects the room; plated (most panels) as METAL_SHINE; rough (grates,
// girders) half as much, broader.
constexpr float POLISHED_SHINE = 2.5f, POLISHED_EXPONENT = 48, POLISHED_SHEEN = 0.35f;
constexpr float PLATED_EXPONENT = 28;
constexpr float ROUGH_SHINE = 0.5f, ROUGH_EXPONENT = 12;
// Robots' hulls (build 114): shine 1.6 times plated metal's from moving
// lights, a little broader, and a highlight from the level's light of up to
// half its light there (HULL_HIGHLIGHT, at shine 1).
constexpr float HULL_SHINE = 1.6f, HULL_EXPONENT = 20, HULL_HIGHLIGHT = 0.5f;
// Lava: the crust raised a little over the molten channels, which shine wet
// (from moving lights, and a sheen from the lava's own light that changes
// as you move).
constexpr float LAVA_DEPTH = 22, LAVA_SHINE = 0.8f, LAVA_EXPONENT = 20, LAVA_SHEEN = 0.2f;

// Where the level's light comes from, at the wall about to be drawn, in the
// eye's space. Descent stores only brightness at a wall's corners, so: from
// the side where the corners are brighter (by how much), and a little from
// the level's "up" (as light panels are mostly overhead), else straight on.
// False if the wall's corners can't be read.
bool static_light_direction(const State &s, GLint first, GLsizei count, GLfloat out[3])
{
	const auto &va = s.vertex, &ca = s.color;
	if (va.type != GL_FLOAT || va.size < 3 || count < 3)
		return false;
	const bool lights = ca.enabled && ca.pointer && ca.type == GL_FLOAT && ca.size >= 3;
	const GLsizei vstride = va.stride ? va.stride : va.size * static_cast<GLsizei>(sizeof(GLfloat));
	const GLsizei cstride = ca.stride ? ca.stride : ca.size * static_cast<GLsizei>(sizeof(GLfloat));
	const Mat4 &m = s.modelview.back();
	constexpr int MOST = 32;
	const int n = std::min<int>(count, MOST);
	float p[MOST][3], l[MOST];
	for (int i = 0; i < n; ++i)
	{
		const auto *v = reinterpret_cast<const GLfloat *>(static_cast<const unsigned char *>(va.pointer) + static_cast<size_t>(first + i) * vstride);
		for (int r = 0; r < 3; ++r)
			p[i][r] = m[r] * v[0] + m[4 + r] * v[1] + m[8 + r] * v[2] + m[12 + r];
		p[i][0] *= s.haze_scale[0];
		p[i][1] *= s.haze_scale[1];
		if (lights)
		{
			const auto *c = reinterpret_cast<const GLfloat *>(static_cast<const unsigned char *>(ca.pointer) + static_cast<size_t>(first + i) * cstride);
			l[i] = (c[0] + c[1] + c[2]) / 3;
		}
		else
			l[i] = 1;
	}
	const auto sub = [](const float *a, const float *b, float *o) { for (int r = 0; r < 3; ++r) o[r] = a[r] - b[r]; };
	const auto cross = [](const float *a, const float *b, float *o) {
		o[0] = a[1] * b[2] - a[2] * b[1];
		o[1] = a[2] * b[0] - a[0] * b[2];
		o[2] = a[0] * b[1] - a[1] * b[0];
	};
	const auto dot = [](const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
	// The wall's normal and the light's gradient across it, over the fan's
	// triangles weighted by area.
	float normal[3] = {0, 0, 0}, grad[3] = {0, 0, 0}, area = 0, sum = 0;
	for (int i = 1; i + 1 < n; ++i)
	{
		float e1[3], e2[3], t[3];
		sub(p[i], p[0], e1);
		sub(p[i + 1], p[0], e2);
		cross(e1, e2, t);
		const float t2 = dot(t, t);
		if (t2 < 1e-12f)
			continue;
		float a[3], b[3];
		cross(e2, t, a);
		cross(t, e1, b);
		const float w = std::sqrt(t2);	// twice the area
		for (int r = 0; r < 3; ++r)
		{
			normal[r] += t[r];
			grad[r] += ((l[i] - l[0]) * a[r] + (l[i + 1] - l[0]) * b[r]) / t2 * w;
		}
		area += w;
	}
	const float nn = std::sqrt(dot(normal, normal));
	if (nn <= 0 || area <= 0)
		return false;
	for (int r = 0; r < 3; ++r)
	{
		normal[r] /= nn;
		grad[r] /= area;
	}
	if (dot(normal, p[0]) > 0)
		for (auto &x : normal)
			x = -x;
	for (int i = 0; i < n; ++i)
		sum += l[i];
	const float average = std::max(sum / n, 0.05f);
	// Light changing by its own amount over 8 units tilts it 45 degrees.
	float tilt[3];
	float g = 0;
	for (int r = 0; r < 3; ++r)
	{
		tilt[r] = grad[r] * 8 / average;
		g += tilt[r] * tilt[r];
	}
	if (g > 4)
		for (auto &x : tilt)
			x *= 2 / std::sqrt(g);
	const float *up = s.world_up.data();
	const float along = dot(up, normal);
	float d[3], dd = 0;
	for (int r = 0; r < 3; ++r)
	{
		d[r] = normal[r] + tilt[r] + 0.6f * (up[r] - normal[r] * along);
		dd += d[r] * d[r];
	}
	dd = std::sqrt(dd);
	if (dd <= 0)
		return false;
	for (int r = 0; r < 3; ++r)
		out[r] = d[r] / dd;
	return true;
}

// Bump mapping for the draw about to be made, if it is a wall whose texture is
// tagged and has its relief map: binds the map and sets the program. Returns
// whether it did.
bool apply_bump(State &s, GLint first, GLsizei count)
{
	if (s.classic)
		return false;
	if (s.pixel_most <= 0 || (s.bump_strength <= 0 && s.shine_strength <= 0))
		return false;
	const auto m = s.material.find(s.bound_texture);
	if (m == s.material.end())
		return false;
	const auto r = s.relief.find(s.bound_texture);
	if (r == s.relief.end())
		return false;
	GLfloat dir[3];
	if (!static_light_direction(s, first, count, dir))
		return false;
	const int kind = m->second & DQGL_MATERIAL_KIND;
	const bool metal = kind == DQGL_MATERIAL_METAL;
	const bool lava = m->second & DQGL_MATERIAL_LAVA;
	// Metal's finish: shine, its tightness, and sheen.
	const bool polished = m->second & DQGL_MATERIAL_POLISHED, rough = m->second & DQGL_MATERIAL_ROUGH;
	const bool hull = metal && (m->second & DQGL_MATERIAL_HULL);
	const GLfloat finish_shine = hull ? HULL_SHINE : polished ? POLISHED_SHINE : rough ? ROUGH_SHINE : 1.0f;
	GLfloat finish[3] = {
		hull ? HULL_EXPONENT : polished ? POLISHED_EXPONENT : rough ? ROUGH_EXPONENT : PLATED_EXPONENT,
		metal && polished ? POLISHED_SHEEN * s.shine_strength : 0.0f,
		hull ? HULL_HIGHLIGHT * s.shine_strength : 0.0f,
	};
	GLfloat params[4] = {
		(metal ? METAL_DEPTH : ORGANIC_DEPTH) * s.bump_strength,
		(m->second & DQGL_MATERIAL_INVERT) ? -1.0f : 1.0f,
		metal ? METAL_SHINE * finish_shine * s.shine_strength : 0.0f,
		metal && !(m->second & DQGL_MATERIAL_UNPAINTED) ? (m->second & (DQGL_MATERIAL_SIGN | DQGL_MATERIAL_HULL) ? SIGN_PAINT_FLAT : 1.0f) : 0.0f,
	};
	if (lava)
	{
		finish[0] = LAVA_EXPONENT;
		finish[1] = LAVA_SHEEN * s.shine_strength;
		params[0] = LAVA_DEPTH * s.bump_strength;
		params[1] = -1;	// the pale molten parts are deep
		params[2] = LAVA_SHINE * s.shine_strength;
		params[3] = -1;
	}
	glUniform3fv(s.u_finish, 1, finish);
	glUniform3fv(s.u_worldup, 1, s.world_up.data());
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, r->second);
	glActiveTexture(GL_TEXTURE0);
	glUniform1i(s.u_relief, 1);
	glUniform4fv(s.u_bumpparams, 1, params);
	glUniform3fv(s.u_staticdir, 1, dir);
	glUniform2fv(s.u_detail, 1, s.detail_distance);
	return true;
}

// Whether no fragment of this draw can fail the alpha test, so that the
// program without it draws it the same: no test, or one passed by at least
// (or more than) the reference, with the least alpha a fragment can have
// above it: the colour's (each vertex's, or the current one), times the
// texture's unless decal (1 for a texture with no see-through texel; any
// other, or one whose alpha is shaped by dqgl, isn't known). Replace takes
// the texture's alone.
bool opaque_draw(const State &s, bool textured, GLint first, GLsizei count)
{
	if (!s.alpha_test || s.alpha_func == GL_ALWAYS)
		return true;
	if (s.alpha_func != GL_GEQUAL && s.alpha_func != GL_GREATER)
		return false;
	float least = 1;
	if (s.color.enabled && s.color.pointer)
	{
		if (s.color.size == 4 && (s.color.type == GL_FLOAT || s.color.type == GL_UNSIGNED_BYTE))
		{
			const bool bytes = s.color.type == GL_UNSIGNED_BYTE;
			const GLsizei stride = s.color.stride ? s.color.stride : 4 * (bytes ? 1 : static_cast<GLsizei>(sizeof(GLfloat)));
			const auto *base = static_cast<const unsigned char *>(s.color.pointer);
			for (GLint i = first; i < first + count; ++i)
			{
				const unsigned char *v = base + static_cast<std::ptrdiff_t>(i) * stride;
				float a;
				if (bytes)
					a = v[3] / 255.0f;
				else
					std::memcpy(&a, v + 3 * sizeof(GLfloat), sizeof(a));
				least = std::min(least, a);
			}
		}
		else if (s.color.size != 3)
			return false;
	}
	else
		least = s.current_color[3];
	if (textured)
	{
		const int mode = texmode_code(s.tex_env_mode);
		if (mode != 3)
		{
			// dqgl's own shaping of the texture's alpha (sprites, their
			// volume and feathering, the planet's disc, another frame
			// blended in): not known.
			const bool shaped = s.sprite != DQGL_SPRITE_NONE || s.volume > 0 || s.feather > 0 || s.disc[2] > 0 ||
				(s.next_frame && s.next_progress > 0);
			if (shaped || !s.opaque.count(s.bound_texture))
				return false;
			if (mode == 2)
				least = 1;
		}
	}
	return s.alpha_func == GL_GEQUAL ? least >= s.alpha_ref : least > s.alpha_ref;
}

// The program to draw with (0 the full one, 1 the one without the alpha
// test). Each program keeps its own uniforms, so what the program in use
// was last given of those uploaded only when they change is swapped with
// what the other was.
void use_program(State &s, int which)
{
	glUseProgram(which ? s.program_opaque : s.program);
	if (which == s.program_used)
		return;
	if (s.program_used >= 0)
	{
		State::Applied mine{s.frames_applied, s.volume_applied, s.feather_applied, s.disc_applied, s.bump_applied, s.seams_applied,
			s.soft_applied, s.corners_applied, s.edges_applied, s.pixel_lights_applied, s.surface_applied, s.pull_applied,
			s.colour_most_applied};
		std::swap(mine, s.applied_other);
		s.frames_applied = mine.frames;
		s.volume_applied = mine.volume;
		s.feather_applied = mine.feather;
		s.disc_applied = mine.disc;
		s.bump_applied = mine.bump;
		s.seams_applied = mine.seams;
		s.soft_applied = mine.soft;
		s.corners_applied = mine.corners;
		s.edges_applied = mine.edges;
		s.pixel_lights_applied = mine.pixel_lights;
		s.surface_applied = mine.surface;
		s.pull_applied = mine.pull;
		s.colour_most_applied = mine.colour_most;
	}
	s.program_used = which;
}

}

extern "C" {

void dqgl_DrawArrays(GLenum mode, GLint first, GLsizei count)
{
	auto &s = state();
	if (!s.vertex.enabled || !s.vertex.pointer || count <= 0)
		return;
	ensure_program();

	const bool textured = s.texture_2d && s.texcoord.enabled && s.texcoord.pointer;
	// Without the alpha test where it can't fail (walls, mostly): the GPU
	// can then skip pixels already hidden before shading them.
	const bool no_test = !s.clip_on && s.program_opaque && !(s.probe & DQGL_PROBE_ALPHA_TEST) && opaque_draw(s, textured, first, count);
	use_program(s, no_test ? 1 : 0);
	glUniform1i(s.u_clip, s.clip_on ? 1 : 0);
	if (s.clip_on)
		glUniform4fv(s.u_clipplane, 1, s.clip_plane.data());
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindVertexArray(0);

	bind_array(ATTR_POS, s.vertex);
	if (s.color.enabled && s.color.pointer)
		bind_array(ATTR_COLOR, s.color);
	else
	{
		glDisableVertexAttribArray(ATTR_COLOR);
		glVertexAttrib4f(ATTR_COLOR, s.current_color[0], s.current_color[1], s.current_color[2], s.current_color[3]);
	}
	if (textured)
		bind_array(ATTR_TEX, s.texcoord);
	else
	{
		glDisableVertexAttribArray(ATTR_TEX);
		glVertexAttrib4f(ATTR_TEX, 0, 0, 0, 1);
	}

	const Mat4 mvp = multiply(s.projection.back(), s.modelview.back());
	glUniformMatrix4fv(s.u_mvp, 1, GL_FALSE, mvp.data());
	glUniformMatrix4fv(s.u_texmat, 1, GL_FALSE, s.texture.back().data());
	glUniform1f(s.u_pointsize, s.point_size);
	glUniform1i(s.u_tex, 0);
	glUniform1i(s.u_texmode, textured ? texmode_code(s.tex_env_mode) : 0);
	glUniform1i(s.u_alphafunc, s.alpha_test ? static_cast<GLint>(s.alpha_func - GL_NEVER) : 7);
	glUniform1f(s.u_alpharef, s.alpha_ref);
	glUniform1i(s.u_probe, s.probe & DQGL_PROBE_LIGHT_LOOP);
	const int lights = s.pixel_most > 0 && !(s.probe & DQGL_PROBE_LIGHTS) ? choose_pixel_lights(s, first, count) : 0;
	const bool bump = !(s.probe & DQGL_PROBE_BUMP) && apply_bump(s, first, count);
	if (bump || s.bump_applied)
	{
		glUniform1i(s.u_bump, bump ? 1 : 0);
		s.bump_applied = bump;
	}
	if (bump && !lights)
		glUniform1f(s.u_plightmost, s.pixel_most);
	// Corner shading: walls only (pixel lighting on), not ones that give off
	// light.
	const int corners = s.pixel_most > 0 && s.corner_strength > 0 && s.emissive <= 0 && !(s.probe & DQGL_PROBE_CORNERS)
		? static_cast<int>(s.corner_planes.size() / 4) : 0;
	if (corners)
	{
		const GLfloat params[2] = {std::min(CORNER_DARKEST * s.corner_strength, 0.9f), CORNER_REACH};
		glUniform4fv(s.u_cornerplanes, corners, s.corner_planes.data());
		glUniform2fv(s.u_cornerparams, 1, params);
	}
	if (corners || s.corners_applied != 0)
	{
		glUniform1i(s.u_corners, corners);
		s.corners_applied = corners;
	}
	// Softened edges: textured walls (not in Descent's own look), each other
	// wall's light at both ends of the edge (its colour, the shader's until
	// build 69, isn't used: each keeps its own texture). (Models: colours
	// below -1.5, interp.cpp; one light, the same all along.)
	const bool model_edges = s.edge_coloured && s.edge_colours[0] < -1.5f;
	const int edges = !s.classic && textured && !(s.probe & (model_edges ? DQGL_PROBE_MODEL_EDGES : DQGL_PROBE_EDGES))
		? static_cast<int>(s.edge_planes.size() / 4) : 0;
	if (edges)
	{
		GLfloat lights[8];
		for (int i = 0; i < edges; ++i)
		{
			lights[i * 2] = s.edge_lights[i];
			lights[i * 2 + 1] = s.edge_end_lights[i];
		}
		glUniform4fv(s.u_edgeplanes, edges, s.edge_planes.data());
		glUniform2fv(s.u_edgelights, edges, lights);
		glUniform4fv(s.u_edgelines, edges, s.edge_lines.data());
		glUniform1f(s.u_edgereach, s.edge_reach);
		glUniform3fv(s.u_edgetint, 1, s.edge_tint.data());
	}
	if (edges || s.edges_applied != 0)
	{
		glUniform1i(s.u_edges, edges);
		s.edges_applied = edges;
	}
	// Sprite volume needs the eye-space position too.
	const bool shaping = !(s.probe & DQGL_PROBE_SHAPED);
	const bool volume = shaping && s.volume > 0 && !s.classic && textured && s.heights.count(s.bound_texture);
	const bool feather = shaping && s.feather > 0 && !s.classic && textured && s.heights.count(s.bound_texture);
	const int soft = s.classic ? 0 : static_cast<int>(s.soft_planes.size() / 4);
	// Seams: only on the texture they were worked out for (the base, not
	// an overlay drawn after it), not in Descent's own look.
	const int seams = !s.classic && textured && s.seam_texture && s.bound_texture == s.seam_texture && !(s.probe & DQGL_PROBE_SEAMS)
		? static_cast<int>(s.seam_planes.size() / 4) : 0;
	{
		auto &d = draw_stats();
		d.draws += 1;
		d.vertices += count;
		d.lit += lights > 0;
		d.no_test += no_test;
		d.walls += corners > 0 || bump || seams > 0;
		d.models += edges > 0;
		d.sprites += s.sprite != DQGL_SPRITE_NONE || (textured && s.next_frame);
		d.shaped += volume || feather;
	}
	const bool exit_haze = s.exit_haze && !s.exit_haze_held && !s.classic && !s.sky;	// (build 118)
	if (s.haze || lights || bump || corners || edges || volume || soft || seams || s.clip_on || exit_haze)	// (the clip plane: build 114)
	{
		glUniformMatrix4fv(s.u_modelview, 1, GL_FALSE, s.modelview.back().data());
		glUniform2fv(s.u_hazescale, 1, s.haze_scale.data());
	}
	if (lights || s.pixel_lights_applied != 0)
	{
		glUniform1i(s.u_plights, lights);
		s.pixel_lights_applied = lights;
	}
	if (s.haze && !s.sky && !(s.probe & DQGL_PROBE_HAZE))
	{
		const bool fade = s.blend && (s.blend_dst == GL_ONE || s.blend_src == GL_ZERO);
		glUniform1i(s.u_haze, fade ? 2 : 1);
		glUniform3fv(s.u_hazecolor, 1, s.haze_color.data());
		// Glowing things (shots, explosions) shine through the haze.
		constexpr GLfloat GLOW_HAZE = 0.25f;
		const GLfloat params[3] = {s.haze_params[0], s.haze_params[1], s.haze_params[2] * (s.haze_glow ? GLOW_HAZE : 1)};
		glUniform3fv(s.u_hazeparams, 1, params);
	}
	else
		glUniform1i(s.u_haze, 0);
	if (exit_haze)
	{
		const bool fade = s.blend && (s.blend_dst == GL_ONE || s.blend_src == GL_ZERO);
		glUniform1i(s.u_exithaze, fade ? 2 : 1);
		glUniform4fv(s.u_exitplane, 1, s.exit_plane.data());
		glUniform4fv(s.u_exitcentre, 1, s.exit_centre.data());
		GLfloat params[4] = {s.exit_params[0], s.exit_params[1], s.exit_params[2], s.exit_params[3]};
		if (s.haze_glow)
			params[3] *= 0.5f;	// (glows shine through it more)
		glUniform4fv(s.u_exitparams, 1, params);
		glUniform4fv(s.u_exitcolour, 1, s.exit_colour.data());
	}
	else
		glUniform1i(s.u_exithaze, 0);

	// Lights (marked more strongly than a wall can be: DQVR_EMISSIVE_LIGHT)
	// may be drawn brighter than their texture, their vertex colours up to
	// 1.25 (robots' red panels at 1.2: build 83); everything else to 1.
	const GLfloat colour_most = !s.classic && s.emissive > 1.0f ? 1.0f / WALL_EMISSIVE : 1.0f;
	if (colour_most != s.colour_most_applied)
	{
		glUniform1f(s.u_colourmost, colour_most);
		s.colour_most_applied = colour_most;
	}
	// Sprites: drawn nearer, in depth.
	// (Build 115) None while the clip plane is on (outside the mine: what
	// the ground is in front of stays hidden by it).
	const GLfloat pull = s.classic || s.clip_on ? 0.0f : s.sprite_pull;
	if (pull != s.pull_applied)
	{
		glUniform1f(s.u_pull, pull);
		s.pull_applied = pull;
	}
	if (pull > 0)
	{
		const Mat4 &p = s.projection.back();
		glUniform4f(s.u_projz, p[8], p[9], p[10], p[11]);
	}
	if (soft)
	{
		glUniform4fv(s.u_softplane, soft, s.soft_planes.data());
		glUniform1f(s.u_softness, s.softness);
		glUniform1f(s.u_pull_fs, pull);
	}
	if (soft != s.soft_applied)
	{
		glUniform1i(s.u_softplanes, soft);
		s.soft_applied = soft;
	}
	if (seams)
	{
		glUniform4fv(s.u_seamplane, seams, s.seam_planes.data());
		glUniform4fv(s.u_seammap, seams * 2, s.seam_maps.data());
		// Lava over the whole reach; others, blended keeping their contrast
		// (and their relief, which costs more), over half of it.
		glUniform1f(s.u_seamreach, s.surface == 1 ? s.seam_reach : s.seam_reach * SEAM_KEPT_REACH);
		// The texture's average colour, for a blend that keeps its contrast.
		const auto it = s.average.find(s.bound_texture);
		const GLfloat unknown[3] = {-1, -1, -1};
		glUniform3fv(s.u_texmean, 1, it != s.average.end() ? it->second.data() : unknown);
	}
	if (seams != s.seams_applied)
	{
		glUniform1i(s.u_seams, seams);
		s.seams_applied = seams;
	}
	if (s.surface != s.surface_applied)
	{
		glUniform1i(s.u_surface, s.surface);
		s.surface_applied = s.surface;
	}
	if (s.surface)
		glUniform1f(s.u_time, s.time);
	if (s.surface == 2)
		glUniform1f(s.u_surfacestrength, s.surface_strength);
	// Animation frames in between (not in Descent's own look): the next
	// frame on unit 2, the motion on unit 3. Cross-fades blend evenly all the
	// time between frames; followed motion slides all the time and hands
	// over across the middle of it. Drawn added on (ONE, ONE), colours mix
	// as they are; blended, by opacity.
	const bool frames = !s.classic && textured && s.next_frame && s.next_progress > 0 && s.next_frame != s.bound_texture &&
		!(s.probe & DQGL_PROBE_FRAMES);
	draw_stats().frames += frames;
	if (frames)
	{
		const State::FrameMotion *motion = s.next_motion ? frame_motion(s, s.bound_texture, s.next_frame) : nullptr;
		const GLfloat p = std::min(s.next_progress, 1.0f);
		const bool straight = !s.blend || s.blend_src == GL_ONE;
		const GLfloat params[4] = {
			motion ? p : 0.0f,
			motion ? smooth01(MOTION_BLEND_FROM, MOTION_BLEND_TO, p) : p,
			motion ? 1.0f : 0.0f,
			straight ? 1.0f : 0.0f,
		};
		glActiveTexture(GL_TEXTURE2);
		glBindTexture(GL_TEXTURE_2D, s.next_frame);
		if (motion)
		{
			glActiveTexture(GL_TEXTURE3);
			glBindTexture(GL_TEXTURE_2D, motion->texture);
			glUniform2f(s.u_flowscale, 1.0f / (FLOW_UNIT * motion->w), 1.0f / (FLOW_UNIT * motion->h));
		}
		glActiveTexture(GL_TEXTURE0);
		glUniform1i(s.u_nexttex, 2);
		glUniform1i(s.u_flow, 3);
		glUniform4fv(s.u_frameblend, 1, params);
		s.frames_applied = true;
	}
	else if (s.frames_applied)
	{
		glUniform4f(s.u_frameblend, 0, 0, 0, 0);
		s.frames_applied = false;
	}
	// Sprite volume and feathered edges (not in Descent's own look): the
	// heights on unit 4.
	const auto heights = volume || feather ? s.heights.find(s.bound_texture) : s.heights.end();
	if (heights != s.heights.end())
	{
		glActiveTexture(GL_TEXTURE4);
		glBindTexture(GL_TEXTURE_2D, heights->second.texture);
		glActiveTexture(GL_TEXTURE0);
		glUniform1i(s.u_height, 4);
	}
	if (volume)
	{
		glUniform4f(s.u_volume, s.volume, s.volume_sphere ? 1.0f : 0.0f,
			s.volume_sphere ? heights->second.sphere_radius : heights->second.dome_radius, 0);
		glUniform2f(s.u_eye_shift, s.eye_shift[0], s.eye_shift[1]);
		s.volume_applied = true;
	}
	else if (s.volume_applied)
	{
		glUniform4f(s.u_volume, 0, 0, 0, 0);
		s.volume_applied = false;
	}
	if (feather)
	{
		// A straight edge blurred: at x of the heights' texels inside it, the
		// blurred opacity is the normal distribution's share below x / blur.
		const auto blurred_at = [](float x) { return 0.5f * (1 + std::erf(x / (FEATHER_BLUR * std::sqrt(2.0f)))); };
		const float per_cell = heights->second.cell > 0 ? heights->second.texel / heights->second.cell : 1.0f;
		glUniform2f(s.u_feather, blurred_at(FEATHER_FROM_EDGE * per_cell), blurred_at((FEATHER_FROM_EDGE + s.feather) * per_cell));
		s.feather_applied = true;
	}
	else if (s.feather_applied)
	{
		glUniform2f(s.u_feather, 0, 0);
		s.feather_applied = false;
	}
	// A round picture's outline (not in Descent's own look).
	const bool disc = s.disc[2] > 0 && !s.classic && textured;
	if (disc)
	{
		glUniform4fv(s.u_disc, 1, s.disc.data());
		glUniform1f(s.u_discsoft, s.disc_soft);
		glUniform4fv(s.u_discglow, 1, s.disc_glow.data());
		s.disc_applied = true;
	}
	else if (s.disc_applied)
	{
		glUniform4f(s.u_disc, 0, 0, 0, 0);
		glUniform4f(s.u_discglow, 0, 0, 0, 0);
		s.disc_applied = false;
	}

	if (s.mark_emissive)
		apply_emissive_blend(s);
	// Sprites drawn nearer don't write depth: translucent, they blend over
	// what is behind them anyway, and one just behind a nearer surface that
	// is drawn after it (a door, beyond which Rebirth draws first) would
	// otherwise punch a hole through it, its whole rectangle nearer.
	const bool keep_depth = pull > 0;
	if (keep_depth)
		glDepthMask(GL_FALSE);
	// Descent's own look: the original in place of the enlarged texture.
	GLuint enlarged = 0;
	if (s.classic && textured)
		if (const auto it = s.original.find(s.bound_texture); it != s.original.end())
		{
			glBindTexture(GL_TEXTURE_2D, it->second);
			enlarged = it->first;
		}
	glDrawArrays(mode, first, count);
	if (enlarged)
		glBindTexture(GL_TEXTURE_2D, enlarged);
	if (keep_depth)
		glDepthMask(GL_TRUE);
}

void dqgl_BindTexture(GLenum target, GLuint texture)
{
	if (target == GL_TEXTURE_2D)
		state().bound_texture = texture;
	glBindTexture(target, texture);
}

void dqgl_DeleteTextures(GLsizei n, const GLuint *textures)
{
	auto &s = state();
	for (GLsizei i = 0; i < n; ++i)
	{
		s.generate_mipmap.erase(textures[i]);
		s.upscaled.erase(textures[i]);
		s.smooth_meanwhile.erase(textures[i]);
		forget_original(s, textures[i]);
		forget_frame(s, textures[i]);
		s.average.erase(textures[i]);
		s.opaque.erase(textures[i]);
		s.upload_number.erase(textures[i]);
		s.material.erase(textures[i]);
		if (const auto it = s.relief.find(textures[i]); it != s.relief.end())
		{
			glDeleteTextures(1, &it->second);
			s.relief.erase(it);
		}
		if (s.bound_texture == textures[i])
			s.bound_texture = 0;
	}
	glDeleteTextures(n, textures);
}

void dqgl_TexParameteri(GLenum target, GLenum pname, GLint param)
{
	auto &s = state();
	if (pname == GENERATE_MIPMAP)
	{
		if (param)
			s.generate_mipmap.insert(s.bound_texture);
		else
			s.generate_mipmap.erase(s.bound_texture);
		return;
	}
	if (target == GL_TEXTURE_2D && s.upscaled.count(s.bound_texture))
	{
		// An enlarged texture is always filtered smoothly, with mipmaps.
		if (pname == GL_TEXTURE_MAG_FILTER)
			param = GL_LINEAR;
		else if (pname == GL_TEXTURE_MIN_FILTER)
			param = GL_LINEAR_MIPMAP_LINEAR;
	}
	else if (target == GL_TEXTURE_2D && s.smooth_meanwhile.count(s.bound_texture) && (pname == GL_TEXTURE_MAG_FILTER || pname == GL_TEXTURE_MIN_FILTER))
		param = GL_LINEAR;
	glTexParameteri(target, pname, param);
	// The original kept for Descent's own look wraps (repeats or not) as
	// the texture does.
	if (target == GL_TEXTURE_2D && (pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T))
		if (const auto it = s.original.find(s.bound_texture); it != s.original.end())
		{
			glBindTexture(GL_TEXTURE_2D, it->second);
			glTexParameteri(GL_TEXTURE_2D, pname, param);
			glBindTexture(GL_TEXTURE_2D, s.bound_texture);
		}
}

void dqgl_TexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels)
{
	auto &s = state();
	const auto started = std::chrono::steady_clock::now();
	struct Timed
	{
		std::chrono::steady_clock::time_point from;
		~Timed() { draw_stats().upload_ms += ms_since(from); draw_stats().uploads += 1; }
	} timed{started};
	if (target == GL_TEXTURE_2D && level == 0)
	{
		s.upload_number[s.bound_texture] = ++s.uploads;
		++s.images_uploaded;
		// Whether it has no see-through texel (opaque_draw).
		s.opaque.erase(s.bound_texture);
		if (pixels && type == GL_UNSIGNED_BYTE && width > 0 && height > 0 &&
			(format == GL_RGB || format == GL_LUMINANCE ||
				(format == GL_RGBA && all_opaque(static_cast<const unsigned char *>(pixels), static_cast<long>(width) * height))))
			s.opaque.insert(s.bound_texture);
		// Its average colour (weighted by opacity), for seams blended across
		// (their contrast kept).
		s.average.erase(s.bound_texture);
		if (pixels && type == GL_UNSIGNED_BYTE && (format == GL_RGBA || format == GL_RGB) && width > 0 && height > 0 &&
			width <= 256 && height <= 256)
		{
			const int channels = format == GL_RGBA ? 4 : 3;
			const auto *p = static_cast<const unsigned char *>(pixels);
			double sum[3] = {0, 0, 0}, weight = 0;
			for (long i = 0, n = static_cast<long>(width) * height; i < n; ++i, p += channels)
			{
				const double a = channels == 4 ? p[3] / 255.0 : 1.0;
				for (int k = 0; k < 3; ++k)
					sum[k] += a * p[k];
				weight += a;
			}
			if (weight > 0)
				s.average[s.bound_texture] = {static_cast<GLfloat>(sum[0] / weight / 255), static_cast<GLfloat>(sum[1] / weight / 255),
					static_cast<GLfloat>(sum[2] / weight / 255)};
		}
		// A new image: its old relief map no longer fits (a new one follows).
		if (const auto it = s.relief.find(s.bound_texture); it != s.relief.end())
		{
			glDeleteTextures(1, &it->second);
			s.relief.erase(it);
		}
		// Nor its old motions to and from other frames. An animation frame
		// whose motion is to be followed keeps its pixels.
		forget_frame(s, s.bound_texture);
		if (s.keep_frames && pixels && type == GL_UNSIGNED_BYTE && (format == GL_RGBA || format == GL_RGB) &&
			width > 0 && height > 0 && width <= FLOW_MAX_SIZE && height <= FLOW_MAX_SIZE)
		{
			auto &kept = s.kept_frames[s.bound_texture];
			kept.w = width;
			kept.h = height;
			kept.rgba = to_rgba(pixels, width, height, format);
		}
		// A sprite or an animation's frame: its heights, for volume and
		// feathering.
		if ((s.keep_frames || (s.sprite != DQGL_SPRITE_NONE && s.sprite != DQGL_SPRITE_VEIL)) && pixels && type == GL_UNSIGNED_BYTE &&
			(format == GL_RGBA || format == GL_RGB) && width > 0 && height > 0 && width <= 256 && height <= 256)
		{
			const auto map = make_heights(to_rgba(pixels, width, height, format).data(), width, height);
			State::Heights hs;
			hs.dome_radius = map.dome_radius;
			hs.sphere_radius = map.sphere_radius;
			hs.texel = map.texel;
			hs.cell = map.cell;
			glGenTextures(1, &hs.texture);
			glBindTexture(GL_TEXTURE_2D, hs.texture);
			GLint alignment = 4;
			glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, map.w, map.h, 0, GL_RGB, GL_UNSIGNED_BYTE, map.rgb.data());
			glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glBindTexture(GL_TEXTURE_2D, s.bound_texture);
			s.heights[s.bound_texture] = hs;
		}
	}
	const bool sprite = s.sprite != DQGL_SPRITE_NONE && s.sprite != DQGL_SPRITE_VEIL;
	const bool picture = s.picture && !sprite;
	const int most = sprite ? SPRITE_UPSCALE_MAX_SIZE : UPSCALE_MAX_SIZE;
	// 2D art for the menus' panel (build 72): a font's glyphs, or a picture
	// blitted flat while the menus' image is drawn (both marked by Rebirth:
	// font.cpp, ogl.cpp's 2D blit). Only what is marked: the level's own
	// textures are loaded while the menus' image is bound too (as a level
	// starts), and must take the world's path below. HUD gauges, blitted in
	// flight, aren't drawn into the menus' image. Enlarged in the
	// background, whatever texture_upscale (it is the menus' sharpness, not
	// the world's cost); the original, smoothly filtered, meanwhile. Not
	// kept for Descent's own look: the menus and the HUD's text are the
	// same in both looks.
	{
		const int flat = s.flat_art == DQGL_FLAT_GLYPHS ? DQGL_FLAT_GLYPHS
			: s.flat_art == DQGL_FLAT_PICTURE && s.flat_target && !sprite && !picture ? DQGL_FLAT_PICTURE : DQGL_FLAT_NONE;
		if (flat != DQGL_FLAT_NONE && target == GL_TEXTURE_2D && level == 0 && pixels && (format == GL_RGBA || format == GL_RGB) &&
			type == GL_UNSIGNED_BYTE && width >= 8 && height >= 8)
		{
			// (Build 143) "Original": as it is, as the plain upload at the
			// end of this function (not the world's enlargement below).
			// (Build 145) Pictures and glyphs each as set.
			if (s.flat_plain & (flat == DQGL_FLAT_GLYPHS ? 2 : 1))
			{
				s.upscaled.erase(s.bound_texture);
				s.smooth_meanwhile.erase(s.bound_texture);
				forget_original(s, s.bound_texture);
				glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
				if (s.generate_mipmap.count(s.bound_texture))
					glGenerateMipmap(GL_TEXTURE_2D);
				return;
			}
			// Glyphs (about 3x on the panel) four times, unless the sheet is
			// large; pictures twice from 512 texels across (Rebirth's hires
			// 640x480 ones, about 2x on the panel), else four times.
			int f = flat == DQGL_FLAT_GLYPHS ? (static_cast<long>(width) * height <= 512L * 512 ? 4 : 2) : (std::max(width, height) >= 512 ? 2 : 4);
			while (f > 1 && (width * f > FLAT_ART_MAX_SIZE || height * f > FLAT_ART_MAX_SIZE))
				f /= 2;
			// (Build 100) A picture enlarged lately, loaded again: at once.
			uint64_t key = 0;
			std::vector<unsigned char> rgba;
			if (f > 1 && flat == DQGL_FLAT_PICTURE)
			{
				rgba = to_rgba(pixels, width, height, format);
				key = 1469598103934665603ULL ^ (static_cast<uint64_t>(width) << 32 | static_cast<uint32_t>(height));
				for (const unsigned char c : rgba)
					key = (key ^ c) * 1099511628211ULL;
				for (auto it = s.flat_pictures.begin(); it != s.flat_pictures.end(); ++it)
					if (it->key == key && it->w == width && it->h == height && it->f == f)
					{
						State::FlatPicture again = std::move(*it);
						s.flat_pictures.erase(it);
						forget_original(s, s.bound_texture);
						s.upscaled.erase(s.bound_texture);
						upload_enlarged(s, s.bound_texture, width, height, f, again.big, false, false);
						s.flat_pictures.push_back(std::move(again));
						return;
					}
			}
			if (f > 1)
			{
				forget_original(s, s.bound_texture);
				UpscaleJob job;
				job.flat_key = key;
				job.texture = s.bound_texture;
				job.upload = s.uploads;
				job.w = width;
				job.h = height;
				job.f = f;
				job.flat = flat;
				job.want_relief = false;
				job.pixels = rgba.empty() ? to_rgba(pixels, width, height, format) : std::move(rgba);
				s.flat_pending[s.bound_texture] = s.uploads;
				upscale_later(std::move(job));
				s.upscaled.erase(s.bound_texture);
				s.smooth_meanwhile.insert(s.bound_texture);
				glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				return;
			}
		}
	}
	bool kept = false;	// its original kept for Descent's own look
	if (target == GL_TEXTURE_2D && level == 0 && s.texture_upscale > 1 && pixels && (format == GL_RGBA || format == GL_RGB) &&
		type == GL_UNSIGNED_BYTE && width <= most && height <= most && width >= 4 && height >= 4 &&
		width % 4 == 0)
	{
		// Both RGB and RGBA textures are enlarged, and uploaded as RGBA. The
		// largest sprites (padded to 256) twice, the rest by the setting.
		const bool largest = width > 2 * UPSCALE_MAX_SIZE || height > 2 * UPSCALE_MAX_SIZE;
		const int f = largest ? std::min(s.texture_upscale, 2) : s.texture_upscale;
		const bool want_relief = !sprite && (s.bump_strength > 0 || s.shine_strength > 0);
		keep_original(s, internalformat, width, height, format, type, pixels);
		kept = true;
		if (s.mark_emissive || sprite || picture)
		{
			// Loaded in the middle of drawing the world, or a sprite (dozens
			// of large frames at a level's start), or a picture to remaster:
			// enlarged in the background (below, the original is uploaded
			// for now).
			UpscaleJob job;
			job.texture = s.bound_texture;
			job.upload = s.uploads;
			job.w = width;
			job.h = height;
			job.f = picture ? PICTURE_SCALE : f;
			job.picture = picture;
			job.pixels = to_rgba(pixels, width, height, format);
			if (s.seamless && !sprite && !s.keep_frames)
				make_seamless(job.pixels, width, height);
			job.want_relief = want_relief && !picture;
			job.sprite = sprite;
			job.soft = s.sprite == DQGL_SPRITE_SOFT;
			job.glow = s.sprite == DQGL_SPRITE_GLOW || s.sprite == DQGL_SPRITE_RING;
			job.keep_white = s.sprite == DQGL_SPRITE_RING;
			job.feather = s.sprite == DQGL_SPRITE ? 1 : s.sprite == DQGL_SPRITE_MISTY ? 2 : 0;
			job.smooth = s.model_textures;
			job.own_edges = s.keep_frames;
			upscale_later(std::move(job));
			if (sprite || picture)
			{
				// The original for now (below), filtered smoothly.
				s.upscaled.erase(s.bound_texture);
				s.smooth_meanwhile.insert(s.bound_texture);
				glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
				if (s.generate_mipmap.count(s.bound_texture))
					glGenerateMipmap(GL_TEXTURE_2D);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				return;
			}
		}
		else
		{
			bool crisp = false;
			auto rgba = to_rgba(pixels, width, height, format);
			if (s.seamless && !s.keep_frames)
				make_seamless(rgba, width, height);
			// An animation's frame (kept for its motion) doesn't tile.
			auto big = (s.keep_frames ? upscale_rgba_edged : upscale_rgba)(rgba.data(), width, height, f, &crisp, false, false, false, 0, false, s.model_textures);
			upload_enlarged(s, s.bound_texture, width, height, f, big, crisp, false);
			// Its relief map is made in the background.
			if (!want_relief)
				return;
			UpscaleJob job;
			job.texture = s.bound_texture;
			job.upload = s.uploads;
			job.w = width;
			job.h = height;
			job.f = f;
			job.pixels = std::move(big);
			job.enlarged = true;
			upscale_later(std::move(job));
			return;
		}
	}
	s.upscaled.erase(s.bound_texture);
	if (target == GL_TEXTURE_2D && level == 0)
	{
		s.smooth_meanwhile.erase(s.bound_texture);
		if (!kept)
			forget_original(s, s.bound_texture);	// not enlarged: it is its own original
	}
	glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
	if (target == GL_TEXTURE_2D && level == 0 && s.generate_mipmap.count(s.bound_texture))
		glGenerateMipmap(GL_TEXTURE_2D);
}

void dqgl_upload_upscaled_within(int most, float ms);

void dqgl_upload_upscaled(int most)
{
	dqgl_upload_upscaled_within(most, 1e6f);
}

// As dqgl_upload_upscaled, and also stopping once `ms` milliseconds have gone
// on it this frame (build 92; at least one is always put in place). Until
// then up to 8 a frame went in whatever they took: in build 91 the frames
// that put a burst of new robots' and explosions' textures in place were
// among those that missed their time. Spread over more frames, each texture
// still swaps from its original to its enlarged self a few frames later at
// most: nothing to see.
// (Build 104) How many menu pictures and glyph sheets are still being
// enlarged (those deleted or loaded again since left out).
int dqgl_flat_pending(void)
{
	State &s = state();
	for (auto it = s.flat_pending.begin(); it != s.flat_pending.end();)
	{
		const auto now = s.upload_number.find(it->first);
		if (now == s.upload_number.end() || now->second != it->second)
			it = s.flat_pending.erase(it);
		else
			++it;
	}
	return static_cast<int>(s.flat_pending.size());
}

void dqgl_upload_upscaled_within(int most, float ms)
{
	auto &s = state();
	Upscaler &u = upscaler();
	const auto started = std::chrono::steady_clock::now();
	// At most `most` textures of 256x256 (the walls' enlarged size), or
	// their worth in texels: a 512x512 sprite frame counts as four. Taken
	// one at a time, so that the time can be watched.
	long budget = static_cast<long>(most) * 256 * 256;
	std::vector<UpscaleJob> ready;
	struct Count
	{
		State &s;
		const std::vector<UpscaleJob> &ready;
		~Count() { s.images_uploaded += static_cast<uint32_t>(ready.size()); }
	} count{s, ready};
	const auto take = [&]() {
		std::lock_guard<std::mutex> lock(u.mutex);
		if (u.done.empty() || budget <= 0)
			return false;
		const UpscaleJob &job = u.done.front();
		budget -= job.enlarged || job.motion ? 64L * 64 : std::max(static_cast<long>(job.w) * job.f * job.h * job.f, 64L * 64);
		ready.push_back(std::move(u.done.front()));
		u.done.pop_front();
		return true;
	};
	if (!take())
		return;
	GLint active = 0, bound = 0, alignment = 4;
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	for (size_t at = 0;; ++at)
	{
		// The next one, while there is time left this frame.
		if (at >= ready.size() && (ms_since(started) >= ms || !take()))
			break;
		const UpscaleJob job = std::move(ready[at]);	// (moved out: `ready` grows as more are taken)
		if (job.motion)
			s.frame_motion_pending.erase(frame_pair(job.texture, job.next));
		// (Build 100) A menu picture enlarged: kept for when it loads again,
		// whether or not its texture is still there.
		if (job.flat == DQGL_FLAT_PICTURE && job.flat_key)
		{
			s.flat_pictures.erase(std::remove_if(s.flat_pictures.begin(), s.flat_pictures.end(),
				[&](const State::FlatPicture &p) { return p.key == job.flat_key; }), s.flat_pictures.end());
			s.flat_pictures.push_back({job.flat_key, job.w, job.h, job.f, job.pixels});
			while (s.flat_pictures.size() > FLAT_PICTURES_KEPT)
				s.flat_pictures.pop_front();
		}
		if (job.flat != DQGL_FLAT_NONE)
			if (const auto pending = s.flat_pending.find(job.texture); pending != s.flat_pending.end() && pending->second == job.upload)
				s.flat_pending.erase(pending);
		// Skipped if the texture has been deleted or loaded again since.
		const auto it = s.upload_number.find(job.texture);
		if (it == s.upload_number.end() || it->second != job.upload)
			continue;
		if (job.motion)
		{
			const auto next = s.upload_number.find(job.next);
			if (next == s.upload_number.end() || next->second != job.next_upload)
				continue;
			State::FrameMotion m;
			m.w = job.w;
			m.h = job.h;
			glGenTextures(1, &m.texture);
			glBindTexture(GL_TEXTURE_2D, m.texture);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, job.w, job.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, job.pixels.data());
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			s.frame_motion[frame_pair(job.texture, job.next)] = m;
			if (++s.frame_motion_count == 1 || s.frame_motion_count % 50 == 0)
				LOGI("dqgl: motion worked out between %d pairs of animation frames so far", s.frame_motion_count);
			continue;
		}
		if (!job.enlarged)
		{
			glBindTexture(GL_TEXTURE_2D, job.texture);
			upload_enlarged(s, job.texture, job.w, job.h, job.f, job.pixels, job.crisp, true);
		}
		if (!job.relief.empty())
		{
			GLuint &relief = s.relief[job.texture];
			if (!relief)
				glGenTextures(1, &relief);
			glBindTexture(GL_TEXTURE_2D, relief);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, job.rw, job.rh, 0, GL_RGBA, GL_UNSIGNED_BYTE, job.relief.data());
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
			if (++s.relief_count == 1 || s.relief_count % 100 == 0)
				LOGI("dqgl: %d relief maps made so far", s.relief_count);
		}
	}
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(bound));
	glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
	glActiveTexture(static_cast<GLenum>(active));
}

}
