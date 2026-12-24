// Descent Quest: the modelled Pyro-GX cockpit (build 77; from build 123 the
// only 3D cockpit). Included by dqvr.cpp in namespace cockpit3d,
// inside its anonymous namespace, after the original cockpit (it uses its
// picture, projection and text on the glass) and the light in the cockpit
// (dqcockpit_light.inc).
//
// The model: a glTF binary (.glb) that the cockpit's modeller (in Blender, with the project)
// made, revision 11 on 2026-12-02 (revision 23 on 2026-12-07 the latest;
// each loads the same way, the newer fittings chosen by what a model carries:
// v20's shading, v21's wing-root skins, which v22 and v23 keep). It is not in
// the repository: its hull was the game's own Pyro-GX, trimmed (v23's is
// remade, close to it), so it is private like the game data;
// install-latest.ps1 copies DescentQuest\Cockpits\*.glb to the headset,
// beside descent.hog (build 79), and the last by name is used. Its handoff notes
// (docs/INTEGRATION.md in the zip) say how each part is meant to be drawn;
// in short, by material:
//  - M_ArtProjected: the live cockpit picture, projected from the picture's
//    eye point E (the original projection): the dashboard and the gauges.
//  - M_ArtMapped: the picture again, by the faces' own coordinates into it
//    (art pixels): the reveals the projection would smear.
//    Both take, in the two equipment bays, a copy of the picture with the
//    painted LOCK slider and canopy handle cleaned off (the model's
//    clear_control_paint), since the model has them in 3D.
//  - M_Atlas_Trim: the posts and castings, from the model's 512 x 512 atlas
//    fitted to the player's own picture (the modeller's fit_paint and fit_beams):
//    the side castings carry the picture's edge colours, the posts its
//    struts' dark face and bright bevel, with grooves.
//  - M_Atlas_Hardware: the slider, its guide and stops, the canopy handle:
//    the same atlas, lit.
//  - M_Atlas_Cabin: floor, walls, seat, from the model's cabin atlas, lit (its
//    normal map is left out for now: optional, by the modeller's notes, until measured).
//  - M_Plain_Frame: plain dark metal. M_Glass: the glass, as the original
//    cockpit's. M_Glass_Rear (v25, build 100): the rear window, darker and
//    indigo (what is behind it multiplied), with glare streaks.
//  - M_Atlas_Airframe (v25, build 100): the hull's and the wing roots' own
//    metal, the model's embedded airframe_metal, lit as the hull is.
//  - M_Hull_texN, M_Hull_NoseDeck: the ship outside the glass, with the
//    player's own Pyro-GX textures (Rebirth hands their GL textures over,
//    dqvr_set_ship_textures); M_Hull_color0 plain. M_Hull_Cutter: not drawn.
//  - CP_Live_Lock's atlas face: the LOCK warning, its letters lit with the
//    colour the game's own LOCK shows in the live picture.
// Coordinates: glTF metres, Y up; Blender (x, y, z) = glTF (x, -z, y); the
// seat's space (Descent's axes) = (x, z, y) of Blender's: x right, y up, z
// forward, origin at the pilot's default eyes. The inside (CP_*) is scaled
// about E with the dashboard distance (as the original cockpit is placed);
// the outside (EXT_*) is the ship at the game's size (3.6 units a metre).
// The slider and the handle stay at rest.

#include "dqcockpit3d_load.inc"

// --- Drawing --------------------------------------------------------------------

const char *const cockpit3d_vs = R"(#version 300 es
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec3 a_normal;
layout(location = 3) in float a_gain;	// the cabin's shading (v20 on; 1 before), linear
uniform mat4 u_mvp;
uniform float u_scale;
uniform vec3 u_offset;
out vec3 v_pos;
out vec3 v_normal;
out vec2 v_uv;
out float v_gain;
void main()
{
	vec3 p = a_pos * u_scale + u_offset;	// the seat's space to the cockpit's (origin at E)
	gl_Position = u_mvp * vec4(p, 1.0);
	v_pos = p;
	v_normal = a_normal;
	v_uv = a_uv;
	v_gain = a_gain;
}
)";

