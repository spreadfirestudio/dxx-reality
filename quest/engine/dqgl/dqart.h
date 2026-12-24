// Descent Quest: Descent's 2D art (menus, title screens, briefings, fonts)
// enlarged for the panel the menus are shown on in VR (build 72).
//
// The menus are drawn at twice the virtual screen's size and shown on a
// panel about 1300 pixels of the display across: a 640x480 picture is
// magnified about 2x there and the menus' glyphs (Rebirth's hires fonts) over
// 3x. Magnified with plain filtering, glyphs are soft blocks and pictures
// blur; magnified pixel by pixel they are blocks. Instead, when uploaded:
//   - glyph sheets (fonts): their outlines rebuilt smooth and crisp: the
//     opacity enlarged smoothly (Catmull-Rom) and sharpened round its middle,
//     so a glyph's edge is about a pixel wide whatever the enlargement and
//     its diagonals and curves are smooth lines rather than steps; the colour
//     enlarged smoothly under it, carried out past the outline so that edges
//     don't darken;
//   - pictures: enlarged smoothly and sharpened gently (an unsharp mask over
//     about a source pixel), so they keep their detail without blocks,
//     haloes or a painted look; and (build 102) given a gentle relief: their
//     brightness read as height, lit from the upper left, at their edges only
//     (frames, bevels, panel lines), so the screens look less flat.
// Self-contained (no GL): tools/arttest runs it on the game's own files on
// the developer's machine, where they stay.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dqart {

// Glyphs: the outline's width after sharpening, in enlarged pixels.
constexpr float GLYPH_EDGE = 1.4f;
// Pictures: how strongly, and over how many source pixels, they are sharpened.
constexpr float PICTURE_AMOUNT = 0.55f, PICTURE_RADIUS = 0.9f;
// Pictures' relief (build 102; playtest: "the screens look flat, can you add
// some gentle relief especially around obviously 3D elements like
// borders/frames - but do it tastefully"): brightness, blurred over
// RELIEF_RADIUS source pixels, as height; its slope towards the upper left
// (per source pixel) times RELIEF_AMOUNT lightens or darkens by at most
// RELIEF_MOST, only where the slope is an edge's (RELIEF_EDGE: from the
// first to the second, none to all), so smooth shading and flat colour stay
// as they are. A step of half the brightness: about 10% lighter on its lit
// side, darker on the other.
// Build 103 (playtest: "add a bit more 3d relief ... i could not see it much
// if at all"): the height from the brightest channel, not brightness (the
// title's red letters barely rose: red counts 0.3 in brightness), twice
// and a half as steep, up to 25% lighter or darker, from gentler edges, and
// a little light added on the lit side (RELIEF_LIGHT: dark pictures, as the
// title's rock, showed none of a change in proportion).
// Build 105 (playtest: "the 3d relief on some letters is not the same, so it
// almost looks like some letters pop out more than others ... same
// lettering should all look to be on the same plane"): what is brighter
// than RELIEF_KNEE (lettering, bright all over but shaded within: the
// title's red, the gold words) is one plane, RELIEF_PLATEAU above it, its
// own shading no longer read as height (smoothly over RELIEF_KNEE_SOFT
// either side); what is darker (the rock, shadows) keeps its relief from
// its brightness as before. The plateau's edge is as steep as a bright
// letter's on the dark was (build 103's look).
constexpr float RELIEF_RADIUS = 1.2f, RELIEF_AMOUNT = 2.5f, RELIEF_MOST = 0.25f, RELIEF_LIGHT = 0.05f;
constexpr float RELIEF_EDGE[2] = {0.008f, 0.035f};
constexpr float RELIEF_KNEE = 0.34f, RELIEF_KNEE_SOFT = 0.06f, RELIEF_PLATEAU = 0.6f;
// Build 108 (playtest: in "a Parallax Software game", "in the word game ...
// the 'a' is flatter than the rest"): the "a" is the brightest letter
// (red near full) and its lit edges clipped, so only its shadowed side
// showed. Light past full spills into the other channels, this much of it.
constexpr float RELIEF_SPILL = 1.0f;
// Build 110 (playtest, again: "I feel like the depth of some of the lettering
// is still off but it is most noticeable on this particular screen, in the
// word 'game', the letter 'a' looks much flatter than the rest"): measured on
// the picture, the "a"'s rims are as lit and as shaded as the others' (in
// lightness), but its face is one flat red, the brightest (the logo's
// spotlight is on it: 238 to 255, the "g" 180), where the others' faces carry
// the art's own shading. Now lettering's faces are gently rounded (a pillow):
// the plateau's outline, blurred over PILLOW_RADIUS source pixels, a second,
// broad height inside it, sloping PILLOW_AMOUNT as steeply as the relief, so
// each stroke is a little lighter along its upper left and darker along its
// lower right, the "a" too. (Tried and not kept: drawing bright lettering
// less bright, to leave its highlights room: it dulled the art's own gloss
// on "Parallax Software".) Worked out at the picture's own size (broad: no
// detail lost; an eighth of the cost at the enlarged size).
constexpr float PILLOW_RADIUS = 3.0f, PILLOW_AMOUNT = 1.2f;

