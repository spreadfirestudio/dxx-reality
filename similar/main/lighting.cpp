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
 * Lighting functions.
 *
 */

#include <algorithm>
#include <bitset>
#include <numeric>
#include <stdio.h>
#include <string.h>	// for memset()

#include "render_state.h"
#include "maths.h"
#include "vecmat.h"
#include "gr.h"
#include "inferno.h"
#include "segment.h"
#include "dxxerror.h"
#include "game.h"
#include "vclip.h"
#include "lighting.h"
#include "3d.h"
#include "interp.h"
#include "gameseg.h"
#include "laser.h"
#include "timer.h"
#include "player.h"
#include "playsave.h"
#include "weapon.h"
#include "powerup.h"
#include "fvi.h"
#include "object.h"
#include "robot.h"
#include "multi.h"
#include "palette.h"
#include "bm.h"
#include "wall.h"

#include "compiler-range_for.h"
#include "d_bitset.h"
#include "d_enumerate.h"
#include "d_levelstate.h"
#include "partial_range.h"
#include "d_range.h"
#if defined(DXX_DESCENTQUEST)
#include "dqvr.h"	/* Descent Quest: VR settings (quest/engine/dqvr) */
#include "gameseq.h"	/* Descent Quest: Current_level_num (the doors' lights, per level) */
#include <cmath>
#include <tuple>
#include <vector>
namespace dcx {
/* Descent Quest: the view being drawn (common/3d), for per-pixel lighting. */
extern vms_vector View_position;
extern vms_matrix Unscaled_matrix;
}
namespace dsx {
namespace {
/* Descent Quest: how strongly an object's light is cast in VR: the setting
 * dynamic_light (dxx-reality.ini), and energy shots (lasers, plasma,
 * fusion: not missiles or flares) at 60% (lasers and plasma 36%, your quad
 * lasers' bolts 22%), as
 * per-pixel light makes so many of them, close by, glare (and their light
 * sweeping across bump mapped walls makes them swim). */
fix descentquest_light_scale(const object &objp)
{
	if (dqvr_classic())
		return F1_0;	/* Descent's own look (dqvr.h) */
	fix scale{fl2f(dqvr_settings()->dynamic_light)};
	if (objp.type == object_type::OBJ_WEAPON && get_weapon_id(objp) != weapon_id_type::FLARE_ID && Weapon_info[get_weapon_id(objp)].damage_radius == 0)
	{
		scale = fixmul(scale, F1_0 * 3 / 5);
		/* Lasers' and plasma's 40% less again (they light rooms green), and
		 * your quad lasers' bolts 40% less than that: a volley of four
		 * lights a fifth more than one of two. */
		const auto id{get_weapon_id(objp)};
		const bool laser{id == weapon_id_type::LASER_ID_L1 || id == weapon_id_type::LASER_ID_L2 || id == weapon_id_type::LASER_ID_L3 || id == weapon_id_type::LASER_ID_L4};
		if (laser || id == weapon_id_type::PLASMA_ID)
			scale = fixmul(scale, F1_0 * 3 / 5);
		if (laser &&
			objp.ctype.laser_info.parent_type == object_type::OBJ_PLAYER &&
			objp.ctype.laser_info.parent_num == get_local_player().objnum &&
			+(LevelUniqueObjectState.Objects.vcptr(get_local_player().objnum)->ctype.player_info.powerup_flags & player_flag::quad_lasers))
			scale = fixmul(scale, F1_0 * 3 / 5);
	}
	return scale;
}
}
}
#endif

using std::min;

#define	HEADLIGHT_CONE_DOT	(F1_0*9/10)
#define	HEADLIGHT_SCALE		(F1_0*10)

namespace dcx {
namespace {

static int use_fcd_lighting;

static void add_light_div(g3s_lrgb &d, const g3s_lrgb &light, const fix &scale)
{
	d.r += fixdiv(light.r, scale);
	d.g += fixdiv(light.g, scale);
	d.b += fixdiv(light.b, scale);
}

static void add_light_dot_square(g3s_lrgb &d, const g3s_lrgb &light, const fix &dot)
{
	auto square = fixmul(dot, dot);
	d.r += fixmul(square, light.r)/8;
	d.g += fixmul(square, light.g)/8;
	d.b += fixmul(square, light.b)/8;
}

static fix compute_player_light_emission_intensity(const object_base &objp)
{
	auto &phys_info = objp.mtype.phys_info;
	const auto drag = phys_info.drag;
	const fix k = fixmuldiv(phys_info.mass, drag, (F1_0 - drag));
	// smooth thrust value like set_thrust_from_velocity()
	const auto sthrust{vm_vec_copy_scale(phys_info.velocity, k)};
	return std::max(static_cast<fix>(vm_vec_mag_quick(sthrust) / 4), F2_0) + F0_5;
}

static fix compute_fireball_light_emission_intensity(const d_vclip_array &Vclip, const object_base &objp)
{
	const auto oid = get_fireball_id(objp);
	if (!Vclip.valid_index(oid))
		return 0;
	auto &v = Vclip[oid];
	const auto light_intensity = v.light_value;
	if (objp.lifeleft < F1_0*4)
		return fixmul(fixdiv(objp.lifeleft, v.play_time), light_intensity);
	return light_intensity;
}

}
}

