/*
 * Portions of this file are copyright Rebirth contributors and licensed as
 * described in COPYING.txt.
 * Portions of this file are copyright Parallax Software and licensed
 * according to the Parallax license below.
 * See COPYING.txt for license details.

THE COMPUTER CODE CONTAINED HEREIN IS THE SOLE PROPERTY OF PARALLAX
SOFTWARE CORPORATION ("PARALLAX").  PARALLAX, IN DISTRIBUTING THE CODE TO
END-USERS, AND SUBJECT TO ALL OF THE TERMS AND CONDITIONS HEREIN, GRANTS A
ROYALTY-FREE, PERPETUAL LICENSE TO SUCH END-USERS FOR USE BY SUCH END-USERS
IN USING, DISPLAYING,  AND CREATING DERIVATIVE WORKS THEREOF, SO LONG AS
SUCH USE, DISPLAY OR CREATION IS FOR NON-COMMERCIAL, ROYALTY OR REVENUE
FREE PURPOSES.  IN NO EVENT SHALL THE END-USER USE THE COMPUTER CODE
CONTAINED HEREIN FOR REVENUE-BEARING PURPOSES.  THE END-USER UNDERSTANDS
AND AGREES TO THE TERMS HEREIN AND ACCEPTS THE SAME BY USE OF THIS FILE.
COPYRIGHT 1993-1999 PARALLAX SOFTWARE CORPORATION.  ALL RIGHTS RESERVED.
*/

/*
 *
 * Rendering Stuff
 *
 */

#include <algorithm>
#include <bitset>
#include <limits>
#include <cstdlib>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <optional>
#include <ranges>
#include "render_state.h"
#include "inferno.h"
#include "segment.h"
#include "dxxerror.h"
#include "bm.h"
#include "texmap.h"
#include "render.h"
#include "game.h"
#include "object.h"
#include "textures.h"
#include "segpoint.h"
#include "wall.h"
#include "texmerge.h"
#include "3d.h"
#include "gameseg.h"
#include "vclip.h"
#include "lighting.h"
#include "newdemo.h"
#include "endlevel.h"
#include "u_mem.h"
#include "piggy.h"
#include "timer.h"
#include "effects.h"
#if defined(DXX_DESCENTQUEST)
#include "fuelcen.h"	/* Descent Quest (build 102): the robot makers (descentquest_maker_effect) */
#endif
#include "playsave.h"
#if DXX_USE_OGL
#include "ogl_init.h"
#endif
#include "args.h"

#include "compiler-range_for.h"
#include "compiler-cf_assert.h"
#include "d_levelstate.h"
#include "d_enumerate.h"
#include "d_range.h"
#include "d_zip.h"
#include "partial_range.h"
#include "segiter.h"

#if DXX_USE_EDITOR
#include "editor/editor.h"
#include "editor/esegment.h"
#endif
#include <utility>

#if defined(DXX_DESCENTQUEST)
/* Descent Quest: VR eye rendering (see quest/engine/dqvr). */
#include "dqvr.h"
#include "gameseq.h"	/* Current_level_num: particles are cleared on a new level */
#include <optional>
#include <unordered_map>
namespace dcx {
extern vms_vector Window_scale;
extern vms_vector View_position;
extern vms_matrix Unscaled_matrix;
}
/* Which eye render_frame() is drawing: 0 left, 1 right, -1 not VR. */
int DescentQuest_vr_eye = -1;
/* An overlay to draw as a light (ogl.cpp's _g3_draw_tmap_2: at full light,
 * glowing this strongly), while render_face draws one; 0 otherwise. */
float DescentQuest_lit_overlay;
namespace dsx {
/* lighting.cpp: hands this eye's dynamic lights to dqvr. */
void descentquest_set_pixel_lights(const d_robot_info_array &Robot_info);
/* powerup.cpp, ogl.cpp: animation frames in between (dqvr.h). */
void descentquest_powerup_next_frame(const vclip &vc, const vclip_info &vci, bool backwards);
void descentquest_next_frame(bitmap_index current, bitmap_index next, float progress, int motion);
void descentquest_no_next_frame();
}
namespace {
/* Per-pixel dynamic lighting (dqvr setting pixel_lighting): in VR, walls
 * get their dynamic light per pixel, from dqgl, instead of at corners.
 * Descent 1 only for now (see lighting.cpp). */
bool descentquest_pixel_lighting()
{
#if DXX_BUILD_DESCENT == 1
	return DescentQuest_vr_eye >= 0 && dqvr_settings()->pixel_lighting;
#else
	return false;
#endif
}

#if DXX_BUILD_DESCENT == 1
/* Bump mapping material of a wall texture, by its name (Descent 1 keeps
 * them in TmapInfo), chosen from previews of Descent 1's textures:
 *   - lava: its crust raised over molten channels that shine wet;
 *   - nothing on what gives off light and animated surfaces (screens,
 *     control panels, lava falls, the lit arrows);
 *   - signs and hazard stripes: painted metal plates, their paint keeping
 *     some relief and shine (build 85: playtesting found the warning sign,
 *     misc033, flat; until then signs had none);
 *   - organic relief on rock (and the secret doors and walls that look like
 *     rock), grimy metal (the exit door's rusted grating too), webbing
 *     and stone ceiling tiles;
 *   - metal (milder relief and shine, painted parts flat) on plating,
 *     panels, pipes, grates, fans and metal doors; polished (more shine,
 *     a sheen) for doors and smooth plating, rough (less) for grates,
 *     girders, rungs and fans; the energy centre's quilted gold panels
 *     (misc059) polished, their colour not paint.
 * Pale-grouted bricks and tiles are inverted (their pale lines are deep).
 */
int descentquest_material_of(const tmap_info &ti)
{
	if (+(ti.flags & tmapinfo_flag::lava))
		return DQVR_MATERIAL_LAVA;
	if (ti.lighting > 0 || +ti.flags || ti.eclip_num != effect_index::None)
		return DQVR_MATERIAL_NONE;
	char name[sizeof(ti.filename)]{};
	for (std::size_t i = 0; i + 1 < sizeof(name) && ti.filename[i]; ++i)
		name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(ti.filename[i])));
	const std::string_view n{name};
	const auto starts = [&n](const std::string_view p) { return n.substr(0, p.size()) == p; };
	const auto one_of = [&n](const std::initializer_list<std::string_view> list) {
		return std::find(list.begin(), list.end(), n) != list.end();
	};
	if (starts("rock"))
	{
		if (one_of({"rock042", "rock043"}))	/* smooth, brushed */
			return DQVR_MATERIAL_METAL | DQVR_MATERIAL_POLISHED;
		return DQVR_MATERIAL_ORGANIC | (one_of({"rock097", "rock100"}) ? DQVR_MATERIAL_INVERT : 0);
	}
	if (starts("metl"))
		return one_of({"metl002", "metl003", "metl045", "metl046", "metl047", "metl048", "metl060"})
			? DQVR_MATERIAL_ORGANIC	/* grimy, rock-like */
			: DQVR_MATERIAL_METAL;
	if (starts("door"))
	{
		/* Door animations are named doorNN#frame. */
		switch (std::atoi(name + 4))
		{
			case 1: case 4: case 5: case 8: case 12: case 14: case 24: case 28:
				return DQVR_MATERIAL_METAL | DQVR_MATERIAL_POLISHED;
			case 13:	/* the exit door: grimy, rusted grating (build 76; as
					 * polished metal its rust and stripes were taken
					 * for paint and kept flat) */
			default:
				return DQVR_MATERIAL_ORGANIC;	/* secret doors (door10 too), in rock */
		}
	}
	if (starts("ceil"))
		return one_of({"ceil005", "ceil006", "ceil009"})	/* broken lights */
			? DQVR_MATERIAL_NONE
			: DQVR_MATERIAL_ORGANIC;
	if (starts("wall"))
		return DQVR_MATERIAL_ORGANIC;
	if (starts("exit"))
		return DQVR_MATERIAL_METAL | DQVR_MATERIAL_POLISHED;
	if (starts("fan"))
		return DQVR_MATERIAL_METAL | DQVR_MATERIAL_ROUGH;
	if (starts("brig") || starts("fram"))
		return DQVR_MATERIAL_METAL;
	if (one_of({"misc09", "misc14", "misc16", "misc044"}))	/* webbing */
		return DQVR_MATERIAL_ORGANIC;
	if (n == "misc059")	/* the energy centre's gold panels */
		return DQVR_MATERIAL_METAL | DQVR_MATERIAL_POLISHED | DQVR_MATERIAL_UNPAINTED;
	if (one_of({"misc001", "misc002", "misc011", "misc012", "misc019", "misc037", "misc049", "misc075"}))
		return DQVR_MATERIAL_METAL | DQVR_MATERIAL_ROUGH;	/* rungs, girders, studded plates, grates */
	/* Signs (warnings, directions), on grey plates and on tan ones, and
	 * hazard stripes (yellow, blue). */
	if (one_of({"misc010", "misc029", "misc030", "misc032", "misc033", "misc034", "misc035", "misc036", "misc039",
			"misc040", "misc041", "misc046", "misc050", "misc055", "misc058", "misc063",
			"misc042", "misc043", "misc048"}))
		return DQVR_MATERIAL_METAL | DQVR_MATERIAL_SIGN;
	return DQVR_MATERIAL_NONE;
}

/* How strongly an animated wall texture that Descent gives no light of its
 * own glows (in VR; dqvr's glow takes only its bright parts): the purple
 * energy veins, the screens and the dial's lights. (Not those whose bright
 * parts are pale metal: the reactor's walls, the arrows.) */
float descentquest_animated_glow_of(const tmap_info &ti)
{
	if (ti.eclip_num == effect_index::None)
		return 0;
	char name[sizeof(ti.filename)]{};
	for (std::size_t i = 0; i + 1 < sizeof(name) && ti.filename[i]; ++i)
		name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(ti.filename[i])));
	const std::string_view n{name};
	const auto starts = [&n](const std::string_view p) { return n.substr(0, p.size()) == p; };
	/* (Build 104) The robot makers' veins, lit fully now (DQVR_SURFACE_VEINS),
	 * glow more strongly. (Build 110: by how awake their maker is, in
	 * render_face: VEIN_GLOW.) */
	if (n == "misc14" || n == "misc16")
		return 0;
	if (n == "misc049")
		return .6f;
	if (starts("mntr") || starts("misc06"))
		return .5f;
	return 0;
}

float descentquest_animated_glow(const texture_index i)
{
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (i >= TmapInfo.size())
		return 0;
	static std::array<int8_t, MAX_TEXTURES> cache;
	static bool cache_ready;
	if (!cache_ready)
	{
		cache.fill(-1);
		cache_ready = true;
	}
	auto &g = cache[i];
	if (g < 0)
		g = static_cast<int8_t>(descentquest_animated_glow_of(TmapInfo[i]) * 100 + .5f);
	return g / 100.0f;
}

/* (Build 104; playtest: "please do make the purple veins in the enemy spawning
 * points glow") Descent 1's robot makers' veins: misc16, and misc14 over
 * rock. Their purple texels are drawn fully lit, whatever the light round
 * them (DQVR_SURFACE_VEINS; dqgl picks the purple out by colour: the rock
 * stays as it is lit). By name: Descent 2's makers come with it. */
static bool descentquest_vein_texture(const texture_index i)
{
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (i >= TmapInfo.size())
		return false;
	static std::array<int8_t, MAX_TEXTURES> cache;
	static bool cache_ready;
	if (!cache_ready)
	{
		cache.fill(-1);
		cache_ready = true;
	}
	auto &v = cache[i];
	if (v < 0)
	{
		const auto &ti = TmapInfo[i];
		char name[sizeof(ti.filename)]{};
		for (std::size_t k = 0; k + 1 < sizeof(name) && ti.filename[k]; ++k)
			name[k] = static_cast<char>(std::tolower(static_cast<unsigned char>(ti.filename[k])));
		const std::string_view n{name};
		v = ti.eclip_num != effect_index::None && (n == "misc14" || n == "misc16");
	}
	return v > 0;
}

/* (Build 110; playtest: the veins "glow too prominently/too brightly - make
 * it much more subtle. and the enemy spawn points occasionally go to sleep
 * so to speak for a period of time, no? if that's the case, when they do,
 * the glow of the veins should be very subdued accordingly") A robot maker
 * is awake from when a trigger starts it (trigger_matcen: Enabled) until
 * its time runs out (Disable_time: 30 seconds, less 2 a difficulty level),
 * and asleep before, between times and once its three lives are spent. How
 * awake its veins look: 0 asleep to 1 awake, eased (about a second waking,
 * three falling asleep). Veins on a maker's own walls follow it; veins
 * near one (its doorway and the passages round it, up to VEIN_REACH
 * segments away: on Descent 1's game data 185 of the 254 vein sides outside a
 * maker) follow the nearest; veins farther off stay asleep. */
constexpr unsigned VEIN_REACH = 3;
/* The veins' glow mark and their own light (how far towards fully lit, in
 * dqgl), asleep and awake. */
constexpr float VEIN_GLOW[2] = {.06f, .3f}, VEIN_LIT[2] = {.08f, .45f};
constexpr float VEIN_WAKING_SECONDS = .35f, VEIN_SLEEPING_SECONDS = 1.0f;
static float descentquest_maker_awake(const shared_segment &seg)
{
	auto &Station = LevelUniqueFuelcenterState.Station;
	auto &rc = LevelSharedRobotcenterState;
	auto &Segments = LevelSharedSegmentState.get_segments();
	/* Each segment's nearest maker's station (or none), once a level. */
	static std::unordered_map<const shared_segment *, int> nearest;
	static std::array<float, 128> awake{};
	static std::array<fix64, 128> when{};
	static int for_level{std::numeric_limits<int>::min()};
	static unsigned for_count{UINT_MAX};
	static segnum_t for_first{segment_none};
	const unsigned count{rc.Num_robot_centers};
	const segnum_t first{count ? rc.RobotCenters[materialization_center_number{}].segnum : segment_none};
	if (Current_level_num != for_level || count != for_count || first != for_first)
	{
		for_level = Current_level_num;
		for_count = count;
		for_first = first;
		nearest.clear();
		when.fill(0);
	}
	const auto station_of = [&](const shared_segment &s) -> int {
		if (s.special != segment_special::robotmaker || underlying_value(s.matcen_num) >= count)
			return -1;
		const auto n{underlying_value(rc.RobotCenters[s.matcen_num].fuelcen_num)};
		return n < Station.size() && n < LevelUniqueFuelcenterState.Num_fuelcenters ? static_cast<int>(n) : -1;
	};
	int station;
	if (const auto it{nearest.find(&seg)}; it != nearest.end())
		station = it->second;
	else
	{
		/* Breadth first through the openings, VEIN_REACH segments out. */
		station = station_of(seg);
		std::vector<segnum_t> ring, next, seen;
		for (const auto c : seg.children)
			if (IS_CHILD(c))
				ring.push_back(c);
		for (unsigned step = 1; station < 0 && step <= VEIN_REACH && !ring.empty(); ++step)
		{
			next.clear();
			for (const auto s : ring)
			{
				if (std::ranges::find(seen, s) != seen.end() || s > Highest_segment_index)
					continue;
				seen.push_back(s);
				const shared_segment &other = *Segments.vcptr(s);
				if (station < 0)
					station = station_of(other);
				for (const auto c : other.children)
					if (IS_CHILD(c))
						next.push_back(c);
			}
			ring.swap(next);
		}
		nearest.emplace(&seg, station);
	}
	if (station < 0)
		return 0;
	const auto &st{Station[static_cast<station_number>(station)]};
	const float target{st.Enabled ? 1.0f : 0.0f};
	auto &a = awake[static_cast<std::size_t>(station)];
	auto &t = when[static_cast<std::size_t>(station)];
	if (!t || GameTime64 < t)
		a = target;	/* (a level's start: as it is, not easing in) */
	else if (GameTime64 > t)
	{
		const float dt{f2fl(GameTime64 - t)};
		a += (target - a) * (1 - std::exp(-dt / (target > a ? VEIN_WAKING_SECONDS : VEIN_SLEEPING_SECONDS)));
	}
	t = GameTime64 ? GameTime64 : 1;
	return a;
}

/* (Build 102) Whether an effect (an eclip) animates a robot maker's walls
 * (Descent 1's purple veins: misc16, and misc14 over rock): found from the
 * level's robot makers' sides, once a level (as they change). */