inline float cubic_weight(float x)	// Catmull-Rom
{
	x = std::fabs(x);
	if (x < 1)
		return 1.5f * x * x * x - 2.5f * x * x + 1;
	if (x < 2)
		return -0.5f * x * x * x + 2.5f * x * x - 4 * x + 2;
	return 0;
}

// Enlarge an image (n floats a texel) f times with Catmull-Rom, its edges
// carried on (2D art doesn't repeat).
inline std::vector<float> enlarge(const std::vector<float> &src, int w, int h, int n, int f)
{
	const int bw = w * f, bh = h * f;
	std::vector<float> across(static_cast<size_t>(bw) * h * n), out(static_cast<size_t>(bw) * bh * n);
	// The weights for each of the f phases, shared by every line.
	std::vector<float> weights(static_cast<size_t>(f) * 4);
	std::vector<int> base(f);
	for (int p = 0; p < f; ++p)
	{
		const float at = (p + 0.5f) / f - 0.5f;
		const int i0 = static_cast<int>(std::floor(at));
		base[p] = i0;
		for (int k = -1; k <= 2; ++k)
			weights[static_cast<size_t>(p) * 4 + k + 1] = cubic_weight(at - i0 - k);
	}
	for (int pass = 0; pass < 2; ++pass)
	{
		const int len = pass == 0 ? w : h, lines = pass == 0 ? h : bw;
		const std::vector<float> &from = pass == 0 ? src : across;
		std::vector<float> &to = pass == 0 ? across : out;
		const int from_stride = pass == 0 ? w : bw;
		for (int line = 0; line < lines; ++line)
			for (int i = 0; i < len * f; ++i)
			{
				const int cell = i / f, p = i % f;
				const size_t o = pass == 0 ? (static_cast<size_t>(line) * bw + i) : (static_cast<size_t>(i) * bw + line);
				for (int c = 0; c < n; ++c)
				{
					float v = 0;
					for (int k = -1; k <= 2; ++k)
					{
						const int j = std::clamp(cell + base[p] + k, 0, len - 1);
						const size_t idx = pass == 0 ? (static_cast<size_t>(line) * from_stride + j) : (static_cast<size_t>(j) * from_stride + line);
						v += from[idx * n + c] * weights[static_cast<size_t>(p) * 4 + k + 1];
					}
					to[o * n + c] = v;
				}
			}
	}
	return out;
}

// Clear texels take the colour of the opaque ones beside them, outwards, so
// that filtering at an outline doesn't pull in the clear texels' colour
// (black: a dark fringe).
inline void spread_colour(std::vector<float> &rgb, const std::vector<float> &alpha, int w, int h)
{
	std::vector<unsigned char> known(static_cast<size_t>(w) * h);
	for (size_t i = 0; i < known.size(); ++i)
		known[i] = alpha[i] > 0;
	for (int pass = 0; pass < 8; ++pass)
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
}

inline unsigned char to_byte(float v)
{
	return static_cast<unsigned char>(std::clamp(v * 255 + 0.5f, 0.0f, 255.0f));
}

inline void split(const unsigned char *rgba, size_t n, std::vector<float> &rgb, std::vector<float> &alpha)
{
	rgb.resize(n * 3);
	alpha.resize(n);
	for (size_t i = 0; i < n; ++i)
	{
		for (int c = 0; c < 3; ++c)
			rgb[i * 3 + c] = rgba[i * 4 + c] / 255.0f;
		alpha[i] = rgba[i * 4 + 3] / 255.0f;
	}
}