// ----------------------------------------------------------------------------------------------
namespace dsx {
namespace {

static void apply_light(fvmsegptridx &vmsegptridx, const g3s_lrgb obj_light_emission, const vcsegptridx_t obj_seg, const vms_vector &obj_pos, const unsigned n_render_vertices, std::array<vertnum_t, MAX_VERTICES> &render_vertices, const std::array<segnum_t, MAX_VERTICES> &vert_segnum_list, const icobjptridx_t objnum)
{
	auto &LevelSharedVertexState = LevelSharedSegmentState.get_vertex_state();
	auto &Vertices = LevelSharedVertexState.get_vertices();
	if (((obj_light_emission.r+obj_light_emission.g+obj_light_emission.b)/3) > 0)
	{
		fix obji_64 = ((obj_light_emission.r+obj_light_emission.g+obj_light_emission.b)/3)*64;
		sbyte is_marker{0};
#if DXX_BUILD_DESCENT == 2
		if (objnum && objnum->type == object_type::OBJ_MARKER)
				is_marker = 1;
#endif

		auto &Dynamic_light = LevelUniqueLightState.Dynamic_light;
		auto &vcvertptr = Vertices.vcptr;
		// for pretty dim sources, only process vertices in object's own segment.
		//	12/04/95, MK, markers only cast light in own segment.
		if ((abs(obji_64) <= F1_0*8) || is_marker) {
			auto &vp = obj_seg->verts;

			range_for (const auto vertnum, vp)
			{
				fix			dist;
				auto &vertpos = *vcvertptr(vertnum);
				dist = vm_vec_dist_quick(obj_pos, vertpos);
				dist = fixmul(dist/4, dist/4);
				if (dist < abs(obji_64)) {
					if (dist < MIN_LIGHT_DIST)
						dist = MIN_LIGHT_DIST;

					add_light_div(Dynamic_light[vertnum], obj_light_emission, dist);
				}
			}
		} else {
			int headlight_shift{0};
			fix	max_headlight_dist = F1_0*200;

#if DXX_BUILD_DESCENT == 2
			if (objnum)
			{
				const object &obj = *objnum;
				if (obj.type == object_type::OBJ_PLAYER)
					if (+(obj.ctype.player_info.powerup_flags & player_flag::headlight_on)) {
						headlight_shift = 3;
						if (get_player_id(obj) != Player_num)
						{
							fvi_info		hit_data;

							const auto tvec{vm_vec_scale_add(obj.pos, obj.orient.fvec, F1_0 * 200)};
							const auto fate = find_vector_intersection(fvi_query{
								obj.pos,
								tvec,
								fvi_query::unused_ignore_obj_list,
								fvi_query::unused_LevelUniqueObjectState,
								fvi_query::unused_Robot_info,
								FQ_TRANSWALL,
								objnum,
							}, obj_seg, 0, hit_data);
							if (fate != fvi_hit_type::None)
								max_headlight_dist = vm_vec_mag_quick(vm_vec_build_sub(hit_data.hit_pnt, obj.pos)) + F1_0*4;
						}
					}
			}
#endif
			range_for (const unsigned vv, xrange(n_render_vertices))
			{
				fix			dist;
				int apply_light{0};

				const auto vertnum = render_vertices[vv];
				auto vsegnum = vert_segnum_list[vv];
				auto &vertpos = *vcvertptr(vertnum);

				if (use_fcd_lighting && abs(obji_64) > F1_0*32)
				{
					dist = find_connected_distance(obj_pos, obj_seg, vertpos, vmsegptridx(vsegnum), n_render_vertices, wall_is_doorway_mask::fly_rendpast);
					if (dist >= 0)
						apply_light = 1;
				}
				else
				{
					dist = vm_vec_dist_quick(obj_pos, vertpos);
					apply_light = 1;
				}

				if (apply_light && ((dist >> headlight_shift) < abs(obji_64))) {

					if (dist < MIN_LIGHT_DIST)
						dist = MIN_LIGHT_DIST;

					if (headlight_shift && objnum)
					{
						fix dot;
						// MK, Optimization note: You compute distance about 15 lines up, this is partially redundant
						const auto vec_to_point = vm_vec_normalized_quick(vm_vec_build_sub(vertpos, obj_pos));
						dot = vm_vec_build_dot(vec_to_point, objnum->orient.fvec);
						if (dot < F1_0/2)
						{
							// Do the normal thing, but darken around headlight.
							add_light_div(Dynamic_light[vertnum], obj_light_emission, fixmul(HEADLIGHT_SCALE, dist));
						}
						else
						{
							if (!(Game_mode & GM_MULTI) || dist < max_headlight_dist)
							{
								add_light_dot_square(Dynamic_light[vertnum], obj_light_emission, dot);
							}
						}
					}
					else
					{
						add_light_div(Dynamic_light[vertnum], obj_light_emission, dist);
					}
				}
			}
		}
	}
}
}
}

namespace {

// ----------------------------------------------------------------------------------------------
static void cast_muzzle_flash_light(fvmsegptridx &vmsegptridx, int n_render_vertices, std::array<vertnum_t, MAX_VERTICES> &render_vertices, const std::array<segnum_t, MAX_VERTICES> &vert_segnum_list)
{
	static constexpr fix FLASH_LEN_FIXED_SECONDS{F1_0 / 3};
	static constexpr fix FLASH_SCALE{3 * F1_0 / FLASH_LEN_FIXED_SECONDS};
	fix64 current_time;
	short time_since_flash;

	current_time = timer_query();

	range_for (auto &i, Muzzle_data)
	{
		if (i.create_time)
		{
			time_since_flash = current_time - i.create_time;
			if (time_since_flash < FLASH_LEN_FIXED_SECONDS)
			{
				g3s_lrgb ml;
				ml.r = ml.g = ml.b = ((FLASH_LEN_FIXED_SECONDS - time_since_flash) * FLASH_SCALE);
				apply_light(vmsegptridx, ml, vmsegptridx(i.segnum), i.pos, n_render_vertices, render_vertices, vert_segnum_list, object_none);
			}
			else
			{
				i.create_time = 0; // turn off this muzzle flash
			}
		}
	}
}

// Translation table to make flares flicker at different rates
const std::array<fix, 16> Obj_light_xlate{{0x1234, 0x3321, 0x2468, 0x1735,
			    0x0123, 0x19af, 0x3f03, 0x232a,
			    0x2123, 0x39af, 0x0f03, 0x132a,
			    0x3123, 0x29af, 0x1f03, 0x032a
}};
#if DXX_BUILD_DESCENT == 1
#define compute_player_light_emission_intensity(LevelUniqueHeadlightState, obj)	compute_player_light_emission_intensity(obj)
#define compute_light_emission(Robot_info, LevelUniqueHeadlightState, Vclip, obj)	compute_light_emission(Vclip, obj)
#elif DXX_BUILD_DESCENT == 2
#undef compute_player_light_emission_intensity
#undef compute_light_emission
#endif
}

