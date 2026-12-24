// Descent Quest: light particles, for depth in VR.
//
// Descent's explosions, shots and glowing surfaces are flat pictures. In VR a
// few real points of light around them, each at its own depth, make them
// read as things in the room:
//   - sparks: thrown out of explosions and off walls where shots hit, white
//     hot, cooling through the explosion's colour to dull red as they slow;
//     off a wall they fly away from it;
//   - for the billowing fireballs (robots hit and destroyed, missiles'
//     blasts), slower burning cinders instead; where a robot is destroyed
//     or a missile goes off, a little dark soot as the fireball burns down;
//   - embers: popping up off lava, now and then, a few at a time;
//   - trails: a faint red glow behind missiles, from their lit tails.
// Rebirth calls in where these happen (fireball.cpp, render.cpp,
// object.cpp) with world positions; once a frame dqvr_fx_frame moves them,
// and at the end of each eye's world, dqvr_fx_draw draws them, through
// dqgl like the rest of the world: each a soft dot, or a streak along its
// motion, added to the view and glowing (dqgl's sprite mark); soot is a
// soft, mottled puff, blended over what is behind it (a veil, which leaves
// the glow alone). All behind walls where they should be. Setting:
// particles (0 off, 1 as designed, up to 2).
#include "dqvr.h"

#include <EGL/egl.h>

#include "../compat/GLES/gl.h"	// Rebirth's OpenGL ES 1 calls, emulated by dqgl

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

extern "C" {
void dqgl_set_sprite(int mode, GLfloat pull);
void dqgl_set_haze_glow(int on);
void dqgl_set_emissive(GLfloat strength);
void dqgl_set_exit_haze(int on, const GLfloat plane[4], const GLfloat centre[4], const GLfloat params[4], const GLfloat colour[4]);
void dqgl_hold_exit_haze(int hold);
void dqgl_set_soft_planes(int count, const GLfloat *planes, GLfloat softness);
}