// A sheet of glyphs (a font), f times larger.
inline std::vector<unsigned char> enlarge_glyphs(const unsigned char *rgba, int w, int h, int f)
{
	const size_t n = static_cast<size_t>(w) * h;
	std::vector<float> rgb, alpha;
	split(rgba, n, rgb, alpha);
	spread_colour(rgb, alpha, w, h);
	const auto big = enlarge(rgb, w, h, 3, f), big_alpha = enlarge(alpha, w, h, 1, f);
	// Catmull-Rom takes an outline from clear to opaque over about one source
	// texel (f pixels; its slope at the middle about 1.25 a texel): steepen
	// it so that it takes GLYPH_EDGE pixels.
	const float steep = std::max(1.0f, f / (1.25f * GLYPH_EDGE));
	const size_t bn = static_cast<size_t>(w) * f * h * f;
	std::vector<unsigned char> out(bn * 4);
	for (size_t i = 0; i < bn; ++i)
	{
		for (int c = 0; c < 3; ++c)
			out[i * 4 + c] = to_byte(big[i * 3 + c]);
		out[i * 4 + 3] = to_byte((big_alpha[i] - 0.5f) * steep + 0.5f);
	}
	return out;
}

// Blur along one axis (a Gaussian of sigma texels), edges carried on.
inline std::vector<float> blur(const std::vector<float> &src, int w, int h, int n, float sigma)
{
	const int r = std::max(1, static_cast<int>(std::ceil(2.5f * sigma)));
	std::vector<float> k(2 * r + 1);
	float sum = 0;
	for (int i = -r; i <= r; ++i)
		sum += k[i + r] = std::exp(-0.5f * i * i / (sigma * sigma));
	for (auto &v : k)
		v /= sum;
	std::vector<float> across(src.size()), out(src.size());
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			for (int c = 0; c < n; ++c)
			{
				float v = 0;
				for (int i = -r; i <= r; ++i)
					v += k[i + r] * src[(static_cast<size_t>(y) * w + std::clamp(x + i, 0, w - 1)) * n + c];
				across[(static_cast<size_t>(y) * w + x) * n + c] = v;
			}
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			for (int c = 0; c < n; ++c)
			{
				float v = 0;
				for (int i = -r; i <= r; ++i)
					v += k[i + r] * across[(static_cast<size_t>(std::clamp(y + i, 0, h - 1)) * w + x) * n + c];
				out[(static_cast<size_t>(y) * w + x) * n + c] = v;
			}
	return out;
}