// ---------------------------------------------------------
namespace dsx {
namespace {

#if DXX_BUILD_DESCENT == 2
static fix compute_player_light_emission_intensity(d_level_unique_headlight_state &LevelUniqueHeadlightState, const object &objp)
{
	if (+(objp.ctype.player_info.powerup_flags & player_flag::headlight_on))
	{
		auto &Headlights = LevelUniqueHeadlightState.Headlights;
		auto &Num_headlights = LevelUniqueHeadlightState.Num_headlights;
		if (Num_headlights < Headlights.size())
			Headlights[Num_headlights++] = &objp;
		return HEADLIGHT_SCALE;
	}
	// If hoard game and player, add extra light based on how many orbs you have Pulse as well.
	if (game_mode_hoard(Game_mode))
	{
		if (const auto hoard_orbs{objp.ctype.player_info.hoard.orbs})
		{
			const fix hoardlight = 1 + (i2f(hoard_orbs) / 2);
			const auto s = fix_sin(static_cast<fix>(GameTime64 >> 1) & 0xFFFF); // probably a bad way to do it
			return fixmul((s + F1_0) >> 1, hoardlight);
		}
	}
	return ::dcx::compute_player_light_emission_intensity(objp);
}
#endif

static g3s_lrgb build_object_color_from_bitmap(GameBitmaps_array &GameBitmaps, const bitmap_index i, grs_bitmap &bm)
{
	if (bm.get_flag_mask(BM_FLAG_PAGED_OUT))
		piggy_bitmap_page_in(GameBitmaps, i);
	return g3s_lrgb{
		.r = bm.avg_color_rgb[0],
		.g = bm.avg_color_rgb[1],
		.b = bm.avg_color_rgb[2],
	};
}

static g3s_lrgb build_object_color_from_range(GameBitmaps_array &GameBitmaps, const bitmap_index index_begin, const bitmap_index index_end)
{
	g3s_lrgb obj_color{};
	for (auto &&[i, bm] : enumerate(partial_range(GameBitmaps, underlying_value(index_begin), underlying_value(index_end))))
	{
		const auto r = build_object_color_from_bitmap(GameBitmaps, i, bm);
		obj_color.r += r.r;
		obj_color.g += r.g;
		obj_color.b += r.b;
	}
	return obj_color;
}

static g3s_lrgb build_object_color_from_vclip(GameBitmaps_array &GameBitmaps, const d_vclip_array &Vclip, const vclip_index id)
{
	auto &v = Vclip[id];
	auto &f = v.frames;
	const auto t_idx_s = f[0];
	const auto t_idx_e = f[v.num_frames - 1];
	return build_object_color_from_range(GameBitmaps, t_idx_s, t_idx_e);
}

static g3s_lrgb build_object_color(GameBitmaps_array &GameBitmaps, const object_base &objp)
{
	switch (objp.render_type)
	{
		case render_type::RT_POLYOBJ:
		{
			auto &Polygon_models = LevelSharedPolygonModelState.Polygon_models;
			const polymodel *const po = &Polygon_models[objp.rtype.pobj_info.model_num.dsx];
			if (const auto n_textures = po->n_textures; n_textures > 0)
			{
				const bitmap_index t_idx_s = ObjBitmaps[ObjBitmapPtrs[po->first_texture]];
				const bitmap_index t_idx_e{static_cast<uint16_t>(underlying_value(t_idx_s) + n_textures)};
				return build_object_color_from_range(GameBitmaps, t_idx_s, t_idx_e);
			}
			/* If no texture, try to get a general polygon color */
			if (const auto color = g3_poly_get_color(po->model_data.get()))
			{
				auto &rgb = gr_current_pal[color];
				return {rgb.r, rgb.g, rgb.b};
			}
			/* If no color either, fall through and use a generic value */
		}
		[[fallthrough]];
		case render_type::RT_NONE:
			// no object - no light
			return {255, 255, 255};
		case render_type::RT_LASER:
		{
			const bitmap_index t_idx_s = Weapon_info[get_weapon_id(objp)].bitmap;
			return build_object_color_from_bitmap(GameBitmaps, t_idx_s, GameBitmaps[t_idx_s]);
		}
		case render_type::RT_POWERUP:
			return build_object_color_from_vclip(GameBitmaps, Vclip, objp.rtype.vclip_info.vclip_num);
		case render_type::RT_WEAPON_VCLIP:
			return build_object_color_from_vclip(GameBitmaps, Vclip, Weapon_info[get_weapon_id(objp)].weapon_vclip);
		default:
			return build_object_color_from_vclip(GameBitmaps, Vclip, vclip_index{objp.id});
	}
}

static g3s_lrgb compute_light_emission(const d_robot_info_array &Robot_info, d_level_unique_headlight_state &LevelUniqueHeadlightState, const d_vclip_array &Vclip, const vcobjptridx_t obj)
{
	int compute_color{0};
	fix light_intensity{0};
	const object &objp = obj;
	switch (objp.type)
	{
		case object_type::OBJ_PLAYER:
			light_intensity = compute_player_light_emission_intensity(LevelUniqueHeadlightState, objp);
			break;
		case object_type::OBJ_FIREBALL:
			light_intensity = compute_fireball_light_emission_intensity(Vclip, objp);
			break;
		case object_type::OBJ_ROBOT:
#if DXX_BUILD_DESCENT == 1
			light_intensity = F1_0/2;	// F1_0*Robot_info[obj->id].lightcast;
#elif DXX_BUILD_DESCENT == 2
			light_intensity = F1_0*Robot_info[get_robot_id(objp)].lightcast;
#endif
			break;
		case object_type::OBJ_WEAPON:
		{
			const auto wid = get_weapon_id(objp);
			const fix tval = Weapon_info[wid].light;
			if (wid == weapon_id_type::FLARE_ID)
				light_intensity = 2 * (min(tval, objp.lifeleft) + ((static_cast<fix>(GameTime64) ^ Obj_light_xlate[obj.get_unchecked_index() % Obj_light_xlate.size()]) & 0x3fff));
			else
				light_intensity = tval;
			break;
		}
#if DXX_BUILD_DESCENT == 2
		case object_type::OBJ_MARKER:
		{
			fix lightval = objp.lifeleft;

			lightval &= 0xffff;
			lightval = 8 * abs(F1_0/2 - lightval);

			light_intensity = lightval;
			break;
		}
#endif
		case object_type::OBJ_POWERUP:
			light_intensity = Powerup_info[get_powerup_id(objp)].light;
			break;
		case object_type::OBJ_DEBRIS:
			light_intensity = F1_0/4;
			break;
		case object_type::OBJ_LIGHT:
			light_intensity = objp.ctype.light_info.intensity;
			break;
		default:
			light_intensity = 0;
			break;
	}

	const auto &&white_light = [light_intensity] {
		return g3s_lrgb{light_intensity, light_intensity, light_intensity};
	};

	if (!PlayerCfg.DynLightColor) // colored lights not desired so use intensity only OR no intensity (== no light == no color) at all
		return white_light();

	switch (objp.type) // find out if given object should cast colored light and compute if so
	{
		default:
			break;
		case object_type::OBJ_FIREBALL:
		case object_type::OBJ_WEAPON:
#if DXX_BUILD_DESCENT == 2
		case object_type::OBJ_MARKER:
#endif
			compute_color = 1;
			break;
		case object_type::OBJ_POWERUP:
		{
			switch (get_powerup_id(objp))
			{
				case powerup_type_t::POW_EXTRA_LIFE:
				case powerup_type_t::POW_ENERGY:
				case powerup_type_t::POW_SHIELD_BOOST:
				case powerup_type_t::POW_KEY_BLUE:
				case powerup_type_t::POW_KEY_RED:
				case powerup_type_t::POW_KEY_GOLD:
				case powerup_type_t::POW_CLOAK:
				case powerup_type_t::POW_INVULNERABILITY:
#if DXX_BUILD_DESCENT == 2
				case powerup_type_t::POW_HOARD_ORB:
#endif
					compute_color = 1;
					break;
				default:
					break;
			}
			break;
		}
	}

	if (compute_color)
	{
		if (light_intensity < F1_0) // for every effect we want color, increase light_intensity so the effect becomes barely visible
			light_intensity = F1_0;

		const auto &&obj_color = build_object_color(GameBitmaps, objp);
		const fix rgbsum = obj_color.r + obj_color.g + obj_color.b;
		// obviously this object did not give us any usable color. so let's do our own but with blackjack and hookers!
		if (rgbsum <= 0)
			return white_light();
		// scale color to light intensity
		const float cscale = static_cast<float>(light_intensity * 3) / rgbsum;
		return g3s_lrgb{
			static_cast<fix>(obj_color.r * cscale),
			static_cast<fix>(obj_color.g * cscale),
			static_cast<fix>(obj_color.b * cscale)
		};
	}

	return white_light();
}

}

// ----------------------------------------------------------------------------------------------
void set_dynamic_light(const d_robot_info_array &Robot_info, render_state_t &rstate)
{
	auto &Objects = LevelUniqueObjectState.Objects;
	auto &vcobjptridx = Objects.vcptridx;
	std::array<vertnum_t, MAX_VERTICES> render_vertices;
	std::array<segnum_t, MAX_VERTICES> vert_segnum_list;
	static fix light_time; 

#if DXX_BUILD_DESCENT == 2
	LevelUniqueLightState.Num_headlights = 0;
#endif

	light_time += FrameTime;
	if (light_time < (F1_0/60)) // it's enough to stress the CPU 60 times per second
		return;
	light_time = light_time - (F1_0/60);

	enumerated_bitset<MAX_VERTICES, vertnum_t> render_vertex_flags;

	//	Create list of vertices that need to be looked at for setting of ambient light.
	auto &Dynamic_light = LevelUniqueLightState.Dynamic_light;
	uint_fast32_t n_render_vertices{0};
	range_for (const auto segnum, partial_const_range(rstate.Render_list, rstate.N_render_segs))
	{
		if (segnum != segment_none) {
			auto &vp = Segments[segnum].verts;
			range_for (const auto vnum, vp)
			{
				auto &&b = render_vertex_flags[vnum];
				if (!b)
				{
					b = true;
					render_vertices[n_render_vertices] = vnum;
					vert_segnum_list[n_render_vertices] = segnum;
					n_render_vertices++;
					Dynamic_light[vnum] = {};
				}
			}
		}
	}

	cast_muzzle_flash_light(vmsegptridx, n_render_vertices, render_vertices, vert_segnum_list);

	range_for (const auto &&obj, vcobjptridx)
	{
		const object &objp = obj;
		if (objp.type == object_type::OBJ_NONE)
			continue;
#if defined(DXX_DESCENTQUEST)
		/* Descent Quest: the strength of light cast by lasers, flares,
		 * explosions and so on is a VR setting (dxx-reality.ini); energy
		 * shots cast less (descentquest_light_scale).
		 */
		auto obj_light_emission{compute_light_emission(Robot_info, LevelUniqueLightState, Vclip, obj)};
		if (const fix boost{descentquest_light_scale(objp)}; boost != F1_0)
		{
			obj_light_emission.r = fixmul(obj_light_emission.r, boost);
			obj_light_emission.g = fixmul(obj_light_emission.g, boost);
			obj_light_emission.b = fixmul(obj_light_emission.b, boost);
		}
#else
		const auto &&obj_light_emission = compute_light_emission(Robot_info, LevelUniqueLightState, Vclip, obj);
#endif

		if (((obj_light_emission.r+obj_light_emission.g+obj_light_emission.b)/3) > 0)
			apply_light(vmsegptridx, obj_light_emission, vcsegptridx(objp.segnum), objp.pos, n_render_vertices, render_vertices, vert_segnum_list, obj);
	}
}

#if defined(DXX_DESCENTQUEST) && DXX_BUILD_DESCENT == 1
/* render.cpp: coloured lights (build 82): a wall texture's light (its
 * emission and tint) if it is one of the keyed doors'; a bitmap's colour if
 * it is one of robots' glowing panels. */
const std::array<float, 4> *descentquest_coloured_light(texture_index i);
const std::array<uint8_t, 3> *descentquest_glowing_bitmap(const grs_bitmap &bm);

namespace {
/* A colour (0..255 a channel) as a light's emission, its channels averaging
 * `strength` (so it reaches as far as a white light of that strength). */
g3s_lrgb descentquest_coloured_emission(const std::array<uint8_t, 3> &c, const float strength)
{
	const float sum = std::max(1.0f, static_cast<float>(c[0] + c[1] + c[2]));
	const auto channel = [&](const uint8_t v) { return fl2f(strength * 3 * v / sum); };
	return {channel(c[0]), channel(c[1]), channel(c[2])};
}

/* The keyed doors' coloured lights as lights of their own: one per segment
 * whose sides carry them (for each colour), halfway between those sides'
 * middles and the segment's middle (round a door's frame, where they line
 * the walls, the segment's middle), of the light render.cpp's table gives
 * that colour, however many sides carry it (build 83: from 0.2 a side, so
 * a door framed on four sides was half as strong again as one on two).
 * Found again when the level changes. */
struct descentquest_door_light
{
	vms_vector pos;
	g3s_lrgb emission;
	float tint;
};
const std::vector<descentquest_door_light> &descentquest_door_lights()
{
	static std::vector<descentquest_door_light> lights;
	static std::tuple<int, int, vms_vector> found_for{0, -1, {}};
	auto &Segments = LevelSharedSegmentState.get_segments();
	auto &vcvertptr = LevelSharedSegmentState.get_vertex_state().get_vertices().vcptr;
	if (Highest_segment_index < 0)
		return lights;
	const std::tuple<int, int, vms_vector> level{Current_level_num, static_cast<int>(Highest_segment_index),
		compute_segment_center(vcvertptr, Segments.vcptr(segnum_t{0}))};
	if (level == found_for)
		return lights;
	found_for = level;
	lights.clear();
	range_for (const auto &&segp, Segments.vcptridx)
	{
		struct group
		{
			const std::array<float, 4> *colour;
			float sum[3];
			int sides;
		};
		std::array<group, 6> groups{};
		std::size_t n = 0;
		for (const auto side : MAX_SIDES_PER_SEGMENT)
		{
			/* Sides drawn: walls, and openings with a wall (doors). */
			if (segp->shared_segment::children[side] != segment_none &&
				segp->shared_segment::sides[side].wall_num == wall_none)
				continue;
			/* The strips as an overlay, or as the wall's own texture (build
			 * 85: one door, level 2's blue, has them so, and cast no light
			 * until then). */
			const auto &uside = segp->unique_segment::sides[side];
			const std::array<float, 4> *colour{};
			if (uside.tmap_num2 != texture2_value::None)
				colour = descentquest_coloured_light(get_texture_index(uside.tmap_num2));
			if (!colour)
				colour = descentquest_coloured_light(get_texture_index(uside.tmap_num));
			if (!colour)
				continue;
			std::size_t g = 0;
			while (g < n && groups[g].colour != colour)
				++g;
			if (g == n)
				groups[n++].colour = colour;
			const auto c{compute_center_point_on_side(vcvertptr, segp, side)};
			groups[g].sum[0] += f2fl(c.x);
			groups[g].sum[1] += f2fl(c.y);
			groups[g].sum[2] += f2fl(c.z);
			++groups[g].sides;
		}
		if (!n)
			continue;
		const auto middle{compute_segment_center(vcvertptr, segp)};
		for (std::size_t g = 0; g < n; ++g)
		{
			const auto &gr = groups[g];
			const auto half = [&](const float sum, const fix m) { return fl2f((sum / gr.sides + f2fl(m)) / 2); };
			const auto &e = *gr.colour;
			lights.push_back({{half(gr.sum[0], middle.x), half(gr.sum[1], middle.y), half(gr.sum[2], middle.z)},
				{fl2f(e[0]), fl2f(e[1]), fl2f(e[2])}, e[3]});
		}
	}
	return lights;
}

/* A robot model's glowing colour (descentquest_glowing_bitmap: its red
 * panels), or none. */
const std::array<uint8_t, 3> *descentquest_model_glow(const auto model_num)
{
	auto &Polygon_models = LevelSharedPolygonModelState.Polygon_models;
	const auto valid{Polygon_models.valid_index(model_num)};
	if (!valid)
		return nullptr;
	const auto &model = Polygon_models[*valid];
	for (unsigned i = 0; i < model.n_textures; ++i)
		if (const auto c{descentquest_glowing_bitmap(GameBitmaps[ObjBitmaps[ObjBitmapPtrs[model.first_texture + i]]])})
			return c;
	return nullptr;
}
}

/* Descent Quest: per-pixel dynamic lighting in VR (dxx-reality.ini
 * pixel_lighting). The lights that set_dynamic_light() spreads over the
 * corners of the walls in view (the ship's own light, shots, flares,
 * explosions, muzzle flashes) are handed to dqgl in this eye's space, and it
 * lights each pixel of a wall from them by apply_light()'s rule, while
 * render_face() leaves them out of the corners. Objects keep their lighting.
 * Called for each eye, every frame, after set_dynamic_light(); reads the
 * same state but changes none. Descent 1 only for now: in Descent 2,
 * compute_light_emission() also registers headlights, which are cones.
 */
/* endlevel.cpp (build 113): the exit tunnel's opening while the ship flies it. */
bool descentquest_exit_opening(std::array<vms_vector, 4> &corners, vms_vector &centre, vms_vector &out);

void descentquest_set_pixel_lights(const d_robot_info_array &Robot_info)
{
	/* Every light that can reach what is in front of the eye, each with how
	 * far the eye is outside its reach; dqgl takes DQVR_MAX_PIXEL_LIGHTS,
	 * so if there are more, the ones nearest to reaching the eye (a flare on
	 * the wall in front of you, not a powerup's glow across the level). Up
	 * to build 60 the list simply stopped when full, in the objects' order:
	 * with the level's robots and powerups first, flares fired late were
	 * left out and lit nothing (a dark wall in the fan room). */
	struct found_light
	{
		std::array<float, 8> l;
		float outside;
	};
	static std::vector<found_light> found;
	found.clear();
	const auto &view = dcx::Unscaled_matrix;
	const auto &eye = dcx::View_position;
	/* relief: how much the light shows up bump-mapped relief (1 fully):
	 * less for fast lights, whose light sweeps across the bumps so quickly
	 * that the texture seems to swim. */
	/* reach_set: its reach, if not as Descent's (from its emission). */
	const auto add = [&](const vms_vector &pos, const g3s_lrgb &emission, const float relief, const fix reach_set = 0) {
		const fix average = (emission.r + emission.g + emission.b) / 3;
		if (average <= 0)
			return;
		const float rx = f2fl(pos.x - eye.x), ry = f2fl(pos.y - eye.y), rz = f2fl(pos.z - eye.z);
		const auto along = [&](const vms_vector &axis) {
			return rx * f2fl(axis.x) + ry * f2fl(axis.y) + rz * f2fl(axis.z);
		};
		found_light &f = found.emplace_back();
		float *const l = f.l.data();
		/* GL's eye space, as Rebirth hands it vertices: z backwards. */
		l[0] = along(view.rvec);
		l[1] = along(view.uvec);
		l[2] = -along(view.fvec);
		/* As apply_light(): reach 64 times the emission; dim sources fall
		 * off with a quarter of the distance, squared. */
		const fix reach = reach_set > 0 ? reach_set : average * 64;
		l[3] = f2fl(reach);
		l[4] = f2fl(emission.r);
		l[5] = f2fl(emission.g);
		l[6] = f2fl(emission.b);
		l[7] = relief + (reach <= F1_0 * 8 ? 2.0f : 0.0f);
		/* Its reach as a distance (dim lights': in a quarter of the
		 * distance, squared; dqgl). Wholly behind the eye: it can't
		 * light anything in view. */
		const float reach_distance = reach <= F1_0 * 8 ? 4 * std::sqrt(l[3]) : l[3];
		if (l[2] > reach_distance)
		{
			found.pop_back();
			return;
		}
		f.outside = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]) - reach_distance;
	};

	/* Muzzle flashes, as cast_muzzle_flash_light(). */
	{
		static constexpr fix FLASH_LEN_FIXED_SECONDS{F1_0 / 3};
		static constexpr fix FLASH_SCALE{3 * F1_0 / FLASH_LEN_FIXED_SECONDS};
		const fix64 current_time = timer_query();
		range_for (auto &i, Muzzle_data)
		{
			if (!i.create_time)
				continue;
			const fix64 since = current_time - i.create_time;
			if (since < 0 || since >= FLASH_LEN_FIXED_SECONDS)
				continue;
			const fix v = static_cast<fix>(FLASH_LEN_FIXED_SECONDS - since) * FLASH_SCALE;
			add(i.pos, g3s_lrgb{v, v, v}, .35f);
		}
	}

	/* Objects, as set_dynamic_light(). */
	auto &Objects = LevelUniqueObjectState.Objects;
	auto &vcobjptridx = Objects.vcptridx;
	range_for (const auto &&obj, vcobjptridx)
	{
		const object &objp = obj;
		if (objp.type == object_type::OBJ_NONE)
			continue;
		auto obj_light_emission{compute_light_emission(Robot_info, LevelUniqueLightState, Vclip, obj)};
		if (const fix boost{descentquest_light_scale(objp)}; boost != F1_0)
		{
			obj_light_emission.r = fixmul(obj_light_emission.r, boost);
			obj_light_emission.g = fixmul(obj_light_emission.g, boost);
			obj_light_emission.b = fixmul(obj_light_emission.b, boost);
		}
		/* Robots with glowing red panels (build 82): their light half in
		 * that colour, with coloured light on (as strong overall). */
		if (objp.type == object_type::OBJ_ROBOT && PlayerCfg.DynLightColor && !dqvr_classic())
			if (const auto glow{descentquest_model_glow(objp.rtype.pobj_info.model_num.dsx)})
			{
				const float average = f2fl((obj_light_emission.r + obj_light_emission.g + obj_light_emission.b) / 3);
				const g3s_lrgb tint{descentquest_coloured_emission(*glow, average)};
				obj_light_emission = {(obj_light_emission.r + tint.r) / 2, (obj_light_emission.g + tint.g) / 2, (obj_light_emission.b + tint.b) / 2};
			}
		/* Shots a fifth (flares, which stick, fully), explosions two
		 * thirds, the rest (your ship, robots, powerups) fully. The
		 * viewer's own ship's light (at the eye) casts no highlights
		 * (+4; dqgl). */
		const float relief = objp.type == object_type::OBJ_WEAPON
			? (get_weapon_id(objp) == weapon_id_type::FLARE_ID ? 1.0f : .2f)
			: objp.type == object_type::OBJ_FIREBALL ? .6f : 1.0f;
		add(objp.pos, obj_light_emission, relief + (&objp == Viewer ? 4.0f : 0.0f));
	}
	/* The keyed doors' coloured lights (descentquest_door_lights), with
	 * coloured light on, as strong as door_lights has them: fixed,
	 * reaching 24 units (about 6.7 m) whatever their colour, showing relief
	 * fully (so the doors' polished metal shines in their colour), and
	 * turning the level's light towards their colour (dqgl: 8 + how far,
	 * within 4 units). */
	if (const float door = dqvr_settings()->door_lights; PlayerCfg.DynLightColor && !dqvr_classic() && door > 0)
		for (const auto &light : descentquest_door_lights())
		{
			const auto scaled = [door](const fix v) { return static_cast<fix>(v * door); };
			add(light.pos, {scaled(light.emission.r), scaled(light.emission.g), scaled(light.emission.b)},
				8.0f + std::min(light.tint * door, 0.99f), F1_0 * 24);
		}
	/* (Build 113) Daylight at the end of the exit tunnel while the ship
	 * flies it (endlevel.cpp; dqfx draws it beyond the opening): build 114
	 * (playtest: the tunnel's end should stay in shadow at its edges), a
	 * faint warm light 8 units out past the opening, reaching 36 units, so
	 * only the last few metres of the walls catch a little of it. */
	if (!dqvr_classic())
	{
		std::array<vms_vector, 4> corners;
		vms_vector centre, out;
		if (descentquest_exit_opening(corners, centre, out))
			add(vm_vec_scale_add(centre, out, F1_0 * 8), g3s_lrgb{F1_0 * 30 / 100, F1_0 * 28 / 100, F1_0 * 24 / 100}, 1.0f, F1_0 * 36);
	}
	const int wanted = static_cast<int>(found.size());
	if (wanted > DQVR_MAX_PIXEL_LIGHTS)
		std::nth_element(found.begin(), found.begin() + DQVR_MAX_PIXEL_LIGHTS, found.end(),
			[](const found_light &a, const found_light &b) { return a.outside < b.outside; });
	const int n = std::min(wanted, DQVR_MAX_PIXEL_LIGHTS);
	std::array<float, 8 * DQVR_MAX_PIXEL_LIGHTS> lights;
	for (int i = 0; i < n; ++i)
		std::copy(found[i].l.begin(), found[i].l.end(), &lights[i * 8]);
	dqvr_set_pixel_lights(n, lights.data(), wanted);
	/* The level's up (world +y) in this eye's space, for bump mapping. */
	dqvr_set_world_up(f2fl(view.rvec.y), f2fl(view.uvec.y), -f2fl(view.fvec.y));
}
#endif