static bool descentquest_maker_effect(const effect_index e)
{
	static std::array<bool, MAX_EFFECTS> on{};
	static unsigned for_count{UINT_MAX};
	static segnum_t for_first{segment_none};
	auto &rc = LevelSharedRobotcenterState;
	const unsigned count{rc.Num_robot_centers};
	const segnum_t first{count ? rc.RobotCenters[materialization_center_number{}].segnum : segment_none};
	if (count != for_count || first != for_first)
	{
		for_count = count;
		for_first = first;
		on = {};
		auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
		auto &Segments = LevelSharedSegmentState.get_segments();
		const auto mark = [&](const texture_index t) {
			if (t < TmapInfo.size())
				if (const auto i{underlying_value(TmapInfo[t].eclip_num)}; i < on.size())
					on[i] = true;
		};
		for (unsigned c = 0; c < count && c < rc.RobotCenters.size(); ++c)
		{
			const auto seg{rc.RobotCenters[static_cast<materialization_center_number>(c)].segnum};
			if (seg > Highest_segment_index)
				continue;
			for (const auto &side : static_cast<const unique_segment &>(*Segments.vcptr(seg)).sides)
			{
				mark(get_texture_index(side.tmap_num));
				if (side.tmap_num2 != texture2_value::None)
					mark(get_texture_index(side.tmap_num2));
			}
		}
	}
	const auto i{underlying_value(e)};
	return i < on.size() && on[i];
}

/* Animation frames in between (dqvr.h): lava and the energy centre's field
 * (formless: cross-faded) move on between their animation's frames (their
 * eclip; effects.cpp advances it). Whether the next frame was set. Not once
 * the reactor's destruction has switched an animation to another clip.
 * Build 102: the robot makers' walls too (their veins, at 10.7 frames a
 * second, stepped visibly; not where they are an overlay, drawn in two). */
bool descentquest_wall_next_frame(const texture_index i)
{
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (i >= TmapInfo.size())
		return false;
	const auto &ti = TmapInfo[i];
	if (!+(ti.flags & tmapinfo_flag::lava) && ti.eclip_num != effect_index::fuel_center && !descentquest_maker_effect(ti.eclip_num))
		return false;
	auto &Effects = LevelUniqueEffectsClipState.Effects;
	const auto e{Effects.valid_index(ti.eclip_num)};
	if (!e)
		return false;
	const eclip &ec = Effects[*e];
	const unsigned nf = ec.vc.num_frames;
	if (nf < 2 || ec.vc.frame_time <= 0 || (ec.flags & EF_STOPPED) || ec.changing_wall_texture != i || ec.frame_count < 0 ||
		static_cast<unsigned>(ec.frame_count) >= nf || Textures[i] != ec.vc.frames[ec.frame_count])
		return false;
	if (Effects.valid_index(ec.crit_clip) && LevelUniqueObjectState.ControlCenterState.Control_center_destroyed)
		return false;
	const float progress = std::clamp(1.0f - f2fl(ec.time_left) / f2fl(ec.vc.frame_time), 0.0f, 1.0f);
	if (progress <= 0)
		return false;
	descentquest_next_frame(ec.vc.frames[ec.frame_count], ec.vc.frames[(static_cast<unsigned>(ec.frame_count) + 1) % nf], progress, 0);
	return true;
}

#endif

/* (Both games, from here to descentquest_segment_number.) */
/* Particles stay in the mine (dqvr_fx_set_where): the segment a point is
 * in, having moved from one, through open sides only (not through walls,
 * grates or closed doors), or -1. A spark from an explosion beyond a closed
 * door, or an ember off lava seen through one, would otherwise come through
 * it. */
int descentquest_particle_segment(const int from, const float p[3])
{
	auto &Segments = LevelSharedSegmentState.get_segments();
	if (from < 0 || from > Highest_segment_index)
		return -1;
	auto &vcvertptr = LevelSharedSegmentState.get_vertex_state().get_vertices().vcptr;
	auto &vcwallptr = LevelUniqueWallSubsystemState.Walls.vcptr;
	const vms_vector pos{fl2f(p[0]), fl2f(p[1]), fl2f(p[2])};
	const auto &&seg = Segments.vcptridx(static_cast<segnum_t>(from));
	const auto masks{get_seg_masks(vcvertptr, pos, seg, 0)};
	if (masks.centermask == sidemask_t{})
		return from;
	for (const auto side : MAX_SIDES_PER_SEGMENT)
	{
		if (!(masks.centermask & build_sidemask(side)))
			continue;
		if (!(WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, side) & WALL_IS_DOORWAY_FLAG::fly))
			return -1;
		const auto child = seg->shared_segment::children[side];
		if (!IS_CHILD(child))
			return -1;
		if (get_seg_masks(vcvertptr, pos, Segments.vcptridx(child), 0).centermask == sidemask_t{})
			return static_cast<int>(child);
	}
	return -1;
}

/* A segment's number, from Rebirth's reference to it. (Used only by Descent
 * 1's parts so far: unused in Descent 2.) */
[[maybe_unused]] int descentquest_segment_number(const shared_segment &segp)
{
	auto &Segments = LevelSharedSegmentState.get_segments();
	return static_cast<int>(&static_cast<const segment &>(segp) - &Segments.front());
}

#if DXX_BUILD_DESCENT == 1

/* Particles off a wall in view (left eye only: once a frame): embers off
 * lava. */
void descentquest_surface_particles(const shared_segment &segp, const sidenum_t sidenum, const unsigned nv, const std::array<vertnum_t, 4> &vp, const int kind)
{
	if (!(dqvr_settings()->particles > 0) || nv < 3)
		return;
	auto &vcvertptr = LevelSharedSegmentState.get_vertex_state().get_vertices().vcptr;
	float corners[12];
	for (unsigned i = 0; i < 4; ++i)
	{
		const auto &p = *vcvertptr(vp[std::min(i, nv - 1)]);
		corners[i * 3] = f2fl(p.x);
		corners[i * 3 + 1] = f2fl(p.y);
		corners[i * 3 + 2] = f2fl(p.z);
	}
	const auto &n = segp.sides[sidenum].normals[0];
	const float normal[3]{f2fl(n.x), f2fl(n.y), f2fl(n.z)};
	const float eye[3]{f2fl(View_position.x), f2fl(View_position.y), f2fl(View_position.z)};
	dqvr_fx_set_segment(descentquest_segment_number(segp));
	dqvr_fx_surface(kind, corners, normal, eye);
	dqvr_fx_set_segment(-1);
}

/* Tells dqgl a wall texture's material (by its OpenGL texture, once loaded). */
void descentquest_tag_texture(const grs_bitmap &bm, const texture_index i)
{
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (!bm.gltexture || i >= TmapInfo.size())
		return;
	static std::array<int16_t, MAX_TEXTURES> cache;	/* (materials reach 255: build 85) */
	static bool cache_ready;
	if (!cache_ready)
	{
		cache.fill(-1);
		cache_ready = true;
	}
	auto &m = cache[i];
	if (m < 0)
		m = static_cast<int16_t>(descentquest_material_of(TmapInfo[i]));
	dqvr_set_texture_material(bm.gltexture->handle, m);
}

/* Seams where a wall carries straight on into the next with the same
 * texture but mapped differently (shifted, turned or scaled: the level's
 * makers mapped each side on its own), so that the texture's shapes break
 * off in a line along the edge (level 1's lava, the entry hall's ceiling).
 * Over DESCENTQUEST_SEAM_REACH metres either side, dqgl blends each wall's
 * texture with the next one's as that maps it, half and half at the edge:
 * both walls show the same there, and the line goes. For the side about to
 * be drawn and one across an edge (va, vb): the next one's mapping near the
 * edge (from the triangle of its corners va, vb and the one after vb), as
 * texture coordinates from this eye's GL space (u, v: a plane each); and a
 * plane through the edge, square to this wall, giving the distance along it
 * from the edge (positive into this side). Not where the two mappings agree
 * up to whole repeats of the texture (no seam to see). */
constexpr float DESCENTQUEST_SEAM_REACH{1.2f};	/* metres */
template <typename EyeSpace, typename Corner>
bool descentquest_seam(const shared_segment &segp, const sidenum_t sidenum, const unique_side &own_unique, const shared_segment &across, const sidenum_t across_side,
	const unique_side &their, const vertnum_t va, const vertnum_t vb, EyeSpace &&eye_space, Corner &&corner, const float facing[3], const float reach,
	float plane[4], float map[8])
{
	using P = std::array<float, 3>;
	/* The affine mapping through three corners: u = Gu.p + ou, v = Gv.p + ov. */
	const auto fit = [](const P &p0, const P &p1, const P &p2, const uvl &t0, const uvl &t1, const uvl &t2, float out[8]) {
		const P e1{p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2{p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
		const float a{e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]}, b{e1[0] * e2[0] + e1[1] * e2[1] + e1[2] * e2[2]}, c{e2[0] * e2[0] + e2[1] * e2[1] + e2[2] * e2[2]};
		const float det{a * c - b * b};
		if (!(std::fabs(det) > 1e-6f * a * c))
			return false;
		P S, T;
		for (unsigned j = 0; j < 3; ++j)
		{
			S[j] = (c * e1[j] - b * e2[j]) / det;
			T[j] = (a * e2[j] - b * e1[j]) / det;
		}
		const float du1{f2fl(t1.u - t0.u)}, du2{f2fl(t2.u - t0.u)}, dv1{f2fl(t1.v - t0.v)}, dv2{f2fl(t2.v - t0.v)};
		for (unsigned j = 0; j < 3; ++j)
		{
			out[j] = du1 * S[j] + du2 * T[j];
			out[4 + j] = dv1 * S[j] + dv2 * T[j];
		}
		out[3] = f2fl(t0.u) - (out[0] * p0[0] + out[1] * p0[1] + out[2] * p0[2]);
		out[7] = f2fl(t0.v) - (out[4] * p0[0] + out[5] * p0[1] + out[6] * p0[2]);
		return true;
	};
	const auto apply = [](const float m[8], const P &p) {
		return std::array<float, 2>{m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3], m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7]};
	};
	const auto triangle = [&](const shared_segment &seg, const sidenum_t side, const unique_side &uside, float out[8]) {
		const int ka{corner(seg, side, va)}, kb{corner(seg, side, vb)};
		if (ka < 0 || kb < 0)
			return false;
		/* The third corner: the one after vb, away from va. */
		const int kc{(kb + 1) % 4 == ka ? (kb + 3) % 4 : (kb + 1) % 4};
		const auto &sv{Side_to_verts[side]};
		P pa, pb, pc;
		eye_space(va, pa);
		eye_space(vb, pb);
		eye_space(seg.verts[sv[static_cast<side_relative_vertnum>(kc)]], pc);
		return fit(pa, pb, pc, uside.uvls[static_cast<side_relative_vertnum>(ka)], uside.uvls[static_cast<side_relative_vertnum>(kb)],
			uside.uvls[static_cast<side_relative_vertnum>(kc)], out);
	};
	float mine[8];
	if (!triangle(segp, sidenum, own_unique, mine) || !triangle(across, across_side, their, map))
		return false;
	/* Square to this wall through the edge, positive into this side (its
	 * middle). */
	P pa, pb, middle{0, 0, 0};
	eye_space(va, pa);
	eye_space(vb, pb);
	const auto &sv{Side_to_verts[sidenum]};
	for (unsigned k = 0; k < 4; ++k)
	{
		P q;
		eye_space(segp.verts[sv[static_cast<side_relative_vertnum>(k)]], q);
		for (unsigned j = 0; j < 3; ++j)
			middle[j] += q[j] / 4;
	}
	const P e{pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
	P n{facing[1] * e[2] - facing[2] * e[1], facing[2] * e[0] - facing[0] * e[2], facing[0] * e[1] - facing[1] * e[0]};
	const float len{std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])};
	if (!(len > 0))
		return false;
	for (auto &x : n)
		x /= len;
	if (n[0] * (middle[0] - pa[0]) + n[1] * (middle[1] - pa[1]) + n[2] * (middle[2] - pa[2]) < 0)
		for (auto &x : n)
			x = -x;
	plane[0] = n[0];
	plane[1] = n[1];
	plane[2] = n[2];
	plane[3] = -(n[0] * pa[0] + n[1] * pa[1] + n[2] * pa[2]);
	/* No seam to see where the two mappings agree, up to whole repeats, at
	 * the edge's ends and a reach in. */
	const P inside{(pa[0] + pb[0]) / 2 + n[0] * reach, (pa[1] + pb[1]) / 2 + n[1] * reach, (pa[2] + pb[2]) / 2 + n[2] * reach};
	bool agree{true};
	for (const P &q : {pa, pb, inside})
	{
		const auto x{apply(mine, q)}, y{apply(map, q)};
		for (unsigned j = 0; j < 2; ++j)
		{
			const float d{x[j] - y[j]};
			if (std::fabs(d - std::round(d)) > 0.02f)
				agree = false;
		}
	}
	return !agree;
}

/* Edges (setting edges): for each of the four edges of the side about to be
 * drawn, the wall across it, so that dqgl can soften the seam over a couple
 * of centimetres, as a real corner is softened. That wall is the side of
 * this segment along that edge (an inside corner), or, where that side is
 * open, the side of the next segment that carries on from the edge (an
 * outside corner, or a bend). For each: the plane through the edge with that
 * wall's facing (into the air in front of it), in this eye's GL space (true
 * distances, z backwards), divided by the sine of the angle between the two
 * walls (so that it gives the distance along this wall to the edge; walls
 * meeting at less than 17 degrees, nearly carrying straight on, are left
 * out); its static light at the edge; its texture. */