// A picture (a background, a title screen), f times larger.
inline std::vector<unsigned char> enlarge_picture(const unsigned char *rgba, int w, int h, int f)
{
	const size_t n = static_cast<size_t>(w) * h;
	std::vector<float> rgb, alpha;
	split(rgba, n, rgb, alpha);
	bool see_through = false;
	for (float a : alpha)
		see_through = see_through || a < 1;
	if (see_through)
		spread_colour(rgb, alpha, w, h);
	const int bw = w * f, bh = h * f;
	auto big = enlarge(rgb, w, h, 3, f);
	for (auto &v : big)
		v = std::clamp(v, 0.0f, 1.0f);
	const auto soft = blur(big, bw, bh, 3, PICTURE_RADIUS * f);
	const auto big_alpha = see_through ? enlarge(alpha, w, h, 1, f) : std::vector<float>();
	// The relief's height: the brightest channel, blurred (build 102: brightness).
	// (build 110) The pillow's slopes (per source pixel, across and down), at
	// the picture's own size.
	std::vector<float> pillow_x, pillow_y;
	if (PILLOW_AMOUNT > 0)
	{
		std::vector<float> p(n);
		for (size_t i = 0; i < n; ++i)
		{
			const float v = std::max({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]});
			const float t = std::clamp((v - (RELIEF_KNEE - RELIEF_KNEE_SOFT)) / (2 * RELIEF_KNEE_SOFT), 0.0f, 1.0f);
			p[i] = t * t * (3 - 2 * t);
		}
		p = blur(p, w, h, 1, PILLOW_RADIUS);
		pillow_x.resize(n);
		pillow_y.resize(n);
		const auto at = [&](int px, int py) { return p[static_cast<size_t>(std::clamp(py, 0, h - 1)) * w + std::clamp(px, 0, w - 1)]; };
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				pillow_x[static_cast<size_t>(y) * w + x] = (at(x + 1, y) - at(x - 1, y)) * 0.5f;
				pillow_y[static_cast<size_t>(y) * w + x] = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
			}
	}
	std::vector<float> height(static_cast<size_t>(bw) * bh), plateau(height.size());
	for (size_t i = 0; i < height.size(); ++i)
	{
		const float v = std::max({big[i * 3], big[i * 3 + 1], big[i * 3 + 2]});
		const float t = std::clamp((v - (RELIEF_KNEE - RELIEF_KNEE_SOFT)) / (2 * RELIEF_KNEE_SOFT), 0.0f, 1.0f);
		plateau[i] = t * t * (3 - 2 * t);
		height[i] = std::min(v, RELIEF_KNEE) + plateau[i] * RELIEF_PLATEAU;	// (build 105) one plane above the knee
	}
	height = blur(height, bw, bh, 1, RELIEF_RADIUS * f);
	const float steep = std::max(1.0f, f / (1.25f * GLYPH_EDGE));
	std::vector<unsigned char> out(static_cast<size_t>(bw) * bh * 4);
	for (size_t i = 0; i < static_cast<size_t>(bw) * bh; ++i)
	{
		// The slope, per source pixel (central differences, edges carried on),
		// and the light from the upper left: rising towards the lower right
		// is lit.
		const int x = static_cast<int>(i % bw), y = static_cast<int>(i / bw);
		const auto at = [&](int px, int py) { return height[static_cast<size_t>(std::clamp(py, 0, bh - 1)) * bw + std::clamp(px, 0, bw - 1)]; };
		const float gx = (at(x + 1, y) - at(x - 1, y)) * 0.5f * f, gy = (at(x, y + 1) - at(x, y - 1)) * 0.5f * f;
		const float edge = std::clamp((std::sqrt(gx * gx + gy * gy) - RELIEF_EDGE[0]) / (RELIEF_EDGE[1] - RELIEF_EDGE[0]), 0.0f, 1.0f);
		float slope = RELIEF_AMOUNT * (gx + gy) * edge;
		if (!pillow_x.empty() && plateau[i] > 0)
		{
			// (build 110) The pillow's slope (from the source's size,
			// bilinearly), inside the lettering only.
			const float sx = std::clamp((x + 0.5f) / f - 0.5f, 0.0f, w - 1.0f), sy = std::clamp((y + 0.5f) / f - 0.5f, 0.0f, h - 1.0f);
			const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
			const float fx = sx - x0, fy = sy - y0;
			const auto bil = [&](const std::vector<float> &g) {
				const auto a = [&](int px, int py) { return g[static_cast<size_t>(py) * w + px]; };
				return (a(x0, y0) * (1 - fx) + a(x1, y0) * fx) * (1 - fy) + (a(x0, y1) * (1 - fx) + a(x1, y1) * fx) * fy;
			};
			slope += PILLOW_AMOUNT * plateau[i] * (bil(pillow_x) + bil(pillow_y));
		}
		slope = std::clamp(slope, -RELIEF_MOST, RELIEF_MOST);
		const float lit = 1 + slope, added = RELIEF_LIGHT * std::max(slope, 0.0f) / RELIEF_MOST;
		float v[3], unlit = 0;
		for (int c = 0; c < 3; ++c)
		{
			const float u = big[i * 3 + c] + PICTURE_AMOUNT * (big[i * 3 + c] - soft[i * 3 + c]);
			unlit = std::max(unlit, u);
			v[c] = u * lit + added;
		}
		// (build 108) A lit edge on a colour near full (the splash's bright
		// red "a") would clip and show no highlight: what the light takes
		// past full is carried to the other channels, so it lightens towards
		// white instead (sharpening's own overshoot is left as it was).
		const float over = std::max({v[0], v[1], v[2]}) - std::max(1.0f, unlit);
		for (int c = 0; c < 3; ++c)
			out[i * 4 + c] = to_byte(v[c] + (over > 0 ? RELIEF_SPILL * over : 0));
		// Cut-outs keep a crisp, smooth outline, as glyphs do.
		out[i * 4 + 3] = see_through ? to_byte((big_alpha[i] - 0.5f) * steep + 0.5f) : 255;
	}
	return out;
}

}
