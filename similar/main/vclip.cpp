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
 * Routines for vclips.
 *
 */


#include <stdlib.h>
#include <utility>
#include "dxxerror.h"
#include "inferno.h"
#include "laser.h"
#include "vclip.h"
#include "physfs-serial.h"
#include "render.h"
#include "weapon.h"
#include "object.h"
#if defined(DXX_DESCENTQUEST)
#include <algorithm>
#include <cmath>
#include "dqvr.h"	/* Descent Quest: animation frames in between */
/* render.cpp: which eye is being drawn (-1: not VR). */
extern int DescentQuest_vr_eye;
namespace dsx {
/* ogl.cpp: animation frames in between (dqvr.h). */
void descentquest_next_frame(bitmap_index current, bitmap_index next, float progress, int motion);
void descentquest_no_next_frame();
}
namespace {
/* How the vclip being drawn runs: once, from its first frame to its last
 * (explosions), round and round (energy shots), or neither blended (mines,
 * some spinning the other way). */
enum class descentquest_vclip_run { once, looping, none };
descentquest_vclip_run descentquest_run{descentquest_vclip_run::once};
}
#endif

//----------------- Variables for video clips -------------------
namespace dcx {
unsigned 					Num_vclips;

vclip_index build_vclip_index_from_untrusted(const std::size_t i)
{
	const auto r = Vclip.valid_index(i);
	return r ? *r : vclip_index::None;
}

}

namespace dsx {
d_vclip_array Vclip;		// General purpose vclips.

//draw an object which renders as a vclip
void draw_vclip_object(grs_canvas &canvas, const vcobjptridx_t obj, const fix timeleft, const vclip &vc)
{
	const auto nf = vc.num_frames;
#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: in VR (not Descent's own look), each frame blends into
	 * the next as the time between them passes (cross-fading; dqvr.h). A
	 * clip that runs once goes from its first frame to its last (each frame
	 * centred on its share of the time; Descent itself barely shows the
	 * first); a looping one through all its frames in turn. Rods (none in
	 * Descent 1) as Descent draws them. */
	if (DescentQuest_vr_eye >= 0 && !dqvr_classic() && nf > 1 && vc.play_time > 0 && timeleft >= 0 && timeleft <= vc.play_time &&
		!(vc.flags & VF_ROD) && descentquest_run != descentquest_vclip_run::none)
	{
		const float done = std::clamp(1.0f - f2fl(timeleft) / f2fl(vc.play_time), 0.0f, 1.0f);
		unsigned current, next;
		float progress;
		if (descentquest_run == descentquest_vclip_run::looping)
		{
			const float at = done * nf;
			current = std::min(static_cast<unsigned>(at), nf - 1);
			next = (current + 1) % nf;
			progress = at - current;
		}
		else
		{
			const float at = std::min(done * (nf - 1) + 0.5f, static_cast<float>(nf - 1));
			current = static_cast<unsigned>(at);
			next = std::min(current + 1, nf - 1);
			progress = next == current ? 0.0f : at - current;
		}
		if (progress > 0)
			descentquest_next_frame(vc.frames[current], vc.frames[next], progress, 0);
		draw_object_blob(GameBitmaps, *Viewer, canvas, obj, vc.frames[current]);
		descentquest_no_next_frame();
		return;
	}
#endif
	int bitmapnum = (nf - f2i(fixdiv((nf - 1) * timeleft, vc.play_time))) - 1;

	if (bitmapnum < 0 || std::cmp_greater_equal(bitmapnum, vc.num_frames))
		bitmapnum = vc.num_frames - 1;

	if (bitmapnum >= 0 )	{
		if (vc.flags & VF_ROD)
			draw_object_tmap_rod(canvas, nullptr, obj, vc.frames[bitmapnum]);
		else {
			draw_object_blob(GameBitmaps, *Viewer, canvas, obj, vc.frames[bitmapnum]);
		}
	}
}

void draw_weapon_vclip(const d_vclip_array &Vclip, const weapon_info_array &Weapon_info, grs_canvas &canvas, const vcobjptridx_t obj)
{
	Assert(obj->type == object_type::OBJ_WEAPON);

	const auto lifeleft = obj->lifeleft;
	const auto vclip_num = Weapon_info[get_weapon_id(obj)].weapon_vclip;
	const auto play_time = Vclip[vclip_num].play_time;
	fix modtime = lifeleft % play_time;

	if (is_proximity_bomb_or_player_smart_mine_or_placed_mine(get_weapon_id(obj)))
	{		//make prox bombs spin out of sync
		int objnum = obj;

		modtime += (lifeleft * (objnum & 7)) / 16;	//add variance to spin rate

		if (modtime > play_time)
			modtime %= play_time;

		if ((objnum&1) ^ ((objnum>>1)&1))			//make some spin other way
			modtime = play_time - modtime;

	}

#if defined(DXX_DESCENTQUEST)
	/* Descent Quest: shots' clips loop (mines' are left as they are). */
	descentquest_run = is_proximity_bomb_or_player_smart_mine_or_placed_mine(get_weapon_id(obj)) ? descentquest_vclip_run::none : descentquest_vclip_run::looping;
#endif
	draw_vclip_object(canvas, obj, modtime, Vclip[vclip_num]);
#if defined(DXX_DESCENTQUEST)
	descentquest_run = descentquest_vclip_run::once;
#endif
}

}

DEFINE_VCLIP_SERIAL_UDT();

namespace dcx {

namespace little_endian {

void vclip_read(const NamedPHYSFS_File fp, vclip &vc)
{
	PHYSFSX_serialize_read(fp, vc);
}

#if 0
void vclip_write(PHYSFS_File *fp, const vclip &vc)
{
	PHYSFSX_serialize_write(fp, vc);
}
#endif

}

}