void descentquest_set_edges(const shared_segment &segp, const sidenum_t sidenum, const unsigned base_texture, const std::array<float, 3> &tint)
{
	const float strength{dqvr_settings()->edges};
	if (!(strength > 0))
		return;
	auto &vcvertptr = LevelSharedSegmentState.get_vertex_state().get_vertices().vcptr;
	auto &vcsegptr = LevelSharedSegmentState.get_segments().vcptr;
	const auto &view = dcx::Unscaled_matrix;
	const auto &eye = dcx::View_position;
	const auto eye_space = [&](const vertnum_t v, std::array<float, 3> &o) {
		const auto &p = *vcvertptr(v);
		const float rx = f2fl(p.x - eye.x), ry = f2fl(p.y - eye.y), rz = f2fl(p.z - eye.z);
		const auto along = [&](const vms_vector &a) {
			return rx * f2fl(a.x) + ry * f2fl(a.y) + rz * f2fl(a.z);
		};
		o = {along(view.rvec), along(view.uvec), -along(view.fvec)};
	};
	/* Which corner of a side a vertex is (-1: not on it). */
	const auto corner = [](const shared_segment &seg, const sidenum_t side, const vertnum_t v) {
		const auto &sv = Side_to_verts[side];
		for (unsigned k = 0; k < 4; ++k)
			if (seg.verts[sv[static_cast<side_relative_vertnum>(k)]] == v)
				return static_cast<int>(k);
		return -1;
	};
	/* A side that is drawn and solid: a wall, or a door or other wall in an
	 * opening that can be neither flown nor seen through. (Not an energy
	 * centre's field, an illusion, a grate or a door on the move: the wall
	 * meeting one makes no corner with it. Every energy centre's openings
	 * carry an illusion with the field's texture, whose orange made a line
	 * along each seam of its floor, walls and ceiling.) */
	auto &vcwallptr = LevelUniqueWallSubsystemState.Walls.vcptr;
	const auto drawn = [&vcwallptr](const shared_segment &seg, const sidenum_t side) {
		if (!IS_CHILD(seg.children[side]))
			return true;
		if (seg.sides[side].wall_num == wall_none)
			return false;
		const auto wid = WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, static_cast<const segment &>(seg), side);
		return (wid & WALL_IS_DOORWAY_FLAG::render) && !(wid & WALL_IS_DOORWAY_FLAG::fly) && !(wid & WALL_IS_DOORWAY_FLAG::rendpast);
	};
	std::array<float, 16> planes;
	std::array<float, 4> lights;
	std::array<unsigned, 4> textures;
	/* Where along each edge (0 at va, 1 at vb), and the light across at vb
	 * (lights: at va). */
	std::array<float, 16> lines{};
	std::array<float, 4> end_lights;
	int n{0};
	/* Seams with the walls carrying straight on from this one (the same
	 * texture, mapped differently: dqvr_set_seams). */
	std::array<float, 16> seam_planes;
	std::array<float, 32> seam_maps;
	int seams{0};
	const float seam_reach{DESCENTQUEST_SEAM_REACH * dqvr_units_per_meter()};
	const auto &own_unique = static_cast<const unique_segment &>(static_cast<const segment &>(segp)).sides[sidenum];
	const auto &own = Side_to_verts[sidenum];
	/* This wall's own facing (Newell's normal; its sign doesn't matter). */
	float facing[3]{};
	{
		std::array<std::array<float, 3>, 4> p;
		for (unsigned k = 0; k < 4; ++k)
			eye_space(segp.verts[own[static_cast<side_relative_vertnum>(k)]], p[k]);
		for (unsigned k = 0; k < 4; ++k)
		{
			const auto &a = p[k], &b = p[(k + 1) & 3];
			facing[0] += (a[1] - b[1]) * (a[2] + b[2]);
			facing[1] += (a[2] - b[2]) * (a[0] + b[0]);
			facing[2] += (a[0] - b[0]) * (a[1] + b[1]);
		}
		const float len = std::sqrt(facing[0] * facing[0] + facing[1] * facing[1] + facing[2] * facing[2]);
		if (!(len > 0))
			return;
		for (auto &x : facing)
			x /= len;
	}
	for (unsigned i = 0; i < 4; ++i)
	{
		const vertnum_t va = segp.verts[own[static_cast<side_relative_vertnum>(i)]];
		const vertnum_t vb = segp.verts[own[static_cast<side_relative_vertnum>((i + 1) & 3)]];
		/* The side of this segment along the edge. */
		std::optional<sidenum_t> along;
		for (const auto side : MAX_SIDES_PER_SEGMENT)
			if (side != sidenum && corner(segp, side, va) >= 0 && corner(segp, side, vb) >= 0)
			{
				along = side;
				break;
			}
		if (!along)
			continue;
		const segment *across = nullptr;
		sidenum_t across_side{};
		if (drawn(segp, *along))
		{
			across = &static_cast<const segment &>(segp);
			across_side = *along;
		}
		else
		{
			/* Open: the side of the next segment that carries on from the
			 * edge (not the one it is joined by, which has all four of the
			 * open side's corners). */
			const auto &next = *vcsegptr(segp.children[*along]);
			const auto &joined = Side_to_verts[*along];
			for (const auto side : MAX_SIDES_PER_SEGMENT)
			{
				if (corner(next, side, va) < 0 || corner(next, side, vb) < 0)
					continue;
				bool joining = true;
				for (unsigned k = 0; k < 4; ++k)
					if (corner(next, side, segp.verts[joined[static_cast<side_relative_vertnum>(k)]]) < 0)
						joining = false;
				if (joining)
					continue;
				if (drawn(next, side))
				{
					across = &next;
					across_side = side;
				}
				break;
			}
		}
		if (!across)
			continue;
		/* Its facing (Newell's normal), into its segment. */
		const auto &asv = Side_to_verts[across_side];
		std::array<std::array<float, 3>, 4> p;
		for (unsigned k = 0; k < 4; ++k)
			eye_space(across->verts[asv[static_cast<side_relative_vertnum>(k)]], p[k]);
		float normal[3]{}, centre[3]{}, c[3]{};
		for (unsigned k = 0; k < 4; ++k)
		{
			const auto &a = p[k], &b = p[(k + 1) & 3];
			normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
			normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
			normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
			for (unsigned j = 0; j < 3; ++j)
				c[j] += a[j] / 4;
		}
		for (const auto v : across->verts)
		{
			std::array<float, 3> q;
			eye_space(v, q);
			for (unsigned j = 0; j < 3; ++j)
				centre[j] += q[j] / across->verts.size();
		}
		std::array<float, 3> pa, pb;
		eye_space(va, pa);
		eye_space(vb, pb);
		float e[3] = {pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
		const float elen = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
		if (!(elen > 0))
			continue;
		float into = 0, along_e = 0;
		for (unsigned j = 0; j < 3; ++j)
		{
			e[j] /= elen;
			into += normal[j] * (centre[j] - c[j]);
		}
		if (into < 0)
			for (auto &x : normal)
				x = -x;
		/* Not a wall facing away from the eye (it isn't drawn: its colour
		 * would make a line along an outside edge seen from behind it). */
		if (normal[0] * -c[0] + normal[1] * -c[1] + normal[2] * -c[2] <= 0)
			continue;
		/* Square to the edge, so that the plane goes through it exactly. */
		for (unsigned j = 0; j < 3; ++j)
			along_e += normal[j] * e[j];
		for (unsigned j = 0; j < 3; ++j)
			normal[j] -= along_e * e[j];
		const float len = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		if (!(len > 0))
			continue;
		for (auto &x : normal)
			x /= len;
		const float cx = facing[1] * normal[2] - facing[2] * normal[1], cy = facing[2] * normal[0] - facing[0] * normal[2],
			cz = facing[0] * normal[1] - facing[1] * normal[0];
		const float slant = std::sqrt(cx * cx + cy * cy + cz * cz);
		if (slant < 0.3f)
		{
			/* Carrying straight on (within 17 degrees): no corner to
			 * soften, but if it has the same texture mapped differently,
			 * a seam to blend across. */
			if (base_texture && seams < 4 && across != &static_cast<const segment &>(segp))
			{
				const auto &their = static_cast<const unique_segment &>(*across).sides[across_side];
				if (their.tmap_num == own_unique.tmap_num &&
					descentquest_seam(segp, sidenum, own_unique, *across, across_side, their, va, vb, eye_space, corner, facing, seam_reach,
						&seam_planes[seams * 4], &seam_maps[seams * 8]))
					++seams;
			}
			continue;
		}
		float *const o = &planes[n * 4];
		for (unsigned j = 0; j < 3; ++j)
			o[j] = normal[j] / slant;
		o[3] = -(o[0] * pa[0] + o[1] * pa[1] + o[2] * pa[2]);
		/* Its light at each end of the edge (drawn from one to the other
		 * along it: until build 71 their average, all along, which drew a
		 * light line towards the darker end and a dark one towards the
		 * brighter), and its texture. (Not dimmed for transparency
		 * effects here: the tint is, below. Build 69 did both.) */
		const auto &uside = static_cast<const unique_segment &>(*across).sides[across_side];
		const int ka = corner(*across, across_side, va), kb = corner(*across, across_side, vb);
		lights[n] = ka < 0 || kb < 0 ? -1.0f : std::min(f2fl(uside.uvls[static_cast<side_relative_vertnum>(ka)].l), 1.0f);
		end_lights[n] = ka < 0 || kb < 0 ? -1.0f : std::min(f2fl(uside.uvls[static_cast<side_relative_vertnum>(kb)].l), 1.0f);
		for (unsigned j = 0; j < 3; ++j)
		{
			lines[n * 4 + j] = e[j] / elen;
			lines[n * 4 + 3] -= e[j] * pa[j] / elen;
		}
		textures[n] = 0;
		if (const auto ti{get_texture_index(uside.tmap_num)}; ti < Textures.size())
			if (const auto &bm = GameBitmaps[Textures[ti]]; bm.gltexture)
				textures[n] = bm.gltexture->handle;
		++n;
	}
	dqvr_set_edges(n, planes.data(), lights.data(), textures.data(), 0.02f * dqvr_units_per_meter() * strength);
	dqvr_set_edge_ends(lines.data(), end_lights.data());
	/* Those lights are static; this wall's, as drawn, are dimmed and
	 * flashed (the reactor's countdown): the same for theirs. */
	dqvr_set_edge_tint(tint[0], tint[1], tint[2]);
	dqvr_set_seams(seams, seam_planes.data(), seam_maps.data(), seam_reach, base_texture);
}

/* Corner shading: hands dqgl the walls of the segment that the side about
 * to be drawn meets in inside corners (Descent's segments are convex, so
 * every solid neighbouring side makes one; openings make none), as planes
 * in this eye's space, facing into the segment. The segment's vertices are
 * already rotated for this eye (Segment_points). */
void descentquest_set_corners(const shared_segment &segp, const sidenum_t sidenum)
{
	if (!(dqvr_settings()->corners > 0))
		return;
	const float sx = f2fl(Window_scale.x), sy = f2fl(Window_scale.y);
	if (!(sx > 0 && sy > 0))
		return;
	/* A vertex in the eye's space as handed to GL: true distances, z
	 * backwards. */
	const auto eye_space = [&](const vertnum_t v, float o[3]) {
		const auto &p = Segment_points[v].p3_vec;
		o[0] = f2fl(p.x) / sx;
		o[1] = f2fl(p.y) / sy;
		o[2] = -f2fl(p.z);
	};
	float centre[3]{};
	for (const auto v : segp.verts)
	{
		float p[3];
		eye_space(v, p);
		for (int k = 0; k < 3; ++k)
			centre[k] += p[k] / segp.verts.size();
	}
	std::array<float, 16> planes;
	int n{0};
	for (const auto &&[j, sv] : enumerate(Side_to_verts))
	{
		const auto side = static_cast<sidenum_t>(j);
		if (side == sidenum || side == Side_opposite[sidenum] || IS_CHILD(segp.children[side]))
			continue;
		float p[4][3], c[3]{}, normal[3]{};
		for (int i = 0; i < 4; ++i)
		{
			eye_space(segp.verts[sv[static_cast<side_relative_vertnum>(i)]], p[i]);
			for (int k = 0; k < 3; ++k)
				c[k] += p[i][k] / 4;
		}
		/* Newell's normal: fine for the slightly bent quads sides can be. */
		for (int i = 0; i < 4; ++i)
		{
			const float *a = p[i], *b = p[(i + 1) % 4];
			normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
			normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
			normal[2] += (a[0] - b[0]) * (a[1] + b[1]);
		}
		const float len = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		if (!(len > 0))
			continue;
		float into = 0;
		for (int k = 0; k < 3; ++k)
		{
			normal[k] /= len;
			into += normal[k] * (centre[k] - c[k]);
		}
		if (into < 0)
			for (auto &x : normal)
				x = -x;
		float *const o = &planes[n++ * 4];
		o[0] = normal[0];
		o[1] = normal[1];
		o[2] = normal[2];
		o[3] = -(normal[0] * c[0] + normal[1] * c[1] + normal[2] * c[2]);
	}
	dqvr_set_corners(n, planes.data());
}
#endif
}

namespace dsx {
/* Whether a wall texture repeats as rock does (ogl.cpp, as the level's
 * textures load): its seams, where it meets itself, are smoothed
 * (dqvr_set_seamless). Rock and what looks like it (the materials' organic:
 * Descent 1, by name), not doors (their frames are drawn to meet the wall
 * round them) and not lava (its large blobs ghost when blended across,
 * and it repeats cleanly anyway). Descent 2: none yet (its names are kept
 * elsewhere). */
bool descentquest_wall_repeats(const texture_index i)
{
#if DXX_BUILD_DESCENT == 1
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (i >= TmapInfo.size())
		return false;
	const auto &ti = TmapInfo[i];
	if ((descentquest_material_of(ti) & (DQVR_MATERIAL_ORGANIC | DQVR_MATERIAL_METAL)) != DQVR_MATERIAL_ORGANIC)
		return false;
	return !(std::tolower(static_cast<unsigned char>(ti.filename[0])) == 'd' && std::tolower(static_cast<unsigned char>(ti.filename[1])) == 'o' &&
		std::tolower(static_cast<unsigned char>(ti.filename[2])) == 'o' && std::tolower(static_cast<unsigned char>(ti.filename[3])) == 'r');
#else
	(void)i;
	return false;
#endif
}

#if DXX_BUILD_DESCENT == 1
/* Coloured lights (build 82), as Descent 1's texture names have them:
 *   - the lights framing the keyed doors (red, blue, gold): overlays that
 *     cast light (0.5), which Descent counts in its own light, white. With
 *     each, the light a segment they line casts (build 84): how far it
 *     turns the level's light there to its colour (within 4 units, less
 *     further off: playtesting found build 83's doors hardly coloured, as a
 *     light added to a door lit near the most it can be shows nothing), and
 *     a light added in that colour (its emission, a channel at a time: its
 *     highlights, and its colour where the light is dim). Colours purer
 *     than the strips' own (red 236 31 31, blue 73 73 255, gold 179 179 0);
 *     both parts balanced from the doors' own colours for a like change in
 *     what is seen (CIEDE2000: the tint 10 on a door face lit near the
 *     most, the added light at 60% of build 83's red), then both 85% of
 *     that (build 85: playtesting found red a little too strong), and red 55%
 *     of that again (build 86: still too red in playtesting, though it measured
 *     less coloured than blue: red on grey metal shows more);
 *   - robots' red panels (their engines), with their colour at full light
 *     (measured from the textures): glow02, bright red and flickering,
 *     glow04 deep red; lit like the rest of the robot in Descent, so dull
 *     in the dark.
 * In VR (not Descent's own look) they're drawn at full light and glow at
 * twice a wall's strength (DQVR_EMISSIVE_LIGHT: render_face and ogl.cpp
 * for the doors', interp.cpp for the robots'); with coloured light on, they
 * cast their colour per pixel (lighting.cpp: the doors' as lights of their
 * own, the robots' tinting the robot's light). Descent 2: none yet (its
 * names are kept elsewhere). */
namespace {
struct descentquest_door_light_texture
{
	std::string_view name;
	std::array<float, 4> light;	/* its emission (red, green, blue); its tint */
};
constexpr std::array<descentquest_door_light_texture, 3> descentquest_door_lights{{
	{"metl133", {0.190f, 0.019f, 0.015f, 0.062f}},	/* red: (255, 26, 20), added 0.075 (build 86: 55% of build 85's) */
	{"metl134", {0.051f, 0.092f, 0.418f, 0.118f}},	/* blue: (31, 56, 255), added 0.187 */
	{"metl135", {0.365f, 0.318f, 0.044f, 0.152f}},	/* gold: (255, 222, 31), added 0.242 */
}};
struct descentquest_light_texture
{
	std::string_view name;
	std::array<uint8_t, 3> colour;
};
constexpr std::array<descentquest_light_texture, 2> descentquest_robot_lights{{
	{"glow02", {255, 40, 40}},	/* bright red (and its frames) */
	{"glow04", {213, 0, 0}},	/* deep red */
}};
}

/* A wall texture's light (its emission and tint), if it is one of the keyed
 * doors'. */
const std::array<float, 4> *descentquest_coloured_light(const texture_index i)
{
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	if (i >= TmapInfo.size())
		return nullptr;
	static std::array<int8_t, MAX_TEXTURES> cache;
	static bool cache_ready;
	if (!cache_ready)
	{
		cache.fill(-2);
		cache_ready = true;
	}
	auto &c = cache[i];
	if (c == -2)
	{
		c = -1;
		const auto &ti = TmapInfo[i];
		char name[sizeof(ti.filename)]{};
		for (std::size_t k = 0; k + 1 < sizeof(name) && ti.filename[k]; ++k)
			name[k] = static_cast<char>(std::tolower(static_cast<unsigned char>(ti.filename[k])));
		for (std::size_t k = 0; k < descentquest_door_lights.size(); ++k)
			if (descentquest_door_lights[k].name == name)
				c = static_cast<int8_t>(k);
	}
	return c >= 0 ? &descentquest_door_lights[static_cast<std::size_t>(c)].light : nullptr;
}

/* A bitmap's colour, if it is one of robots' glowing textures (or one of
 * their frames). Looked up by name once, when first asked (in play: the
 * game's bitmaps are loaded by then, and stay where they are). */
const std::array<uint8_t, 3> *descentquest_glowing_bitmap(const grs_bitmap &bm)
{
	static std::unordered_map<const grs_bitmap *, uint8_t> found;
	static bool ready;
	if (!ready)
	{
		ready = true;
		for (std::size_t k = 0; k < descentquest_robot_lights.size(); ++k)
			for (int frame = -1; frame < 32; ++frame)
			{
				std::array<char, 16> name{};
				const auto &n = descentquest_robot_lights[k].name;
				if (frame < 0)
					std::snprintf(name.data(), name.size(), "%.*s", static_cast<int>(n.size()), n.data());
				else
					std::snprintf(name.data(), name.size(), "%.*s#%d", static_cast<int>(n.size()), n.data(), frame);
				if (const auto bi{piggy_find_bitmap(name)}; bi != bitmap_index{})
					found.emplace(&GameBitmaps[bi], static_cast<uint8_t>(k));
			}
	}
	const auto it = found.find(&bm);
	return it == found.end() ? nullptr : &descentquest_robot_lights[it->second].colour;
}
#endif
}
#endif

using std::min;
using std::max;

// (former) "detail level" values
#if DXX_USE_OGL
int Render_depth = MAX_RENDER_SEGS; //how many segments deep to render
#else
int Render_depth{20}; //how many segments deep to render
unsigned Max_linear_depth{50}; // Deepest segment at which linear interpolation will be used.
#endif