const char *const cockpit3d_fs = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 v_pos;
in vec3 v_normal;
in vec2 v_uv;
in float v_gain;
uniform int u_mode;
uniform vec3 u_color;
uniform vec3 u_eye;
uniform vec4 u_proj;
uniform vec3 u_light;
uniform vec3 u_light_outside;
uniform float u_glass;
uniform float u_glare;
uniform vec3 u_glass_colour;
uniform vec3 u_glare_centre;	// (build 100) the rear window's middle (the cockpit's space) and its direction up the pane
uniform vec3 u_glare_up;
uniform float u_scale;
uniform sampler2D u_picture;	// the live picture (the HUD)
uniform sampler2D u_clean;	// the bays cleaned (alpha: how much)
uniform sampler2D u_albedo;	// an atlas or a ship texture
uniform vec2 u_lock[12];	// where the game's own LOCK is in the picture
// (Build 107) The hull's metal: the light around from +x, -x, +y, -y, +z, -z
// (the cockpit's axes; as the remastered cockpit's, times the light outside),
// the nearby lights (the cockpit's space), and how much it shines.
uniform vec3 u_ambient[6];
uniform int u_lights;
uniform vec4 u_light_pos[4];
uniform vec4 u_light_colour[4];
uniform float u_units_per_metre;
uniform float u_shine;
// (Build 110) The dashboard's screens: where they are in the picture (art
// pixels: rectangles, x0 y0 x1 y1, each with how much of the glass it takes
// and over how many pixels its edge fades in; build 113: nine, from four,
// with the shield's ellipse, centre and radii, apart), how strongly their
// glass catches the light (0: not at all), and how bright. The LOCK's face
// (build 113) takes it too, over its place in the atlas (u0 v0 u1 v1).
const int SCREEN_RECTS = 9;
uniform vec4 u_screens[SCREEN_RECTS];
uniform vec2 u_screen_style[SCREEN_RECTS];
uniform vec4 u_screen_oval;
uniform vec4 u_lock_box;
uniform vec2 u_screen_glass;	// the sheen, the glare's streaks
out vec4 o_color;
vec3 around(vec3 d)
{
	vec3 d2 = d * d;
	return d2.x * (d.x > 0.0 ? u_ambient[0] : u_ambient[1]) + d2.y * (d.y > 0.0 ? u_ambient[2] : u_ambient[3]) +
		d2.z * (d.z > 0.0 ? u_ambient[4] : u_ambient[5]);
}
// (Build 107; playtest: "the nose of the ship is important visually for
// realism ... metal shine, colored and specular lighting"): the ship's
// outside as plated metal. Lit by the light around it from each side (the
// level's own colours and where they come from), and by the nearby lights
// by Descent's rule (as the walls: colour over distance), each with a
// highlight; and the light around seen in it, more at a slant (Fresnel).
// Build 108 (playtest: "a little too bright and perfectly shiny, can you make
// it a little darker and a tad more gritty/worn, while still responding
// well to lights"; and "the keyed door lights ... does not cause any color
// response on the ship nose"): darker (METAL_DARK); worn: patches about
// 10 cm across duller and a little darker, and a grit about 1 cm across in
// its colour and shine (value noise on the hull's own space, so it stays
// on the hull); broader, weaker highlights and less of the light around
// seen in it; and a keyed door's coloured light (w 8 + how much) turns the
// light around towards its colour, as the walls' (dqgl's pixel_light).
// Build 110 (playtest: "the nose of the ship has good lighting but is too
// gritty and the texture 'swims' a lot as I move. Soften it down quite a
// bit. i don't want to see any swimming ... just do gentle flat texture in
// addition to the specular shine"): the grit is gone. At about a centimetre
// it was finer than a pixel where the nose is seen at a slant, and shader
// noise has no mipmaps: it shimmered with every movement of the head, in
// the colour and, worse, in the highlights' strength. The ship's own
// texture (mipmapped) is its surface now, with only a broad, faint wear
// (patches about half a metre across, WEAR_SIZE) in its gloss; the
// highlights a little broader (a smooth surface's), so they glide.
const float METAL_DARK = 0.8;
const float WEAR_SIZE = 2.0;	// (in the hull's space: 1 / metres)
// Build 111 (playtest: "now the ship nose looks good in terms of surface and
// lighting but it lacks texture, can you put some very gentle
// speckled/gritty texture - just a tiny bit ... But the lighting response is
// very cool so keep it"): a gentle speckle in the colour only (the gloss and
// highlights as they are: their grit was what shimmered), at two sizes
// (SPECKLE_FINE and SPECKLE_COARSE cells a metre: about 7 mm and 2.5 cm),
// each faded out where its cells come to under a few pixels (from the
// pixel's own footprint, fwidth: shader noise has no mipmaps), so it never
// swims: closer, and seen face on, it shows; at a slant it gives way to the
// ship's own (mipmapped) texture.
// Build 113 (playtest: "a tiny bit more texture on the nose of the ship as
// it still looks a tad too clean"): a little stronger (0.075 and 0.055,
// from 0.06 and 0.04), and a third size between them (SPECKLE_MEDIUM, about
// 1.1 cm), which still shows a little farther off than the fine one does.
// Build 115 (playtest: "even a bit more texture to the nose"): stronger
// again (0.1, 0.075, 0.075), the broad wear's mottling 0.1 (from 0.06), and
// the speckle in the shine too (SPECKLE_GLOSS: its highlight a little
// broken up, as on a worn painted surface).
const float SPECKLE_FINE = 150.0, SPECKLE_MEDIUM = 90.0, SPECKLE_COARSE = 40.0;
const float SPECKLE_FINE_AMOUNT = 0.1, SPECKLE_MEDIUM_AMOUNT = 0.075, SPECKLE_COARSE_AMOUNT = 0.075;
const float WEAR_MOTTLE = 0.1, SPECKLE_GLOSS = 1.5;
float grit_hash(vec3 p)
{
	p = fract(p * 0.3183099 + 0.1);
	p *= 17.0;
	return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float grit_noise(vec3 x)
{
	vec3 i = floor(x), f = fract(x);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(mix(grit_hash(i), grit_hash(i + vec3(1.0, 0.0, 0.0)), f.x),
			mix(grit_hash(i + vec3(0.0, 1.0, 0.0)), grit_hash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
		mix(mix(grit_hash(i + vec3(0.0, 0.0, 1.0)), grit_hash(i + vec3(1.0, 0.0, 1.0)), f.x),
			mix(grit_hash(i + vec3(0.0, 1.0, 1.0)), grit_hash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);
}
vec3 metal(vec3 n, vec3 base)
{
	vec3 view = normalize(u_eye - v_pos);
	vec3 q = v_pos / max(u_scale, 1e-3);
	float worn = smoothstep(0.3, 0.9, grit_noise(q * WEAR_SIZE));
	vec3 albedo = base * METAL_DARK * (1.0 - WEAR_MOTTLE * worn);
	// (Build 111) The speckle, each size faded as its cells near a pixel.
	vec3 fw = fwidth(q);
	float pixel = max(max(fw.x, fw.y), fw.z);	// (metres a pixel spans here)
	float fine = 1.0 - smoothstep(0.15, 0.4, pixel * SPECKLE_FINE);
	float medium = 1.0 - smoothstep(0.15, 0.4, pixel * SPECKLE_MEDIUM);
	float coarse = 1.0 - smoothstep(0.15, 0.4, pixel * SPECKLE_COARSE);
	float speckle = 0.0;
	if (fine > 0.0)
		speckle += SPECKLE_FINE_AMOUNT * fine * (2.0 * grit_noise(q * SPECKLE_FINE + vec3(3.1, 7.7, 1.3)) - 1.0);
	if (medium > 0.0)
		speckle += SPECKLE_MEDIUM_AMOUNT * medium * (2.0 * grit_noise(q * SPECKLE_MEDIUM + vec3(8.3, 4.6, 2.9)) - 1.0);
	if (coarse > 0.0)
		speckle += SPECKLE_COARSE_AMOUNT * coarse * (2.0 * grit_noise(q * SPECKLE_COARSE + vec3(5.9, 2.2, 8.4)) - 1.0);
	albedo *= 1.0 + speckle;
	float gloss = mix(0.95, 0.65, worn) * clamp(1.0 + SPECKLE_GLOSS * speckle, 0.5, 1.5);
	float power = mix(20.0, 14.0, worn);
	vec3 tint = vec3(1.0);
	vec3 lit_sum = vec3(0.0);
	vec3 shine = vec3(0.0);
	for (int i = 0; i < 4; ++i)
	{
		if (i >= u_lights)
			break;
		vec3 to = u_light_pos[i].xyz - v_pos;
		float dm = max(length(to), 1e-4);
		vec3 l = to / dm;
		float d = dm * u_units_per_metre, reach = u_light_pos[i].w, fade;
		float w = u_light_colour[i].w, amount = 0.0;
		if (w > 7.5)
		{
			amount = w - 8.0;
			w = 0.0;
		}
		if (w > 1.5)
		{
			d = (0.25 * d) * (0.25 * d);
			fade = 1.0 - smoothstep(0.0, reach, d);
		}
		else
			fade = clamp((reach - d) / (0.2 * reach), 0.0, 1.0);
		float near = 0.5 * (d + 4.0 + sqrt((d - 4.0) * (d - 4.0) + 1.0));
		vec3 lit = u_light_colour[i].rgb * (fade / near);
		if (amount > 0.0)
		{
			vec3 c = u_light_colour[i].rgb;
			c /= max(max(c.r, c.g), max(c.b, 1e-3));
			tint *= mix(vec3(1.0), c, min(amount * 4.0 * fade / near, 0.6));
		}
		float c = dot(n, l);
		lit_sum += lit * max(0.25 + 0.75 * c, 0.0);
		shine += lit * pow(max(dot(n, normalize(l + view)), 0.0), power) * step(0.0, c);
	}
	float facing = max(dot(n, view), 0.0);
	float fresnel = 0.04 + 0.96 * pow(1.0 - facing, 5.0);
	vec3 seen = around(reflect(-view, n)) * tint;
	vec3 diffuse = 0.75 * around(n) * tint + lit_sum;
	vec3 tinted = mix(vec3(1.0), albedo * 1.6, 0.55);	// metal: its highlights take some of its colour
	return albedo * diffuse + u_shine * gloss * tinted * (1.0 * shine + 0.22 * fresnel * seen);
}
// (Build 110; playtest: "is there a light graphical effect we can add for
// further realism, such as glare off of the two screens, middle screen and
// the energy indicators? Not too crazy but just subtle effect that makes it
// feel more like a screen vs the dashboard") Their glass: a faint sheen of
// the canopy above, stronger at a slant (Fresnel), and two soft streaks of
// light reflected in it that slide across as the head moves (where the eye's
// ray, mirrored by the glass, points: the canopy's bright panes between its
// struts); in the windshield's colour, as bright as the light outside.
// Build 111 (playtest: "i basically don't see much glare on the dashboard
// screens. Make it significantly stronger, especially on the main screens
// and center screen"): about three times as strong; the streaks a repeating
// pattern across the mirrored ray's direction (build 110's two fell on a
// screen only from some places of the head), so each screen shows one or
// two wherever the head is; the energy bars at 0.55 of the others;
// lighter (half way to white) and never under SCREEN_FLOOR of full light
// (the cabin's own light in the glass when the mine outside is dark).
// Build 113 (playtest: the energy and shield numbers, the LOCK and the key
// lights had none): those too, each rectangle with its own share and edge.
const float SCREEN_FLOOR = 0.4;
float screen_mask(vec2 a)
{
	float m = 0.0;
	for (int i = 0; i < SCREEN_RECTS; ++i)
	{
		vec2 inside = min(a - u_screens[i].xy, u_screens[i].zw - a);
		m = max(m, smoothstep(0.0, u_screen_style[i].y, min(inside.x, inside.y)) * u_screen_style[i].x);
	}
	m = max(m, 1.0 - smoothstep(0.85, 1.0, length((a - u_screen_oval.xy) / u_screen_oval.zw)));
	return m;
}
float lock_mask()
{
	vec2 q = (v_uv - u_lock_box.xy) / max(u_lock_box.zw - u_lock_box.xy, vec2(1e-4));
	vec2 e = min(q, 1.0 - q);
	return smoothstep(0.0, 0.06, min(e.x, e.y));
}
// (Build 117; playtest: the LOCK screen "does not seem to have glare") The
// glass is strongest where its reflection looks up at the canopy (up): the
// dashboard's screens face up and back, so they do; the LOCK's face stands
// on the left wall facing right, below the eye, so its reflection looks
// down and it had about a third as much (too little to see). up_least: the
// LOCK's taken as if its reflection looked up (1), the others' as before (0).
// (Build 118) And the LOCK's glass LOCK_GLASS times as strong as the
// others' (playtest: "add even more glare on the lock screen specifically").
// Only on its face (mode 8): build 118 also put glass on the projected art
// round it (CP_Live_Lock's other part, the panel above and around the
// face), which washed that panel out (playtest: "the texture on the panel
// above and around it got messed up"); build 119 leaves the panel as it was.
const float LOCK_GLASS = 1.8;
vec3 screen_glass(vec3 n, float m, float up_least)
{
	vec3 v = normalize(v_pos - u_eye);
	vec3 r = reflect(v, n);
	float slant = pow(1.0 - abs(dot(n, v)), 2.0);
	float up = max(smoothstep(-0.2, 0.6, r.y), up_least);
	float streaks = pow(0.5 + 0.5 * sin(r.x * 16.0 + r.y * 5.0 + 1.3), 8.0)
		+ 0.5 * pow(0.5 + 0.5 * sin(r.x * 9.0 - r.y * 4.0 + 0.4), 12.0);
	float a = m * (u_screen_glass.x * (0.4 + 0.6 * slant) * (0.4 + 0.6 * up) + u_screen_glass.y * streaks * (0.3 + 0.7 * up));
	return mix(u_glass_colour, vec3(1.0), 0.5) * max(u_light_outside, vec3(SCREEN_FLOOR)) * min(a, 0.35);
}
vec3 plain(vec3 n, vec3 base)
{
	// As the original cockpit's: light from ahead and a little above,
	// darker lower down.
	float wrap = 0.5 + 0.5 * dot(n, normalize(vec3(0.2, 0.35, -0.9)));
	return base * 1.15 * (0.4 + 0.6 * wrap) * mix(0.5, 1.0, smoothstep(-1.0, 0.1, v_pos.y / u_scale));
}
void main()
{
	vec3 n = normalize(v_normal);
	// Textures are sampled outside branches (their mipmap level needs the
	// neighbouring pixels): the picture where it falls, projected or mapped.
	float z = max(v_pos.z, 0.05);
	vec2 projected = vec2(v_pos.x / z * u_proj.x + u_proj.y, v_pos.y / z * u_proj.z + u_proj.w);
	vec2 art_uv = u_mode == 2 ? vec2(v_uv.x, 1.0 - v_uv.y) : projected;
	vec4 live = texture(u_picture, art_uv);
	vec4 clean = texture(u_clean, art_uv);
	vec3 picture = mix(live.rgb, clean.rgb, clean.a);
	vec3 albedo = texture(u_albedo, v_uv).rgb;
	if (u_mode == 5)
	{
		vec3 v = normalize(v_pos - u_eye);
		float grazing = pow(1.0 - abs(dot(n, v)), 3.0);
		// The glare's two streaks run diagonally across each pane: across the
		// windshield's width (x), as always; along the side windows (z,
		// build 81: they ran level there), rising forward so they cross the
		// front post, on about as much of the glass as on the windshield.
		float side = smoothstep(0.55, 0.85, abs(n.x));
		float d = v_pos.y + 0.55 * mix(v_pos.x, 0.10 - v_pos.z, side);
		float sheen = exp(-pow((d - 0.03) / 0.07, 2.0)) + 0.5 * exp(-pow((d + 0.14) / 0.035, 2.0));
		float a = clamp(u_glass * (1.0 + 0.94 * grazing) + u_glare * sheen, 0.0, 0.95);
		o_color = vec4(u_glass_colour * u_light * a, a);
		return;
	}
	if (u_mode == 9 || u_mode == 10)
	{
		// v25's rear window (build 100, playtest: "more dark/indigo (not
		// milky) tinted than the front windows and it should have a glare
		// effect too"): 9, what is seen through it is multiplied by its
		// colour (darker across it, more so at a slant); 10, then its own
		// faint sheen and two glare streaks across it, diagonally, as on the
		// windshield.
		vec3 v = normalize(v_pos - u_eye);
		float grazing = pow(1.0 - abs(dot(n, v)), 3.0);
		if (u_mode == 9)
		{
			o_color = vec4(u_glass_colour * (1.0 - 0.3 * grazing), 1.0);
			return;
		}
		vec3 rel = v_pos - u_glare_centre;
		float d = (dot(rel, u_glare_up) + 0.55 * rel.x) / max(u_scale, 0.1);
		float sheen = exp(-pow((d - 0.02) / 0.05, 2.0)) + 0.5 * exp(-pow((d + 0.09) / 0.025, 2.0));
		float a = clamp(u_glass * (1.0 + 0.94 * grazing) + u_glare * sheen, 0.0, 0.6);
		o_color = vec4(u_glass_colour * u_light * a, a);
		return;
	}
	vec3 color;
	if (u_mode == 1 || u_mode == 2)
		color = picture * u_light;
	else if (u_mode == 3)
		color = albedo * u_light;
	else if (u_mode == 4)
		color = plain(n, albedo) * u_light;
	else if (u_mode == 6)
		color = metal(n, albedo);
	else if (u_mode == 7)
		color = metal(n, u_color);
	else if (u_mode == 8)
	{
		// The LOCK: its letters (the atlas's light ink) take the colour of
		// the game's own LOCK in the live picture while that is lit.
		vec3 lit = vec3(0.0);
		for (int i = 0; i < 12; ++i)
		{
			vec3 s = texture(u_picture, u_lock[i]).rgb;
			if (dot(s, vec3(0.3, 0.59, 0.11)) > dot(lit, vec3(0.3, 0.59, 0.11)))
				lit = s;
		}
		float state = smoothstep(0.3, 0.45, dot(lit, vec3(0.3, 0.59, 0.11)));
		float glyph = smoothstep(0.085, 0.21, albedo.r);
		color = mix(albedo * u_light, lit, state * glyph);
	}
	else
		color = plain(n, u_color) * u_light;
	// The cabin's shading (v20, the modeller's notes: a linear gain on the
	// albedo, once): this shader's colours are as displayed, so as such.
	color *= pow(clamp(v_gain, 0.0, 1.0), 1.0 / 2.2);
	// (Build 110) The screens' glass, over what they show; the LOCK's face
	// (build 113) all over.
	if ((u_mode == 1 || u_mode == 2 || u_mode == 8) && u_screen_glass.x + u_screen_glass.y > 0.0)
	{
		float lock = u_mode == 8 ? 1.0 : 0.0;
		float m = u_mode == 8 ? lock_mask() : screen_mask(vec2(art_uv.x * 320.0, (1.0 - art_uv.y) * 200.0));
		if (m > 0.0)
			color += screen_glass(n, m, lock) * mix(1.0, LOCK_GLASS, lock);
	}
	o_color = vec4(color, 1.0);
}
)";

GLuint program = 0;
EGLContext program_context = EGL_NO_CONTEXT;
GLint u_mvp = -1, u_scale = -1, u_offset = -1, u_mode = -1, u_color = -1, u_eye = -1, u_proj = -1, u_light = -1,
	u_light_outside = -1, u_glass = -1, u_glare = -1, u_glass_colour = -1, u_picture = -1, u_clean = -1, u_albedo = -1, u_lock = -1,
	u_glare_centre = -1, u_glare_up = -1, u_ambient = -1, u_lights = -1, u_light_pos = -1, u_light_colour = -1, u_units_per_metre = -1,
	u_shine = -1, u_screens = -1, u_screen_style = -1, u_screen_oval = -1, u_lock_box = -1, u_screen_glass = -1;

bool ensure_program()
{
	const EGLContext context = eglGetCurrentContext();
	if (program && program_context == context)
		return true;
	const GLuint v = compile_shader(GL_VERTEX_SHADER, cockpit3d_vs);
	const GLuint f = compile_shader(GL_FRAGMENT_SHADER, cockpit3d_fs);
	program = glCreateProgram();
	glAttachShader(program, v);
	glAttachShader(program, f);
	glBindAttribLocation(program, 0, "a_pos");
	glLinkProgram(program);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		char log[512] = {};
		glGetProgramInfoLog(program, sizeof(log), nullptr, log);
		session_log("cockpit: the cockpit model's shader failed to link: %s", log);
		program = 0;
		return false;
	}
	const auto at = [](const char *name) { return glGetUniformLocation(program, name); };
	u_mvp = at("u_mvp");
	u_scale = at("u_scale");
	u_offset = at("u_offset");
	u_mode = at("u_mode");
	u_color = at("u_color");
	u_eye = at("u_eye");
	u_proj = at("u_proj");
	u_light = at("u_light");
	u_light_outside = at("u_light_outside");
	u_glass = at("u_glass");
	u_glare = at("u_glare");
	u_glass_colour = at("u_glass_colour");
	u_glare_centre = at("u_glare_centre");
	u_glare_up = at("u_glare_up");
	u_picture = at("u_picture");
	u_clean = at("u_clean");
	u_albedo = at("u_albedo");
	u_lock = at("u_lock");
	u_ambient = at("u_ambient");
	u_lights = at("u_lights");
	u_light_pos = at("u_light_pos");
	u_light_colour = at("u_light_colour");
	u_units_per_metre = at("u_units_per_metre");
	u_shine = at("u_shine");
	u_screens = at("u_screens");
	u_screen_style = at("u_screen_style");
	u_screen_oval = at("u_screen_oval");
	u_lock_box = at("u_lock_box");
	u_screen_glass = at("u_screen_glass");
	program_context = context;
	return true;
}

// --- Invulnerable: the force field (build 97) ---------------------------------
// dqvr.cpp's "Invulnerable" and dqcockpit3d_load.inc's build_force_field say
// what and why. The skin: translucent blue-white, much brighter where it
// turns away from you (so the ship and the posts wear a halo), veins of
// energy flowing through it, swells travelling over it, breathing gently
// (1.2 s; build 125: it pulsed down to a tenth, which read as blinking);
// fainter on the glass's skin, which lies across the view. Laid over what is
// there as light is (screen: it brightens, never burns out to white). As it
// ends (after blinking in its last 4 s, as the gauge does), it breaks up, its
// edges burning, its sparkles thrown off; as it comes on, the same run
// backwards (build 99; build 97 had a bright wave from the nose back), then a
// flare. The sparkles: points that twinkle a
// while and rest (each its own period and share of it), drifting off the
// skin, specks, glints and a few stars with rays, added to what is there.
// Build 99, playtest: "have the sparkles be a little bit more pixelated to match
// the graphics style of the game ... (not too much)": each drawn as a grid of
// square cells about DUST_CELL across (an odd number, so one is the middle;
// each cell one sample of the sparkle at its middle), so glints are small
// clusters of pixels and stars pixel crosses; one too small on the screen
// for its cells to be at least 1.2 pixels, or under three cells (most
// specks), drawn smooth as before.
const char *const field_vs = R"(#version 300 es
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in float a_kind;
layout(location = 3) in float a_edge;	// (build 100) 0 at an open edge .. 1 away from them
uniform mat4 u_mvp;
uniform float u_scale;
uniform vec3 u_offset;
out vec3 v_pos;
out vec3 v_seat;
out vec3 v_normal;
out float v_kind;
out float v_edge;
void main()
{
	vec3 p = a_pos * u_scale + u_offset;
	gl_Position = u_mvp * vec4(p, 1.0);
	v_pos = p;
	v_seat = a_pos;
	v_normal = a_normal;
	v_kind = a_kind;
	v_edge = a_edge;
}
)";

const char *const field_fs = R"(#version 300 es
precision highp float;
in vec3 v_pos;
in vec3 v_seat;
in vec3 v_normal;
in float v_kind;
in float v_edge;
uniform vec3 u_eye;
uniform float u_time;	// the game's seconds (wrapped)
uniform float u_strength;
uniform float u_since_on;	// seconds since it came together (its flare)
uniform float u_ending;	// 0, or how far through its ending (0..1); coming together, 1 to 0
out vec4 o_color;
float hash(vec3 p)
{
	p = fract(p * 0.3183099 + 0.1);
	p *= 17.0;
	return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float noise(vec3 x)
{
	vec3 i = floor(x);
	vec3 f = fract(x);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(mix(hash(i), hash(i + vec3(1.0, 0.0, 0.0)), f.x), mix(hash(i + vec3(0.0, 1.0, 0.0)), hash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
		mix(mix(hash(i + vec3(0.0, 0.0, 1.0)), hash(i + vec3(1.0, 0.0, 1.0)), f.x), mix(hash(i + vec3(0.0, 1.0, 1.0)), hash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);
}
void main()
{
	vec3 n = normalize(v_normal);
	vec3 v = normalize(v_pos - u_eye);
	float rim = 1.0 - abs(dot(n, v));
	float fres = rim * rim;
	// Veins of energy flowing through it, and slower swells over it.
	vec3 q = v_seat * 7.0;
	float f = sin(q.x * 1.3 + q.z * 0.5 + u_time * 1.9) + sin(q.y * 1.7 - q.x * 0.6 - u_time * 1.4) + sin(q.z * 1.1 + q.y * 0.7 + u_time * 2.3);
	float vein = 1.0 - smoothstep(0.0, 0.35, abs(f));
	float swell = 0.5 + 0.5 * sin(dot(v_seat, vec3(3.1, 4.3, 2.2)) - u_time * 2.6);
	// (Build 125; playtest: the skin "immediately starts blinking", as if
	// running out: its pulse dipped to a tenth.) A gentle breathing now,
	// so only the last 4 s blink (u_strength).
	float pulse = 0.88 + 0.12 * sin(u_time * 5.236);
	bool glass = v_kind > 0.5 && v_kind < 1.5;
	float level = glass ? 0.06 + 0.32 * fres + 0.22 * vein * (0.35 + 0.65 * swell)
		: 0.12 + 0.75 * fres + 0.32 * vein * (0.35 + 0.65 * swell);
	level *= pulse;
	// Come together: a flare.
	level *= 1.0 + 1.3 * exp(-u_since_on * 3.5);
	vec3 colour = mix(vec3(0.30, 0.55, 1.0), vec3(0.85, 0.95, 1.0), clamp(fres * 0.8 + vein * 0.5, 0.0, 1.0));
	// Ending: it breaks up, its edges burning (coming on, the same backwards).
	if (u_ending > 0.0)
	{
		float d = 0.65 * noise(v_seat * 16.0 + vec3(0.0, u_time * 0.5, 0.0)) + 0.35 * noise(v_seat * 47.0);
		float cut = u_ending * 1.1;
		if (d < cut)
			discard;
		float edge = 1.0 - smoothstep(0.0, 0.08, d - cut);
		level = level * (1.0 - 0.5 * u_ending) + 1.5 * edge;
		colour = mix(colour, vec3(1.0), edge);
	}
	o_color = vec4(colour * clamp(level * u_strength, 0.0, 1.0) * v_edge, 0.0);
}
)";

const char *const dust_vs = R"(#version 300 es
#define DUST_CELL 0.003
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_seed;	// seed 0..1, size (metres)
uniform mat4 u_mvp;
uniform float u_scale;
uniform vec3 u_offset;
uniform float u_time;
uniform float u_strength;
uniform float u_burst;	// 1 as it has come together, to 0 over 1.2 s: more of them, bigger
uniform float u_ending;
uniform float u_pixels;	// pixels a metre at a metre
uniform float u_largest;	// the largest point the GPU draws
out float v_bright;
out float v_rays;
flat out float v_cells;	// cells across (odd), or 0: smooth
void main()
{
	float s = a_seed.x;
	float period = 0.6 + 1.8 * fract(s * 7.13);
	float duty = min(0.35 + 0.25 * fract(s * 3.71) + 0.35 * u_burst + u_ending, 1.0);
	float x = fract(u_time / period + fract(s * 13.7)) / duty;
	if (u_ending > 0.0)
		x = 0.5 + 0.5 * u_ending;
	if (x >= 1.0 || u_strength <= 0.0)
	{
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
		gl_PointSize = 1.0;
		v_bright = 0.0;
		v_rays = 0.0;
		v_cells = 0.0;
		return;
	}
	vec3 n = normalize(a_normal);
	vec3 t1 = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
	vec3 t2 = cross(n, t1);
	float angle = 6.2831853 * fract(s * 5.3);
	vec3 drift = (cos(angle) * t1 + sin(angle) * t2) * ((0.02 + 0.04 * fract(s * 2.9)) * x + 0.12 * u_ending)
		+ n * (0.012 * x + 0.3 * u_ending * fract(s * 8.1 + 0.3));
	gl_Position = u_mvp * vec4((a_pos + drift) * u_scale + u_offset, 1.0);
	float env = sin(3.14159265 * x);
	env *= env;
	float twinkle = 0.55 + 0.45 * sin(x * 25.0 + s * 40.0);
	v_bright = env * twinkle * u_strength * (1.0 - u_ending) * (1.0 - u_ending);
	float size = a_seed.y * (1.0 + 0.5 * u_burst);
	float pixels = clamp(size * u_pixels / max(gl_Position.w, 0.05), 1.0, u_largest);
	gl_PointSize = pixels;
	v_rays = smoothstep(0.012, 0.025, size);
	float cells = min(size / DUST_CELL, pixels / 1.2);
	v_cells = cells < 3.0 ? 0.0 : 2.0 * floor((cells - 1.0) * 0.5) + 1.0;
}
)";

const char *const dust_fs = R"(#version 300 es
precision mediump float;
in float v_bright;
in float v_rays;
flat in float v_cells;
out vec4 o_color;
void main()
{
	vec2 c = gl_PointCoord * 2.0 - 1.0;
	if (v_cells > 0.0)
		c = (floor(gl_PointCoord * v_cells) + 0.5) / v_cells * 2.0 - 1.0;
	float r2 = dot(c, c);
	float core = exp(-r2 * 16.0);
	float halo = 0.35 * exp(-r2 * 4.0);
	float rays = (exp(-abs(c.x) * 10.0) * exp(-c.y * c.y * 2.0) + exp(-abs(c.y) * 10.0) * exp(-c.x * c.x * 2.0)) * 0.8 * v_rays;
	float a = (core + halo + rays) * v_bright;
	o_color = vec4(mix(vec3(0.6, 0.8, 1.0), vec3(1.0), core) * a, 0.0);
}
)";

GLuint link_program(const char *vs, const char *fs, const char *what)
{
	const GLuint v = compile_shader(GL_VERTEX_SHADER, vs);
	const GLuint f = compile_shader(GL_FRAGMENT_SHADER, fs);
	GLuint p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		char log[512] = {};
		glGetProgramInfoLog(p, sizeof(log), nullptr, log);
		session_log("cockpit: the force field's %s shader failed to link: %s", what, log);
		glDeleteProgram(p);
		p = 0;
	}
	return p;
}

GLuint field_program = 0, dust_program = 0;
EGLContext field_context = EGL_NO_CONTEXT;
GLint uf_mvp = -1, uf_scale = -1, uf_offset = -1, uf_eye = -1, uf_time = -1, uf_strength = -1, uf_since_on = -1, uf_ending = -1;
GLint ud_mvp = -1, ud_scale = -1, ud_offset = -1, ud_time = -1, ud_strength = -1, ud_burst = -1, ud_ending = -1, ud_pixels = -1, ud_largest = -1;
float largest_point = 64;

bool ensure_field_programs()
{
	const EGLContext context = eglGetCurrentContext();
	if (field_program && dust_program && field_context == context)
		return true;
	static bool failed = false;
	if (failed)
		return false;
	field_program = link_program(field_vs, field_fs, "skin's");
	dust_program = link_program(dust_vs, dust_fs, "sparkles'");
	if (!field_program || !dust_program)
	{
		failed = true;
		return false;
	}
	const auto at = [](GLuint p, const char *name) { return glGetUniformLocation(p, name); };
	uf_mvp = at(field_program, "u_mvp");
	uf_scale = at(field_program, "u_scale");
	uf_offset = at(field_program, "u_offset");
	uf_eye = at(field_program, "u_eye");
	uf_time = at(field_program, "u_time");
	uf_strength = at(field_program, "u_strength");
	uf_since_on = at(field_program, "u_since_on");
	uf_ending = at(field_program, "u_ending");
	ud_mvp = at(dust_program, "u_mvp");
	ud_scale = at(dust_program, "u_scale");
	ud_offset = at(dust_program, "u_offset");
	ud_time = at(dust_program, "u_time");
	ud_strength = at(dust_program, "u_strength");
	ud_burst = at(dust_program, "u_burst");
	ud_ending = at(dust_program, "u_ending");
	ud_pixels = at(dust_program, "u_pixels");
	ud_largest = at(dust_program, "u_largest");
	GLfloat range[2] = {1, 64};
	glGetFloatv(GL_ALIASED_POINT_SIZE_RANGE, range);
	largest_point = std::clamp(range[1], 1.0f, 128.0f);
	field_context = context;
	return true;
}

/* Draw the force field (both skins, then their sparkles) over what the
 * cockpit drew: depth tested against it (the cabin, the posts and the
 * ship's own parts hide what is behind them), writing none; the glow's
 * marks (alpha) left as they are. pixels: the eye's pixels a metre at a
 * metre. */
void draw_force_field(const Mat4 &mvp, const float eye[3], const float inside_scale, const float outside_scale, const FieldNow &now, const float pixels)
{
	if (!ensure_field_programs())
		return;
	const GLboolean blend = glIsEnabled(GL_BLEND);
	GLint src_rgb, dst_rgb, src_alpha, dst_alpha;
	glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
	glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
	glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
	glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
	GLboolean depth_mask;
	glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
	glEnable(GL_BLEND);
	glDepthMask(GL_FALSE);
	// The skins' attributes are 0 to 3 (3: build 100's edge fade), the
	// sparkles' 0 to 2: the 3rd is turned off before them (it points into a
	// skin's buffer, shorter than theirs: a GPU may read it whether used or
	// not; draw() turns it off after anyway).
	const float time = static_cast<float>(std::fmod(invulnerable.time, 3600.0));
	const auto place = [&](GLint u_scale_at, GLint u_offset_at, int group) {
		const float scale = group == 1 ? outside_scale : inside_scale;
		glUniform1f(u_scale_at, scale);
		if (group == 1)
			glUniform3f(u_offset_at, -E_SEAT[0], -E_SEAT[1], -E_SEAT[2]);
		else
			glUniform3f(u_offset_at, -E_SEAT[0] * scale, -E_SEAT[1] * scale, -E_SEAT[2] * scale);
	};
	// The skins: laid over as light (screen).
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ZERO, GL_ONE);
	glUseProgram(field_program);
	glUniformMatrix4fv(uf_mvp, 1, GL_FALSE, mvp.data());
	glUniform3f(uf_eye, eye[0], eye[1], eye[2]);
	glUniform1f(uf_time, time);
	glUniform1f(uf_strength, now.strength);
	glUniform1f(uf_since_on, now.since_on);
	glUniform1f(uf_ending, now.ending);
	constexpr GLsizei FIELD_STRIDE = FIELD_FLOATS * sizeof(GLfloat), DUST_STRIDE = DUST_FLOATS * sizeof(GLfloat);
	for (int group = 0; group < 2; ++group)
	{
		if (!model.field_vertices[static_cast<size_t>(group)])
			continue;
		place(uf_scale, uf_offset, group);
		glBindBuffer(GL_ARRAY_BUFFER, model.field_buffer[static_cast<size_t>(group)]);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, FIELD_STRIDE, nullptr);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, FIELD_STRIDE, reinterpret_cast<const void *>(3 * sizeof(GLfloat)));
		glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, FIELD_STRIDE, reinterpret_cast<const void *>(6 * sizeof(GLfloat)));
		glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, FIELD_STRIDE, reinterpret_cast<const void *>(7 * sizeof(GLfloat)));
		glEnableVertexAttribArray(3);
		glDrawArrays(GL_TRIANGLES, 0, model.field_vertices[static_cast<size_t>(group)]);
	}
	glDisableVertexAttribArray(3);
	// The sparkles: added.
	glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
	glUseProgram(dust_program);
	glUniformMatrix4fv(ud_mvp, 1, GL_FALSE, mvp.data());
	glUniform1f(ud_time, time);
	glUniform1f(ud_strength, now.strength);
	glUniform1f(ud_burst, std::clamp(1 - now.since_on / 1.2f, 0.0f, 1.0f));
	glUniform1f(ud_ending, now.ending);
	glUniform1f(ud_pixels, pixels);
	glUniform1f(ud_largest, largest_point);
	for (int group = 0; group < 2; ++group)
	{
		if (!model.dust_points[static_cast<size_t>(group)])
			continue;
		place(ud_scale, ud_offset, group);
		glBindBuffer(GL_ARRAY_BUFFER, model.dust_buffer[static_cast<size_t>(group)]);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, DUST_STRIDE, nullptr);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, DUST_STRIDE, reinterpret_cast<const void *>(3 * sizeof(GLfloat)));
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, DUST_STRIDE, reinterpret_cast<const void *>(6 * sizeof(GLfloat)));
		glDrawArrays(GL_POINTS, 0, model.dust_points[static_cast<size_t>(group)]);
	}
	glDepthMask(depth_mask);
	glBlendFuncSeparate(static_cast<GLenum>(src_rgb), static_cast<GLenum>(dst_rgb), static_cast<GLenum>(src_alpha), static_cast<GLenum>(dst_alpha));
	if (!blend)
		glDisable(GL_BLEND);
	glUseProgram(program);
}

