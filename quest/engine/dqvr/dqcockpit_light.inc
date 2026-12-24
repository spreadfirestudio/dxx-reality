// Descent Quest: the light in the cockpit (build 122). The light around the
// ship from six directions and the nearby lights, for the cockpit model's
// cabin and hull (dqcockpit3d.inc): taken out of the early remastered cockpit
// (build 77), which build 122 removed (the game has one 3D cockpit, the
// model). Included by dqvr.cpp in namespace cabin_light, inside its
// anonymous namespace; V3, M3, dot and the settings are dqvr.cpp's.

// Light around the ship is measured by Rebirth's compute_object_light, which
// from build 29 follows the walls' light (object_light); before, 2.5. Build
// 29's session (median 1.0, against 2.1 before) puts the same typical
// brightness at 1.2.
constexpr float TYPICAL_LIGHT = 1.2f;

// The light around the ship from six directions, in the cockpit's axes (+x,
// -x, +y, -y, +z, -z; 1 = typical), as Rebirth last gave it; and the
// typical: what the picture's shading shows (light from above and ahead).
constexpr std::array<float, 6> TYPICAL_CUBE{0.85f, 0.85f, 1.2f, 0.55f, 1.0f, 0.75f};
constexpr float TYPICAL_CUBE_MEAN = (0.85f + 0.85f + 1.2f + 0.55f + 1.0f + 0.75f) / 6;
constexpr float AMBIENT_DIRECTION = 0.6f;	// how much the cube follows where the light around comes from
std::vector<float> cockpit_ambient_samples;	// from Rebirth: direction (world), light, 6 floats each
// The cube in the cockpit's axes from the samples: each side's light, by how
// squarely it faces each axis; its shape (relative to its mean) blended into
// the typical one.
std::array<std::array<float, 3>, 6> ambient_cube(const M3 &eye_in_world, const dqvr_eye_view_t &view)
{
	std::array<std::array<float, 3>, 6> cube{};
	std::array<float, 6> weight{};
	const V3 r{view.rvec[0], view.rvec[1], view.rvec[2]}, u{view.uvec[0], view.uvec[1], view.uvec[2]}, f{view.fvec[0], view.fvec[1], view.fvec[2]};
	for (size_t i = 0; i + 6 <= cockpit_ambient_samples.size(); i += 6)
	{
		const float *s = &cockpit_ambient_samples[i];
		const V3 w{s[0], s[1], s[2]};
		const V3 d = r * dot(w, eye_in_world.r) + u * dot(w, eye_in_world.u) + f * dot(w, eye_in_world.f);	// in the cockpit's axes
		const float along[6] = {d.x, -d.x, d.y, -d.y, d.z, -d.z};
		for (int a = 0; a < 6; ++a)
		{
			const float k = along[a] > 0 ? along[a] * along[a] : 0;
			weight[a] += k;
			for (int c = 0; c < 3; ++c)
				cube[a][c] += k * s[3 + c];
		}
	}
	std::array<std::array<float, 3>, 6> out;
	float mean[3] = {};
	for (int a = 0; a < 6; ++a)
		for (int c = 0; c < 3; ++c)
		{
			cube[a][c] = weight[a] > 0 ? cube[a][c] / weight[a] : -1;
			mean[c] += std::max(cube[a][c], 0.0f) / 6;
		}
	for (int a = 0; a < 6; ++a)
		for (int c = 0; c < 3; ++c)
		{
			const float shape = cube[a][c] >= 0 && mean[c] > 0.01f ? cube[a][c] / mean[c] : 1;
			out[a][c] = TYPICAL_CUBE[a] + (TYPICAL_CUBE_MEAN * shape - TYPICAL_CUBE[a]) * AMBIENT_DIRECTION;
		}
	return out;
}
// This eye's dynamic lights, as Rebirth listed them for its world (8 floats
// each, in the eye's space; see dqvr_set_pixel_lights).
std::vector<float> cockpit_eye_lights;

// This eye's nearby dynamic lights (cockpit_eye_lights) in the cockpit's
// space: the strongest `most` (at most 8) at the cockpit, not the ship's own
// (at its middle); 4 floats each: place (metres), reach (units); colour
// relative to the typical light, and 2 for a dim one (falls off with a
// quarter of the distance squared). How many. (Build 107: shared with the model's
// hull, its metal lit by them.)
int near_cockpit_lights(const dqvr_eye_view_t &view, const V3 &eye_pos, const int most, float pos[32], float colour[32])
{
	const float upm = dqvr_settings()->units_per_meter;
	struct Light
	{
		V3 p;
		float reach, r, g, b, dim, strength;
	};
	static std::vector<Light> near;
	near.clear();
	const V3 r{view.rvec[0], view.rvec[1], view.rvec[2]}, u{view.uvec[0], view.uvec[1], view.uvec[2]}, f{view.fvec[0], view.fvec[1], view.fvec[2]};
	for (size_t i = 0; i + 8 <= cockpit_eye_lights.size(); i += 8)
	{
		const float *l = &cockpit_eye_lights[i];
		const V3 p = eye_pos + (r * l[0] + u * l[1] + f * -l[2]) * (1 / upm);
		const float d = std::sqrt(dot(p, p)) * upm;
		if (d < 0.6f * upm)
			continue;
		// Its flags, as dqgl's shader reads them: +8 a coloured light that
		// tints the level's (the keyed doors': build 84), what is left then
		// how much; +4 the viewer's own (no highlight); +2 dim (falls off
		// as the square of the distance).
		float flags = l[7];
		const bool tints = flags > 7.5f;
		if (tints)
			flags -= 8.0f;
		if (flags > 3.5f)
			flags -= 4.0f;
		const bool dim = flags > 1.5f;
		const float tint = tints ? (dim ? flags - 2.0f : flags) : 0.0f;
		const float falloff = dim ? d * d / 16 : d;
		// (Build 108) A door's light counts five times over to be among the
		// hull's few: it colours the light around, which shows far more than
		// its own light does (playtest: the red door "does not cause any color
		// response on the ship nose").
		const float strength = (l[4] + l[5] + l[6]) / std::max(falloff, 4.0f) * (tints ? 5.0f : 1.0f);
		if ((dim ? d * d / 16 : d) >= l[3] || strength < 0.005f)
			continue;
		near.push_back({p, l[3], l[4], l[5], l[6], tints ? 8.0f + std::min(tint, 0.99f) : dim ? 2.0f : 0.0f, strength});
	}
	std::sort(near.begin(), near.end(), [](const Light &a, const Light &b) { return a.strength > b.strength; });
	const int count = static_cast<int>(std::min<size_t>(near.size(), static_cast<size_t>(std::clamp(most, 0, 8))));
	std::fill(pos, pos + 32, 0.0f);
	std::fill(colour, colour + 32, 0.0f);
	for (int i = 0; i < count; ++i)
	{
		const Light &l = near[static_cast<size_t>(i)];
		pos[i * 4] = l.p.x;
		pos[i * 4 + 1] = l.p.y;
		pos[i * 4 + 2] = l.p.z;
		pos[i * 4 + 3] = l.reach;
		// Relative to the typical light, as everything in the cockpit.
		colour[i * 4] = l.r / TYPICAL_LIGHT;
		colour[i * 4 + 1] = l.g / TYPICAL_LIGHT;
		colour[i * 4 + 2] = l.b / TYPICAL_LIGHT;
		colour[i * 4 + 3] = l.dim;	// (0, 2 dim, or 8 + how much it tints: build 108)
	}
	return count;
}