//used for checking if points have been rotated
int	Clear_window_color=-1;
int Clear_window{2};	// 1 = Clear whole background window, 2 = clear view portals into rest of world, 0 = no clear

// When any render function needs to know what's looking at it, it should 
// access Viewer members.
namespace dsx {
const object * Viewer = NULL;
}

#if !DXX_USE_EDITOR && defined(RELEASE)
constexpr
#endif
fix Render_zoom = 0x9000;					//the player's zoom factor

namespace {
static uint16_t s_current_generation;
#ifndef NDEBUG
static std::bitset<MAX_OBJECTS> object_rendered;
#endif
}

namespace dcx {

//Global vars for window clip test
int Window_clip_left,Window_clip_top,Window_clip_right,Window_clip_bot;

namespace {

static void add_light_and_saturate(fix &l, const fix add)
{
	static constexpr fix MAX_LIGHT{0x10000};	// max value
	l = (l >= MAX_LIGHT || add >= MAX_LIGHT)
		? MAX_LIGHT
		: std::min(l + add, MAX_LIGHT);
}

}

}

#if DXX_USE_EDITOR
int Render_only_bottom{0};
int Bottom_bitmap_num{9};
int _search_mode{0};			//true if looking for curseg,side,face
short _search_x,_search_y;	//pixel we're looking at
namespace {
static int found_face;
static sidenum_t found_side;
static segnum_t found_seg;
static objnum_t found_obj;
}
#else
constexpr int _search_mode = 0;
#endif

#ifdef NDEBUG		//if no debug code, set these vars to constants
#else

int Outline_mode{0};

int toggle_outline_mode(void)
{
	return Outline_mode = !Outline_mode;
}

namespace {

static void draw_outline(const g3_draw_line_context &context, const std::span<g3_draw_line_point *> pointlist)
{
	const auto e{pointlist.size() - 1u};
	range_for (const unsigned i, xrange(e))
		g3_draw_line(context, *pointlist[i], *pointlist[i + 1]);
	g3_draw_line(context, *pointlist[e], *pointlist[0]);
}

}
#endif

fix flash_scale;

#define FLASH_CYCLE_RATE f1_0

constexpr std::integral_constant<fix, FLASH_CYCLE_RATE> Flash_rate{};

//cycle the flashing light for when mine destroyed
namespace dsx {
void flash_frame()
{
	auto &LevelUniqueControlCenterState = LevelUniqueObjectState.ControlCenterState;
	static fixang flash_ang=0;

	if (Endlevel_sequence != endlevel_sequence::off)
		return;

	if (PaletteBlueAdd > 10 )		//whiting out
		return;

//	flash_ang += fixmul(FLASH_CYCLE_RATE,FrameTime);
#if DXX_BUILD_DESCENT == 2
	if (const auto Seismic_tremor_magnitude = LevelUniqueSeismicState.Seismic_tremor_magnitude)
	{
		fix	added_flash;

		added_flash = abs(Seismic_tremor_magnitude);
		if (added_flash < F1_0)
			added_flash *= 16;

		flash_ang += fixmul(Flash_rate, fixmul(FrameTime, added_flash+F1_0));
		flash_scale = fix_fastsin(flash_ang);
		flash_scale = (flash_scale + F1_0*3)/4;	//	gets in range 0.5 to 1.0
	} else
#endif
	if (LevelUniqueControlCenterState.Control_center_destroyed)
	{
		flash_ang += fixmul(Flash_rate,FrameTime);
		flash_scale = fix_fastsin(flash_ang);
		flash_scale = (flash_scale + f1_0)/2;
#if DXX_BUILD_DESCENT == 2
		if (GameUniqueState.Difficulty_level == Difficulty_level_type::_0)
			flash_scale = (flash_scale+F1_0*3)/4;
#endif
	}


}

namespace {

static constexpr int is_alphablend_eclip(const effect_index eclip_num)
{
	return
#if DXX_BUILD_DESCENT == 2
		eclip_num == effect_index::diagonal_force_field || eclip_num == effect_index::straight_force_field ||
#endif
		eclip_num == effect_index::fuel_center;
}

// ----------------------------------------------------------------------------
//	Render a face.
//	It would be nice to not have to pass in segnum and sidenum, but
//	they are used for our hideously hacked in headlight system.
//	vp is a pointer to vertex ids.
//	tmap1, tmap2 are texture map ids.  tmap2 is the pasty one.
static void render_face(grs_canvas &canvas, const shared_segment &segp, const sidenum_t sidenum, const unsigned nv, const std::array<vertnum_t, 4> &vp, const texture1_value tmap1, const texture2_value tmap2, std::array<g3s_uvl, 4> uvl_copy, const wall_is_doorway_result wid_flags)
{
	auto &LevelUniqueControlCenterState = LevelUniqueObjectState.ControlCenterState;
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
	grs_bitmap  *bm;

	std::array<g3_draw_tmap_point *, 4> pointlist;

	Assert(nv <= pointlist.size());

	range_for (const uint_fast32_t i, xrange(nv))
	{
		pointlist[i] = &Segment_points[vp[i]];
	}

#if DXX_BUILD_DESCENT == 1
	(void)segp;
	(void)wid_flags;
#if !DXX_USE_EDITOR
	(void)sidenum;
#endif
#elif DXX_BUILD_DESCENT == 2
	//handle cloaked walls
	if (wid_flags & WALL_IS_DOORWAY_FLAG::cloaked) {
		const auto wall_num = segp.shared_segment::sides[sidenum].wall_num;
		auto &Walls = LevelUniqueWallSubsystemState.Walls;
		auto &vcwallptr = Walls.vcptr;
		gr_settransblend(canvas, static_cast<gr_fade_level>(vcwallptr(wall_num)->cloak_value), gr_blend::normal);
		const uint8_t color = BM_XRGB(0, 0, 0);
		// set to black (matters for s3)

		g3_draw_poly(canvas, nv, pointlist, color);    // draw as flat poly
		gr_settransblend(canvas, GR_FADE_OFF, gr_blend::normal);

		return;
	}
#endif

#if DXX_USE_OGL
	grs_bitmap *bm2 = nullptr;
	if (!CGameArg.DbgUseOldTextureMerge)
	{
		const auto texture1_index{get_texture_index(tmap1)};
		if (texture1_index >= TmapInfo.size()) [[unlikely]]
			return;
		const auto texture1{Textures[texture1_index]};
		PIGGY_PAGE_IN(texture1);
		bm = &GameBitmaps[texture1];
		if (tmap2 != texture2_value::None)
		{
			const auto texture2_index{get_texture_index(tmap2)};
			if (texture2_index >= TmapInfo.size()) [[unlikely]]
				return;
			const auto texture2{Textures[texture2_index]};
			PIGGY_PAGE_IN(texture2);
			bm2 = &GameBitmaps[texture2];
			if (bm2->get_flag_mask(BM_FLAG_SUPER_TRANSPARENT))
			{
				bm2 = nullptr;
				bm = &texmerge_get_cached_bitmap(GameBitmaps, Textures, tmap1, tmap2);
			}
		}
	}else
#endif
		// New code for overlapping textures...
		if (tmap2 != texture2_value::None)
		{
			bm = &texmerge_get_cached_bitmap(GameBitmaps, Textures, tmap1, tmap2);
		} else {
			const auto texture1_index{get_texture_index(tmap1)};
			if (texture1_index >= TmapInfo.size()) [[unlikely]]
				return;
			const auto texture1{Textures[texture1_index]};
			bm = &GameBitmaps[texture1];
			PIGGY_PAGE_IN(texture1);
		}

	assert(!bm->get_flag_mask(BM_FLAG_PAGED_OUT));
	if (bm->get_flag_mask(BM_FLAG_PAGED_OUT)) [[unlikely]]
		/* The bitmap should only be paged out at this point if a game data
		 * file is missing.  If the game data is present, earlier code would
		 * have paged in the bitmap.
		 */
		return;

	std::array<g3s_lrgb, 4>		dyn_light;
#if DXX_BUILD_DESCENT == 1
	const auto Seismic_tremor_magnitude{0};
#elif DXX_BUILD_DESCENT == 2
	const auto Seismic_tremor_magnitude = LevelUniqueSeismicState.Seismic_tremor_magnitude;
#endif
	const auto control_center_destroyed = LevelUniqueControlCenterState.Control_center_destroyed;
	const auto need_flashing_lights = (control_center_destroyed | Seismic_tremor_magnitude);	//make lights flash
	auto &Dynamic_light = LevelUniqueLightState.Dynamic_light;
#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: with per-pixel lighting, the dynamic light is left out
	 * of the corners; dqgl adds it per pixel. */
	const bool descentquest_pixel{descentquest_pixel_lighting()};
	static constexpr g3s_lrgb descentquest_no_light{};
#endif
	//set light values for each vertex & build pointlist
	for (auto &&[dli, uvli, vpi] : zip(std::span(dyn_light).first(nv), uvl_copy, vp))
	{
#if defined(DXX_DESCENTQUEST)
		const g3s_lrgb &Dlvpi = descentquest_pixel ? descentquest_no_light : Dynamic_light[vpi];
#else
		auto &Dlvpi = Dynamic_light[vpi];
#endif
		dli.r = dli.g = dli.b = uvli.l;
		//the uvl struct has static light already in it

		//scale static light for destruction effect
		if (need_flashing_lights)	//make lights flash
			uvli.l = fixmul(flash_scale, uvli.l);
		//add in dynamic light (from explosions, etc.)
		add_light_and_saturate(uvli.l, (Dlvpi.r + Dlvpi.g + Dlvpi.b) / 3);

		// And now the same for the ACTUAL (rgb) light we want to use

		//scale static light for destruction effect
		if (need_flashing_lights)	//make lights flash
		{
			dli.g = dli.b = fixmul(flash_scale, uvli.l);
			dli.r = (!Seismic_tremor_magnitude && PlayerCfg.DynLightColor)
				? fixmul(std::max(static_cast<double>(flash_scale), f0_5 * 1.5), uvli.l) // let the mine glow red a little
				: dli.g;
		}

		// add light color
		add_light_and_saturate(dli.r, Dlvpi.r);
		add_light_and_saturate(dli.g, Dlvpi.g);
		add_light_and_saturate(dli.b, Dlvpi.b);
		if (PlayerCfg.AlphaEffects) // due to additive blending, transparent sprites will become invivible in font of white surfaces (lamps). Fix that with a little desaturation
		{
			dli.r *= .93;
			dli.g *= .93;
			dli.b *= .93;
		}
	}

	bool alpha = false;
	if (PlayerCfg.AlphaBlendEClips)
	{
		const auto texture1_index{get_texture_index(tmap1)};
		if (texture1_index >= TmapInfo.size()) [[unlikely]]
		{
			/* Do nothing - skip indexing into TmapInfo */
		}
		else if (is_alphablend_eclip(TmapInfo[texture1_index].eclip_num)) // set nice transparency/blending for some special effects (if we do more, we should maybe use switch here)
		{
			alpha = true;
			gr_settransblend(canvas, GR_FADE_OFF, gr_blend::additive_c);
		}
	}

#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: mark walls that give off light, for the glow in VR:
	 * textures that cast light by how much (light panels and screens
	 * fully), lava a little less (it covers large areas), and some
	 * animated ones that look lit (descentquest_animated_glow).
	 * Lava also shimmers, and throws embers. */
	{
		float emissive{0};
		bool lava{false};
#if DXX_BUILD_DESCENT == 1
		bool veins{false};	/* (build 104) a robot maker's veins: lit fully */
#endif
		const auto mark = [&](const texture_index i) {
			if (i >= TmapInfo.size()) [[unlikely]]
				return;
			const auto &ti = TmapInfo[i];
			if (+(ti.flags & tmapinfo_flag::lava))
			{
				emissive = std::max(emissive, 0.8f);
				lava = true;
			}
			else
			{
				emissive = std::max(emissive, std::min(f2fl(ti.lighting) / 0.6f, 1.0f));
#if DXX_BUILD_DESCENT == 1
				if (DescentQuest_vr_eye >= 0)
				{
					emissive = std::max(emissive, descentquest_animated_glow(i));
					veins = veins || descentquest_vein_texture(i);
				}
#endif
			}
		};
		mark(get_texture_index(tmap1));
#if DXX_BUILD_DESCENT == 1
		/* (Build 110) The veins: their glow and their own light by how awake
		 * their robot maker is (descentquest_maker_awake): asleep, barely
		 * more than the rock round them; awake, a gentle glow (build 104's:
		 * lit fully, 1.25, and glowing 0.8, "too prominently"). */
		float vein_awake{0};
		if (DescentQuest_vr_eye >= 0 && !dqvr_classic())
		{
			if (!veins && tmap2 != texture2_value::None)
			{
				const auto i2{get_texture_index(tmap2)};
				veins = i2 < TmapInfo.size() && descentquest_vein_texture(i2);
			}
			if (veins)
			{
				vein_awake = descentquest_maker_awake(segp);
				emissive = std::max(emissive, VEIN_GLOW[0] + (VEIN_GLOW[1] - VEIN_GLOW[0]) * vein_awake);
			}
		}
		/* The keyed doors' coloured lights (descentquest_coloured_light):
		 * the overlay drawn as a light (ogl.cpp), the wall under it
		 * keeping its own strength (else the rock round a light glowed as
		 * strongly as the light). */
		if (tmap2 != texture2_value::None && DescentQuest_vr_eye >= 0 && !dqvr_classic() &&
			descentquest_coloured_light(get_texture_index(tmap2)))
			DescentQuest_lit_overlay = DQVR_EMISSIVE_LIGHT;
		/* The same strips as the wall's own texture (build 85: level 2's
		 * blue door): the wall drawn as a light, as the overlay is (at full
		 * light, glowing as strongly). */
		else if (tmap2 == texture2_value::None && DescentQuest_vr_eye >= 0 && !dqvr_classic() &&
			descentquest_coloured_light(get_texture_index(tmap1)))
		{
			emissive = DQVR_EMISSIVE_LIGHT;
			for (auto &l : std::span(dyn_light).first(nv))
				l = {F1_0, F1_0, F1_0};
		}
		else
#endif
		if (tmap2 != texture2_value::None)
			mark(get_texture_index(tmap2));
		dqvr_set_emissive(emissive);
		if (DescentQuest_vr_eye >= 0)
		{
			if (lava)
				dqvr_set_surface(DQVR_SURFACE_LAVA);
#if DXX_BUILD_DESCENT == 1
			else if (veins && !dqvr_classic())
			{
				dqvr_set_surface(DQVR_SURFACE_VEINS);
				dqvr_set_surface_strength(VEIN_LIT[0] + (VEIN_LIT[1] - VEIN_LIT[0]) * vein_awake);
			}
			if (DescentQuest_vr_eye == 0 && lava)
				descentquest_surface_particles(segp, sidenum, nv, vp, DQVR_FX_EMBERS);
#endif
		}
	}
	/* Per-pixel lighting: saturating as the corners do (at 1, then the
	 * alpha effects' slight darkening). */
	if (descentquest_pixel)
	{
		dqvr_set_pixel_lighting(PlayerCfg.AlphaEffects ? .93f : 1.0f);
#if DXX_BUILD_DESCENT == 1
		/* Corner shading: the walls this side meets in inside corners. */
		descentquest_set_corners(segp, sidenum);
		/* The walls across its edges, for softening the seams; and the
		 * walls carrying on with the same texture, mapped differently,
		 * to blend across (the base texture alone, not a merged one). */
		const grs_bitmap *const descentquest_base = &GameBitmaps[Textures[get_texture_index(tmap1)]];
		/* What the lights were multiplied by above, as drawn: the
		 * flashing (twice: uvli.l, then the colour from it), the red
		 * glow, the alpha effects' darkening. */
		std::array<float, 3> descentquest_tint{1, 1, 1};
		if (need_flashing_lights)
		{
			const float f = f2fl(flash_scale);
			descentquest_tint = {f * ((!Seismic_tremor_magnitude && PlayerCfg.DynLightColor) ? std::max(f, 0.75f) : f), f * f, f * f};
		}
		if (PlayerCfg.AlphaEffects)
			for (auto &x : descentquest_tint)
				x *= .93f;
		descentquest_set_edges(segp, sidenum, bm && bm->gltexture && bm == descentquest_base ? bm->gltexture->handle : 0, descentquest_tint);
#endif
	}
#endif
#if defined(DXX_DESCENTQUEST) && DXX_BUILD_DESCENT == 1 && DXX_USE_OGL
	/* Animation frames in between: lava and the energy centre's field, in
	 * VR, not Descent's own look (not under an overlay: drawn in two). */
	const bool descentquest_frames{DescentQuest_vr_eye >= 0 && !dqvr_classic() && !bm2 && descentquest_wall_next_frame(get_texture_index(tmap1))};
#endif
#if DXX_USE_EDITOR
	if (Render_only_bottom && sidenum == sidenum_t::WBOTTOM)
		g3_draw_tmap(canvas, nv, pointlist, uvl_copy, dyn_light, GameBitmaps[Textures[Bottom_bitmap_num]], draw_tmap);
	else
#endif

#if DXX_USE_OGL
		if (bm2){
			g3_draw_tmap_2(canvas, nv, pointlist, uvl_copy, dyn_light, *bm, *bm2, get_texture_rotation_low(tmap2), draw_tmap);
		}else
#endif
			g3_draw_tmap(canvas, nv, pointlist, uvl_copy, dyn_light, *bm, draw_tmap);
#if defined(DXX_DESCENTQUEST)
#if DXX_BUILD_DESCENT == 1 && DXX_USE_OGL
	if (descentquest_frames)
		descentquest_no_next_frame();
#endif
	dqvr_set_emissive(0);
	DescentQuest_lit_overlay = 0;
	dqvr_set_surface(0);
	dqvr_set_pixel_lighting(0);
	dqvr_set_corners(0, nullptr);
	dqvr_set_edges(0, nullptr, nullptr, nullptr, 0);
	dqvr_set_seams(0, nullptr, nullptr, 0, 0);
#if DXX_BUILD_DESCENT == 1
	/* Bump mapping: tag the textures just drawn with their materials. A
	 * merged base-and-overlay texture takes the base's. */
	if (descentquest_pixel)
	{
		descentquest_tag_texture(*bm, get_texture_index(tmap1));
		if (bm2)
			descentquest_tag_texture(*bm2, get_texture_index(tmap2));
	}
#endif
#endif

	if (alpha)
		gr_settransblend(canvas, GR_FADE_OFF, gr_blend::normal); // revert any transparency / blending setting back to normal

#ifndef NDEBUG
	if (Outline_mode)
	{
		const uint8_t color = BM_XRGB(63, 63, 63);
		g3_draw_line_context context{canvas, color};
		draw_outline(context, std::span(pointlist).first(nv));
	}
#endif
}
}
}