// flipped: rows from the bottom, as the HUD's picture is (the cleaned bays,
// sampled where the picture is); else from the top, as glTF's coordinates
// count them.
GLuint upload_texture(const Picture &p, bool mipmaps, GLuint texture = 0, bool flipped = false)
{
	if (!texture)
		glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	std::vector<unsigned char> rows;
	if (flipped)
	{
		const size_t row = static_cast<size_t>(p.width) * 4;
		rows.resize(p.rgba.size());
		for (int y = 0; y < p.height; ++y)
			std::memcpy(&rows[static_cast<size_t>(y) * row], &p.rgba[static_cast<size_t>(p.height - 1 - y) * row], row);
	}
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.width, p.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, flipped ? rows.data() : p.rgba.data());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (mipmaps)
		glGenerateMipmap(GL_TEXTURE_2D);
	return texture;
}

// The model's buffers and textures, for this context.
bool ensure_gl()
{
	const EGLContext context = eglGetCurrentContext();
	if (model.context == context)
		return true;
	// A new context: what was made for another is gone with it.
	for (Batch &b : model.batches)
	{
		glGenBuffers(1, &b.buffer);
		glBindBuffer(GL_ARRAY_BUFFER, b.buffer);
		glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(b.data.size() * sizeof(float)), b.data.data(), GL_STATIC_DRAW);
		b.vertices = static_cast<GLsizei>(b.data.size() / VERTEX_FLOATS);
	}
	// The force field's skins and sparkles (build 97).
	for (size_t group = 0; group < 2; ++group)
	{
		glGenBuffers(1, &model.field_buffer[group]);
		glBindBuffer(GL_ARRAY_BUFFER, model.field_buffer[group]);
		glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(model.field[group].size() * sizeof(float)), model.field[group].data(), GL_STATIC_DRAW);
		model.field_vertices[group] = static_cast<GLsizei>(model.field[group].size() / FIELD_FLOATS);
		glGenBuffers(1, &model.dust_buffer[group]);
		glBindBuffer(GL_ARRAY_BUFFER, model.dust_buffer[group]);
		glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(model.dust[group].size() * sizeof(float)), model.dust[group].data(), GL_STATIC_DRAW);
		model.dust_points[group] = static_cast<GLsizei>(model.dust[group].size() / DUST_FLOATS);
	}
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	model.trim_texture = upload_texture(model.art_ready ? model.trim_fitted : model.trim_template, true);
	model.cabin_texture = upload_texture(model.cabin, true);
	if (!model.airframe.rgba.empty())
		model.airframe_texture = upload_texture(model.airframe, true);	// (v25)
	Picture none;
	none.width = none.height = 1;
	none.rgba = {0, 0, 0, 0};
	model.clean_texture = upload_texture(model.art_ready ? model.clean : none, false, 0, true);
	model.art_uploaded = model.art_ready;
	model.context = context;
	return true;
}