// ---------------------------------------------------------

#if DXX_BUILD_DESCENT == 2

void toggle_headlight_active(object &player)
{
	auto &player_info = player.ctype.player_info;
	if (+(player_info.powerup_flags & player_flag::headlight)) {
		player_info.powerup_flags ^= player_flag::headlight_on;
		if (+(Game_mode & GM_MULTI))
			multi_send_flags(player.id);
	}
}

namespace {

static fix compute_headlight_light_on_object(const d_level_unique_headlight_state &LevelUniqueHeadlightState, const object_base &objp)
{
	fix	light;

	//	Let's just illuminate players and robots for speed reasons, ok?
	if (objp.type != object_type::OBJ_ROBOT && objp.type != object_type::OBJ_PLAYER)
		return 0;

	light = 0;

	range_for (const object_base *const light_objp, partial_const_range(LevelUniqueHeadlightState.Headlights, LevelUniqueHeadlightState.Num_headlights))
	{
		const auto &&[dist, vec_to_obj] = vm_vec_normalize_quick_with_magnitude(vm_vec_build_sub(objp.pos, light_objp->pos));
		if (dist > 0) {
			const fix dot = vm_vec_build_dot(light_objp->orient.fvec, vec_to_obj);

			if (dot < F1_0/2)
				light += fixdiv(HEADLIGHT_SCALE, fixmul(HEADLIGHT_SCALE, dist));	//	Do the normal thing, but darken around headlight.
			else
				light += fixmul(fixmul(dot, dot), HEADLIGHT_SCALE)/8;
		}
	}
	return light;
}

}
#endif

}