namespace {
// ----------------------------------------------------------------------------
//	Only called if editor active.
//	Used to determine which face was clicked on.
static void check_face(grs_canvas &canvas, const vmsegidx_t segnum, const sidenum_t sidenum, const unsigned facenum, const unsigned nv, const std::array<vertnum_t, 4> &vp, const texture1_value tmap1, const texture2_value tmap2, const std::array<g3s_uvl, 4> &uvl_copy)
{
#if DXX_USE_EDITOR
	if (_search_mode) {
		std::array<g3s_lrgb, 4> dyn_light{};
		std::array<g3_draw_tmap_point *, 4> pointlist;
#if DXX_USE_OGL
		(void)tmap1;
		(void)tmap2;
#else
		grs_bitmap *const bm = (tmap2 != texture2_value::None)
			? &texmerge_get_cached_bitmap(GameBitmaps, Textures, tmap1, tmap2)
			: &GameBitmaps[Textures[get_texture_index(tmap1)]];
#endif
		range_for (const uint_fast32_t i, xrange(nv))
		{
			dyn_light[i].r = dyn_light[i].g = dyn_light[i].b = uvl_copy[i].l;
			pointlist[i] = &Segment_points[vp[i]];
		}

#if DXX_USE_OGL
		ogl_end_frame();
#endif
		{
		uint8_t color{0};
			gr_pixel(canvas.cv_bitmap, _search_x, _search_y, color);	//set our search pixel to color zero
		}
#if DXX_USE_OGL
		ogl_start_frame(canvas);
#endif
		{
#if DXX_USE_OGL
			const uint8_t color = 1;
			g3_draw_poly(canvas, nv, pointlist, color);
#else
			const auto save_lighting{Lighting_on};
			Lighting_on = 2;
			g3_draw_tmap(canvas, nv, pointlist, uvl_copy, dyn_light, *bm, draw_tmap);
			Lighting_on = save_lighting;
#endif
		}

		if (gr_ugpixel(canvas.cv_bitmap,_search_x,_search_y) == 1) {
			found_seg = segnum;
			found_obj = object_none;
			found_side = sidenum;
			found_face = facenum;
		}
	}
#else
	(void)canvas;
	(void)segnum;
	(void)sidenum;
	(void)facenum;
	(void)nv;
	(void)vp;
	(void)tmap1;
	(void)tmap2;
	(void)uvl_copy;
#endif
}

template <std::size_t... N>
static inline void check_render_face(grs_canvas &canvas, std::index_sequence<N...>, const vcsegptridx_t segnum, const sidenum_t sidenum, const unsigned facenum, const std::array<vertnum_t, 4> &ovp, const texture1_value tmap1, const texture2_value tmap2, const std::array<uvl, 4> &uvlp, const wall_is_doorway_result wid_flags, const std::size_t nv)
{
	const std::array<vertnum_t, 4> vp{{ovp[N]...}};
	const std::array<g3s_uvl, 4> uvl_copy{{
		{uvlp[N].u, uvlp[N].v, uvlp[N].l}...
	}};
	render_face(canvas, segnum, sidenum, nv, vp, tmap1, tmap2, uvl_copy, wid_flags);
	check_face(canvas, segnum, sidenum, facenum, nv, vp, tmap1, tmap2, uvl_copy);
}

template <std::size_t N0, std::size_t N1, std::size_t N2, std::size_t N3>
static inline void check_render_face(grs_canvas &canvas, std::index_sequence<N0, N1, N2, N3> is, const vcsegptridx_t segnum, const sidenum_t sidenum, const unsigned facenum, const std::array<vertnum_t, 4> &vp, const texture1_value tmap1, const texture2_value tmap2, const std::array<uvl, 4> &uvlp, const wall_is_doorway_result wid_flags)
{
	check_render_face(canvas, is, segnum, sidenum, facenum, vp, tmap1, tmap2, uvlp, wid_flags, 4);
}

/* Avoid default constructing final element of uvl_copy; if any members
 * are default constructed, gcc zero initializes all members.
 */
template <std::size_t N0, std::size_t N1, std::size_t N2>
static inline void check_render_face(grs_canvas &canvas, std::index_sequence<N0, N1, N2>, const vcsegptridx_t segnum, const sidenum_t sidenum, const unsigned facenum, const std::array<vertnum_t, 4> &vp, const texture1_value tmap1, const texture2_value tmap2, const std::array<uvl, 4> &uvlp, const wall_is_doorway_result wid_flags)
{
	check_render_face(canvas, std::index_sequence<N0, N1, N2, 3>(), segnum, sidenum, facenum, vp, tmap1, tmap2, uvlp, wid_flags, 3);
}

constexpr std::integral_constant<fix, (F1_0/4)> Tulate_min_dot{};
//--unused-- fix	Tulate_min_ratio = (2*F1_0);
constexpr std::integral_constant<fix, (F1_0*15/16)> Min_n0_n1_dot{};
}

// -----------------------------------------------------------------------------------
//	Render a side.
//	Check for normal facing.  If so, render faces on side dictated by sidep->type.
namespace dsx {
namespace {
static void render_side(fvcvertptr &vcvertptr, grs_canvas &canvas, const vcsegptridx_t segp, const sidenum_t sidenum, const wall_is_doorway_result wid_flags, const vms_vector &Viewer_eye)
{
	fix		min_dot, max_dot;

	if (!(wid_flags & WALL_IS_DOORWAY_FLAG::render))		//if (WALL_IS_DOORWAY(segp, sidenum) == wall_is_doorway_result::no_wall)
		return;

	const auto vertnum_list = get_side_verts(segp,sidenum);

	//	Regardless of whether this side is comprised of a single quad, or two triangles, we need to know one normal, so
	//	deal with it, get the dot product.
	const auto &sside = segp->shared_segment::sides[sidenum];
	const unsigned which_vertnum =
		(sside.type == side_type::tri_13)
			? 1
			: 0;
	const auto tvec = vm_vec_normalized_quick(vm_vec_build_sub(Viewer_eye, vcvertptr(vertnum_list[which_vertnum])));
	auto &normals = sside.normals;
	const auto v_dot_n0 = vm_vec_build_dot(tvec, normals[0]);
	//	========== Mark: Here is the change...beginning here: ==========

	std::index_sequence<0, 1, 2, 3> is_quad;
	const auto &uside = segp->unique_segment::sides[sidenum];
	if (sside.type == side_type::quad)
	{
		if (v_dot_n0 >= 0) {
			check_render_face(canvas, is_quad, segp, sidenum, 0, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
		}
	} else {
		//	========== Mark: The change ends here. ==========

		//	Although this side has been triangulated, because it is not planar, see if it is acceptable
		//	to render it as a single quadrilateral.  This is a function of how far away the viewer is, how non-planar
		//	the face is, how normal to the surfaces the view is.
		//	Now, if both dot products are close to 1.0, then render two triangles as a single quad.
		const auto v_dot_n1 = vm_vec_build_dot(tvec, normals[1]);

		if (v_dot_n0 < v_dot_n1) {
			min_dot = v_dot_n0;
			max_dot = v_dot_n1;
		} else {
			min_dot = v_dot_n1;
			max_dot = v_dot_n0;
		}

		//	Determine whether to detriangulate side: (speed hack, assumes Tulate_min_ratio == F1_0*2, should fixmul(min_dot, Tulate_min_ratio))
		if (DETRIANGULATION && (min_dot + F1_0 / 256 > max_dot || (Viewer->segnum != segp && min_dot > Tulate_min_dot && max_dot < min_dot * 2)) &&
			//	The other detriangulation code doesn't deal well with badly non-planar sides.
			vm_vec_build_dot(normals[0], normals[1]) >= Min_n0_n1_dot
			)
		{
			check_render_face(canvas, is_quad, segp, sidenum, 0, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
		} else {
			if (sside.type == side_type::tri_02)
			{
				if (v_dot_n0 >= 0) {
					check_render_face(canvas, std::index_sequence<0, 1, 2>(), segp, sidenum, 0, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
				}

				if (v_dot_n1 >= 0) {
					// want to render from vertices 0, 2, 3 on side
					check_render_face(canvas, std::index_sequence<0, 2, 3>(), segp, sidenum, 1, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
				}
			}
			else if (sside.type == side_type::tri_13)
			{
				if (v_dot_n1 >= 0) {
					// rendering 1,2,3, so just skip 0
					check_render_face(canvas, std::index_sequence<1, 2, 3>(), segp, sidenum, 1, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
				}

				if (v_dot_n0 >= 0) {
					// want to render from vertices 0,1,3
					check_render_face(canvas, std::index_sequence<0, 1, 3>(), segp, sidenum, 0, vertnum_list, uside.tmap_num, uside.tmap_num2, uside.uvls, wid_flags);
				}

			} else
				throw shared_side::illegal_type(segp, sside);
		}
	}

}

#if DXX_USE_EDITOR
static void render_object_search(grs_canvas &canvas, const d_level_unique_light_state &LevelUniqueLightState, const vmobjptridx_t obj)
{
	int changed{0};

	//note that we draw each pixel object twice, since we cannot control
	//what color the object draws in, so we try color 0, then color 1,
	//in case the object itself is rendering color 0

	{
	const uint8_t color = 0;
	//set our search pixel to color zero
#if DXX_USE_OGL
	ogl_end_frame();

	// For OpenGL we use gr_rect instead of gr_pixel,
	// because in some implementations (like my Macbook Pro 5,1)
	// point smoothing can't be turned off.
	// Point smoothing would change the pixel to dark grey, but it MUST be black.
	// Making a 3x3 rectangle wouldn't matter
	// (but it only seems to draw a single pixel anyway)
	gr_rect(canvas, _search_x - 1, _search_y - 1, _search_x + 1, _search_y + 1, color);

	ogl_start_frame(canvas);
#else
	gr_pixel(canvas.cv_bitmap, _search_x, _search_y, color);
#endif
	}
	render_object(canvas, LevelUniqueLightState, obj);
	if (gr_ugpixel(canvas.cv_bitmap,_search_x,_search_y) != 0)
		changed=1;

	{
		const uint8_t color = 1;
#if DXX_USE_OGL
	ogl_end_frame();
	gr_rect(canvas, _search_x - 1, _search_y - 1, _search_x + 1, _search_y + 1, color);
	ogl_start_frame(canvas);
#else
	gr_pixel(canvas.cv_bitmap, _search_x, _search_y, color);
#endif
	}
	render_object(canvas, LevelUniqueLightState, obj);
	if (gr_ugpixel(canvas.cv_bitmap,_search_x,_search_y) != 1)
		changed=1;

	if (changed) {
		if (obj->segnum != segment_none)
			Cursegp = imsegptridx(obj->segnum);
		found_seg = segment_none;
		found_obj = obj;
	}
}
#endif

static void do_render_object(grs_canvas &canvas, const d_level_unique_light_state &LevelUniqueLightState, const vmobjptridx_t obj, window_rendered_data &window)
{
	std::size_t count{0};

	#ifndef NDEBUG
	if (object_rendered[obj]) {		//already rendered this...
		Int3();		//get Matt!!!
		return;
	}

	object_rendered[obj] = true;
	#endif

#if DXX_BUILD_DESCENT == 2
   if (Newdemo_state==ND_STATE_PLAYBACK)  
	 {
	  if ((DemoDoingLeft==6 || DemoDoingRight==6) && obj->type==object_type::OBJ_PLAYER)
		{
			// A nice fat hack: keeps the player ship from showing up in the
			// small extra view when guiding a missile in the big window
			
  			return; 
		}
	 }
#endif

	//	Added by MK on 09/07/94 (at about 5:28 pm, CDT, on a beautiful, sunny late summer day!) so
	//	that the guided missile system will know what objects to look at.
	//	I didn't know we had guided missiles before the release of D1. --MK
	if (obj->type == object_type::OBJ_ROBOT && obj->ctype.ai_info.ail.player_awareness_type == player_awareness_type_t::PA_NONE && (obj.get_unchecked_index() & 3) == (d_tick_count & 3))
		window.rendered_robots.emplace_back(obj);

	if ((count++ > MAX_OBJECTS) || (obj->next == obj)) {
		Int3();					// infinite loop detected
		obj->next = object_none;		// won't this clean things up?
		return;					// get out of this infinite loop!
	}

		//g3_draw_object(obj->class_id,&obj->pos,&obj->orient,obj->size);

	//check for editor object

#if DXX_USE_EDITOR
	if (_search_mode)
		render_object_search(canvas, LevelUniqueLightState, obj);
	else
	#endif
		//NOTE LINK TO ABOVE
		render_object(canvas, LevelUniqueLightState, obj);

	for (auto n = obj->attached_obj; n != object_none;)
	{
		const auto &&o = obj.absolute_sibling(n);
		Assert(o->type == object_type::OBJ_FIREBALL);
		assert(o->control_source == object::control_type::explosion);
		Assert(o->flags & OF_ATTACHED);
		n = o->ctype.expl_info.next_attach;

		render_object(canvas, LevelUniqueLightState, o);
	}
}
}
}

//increment counter for checking if points rotated
//This must be called at the start of the frame if rotate_list() will be used
void render_start_frame()
{
	if (s_current_generation == std::numeric_limits<decltype(s_current_generation)>::max())
	{
		Segment_points = {};
		s_current_generation = 0;
	}
	++ s_current_generation;
}

//Given a lit of point numbers, rotate any that haven't been rotated this frame
g3s_codes rotate_list(fvcvertptr &vcvertptr, const std::span<const vertnum_t> pointnumlist)
{
	g3s_codes cc;
	const auto current_generation{s_current_generation};
	const auto cheats_acid{cheats.acid};
	const float f{
		likely(!cheats_acid)
			? 0.f /* unused */
			: (static_cast<float>(timer_query()) / F0_5)
	};

	for (const auto pnum : pointnumlist)
	{
		auto &pnt = Segment_points[pnum];
		if (pnt.p3_last_generation != current_generation)
		{
			pnt.p3_last_generation = current_generation;
			auto &v = *vcvertptr(pnum);
			g3_rotate_point(pnt, likely(!cheats_acid) ? v : (
				vertex{
					v.x + fl2f(sinf(f + f2fl(v.x))),
					v.y + fl2f(sinf(f * 1.5f + f2fl(v.y))),
					v.z + fl2f(sinf(f * 2.5f + f2fl(v.z))),
				}
			));
		}
		cc.uand &= pnt.p3_codes;
		cc.uor  |= pnt.p3_codes;
	}

	return cc;

}

namespace {
//Given a lit of point numbers, project any that haven't been projected
static void project_list(const std::array<vertnum_t, 8> &pointnumlist)
{
	range_for (const auto pnum, pointnumlist)
	{
		auto &p = Segment_points[pnum];
		if (!(p.p3_flags & projection_flag::projected))
			g3_project_point(p);
	}
}
}


// -----------------------------------------------------------------------------------
#if !DXX_USE_OGL
namespace dsx {
namespace {
static void render_segment(fvcvertptr &vcvertptr, fvcwallptr &vcwallptr, const vms_vector &Viewer_eye, grs_canvas &canvas, const vcsegptridx_t seg)
{
	if (rotate_list(vcvertptr, seg->verts).uand == clipping_code::None)
	{		//all off screen?

#if DXX_BUILD_DESCENT == 2
		if (Viewer->type != object_type::OBJ_ROBOT)
#endif
		{
			LevelUniqueAutomapState.Automap_visited[seg] = 1;
		}

		for (const auto sn : MAX_SIDES_PER_SEGMENT)
			render_side(vcvertptr, canvas, seg, sn, WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, sn), Viewer_eye);
	}

	//draw any objects that happen to be in this segment

	//sort objects!
	//object_sort_segment_objects( seg );
}
}
}
#endif

#if DXX_USE_EDITOR
#ifndef NDEBUG

namespace {
constexpr fix CROSS_WIDTH = i2f(8);
constexpr fix CROSS_HEIGHT = i2f(8);

//draw outline for curside
static void outline_seg_side(grs_canvas &canvas, const shared_segment &seg, const sidenum_t _side, const side_relative_vertnum edge, const side_relative_vertnum vert)
{
	auto &verts = seg.verts;
	auto &LevelSharedVertexState = LevelSharedSegmentState.get_vertex_state();
	auto &Vertices = LevelSharedVertexState.get_vertices();
	auto &vcvertptr = Vertices.vcptr;
	if (rotate_list(vcvertptr, verts).uand == clipping_code::None)
	{		//all off screen?
		//render curedge of curside of curseg in green

		const uint8_t color = BM_XRGB(0, 63, 0);
		auto &sv = Side_to_verts[_side];
		g3_draw_line(g3_draw_line_context{canvas, color}, Segment_points[verts[sv[edge]]], Segment_points[verts[sv[next_side_vertex(edge)]]]);

		//draw a little cross at the current vert

		const auto pnt = &Segment_points[verts[sv[vert]]];

		g3_project_point(*pnt);		//make sure projected

//		gr_line(pnt->p3_sx-CROSS_WIDTH,pnt->p3_sy,pnt->p3_sx+CROSS_WIDTH,pnt->p3_sy);
//		gr_line(pnt->p3_sx,pnt->p3_sy-CROSS_HEIGHT,pnt->p3_sx,pnt->p3_sy+CROSS_HEIGHT);

		gr_line(canvas, pnt->p3_sx - CROSS_WIDTH, pnt->p3_sy, pnt->p3_sx, pnt->p3_sy - CROSS_HEIGHT, color);
		gr_line(canvas, pnt->p3_sx, pnt->p3_sy - CROSS_HEIGHT, pnt->p3_sx + CROSS_WIDTH, pnt->p3_sy, color);
		gr_line(canvas, pnt->p3_sx + CROSS_WIDTH, pnt->p3_sy, pnt->p3_sx, pnt->p3_sy + CROSS_HEIGHT, color);
		gr_line(canvas, pnt->p3_sx, pnt->p3_sy + CROSS_HEIGHT, pnt->p3_sx - CROSS_WIDTH, pnt->p3_sy, color);
	}
}
}

#endif
#endif

namespace dcx {

namespace {

static clipping_code code_window_point(const fix x, const fix y, const rect &w)
{
	clipping_code code{};
	if (x <= w.left)
		code |= clipping_code::off_left;
	if (x >= w.right)
		code |= clipping_code::off_right;

	if (y <= w.top)
		code |= clipping_code::off_top;
	if (y >= w.bot)
		code |= clipping_code::off_bot;

	return code;
}

}

//Given two sides of segment, tell the two verts which form the 
//edge between them
constexpr enumerated_array<
	enumerated_array<
		std::array<segment_relative_vertnum, 2>,
		6, sidenum_t>,
	6, sidenum_t> Two_sides_to_edge = {{{
	{{{
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_3, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_2, segment_relative_vertnum::_6}},
		{{segment_relative_vertnum::_6, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum::_2, segment_relative_vertnum::_3}}
	}}},
	{{{
		{{segment_relative_vertnum::_3, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_4}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_4, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_3}}
	}}},
	{{{
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_4}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_1, segment_relative_vertnum::_5}},
		{{segment_relative_vertnum::_4, segment_relative_vertnum::_5}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_1}}
	}}},
	{{{
		{{segment_relative_vertnum::_2, segment_relative_vertnum::_6}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_1, segment_relative_vertnum::_5}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum::_5, segment_relative_vertnum::_6}},
		{{segment_relative_vertnum::_1, segment_relative_vertnum::_2}}
	}}},
	{{{
		{{segment_relative_vertnum::_6, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum::_4, segment_relative_vertnum::_7}},
		{{segment_relative_vertnum::_4, segment_relative_vertnum::_5}},
		{{segment_relative_vertnum::_5, segment_relative_vertnum::_6}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}}
	}}},
	{{{
		{{segment_relative_vertnum::_2, segment_relative_vertnum::_3}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_3}},
		{{segment_relative_vertnum::_0, segment_relative_vertnum::_1}},
		{{segment_relative_vertnum::_1, segment_relative_vertnum::_2}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}},
		{{segment_relative_vertnum{0xff}, segment_relative_vertnum{0xff}}}
	}}}
}}};