// The cockpit model (build 122): the final one, carried in the app
// (BUNDLED_MODEL, read through SDL from the APK's assets); a cockpit.glb
// beside descent.hog (or in its cockpits/ folder) takes its place, for a
// model swapped in later. No menu chooses: one file, looked for once.
constexpr const char *BUNDLED_MODEL = "cockpit/Pyro-GX-cockpit-v31.glb";
constexpr const char *ASSET_PREFIX = "asset:";
std::vector<std::string> files;
bool files_known = false;
const std::vector<std::string> &known_files(bool refresh)
{
	if (refresh || !files_known)
	{
		files.clear();
		for (const std::string &path : model_files())
		{
			std::string name = path.substr(path.rfind('/') + 1);
			for (char &c : name)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			if (name == "cockpit.glb")
				files = {path};
		}
		if (files.empty())
			files = {std::string(ASSET_PREFIX) + BUNDLED_MODEL};
		files_known = true;
		session_log("cockpit: the model %s (%s)", files[0].c_str(), model_search.c_str());
	}
	return files;
}

// Another model chosen: the one loaded goes (its GL things with it, if they
// were made in this context).
void unload_model()
{
	if (model.context == eglGetCurrentContext())
	{
		for (Batch &b : model.batches)
			if (b.buffer)
				glDeleteBuffers(1, &b.buffer);
		for (size_t group = 0; group < 2; ++group)
		{
			if (model.field_buffer[group])
				glDeleteBuffers(1, &model.field_buffer[group]);
			if (model.dust_buffer[group])
				glDeleteBuffers(1, &model.dust_buffer[group]);
		}
		const GLuint textures[4] = {model.trim_texture, model.cabin_texture, model.clean_texture, model.airframe_texture};
		glDeleteTextures(model.airframe_texture ? 4 : 3, textures);
	}
	model = Model();
}

