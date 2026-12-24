/*
 * Descent Quest: the automap in VR (build 75). Part of similar/main/automap.cpp
 * (included there, before draw_automap): it uses the automap's own state, the
 * edges it has found and their colours, which live in that file.
 *
 * In VR, draw_automap hands over to descentquest_draw_automap. Rebirth draws
 * the automap's frame, title, help (VR's controls) and the level's name into
 * the menus' picture, as it would on the screen, with the map's window left
 * black; dqvr shows that picture on a screen far ahead and the map in front
 * of it as a model in stereo (dqvr_automap_begin, dqvr_automap_draw). The
 * map is chosen and coloured as draw_all_edges and draw_automap choose and
 * colour it, but from your head (each frame, between your eyes, back in the
 * world), with the brightness by distance smooth rather than in the
 * palette's steps, and handed over as lines and dots in the world's
 * coordinates rather than drawn flat.
 *
 * Written for both games (Descent 2's markers are dots too).
 */

namespace {

constexpr float DQ_AUTOMAP_BRIGHT_WIDTH = 2.0f, DQ_AUTOMAP_DIM_WIDTH = 1.5f, DQ_AUTOMAP_PLAYER_WIDTH = 2.5f;	// pixels
constexpr float DQ_AUTOMAP_DIM = 8.0f / 31;	// draw_all_edges' dim lines: fade level 8 of 31

struct descentquest_automap_lists
{
	std::vector<dqvr_automap_line_t> lines;
	std::vector<dqvr_automap_disc_t> discs;
	void line(const vms_vector &a, const vms_vector &b, const std::array<float, 3> &rgb, const float width)
	{
		lines.push_back({{f2fl(a.x), f2fl(a.y), f2fl(a.z)}, {f2fl(b.x), f2fl(b.y), f2fl(b.z)}, {rgb[0], rgb[1], rgb[2]}, width});
	}
	void disc(const vms_vector &c, const fix radius, const std::array<float, 3> &rgb)
	{
		discs.push_back({{f2fl(c.x), f2fl(c.y), f2fl(c.z)}, f2fl(radius), {rgb[0], rgb[1], rgb[2]}});
	}
};

std::array<float, 3> descentquest_palette_rgb(const color_palette_index c, const float k = 1)
{
	const auto &p{gr_palette[c]};
	return {p.r / 63.0f * k, p.g / 63.0f * k, p.b / 63.0f * k};
}

/* The frame, title, help and the level's name, as draw_automap draws them,
 * the help in VR's controls (QUEST.md, "Automap"). */
void descentquest_automap_picture(automap &am)
{
	auto &canvas{am.w_canv};
	show_fullscr(canvas, am.automap_background);
	gr_clear_canvas(am.automap_view, BM_XRGB(0, 0, 0));
	gr_set_fontcolor(canvas, BM_XRGB(20, 20, 20), TRANSPARENCY_COLOR);
	gr_string(canvas, *HUGE_FONT, SWIDTH / 8, SHEIGHT / 16, TXT_AUTOMAP);
#if DXX_BUILD_DESCENT == 1
	const int x = SWIDTH / 4.923;
#else
	const int x = SWIDTH / 10.666;
#endif
	auto &game_font{*GAME_FONT};
	gr_string(canvas, game_font, x, SHEIGHT / 1.126, "Right stick: turn.  Left stick: zoom, and slide sideways.");
	gr_string(canvas, game_font, x, SHEIGHT / 1.083, "A / X: slide up / down.  Right trigger: back to your ship.");
	gr_string(canvas, game_font, x, SHEIGHT / 1.043, "Y, B or the menu button: back to the game.");
	name_frame(am.automap_view, am);
}

/* draw_all_edges' choice and colour, from the head (the world's point h). */
void descentquest_automap_edges(automap &am, const vms_vector &h, descentquest_automap_lists &out)
{
	auto &LevelSharedVertexState{LevelSharedSegmentState.get_vertex_state()};
	auto &Vertices{LevelSharedVertexState.get_vertices()};
	auto &vcvertptr{Vertices.vcptr};
	struct bright_edge
	{
		const Edge_info *e;
		float distance;
	};
	std::vector<bright_edge> bright;
	float nearest{std::numeric_limits<float>::max()};
	range_for (auto &i, unchecked_partial_range(am.edges.get(), am.end_valid_edges))
	{
		const auto e{&i};
		if (!(e->flags & EF_USED))
			continue;
		if (e->flags & EF_TOO_FAR)
			continue;
		if (e->flags & EF_FRONTIER)
			if (!(e->flags & EF_SECRET) && e->color == am.wall_normal_color)
				continue;
		auto &v0{*vcvertptr(e->verts[0])};
		auto &v1{*vcvertptr(e->verts[1])};
		const float distance{f2fl(vm_vec_dist(v0, h))};
		nearest = std::min(nearest, f2fl(vm_vec_dist(v1, h)));
		// Its faces toward your head or away (g3_check_normal_facing).
		uint8_t nfacing{}, nnfacing{};
		for (int j = 0; j < e->num_faces && (nfacing == 0 || nnfacing == 0); ++j)
		{
			const auto &normal{vcsegptr(e->segnum[j])->shared_segment::sides[e->sides[j]].normals[0]};
			if (!(vm_vec_build_dot(vm_vec_build_sub(h, v0), normal) > 0))
				nfacing++;
			else
				nnfacing++;
		}
		if (nfacing && nnfacing)
			bright.push_back({e, distance});	// a contour line
		else if (e->flags & (EF_DEFINING | EF_GRATE))
		{
			if (nfacing == 0)
				out.line(v0, v1, descentquest_palette_rgb(e->color, (e->flags & EF_NO_FADE) ? 1.0f : DQ_AUTOMAP_DIM), DQ_AUTOMAP_DIM_WIDTH);
			else
				bright.push_back({e, distance});
		}
	}
	if (nearest == std::numeric_limits<float>::max())
		nearest = 0;
	// Far first (dqvr draws in order), each as bright as it is near: full at
	// the nearest, none at farthest_dist beyond.
	std::ranges::sort(bright, std::ranges::greater{}, &bright_edge::distance);
	const float farthest{f2fl(am.farthest_dist)};
	for (const auto &b : bright)
	{
		const float d{std::max(0.0f, b.distance - nearest)};
		if (d >= farthest)
			continue;
		const float k{(b.e->flags & EF_NO_FADE) ? 1.0f : 1 - d / farthest};
		out.line(*vcvertptr(b.e->verts[0]), *vcvertptr(b.e->verts[1]), descentquest_palette_rgb(b.e->color, k), DQ_AUTOMAP_BRIGHT_WIDTH);
	}
}

/* draw_player's ship: a dot with an arrow and its up line. */
void descentquest_automap_player(const object_base &obj, const std::array<float, 3> &rgb, descentquest_automap_lists &out)
{
	const auto s{obj.size};
	const auto head{vm_vec_scale_add(obj.pos, obj.orient.fvec, s * 2)};
	const auto tip{vm_vec_scale_add(obj.pos, obj.orient.fvec, s * 3)};
	out.disc(obj.pos, s, rgb);
	out.line(obj.pos, tip, rgb, DQ_AUTOMAP_PLAYER_WIDTH);
	out.line(tip, vm_vec_scale_add(head, obj.orient.rvec, s), rgb, DQ_AUTOMAP_PLAYER_WIDTH);
	out.line(tip, vm_vec_scale_add(head, obj.orient.rvec, -s), rgb, DQ_AUTOMAP_PLAYER_WIDTH);
	out.line(obj.pos, vm_vec_scale_add(obj.pos, obj.orient.uvec, s * 2), rgb, DQ_AUTOMAP_PLAYER_WIDTH);
}

bool descentquest_draw_automap(fvcobjptr &vcobjptr, automap &am)
{
	if (!dqvr_session_running())
		return false;
	descentquest_automap_picture(am);
	// The view, as draw_automap sets it.
	if (!PlayerCfg.AutomapFreeFlight)
		am.view_position = vm_vec_scale_add(am.view_target, am.viewMatrix.fvec, -am.viewDist);
	const auto target{PlayerCfg.AutomapFreeFlight ? vm_vec_scale_add(am.view_position, am.viewMatrix.fvec, am.viewDist) : am.view_target};
	const auto &m{am.viewMatrix};
	const dqvr_automap_view_t view{
		{f2fl(target.x), f2fl(target.y), f2fl(target.z)},
		{f2fl(m.rvec.x), f2fl(m.rvec.y), f2fl(m.rvec.z)},
		{f2fl(m.uvec.x), f2fl(m.uvec.y), f2fl(m.uvec.z)},
		{f2fl(m.fvec.x), f2fl(m.fvec.y), f2fl(m.fvec.z)},
		f2fl(am.viewDist),
	};
	float head[3];
	if (dqvr_automap_begin(&view, head))
	{
		const vms_vector h{fl2f(head[0]), fl2f(head[1]), fl2f(head[2])};
		static descentquest_automap_lists out;
		out.lines.clear();
		out.discs.clear();
		descentquest_automap_edges(am, h, out);
		const auto &ship{player_rgb[get_player_or_team_color(Netgame, Game_mode, Player_num)]};
		descentquest_automap_player(vcobjptr(get_local_player().objnum), {ship.r / 31.0f, ship.g / 31.0f, ship.b / 31.0f}, out);
		for (auto &obj : vcobjptr)
		{
			switch (obj.type)
			{
				case object_type::OBJ_HOSTAGE:
					out.disc(obj.pos, obj.size, descentquest_palette_rgb(am.hostage_color));
					break;
				case object_type::OBJ_POWERUP:
					if (LevelUniqueAutomapState.Automap_visited[obj.segnum])
					{
						std::array<float, 3> rgb;
						if (const auto id{get_powerup_id(obj)}; id == powerup_type_t::POW_KEY_RED)
							rgb = {1.0f, 0.08f, 0.08f};
						else if (id == powerup_type_t::POW_KEY_BLUE)
							rgb = {0.08f, 0.08f, 1.0f};
						else if (id == powerup_type_t::POW_KEY_GOLD)
							rgb = {1.0f, 1.0f, 0.16f};
						else
							break;
						out.disc(obj.pos, obj.size * 4, rgb);
					}
					break;
#if DXX_BUILD_DESCENT == 2
				case object_type::OBJ_MARKER:
					out.disc(obj.pos, obj.size, {1.0f, 0.2f, 0.2f});
					break;
#endif
				default:
					break;
			}
		}
		dqvr_automap_draw(out.lines.data(), static_cast<int>(out.lines.size()), out.discs.data(), static_cast<int>(out.discs.size()));
	}
	// The frame's time (draw_automap's end; the headset paces the frames).
	am.t2 = timer_update();
	if (am.pause_game)
	{
		FrameTime = am.t2 - am.t1;
		calc_d_tick();
	}
	am.t1 = am.t2;
	return true;
}

}