namespace {

//given an edge specified by two verts, give the two sides on that edge
constexpr std::array<
	std::array<
		std::array<sidenum_t, 2>,
		8>,
	8> Edge_to_sides = {{
	{{  {{side_none,side_none}},	 {{sidenum_t::WRIGHT,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{sidenum_t::WTOP,sidenum_t::WFRONT}},	 {{sidenum_t::WTOP,sidenum_t::WRIGHT}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}}	}},
	{{  {{sidenum_t::WRIGHT,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{sidenum_t::WBOTTOM,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WRIGHT,sidenum_t::WBOTTOM}},	 {{side_none,side_none}},	 {{side_none,side_none}}	}},
	{{  {{side_none,side_none}},	 {{sidenum_t::WBOTTOM,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WBOTTOM}},	 {{side_none,side_none}}	}},
	{{  {{sidenum_t::WTOP,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WFRONT}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WTOP}}	}},
	{{  {{sidenum_t::WTOP,sidenum_t::WRIGHT}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WRIGHT,sidenum_t::WBACK}},	 {{side_none,side_none}},	 {{sidenum_t::WTOP,sidenum_t::WBACK}}	}},
	{{  {{side_none,side_none}},	 {{sidenum_t::WRIGHT,sidenum_t::WBOTTOM}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WRIGHT,sidenum_t::WBACK}},	 {{side_none,side_none}},	 {{sidenum_t::WBOTTOM,sidenum_t::WBACK}},	 {{side_none,side_none}}	}},
	{{  {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WBOTTOM}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WBOTTOM,sidenum_t::WBACK}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WBACK}}	}},
	{{  {{side_none,side_none}},	 {{side_none,side_none}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WTOP}},	 {{sidenum_t::WTOP,sidenum_t::WBACK}},	 {{side_none,side_none}},	 {{sidenum_t::WLEFT,sidenum_t::WBACK}},	 {{side_none,side_none}}	}},
}};

//@@//perform simple check on tables
//@@check_check()
//@@{
//@@	int i,j;
//@@
//@@	for (i=0;i<8;i++)
//@@		for (j=0;j<8;j++)
//@@			Assert(Edge_to_sides[i][j][0] == Edge_to_sides[j][i][0] && 
//@@					Edge_to_sides[i][j][1] == Edge_to_sides[j][i][1]);
//@@
//@@	for (i=0;i<6;i++)
//@@		for (j=0;j<6;j++)
//@@			Assert(Two_sides_to_edge[i][j][0] == Two_sides_to_edge[j][i][0] && 
//@@					Two_sides_to_edge[i][j][1] == Two_sides_to_edge[j][i][1]);
//@@
//@@
//@@}

//given an edge, tell what side is on that edge
static std::optional<sidenum_t> find_seg_side(const shared_segment &seg, const std::array<vertnum_t, 2> &verts, const sidenum_t notside)
{
	const auto v0{verts[0]};
	const auto v1{verts[1]};

	const auto b{begin(seg.verts)};
	const auto e{end(seg.verts)};
	auto iv0{e};
	auto iv1{e};
	for (auto i = b;;)
	{
		if (iv0 == e && *i == v0)
		{
			iv0 = i;
			if (iv1 != e)
				/* If both iterators are set, break */
				break;
		}
		if (iv1 == e && *i == v1)
		{
			iv1 = i;
			if (iv0 != e)
				/* If both iterators are set, break */
				break;
		}
		if (++i == e)
			return std::nullopt;
	}

	const auto &eptr = Edge_to_sides[std::distance(b, iv0)][std::distance(b, iv1)];

	const auto side0{eptr[0]};
	const auto side1{eptr[1]};
	if (side0 == side_none && side1 == side_none)
		/* This never happens in a well-formed level.  However, levels with
		 * invalid geometry can trigger this path.
		 */
		return std::nullopt;

	if (side0 != notside) {
		Assert(side1==notside);
		return side0;
	}
	else {
		Assert(side0==notside);
		return side1;
	}
}

[[nodiscard]]
static fix compare_child(fvcvertptr &vcvertptr, const vms_vector &Viewer_eye, const shared_segment &seg, const shared_segment &cseg, const sidenum_t edgeside)
{
	const auto &cside = cseg.sides[edgeside];
	const auto ctype{cside.type};
	const auto &sv = Side_to_verts[edgeside][ctype == side_type::tri_13 ? side_relative_vertnum::_1 : side_relative_vertnum::_0];
	const auto &temp{vm_vec_build_sub(Viewer_eye, vcvertptr(seg.verts[sv]))};
	const auto &cnormal = cside.normals;
	const auto d0{vm_vec_build_dot(cnormal[0], temp)};
	if (d0 < 0)
		return d0;
	if (ctype == side_type::quad)
		/* For a quad side, both normals are the same, so the result computed
		 * below would have the same value as `d0`.  Skip computing that result
		 * and just return `d0`.
		 */
		return d0;
	return vm_vec_build_dot(cnormal[1], temp);
}

//see if the order matters for these two children.
[[nodiscard]]
static bool compare_children(fvcvertptr &vcvertptr, const vms_vector &Viewer_eye, const vcsegptridx_t seg, const sidenum_t s0, const sidenum_t s1)
{
	Assert(s0 != side_none && s1 != side_none);

	if (s0 == s1)
		return false;
	if (Side_opposite[s0] == s1)
		return false;
	//find normals of adjoining sides
	const shared_segment &sseg = seg;
	auto &edge = Two_sides_to_edge[s0][s1];
	const std::array<vertnum_t, 2> edge_verts = {
		{sseg.verts[edge[0]], sseg.verts[edge[1]]}
	};
	const auto &&seg0 = seg.absolute_sibling(sseg.children[s0]);
	const auto edgeside0 = find_seg_side(seg0, edge_verts, find_connect_side(seg, seg0));
	if (!edgeside0)
		return false;
	const auto r0{compare_child(vcvertptr, Viewer_eye, seg, seg0, *edgeside0) < 0};
	if (!r0)
		return r0;
	const auto &&seg1 = seg.absolute_sibling(sseg.children[s1]);
	const auto edgeside1 = find_seg_side(seg1, edge_verts, find_connect_side(seg, seg1));
	if (!edgeside1)
		return false;
	return !(compare_child(vcvertptr, Viewer_eye, seg, seg1, *edgeside1) < 0);
}

//short the children of segment to render in the correct order
//returns non-zero if swaps were made
using sort_child_array_t = per_side_array<sidenum_t>;
static void sort_seg_children(fvcvertptr &vcvertptr, const vms_vector &Viewer_eye, const vcsegptridx_t seg, const std::ranges::subrange<sort_child_array_t::iterator> &r)
{
	//for each child,  compare with other children and see if order matters
	//if order matters, fix if wrong
	auto predicate = [&vcvertptr, &Viewer_eye, seg](const sidenum_t a, const sidenum_t b)
	{
		return compare_children(vcvertptr, Viewer_eye, seg, a, b);
	};
		std::sort(r.begin(), r.end(), predicate);
}

static void add_obj_to_seglist(render_state_t &rstate, objnum_t objnum, segnum_t segnum)
{
	auto p = rstate.render_seg_map.emplace(segnum, render_state_t::per_segment_state_t{});
	auto &o = p.first->second.objects;
	if (p.second)
		o.reserve(16);
	o.emplace_back(render_state_t::per_segment_state_t::distant_object{objnum});
}

using visited_twobit_array_t = visited_segment_mask_t<2>;

class render_compare_context_t
{
	typedef render_state_t::per_segment_state_t::distant_object distant_object;
	struct element
	{
		vm_distance_squared dist_squared;
#if DXX_BUILD_DESCENT == 2
		const object *objp;
#endif
	};
	using array_t = std::array<element, MAX_OBJECTS>;
	array_t m_array;
public:
	array_t::reference operator[](std::size_t i) { return m_array[i]; }
	array_t::const_reference operator[](std::size_t i) const { return m_array[i]; }
	render_compare_context_t(fvcobjptr &vcobjptr, const vms_vector &Viewer_eye, const render_state_t::per_segment_state_t &segstate)
	{
		range_for (const auto t, segstate.objects)
		{
			const auto objnum{t.objnum};
			auto &objp = *vcobjptr(objnum);
			auto &e = (*this)[objnum];
#if DXX_BUILD_DESCENT == 2
			e.objp = &objp;
#endif
			e.dist_squared = vm_vec_dist2(objp.pos, Viewer_eye);
		}
	}
	bool operator()(const distant_object &a, const distant_object &b) const;
};

//compare function for object sort. 
bool render_compare_context_t::operator()(const distant_object &a, const distant_object &b) const
{
	auto &doa = operator[](a.objnum);
	auto &dob = operator[](b.objnum);
	const auto delta_dist_squared = underlying_value(doa.dist_squared) - underlying_value(dob.dist_squared);

#if DXX_BUILD_DESCENT == 2
	const auto obj_a{doa.objp};
	const auto obj_b{dob.objp};

	auto abs_delta_dist_squared = std::abs(delta_dist_squared);
	fix combined_size = obj_a->size + obj_b->size;
	/*
	 * First check without squaring.  If true, the square can be
	 * skipped.
	 */
	if (abs_delta_dist_squared < combined_size || abs_delta_dist_squared < (static_cast<fix64>(combined_size) * combined_size))
	{		//same position

		//these two objects are in the same position.  see if one is a fireball
		//or laser or something that should plot on top.  Don't do this for
		//the afterburner blobs, though.

		if (obj_a->type == object_type::OBJ_WEAPON || (obj_a->type == object_type::OBJ_FIREBALL && get_fireball_id(*obj_a) != vclip_index::afterburner_blob))
		{
			if (!(obj_b->type == object_type::OBJ_WEAPON || obj_b->type == object_type::OBJ_FIREBALL))
				return true;	//a is weapon, b is not, so say a is closer
			//both are weapons 
		}
		else
		{
			if (obj_b->type == object_type::OBJ_WEAPON || (obj_b->type == object_type::OBJ_FIREBALL && get_fireball_id(*obj_b) != vclip_index::afterburner_blob))
				return false;	//b is weapon, a is not, so say a is farther
		}

		//no special case, fall through to normal return
	}
#endif
	return delta_dist_squared > 0;	//return distance
}

static void sort_segment_object_list(fvcobjptr &vcobjptr, const vms_vector &Viewer_eye, render_state_t::per_segment_state_t &segstate)
{
	render_compare_context_t context(vcobjptr, Viewer_eye, segstate);
	auto &v = segstate.objects;
	std::sort(v.begin(), v.end(), std::cref(context));
}

}

}