// How far ahead of the ship's centre the loaded model's nose reaches, in
// game units; 0 if it isn't loaded or has none.
float nose_units()
{
	return model.loaded ? model.nose * GAME_UNITS_PER_METRE : 0;
}

// Draw the chosen model for this eye; false if it can't be (the original is
// drawn then). Which one is read after the list is (build 84: before, a
// choice the list had just moved, by its file's name, was looked for at its
// old place for a frame: "not on the headset").
bool draw(int eye)
{
	if (!hud.ready || hud.context != eglGetCurrentContext() || hud_view.w <= 0 || hud_view.h <= 0)
		return false;
	const std::vector<std::string> &list = known_files(false);
	const int index = settings.cockpit_model - 2;
	const std::string wanted = index >= 0 && static_cast<size_t>(index) < list.size() ? list[static_cast<size_t>(index)] : std::string();
	if (model.tried && model.file != wanted)
		unload_model();
	if (!model.tried)
		load_model(wanted);
	if (!model.loaded || !ensure_program() || !ensure_gl())
		return false;
	// The force field's shaders made with the model's buffers, as the level
	// loads (build 99): build 98's session had a 49 ms frame where they were
	// first made, as the field first came on (whose start is now watched).
	ensure_field_programs();
	// The picture: the model's parts made from it once it is read back (the
	// original cockpit's readback, which it shares).
	const bool art_current = model.art_ready && model.art_view == hud_view && model.art_width == hud.width && model.art_height == hud.height;
	if (!art_current && !cockpit_pixels.empty() && cockpit_pixels_view == hud_view && cockpit_pixels_width == hud.width &&
		cockpit_pixels_height == hud.height)
	{
		take_picture(cockpit_pixels, cockpit_pixels_width, cockpit_pixels_height);
		model.art_view = hud_view;
		model.art_width = hud.width;
		model.art_height = hud.height;
		session_log("cockpit: the cockpit model's trim and bays made from the picture (%dx%d)", hud.width, hud.height);
		if (cockpit.built && cockpit.view == hud_view)
			cockpit_pixels.clear();	// the original needs it no longer
	}
	else if (!art_current && cockpit.built && cockpit_pixels.empty())
		cockpit_need_pixels = true;
	// The original cockpit's layout: its projection and its text on the glass.
	if (!ensure_shell_program() || !cockpit_ready())
		return false;
	if (model.art_ready && !model.art_uploaded)
	{
		upload_texture(model.trim_fitted, true, model.trim_texture);
		upload_texture(model.clean, false, model.clean_texture, true);
		model.art_uploaded = true;
	}

	const dqvr_settings_t &set = *dqvr_settings();
	const float lift = -set.cockpit_eye_height, back = set.cockpit_eye_forward;
	Mat4 placed = IDENTITY;
	placed[13] = lift;
	placed[14] = -back;
	const Mat4 mvp = mul(seat_to_clip(eye), placed);
	dqvr_eye_view_t view;
	dqvr_eye_view(eye, &view);

	GLboolean depth_mask, scissor = glIsEnabled(GL_SCISSOR_TEST), cull = glIsEnabled(GL_CULL_FACE);
	GLint depth_func, active_texture;
	glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
	glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_CULL_FACE);	// the model's winding is turned by the change of axes: both sides drawn
	glDepthMask(GL_TRUE);
	cockpit_clear_depth();
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	cockpit_solid_blend();

	const HudView &v = cockpit.view;
	const float s = v.aspect * v.h / v.w;
	const float kx = v.zoom / (s <= 1 ? s : 1), ky = v.zoom / (s <= 1 ? 1 : 1 / s);
	const float cx = v.x + v.w / 2.0f, cy = v.y + v.h / 2.0f;
	glUseProgram(program);
	glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp.data());
	glUniform3f(u_eye, view.position[0], view.position[1] - lift, view.position[2] + back);
	glUniform4f(u_proj, v.w / 2.0f / kx / cockpit.width, cx / cockpit.width, v.h / 2.0f / ky / cockpit.height, 1 - cy / cockpit.height);
	const auto inside_light = cockpit_light_inside(), outside_light = cockpit_light_outside();
	glUniform3f(u_light, inside_light[0], inside_light[1], inside_light[2]);
	glUniform3f(u_light_outside, outside_light[0], outside_light[1], outside_light[2]);
	// (Build 107) The hull's metal (metal() in cockpit3d_fs): the light around
	// from each side (the remastered cockpit's, times the light outside),
	// the four strongest nearby lights, its shine (the walls' setting).
	{
		const auto cube = cabin_light::ambient_cube(eye_world[eye & 1].eye, view);
		float ambient[18];
		for (int d = 0; d < 6; ++d)
			for (int c = 0; c < 3; ++c)
				ambient[d * 3 + c] = (cabin_light::cockpit_ambient_samples.empty() ? cabin_light::TYPICAL_CUBE[static_cast<size_t>(d)] : cube[static_cast<size_t>(d)][static_cast<size_t>(c)]) *
					outside_light[static_cast<size_t>(c)];
		glUniform3fv(u_ambient, 6, ambient);
		const V3 eye_pos{view.position[0], view.position[1] - lift, view.position[2] + back};
		float pos[32], colour[32];
		const int count = cabin_light::near_cockpit_lights(view, eye_pos, 4, pos, colour);
		glUniform1i(u_lights, count);
		glUniform4fv(u_light_pos, 4, pos);
		glUniform4fv(u_light_colour, 4, colour);
		glUniform1f(u_units_per_metre, set.units_per_meter);
		glUniform1f(u_shine, set.pixel_lighting ? set.shine : 0.0f);
	}
	glUniform1f(u_glass, set.glass_tint);
	glUniform3fv(u_glass_colour, 1, GLASS_COLOUR);
	glUniform1f(u_glare, set.glass_glare);
	// (Build 110) The screens' glass (cockpit3d_fs's screen_glass): where they
	// are in Descent 1's cockpit picture (its black windows, measured on
	// the developer's copy: the energy bars, the weapon screens, the shield's round
	// screen; Rebirth's gauges.cpp places the gauges there). Build 113: the
	// energy and shield numbers (gauges.cpp's numerical gauge at 154, 130:
	// its two windows) and the three key lights (11 x 7 each, at 45, 152;
	// 44, 162; 43, 172) too, with a 1-pixel edge (they are small), and the
	// LOCK's face (its atlas box); as strong as the Screen glare setting
	// says, apart from the windows' tint and glare (until build 112 it
	// followed them).
	{
		static constexpr float SCREENS[9][4] = {
			{70, 131, 134, 139}, {190, 131, 254, 139},	// the energy bars
			{63, 151, 120, 194}, {203, 151, 264, 194},	// the weapon screens
			{155, 131, 172, 139}, {155, 144, 172, 151},	// the energy and shield numbers
			{45, 152, 56, 159}, {44, 162, 55, 169}, {43, 172, 54, 179},	// the blue, gold and red keys
		};
		static constexpr float STYLE[9][2] = {	// how much of the glass, its edge (pixels)
			{0.55f, 2}, {0.55f, 2}, {1, 2}, {1, 2}, {1, 1}, {1, 1}, {0.8f, 1}, {0.8f, 1}, {0.8f, 1},
		};
		glUniform4fv(u_screens, 9, &SCREENS[0][0]);
		glUniform2fv(u_screen_style, 9, &STYLE[0][0]);
		glUniform4f(u_screen_oval, 163, 178, 25, 13);	// the shield's (an ellipse: centre, radii)
		glUniform4fv(u_lock_box, 1, model.lock_uv);
		glUniform2f(u_screen_glass, SCREEN_SHEEN * DEFAULTS.glass_tint * set.screen_glare, SCREEN_GLARE * DEFAULTS.glass_glare * set.screen_glare);
	}
	// The game's LOCK in the picture: 12 points over its letters (art pixels).
	{
		static constexpr float QUAD[4][2] = {{4.5f, 174.5f}, {27.0f, 165.5f}, {29.0f, 181.0f}, {7.0f, 193.0f}};
		float points[24];
		int k = 0;
		for (const float t : {0.3f, 0.5f, 0.7f})
			for (const float u : {0.2f, 0.4f, 0.6f, 0.8f})
			{
				float a[2];
				for (int c = 0; c < 2; ++c)
				{
					const float top = QUAD[0][c] + (QUAD[1][c] - QUAD[0][c]) * u, bottom = QUAD[3][c] + (QUAD[2][c] - QUAD[3][c]) * u;
					a[c] = top + (bottom - top) * t;
				}
				points[k++] = a[0] / 320;
				points[k++] = 1 - a[1] / 200;
			}
		glUniform2fv(u_lock, 12, points);
	}
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, model.clean_texture);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, hud.texture);
	glUniform1i(u_picture, 0);
	glUniform1i(u_clean, 1);
	glUniform1i(u_albedo, 2);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glEnableVertexAttribArray(2);
	glEnableVertexAttribArray(3);
	// The inside, scaled about E with the dashboard's distance; the outside
	// at the game's size (in the seat's space, then to the cockpit's).
	const float inside_scale = set.dashboard_distance / DEFAULT_DASHBOARD;
	const float outside_scale = GAME_UNITS_PER_METRE / std::max(set.units_per_meter, 0.5f);
	bool glass_started = false;
	// (Build 107; playtest: the invulnerability shield "bleeds into the ship on
	// the side canopy panels near where the wings attach, and also in the
	// back panel behind the seat") The cabin's solid surfaces marked 1 in
	// the stencil, the ship's outside 0 (whichever is nearer at a pixel),
	// the glass leaving it be; the force field then drawn only where it is 0
	// (draw_force_field): over the glass, the world and the ship's outside,
	// never over the cabin, whatever part of its skin comes inside.
	glEnable(GL_STENCIL_TEST);
	glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
	for (const Batch &b : model.batches)
	{
		if (!b.vertices)
			continue;
		if (b.mode == MODE_GLASS)
			glStencilMask(0);
		else
		{
			glStencilMask(0xFF);
			glStencilFunc(GL_ALWAYS, b.outside ? 0 : 1, 0xFF);
		}
		if (b.mode == MODE_GLASS && !glass_started)
		{
			// Glass: seen through, so it hides nothing; it leaves the glow's
			// marks (finish_eye), as the original's does.
			glass_started = true;
			glDepthMask(GL_FALSE);
			glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
		}
		int mode = b.mode;
		GLuint texture = 0;
		if (b.texture == TEX_TRIM)
			texture = model.trim_texture;
		else if (b.texture == TEX_CABIN)
			texture = model.cabin_texture;
		else if (b.texture == TEX_AIRFRAME)
			texture = model.airframe_texture;	// (v25)
		else if (b.texture >= SHIP_TEXTURE)
		{
			const int n = b.texture - SHIP_TEXTURE;
			texture = n < ship_texture_count ? ship_textures[static_cast<size_t>(n)] : 0;
			if (!texture)
				mode = MODE_HULL_FLAT;	// until Rebirth hands the ship's textures over
		}
		glActiveTexture(GL_TEXTURE2);
		glBindTexture(GL_TEXTURE_2D, texture ? texture : model.trim_texture);
		if (mode == MODE_HULL)
		{
			// The ship's coordinates go past its textures' edges (tiled).
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
		}
		glActiveTexture(GL_TEXTURE0);
		const float scale = b.outside ? outside_scale : inside_scale;
		glUniform1f(u_scale, scale);
		if (b.outside)
			glUniform3f(u_offset, -E_SEAT[0], -E_SEAT[1], -E_SEAT[2]);
		else
			glUniform3f(u_offset, -E_SEAT[0] * scale, -E_SEAT[1] * scale, -E_SEAT[2] * scale);
		glUniform1i(u_mode, mode);
		glUniform3f(u_color, b.colour[0], b.colour[1], b.colour[2]);
		glBindBuffer(GL_ARRAY_BUFFER, b.buffer);
		constexpr GLsizei STRIDE = VERTEX_FLOATS * sizeof(GLfloat);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, STRIDE, nullptr);
		glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, STRIDE, reinterpret_cast<const void *>(3 * sizeof(GLfloat)));
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, STRIDE, reinterpret_cast<const void *>(6 * sizeof(GLfloat)));
		glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, STRIDE, reinterpret_cast<const void *>(8 * sizeof(GLfloat)));
		if (b.mode == MODE_GLASS && b.texture == TEX_GLASS_REAR)
		{
			// v25's rear window (build 100): what is behind it darkened
			// and turned indigo (multiplied: no milkiness), then its glare
			// laid over as the windshield's is. While cloaked, as faint as
			// the cockpit round it is (the windshield's tint is faint
			// enough to stay; this one would hang there, a dark pane).
			const float shown = cockpit_pass == 2 ? cockpit_opacity() : 1.0f;
			const float through[3] = {1 + (REAR_GLASS_THROUGH[0] - 1) * shown, 1 + (REAR_GLASS_THROUGH[1] - 1) * shown,
				1 + (REAR_GLASS_THROUGH[2] - 1) * shown};
			const float centre[3] = {(model.rear_glass_centre[0] - E_SEAT[0]) * scale, (model.rear_glass_centre[1] - E_SEAT[1]) * scale,
				(model.rear_glass_centre[2] - E_SEAT[2]) * scale};
			glUniform3fv(u_glare_centre, 1, centre);
			glUniform3fv(u_glare_up, 1, model.rear_glass_up.data());
			glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
			glUniform1i(u_mode, 9);
			glUniform3fv(u_glass_colour, 1, through);
			glDrawArrays(GL_TRIANGLES, 0, b.vertices);
			glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
			glUniform1i(u_mode, 10);
			glUniform3fv(u_glass_colour, 1, REAR_GLASS_SHEEN);
			glUniform1f(u_glass, REAR_GLASS_SHOWS * shown);
			glUniform1f(u_glare, set.glass_glare * REAR_GLASS_GLARE * shown);
			glDrawArrays(GL_TRIANGLES, 0, b.vertices);
			glUniform3fv(u_glass_colour, 1, GLASS_COLOUR);	// the windshield's again
			glUniform1f(u_glass, set.glass_tint);
			glUniform1f(u_glare, set.glass_glare);
			continue;
		}
		if (b.mode == MODE_GLASS)
			glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
		glDrawArrays(GL_TRIANGLES, 0, b.vertices);
	}
	// Invulnerable (build 97): the force field, over all of it (not in the
	// cloaked depth pass). Its sparkles' size: the eye's pixels across its
	// field of view.
	if (const FieldNow now = cockpit_pass == 1 ? FieldNow{} : force_field_now(); now.strength > 0.002f)
	{
		const float eye_here[3] = {view.position[0], view.position[1] - lift, view.position[2] + back};
		GLint viewport[4] = {0, 0, 1, 1};
		glGetIntegerv(GL_VIEWPORT, viewport);
		const float pixels = static_cast<float>(viewport[2]) / std::max(view.tan_right - view.tan_left, 0.1f);
		glStencilMask(0);
		glStencilFunc(GL_EQUAL, 0, 0xFF);
		draw_force_field(mvp, eye_here, inside_scale, outside_scale, now, pixels);
	}
	glDisable(GL_STENCIL_TEST);
	glStencilMask(0xFF);
	glStencilFunc(GL_ALWAYS, 0, 0xFF);
	if (glass_started)
		glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
	glDisableVertexAttribArray(3);
	glDisableVertexAttribArray(2);
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, hud.texture);

	// The HUD's text on the glass, as the original cockpit shows it.
	glDepthMask(GL_FALSE);
	glUseProgram(overlay_program);
	glUniformMatrix4fv(u_overlay_mvp, 1, GL_FALSE, mvp.data());
	glUniform1i(u_overlay_tex, 0);
	glUniform1i(u_overlay_mode, 1);
	glUniform4f(u_overlay_color, GLASS_TEXT_OPACITY, GLASS_TEXT_OPACITY, GLASS_TEXT_OPACITY, GLASS_TEXT_OPACITY);
	glBindBuffer(GL_ARRAY_BUFFER, cockpit.text);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), nullptr);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), reinterpret_cast<const void *>(3 * sizeof(GLfloat)));
	glDrawArrays(GL_TRIANGLES, 0, cockpit.text_vertices);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	glDisable(GL_DEPTH_TEST);
	glDepthMask(depth_mask);
	glDepthFunc(static_cast<GLenum>(depth_func));
	glActiveTexture(static_cast<GLenum>(active_texture));
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
	if (cull)
		glEnable(GL_CULL_FACE);
	return true;
}
