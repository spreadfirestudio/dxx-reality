/* Descent Quest (build 76): what the robots near the ship are doing, in the
 * session log every 10 seconds while there are any (playtest, build 75: from
 * level 2 on, robots in a room the player entered seemed not to notice the ship). It only
 * counts, changing nothing. Included in ai.cpp (in namespace dsx, before
 * do_ai_frame_all, which calls it), for Overall_agitation. */

namespace {

void descentquest_robot_census()
{
	static fix64 next;
	const fix64 now = timer_query();
	if (now < next || !ConsoleObject)
		return;
	next = now + F1_0 * 10;
	constexpr fix near = F1_0 * 150;	// about 40 m
	unsigned robots = 0, still = 0, seeing = 0, aware = 0, ready = 0, shots = 0;
	for (auto &obj : LevelUniqueObjectState.Objects.vcptr)
	{
		if (obj.type != object_type::OBJ_ROBOT && obj.type != object_type::OBJ_WEAPON)
			continue;
		if (vm_vec_dist_quick(obj.pos, ConsoleObject->pos) > near)
			continue;
		if (obj.type == object_type::OBJ_WEAPON)
		{
			shots += obj.ctype.laser_info.parent_type == object_type::OBJ_ROBOT;
			continue;
		}
		if (obj.control_source != object::control_type::ai)
			continue;
		auto &ai = obj.ctype.ai_info;
		++robots;
		still += ai.ail.mode == ai_mode::AIM_STILL;
		seeing += ai.ail.previous_visibility == player_visibility_state::visible_and_in_field_of_view;
		aware += ai.ail.player_awareness_type != player_awareness_type_t::PA_NONE;
		ready += ai.CURRENT_STATE == ai_static_state::AIS_FIRE;
	}
	if (!robots)
		return;
	const auto &player_info = ConsoleObject->ctype.player_info;
	char line[256];
	std::snprintf(line, sizeof(line),
		"robots within 150 units: %u (%u still), seeing you %u, aware of you %u, in their firing state %u; their shots flying %u; difficulty %d, agitation %d, cloaked %d",
		robots, still, seeing, aware, ready, shots, underlying_value(GameUniqueState.Difficulty_level), Overall_agitation,
		+(player_info.powerup_flags & player_flag::cloaked) ? 1 : 0);
	dqvr_log(line);
}

}