namespace {

//compute the average dynamic light in a segment.  Takes the segment number
static g3s_lrgb compute_seg_dynamic_light(const per_vertex_array<g3s_lrgb> &Dynamic_light, const shared_segment &seg)
{
	const auto &&op = [&Dynamic_light](g3s_lrgb r, const vertnum_t v) {
		r.r += Dynamic_light[v].r;
		r.g += Dynamic_light[v].g;
		r.b += Dynamic_light[v].b;
		return r;
	};
	g3s_lrgb sum = std::accumulate(begin(seg.verts), end(seg.verts), g3s_lrgb{0, 0, 0}, op);
	sum.r >>= 3;
	sum.g >>= 3;
	sum.b >>= 3;
	return sum;
}

static std::array<g3s_lrgb, MAX_OBJECTS> object_light;
static std::array<object_signature_t, MAX_OBJECTS> object_sig;
static int reset_lighting_hack;
}
const object *old_viewer;
#define LIGHT_RATE i2f(4) //how fast the light ramps up

void start_lighting_frame(const object &viewer)
{
	reset_lighting_hack = (&viewer != old_viewer);
	old_viewer = &viewer;
}

namespace dsx {

//compute the lighting for an object.  Takes a pointer to the object,
//and possibly a rotated 3d point.  If the point isn't specified, the
//object's center point is rotated.
#if defined(DXX_DESCENTQUEST)
/* Descent Quest: the light a level stores for each segment, which lights the
 * objects in it, is typically three to four times what the segment's walls
 * show (up to sixteen times near bright lights), so robots looked floodlit.
 * Light them instead like the walls around them: the average light at the
 * corners of the segment's walls, each capped as when walls are drawn
 * (render.cpp), times object_light (dxx-reality.ini; 0 keeps Descent's).
 */
static fix descentquest_static_light(const cscusegment seg)
{
	const float scale{dqvr_settings()->object_light};
	if (scale <= 0)
		return seg.u.static_light;
	fix total{0};
	unsigned corners{0};
	for (const auto sidenum : MAX_SIDES_PER_SEGMENT)
	{
		if (seg.s.children[sidenum] != segment_none && seg.s.sides[sidenum].wall_num == wall_none)
			continue;	/* open: no wall drawn there */
		for (const auto &uvl : seg.u.sides[sidenum].uvls)
		{
			total += std::min(uvl.l, F1_0);
			++corners;
		}
	}
	/* (no walls at all: about the level's typical ratio) */
	const fix average{corners ? static_cast<fix>(total / static_cast<fix>(corners)) : seg.u.static_light / 4};
	return fixmul(average, fl2f(scale));
}
#endif

g3s_lrgb compute_object_light(const d_level_unique_light_state &LevelUniqueLightState, const vcobjptridx_t obj)
{
	g3s_lrgb light;
	const vcobjidx_t objnum = obj;

	//First, get static (mono) light for this segment
	const cscusegment objsegp = vcsegptr(obj->segnum);
#if defined(DXX_DESCENTQUEST)
	light.r = light.g = light.b = descentquest_static_light(objsegp);
#else
	light.r = light.g = light.b = objsegp.u.static_light;
#endif

	auto &os = object_sig[objnum];
	auto &ol = object_light[objnum];
	//Now, maybe return different value to smooth transitions
	if (!reset_lighting_hack && os == obj->signature)
	{
		fix frame_delta;
		g3s_lrgb delta_light;

		delta_light.r = light.r - ol.r;
		delta_light.g = light.g - ol.g;
		delta_light.b = light.b - ol.b;

		frame_delta = fixmul(LIGHT_RATE,FrameTime);

		if (abs(((delta_light.r+delta_light.g+delta_light.b)/3)) <= frame_delta)
		{
			ol = light;		//we've hit the goal
		}
		else
		{
			if (((delta_light.r+delta_light.g+delta_light.b)/3) < 0)
				frame_delta = -frame_delta;
			ol.r += frame_delta;
			ol.g += frame_delta;
			ol.b += frame_delta;
			light = ol;
		}

	}
	else //new object, initialize 
	{
		os = obj->signature;
		ol = light;
	}

	//Finally, add in dynamic light for this segment
	auto &Dynamic_light = LevelUniqueLightState.Dynamic_light;
	const auto &&seg_dl = compute_seg_dynamic_light(Dynamic_light, objsegp);
#if DXX_BUILD_DESCENT == 2
	//Next, add in (NOTE: WHITE) headlight on this object
	const fix mlight = compute_headlight_light_on_object(LevelUniqueLightState, obj);
	light.r += mlight;
	light.g += mlight;
	light.b += mlight;
#endif
 
	light.r += seg_dl.r;
	light.g += seg_dl.g;
	light.b += seg_dl.b;

	return light;
}

#if defined(DXX_DESCENTQUEST) && DXX_BUILD_DESCENT == 1
/* Descent Quest: an object's light without the dynamic light averaged over
 * its segment, for objects lit per pixel instead (object.cpp). The dynamic
 * part is added last above, so this is the smoothed static part. */
g3s_lrgb descentquest_object_static_light(const d_level_unique_light_state &LevelUniqueLightState, const vcobjptridx_t obj)
{
	auto light{compute_object_light(LevelUniqueLightState, obj)};
	const auto &&seg_dl = compute_seg_dynamic_light(LevelUniqueLightState.Dynamic_light, vcsegptr(obj->segnum));
	light.r = std::max<fix>(light.r - seg_dl.r, 0);
	light.g = std::max<fix>(light.g - seg_dl.g, 0);
	light.b = std::max<fix>(light.b - seg_dl.b, 0);
	return light;
}

/* A world position in the eye's space as the per-pixel lights use it. */
void descentquest_eye_space(const vms_vector &pos, float out[3])
{
	const auto &view = dcx::Unscaled_matrix;
	const auto &eye = dcx::View_position;
	const float rx = f2fl(pos.x - eye.x), ry = f2fl(pos.y - eye.y), rz = f2fl(pos.z - eye.z);
	const auto along = [&](const vms_vector &axis) {
		return rx * f2fl(axis.x) + ry * f2fl(axis.y) + rz * f2fl(axis.z);
	};
	out[0] = along(view.rvec);
	out[1] = along(view.uvec);
	out[2] = -along(view.fvec);
}
#endif

}