namespace dsx {
namespace {

static void build_object_lists(object_array &Objects, fvcsegptr &vcsegptr, const vms_vector &Viewer_eye, render_state_t &rstate)
{
	const auto viewer{Viewer};
	auto &LevelSharedVertexState = LevelSharedSegmentState.get_vertex_state();
	auto &Vertices = LevelSharedVertexState.get_vertices();
	auto &Walls = LevelUniqueWallSubsystemState.Walls;
	auto &vcvertptr = Vertices.vcptr;
	auto &vcwallptr = Walls.vcptr;
	const auto N_render_segs = rstate.N_render_segs;
	range_for (const unsigned nn, xrange(N_render_segs))
	{
		const auto segnum = rstate.Render_list[nn];
		if (segnum != segment_none) {
			for (const auto obj : objects_in(vcsegptr(segnum), Objects.vcptridx, vcsegptr))
			{
				int list_pos;
				if (obj->type == object_type::OBJ_NONE)
				{
					assert(obj->type != object_type::OBJ_NONE);
					continue;
				}
				if (unlikely(obj == viewer) && likely(obj->attached_obj == object_none))
					continue;
				if (obj->flags & OF_ATTACHED)
					continue;		//ignore this object

				auto new_segnum = segnum;
				list_pos = nn;

#if DXX_BUILD_DESCENT == 1
				int did_migrate;
				if (obj->type != object_type::OBJ_CNTRLCEN)		//don't migrate controlcen
#elif DXX_BUILD_DESCENT == 2
				const int did_migrate = 0;
				if (obj->type != object_type::OBJ_CNTRLCEN && !(obj->type==object_type::OBJ_ROBOT && get_robot_id(obj) == robot_id::special_reactor))		//don't migrate controlcen
#endif
				do {
#if DXX_BUILD_DESCENT == 1
					did_migrate = 0;
#endif
					if (const auto sidemask = get_seg_masks(vcvertptr, obj->pos, vcsegptr(new_segnum), obj->size).sidemask; sidemask != sidemask_t{})
					{
						for (const auto sn : MAX_SIDES_PER_SEGMENT)
						{
							const auto sf = build_sidemask(sn);
							if (+(sidemask & sf))
							{
#if DXX_BUILD_DESCENT == 1
								const cscusegment &&seg = vcsegptr(obj->segnum);
#elif DXX_BUILD_DESCENT == 2
								const cscusegment &&seg = vcsegptr(new_segnum);
#endif
		
								if (WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, sn) & WALL_IS_DOORWAY_FLAG::fly)
								{		//can explosion migrate through
									const auto child = seg.s.children[sn];
									int checknp;
		
									for (checknp=list_pos;checknp--;)
										if (rstate.Render_list[checknp] == child) {
											new_segnum = child;
											list_pos = checknp;
#if DXX_BUILD_DESCENT == 1
											did_migrate = 1;
#endif
										}
								}
								if (sidemask <= sf)
									break;
							}
						}
					}
				} while (did_migrate);
				add_obj_to_seglist(rstate, obj, new_segnum);
			}
		}
	}

	//now that there's a list for each segment, sort the items in those lists
	range_for (const auto segnum, partial_const_range(rstate.Render_list, rstate.N_render_segs))
	{
		if (segnum != segment_none) {
			sort_segment_object_list(Objects.vcptr, Viewer_eye, rstate.render_seg_map[segnum]);
		}
	}
}
}
}

int Rear_view{0};