namespace {

constexpr int DQGL_SPRITE = 1, DQGL_SPRITE_VEIL = 3;	// dqgl's sprite modes

enum class Kind : uint8_t
{
	spark,
	cinder,
	smoke,
	ember,
	trail,
};

struct Particle
{
	float p[3], v[3];
	float age, life;	// age < 0: not yet started
	float size;	// half the width, world units
	float grow;	// smoke: how much it swells (1: to twice its size)
	float angle;	// a dot's turn, so smoke puffs differ
	float seed;	// 0..1, for flicker
	float color[3];	// sparks and cinders: the explosion's colour; trails: the shot's
	Kind kind;
	int segment;	// the part of the mine it is in (-1: not followed)
};

constexpr size_t MAX_PARTICLES = 1400;
constexpr size_t MAX_EMBERS = 160;	// of those, at most
constexpr float SPARK_DRAG = 3.2f, CINDER_DRAG = 1.4f, SMOKE_DRAG = 1.0f;	// per second
constexpr float SPARK_STREAK = 0.035f, CINDER_STREAK = 0.02f;	// seconds of motion a streak shows
constexpr float SPARKS = 0.88f, SPARK_ALPHA = 0.95f;	// a little subtler than first designed
constexpr float EMBER_POPS = 0.0045f;	// per square unit of lava in view, per second (1.9 embers each, on average)
constexpr float TRAIL_RATE = 240.0f, TRAIL_ALPHA = 0.6f;	// dots a second behind a missile, and how strong where it leaves it
constexpr float TRAIL_LENGTH = 7.5f, TRAIL_WIDTH = 0.8f;	// units (about 2 m); of the missile's half width
constexpr float SMOKE_ALPHA = 0.40f;	// soot: faint
constexpr float NEAREST = 0.6f;	// closer than this to the eye, a particle is skipped

std::vector<Particle> particles;
size_t embers = 0;
float frame_seconds = 1 / 90.0f;
float clock_seconds = 0;	// for flicker

// Halos (dqvr_fx_halo): soft glows round things that give off light (a
// flare), given each frame while they are drawn (by key: one thing drawn in
// both halves of the split look has one), cleared at the next.
struct Halo
{
	int key;
	float p[3], q[3];	// its ends (the same for a round one)
	float size;	// half the width, world units
	float color[4];
	int walls = 0;	// walls near it it fades out towards (dqvr_fx_halo_walls)
	float wall[4][4] = {};	// their planes: facing into the room, offset
};
std::vector<Halo> halos;
uint32_t random_state = 0x2545F491u;

float random01()
{
	// xorshift32: quick, and good enough for sparks.
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return static_cast<float>(random_state >> 8) * (1.0f / 16777216.0f);
}

float random_between(float a, float b)
{
	return a + (b - a) * random01();
}

void random_direction(float d[3])
{
	const float z = random_between(-1, 1), a = random_between(0, 6.2831853f), r = std::sqrt(std::max(0.0f, 1 - z * z));
	d[0] = r * std::cos(a);
	d[1] = r * std::sin(a);
	d[2] = z;
}

float dot3(const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// A direction at random, off a wall (normal, or null) into the room.
void outwards(const float *normal, float lift, float d[3])
{
	random_direction(d);
	if (!normal)
		return;
	const float into = dot3(d, normal);
	for (int k = 0; k < 3; ++k)
		d[k] = d[k] - (into < 0 ? 2 * into : 0) * normal[k] + lift * normal[k];
	const float len = std::sqrt(dot3(d, d));
	for (int k = 0; k < 3; ++k)
		d[k] /= len;
}

float amount()
{
	return std::clamp(dqvr_settings()->particles, 0.0f, 2.0f);
}

// The mine's segment particles being added are in (dqvr_fx_set_segment),
// and where one is once it has moved (dqvr_fx_set_where).
int spawn_segment = -1;
int (*where)(int segment, const float p[3]) = nullptr;
// Drawing the view outside the mine (dqvr_fx_set_outside, build 95): the
// particles still in the mine are left out, but for those in the segment
// at its mouth (seen through the exit).
bool outside = false;
int outside_mouth = -1;

Particle *add(Kind kind)
{
	if (particles.size() >= MAX_PARTICLES || (kind == Kind::ember && embers >= MAX_EMBERS))
		return nullptr;
	particles.push_back({});
	Particle &q = particles.back();
	q.kind = kind;
	q.segment = spawn_segment;
	q.seed = random01();
	q.angle = random_between(0, 6.2831853f);
	embers += kind == Kind::ember;
	return &q;
}

// A count from a rate: whole, the fraction by chance.
int how_many(float n)
{
	const int whole = static_cast<int>(n);
	return whole + (random01() < n - whole ? 1 : 0);
}

float smooth(float a, float b, float x)
{
	const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

// Colour and opacity of a particle now, and its size.
void appearance(const Particle &q, float out[4], float *size)
{
	const float t = std::clamp(q.age / q.life, 0.0f, 1.0f);
	*size = q.size;
	switch (q.kind)
	{
		case Kind::spark:
		{
			// White hot, then the explosion's colour, then dull red, fading.
			static constexpr float hot[3] = {1.0f, 0.97f, 0.88f};
			float c[3];
			if (t < 0.3f)
			{
				const float u = t / 0.3f;
				for (int k = 0; k < 3; ++k)
					c[k] = hot[k] + (q.color[k] - hot[k]) * u * u;
			}
			else
			{
				const float u = (t - 0.3f) / 0.7f;
				const float cool[3] = {q.color[0] * 0.7f, q.color[1] * 0.25f, q.color[2] * 0.15f};
				for (int k = 0; k < 3; ++k)
					c[k] = q.color[k] + (cool[k] - q.color[k]) * u;
			}
			std::copy(c, c + 3, out);
			out[3] = SPARK_ALPHA * (1 - t * t);
			break;
		}
		case Kind::cinder:
		{
			// Burning: yellow, deepening to orange and dull red, flickering.
			const float flicker = 0.8f + 0.2f * std::sin(q.age * 23 + q.seed * 40);
			out[0] = 1.0f;
			out[1] = (0.8f - 0.62f * t) * (0.85f + 0.3f * q.seed);
			out[2] = 0.35f * (1 - t) * (1 - t);
			out[3] = (1 - t * t) * flicker;
			break;
		}
		case Kind::smoke:
		{
			// Soot: near black, a touch warm, thinning as it swells a little.
			const float u = std::sqrt(t);
			out[0] = 0.075f;
			out[1] = 0.065f;
			out[2] = 0.06f;
			out[3] = SMOKE_ALPHA * smooth(0.0f, 0.15f, t) * std::pow(1 - t, 1.4f);
			*size = q.size * (1 + q.grow * u);
			break;
		}
		case Kind::ember:
		{
			// Hotter than the lava they rise from (so they show against it),
			// flickering, reddening as they fade.
			const float flicker = 0.72f + 0.28f * std::sin(q.age * 17 + q.seed * 40);
			out[0] = 1.0f;
			out[1] = (0.62f + 0.25f * q.seed) * (1 - 0.5f * t);
			out[2] = 0.25f * (1 - t);
			out[3] = std::min(q.age / 0.25f, 1.0f) * std::min((1 - t) / 0.4f, 1.0f) * flicker;
			break;
		}
		case Kind::trail:
			// Narrowing and fading behind the missile.
			std::copy(q.color, q.color + 3, out);
			out[3] = TRAIL_ALPHA * (1 - t) * (1 - t);
			*size = q.size * (1 - 0.6f * t);
			break;
	}
}

// The textures particles are drawn with, white with an opacity: a soft dot
// (sparks, cinders, embers, trails), and a mottled puff (smoke). Larger than
// the sizes dqgl enlarges, so they're kept as they are.
constexpr int DOT_SIZE = 128;
GLuint dot_texture = 0, puff_texture = 0;
EGLContext texture_context = EGL_NO_CONTEXT;

// Value noise, wrapping every `cells`, for the puff.
float noise(float x, float y, int cells, uint32_t seed)
{
	const auto lattice = [&](int i, int j) {
		uint32_t h = static_cast<uint32_t>((i % cells + cells) % cells) * 374761393u + static_cast<uint32_t>((j % cells + cells) % cells) * 668265263u + seed * 2246822519u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return static_cast<float>((h ^ (h >> 16)) & 0xffff) / 65535.0f;
	};
	const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
	const float fx = x - i, fy = y - j;
	const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
	const float a = lattice(i, j) + (lattice(i + 1, j) - lattice(i, j)) * sx;
	const float b = lattice(i, j + 1) + (lattice(i + 1, j + 1) - lattice(i, j + 1)) * sx;
	return a + (b - a) * sy;
}

GLuint make_texture(bool puff)
{
	std::vector<unsigned char> pixels(DOT_SIZE * DOT_SIZE * 4);
	for (int y = 0; y < DOT_SIZE; ++y)
		for (int x = 0; x < DOT_SIZE; ++x)
		{
			const float u = (x + 0.5f) / DOT_SIZE, v = (y + 0.5f) / DOT_SIZE;
			const float dx = u * 2 - 1, dy = v * 2 - 1;
			const float r2 = dx * dx + dy * dy;
			float a;
			if (!puff)
				// A bright core and a soft fall-off, reaching 0 at the edge.
				a = std::min(1.15f * std::max(0.0f, (std::exp(-5.0f * r2) - std::exp(-5.0f)) / (1 - std::exp(-5.0f))), 1.0f);
			else
			{
				// Lumpy: a broad fall-off mottled by a few octaves of noise.
				float n = 0, weight = 0.5f, total = 0;
				for (int octave = 0, cells = 4; octave < 4; ++octave, cells *= 2, weight *= 0.5f)
				{
					n += weight * noise(u * cells, v * cells, cells, 7 + octave);
					total += weight;
				}
				n /= total;
				const float falloff = std::max(0.0f, 1 - r2);
				a = std::clamp(std::pow(falloff, 1.5f) * (0.6f + 1.4f * (n - 0.45f)), 0.0f, 1.0f);
			}
			unsigned char *p = &pixels[(y * DOT_SIZE + x) * 4];
			p[0] = p[1] = p[2] = 255;
			p[3] = static_cast<unsigned char>(a * 255 + 0.5f);
		}
	GLuint texture = 0;
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, DOT_SIZE, DOT_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
	return texture;
}

void ensure_textures()
{
	const EGLContext context = eglGetCurrentContext();
	if (dot_texture && texture_context == context)
		return;
	dot_texture = make_texture(false);
	puff_texture = make_texture(true);
	texture_context = context;
}

// The light at the end of the exit tunnel. Rebirth draws nothing in the
// opening (the outside only once the view is out), so it is black: build 113
// filled it with light (a flat bright square), build 114 put a soft round
// light out past it (a glowing disc in a black square), build 115 a stack of
// soft glows across the tunnel's end, the light's core out past the opening
// and its bloom (playtest: the light "looks nice", but the end still showed
// as a solid wall with a flat picture on it). Build 118 (playtest: "start the
// view towards the end a little earlier with a lot of haze and the light
// shining in the middle ... to the point where that solid wall is never even
// visible"): the glows across the tunnel went; instead the tunnel's air
// itself, in dqgl's shader (dqgl_set_exit_haze), over everything drawn while
// the ship flies the tunnel:
// - a haze lit by the daylight coming in, thickening over the last
//   EXIT_HAZE_RAMP units towards the opening (EXIT_HAZE_DENSITY a unit there),
//   taken along each line of sight, so the walls fade into it the farther
//   down the tunnel they are;
// - the last EXIT_HAZE_DISSOLVE units dissolved into it wholly: nothing of the
//   end's walls shows at the opening;
// - its light brightest on the tunnel's middle line and at the opening,
//   darker towards the walls and back down the tunnel (a shadow round the
//   edges, the light in the middle);
// - the opening filled with that haze (dqvr_fx_exit_haze draws a black sheet
//   just past it, before the mine, wholly hazed, not hiding anything behind
//   it in depth: what is seen through the opening is the haze, as the walls
//   dissolve into it, with no edge between), and marked as giving off light,
//   so dqvr's glow blooms its bright middle as it does lights;
// - the light itself, as build 115's, unhazed: a small bright core
//   EXIT_CORE_BEYOND units out past the opening (seen only through it, its
//   depth showing as the head moves) and its bloom, a wide soft glare drawn
//   over the opening's edges and the walls near it (no depth test: in the
//   eye), while the opening is in sight (endlevel.cpp tests the line from the
//   ship to it: glare 0 when hidden, eased) and stronger as the ship nears it.
// The haze comes in over the flight's first second (endlevel.cpp: haze_in),
// as the daylight would as the exit is opened to it. Given each eye while the
// ship flies the tunnel (endlevel.cpp; lighting.cpp adds a faint light at the
// mouth). Not in Descent's own look.
struct ExitLight
{
	bool on = false;
	float corner[4][3];	// the opening's corners (world)
	float centre[3], out[3];	// its middle, and the way out (unit)
	float glare = 0;	// the bloom, 0..1 (in sight, and near)
	float haze_in = 0;	// the haze, 0..1 (coming in)
};
ExitLight exit_light;
constexpr float EXIT_LIGHT[3] = {1.0f, 0.92f, 0.78f};	// sunlight on rock
constexpr float EXIT_CORE[3] = {1.0f, 0.98f, 0.92f};
constexpr float EXIT_CORE_BEYOND = 24, EXIT_CORE_SIZE = 0.35f;
constexpr float EXIT_BLOOM_SIZE = 3.2f, EXIT_BLOOM = 0.5f;
constexpr float EXIT_HAZE_RAMP = 160;	// units back from the opening where the haze starts
constexpr float EXIT_HAZE_DISSOLVE = 30;	// the last stretch, dissolved into it wholly at the opening
constexpr float EXIT_HAZE_DENSITY = 0.09f;	// per unit, at the opening
constexpr float EXIT_HAZE_GLOWS = 0.6f;	// how much it fades what is added (sparks, shots; half that for glows)
constexpr float EXIT_HAZE_LIGHT = 0.85f;	// its brightest, times EXIT_LIGHT
constexpr float EXIT_HAZE_SHEET = 0.5f;	// the sheet in the opening: units past it
constexpr float EXIT_HAZE_SHEET_SIZE = 1.15f;	// its half width, times the opening's half diagonal (its corners covered, however it is turned)
constexpr float EXIT_HAZE_SHEET_GLOW = 0.6f;	// its mark as giving off light (a lit wall's most: 1)

// The opening's half diagonal (the farthest corner from its middle).
float exit_half_diagonal(const ExitLight &x)
{
	float half_diagonal = 0;
	for (const auto &c : x.corner)
	{
		const float d[3] = {c[0] - x.centre[0], c[1] - x.centre[1], c[2] - x.centre[2]};
		half_diagonal = std::max(half_diagonal, std::sqrt(dot3(d, d)));
	}
	return half_diagonal;
}

// Seen from inside the mine (the eye short of the opening).
bool exit_from_inside(const ExitLight &x, const float eye[3])
{
	const float from_centre[3] = {eye[0] - x.centre[0], eye[1] - x.centre[1], eye[2] - x.centre[2]};
	return dot3(from_centre, x.out) < 0;
}

void draw_exit_light(const float eye[3], const float view[9], float scale_x, float scale_y)
{
	const float *right = &view[0], *up = &view[3], *forward = &view[6];
	const ExitLight &x = exit_light;
	if (!exit_from_inside(x, eye))
		return;
	const auto to_eye = [&](const float w[3], float a[3]) {
		const float rel[3] = {w[0] - eye[0], w[1] - eye[1], w[2] - eye[2]};
		a[0] = dot3(rel, right);
		a[1] = dot3(rel, up);
		a[2] = dot3(rel, forward);
	};
	const float half_diagonal = exit_half_diagonal(x);
	static constexpr float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
	static constexpr int order[6] = {0, 1, 2, 0, 2, 3};
	// A glow facing the screen at world point w: its size, colour and
	// strength.
	const auto glow = [&](const float w[3], float size, const float colour[3], float strength) {
		float c[3];
		to_eye(w, c);
		if (c[2] <= NEAREST || strength <= 0)
			return;
		const float corner[4][2] = {{c[0] - size, c[1] - size}, {c[0] + size, c[1] - size}, {c[0] + size, c[1] + size}, {c[0] - size, c[1] + size}};
		GLfloat vertices[18], colors[24], texcoords[12];
		for (int i = 0; i < 6; ++i)
		{
			const int k = order[i];
			vertices[i * 3 + 0] = corner[k][0] * scale_x;
			vertices[i * 3 + 1] = corner[k][1] * scale_y;
			vertices[i * 3 + 2] = -c[2];
			colors[i * 4 + 0] = colour[0];
			colors[i * 4 + 1] = colour[1];
			colors[i * 4 + 2] = colour[2];
			colors[i * 4 + 3] = std::min(strength, 1.0f);
			texcoords[i * 2 + 0] = uv[k][0];
			texcoords[i * 2 + 1] = uv[k][1];
		}
		dqgl_set_sprite(DQGL_SPRITE, 0);
		glVertexPointer(3, GL_FLOAT, 0, vertices);
		glColorPointer(4, GL_FLOAT, 0, colors);
		glTexCoordPointer(2, GL_FLOAT, 0, texcoords);
		glDrawArrays(GL_TRIANGLES, 0, 6);
	};
	glBindTexture(GL_TEXTURE_2D, dot_texture);
	// The light is what lights the haze: not hazed itself.
	dqgl_hold_exit_haze(1);
	// The light out there: its core, seen through the opening only.
	float beyond[3];
	for (int k = 0; k < 3; ++k)
		beyond[k] = x.centre[k] + x.out[k] * EXIT_CORE_BEYOND;
	glow(beyond, half_diagonal * EXIT_CORE_SIZE, EXIT_CORE, x.haze_in);	// (build 118: coming in with the haze)
	// Its bloom, over everything near it, while it is in sight.
	if (x.glare > 0.01f)
	{
		glDisable(GL_DEPTH_TEST);
		glow(beyond, half_diagonal * EXIT_BLOOM_SIZE, EXIT_LIGHT, EXIT_BLOOM * x.glare);
		glEnable(GL_DEPTH_TEST);
	}
	dqgl_hold_exit_haze(0);
}

// The vertices of one batch (smoke, or the glowing ones).
struct Batch
{
	std::vector<GLfloat> vertices, colors, texcoords;
	void clear()
	{
		vertices.clear();
		colors.clear();
		texcoords.clear();
	}
};
Batch veil, glow;

void draw_batch(const Batch &b, GLuint texture, bool smoke)
{
	if (b.vertices.empty())
		return;
	glBindTexture(GL_TEXTURE_2D, texture);
	glBlendFunc(GL_SRC_ALPHA, smoke ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
	dqgl_set_sprite(smoke ? DQGL_SPRITE_VEIL : DQGL_SPRITE, 0);
	dqgl_set_haze_glow(!smoke);
	glVertexPointer(3, GL_FLOAT, 0, b.vertices.data());
	glColorPointer(4, GL_FLOAT, 0, b.colors.data());
	glTexCoordPointer(2, GL_FLOAT, 0, b.texcoords.data());
	glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(b.vertices.size() / 3));
}

}

extern "C" {

void dqvr_fx_explosion(const float pos[3], float size, const float color[3], const float *normal, int style, float seconds)
{
	const float a = amount();
	if (a <= 0 || !(size > 0))
		return;
	const float speed = std::sqrt(std::clamp(size, 0.5f, 12.0f) / 2.5f);
	// Its colour at full strength. Fire (warm colours, or none) cools
	// through a deeper orange than the pale average of a fireball's frames.
	static constexpr float FIRE[3] = {1.0f, 0.5f, 0.14f};
	const float most = std::max({color[0], color[1], color[2]});
	float c[3];
	if (most < 0.05f)
		std::copy(FIRE, FIRE + 3, c);
	else
	{
		for (int k = 0; k < 3; ++k)
			c[k] = color[k] / most;
		if (c[0] >= 0.99f && c[2] <= c[1])
			for (int k = 0; k < 3; ++k)
				c[k] = 0.35f * c[k] + 0.65f * FIRE[k];
	}
	if (style != DQVR_FX_FIREBALL && style != DQVR_FX_FIREBALL_SOOT)
	{
		// Sparks: a wall hit (size about 1) throws 4 or so, a robot (5 or
		// so) about 22. An energy shot's 40% fewer, and 40% slower (as far).
		const float light = style == DQVR_FX_SPARKS_LIGHT ? 0.6f : 1.0f;
		const int n = how_many(std::clamp(5.0f * size, 4.0f, 40.0f) * SPARKS * a * light);
		for (int i = 0; i < n; ++i)
		{
			Particle *q = add(Kind::spark);
			if (!q)
				return;
			float d[3];
			outwards(normal, 0.35f, d);
			const float s = random_between(9, 30) * speed * light;
			const float start = random_between(0, 0.3f) * size * light;
			for (int k = 0; k < 3; ++k)
			{
				q->p[k] = pos[k] + d[k] * start;
				q->v[k] = d[k] * s;
			}
			q->life = random_between(0.35f, 0.85f);
			q->size = random_between(0.07f, 0.12f) * std::clamp(std::sqrt(size), 0.8f, 1.6f);
			std::copy(c, c + 3, q->color);
		}
		return;
	}
	// A billowing fireball: a few slow, chunky burning cinders...
	const int cinders = how_many(std::clamp(2.0f * size, 4.0f, 14.0f) * a);
	for (int i = 0; i < cinders; ++i)
	{
		Particle *q = add(Kind::cinder);
		if (!q)
			return;
		float d[3];
		outwards(normal, 0.5f, d);
		const float s = random_between(3, 9) * speed;
		const float start = random_between(0.1f, 0.4f) * size;
		for (int k = 0; k < 3; ++k)
		{
			q->p[k] = pos[k] + d[k] * start;
			q->v[k] = d[k] * s;
		}
		q->life = random_between(0.8f, 1.6f);
		q->size = random_between(0.12f, 0.22f) * std::clamp(std::sqrt(size), 0.8f, 1.6f);
	}
	// ...and where a robot is destroyed or a missile goes off, a little dark
	// soot as it burns down (from half way through): a few small puffs,
	// drifting out a little, gone in under a second.
	if (style != DQVR_FX_FIREBALL_SOOT)
		return;
	const int puffs = how_many(std::clamp(0.3f * size + 1, 2.0f, 4.0f) * std::min(a, 1.0f));
	const float burn = std::clamp(seconds, 0.3f, 3.0f);
	for (int i = 0; i < puffs; ++i)
	{
		Particle *q = add(Kind::smoke);
		if (!q)
			return;
		float d[3];
		outwards(normal, 0.6f, d);
		const float start = random_between(0.1f, 0.35f) * size;
		const float s = random_between(0.1f, 0.25f) * size;
		for (int k = 0; k < 3; ++k)
		{
			q->p[k] = pos[k] + d[k] * start;
			q->v[k] = d[k] * s;
		}
		q->age = -burn * random_between(0.45f, 0.65f);
		q->life = random_between(0.6f, 0.95f);
		q->size = std::min(random_between(0.2f, 0.28f) * size, 2.5f);
		q->grow = random_between(0.4f, 0.7f);
	}
}

void dqvr_fx_trail(const float pos[3], const float vel[3], float size, const float color[3])
{
	const float a = amount();
	const float speed = std::sqrt(dot3(vel, vel));
	if (a <= 0 || speed < 1)
		return;
	// About TRAIL_LENGTH long, whatever the missile's speed; a little
	// narrower than the missile.
	const float life = std::clamp(TRAIL_LENGTH / speed, 0.04f, 0.3f);
	const int n = how_many(TRAIL_RATE * frame_seconds * std::min(a, 1.0f));
	for (int i = 0; i < n; ++i)
	{
		Particle *q = add(Kind::trail);
		if (!q)
			return;
		// Spread along the way the missile came this frame.
		const float back = random01() * frame_seconds;
		float d[3];
		random_direction(d);
		for (int k = 0; k < 3; ++k)
		{
			q->p[k] = pos[k] - vel[k] * back;
			q->v[k] = d[k] * size * 0.1f;
		}
		q->age = back;
		q->life = life * random_between(0.8f, 1.2f);
		q->size = TRAIL_WIDTH * size;
		std::copy(color, color + 3, q->color);
	}
}

void dqvr_fx_surface(int kind, const float corners[12], const float normal[3], const float eye[3])
{
	const float a = amount();
	if (a <= 0 || kind != DQVR_FX_EMBERS)
		return;
	// Not far off, where they would be too small to see.
	float centre[3]{};
	for (int i = 0; i < 4; ++i)
		for (int k = 0; k < 3; ++k)
			centre[k] += corners[i * 3 + k] / 4;
	const float to[3] = {centre[0] - eye[0], centre[1] - eye[1], centre[2] - eye[2]};
	const float distance = std::sqrt(dot3(to, to));
	if (distance > 120)
		return;
	// The quad's area, from its two triangles.
	const auto tri = [&](int i, int j, int k) {
		const float *p = &corners[i * 3], *q = &corners[j * 3], *r = &corners[k * 3];
		const float u[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, v[3] = {r[0] - p[0], r[1] - p[1], r[2] - p[2]};
		const float c[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
		return 0.5f * std::sqrt(dot3(c, c));
	};
	const float area = tri(0, 1, 2) + tri(0, 2, 3);
	const float fade = 1 - std::clamp((distance - 70) / 50, 0.0f, 1.0f);
	// Embers pop up now and then, mostly one or two, now and then a handful,
	// each its own speed, size and life.
	const int pops = how_many(EMBER_POPS * area * frame_seconds * a * fade);
	for (int i = 0; i < pops; ++i)
	{
		// Somewhere on the quad.
		const float u = random01(), v = random01();
		float at[3];
		for (int k = 0; k < 3; ++k)
		{
			const float top = corners[k] + (corners[3 + k] - corners[k]) * u;
			const float bottom = corners[9 + k] + (corners[6 + k] - corners[9 + k]) * u;
			at[k] = top + (bottom - top) * v + normal[k] * 0.15f;
		}
		const float r = random01();
		const int n = 1 + static_cast<int>(r * r * r * 5);
		const float pop = n > 1 ? random_between(0.6f, 1.6f) : 0.3f;	// a cluster bursts apart a little
		for (int j = 0; j < n; ++j)
		{
			Particle *q = add(Kind::ember);
			if (!q)
				return;
			float d[3];
			random_direction(d);
			if (dot3(d, normal) < 0)	// off the lava, not into it
				for (float &x : d)
					x = -x;
			const float rise = random_between(0.6f, 3.2f);
			for (int k = 0; k < 3; ++k)
			{
				q->p[k] = at[k] + d[k] * 0.25f;
				q->v[k] = normal[k] * rise + d[k] * pop;
			}
			q->life = random_between(1.0f, 3.6f);
			q->size = 0.06f * std::pow(2.5f, random01());	// 0.06 to 0.15
		}
	}
}

void dqvr_fx_set_segment(int segment)
{
	spawn_segment = segment;
}

void dqvr_fx_set_where(int (*segment_after_move)(int segment, const float p[3]))
{
	where = segment_after_move;
}

void dqvr_fx_set_outside(int on, int mouth)
{
	outside = on != 0;
	outside_mouth = mouth;
}

void dqvr_fx_frame(float seconds)
{
	frame_seconds = std::clamp(seconds, 0.0f, 0.1f);
	const float dt = frame_seconds;
	clock_seconds = std::fmod(clock_seconds + dt, 3600.0f);
	halos.clear();
	exit_light.on = false;	// (build 113: given again each frame it is seen)
	const float spark_keep = std::exp(-SPARK_DRAG * dt), cinder_keep = std::exp(-CINDER_DRAG * dt), smoke_keep = std::exp(-SMOKE_DRAG * dt);
	size_t out = 0;
	embers = 0;
	for (size_t i = 0; i < particles.size(); ++i)
	{
		Particle q = particles[i];
		const bool started = q.age >= 0;
		q.age += dt;
		if (q.age >= q.life)
			continue;
		if (started)
		{
			switch (q.kind)
			{
				case Kind::spark:
					for (float &v : q.v)
						v *= spark_keep;
					break;
				case Kind::cinder:
					for (float &v : q.v)
						v *= cinder_keep;
					break;
				case Kind::smoke:
					for (float &v : q.v)
						v *= smoke_keep;
					break;
				case Kind::ember:
				{
					// A slow wander.
					float d[3];
					random_direction(d);
					for (int k = 0; k < 3; ++k)
						q.v[k] = q.v[k] * (1 - 0.4f * dt) + d[k] * 1.2f * dt;
					break;
				}
				case Kind::trail:
					break;
			}
			for (int k = 0; k < 3; ++k)
				q.p[k] += q.v[k] * dt;
			// It stays in the mine: through open sides only, not through
			// walls, grates or closed doors (gone if it would).
			if (q.segment >= 0 && where && (q.segment = where(q.segment, q.p)) < 0)
				continue;
		}
		embers += q.kind == Kind::ember;
		particles[out++] = q;
	}
	particles.resize(out);
}

void dqvr_fx_halo_line(int key, const float from[3], const float to[3], float size, const float color[4])
{
	if (!(size > 0) || !from || !to || !color)
		return;
	Halo h{key, {from[0], from[1], from[2]}, {to[0], to[1], to[2]}, size, {color[0], color[1], color[2], color[3]}, 0, {}};
	for (Halo &old : halos)
		if (old.key == key)
		{
			old = h;
			return;
		}
	if (halos.size() < 64)
		halos.push_back(h);
}

void dqvr_fx_exit_light(const float corners[12], const float centre[3], const float out[3], float glare, float haze_in)
{
	exit_light.glare = std::clamp(glare, 0.0f, 1.0f);
	exit_light.haze_in = std::clamp(haze_in, 0.0f, 1.0f);
	for (int i = 0; i < 4; ++i)
		std::copy(corners + i * 3, corners + i * 3 + 3, exit_light.corner[i]);
	std::copy(centre, centre + 3, exit_light.centre);
	std::copy(out, out + 3, exit_light.out);
	exit_light.on = true;
}

void dqvr_fx_exit_haze(int on, const float eye[3], const float view[9], float scale_x, float scale_y)
{
	const ExitLight &x = exit_light;
	const float half_diagonal = x.on ? exit_half_diagonal(x) : 0;
	if (!on || !x.on || x.haze_in <= 0 || half_diagonal <= 0 || dqvr_classic() || !exit_from_inside(x, eye))
	{
		dqgl_set_exit_haze(0, nullptr, nullptr, nullptr, nullptr);
		return;
	}
	const float *right = &view[0], *up = &view[3], *forward = &view[6];
	// In the eye's space as dqgl's shader has it (x right, y up, z
	// backwards), as the pixel lights are.
	const auto direction = [&](const float w[3], float a[3]) {
		a[0] = dot3(w, right);
		a[1] = dot3(w, up);
		a[2] = -dot3(w, forward);
	};
	const float rel[3] = {x.centre[0] - eye[0], x.centre[1] - eye[1], x.centre[2] - eye[2]};
	float c[3], n[3];
	direction(rel, c);
	direction(x.out, n);
	const GLfloat plane[4] = {n[0], n[1], n[2], -dot3(n, c)};
	const GLfloat centre[4] = {c[0], c[1], c[2], std::sqrt(2.0f) / half_diagonal};
	const GLfloat params[4] = {1 / EXIT_HAZE_RAMP, EXIT_HAZE_DISSOLVE, EXIT_HAZE_DENSITY, EXIT_HAZE_GLOWS};
	const GLfloat colour[4] = {EXIT_LIGHT[0] * EXIT_HAZE_LIGHT, EXIT_LIGHT[1] * EXIT_HAZE_LIGHT, EXIT_LIGHT[2] * EXIT_HAZE_LIGHT, x.haze_in};
	dqgl_set_exit_haze(1, plane, centre, params, colour);

	// The sheet in the opening: a square across the way out, just past it,
	// drawn before the mine. Its colour is the haze's (wholly hazed there),
	// it hides nothing behind it in depth (the light's core is out past it),
	// and the walls drawn after it cover it where they are nearer: only what
	// is seen through the opening is left.
	float a[3], b[3];
	{
		const float pick[3] = {std::fabs(x.out[0]) < 0.6f ? 1.0f : 0.0f, std::fabs(x.out[0]) < 0.6f ? 0.0f : 1.0f, 0};
		a[0] = x.out[1] * pick[2] - x.out[2] * pick[1];
		a[1] = x.out[2] * pick[0] - x.out[0] * pick[2];
		a[2] = x.out[0] * pick[1] - x.out[1] * pick[0];
		const float la = std::sqrt(dot3(a, a));
		for (float &v : a)
			v /= la;
		b[0] = x.out[1] * a[2] - x.out[2] * a[1];
		b[1] = x.out[2] * a[0] - x.out[0] * a[2];
		b[2] = x.out[0] * a[1] - x.out[1] * a[0];
	}
	const float size = half_diagonal * EXIT_HAZE_SHEET_SIZE;
	static constexpr float signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
	static constexpr int order[6] = {0, 1, 2, 0, 2, 3};
	GLfloat vertices[18];
	for (int i = 0; i < 6; ++i)
	{
		const float *sg = signs[order[i]];
		float w[3], e[3];
		for (int k = 0; k < 3; ++k)
			w[k] = x.centre[k] + x.out[k] * EXIT_HAZE_SHEET + (a[k] * sg[0] + b[k] * sg[1]) * size - eye[k];
		e[0] = dot3(w, right);
		e[1] = dot3(w, up);
		e[2] = dot3(w, forward);
		// As Rebirth hands them to GL: its field-of-view scaling, z backwards.
		vertices[i * 3 + 0] = e[0] * scale_x;
		vertices[i * 3 + 1] = e[1] * scale_y;
		vertices[i * 3 + 2] = -e[2];
	}
	const GLboolean texturing = glIsEnabled(GL_TEXTURE_2D), culling = glIsEnabled(GL_CULL_FACE), blending = glIsEnabled(GL_BLEND),
		depth = glIsEnabled(GL_DEPTH_TEST);
	if (texturing)
		glDisable(GL_TEXTURE_2D);
	if (culling)
		glDisable(GL_CULL_FACE);
	if (blending)
		glDisable(GL_BLEND);
	if (!depth)
		glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	dqgl_set_sprite(0, 0);
	dqgl_set_emissive(EXIT_HAZE_SHEET_GLOW);
	glEnableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	glColor4f(0, 0, 0, 1);	// (as the haze comes in, from the black there was)
	glVertexPointer(3, GL_FLOAT, 0, vertices);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glDisableClientState(GL_VERTEX_ARRAY);
	dqgl_set_emissive(0);
	glDepthMask(GL_TRUE);
	if (!depth)
		glDisable(GL_DEPTH_TEST);
	if (blending)
		glEnable(GL_BLEND);
	if (culling)
		glEnable(GL_CULL_FACE);
	if (texturing)
		glEnable(GL_TEXTURE_2D);
}

void dqvr_fx_halo(int key, const float pos[3], float size, const float color[4])
{
	dqvr_fx_halo_line(key, pos, pos, size, color);
}

void dqvr_fx_halo_walls(int key, int n, const float *planes)
{
	if (!planes)
		n = 0;
	for (Halo &h : halos)
		if (h.key == key)
		{
			h.walls = std::clamp(n, 0, 4);
			for (int i = 0; i < h.walls; ++i)
				std::copy(planes + i * 4, planes + i * 4 + 4, h.wall[i]);
			return;
		}
}

// Halos, added on, flickering a little (an ember's unevenness), each drawn
// nearer in depth by its size (dqgl's pull: where it appears is unchanged),
// so that one on a wall isn't cut in half by it. Seen across a wall, at a
// slant, the wall still cut it off in a hard line: it fades out towards the
// walls near it instead (dqgl's soft clipping), over that distance, so it is
// gone where the wall would cut it.
static void draw_halos(const float eye[3], const float view[9], float scale_x, float scale_y)
{
	const float *right = &view[0], *up = &view[3], *forward = &view[6];
	for (const Halo &h : halos)
	{
		// Its ends in the eye's space (x right, y up, z forward).
		const float rel_p[3] = {h.p[0] - eye[0], h.p[1] - eye[1], h.p[2] - eye[2]};
		const float rel_q[3] = {h.q[0] - eye[0], h.q[1] - eye[1], h.q[2] - eye[2]};
		const float a[3] = {dot3(rel_p, right), dot3(rel_p, up), dot3(rel_p, forward)};
		const float b[3] = {dot3(rel_q, right), dot3(rel_q, up), dot3(rel_q, forward)};
		if (a[2] < NEAREST || b[2] < NEAREST)
			continue;
		const float seed = static_cast<float>(h.key % 97) * 0.61f;
		const float flicker = 0.86f + 0.07f * std::sin(clock_seconds * 13.0f + seed) + 0.07f * std::sin(clock_seconds * 7.3f + 2.3f * seed);
		const float color[4] = {h.color[0], h.color[1], h.color[2], h.color[3] * flicker};
		// A line: a quad along it, facing the eye (across it and the line
		// of sight), its ends rounded by the width; round (or seen end on):
		// facing the screen.
		const float along[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
		const float mid[3] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2};
		float across[3] = {along[1] * mid[2] - along[2] * mid[1], along[2] * mid[0] - along[0] * mid[2], along[0] * mid[1] - along[1] * mid[0]};
		const float across_len = std::sqrt(dot3(across, across)), along_len = std::sqrt(dot3(along, along));
		float dir[3];
		if (along_len > 0.25f * h.size && across_len > 1e-4f * std::sqrt(dot3(mid, mid)))
		{
			for (float &x : across)
				x *= h.size / across_len;
			for (int k = 0; k < 3; ++k)
				dir[k] = along[k] / along_len * h.size;
		}
		else
		{
			across[0] = h.size;
			across[1] = across[2] = 0;
			dir[0] = dir[2] = 0;
			dir[1] = h.size;
		}
		const float corner[4][3] = {
			{a[0] - dir[0] - across[0], a[1] - dir[1] - across[1], a[2] - dir[2] - across[2]},
			{a[0] - dir[0] + across[0], a[1] - dir[1] + across[1], a[2] - dir[2] + across[2]},
			{b[0] + dir[0] + across[0], b[1] + dir[1] + across[1], b[2] + dir[2] + across[2]},
			{b[0] + dir[0] - across[0], b[1] + dir[1] - across[1], b[2] + dir[2] - across[2]},
		};
		static constexpr float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		static constexpr int order[6] = {0, 1, 2, 0, 2, 3};
		GLfloat vertices[18], colors[24], texcoords[12];
		for (int i = 0; i < 6; ++i)
		{
			const int c = order[i];
			vertices[i * 3 + 0] = corner[c][0] * scale_x;
			vertices[i * 3 + 1] = corner[c][1] * scale_y;
			vertices[i * 3 + 2] = -corner[c][2];
			std::copy(color, color + 4, &colors[i * 4]);
			texcoords[i * 2 + 0] = uv[c][0];
			texcoords[i * 2 + 1] = uv[c][1];
		}
		const float pull = std::min(h.size, std::min(a[2], b[2]) - NEAREST);
		dqgl_set_sprite(DQGL_SPRITE, pull);
		if (h.walls)
		{
			// The walls' planes in GL's eye space (true distances, z backwards).
			GLfloat planes[16];
			for (int i = 0; i < h.walls; ++i)
			{
				const float *w = h.wall[i];
				planes[i * 4 + 0] = dot3(w, right);
				planes[i * 4 + 1] = dot3(w, up);
				planes[i * 4 + 2] = -dot3(w, forward);
				planes[i * 4 + 3] = dot3(w, eye) + w[3];
			}
			dqgl_set_soft_planes(h.walls, planes, std::max(pull, 0.05f * h.size));
		}
		glVertexPointer(3, GL_FLOAT, 0, vertices);
		glColorPointer(4, GL_FLOAT, 0, colors);
		glTexCoordPointer(2, GL_FLOAT, 0, texcoords);
		glDrawArrays(GL_TRIANGLES, 0, 6);
		if (h.walls)
			dqgl_set_soft_planes(0, nullptr, 0);
	}
}

void dqvr_fx_draw(const float eye[3], const float view[9], float scale_x, float scale_y)
{
	// The effects probe pricing them: none in the eye without them.
	if (dqvr_probe_no_particles())
		return;
	const bool with_halos = !halos.empty() && !dqvr_classic();
	const bool with_particles = !particles.empty() && amount() > 0;
	const bool with_exit = exit_light.on && !dqvr_classic();	// (build 113)
	if (!with_particles && !with_halos && !with_exit)
		return;
	veil.clear();
	glow.clear();
	const float *right = &view[0], *up = &view[3], *forward = &view[6];
	for (const Particle &q : particles)
	{
		if (!with_particles)
			break;
		if (q.age < 0)
			continue;
		// Outside, not what is still in the mine: the ground is drawn
		// without depth, so the smoke and sparks of explosions in the mine
		// showed through it, far below (playtest, level 1's exit, build 94).
		if (outside && q.segment >= 0 && q.segment != outside_mouth)
			continue;
		// In the eye's space (x right, y up, z forward), true distances.
		const float rel[3] = {q.p[0] - eye[0], q.p[1] - eye[1], q.p[2] - eye[2]};
		float a[3] = {dot3(rel, right), dot3(rel, up), dot3(rel, forward)};
		if (a[2] < NEAREST)
			continue;
		float color[4], s;
		appearance(q, color, &s);
		if (color[3] <= 0.01f || s <= 0)
			continue;
		// A streak from where it was a moment ago (sparks, cinders), else a
		// dot.
		float b[3] = {a[0], a[1], a[2]};
		if (q.kind == Kind::spark || q.kind == Kind::cinder)
		{
			const float back = q.kind == Kind::spark ? SPARK_STREAK : CINDER_STREAK;
			b[0] -= dot3(q.v, right) * back;
			b[1] -= dot3(q.v, up) * back;
			b[2] -= dot3(q.v, forward) * back;
			if (b[2] < NEAREST)
				continue;
		}
		// Across the streak, facing the eye: perpendicular to it and to the
		// line of sight; for a dot (or a streak seen end on), facing the
		// screen, turned by its angle.
		const float along[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
		const float mid[3] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2};
		float across[3] = {along[1] * mid[2] - along[2] * mid[1], along[2] * mid[0] - along[0] * mid[2], along[0] * mid[1] - along[1] * mid[0]};
		const float len = std::sqrt(dot3(across, across));
		float dir[3];
		if (len > 1e-4f * std::sqrt(dot3(mid, mid)) && std::sqrt(dot3(along, along)) > s)
		{
			for (float &x : across)
				x *= s / len;
			// Extend the ends by the width, so the streak's ends are round.
			const float al = std::sqrt(dot3(along, along));
			for (int k = 0; k < 3; ++k)
				dir[k] = along[k] / al * s;
		}
		else
		{
			const float cs = std::cos(q.angle) * s, sn = std::sin(q.angle) * s;
			across[0] = cs;
			across[1] = sn;
			across[2] = 0;
			dir[0] = -sn;
			dir[1] = cs;
			dir[2] = 0;
			for (int k = 0; k < 3; ++k)
				b[k] = a[k];
		}
		const float corner[4][3] = {
			{a[0] + dir[0] - across[0], a[1] + dir[1] - across[1], a[2] + dir[2] - across[2]},
			{a[0] + dir[0] + across[0], a[1] + dir[1] + across[1], a[2] + dir[2] + across[2]},
			{b[0] - dir[0] + across[0], b[1] - dir[1] + across[1], b[2] - dir[2] + across[2]},
			{b[0] - dir[0] - across[0], b[1] - dir[1] - across[1], b[2] - dir[2] - across[2]},
		};
		static constexpr float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		static constexpr int order[6] = {0, 1, 2, 0, 2, 3};
		Batch &batch = q.kind == Kind::smoke ? veil : glow;
		for (const int i : order)
		{
			// As Rebirth hands them to GL: its field-of-view scaling, z backwards.
			batch.vertices.push_back(corner[i][0] * scale_x);
			batch.vertices.push_back(corner[i][1] * scale_y);
			batch.vertices.push_back(-corner[i][2]);
			batch.colors.insert(batch.colors.end(), color, color + 4);
			batch.texcoords.push_back(uv[i][0]);
			batch.texcoords.push_back(uv[i][1]);
		}
	}
	if (veil.vertices.empty() && glow.vertices.empty() && !with_halos && !with_exit)
		return;

	// Rebirth's state, to put back.
	GLint texture = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	const GLboolean texturing = glIsEnabled(GL_TEXTURE_2D), culling = glIsEnabled(GL_CULL_FACE), blending = glIsEnabled(GL_BLEND);

	ensure_textures();
	glEnable(GL_TEXTURE_2D);
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	if (culling)
		glDisable(GL_CULL_FACE);
	if (!blending)
		glEnable(GL_BLEND);
	glDepthMask(GL_FALSE);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	// Smoke first, then what glows over it.
	draw_batch(veil, puff_texture, true);
	draw_batch(glow, dot_texture, false);
	if (with_halos)
	{
		glBindTexture(GL_TEXTURE_2D, dot_texture);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		dqgl_set_haze_glow(1);
		draw_halos(eye, view, scale_x, scale_y);
	}
	if (with_exit)
	{
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		dqgl_set_haze_glow(1);
		draw_exit_light(eye, view, scale_x, scale_y);
	}
	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	dqgl_set_haze_glow(0);
	dqgl_set_sprite(0, 0);
	glDepthMask(GL_TRUE);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	if (!blending)
		glDisable(GL_BLEND);
	if (culling)
		glEnable(GL_CULL_FACE);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
	if (!texturing)
		glDisable(GL_TEXTURE_2D);
}

void dqvr_fx_clear(void)
{
	particles.clear();
	embers = 0;
}

}