namespace dsx {
//renders onto current canvas
#if defined(DXX_DESCENTQUEST)
/* Descent Quest: this eye's view in VR, for views set up outside render_frame
 * (the exit sequence: endlevel.cpp), as render_frame sets up its own: the
 * eye's field of view (Rebirth's projection widened through Window_scale;
 * dqvr sets the matching GL projection and the eye's viewport; call after
 * g3_start_frame), and the camera at the tracked eye: `eye` moved by the
 * eye's offset and `orient` turned by the head, both relative to `frame`
 * (with head steering, the body's frame if `ship`). Outside VR: false,
 * nothing changed. */
bool descentquest_eye_view(vms_vector &eye, vms_matrix &orient, const vms_matrix &frame, const bool ship)
{
	const int e = DescentQuest_vr_eye;
	if (e < 0)
		return false;
	float scale_x, scale_y;
	dqvr_setup_eye_projection(e, &scale_x, &scale_y);
	Window_scale.x = fl2f(scale_x);
	Window_scale.y = fl2f(scale_y);
	Window_scale.z = f1_0;
	const float frame_floats[9] = {
		f2fl(frame.rvec.x), f2fl(frame.rvec.y), f2fl(frame.rvec.z),
		f2fl(frame.uvec.x), f2fl(frame.uvec.y), f2fl(frame.uvec.z),
		f2fl(frame.fvec.x), f2fl(frame.fvec.y), f2fl(frame.fvec.z),
	};
	float turned[9], offset[3];
	dqvr_eye_world(e, frame_floats, ship, turned, offset);
	const float units = dqvr_units_per_meter();
	eye.x += fl2f(offset[0] * units);
	eye.y += fl2f(offset[1] * units);
	eye.z += fl2f(offset[2] * units);
	orient.rvec = {fl2f(turned[0]), fl2f(turned[1]), fl2f(turned[2])};
	orient.uvec = {fl2f(turned[3]), fl2f(turned[4]), fl2f(turned[5])};
	orient.fvec = {fl2f(turned[6]), fl2f(turned[7]), fl2f(turned[8])};
	return true;
}
#endif

#if defined(DXX_DESCENTQUEST)
/* Descent Quest: particles move once a frame, before the left eye's world
 * (which adds embers and motes as it draws; in the split look, before its
 * left half); cleared on a new level... */
void descentquest_particles_step()
{
	if (DescentQuest_vr_eye != 0 || dqvr_split_half() > 0)
		return;
	static int descentquest_level{-1};
	if (descentquest_level != Current_level_num)
	{
		descentquest_level = Current_level_num;
		dqvr_fx_clear();
	}
	dqvr_fx_set_where(descentquest_particle_segment);
	dqvr_fx_frame(f2fl(FrameTime));
}

/* ...and are drawn at the end of each eye's world (also the exit
 * sequence's, endlevel.cpp: build 86, as until then its explosions threw no
 * sparks, cinders or soot, and what was flying stood still). */
void descentquest_particles_draw()
{
	if (DescentQuest_vr_eye < 0)
		return;
	const float eye[3]{f2fl(View_position.x), f2fl(View_position.y), f2fl(View_position.z)};
	const auto &m = Unscaled_matrix;
	const float view[9]{
		f2fl(m.rvec.x), f2fl(m.rvec.y), f2fl(m.rvec.z),
		f2fl(m.uvec.x), f2fl(m.uvec.y), f2fl(m.uvec.z),
		f2fl(m.fvec.x), f2fl(m.fvec.y), f2fl(m.fvec.z),
	};
	dqvr_fx_draw(eye, view, f2fl(Window_scale.x), f2fl(Window_scale.y));
}
#endif

void render_frame(grs_canvas &canvas, fix eye_offset, window_rendered_data &window)
{
	auto &Objects = LevelUniqueObjectState.Objects;
	auto &vcobjptridx = Objects.vcptridx;
#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: the ship's cockpit, HUD and gunsight only while the
	 * view is the ship's: not once the exit sequence looks back at the ship
	 * or watches from outside (Rebirth's own cockpit goes then too). Build
	 * 110: in VR the view stays the ship's while the camera looks back in
	 * the tunnel (endlevel.cpp), so the cockpit with it. */
	if (DescentQuest_vr_eye >= 0)
		dqvr_set_world_only(Endlevel_sequence >= endlevel_sequence::lookback && Viewer != ConsoleObject);
#endif
	if (Endlevel_sequence != endlevel_sequence::off) {
		render_endlevel_frame(canvas, eye_offset);
		return;
	}

	if ( Newdemo_state == ND_STATE_RECORDING && eye_offset >= 0 )	{
     
      if (RenderingType==0)
   		newdemo_record_start_frame(FrameTime );
      if (RenderingType!=255)
   		newdemo_record_viewer_object(vcobjptridx(Viewer));
	}
  
   //Here:

	start_lighting_frame(*Viewer);		//this is for ugly light-smoothing hack
  
	g3_start_frame(canvas);

#if DXX_USE_STEREOSCOPIC_RENDER
	// select stereo viewport/transform/buffer per left/right eye
	if (VR_stereo != StereoFormat::None && eye_offset)
		g3_stereo_frame(eye_offset, VR_eye_offset);
#endif

#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: in VR, use this eye's field of view. Rebirth's own
	 * projection (and its visibility culling) is widened to cover the eye's
	 * field of view through Window_scale; dqvr sets the matching GL
	 * projection and the eye viewport.
	 */
	const int descentquest_eye = DescentQuest_vr_eye;
	if (descentquest_eye >= 0)
	{
		float scale_x, scale_y;
		dqvr_setup_eye_projection(descentquest_eye, &scale_x, &scale_y);
		Window_scale.x = fl2f(scale_x);
		Window_scale.y = fl2f(scale_y);
		Window_scale.z = f1_0;
	}
#endif

	auto Viewer_eye = Viewer->pos;

//	if (Viewer->type == object_type::OBJ_PLAYER && (PlayerCfg.CockpitMode[1]!=CM_REAR_VIEW))
//		vm_vec_scale_add2(&Viewer_eye,&Viewer->orient.fvec,(Viewer->size*3)/4);

	if (eye_offset)	{
		vm_vec_scale_add2(Viewer_eye,Viewer->orient.rvec,eye_offset);
	}

#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: place the camera at the tracked eye. The head pose is
	 * relative to the ship, or, with head steering, to a steady body frame
	 * that the ship turns to follow (dqvr works this out).
	 */
	vms_matrix descentquest_orient{};
	if (descentquest_eye >= 0)
	{
		const auto &o = Viewer->orient;
		const float ship[9] = {
			f2fl(o.rvec.x), f2fl(o.rvec.y), f2fl(o.rvec.z),
			f2fl(o.uvec.x), f2fl(o.uvec.y), f2fl(o.uvec.z),
			f2fl(o.fvec.x), f2fl(o.fvec.y), f2fl(o.fvec.z),
		};
		float eye[9], offset[3];
		dqvr_eye_world(descentquest_eye, ship, Viewer == ConsoleObject, eye, offset);
		const float units = dqvr_units_per_meter();
		Viewer_eye.x += fl2f(offset[0] * units);
		Viewer_eye.y += fl2f(offset[1] * units);
		Viewer_eye.z += fl2f(offset[2] * units);
		descentquest_orient.rvec = {fl2f(eye[0]), fl2f(eye[1]), fl2f(eye[2])};
		descentquest_orient.uvec = {fl2f(eye[3]), fl2f(eye[4]), fl2f(eye[5])};
		descentquest_orient.fvec = {fl2f(eye[6]), fl2f(eye[7]), fl2f(eye[8])};
	}
#endif

#if DXX_USE_EDITOR
	if (EditorWindow)
		Viewer_eye = Viewer->pos;
	#endif

	const auto &&viewer_segp = Segments.vmptridx(Viewer->segnum);
	auto start_seg_num{find_point_seg(LevelSharedSegmentState, LevelUniqueSegmentState, Viewer_eye, viewer_segp DXX_lighting_hack_pass_parameter)};

	if (start_seg_num==segment_none)
		start_seg_num = viewer_segp;

	g3_set_view_matrix(Viewer_eye,
#if defined(DXX_DESCENTQUEST)
		descentquest_eye >= 0 ? descentquest_orient :
#endif
		(Rear_view && Viewer == ConsoleObject)
		? vm_matrix_x_matrix(Viewer->orient, vm_angles_2_matrix(vms_angvec{0, 0, INT16_MAX}))
		: Viewer->orient, /* Render_zoom = */ {
#if defined(DXX_DESCENTQUEST)
		descentquest_eye >= 0 ? f1_0 :
#endif
		+(Game_mode & GM_MULTI) && !(Game_mode & GM_MULTI_COOP)
			/* In competitive multiplayer, ignore command line adjustment, for fairness.
			 * In all other game modes, allow the adjustment.
			 */
			? Render_zoom
			/* Negative values cull the entire scene, which is not useful.
			 * Very small values are hard to play in, and so are likely not
			 * useful.  However, this test will allow some unusable values
			 * rather than trying to identify a minimum value that is still
			 * useful.
			 */
			: std::max(40, CGameArg.SysRenderZoomAdjustment + Render_zoom)
	});

	if (Clear_window == 1) {
		if (Clear_window_color == -1)
			Clear_window_color = BM_XRGB(0, 0, 0);	//BM_XRGB(31, 15, 7);
		gr_clear_canvas(canvas, Clear_window_color);
	}

#if defined(DXX_DESCENTQUEST)
	descentquest_particles_step();
#endif
	render_mine(canvas, Viewer_eye, start_seg_num, eye_offset, window);
#if defined(DXX_DESCENTQUEST)
	descentquest_particles_draw();
#endif

	g3_end_frame();

   //RenderingType=0;

	// -- Moved from here by MK, 05/17/95, wrong if multiple renders/frame! FrameCount++;		//we have rendered a frame
}

window_rendered_data::window_rendered_data()
#if DXX_BUILD_DESCENT == 2
	: time(timer_query())
#endif
{
}

namespace {
//build a list of segments to be rendered
//fills in Render_list & N_render_segs
static void build_segment_list(render_state_t &rstate, const vms_vector &Viewer_eye, visited_twobit_array_t &visited, unsigned &first_terminal_seg, const vcsegidx_t start_seg_num)
{
	auto &LevelSharedVertexState = LevelSharedSegmentState.get_vertex_state();
	auto &Vertices = LevelSharedVertexState.get_vertices();
	int	lcnt,scnt,ecnt;
	int	l;

	rstate.render_pos.fill(-1);

	lcnt = scnt = 0;

	rstate.Render_list[lcnt] = start_seg_num;
	visited[start_seg_num]=1;
	lcnt++;
	ecnt = lcnt;
	rstate.render_pos[start_seg_num] = 0;
	{
		auto &rsm_start_seg = rstate.render_seg_map[start_seg_num];
		auto &rw = rsm_start_seg.render_window;
		rw.left = rw.top = 0;
		rw.right = grd_curcanv->cv_bitmap.bm_w-1;
		rw.bot = grd_curcanv->cv_bitmap.bm_h-1;
#if defined(DXX_DESCENTQUEST)
		/* Descent Quest: one half of the split look (dqvr): only the mine
		 * seen in that half of the view (left or right of the ship's
		 * straight ahead), with a column to spare. */
		if (DescentQuest_vr_eye >= 0)
		{
			const auto half{dqvr_split_half()};
			const int middle(dqvr_split_fraction() * grd_curcanv->cv_bitmap.bm_w);
			if (half < 0)
				rw.right = middle + 1;
			else if (half > 0)
				rw.left = middle - 1;
		}
#endif
	}

	//breadth-first renderer

	//build list

	auto &vcvertptr = Vertices.vcptr;
	auto &Walls = LevelUniqueWallSubsystemState.Walls;
	auto &vcwallptr = Walls.vcptr;
	for (l=0;l<Render_depth;l++) {
		for (scnt=0;scnt < ecnt;scnt++) {
			auto segnum = rstate.Render_list[scnt];
			if (unlikely(segnum == segment_none))
			{
				assert(segnum != segment_none);
				continue;
			}

			auto &srsm = rstate.render_seg_map[segnum];
			auto &processed = srsm.processed;
			if (processed)
				continue;
			const auto &check_w = srsm.render_window;

			processed = true;

			const auto &&seg = vcsegptridx(segnum);
			const auto uor = rotate_list(vcvertptr, seg->verts).uor & clipping_code::behind;

			//look at all sides of this segment.
			//tricky code to look at sides in correct order follows

			sort_child_array_t child_list;		//list of ordered sides to process
			const auto child_begin = child_list.begin();
			auto child_iter = child_begin;
			for (const auto &&[c, sv] : enumerate(Side_to_verts))
			{		//build list of sides
				const auto wid = WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, c);
				if (wid & WALL_IS_DOORWAY_FLAG::rendpast)
				{
					if (uor != clipping_code::None)
					{
						auto codes_and = uor;
						range_for (const auto i, sv)
							codes_and &= Segment_points[seg->verts[i]].p3_codes;
						if (codes_and != clipping_code::None)
							continue;
					}
					*child_iter++ = c;
				}
			}
			if (child_iter == child_begin)
				continue;
			/* The preceding loop will write at most one element per iteration,
			 * and iterates at most std::size(Side_to_verts) steps.  Therefore,
			 * it advances `child_iter` by at most `std::size(Side_to_verts)`
			 * steps.  gcc-12 warns in `sort_seg_children` when `std::sort`
			 * computes `begin + 16`, which exceeds `begin + size()`.  This
			 * control-flow assertion encourages it to prune the bad path
			 * before warning about it.
			 */
			cf_assert(std::cmp_less_equal(std::distance(child_begin, child_iter), std::size(Side_to_verts)));

			//now order the sides in some magical way
			const auto &&child_range{std::ranges::subrange(child_begin, child_iter)};
			sort_seg_children(vcvertptr, Viewer_eye, seg, child_range);
			project_list(seg->verts);
			range_for (const auto siden, child_range)
			{
				const auto ch = seg->shared_segment::children[siden];
				{
					{
						short min_x{32767},max_x=-32767,min_y=32767,max_y=-32767;
						int no_proj_flag{0};	//a point wasn't projected
						clipping_code codes_and_3d{0xff};
						auto codes_and_2d = codes_and_3d;
						range_for (const auto i, Side_to_verts[siden])
						{
							const g3_projected_point *const pnt{&Segment_points[seg->verts[i]]};

							if (! (pnt->p3_flags&projection_flag::projected)) {no_proj_flag=1; break;}

							const int16_t _x = f2i(pnt->p3_sx), _y = f2i(pnt->p3_sy);

							if (_x < min_x) min_x = _x;
							if (_x > max_x) max_x = _x;

							if (_y < min_y) min_y = _y;
							if (_y > max_y) max_y = _y;
							codes_and_3d &= pnt->p3_codes;
							codes_and_2d &= code_window_point(_x,_y,check_w);
						}
						if (no_proj_flag || (codes_and_3d == clipping_code::None && codes_and_2d == clipping_code::None)) {	//maybe add this segment
							auto rp = rstate.render_pos[ch];
							rect nw;

							if (no_proj_flag)
								nw = check_w;
							else {
								nw.left  = max(check_w.left,min_x);
								nw.right = min(check_w.right,max_x);
								nw.top   = max(check_w.top,min_y);
								nw.bot   = min(check_w.bot,max_y);
							}

							//see if this seg already visited, and if so, does current window
							//expand the old window?
							if (rp != -1) {
								auto &old_w = rstate.render_seg_map[rstate.Render_list[rp]].render_window;
								if (nw.left < old_w.left ||
										 nw.top < old_w.top ||
										 nw.right > old_w.right ||
										 nw.bot > old_w.bot) {

									nw.left  = min(nw.left, old_w.left);
									nw.right = max(nw.right, old_w.right);
									nw.top   = min(nw.top, old_w.top);
									nw.bot   = max(nw.bot, old_w.bot);

									{
										//no_render_flag[lcnt] = 1;
										rstate.render_seg_map[ch].processed = false;		//force reprocess
										rstate.Render_list[lcnt] = segment_none;
										old_w = nw;		//get updated window
										goto no_add;
									}
								}
								else goto no_add;
							}
							rstate.render_pos[ch] = lcnt;
							rstate.Render_list[lcnt] = ch;
							{
								auto &chrsm = rstate.render_seg_map[ch];
								chrsm.Seg_depth = l;
								chrsm.render_window = nw;
							}
							lcnt++;
							if (std::cmp_greater_equal(lcnt, +MAX_RENDER_SEGS)) {goto done_list;}
							visited[ch] = 1;
no_add:
	;

						}
					}
				}
			}
		}

		scnt = ecnt;
		ecnt = lcnt;

	}
done_list:

	first_terminal_seg = scnt;
	rstate.N_render_segs = lcnt;

}
}

//renders onto current canvas
void render_mine(grs_canvas &canvas, const vms_vector &Viewer_eye, const vcsegidx_t start_seg_num, const fix eye_offset, window_rendered_data &window)
{
	auto &LevelSharedVertexState = LevelSharedSegmentState.get_vertex_state();
	auto &Objects = LevelUniqueObjectState.Objects;
	auto &Vertices = LevelSharedVertexState.get_vertices();
	auto &vmobjptridx = Objects.vmptridx;
#if DXX_USE_OGL
	auto &TmapInfo = LevelUniqueTmapInfoState.TmapInfo;
#else
	auto &vcvertptr = Vertices.vcptr;
	auto &Walls = LevelUniqueWallSubsystemState.Walls;
	auto &vcwallptr = Walls.vcptr;
#endif
	using std::advance;
	render_state_t rstate;
	#ifndef NDEBUG
	object_rendered = {};
	#endif

	//set up for rendering

	render_start_frame();

	visited_twobit_array_t visited;

	unsigned first_terminal_seg;
#if DXX_USE_EDITOR
#if DXX_BUILD_DESCENT == 1
	if (_search_mode || eye_offset>0)
#elif DXX_BUILD_DESCENT == 2
	if (_search_mode)
#endif
	{
		first_terminal_seg = 0;
	}
	//else
	#endif
		//NOTE LINK TO ABOVE!!	-Link killed by kreatordxx to get editor selection working again
		build_segment_list(rstate, Viewer_eye, visited, first_terminal_seg, start_seg_num);		//fills in Render_list & N_render_segs

	const auto &&render_range = partial_const_range(rstate.Render_list, rstate.N_render_segs);
	const auto &&reversed_render_range = render_range.reversed();
	//render away

	//if (!(_search_mode))
		build_object_lists(Objects, vcsegptr, Viewer_eye, rstate);

	if (eye_offset<=0) // Do for left eye or zero.
		set_dynamic_light(LevelSharedRobotInfoState.Robot_info, rstate);
#if defined(DXX_DESCENTQUEST) && DXX_BUILD_DESCENT == 1
	/* Descent Quest: this eye's lights for per-pixel lighting. */
	if (descentquest_pixel_lighting())
		descentquest_set_pixel_lights(LevelSharedRobotInfoState.Robot_info);
#endif

	if (reversed_render_range.empty())
		/* Impossible, but later code has undefined behavior if this
		 * happens
		 */
		return;

	if (!_search_mode && Clear_window == 2) {
		if (first_terminal_seg < rstate.N_render_segs) {
			if (Clear_window_color == -1)
				Clear_window_color = BM_XRGB(0, 0, 0);	//BM_XRGB(31, 15, 7);
	
			const uint8_t color = Clear_window_color;
	
			range_for (const auto segnum, partial_const_range(rstate.Render_list, first_terminal_seg, rstate.N_render_segs))
			{
				if (segnum != segment_none) {
					const auto &rw = rstate.render_seg_map[segnum].render_window;
					#ifndef NDEBUG
					if (rw.left == -1 || rw.top == -1 || rw.right == -1 || rw.bot == -1)
						Int3();
					else
					#endif
						//NOTE LINK TO ABOVE!
						gr_rect(canvas, rw.left, rw.top, rw.right, rw.bot, color);
				}
			}
		}
	}
#if !DXX_USE_OGL
	range_for (const auto segnum, reversed_render_range)
	{
		// Interpolation_method = 0;
		auto &srsm = rstate.render_seg_map[segnum];

		//if (!no_render_flag[nn])
		if (segnum!=segment_none && (_search_mode || visited[segnum]!=3)) {
			//set global render window vars

			Current_seg_depth = srsm.Seg_depth;
			{
				const auto &rw = srsm.render_window;
				Window_clip_left  = rw.left;
				Window_clip_top   = rw.top;
				Window_clip_right = rw.right;
				Window_clip_bot   = rw.bot;
			}

			render_segment(vcvertptr, vcwallptr, Viewer_eye, *grd_curcanv, vcsegptridx(segnum));
			visited[segnum]=3;
			if (srsm.objects.empty())
				continue;

			{		//reset for objects
				Window_clip_left  = Window_clip_top = 0;
				Window_clip_right = canvas.cv_bitmap.bm_w-1;
				Window_clip_bot   = canvas.cv_bitmap.bm_h-1;
			}

			{
				//int n_expl_objs=0,expl_objs[5],i;
				const auto save_linear_depth = std::exchange(Max_linear_depth, Max_linear_depth_objects);
				range_for (auto &v, srsm.objects)
				{
					do_render_object(canvas, LevelUniqueLightState, vmobjptridx(v.objnum), window);	// note link to above else
				}
				Max_linear_depth = save_linear_depth;
			}

		}
	}
#else
        // Two pass rendering. Since sprites and some level geometry can have transparency (blending), we need some fancy sorting.
        // GL_DEPTH_TEST helps to sort everything in view but we should make sure translucent sprites are rendered after geometry to prevent them to turn walls invisible (if rendered BEFORE geometry but still in FRONT of it).
        // If walls use blending, they should be rendered along with objects (in same pass) to prevent some ugly clipping.

	auto &vcvertptr = Vertices.vcptr;
	auto &Walls = LevelUniqueWallSubsystemState.Walls;
	auto &vcwallptr = Walls.vcptr;
        // First Pass: render opaque level geometry and level geometry with alpha pixels (high Alpha-Test func)
#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: Rebirth draws this pass far to near. The depth test
	 * makes the order not matter to the picture, but drawn far to near each
	 * nearer wall covers pixels already shaded, and our wall shader is dear
	 * (per-pixel lights, relief, corners, edges, haze): drawn near to far,
	 * the GPU skips the pixels already hidden before shading them. So the
	 * solid sides are drawn near to far, then the see-through ones (grates,
	 * doors with holes: alpha tested, a little blended at their edges) far
	 * to near after them, as Rebirth would, over what is behind them.
	 * dqvr_walls_near_first: 0 (Rebirth's order) while the effects probe
	 * measures the saving.
	 */
#endif
	enum class descentquest_sides { all, solid, see_through };
	const auto first_pass = [&](const segnum_t segnum, const descentquest_sides sides) {
		auto &srsm = rstate.render_seg_map[segnum];

		if (segnum!=segment_none && (_search_mode || visited[segnum]!=3)) {
			//set global render window vars

			{
				const auto &rw = srsm.render_window;
				Window_clip_left  = rw.left;
				Window_clip_top   = rw.top;
				Window_clip_right = rw.right;
				Window_clip_bot   = rw.bot;
			}

			// render segment
			{
				const auto &&seg = vcsegptridx(segnum);
				Assert(segnum!=segment_none && segnum<=Highest_segment_index);
				if (rotate_list(vcvertptr, seg->verts).uand == clipping_code::None)
				{		//all off screen?

					if (Viewer->type!=object_type::OBJ_ROBOT)
						LevelUniqueAutomapState.Automap_visited[segnum] = 1;

					for (const auto sn : MAX_SIDES_PER_SEGMENT)
					{
						const auto wid = WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, sn);
						const bool see_through{wid == wall_is_doorway_result::transparent_wall || wid == wall_is_doorway_result::transillusory_wall
#if DXX_BUILD_DESCENT == 2
							|| (wid & WALL_IS_DOORWAY_FLAG::cloaked)
#endif
						};
						if ((sides == descentquest_sides::solid && see_through) || (sides == descentquest_sides::see_through && !see_through))
							continue;
						if (see_through)
						{
							if (PlayerCfg.AlphaBlendEClips)
							{
								const auto texture1_index{get_texture_index(seg->unique_segment::sides[sn].tmap_num)};
								if (texture1_index >= TmapInfo.size()) [[unlikely]]
								{
									/* Do nothing - skip indexing into TmapInfo */
								}
								else if (is_alphablend_eclip(TmapInfo[texture1_index].eclip_num))
									// Do NOT render geometry with blending textures. Since we've not rendered any objects, yet, they would disappear behind them.
									continue;
							}
							glAlphaFunc(GL_GEQUAL,0.8); // prevent ugly outlines if an object (which is rendered later) is shown behind a grate, door, etc. if texture filtering is enabled. These sides are rendered later again with normal AlphaFunc
							render_side(vcvertptr, canvas, seg, sn, wid, Viewer_eye);
							glAlphaFunc(GL_GEQUAL,0.02);
						}
						else
							render_side(vcvertptr, canvas, seg, sn, wid, Viewer_eye);
					}
				}
			}
		}
	};
#if defined(DXX_DESCENTQUEST)
	if (dqvr_walls_near_first())
	{
		range_for (const auto segnum, render_range)
			first_pass(segnum, descentquest_sides::solid);
		range_for (const auto segnum, reversed_render_range)
			first_pass(segnum, descentquest_sides::see_through);
	}
	else
#endif
	range_for (const auto segnum, reversed_render_range)
		first_pass(segnum, descentquest_sides::all);

        // Second pass: Render objects and level geometry with alpha pixels (normal Alpha-Test func) and eclips with blending
	range_for (const auto segnum, reversed_render_range)
	{
		auto &srsm = rstate.render_seg_map[segnum];

		if (segnum!=segment_none && (_search_mode || visited[segnum]!=3)) {
			//set global render window vars

			{
				const auto &rw = srsm.render_window;
				Window_clip_left  = rw.left;
				Window_clip_top   = rw.top;
				Window_clip_right = rw.right;
				Window_clip_bot   = rw.bot;
			}

			// render segment
			{
				const auto &&seg = vcsegptridx(segnum);
				Assert(segnum!=segment_none && segnum<=Highest_segment_index);
				if (rotate_list(vcvertptr, seg->verts).uand == clipping_code::None)
				{		//all off screen?

					if (Viewer->type!=object_type::OBJ_ROBOT)
						LevelUniqueAutomapState.Automap_visited[segnum] = 1;

					for (const auto sn : MAX_SIDES_PER_SEGMENT)
					{
						const auto wid = WALL_IS_DOORWAY(GameBitmaps, Textures, vcwallptr, seg, sn);
						if (wid == wall_is_doorway_result::transparent_wall || wid == wall_is_doorway_result::transillusory_wall
#if DXX_BUILD_DESCENT == 2
							|| (wid & WALL_IS_DOORWAY_FLAG::cloaked)
#endif
							)
						{
							render_side(vcvertptr, canvas, seg, sn, wid, Viewer_eye);
						}
					}
				}
			}
			visited[segnum]=3;
			if (srsm.objects.empty())
				continue;
			{		//reset for objects
				Window_clip_left  = Window_clip_top = 0;
				Window_clip_right = canvas.cv_bitmap.bm_w-1;
				Window_clip_bot   = canvas.cv_bitmap.bm_h-1;
			}

			{
				range_for (auto &v, srsm.objects)
				{
					do_render_object(canvas, LevelUniqueLightState, vmobjptridx(v.objnum), window);	// note link to above else
				}
			}
		}
	}
#endif

	// -- commented out by mk on 09/14/94...did i do a good thing??  object_render_targets();

#if DXX_USE_EDITOR
	#ifndef NDEBUG
	//draw curedge stuff
	if (Outline_mode)
		outline_seg_side(canvas, Cursegp, Curside, Curedge, Curvert);
	#endif
#endif
}

//-------------- Renders a hostage --------------------------------------------
void draw_hostage(const d_vclip_array &Vclip, grs_canvas &canvas, const d_level_unique_light_state &LevelUniqueLightState, const vmobjptridx_t obj)
{
	auto &vci = obj->rtype.vclip_info;
#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: in VR (not Descent's own look), the hostage moves on
	 * between frames as the powerups do (powerup.cpp; Descent 2 plays
	 * odd-numbered objects' frames backwards). */
	const bool descentquest_frames{DescentQuest_vr_eye >= 0 && !dqvr_classic()};
	if (descentquest_frames)
		descentquest_powerup_next_frame(Vclip[vci.vclip_num], vci, DXX_BUILD_DESCENT == 2 && (obj.get_unchecked_index() & 1));
#endif
	draw_object_tmap_rod(canvas, &LevelUniqueLightState, obj, Vclip[vci.vclip_num].frames[vci.framenum]);
#if defined(DXX_DESCENTQUEST)
	if (descentquest_frames)
		descentquest_no_next_frame();
#endif
}

}
#if DXX_USE_EDITOR
//finds what segment is at a given x&y -  seg,side,face are filled in
//works on last frame rendered. returns true if found
//if seg<0, then an object was found, and the object number is -seg-1
int find_seg_side_face(short x, short y, segnum_t &seg, objnum_t &obj, sidenum_t &side, int &face)
{
	_search_mode = -1;

	_search_x = x; _search_y = y;

	found_seg = segment_none;
	found_obj = object_none;

	{
		window_rendered_data window;
		render_frame(*(render_3d_in_big_window ? LargeView.ev_canv : Canv_editor_game), 0, window);
	}

	_search_mode = 0;

	seg = found_seg;
	obj = found_obj;
	side = found_side;
	face = found_face;
	return found_seg != segment_none || found_obj != object_none;
}
#endif
