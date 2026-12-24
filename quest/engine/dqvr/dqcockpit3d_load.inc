// Descent Quest: the modelled Pyro-GX cockpit, the part that needs no GL: reading
// the model (a little JSON, PNG pictures, the glTF binary) and what is made
// from the player's picture (the modeller's finish_preview.py, ported). Included by
// dqcockpit3d.inc (and by tools/hosttest/cockpit3d_load.cpp, which runs it on the
// model on the developer's machine).

constexpr float E_SEAT[3] = {0.0f, 0.025f, -0.075f};	// the picture's eye point, in the seat's space
constexpr float DEFAULT_DASHBOARD = 0.68f;	// the dashboard distance the model was made for
constexpr float GAME_UNITS_PER_METRE = 3.6f;	// the ship's size in the model

// --- A little JSON -------------------------------------------------------------

struct Json
{
	enum Kind : unsigned char { NUL, BOOLEAN, NUMBER, STRING, ARRAY, OBJECT } kind = NUL;
	double number = 0;
	std::string text;
	std::vector<Json> items;	// an array's values, or an object's
	std::vector<std::string> keys;	// an object's keys
	static const Json &none()
	{
		static const Json n;
		return n;
	}
	const Json &operator[](const char *key) const
	{
		if (kind == OBJECT)
			for (size_t i = 0; i < keys.size(); ++i)
				if (keys[i] == key)
					return items[i];
		return none();
	}
	const Json &operator[](size_t i) const
	{
		return kind == ARRAY && i < items.size() ? items[i] : none();
	}
	size_t size() const { return kind == ARRAY ? items.size() : 0; }
	bool exists() const { return kind != NUL; }
	int integer(int fallback = -1) const { return kind == NUMBER ? static_cast<int>(number) : fallback; }
	float real(float fallback = 0) const { return kind == NUMBER ? static_cast<float>(number) : fallback; }
	bool boolean() const { return kind == BOOLEAN && number != 0; }
};

struct JsonReader
{
	const char *p, *end;
	int depth = 0;
	void space()
	{
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
			++p;
	}
	bool expect(char c)
	{
		space();
		if (p < end && *p == c)
		{
			++p;
			return true;
		}
		return false;
	}
	bool string(std::string &out)
	{
		if (!expect('"'))
			return false;
		while (p < end && *p != '"')
		{
			if (*p == '\\')
			{
				if (++p >= end)
					return false;
				switch (*p)
				{
					case 'n': out += '\n'; break;
					case 't': out += '\t'; break;
					case 'r': out += '\r'; break;
					case 'b': out += '\b'; break;
					case 'f': out += '\f'; break;
					case 'u':
					{
						if (end - p < 5)
							return false;
						const unsigned code = static_cast<unsigned>(std::strtoul(std::string(p + 1, p + 5).c_str(), nullptr, 16));
						if (code < 0x80)
							out += static_cast<char>(code);
						else if (code < 0x800)
						{
							out += static_cast<char>(0xc0 | (code >> 6));
							out += static_cast<char>(0x80 | (code & 0x3f));
						}
						else
						{
							out += static_cast<char>(0xe0 | (code >> 12));
							out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
							out += static_cast<char>(0x80 | (code & 0x3f));
						}
						p += 4;
						break;
					}
					default: out += *p; break;
				}
				++p;
			}
			else
				out += *p++;
		}
		if (p >= end)
			return false;
		++p;
		return true;
	}
	bool value(Json &out)
	{
		if (++depth > 64)
			return false;
		space();
		if (p >= end)
			return false;
		bool ok = true;
		if (*p == '{')
		{
			++p;
			out.kind = Json::OBJECT;
			if (!expect('}'))
				for (;;)
				{
					std::string key;
					out.items.emplace_back();
					if (!string(key) || !expect(':') || !value(out.items.back()))
					{
						ok = false;
						break;
					}
					out.keys.push_back(std::move(key));
					if (expect(','))
						continue;
					ok = expect('}');
					break;
				}
		}
		else if (*p == '[')
		{
			++p;
			out.kind = Json::ARRAY;
			if (!expect(']'))
				for (;;)
				{
					out.items.emplace_back();
					if (!value(out.items.back()))
					{
						ok = false;
						break;
					}
					if (expect(','))
						continue;
					ok = expect(']');
					break;
				}
		}
		else if (*p == '"')
		{
			out.kind = Json::STRING;
			ok = string(out.text);
		}
		else if (end - p >= 4 && !std::strncmp(p, "true", 4))
		{
			out.kind = Json::BOOLEAN;
			out.number = 1;
			p += 4;
		}
		else if (end - p >= 5 && !std::strncmp(p, "false", 5))
		{
			out.kind = Json::BOOLEAN;
			p += 5;
		}
		else if (end - p >= 4 && !std::strncmp(p, "null", 4))
			p += 4;
		else
		{
			const char *start = p;
			while (p < end && (std::strchr("+-.eE", *p) || (*p >= '0' && *p <= '9')))
				++p;
			if (p == start)
				return false;
			out.kind = Json::NUMBER;
			out.number = std::strtod(std::string(start, p).c_str(), nullptr);
		}
		--depth;
		return ok;
	}
};

// --- PNG pictures (8 bits a channel, not interlaced) --------------------------

struct Picture
{
	int width = 0, height = 0;
	std::vector<unsigned char> rgba;	// rows from the top
};

bool decode_png(const unsigned char *data, size_t size, Picture &out)
{
	static constexpr unsigned char SIGNATURE[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	if (size < 8 || std::memcmp(data, SIGNATURE, 8))
		return false;
	const auto be32 = [](const unsigned char *b) {
		return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) | (static_cast<uint32_t>(b[2]) << 8) | b[3];
	};
	int width = 0, height = 0, depth = 0, colour = -1, interlace = 0;
	std::vector<unsigned char> compressed, palette;
	for (size_t at = 8; at + 12 <= size;)
	{
		const uint32_t length = be32(data + at);
		if (length > size - at - 12)
			return false;
		const unsigned char *type = data + at + 4, *chunk = data + at + 8;
		if (!std::memcmp(type, "IHDR", 4) && length >= 13)
		{
			width = static_cast<int>(be32(chunk));
			height = static_cast<int>(be32(chunk + 4));
			depth = chunk[8];
			colour = chunk[9];
			interlace = chunk[12];
		}
		else if (!std::memcmp(type, "PLTE", 4))
			palette.assign(chunk, chunk + length);
		else if (!std::memcmp(type, "IDAT", 4))
			compressed.insert(compressed.end(), chunk, chunk + length);
		else if (!std::memcmp(type, "IEND", 4))
			break;
		at += 12 + length;
	}
	int channels = 0;
	switch (colour)
	{
		case 0: channels = 1; break;	// grey
		case 2: channels = 3; break;	// RGB
		case 3: channels = 1; break;	// palette
		case 4: channels = 2; break;	// grey, alpha
		case 6: channels = 4; break;	// RGBA
		default: return false;
	}
	if (depth != 8 || interlace || width <= 0 || height <= 0 || width > 8192 || height > 8192)
		return false;
	const size_t stride = static_cast<size_t>(width) * channels;
	std::vector<unsigned char> raw((stride + 1) * height);
	uLongf raw_size = static_cast<uLongf>(raw.size());
	if (uncompress(raw.data(), &raw_size, compressed.data(), static_cast<uLong>(compressed.size())) != Z_OK || raw_size != raw.size())
		return false;
	std::vector<unsigned char> pixels(stride * height);
	for (int y = 0; y < height; ++y)
	{
		const unsigned char filter = raw[y * (stride + 1)];
		const unsigned char *in = &raw[y * (stride + 1) + 1];
		unsigned char *row = &pixels[y * stride];
		const unsigned char *up = y ? &pixels[(y - 1) * stride] : nullptr;
		for (size_t i = 0; i < stride; ++i)
		{
			const int a = i >= static_cast<size_t>(channels) ? row[i - channels] : 0;
			const int b = up ? up[i] : 0;
			const int c = up && i >= static_cast<size_t>(channels) ? up[i - channels] : 0;
			int v = in[i];
			switch (filter)
			{
				case 0: break;
				case 1: v += a; break;
				case 2: v += b; break;
				case 3: v += (a + b) / 2; break;
				case 4:
				{
					const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
					v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
					break;
				}
				default: return false;
			}
			row[i] = static_cast<unsigned char>(v);
		}
	}
	out.width = width;
	out.height = height;
	out.rgba.resize(static_cast<size_t>(width) * height * 4);
	for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n; ++i)
	{
		unsigned char *o = &out.rgba[i * 4];
		const unsigned char *s = &pixels[i * channels];
		switch (colour)
		{
			case 0: o[0] = o[1] = o[2] = s[0]; o[3] = 255; break;
			case 2: o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255; break;
			case 3:
				for (int k = 0; k < 3; ++k)
					o[k] = static_cast<size_t>(s[0]) * 3 + k < palette.size() ? palette[s[0] * 3 + k] : 0;
				o[3] = 255;
				break;
			case 4: o[0] = o[1] = o[2] = s[0]; o[3] = s[1]; break;
			default: std::memcpy(o, s, 4); break;
		}
	}
	return true;
}

// --- The model ----------------------------------------------------------------

enum Mode : int
{
	MODE_FLAT = 0,	// a plain colour, lit
	MODE_ART = 1,	// the picture, projected from E
	MODE_ART_MAPPED = 2,	// the picture, by the faces' own coordinates
	MODE_TRIM = 3,	// the fitted trim atlas, as the picture is lit (the modeller: "the same unlit response")
	MODE_ATLAS = 4,	// an atlas, lit (hardware, cabin)
	MODE_GLASS = 5,
	MODE_HULL = 6,	// a ship texture, lit by the light outside
	MODE_HULL_FLAT = 7,	// a plain colour outside
	MODE_LOCK = 8,	// the LOCK face: the trim atlas, its letters lit as the game's LOCK
};

enum Texture : int
{
	TEX_NONE = -1,
	TEX_TRIM = 0,	// the model's trim atlas, fitted to the picture
	TEX_CABIN = 1,
	TEX_AIRFRAME = 2,	// (v25) the outside's airframe metal, embedded in the model
	TEX_GLASS_REAR = 3,	// (v25) not a texture: marks the rear window's glass (drawn darker, build 100)
	// 100 + n: the ship's texture n
};
constexpr int SHIP_TEXTURE = 100;

// A vertex's floats: position (3), normal (3), texture coordinates (2), and
// from v20 the cabin's shading (COLOR_0's red: a linear gain, 1 where a
// model has none).
constexpr int VERTEX_FLOATS = 9;

struct Batch
{
	int mode = MODE_FLAT;
	int texture = TEX_NONE;
	std::array<float, 3> colour{0.5f, 0.5f, 0.5f};	// MODE_FLAT, MODE_HULL_FLAT, and the hull's until its texture comes
	bool outside = false;
	std::vector<float> data;	// VERTEX_FLOATS a vertex: position (seat's space, metres), normal, texture coordinates, shading
	GLuint buffer = 0;
	GLsizei vertices = 0;
};

struct Model
{
	std::string file;	// what was loaded (or tried)
	bool tried = false, loaded = false;
	std::vector<Batch> batches;	// opaque first, the glass last
	Picture trim_template, cabin;
	Picture airframe;	// (v25, build 100) M_Atlas_Airframe's picture: the hull's and the wing roots' metal
	size_t triangles = 0;
	// Shaded (v20 on: its vertices carry the cabin's shading, COLOR_0): its
	// fitting is v20's (a softer joint at the castings' front, the side
	// walls' ledge and dark shoulder), the older models' as they were.
	bool shaded = false;
	// The front shoulders' finish (v21 on: its wing roots carry the ship's
	// tex1 as well as tex5, the mark of revision 21; from v25, whose wing
	// roots have their own metal, its revision says): its trim fitting adds
	// v21's step, the sill ends and the front sockets' shoulders taking the
	// grain and palette of the upper wall beside them; older models as they
	// were.
	bool corner_finish = false;
	// Its revision, from its file's name ("...-v24.glb"; none: the newest
	// fitting): v24's trim fitting changed with its geometry (its equipment
	// cheek takes the side strips' first 100 columns from the picture's own
	// columns; build 99), so older models keep theirs.
	int revision = 0;
	// How far ahead of the ship's centre its nose (EXT_NoseLip) reaches,
	// metres (build 86: the player's own shots hidden until past it).
	float nose = 0;
	// (Build 113) The LOCK face's place in its atlas (u0, v0, u1, v1, from
	// its corners): its glass's edges (cockpit3d_fs's screen glass).
	float lock_uv[4] = {0, 0, 1, 1};
	// Where the invulnerability's sparks may run (build 96): points on the
	// ship's outside seen from the seat through the glass, each with its
	// surface's normal (the seat's space), found as the model loads
	// (find_spark_spots).
	std::vector<std::array<float, 6>> spots;
	// The invulnerability's force field (build 97, build_force_field): a
	// second skin a little off the ship, [0] round the canopy (its glass,
	// posts and frame: drawn as the inside is, scaled about the eye), [1]
	// round the outside (EXT_*); FIELD_FLOATS a vertex. And its sparkles,
	// DUST_FLOATS a point, [0] on the glass's skin, [1] on the outside's.
	std::array<std::vector<float>, 2> field, dust;
	std::array<GLuint, 2> field_buffer{}, dust_buffer{};
	std::array<GLsizei, 2> field_vertices{}, dust_points{};
	// GL, for the context they were made in.
	EGLContext context = EGL_NO_CONTEXT;
	GLuint trim_texture = 0, cabin_texture = 0, clean_texture = 0, airframe_texture = 0;
	// (v25, build 100) The rear window, in the seat's space: its middle and
	// its direction up the pane (for its glare's streaks).
	std::array<float, 3> rear_glass_centre{}, rear_glass_up{0, 1, 0};
	// The parts made from the player's picture (the trim, the bays cleaned).
	HudView art_view;
	int art_width = 0, art_height = 0;
	bool art_ready = false, art_uploaded = false;
	Picture trim_fitted, clean;	// clean: 320 x 200, its alpha how much replaces the live picture
};
Model model;

std::array<GLuint, 8> ship_textures{};	// from Rebirth (dqvr_set_ship_textures): the ship's GL textures
int ship_texture_count = 0;

// Where the cockpit models are looked for: the game's folder (where the
// installer puts them, beside descent.hog: build 79), then its cockpits/
// folder (build 78's place, which the game could not read on the test
// headset). Every *.glb is one, sorted by name (build 80: v11 and v14 side by
// side, the Testing menu choosing). model_search: what was found, for the log.
std::string model_search;
std::vector<std::string> model_files()
{
	std::vector<std::string> names, paths;
	model_search.clear();
	for (const char *sub : {"", "cockpits"})
	{
		std::string dir = data_path(sub);
		while (dir.size() > 1 && dir.back() == '/')
			dir.pop_back();
		DIR *d = opendir(dir.c_str());
		if (!d)
		{
			model_search += std::string(model_search.empty() ? "" : "; ") + dir + ": " + std::strerror(errno);
			continue;
		}
		int count = 0;
		while (const dirent *e = readdir(d))
		{
			const std::string name = e->d_name;
			if (name.size() <= 4)
				continue;
			std::string ext = name.substr(name.size() - 4);
			for (char &c : ext)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			if (ext != ".glb" || std::find(names.begin(), names.end(), name) != names.end())
				continue;
			++count;
			names.push_back(name);
			paths.push_back(dir + "/" + name);
		}
		closedir(d);
		model_search += std::string(model_search.empty() ? "" : "; ") + dir + ": " + std::to_string(count) + " .glb";
	}
	// By name: the paths in the names' order.
	std::vector<size_t> order(names.size());
	for (size_t i = 0; i < order.size(); ++i)
		order[i] = i;
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return names[a] < names[b]; });
	std::vector<std::string> sorted;
	for (const size_t i : order)
		sorted.push_back(paths[i]);
	return sorted;
}

// A model's name in the menu: "Pyro-GX v14" from a file named with a
// "v14" in it, else the file's name.
[[maybe_unused]] std::string model_label(const std::string &path)	// (build 122: for the tools; no menu names it)
{
	std::string name = path.substr(path.rfind('/') + 1);
	name = name.substr(0, name.size() - 4);
	for (size_t i = 0; i + 1 < name.size(); ++i)
		if ((name[i] == 'v' || name[i] == 'V') && std::isdigit(static_cast<unsigned char>(name[i + 1])) &&
			(i == 0 || !std::isalnum(static_cast<unsigned char>(name[i - 1]))))
		{
			size_t j = i + 1;
			while (j < name.size() && std::isdigit(static_cast<unsigned char>(name[j])))
				++j;
			return "Pyro-GX v" + name.substr(i + 1, j - i - 1);
		}
	return name;
}

// linear (glTF's material colours) to the picture's colours (gamma 2.2, as sRGB about)
float to_display(float linear)
{
	return std::pow(std::clamp(linear, 0.0f, 1.0f), 1 / 2.2f);
}

// Loads the model in this file (one of model_files()).
/* The invulnerability's sparks (build 96) run over the parts of the ship's
 * outside the pilot sees: points on it, picked at random by area (the same
 * every time: a fixed seed), kept if the line from the seat's eye point to
 * them crosses nothing but the glass (the cabin, the dashboard and the
 * ship's own parts hide the rest: most of its underside, the back). At most
 * SPOTS_WANTED, from at most SPOTS_TRIED; once, as the model loads. Every
 * line starts at the eye, so the hiding triangles are sorted by direction
 * from it (a grid of yaw and pitch, each triangle in the cells its corners
 * span and one around): a line tests only its own cell's. Near enough: a
 * triangle missed only lets a spark run where it isn't seen. */
void find_spark_spots()
{
	constexpr size_t SPOTS_WANTED = 256, SPOTS_TRIED = 2400;
	const auto started = std::chrono::steady_clock::now();
	struct Triangle
	{
		std::array<float, 3> a, ab, ac;
	};
	std::vector<Triangle> hiding;	// all but the glass
	struct Face
	{
		std::array<float, 3> a, ab, ac, normal;
		float area;
	};
	std::vector<Face> outside;
	double total = 0;
	for (const Batch &b : model.batches)
	{
		if (b.mode == MODE_GLASS)
			continue;
		for (size_t v = 0; v + 3 * VERTEX_FLOATS <= b.data.size(); v += 3 * VERTEX_FLOATS)
		{
			const float *p = &b.data[v];
			const std::array<float, 3> a{p[0], p[1], p[2]};
			const std::array<float, 3> ab{p[VERTEX_FLOATS] - a[0], p[VERTEX_FLOATS + 1] - a[1], p[VERTEX_FLOATS + 2] - a[2]};
			const std::array<float, 3> ac{p[2 * VERTEX_FLOATS] - a[0], p[2 * VERTEX_FLOATS + 1] - a[1], p[2 * VERTEX_FLOATS + 2] - a[2]};
			hiding.push_back({a, ab, ac});
			if (!b.outside)
				continue;
			const std::array<float, 3> c{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
			const float twice = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
			if (twice < 1e-8f)
				continue;
			// The vertices' own normal (the first's), facing as the surface is drawn.
			std::array<float, 3> n{p[3], p[4], p[5]};
			const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			if (nl < 1e-6f)
				n = {c[0] / twice, c[1] / twice, c[2] / twice};
			else
				n = {n[0] / nl, n[1] / nl, n[2] / nl};
			total += twice / 2;
			outside.push_back({a, ab, ac, n, static_cast<float>(total)});
		}
	}
	model.spots.clear();
	if (outside.empty())
		return;
	constexpr int YAW_CELLS = 96, PITCH_CELLS = 48;
	constexpr float PI = 3.14159265f;
	const auto cell_of = [](const float x, const float y, const float z, int &yaw, int &pitch) {
		const float l = std::max(std::sqrt(x * x + y * y + z * z), 1e-6f);
		yaw = std::clamp(static_cast<int>((std::atan2(x, z) + PI) / (2 * PI) * YAW_CELLS), 0, YAW_CELLS - 1);
		pitch = std::clamp(static_cast<int>((std::asin(std::clamp(y / l, -1.0f, 1.0f)) + PI / 2) / PI * PITCH_CELLS), 0, PITCH_CELLS - 1);
	};
	std::vector<std::vector<uint32_t>> cells(static_cast<size_t>(YAW_CELLS * PITCH_CELLS));
	for (size_t i = 0; i < hiding.size(); ++i)
	{
		const Triangle &t = hiding[i];
		int yaws[3], pitches[3];
		for (int k = 0; k < 3; ++k)
		{
			const std::array<float, 3> &d = k == 0 ? std::array<float, 3>{0, 0, 0} : k == 1 ? t.ab : t.ac;
			cell_of(t.a[0] + d[0] - E_SEAT[0], t.a[1] + d[1] - E_SEAT[1], t.a[2] + d[2] - E_SEAT[2], yaws[k], pitches[k]);
		}
		int y0 = std::min({yaws[0], yaws[1], yaws[2]}), y1 = std::max({yaws[0], yaws[1], yaws[2]});
		const int p0 = std::max(std::min({pitches[0], pitches[1], pitches[2]}) - 1, 0), p1 = std::min(std::max({pitches[0], pitches[1], pitches[2]}) + 1, PITCH_CELLS - 1);
		if (y1 - y0 > YAW_CELLS / 2 || p1 >= PITCH_CELLS - 2 || p0 <= 1)
			y0 = 0, y1 = YAW_CELLS - 1;	// across the back, or by a pole: every yaw
		else
			y0 -= 1, y1 += 1;
		for (int p = p0; p <= p1; ++p)
			for (int y = y0; y <= y1; ++y)
				cells[static_cast<size_t>(p * YAW_CELLS + (y + YAW_CELLS) % YAW_CELLS)].push_back(static_cast<uint32_t>(i));
	}
	std::mt19937 random(96);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	size_t tried = 0;
	for (; tried < SPOTS_TRIED && model.spots.size() < SPOTS_WANTED; ++tried)
	{
		const float pick = unit(random) * static_cast<float>(total);
		const auto f = std::lower_bound(outside.begin(), outside.end(), pick, [](const Face &x, float at) { return x.area < at; });
		const Face &face = f == outside.end() ? outside.back() : *f;
		float u = unit(random), w = unit(random);
		if (u + w > 1)
			u = 1 - u, w = 1 - w;
		const std::array<float, 3> q{face.a[0] + face.ab[0] * u + face.ac[0] * w, face.a[1] + face.ab[1] * u + face.ac[1] * w,
			face.a[2] + face.ab[2] * u + face.ac[2] * w};
		// From the eye point to just short of it (2 mm): anything in between?
		const std::array<float, 3> dir{q[0] - E_SEAT[0], q[1] - E_SEAT[1], q[2] - E_SEAT[2]};
		const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
		if (length < 0.05f)
			continue;
		const float reach = 1 - 0.002f / length;
		int yaw, pitch;
		cell_of(dir[0], dir[1], dir[2], yaw, pitch);
		bool hidden = false;
		for (const uint32_t i : cells[static_cast<size_t>(pitch * YAW_CELLS + yaw)])
		{
			const Triangle &t = hiding[i];
			// Moller and Trumbore's test, the ray E + dir * s, s in (0, reach).
			const std::array<float, 3> pv{dir[1] * t.ac[2] - dir[2] * t.ac[1], dir[2] * t.ac[0] - dir[0] * t.ac[2], dir[0] * t.ac[1] - dir[1] * t.ac[0]};
			const float det = t.ab[0] * pv[0] + t.ab[1] * pv[1] + t.ab[2] * pv[2];
			if (std::fabs(det) < 1e-10f)
				continue;
			const float inv = 1 / det;
			const std::array<float, 3> tv{E_SEAT[0] - t.a[0], E_SEAT[1] - t.a[1], E_SEAT[2] - t.a[2]};
			const float bu = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
			if (bu < 0 || bu > 1)
				continue;
			const std::array<float, 3> qv{tv[1] * t.ab[2] - tv[2] * t.ab[1], tv[2] * t.ab[0] - tv[0] * t.ab[2], tv[0] * t.ab[1] - tv[1] * t.ab[0]};
			const float bv = (dir[0] * qv[0] + dir[1] * qv[1] + dir[2] * qv[2]) * inv;
			if (bv < 0 || bu + bv > 1)
				continue;
			const float s = (t.ac[0] * qv[0] + t.ac[1] * qv[1] + t.ac[2] * qv[2]) * inv;
			if (s > 1e-4f && s < reach)
			{
				hidden = true;
				break;
			}
		}
		if (!hidden)
			model.spots.push_back({q[0], q[1], q[2], face.normal[0], face.normal[1], face.normal[2]});
	}
	session_log("cockpit: the force field's sparkles: %zu places on the ship's outside seen from the seat (of %zu tried; %.0f ms)", model.spots.size(), tried,
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
}

// --- The invulnerability's force field (build 97) ------------------------------
// Playtesting, after build 96's shimmer ("super super underwhelming"): "a
// translucent whitish/bluish/pulsating second skin like an energy force
// field that appears around the entire exterior surface of the ship but a
// tiny bit away from it ... (including the windows, struts etc.) ... like
// fairy dust with sparkles of different sizes sparkling around while the
// general force field glows and pulsates." The skin: the meshes it wraps,
// moved out along normals smoothed where their corners meet (welded within
// 2 mm, each face's normal by its area: a skin, not shards), FIELD_OFFSET
// off the outside, FIELD_OFFSET_CANOPY off the canopy (outward: away from
// the eye there; the outside's own normals). Its sparkles: DUST_GLASS on the
// glass's skin and DUST_OUTSIDE on the outside's where it is seen from the
// seat (find_spark_spots), each with a seed and a size; drawn as points
// (dqcockpit3d.inc, draw_force_field). Once, as the model loads.
constexpr int FIELD_FLOATS = 8;	// position (the seat's space, metres), smoothed normal, kind (0 hull, 1 glass, 2 frame), edge (build 100: 0 at an open edge, 1 from EDGE_FADE away)
/* Build 100, playtest: "one part can be made more seamless as there is a
 * strange discontinuity in the skin (on both sides)": at the foot of each
 * front post, where the nose lip (EXT_NoseLip, a shell of its own sitting
 * on the coaming) ends, its open edge, pushed out with the rest, stood up
 * as a flat tab. Now where the outside's skin has an open edge (one face,
 * nothing joined to it), it fades out over EDGE_FADE and is pushed out less
 * (EDGE_TUCK of its offset at the edge), so it ends softly rather than in an
 * edge. Not the canopy's: its posts' skins meet the glass's along open seams
 * (faded, the posts lost their glow), and its edge along the sill is one of
 * its looks liked in playtesting. */
constexpr float EDGE_FADE = 0.025f, EDGE_TUCK = 0.35f;
constexpr int DUST_FLOATS = 8;	// position, normal, seed 0..1, size (metres)
constexpr float FIELD_OFFSET = 0.045f, FIELD_OFFSET_CANOPY = 0.03f;
constexpr int DUST_GLASS = 420, DUST_OUTSIDE = 180;

// The triangles of the meshes the field wraps, as they are read (load_model):
// [0] the canopy's, [1] the outside's; FIELD_FLOATS a vertex, the normal
// still the vertex's own.
std::array<std::vector<float>, 2> field_source;
std::array<std::vector<uint16_t>, 2> field_source_node;	// (build 99) each vertex's node, for the inner faces' test

bool wrapped_by_field(const std::string &node)
{
	return node.compare(0, 4, "EXT_") == 0 || node == "CP_Glass" || node == "CP_Struts" || node == "CP_Canopy";
}

/* Which of the outside's faces look into their own part close by
 * (build 99): a line along the face's outward normal, INNER_REACH long, from
 * its middle or from halfway to any of its corners, that meets another face
 * of the same node (a bore's or a recess's other wall: v24's cannon bores are
 * 12 mm deep and lean forward, so one line from the middle could leave the
 * bore first). Its normal as build_force_field orients it (the vertices' own
 * normals). The faces sorted into a grid of INNER_CELL cubes, each line
 * testing those in the cells its box covers. */
std::vector<bool> inner_faces(const std::vector<float> &in, const std::vector<uint16_t> &node)
{
	constexpr float INNER_REACH = 0.10f, INNER_CELL = 0.08f;
	const size_t faces = in.size() / FIELD_FLOATS / 3;
	std::vector<bool> inner(faces, false);
	if (!faces || node.size() * FIELD_FLOATS != in.size())
		return inner;
	float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
	for (size_t v = 0; v < faces * 3; ++v)
		for (int c = 0; c < 3; ++c)
		{
			lo[c] = std::min(lo[c], in[v * FIELD_FLOATS + static_cast<size_t>(c)]);
			hi[c] = std::max(hi[c], in[v * FIELD_FLOATS + static_cast<size_t>(c)]);
		}
	int dims[3];
	for (int c = 0; c < 3; ++c)
		dims[c] = std::clamp(static_cast<int>((hi[c] - lo[c]) / INNER_CELL) + 1, 1, 256);
	const auto cell = [&](float p, int c) { return std::clamp(static_cast<int>((p - lo[c]) / INNER_CELL), 0, dims[c] - 1); };
	std::vector<std::vector<uint32_t>> cells(static_cast<size_t>(dims[0] * dims[1] * dims[2]));
	const auto at = [&](int x, int y, int z) -> std::vector<uint32_t> & { return cells[static_cast<size_t>((z * dims[1] + y) * dims[0] + x)]; };
	for (size_t f = 0; f < faces; ++f)
	{
		int a[3], b[3];
		for (int c = 0; c < 3; ++c)
		{
			float mn = 1e9f, mx = -1e9f;
			for (size_t k = 0; k < 3; ++k)
			{
				const float p = in[(f * 3 + k) * FIELD_FLOATS + static_cast<size_t>(c)];
				mn = std::min(mn, p);
				mx = std::max(mx, p);
			}
			a[c] = cell(mn, c);
			b[c] = cell(mx, c);
		}
		for (int z = a[2]; z <= b[2]; ++z)
			for (int y = a[1]; y <= b[1]; ++y)
				for (int x = a[0]; x <= b[0]; ++x)
					at(x, y, z).push_back(static_cast<uint32_t>(f));
	}
	std::vector<uint32_t> seen(faces, 0);
	uint32_t stamp = 0;
	for (size_t f = 0; f < faces; ++f)
	{
		const float *p0 = &in[f * 3 * FIELD_FLOATS], *p1 = p0 + FIELD_FLOATS, *p2 = p1 + FIELD_FLOATS;
		const std::array<float, 3> ab{p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, ac{p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
		std::array<float, 3> n{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
		const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (l < 1e-10f)
			continue;
		const float sign = n[0] * (p0[3] + p1[3] + p2[3]) + n[1] * (p0[4] + p1[4] + p2[4]) + n[2] * (p0[5] + p1[5] + p2[5]) < 0 ? -1.0f : 1.0f;
		for (float &c : n)
			c *= sign / l;
		const std::array<float, 3> middle{(p0[0] + p1[0] + p2[0]) / 3, (p0[1] + p1[1] + p2[1]) / 3, (p0[2] + p1[2] + p2[2]) / 3};
		const std::array<float, 3> d{n[0] * INNER_REACH, n[1] * INNER_REACH, n[2] * INNER_REACH};
		bool hit = false;
		for (int from = 0; from < 4 && !hit; ++from)
		{
		const float *corner = from == 1 ? p0 : from == 2 ? p1 : p2;
		std::array<float, 3> o;
		for (size_t c = 0; c < 3; ++c)
			o[c] = (from == 0 ? middle[c] : (middle[c] + corner[c]) / 2) + n[c] * 0.001f;
		int a[3], b[3];
		for (int c = 0; c < 3; ++c)
		{
			a[c] = cell(std::min(o[static_cast<size_t>(c)], o[static_cast<size_t>(c)] + d[static_cast<size_t>(c)]), c);
			b[c] = cell(std::max(o[static_cast<size_t>(c)], o[static_cast<size_t>(c)] + d[static_cast<size_t>(c)]), c);
		}
		++stamp;
		for (int z = a[2]; z <= b[2] && !hit; ++z)
			for (int y = a[1]; y <= b[1] && !hit; ++y)
				for (int x = a[0]; x <= b[0] && !hit; ++x)
					for (const uint32_t g : at(x, y, z))
					{
						if (g == f || seen[g] == stamp || node[g * 3] != node[f * 3])
							continue;
						seen[g] = stamp;
						const float *q0 = &in[g * 3 * FIELD_FLOATS], *q1 = q0 + FIELD_FLOATS, *q2 = q1 + FIELD_FLOATS;
						const std::array<float, 3> e1{q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2]}, e2{q2[0] - q0[0], q2[1] - q0[1], q2[2] - q0[2]};
						const std::array<float, 3> pv{d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
						const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
						if (std::fabs(det) < 1e-12f)
							continue;
						const float inv = 1 / det;
						const std::array<float, 3> tv{o[0] - q0[0], o[1] - q0[1], o[2] - q0[2]};
						const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
						if (u < 0 || u > 1)
							continue;
						const std::array<float, 3> qv{tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
						const float w = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
						if (w < 0 || u + w > 1)
							continue;
						const float s = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
						if (s > 0 && s < 1)
						{
							hit = true;
							break;
						}
					}
		}
		inner[f] = hit;
	}
	return inner;
}

/* The outside's triangles for the skin with its openings closed (build 99).
 * Playtest, on build 98 (v23): "the shield gets vortexed into the tips of the
 * cannons ... just have them go over the front of the cannon smoothly." A
 * bore's walls, pushed out along their normals, crossed it and pinched into a
 * point. So: the faces that look into their own part (inner_faces) left out;
 * then what they enclosed (a part of the outside no bigger than PIT_SIZE
 * whose every open edge was against one of them: a bore's floor) left out
 * too; and each opening left (a closed ring of edges against left-out faces,
 * no bigger than CAP_SIZE) capped flat, a fan from its middle facing the way
 * the faces round it do. The skin then passes over the muzzle like a lid.
 * Corners welded as build_force_field welds them (2 mm). */
std::vector<float> close_openings(const std::vector<float> &in, const std::vector<uint16_t> &node)
{
	constexpr float PIT_SIZE = 0.08f, CAP_SIZE = 0.12f;
	/* Build 101, playtest on v25: the shield over the back "looks patchy and
	 * some parts are not covered logically, such as part of the rear wing
	 * and the back shelf that the engines are attached to". The deck under
	 * v25's engines (the same part, EXT_Hull) looks up into them within
	 * INNER_REACH, as a bore's wall looks across it: it was left out. A bore
	 * is small: faces that look into their own part are left out only where
	 * they hang together in a patch no bigger than BORE_SIZE across (the
	 * cannons' bores: 5 cm). */
	constexpr float BORE_SIZE = 0.09f;
	std::vector<bool> inner = inner_faces(in, node);
	const size_t faces = inner.size();
	// The corners welded.
	std::unordered_map<int64_t, uint32_t> ids;
	ids.reserve(faces * 3);
	std::vector<uint32_t> id(faces * 3);
	std::vector<std::array<float, 3>> place;
	for (size_t v = 0; v < faces * 3; ++v)
	{
		const float *p = &in[v * FIELD_FLOATS];
		const auto q = [&](int c) { return static_cast<int64_t>(std::lround(p[c] / 0.002f)) & 0x1FFFFF; };
		const auto added = ids.emplace((q(0) << 42) | (q(1) << 21) | q(2), static_cast<uint32_t>(place.size()));
		if (added.second)
			place.push_back({p[0], p[1], p[2]});
		id[v] = added.first->second;
	}
	// (Build 101) Inner faces only in small patches (bores).
	size_t too_big = 0;
	{
		std::vector<uint32_t> up(faces);
		for (size_t f = 0; f < faces; ++f)
			up[f] = static_cast<uint32_t>(f);
		const auto root = [&](uint32_t f) {
			while (up[f] != f)
				f = up[f] = up[up[f]];
			return f;
		};
		std::unordered_map<uint64_t, uint32_t> first_on_edge;
		for (size_t f = 0; f < faces; ++f)
			if (inner[f])
				for (size_t k = 0; k < 3; ++k)
				{
					const uint32_t a = id[f * 3 + k], b = id[f * 3 + (k + 1) % 3];
					if (a == b)
						continue;
					const uint64_t e = a < b ? (static_cast<uint64_t>(a) << 32 | b) : (static_cast<uint64_t>(b) << 32 | a);
					const auto found = first_on_edge.emplace(e, static_cast<uint32_t>(f));
					if (!found.second)
						up[root(static_cast<uint32_t>(f))] = root(found.first->second);
				}
		std::unordered_map<uint32_t, std::array<float, 6>> box;
		for (size_t f = 0; f < faces; ++f)
			if (inner[f])
			{
				auto &b = box.emplace(root(static_cast<uint32_t>(f)), std::array<float, 6>{1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f}).first->second;
				for (size_t k = 0; k < 3; ++k)
					for (size_t c = 0; c < 3; ++c)
					{
						b[c] = std::min(b[c], in[(f * 3 + k) * FIELD_FLOATS + c]);
						b[3 + c] = std::max(b[3 + c], in[(f * 3 + k) * FIELD_FLOATS + c]);
					}
			}
		for (size_t f = 0; f < faces; ++f)
			if (inner[f])
			{
				const auto &b = box[root(static_cast<uint32_t>(f))];
				if (std::max({b[3] - b[0], b[4] - b[1], b[5] - b[2]}) > BORE_SIZE)
				{
					inner[f] = false;
					++too_big;
				}
			}
	}
	struct Edge
	{
		uint32_t kept_face = 0;
		uint16_t kept = 0, left = 0;
	};
	const auto edge_key = [](uint32_t a, uint32_t b) { return a < b ? (static_cast<uint64_t>(a) << 32) | b : (static_cast<uint64_t>(b) << 32) | a; };
	std::vector<uint32_t> parent(faces);
	const auto find = [&](uint32_t f) {
		while (parent[f] != f)
			f = parent[f] = parent[parent[f]];
		return f;
	};
	const auto count_edges = [&](std::unordered_map<uint64_t, Edge> &edges) {
		edges.clear();
		for (size_t f = 0; f < faces; ++f)
			parent[f] = static_cast<uint32_t>(f);
		for (size_t f = 0; f < faces; ++f)
			for (size_t k = 0; k < 3; ++k)
			{
				const uint32_t a = id[f * 3 + k], b = id[f * 3 + (k + 1) % 3];
				if (a == b)
					continue;
				Edge &e = edges[edge_key(a, b)];
				if (inner[f])
					++e.left;
				else
				{
					if (e.kept)
						parent[find(static_cast<uint32_t>(f))] = find(e.kept_face);
					else
						e.kept_face = static_cast<uint32_t>(f);
					++e.kept;
				}
			}
	};
	std::unordered_map<uint64_t, Edge> edges;
	edges.reserve(faces * 2);
	count_edges(edges);
	// What the left-out faces enclose: a small part whose open edges are all
	// against them.
	size_t floors = 0;
	{
		std::unordered_map<uint32_t, std::array<float, 8>> part;	// against left-out, open elsewhere, box (lo, hi)
		for (const auto &[k, e] : edges)
			if (e.kept == 1)
			{
				auto added = part.emplace(find(e.kept_face), std::array<float, 8>{0, 0, 1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f});
				(e.left ? added.first->second[0] : added.first->second[1]) = 1;
			}
		for (size_t f = 0; f < faces; ++f)
			if (!inner[f])
			{
				const auto it = part.find(find(static_cast<uint32_t>(f)));
				if (it == part.end())
					continue;
				for (size_t k = 0; k < 3; ++k)
					for (size_t c = 0; c < 3; ++c)
					{
						it->second[2 + c] = std::min(it->second[2 + c], in[(f * 3 + k) * FIELD_FLOATS + c]);
						it->second[5 + c] = std::max(it->second[5 + c], in[(f * 3 + k) * FIELD_FLOATS + c]);
					}
			}
		for (size_t f = 0; f < faces; ++f)
			if (!inner[f])
			{
				const auto it = part.find(find(static_cast<uint32_t>(f)));
				if (it == part.end() || !it->second[0] || it->second[1])
					continue;
				const auto &box = it->second;
				if (std::max({box[5] - box[2], box[6] - box[3], box[7] - box[4]}) < PIT_SIZE)
				{
					inner[f] = true;
					++floors;
				}
			}
	}
	if (floors)
		count_edges(edges);
	// The openings: rings of edges against left-out faces.
	const auto face_normal = [&](size_t f) {
		const float *a = &in[f * 3 * FIELD_FLOATS], *b = a + FIELD_FLOATS, *c = b + FIELD_FLOATS;
		const std::array<float, 3> ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
		std::array<float, 3> n{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
		if (n[0] * (a[3] + b[3] + c[3]) + n[1] * (a[4] + b[4] + c[4]) + n[2] * (a[5] + b[5] + c[5]) < 0)
			n = {-n[0], -n[1], -n[2]};
		return n;
	};
	std::unordered_map<uint32_t, std::vector<uint32_t>> ring;	// a corner's neighbours along openings' edges
	std::unordered_map<uint64_t, uint32_t> ring_face;	// each such edge's kept face
	for (const auto &[k, e] : edges)
		if (e.kept == 1 && e.left)
		{
			const uint32_t a = static_cast<uint32_t>(k >> 32), b = static_cast<uint32_t>(k);
			ring[a].push_back(b);
			ring[b].push_back(a);
			ring_face[k] = e.kept_face;
		}
	std::vector<float> out;
	out.reserve(in.size());
	for (size_t f = 0; f < faces; ++f)
		if (!inner[f])
			out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(f * 3 * FIELD_FLOATS), in.begin() + static_cast<std::ptrdiff_t>((f + 1) * 3 * FIELD_FLOATS));
	size_t caps = 0, uncapped = 0;
	std::unordered_map<uint32_t, bool> walked;
	for (const auto &[start, next] : ring)
	{
		if (walked[start])
			continue;
		// Along the ring, each corner with exactly two such edges.
		std::vector<uint32_t> loop{start};
		bool clean = next.size() == 2;
		walked[start] = true;
		uint32_t previous = start, at = next[0];
		while (clean && at != start)
		{
			const auto &n2 = ring[at];
			if (n2.size() != 2 || walked[at])
			{
				clean = false;
				break;
			}
			walked[at] = true;
			loop.push_back(at);
			const uint32_t following = n2[0] == previous ? n2[1] : n2[0];
			previous = at;
			at = following;
		}
		float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, middle[3] = {0, 0, 0}, facing[3] = {0, 0, 0};
		for (size_t i = 0; i < loop.size(); ++i)
		{
			for (int c = 0; c < 3; ++c)
			{
				lo[c] = std::min(lo[c], place[loop[i]][static_cast<size_t>(c)]);
				hi[c] = std::max(hi[c], place[loop[i]][static_cast<size_t>(c)]);
				middle[c] += place[loop[i]][static_cast<size_t>(c)] / static_cast<float>(loop.size());
			}
			const auto it = ring_face.find(edge_key(loop[i], loop[(i + 1) % loop.size()]));
			if (it != ring_face.end())
			{
				const auto n = face_normal(it->second);
				for (size_t c = 0; c < 3; ++c)
					facing[c] += n[c];
			}
		}
		const float l = std::sqrt(facing[0] * facing[0] + facing[1] * facing[1] + facing[2] * facing[2]);
		if (!clean || loop.size() < 3 || l < 1e-12f || std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]}) > CAP_SIZE)
		{
			++uncapped;
			continue;
		}
		for (float &c : facing)
			c /= l;
		for (size_t i = 0; i < loop.size(); ++i)
		{
			const auto &p = place[loop[i]], &q = place[loop[(i + 1) % loop.size()]];
			out.insert(out.end(), {middle[0], middle[1], middle[2], facing[0], facing[1], facing[2], 0.0f, 1.0f,
				p[0], p[1], p[2], facing[0], facing[1], facing[2], 0.0f, 1.0f,
				q[0], q[1], q[2], facing[0], facing[1], facing[2], 0.0f, 1.0f});
		}
		++caps;
	}
	size_t left = 0;
	for (const bool i : inner)
		left += i;
	session_log("cockpit: the force field closes %zu openings in the outside (bores, recesses; %zu left open): %zu faces inside them left out "
		"(%zu more looking into their own part kept: patches too big for bores)", caps, uncapped, left, too_big);
	return out;
}

/* Lines of sight from a point (build 101): the model's triangles (the glass
 * too, or not) sorted by their direction from it, a grid of yaw and pitch,
 * as find_spark_spots does from the eye. crossed(q, beyond): whether the line
 * from the point to q crosses any, short of q by 2 mm (beyond 0) or past it
 * by `beyond` metres. */
struct Sight
{
	static constexpr int YAW_CELLS = 96, PITCH_CELLS = 48;
	std::array<float, 3> from{};
	struct Triangle
	{
		std::array<float, 3> a, ab, ac;
	};
	std::vector<Triangle> triangles;
	std::vector<std::vector<uint32_t>> cells;
	static void cell_of(float x, float y, float z, int &yaw, int &pitch)
	{
		constexpr float PI = 3.14159265f;
		const float l = std::max(std::sqrt(x * x + y * y + z * z), 1e-6f);
		yaw = std::clamp(static_cast<int>((std::atan2(x, z) + PI) / (2 * PI) * YAW_CELLS), 0, YAW_CELLS - 1);
		pitch = std::clamp(static_cast<int>((std::asin(std::clamp(y / l, -1.0f, 1.0f)) + PI / 2) / PI * PITCH_CELLS), 0, PITCH_CELLS - 1);
	}
	explicit Sight(const std::array<float, 3> &point, bool glass_too = true) : from(point), cells(static_cast<size_t>(YAW_CELLS * PITCH_CELLS))
	{
		for (const Batch &b : model.batches)
			if (glass_too || b.mode != MODE_GLASS)
			for (size_t v = 0; v + 3 * VERTEX_FLOATS <= b.data.size(); v += 3 * VERTEX_FLOATS)
			{
				const float *p = &b.data[v];
				const std::array<float, 3> a{p[0], p[1], p[2]};
				triangles.push_back({a, {p[VERTEX_FLOATS] - a[0], p[VERTEX_FLOATS + 1] - a[1], p[VERTEX_FLOATS + 2] - a[2]},
					{p[2 * VERTEX_FLOATS] - a[0], p[2 * VERTEX_FLOATS + 1] - a[1], p[2 * VERTEX_FLOATS + 2] - a[2]}});
			}
		for (size_t i = 0; i < triangles.size(); ++i)
		{
			const Triangle &t = triangles[i];
			int yaws[3], pitches[3];
			for (int k = 0; k < 3; ++k)
			{
				const std::array<float, 3> &d = k == 0 ? std::array<float, 3>{0, 0, 0} : k == 1 ? t.ab : t.ac;
				cell_of(t.a[0] + d[0] - from[0], t.a[1] + d[1] - from[1], t.a[2] + d[2] - from[2], yaws[k], pitches[k]);
			}
			int y0 = std::min({yaws[0], yaws[1], yaws[2]}), y1 = std::max({yaws[0], yaws[1], yaws[2]});
			const int p0 = std::max(std::min({pitches[0], pitches[1], pitches[2]}) - 1, 0), p1 = std::min(std::max({pitches[0], pitches[1], pitches[2]}) + 1, PITCH_CELLS - 1);
			if (y1 - y0 > YAW_CELLS / 2 || p1 >= PITCH_CELLS - 2 || p0 <= 1)
				y0 = 0, y1 = YAW_CELLS - 1;	// across the back, or by a pole: every yaw
			else
				y0 -= 1, y1 += 1;
			for (int pc = p0; pc <= p1; ++pc)
				for (int yc = y0; yc <= y1; ++yc)
					cells[static_cast<size_t>(pc * YAW_CELLS + (yc + YAW_CELLS) % YAW_CELLS)].push_back(static_cast<uint32_t>(i));
		}
	}
	bool crossed(const std::array<float, 3> &q, float beyond = 0) const
	{
		const std::array<float, 3> dir{q[0] - from[0], q[1] - from[1], q[2] - from[2]};
		const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
		if (length < 0.01f)
			return false;
		const float reach = beyond > 0 ? 1 + beyond / length : 1 - 0.002f / length;
		int yaw, pitch;
		cell_of(dir[0], dir[1], dir[2], yaw, pitch);
		for (const uint32_t i : cells[static_cast<size_t>(pitch * YAW_CELLS + yaw)])
		{
			const Triangle &t = triangles[i];
			const std::array<float, 3> pv{dir[1] * t.ac[2] - dir[2] * t.ac[1], dir[2] * t.ac[0] - dir[0] * t.ac[2], dir[0] * t.ac[1] - dir[1] * t.ac[0]};
			const float det = t.ab[0] * pv[0] + t.ab[1] * pv[1] + t.ab[2] * pv[2];
			if (std::fabs(det) < 1e-10f)
				continue;
			const float inv = 1 / det;
			const std::array<float, 3> tv{from[0] - t.a[0], from[1] - t.a[1], from[2] - t.a[2]};
			const float bu = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
			if (bu < 0 || bu > 1)
				continue;
			const std::array<float, 3> qv{tv[1] * t.ab[2] - tv[2] * t.ab[1], tv[2] * t.ab[0] - tv[0] * t.ab[2], tv[0] * t.ab[1] - tv[1] * t.ab[0]};
			const float bv = (dir[0] * qv[0] + dir[1] * qv[1] + dir[2] * qv[2]) * inv;
			if (bv < 0 || bu + bv > 1)
				continue;
			const float s = (t.ac[0] * qv[0] + t.ac[1] * qv[1] + t.ac[2] * qv[2]) * inv;
			if (s > 1e-4f && s < reach)
				return true;
		}
		return false;
	}
};

/* (Build 103) The squared distance from p to the triangle a, b, c (each a
 * position's three floats; Ericson's closest point). */
float point_triangle_distance2(const std::array<float, 3> &p, const float *a, const float *b, const float *c)
{
	const float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
	const float ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
	const auto dot = [](const float *u, const float *v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
	const float d1 = dot(ab, ap), d2 = dot(ac, ap);
	float q[3];
	const auto set = [&](const float *o, const float *u, const float s, const float *v, const float t) {
		for (int k = 0; k < 3; ++k)
			q[k] = o[k] + (u ? u[k] * s : 0) + (v ? v[k] * t : 0);
	};
	if (d1 <= 0 && d2 <= 0)
		set(a, nullptr, 0, nullptr, 0);
	else
	{
		const float bp[3] = {p[0] - b[0], p[1] - b[1], p[2] - b[2]}, cp[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
		const float d3 = dot(ab, bp), d4 = dot(ac, bp), d5 = dot(ab, cp), d6 = dot(ac, cp);
		const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
		const float bc[3] = {c[0] - b[0], c[1] - b[1], c[2] - b[2]};
		if (d3 >= 0 && d4 <= d3)
			set(b, nullptr, 0, nullptr, 0);
		else if (d6 >= 0 && d5 <= d6)
			set(c, nullptr, 0, nullptr, 0);
		else if (vc <= 0 && d1 >= 0 && d3 <= 0)
			set(a, ab, d1 / (d1 - d3), nullptr, 0);
		else if (vb <= 0 && d2 >= 0 && d6 <= 0)
			set(a, ac, d2 / (d2 - d6), nullptr, 0);
		else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
			set(b, bc, (d4 - d3) / ((d4 - d3) + (d5 - d6)), nullptr, 0);
		else
		{
			const float denom = 1 / (va + vb + vc);
			set(a, ab, vb * denom, ac, vc * denom);
		}
	}
	return (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]);
}

/* (Build 103) Faces of the outside whose mirror image across the ship's
 * middle faces the other way are turned to face the eye. The model's v26 to
 * v28: the right rear wing's broad inner face looks down and out (its
 * neighbours with it), the left's up and in, so from the seat the right one
 * was lit from behind (dark) and the force field's skin, moved out along
 * its normals, went under it, hidden: playtesting showed "open gaps". The ship is
 * symmetric and seen only from the seat, so where its two sides disagree
 * the side facing the eye is the one meant. In place: triangles of three
 * vertices `stride` floats apart, position then normal first. How many. */
size_t face_mirrors_to_eye(std::vector<float> &data, const size_t stride)
{
	const size_t tris = data.size() / stride / 3;
	std::vector<std::array<float, 6>> faces(tris);	// middle, normal
	constexpr float CELL = 0.01f;
	const auto cell = [](const float x, const float y, const float z) {
		const auto q = [](const float v) { return static_cast<int64_t>(std::floor(v / CELL)) & 0x1FFFFF; };
		return (q(x) << 42) | (q(y) << 21) | q(z);
	};
	std::unordered_map<int64_t, std::vector<uint32_t>> grid;
	for (size_t t = 0; t < tris; ++t)
	{
		auto &f = faces[t];
		f = {};
		for (size_t v = 0; v < 3; ++v)
			for (size_t k = 0; k < 3; ++k)
			{
				f[k] += data[(t * 3 + v) * stride + k] / 3;
				f[3 + k] += data[(t * 3 + v) * stride + 3 + k];
			}
		const float l = std::sqrt(f[3] * f[3] + f[4] * f[4] + f[5] * f[5]);
		if (l > 1e-6f)
			for (size_t k = 3; k < 6; ++k)
				f[k] /= l;
		grid[cell(f[0], f[1], f[2])].push_back(static_cast<uint32_t>(t));
	}
	std::vector<uint32_t> turn;
	for (size_t t = 0; t < tris; ++t)
	{
		const auto &f = faces[t];
		if (std::fabs(f[0]) < 0.02f)
			continue;
		// Its mirror: the nearest face within 1 cm of (-x, y, z).
		const float mx = -f[0];
		float best = CELL * CELL;
		const std::array<float, 6> *mirror = nullptr;
		for (int dx = -1; dx <= 1; ++dx)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dz = -1; dz <= 1; ++dz)
				{
					const auto it = grid.find(cell(mx + dx * CELL, f[1] + dy * CELL, f[2] + dz * CELL));
					if (it == grid.end())
						continue;
					for (const uint32_t o : it->second)
					{
						const auto &g = faces[o];
						const float d = (g[0] - mx) * (g[0] - mx) + (g[1] - f[1]) * (g[1] - f[1]) + (g[2] - f[2]) * (g[2] - f[2]);
						if (d < best)
						{
							best = d;
							mirror = &g;
						}
					}
				}
		if (!mirror || -(*mirror)[3] * f[3] + (*mirror)[4] * f[4] + (*mirror)[5] * f[5] > -0.3f)
			continue;
		// Disagreeing: turned if it faces away from the eye.
		const float toward = f[3] * (E_SEAT[0] - f[0]) + f[4] * (E_SEAT[1] - f[1]) + f[5] * (E_SEAT[2] - f[2]);
		if (toward < -0.01f)
			turn.push_back(static_cast<uint32_t>(t));
	}
	for (const uint32_t t : turn)
		for (size_t v = 0; v < 3; ++v)
			for (size_t k = 3; k < 6; ++k)
				data[(t * 3 + v) * stride + k] = -data[(t * 3 + v) * stride + k];
	return turn.size();
}

void build_force_field()
{
	const auto started = std::chrono::steady_clock::now();
	std::mt19937 random(97);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	// A sparkle's size: most specks (5 to 10 mm), some glints (11 to 20 mm),
	// a few stars with rays (25 to 45 mm).
	const auto dust_size = [&]() {
		const float pick = unit(random), r = unit(random);
		return pick < 0.6f ? 0.005f + 0.005f * r : pick < 0.9f ? 0.011f + 0.009f * r : 0.025f + 0.020f * r;
	};
	/* Build 101, playtest: "a bit of the invulnerability shield peeks into the
	 * cabin behind the seat": the canopy's skin behind the seat (its frame's
	 * faces there, pushed away from the eye, came through the wall below the
	 * rear window). A skin's corner seen from the cabin without looking
	 * through anything (glass, a wall, the ship) is in the cabin: it is faded
	 * out there. From the eye point and four heads about it (leaning, turned
	 * round), as the cabin is looked round. */
	std::vector<Sight> sights;
	for (const std::array<float, 3> &d : {std::array<float, 3>{0, 0, 0}, std::array<float, 3>{0.08f, 0, 0}, std::array<float, 3>{-0.08f, 0, 0},
			 std::array<float, 3>{0, 0.06f, 0.04f}, std::array<float, 3>{0, -0.03f, 0.06f}})
		sights.emplace_back(std::array<float, 3>{E_SEAT[0] + d[0], E_SEAT[1] + d[1], E_SEAT[2] + d[2]});
	// And the canopy's skin that lies on a solid surface inside (most of a
	// triangle within LYING_NEAR of one: the line playtesting showed was the
	// underside of the rear window's sill, pushed down onto the shelf behind
	// the seat, the two fighting for the same depth) is left out. The
	// inside's solid triangles in a grid of LYING_CELL cubes.
	constexpr float LYING_NEAR = 0.008f, LYING_CELL = 0.05f;
	struct Solid
	{
		std::array<float, 3> a, b, c;
	};
	std::vector<Solid> solids;
	for (const Batch &b : model.batches)
		if (!b.outside && b.mode != MODE_GLASS)
			for (size_t v = 0; v + 3 * VERTEX_FLOATS <= b.data.size(); v += 3 * VERTEX_FLOATS)
				solids.push_back({{b.data[v], b.data[v + 1], b.data[v + 2]},
					{b.data[v + VERTEX_FLOATS], b.data[v + VERTEX_FLOATS + 1], b.data[v + VERTEX_FLOATS + 2]},
					{b.data[v + 2 * VERTEX_FLOATS], b.data[v + 2 * VERTEX_FLOATS + 1], b.data[v + 2 * VERTEX_FLOATS + 2]}});
	std::unordered_map<int64_t, std::vector<uint32_t>> solid_cells;
	const auto solid_cell = [](int x, int y, int z) { return (static_cast<int64_t>(x & 0x1FFFFF) << 42) | (static_cast<int64_t>(y & 0x1FFFFF) << 21) | (z & 0x1FFFFF); };
	for (size_t i = 0; i < solids.size(); ++i)
	{
		const Solid &s = solids[i];
		int lo[3], hi[3];
		for (size_t c = 0; c < 3; ++c)
		{
			lo[c] = static_cast<int>(std::floor((std::min({s.a[c], s.b[c], s.c[c]}) - LYING_NEAR) / LYING_CELL));
			hi[c] = static_cast<int>(std::floor((std::max({s.a[c], s.b[c], s.c[c]}) + LYING_NEAR) / LYING_CELL));
		}
		for (int x = lo[0]; x <= hi[0]; ++x)
			for (int y = lo[1]; y <= hi[1]; ++y)
				for (int z = lo[2]; z <= hi[2]; ++z)
					solid_cells[solid_cell(x, y, z)].push_back(static_cast<uint32_t>(i));
	}
	// A point's distance to the nearest solid triangle inside, if under LYING_NEAR.
	const auto lying = [&](const std::array<float, 3> &p) {
		const auto it = solid_cells.find(solid_cell(static_cast<int>(std::floor(p[0] / LYING_CELL)), static_cast<int>(std::floor(p[1] / LYING_CELL)),
			static_cast<int>(std::floor(p[2] / LYING_CELL))));
		if (it == solid_cells.end())
			return false;
		const auto sub = [](const std::array<float, 3> &u, const std::array<float, 3> &v) { return std::array<float, 3>{u[0] - v[0], u[1] - v[1], u[2] - v[2]}; };
		const auto dot = [](const std::array<float, 3> &u, const std::array<float, 3> &v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
		for (const uint32_t i : it->second)
		{
			// The closest point on the triangle (Ericson's method).
			const Solid &s = solids[i];
			const auto ab = sub(s.b, s.a), ac = sub(s.c, s.a), ap = sub(p, s.a);
			const float d1 = dot(ab, ap), d2 = dot(ac, ap);
			std::array<float, 3> q;
			if (d1 <= 0 && d2 <= 0)
				q = s.a;
			else
			{
				const auto bp = sub(p, s.b);
				const float d3 = dot(ab, bp), d4 = dot(ac, bp);
				const auto cp = sub(p, s.c);
				const float d5 = dot(ab, cp), d6 = dot(ac, cp);
				const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
				if (d3 >= 0 && d4 <= d3)
					q = s.b;
				else if (d6 >= 0 && d5 <= d6)
					q = s.c;
				else if (vc <= 0 && d1 >= 0 && d3 <= 0)
				{
					const float v = d1 / (d1 - d3);
					q = {s.a[0] + ab[0] * v, s.a[1] + ab[1] * v, s.a[2] + ab[2] * v};
				}
				else if (vb <= 0 && d2 >= 0 && d6 <= 0)
				{
					const float w = d2 / (d2 - d6);
					q = {s.a[0] + ac[0] * w, s.a[1] + ac[1] * w, s.a[2] + ac[2] * w};
				}
				else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
				{
					const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
					q = {s.b[0] + (s.c[0] - s.b[0]) * w, s.b[1] + (s.c[1] - s.b[1]) * w, s.b[2] + (s.c[2] - s.b[2]) * w};
				}
				else
				{
					const float denom = 1 / (va + vb + vc), v = vb * denom, w = vc * denom;
					q = {s.a[0] + ab[0] * v + ac[0] * w, s.a[1] + ab[1] * v + ac[1] * w, s.a[2] + ab[2] * v + ac[2] * w};
				}
			}
			const auto d = sub(p, q);
			if (dot(d, d) < LYING_NEAR * LYING_NEAR)
				return true;
		}
		return false;
	};
	for (int group = 0; group < 2; ++group)
	{
		std::vector<float> closed;
		if (group == 1)
			closed = close_openings(field_source[1], field_source_node[1]);
		const std::vector<float> &in = group == 1 ? closed : field_source[0];
		std::vector<float> &out = model.field[static_cast<size_t>(group)];
		out.clear();
		const size_t vertices = in.size() / FIELD_FLOATS;
		// Each corner welded by its place (2 mm), its normal the faces' meeting
		// there, each oriented outward and weighted by its area.
		const auto key = [&](size_t v) {
			const auto q = [&](int c) { return static_cast<int64_t>(std::lround(in[v * FIELD_FLOATS + static_cast<size_t>(c)] / 0.002f)) & 0x1FFFFF; };
			return (q(0) << 42) | (q(1) << 21) | q(2);
		};
		std::unordered_map<int64_t, std::array<float, 3>> normals;
		normals.reserve(vertices);
		std::vector<std::array<float, 3>> face_normal(vertices / 3);
		for (size_t t = 0; t + 2 < vertices; t += 3)
		{
			const float *a = &in[t * FIELD_FLOATS], *b = &in[(t + 1) * FIELD_FLOATS], *c = &in[(t + 2) * FIELD_FLOATS];
			const std::array<float, 3> ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			std::array<float, 3> n{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
			// Outward: the outside by its own normals; the canopy away from the eye.
			float outward;
			if (group == 1)
				outward = n[0] * (a[3] + b[3] + c[3]) + n[1] * (a[4] + b[4] + c[4]) + n[2] * (a[5] + b[5] + c[5]);
			else
				outward = n[0] * ((a[0] + b[0] + c[0]) / 3 - E_SEAT[0]) + n[1] * ((a[1] + b[1] + c[1]) / 3 - E_SEAT[1]) + n[2] * ((a[2] + b[2] + c[2]) / 3 - E_SEAT[2]);
			if (outward < 0)
				n = {-n[0], -n[1], -n[2]};
			face_normal[t / 3] = n;
			for (size_t k = 0; k < 3; ++k)
			{
				auto &sum = normals[key(t + k)];
				for (int c3 = 0; c3 < 3; ++c3)
					sum[static_cast<size_t>(c3)] += n[static_cast<size_t>(c3)];	// (its length is twice its area)
			}
		}
		const float offset = group == 1 ? FIELD_OFFSET : FIELD_OFFSET_CANOPY;
		// (Build 100) Its open edges (a face's edge no other face shares, by
		// the welded corners), and each corner's distance to the nearest
		// corner on one (a grid of EDGE_FADE cells).
		std::unordered_map<int64_t, float> edge_near;	// welded corner: its fade (0 on an open edge .. 1)
		{
			std::unordered_map<uint64_t, int> faces_on;
			std::unordered_map<int64_t, uint32_t> corner_id;
			std::vector<std::array<float, 3>> corner_at;
			std::vector<uint32_t> id(vertices);
			for (size_t v = 0; v < vertices; ++v)
			{
				const auto added = corner_id.emplace(key(v), static_cast<uint32_t>(corner_at.size()));
				if (added.second)
					corner_at.push_back({in[v * FIELD_FLOATS], in[v * FIELD_FLOATS + 1], in[v * FIELD_FLOATS + 2]});
				id[v] = added.first->second;
			}
			std::unordered_map<uint64_t, uint32_t> edge_face;	// (build 103) an edge's face (the last)
			for (size_t t = 0; t + 2 < vertices; t += 3)
				for (size_t k = 0; k < 3; ++k)
				{
					const uint32_t a = id[t + k], b = id[t + (k + 1) % 3];
					if (a != b)
					{
						const uint64_t e = a < b ? (static_cast<uint64_t>(a) << 32 | b) : (static_cast<uint64_t>(b) << 32 | a);
						++faces_on[e];
						edge_face[e] = static_cast<uint32_t>(t / 3);
					}
				}
			// (Build 103) An edge no other face shares by its welded corners
			// may still be closed: a seam, where other faces run along it
			// without sharing its corners (a T-junction, or a hair apart).
			// the model's right rear wing (v26 to v28) has such seams where the
			// left's faces share their corners, so its skin faded along them
			// and playtesting showed "open gaps" on that side only. Open only if its
			// quarter, middle and three-quarter points aren't all within
			// SEAM_NEAR of another face.
			size_t seams = 0;
			std::unordered_map<uint64_t, char> seam;
			if (group == 1)
			{
				constexpr float SEAM_NEAR = 0.003f, SEAM_CELL = 0.05f;
				const auto scell = [](int x, int y, int z) {
					return (static_cast<int64_t>(x & 0x1FFFFF) << 42) | (static_cast<int64_t>(y & 0x1FFFFF) << 21) | static_cast<int64_t>(z & 0x1FFFFF);
				};
				std::unordered_map<int64_t, std::vector<uint32_t>> face_cells;
				for (size_t t = 0; t + 2 < vertices; t += 3)
				{
					int lo[3], hi[3];
					for (int c = 0; c < 3; ++c)
					{
						const float a = in[t * FIELD_FLOATS + static_cast<size_t>(c)], b = in[(t + 1) * FIELD_FLOATS + static_cast<size_t>(c)],
							d = in[(t + 2) * FIELD_FLOATS + static_cast<size_t>(c)];
						lo[c] = static_cast<int>(std::floor((std::min({a, b, d}) - SEAM_NEAR) / SEAM_CELL));
						hi[c] = static_cast<int>(std::floor((std::max({a, b, d}) + SEAM_NEAR) / SEAM_CELL));
					}
					if ((hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1) > 512)
						continue;	// (none so large on the ship)
					for (int x = lo[0]; x <= hi[0]; ++x)
						for (int y = lo[1]; y <= hi[1]; ++y)
							for (int z = lo[2]; z <= hi[2]; ++z)
								face_cells[scell(x, y, z)].push_back(static_cast<uint32_t>(t / 3));
				}
				const auto near_other_face = [&](const std::array<float, 3> &p, const uint32_t own) {
					const auto it = face_cells.find(scell(static_cast<int>(std::floor(p[0] / SEAM_CELL)), static_cast<int>(std::floor(p[1] / SEAM_CELL)),
						static_cast<int>(std::floor(p[2] / SEAM_CELL))));
					if (it == face_cells.end())
						return false;
					for (const uint32_t f : it->second)
						if (f != own && point_triangle_distance2(p, &in[f * 3 * FIELD_FLOATS], &in[(f * 3 + 1) * FIELD_FLOATS], &in[(f * 3 + 2) * FIELD_FLOATS]) <
							SEAM_NEAR * SEAM_NEAR)
							return true;
					return false;
				};
				for (const auto &[e, count] : faces_on)
				{
					if (count != 1)
						continue;
					const auto &a = corner_at[e >> 32], &b = corner_at[static_cast<uint32_t>(e)];
					const uint32_t own = edge_face[e];
					bool closed = true;
					for (const float w : {0.25f, 0.5f, 0.75f})
						if (!near_other_face({a[0] + (b[0] - a[0]) * w, a[1] + (b[1] - a[1]) * w, a[2] + (b[2] - a[2]) * w}, own))
						{
							closed = false;
							break;
						}
					if (closed)
						seam[e] = 1, ++seams;
				}
			}
			std::vector<char> on_edge(corner_at.size(), 0);
			for (const auto &[e, count] : faces_on)
				if (count == 1 && !seam.count(e))
					on_edge[e >> 32] = on_edge[static_cast<uint32_t>(e)] = 1;
			std::unordered_map<int64_t, std::vector<uint32_t>> cells;
			const auto cell_of = [](float x, float y, float z, int dx, int dy, int dz) {
				const auto c = [](float p, int d) { return (static_cast<int64_t>(std::floor(p / EDGE_FADE)) + d) & 0x1FFFFF; };
				return (c(x, dx) << 42) | (c(y, dy) << 21) | c(z, dz);
			};
			for (uint32_t i = 0; i < corner_at.size(); ++i)
				if (on_edge[i])
					cells[cell_of(corner_at[i][0], corner_at[i][1], corner_at[i][2], 0, 0, 0)].push_back(i);
			size_t edge_corners = 0;
			for (const auto &[k, c] : corner_id)
			{
				const auto &p = corner_at[c];
				float nearest = EDGE_FADE;
				if (group == 0)
					;	// (the canopy's skin: not faded)
				else if (on_edge[c])
					nearest = 0, ++edge_corners;
				else
					for (int dz = -1; dz <= 1; ++dz)
						for (int dy = -1; dy <= 1; ++dy)
							for (int dx = -1; dx <= 1; ++dx)
								if (const auto it = cells.find(cell_of(p[0], p[1], p[2], dx, dy, dz)); it != cells.end())
									for (const uint32_t o : it->second)
										nearest = std::min(nearest, std::sqrt((corner_at[o][0] - p[0]) * (corner_at[o][0] - p[0]) +
											(corner_at[o][1] - p[1]) * (corner_at[o][1] - p[1]) + (corner_at[o][2] - p[2]) * (corner_at[o][2] - p[2])));
				const float s = std::clamp(nearest / EDGE_FADE, 0.0f, 1.0f);
				edge_near[k] = s * s * (3 - 2 * s);
			}
			if (group == 1)
				session_log("cockpit: the force field round the outside: %zu of its %zu corners on open edges (faded within %.0f mm; %zu edges seams, not open)",
					edge_corners, corner_at.size(), EDGE_FADE * 1000, seams);
		}
		out.reserve(in.size());
		for (size_t v = 0; v < vertices; ++v)
		{
			auto n = normals[key(v)];
			float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			if (l < 1e-9f)
			{
				n = face_normal[v / 3];
				l = std::max(std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), 1e-9f);
			}
			for (float &c : n)
				c /= l;
			const float *p = &in[v * FIELD_FLOATS];
			const float edge = edge_near[key(v)], pushed = offset * (EDGE_TUCK + (1 - EDGE_TUCK) * edge);
			const float x = p[0] + n[0] * pushed, y = p[1] + n[1] * pushed, z = p[2] + n[2] * pushed;
			out.insert(out.end(), {x, y, z, n[0], n[1], n[2], p[6], edge});
		}
		// (Build 101) The canopy's: its triangles lying on a solid surface
		// inside left out; its corners in the cabin (seen without looking
		// through anything) faded out. (Not the outside's: in the model's
		// seams lines of sight get out without crossing anything.)
		if (group == 0)
		{
			std::vector<float> kept;
			kept.reserve(out.size());
			size_t on_solid = 0;
			for (size_t t = 0; t + 3 * FIELD_FLOATS <= out.size(); t += 3 * FIELD_FLOATS)
			{
				const float *a = &out[t], *b = a + FIELD_FLOATS, *c = b + FIELD_FLOATS;
				int close_by = 0;
				for (int k = 0; k < 7; ++k)
				{
					// Its corners, its edges' middles, its middle: most of them.
					static constexpr float W[7][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.5f, 0.5f, 0}, {0, 0.5f, 0.5f}, {0.5f, 0, 0.5f}, {1 / 3.0f, 1 / 3.0f, 1 / 3.0f}};
					std::array<float, 3> q;
					for (size_t i = 0; i < 3; ++i)
						q[i] = a[i] * W[k][0] + b[i] * W[k][1] + c[i] * W[k][2];
					close_by += lying(q);
				}
				if (close_by >= 4)
					++on_solid;
				else
					kept.insert(kept.end(), out.begin() + static_cast<std::ptrdiff_t>(t), out.begin() + static_cast<std::ptrdiff_t>(t + 3 * FIELD_FLOATS));
			}
			out.swap(kept);
			session_log("cockpit: the force field round the canopy: %zu of its triangles lying on a solid surface inside (left out)", on_solid);
		}
		if (group == 0)
		{
			const size_t corners = out.size() / FIELD_FLOATS;
			const auto out_key = [&](size_t v) {
				const auto q = [&](int c) { return static_cast<int64_t>(std::lround(out[v * FIELD_FLOATS + static_cast<size_t>(c)] / 0.002f)) & 0x1FFFFF; };
				return (q(0) << 42) | (q(1) << 21) | q(2);
			};
			std::unordered_map<int64_t, bool> in_cabin;
			size_t inside = 0;
			for (size_t v = 0; v < corners; ++v)
			{
				const auto found = in_cabin.emplace(out_key(v), false);
				if (found.second)
				{
					const std::array<float, 3> q{out[v * FIELD_FLOATS], out[v * FIELD_FLOATS + 1], out[v * FIELD_FLOATS + 2]};
					for (const Sight &s : sights)
						if (!s.crossed(q))
						{
							found.first->second = true;
							++inside;
							break;
						}
				}
				if (found.first->second)
					out[v * FIELD_FLOATS + 7] = 0;
			}
			session_log("cockpit: the force field round the canopy: %zu of its %zu corners in the cabin (faded out)", inside, in_cabin.size());
		}
		// Its sparkles: on the glass's skin (by area), or on the outside's
		// where it is seen.
		std::vector<float> &dust = model.dust[static_cast<size_t>(group)];
		dust.clear();
		if (group == 0)
		{
			std::vector<float> area;
			std::vector<size_t> glass;
			double total = 0;
			for (size_t t = 0; t + 2 < out.size() / FIELD_FLOATS; t += 3)	// (its own count: build 101 leaves some out)
				if (out[t * FIELD_FLOATS + 6] == 1.0f)
				{
					const float *a = &out[t * FIELD_FLOATS], *b = &out[(t + 1) * FIELD_FLOATS], *c = &out[(t + 2) * FIELD_FLOATS];
					const std::array<float, 3> ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
					const std::array<float, 3> cr{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
					total += std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]) / 2;
					area.push_back(static_cast<float>(total));
					glass.push_back(t);
				}
			for (int i = 0; i < DUST_GLASS && !glass.empty(); ++i)
			{
				const size_t f = static_cast<size_t>(std::lower_bound(area.begin(), area.end(), unit(random) * static_cast<float>(total)) - area.begin());
				const size_t t = glass[std::min(f, glass.size() - 1)];
				float u = unit(random), w = unit(random);
				if (u + w > 1)
					u = 1 - u, w = 1 - w;
				const float *a = &out[t * FIELD_FLOATS], *b = &out[(t + 1) * FIELD_FLOATS], *c = &out[(t + 2) * FIELD_FLOATS];
				float q[6];
				for (int k = 0; k < 6; ++k)
					q[k] = a[k] + (b[k] - a[k]) * u + (c[k] - a[k]) * w;
				dust.insert(dust.end(), {q[0], q[1], q[2], q[3], q[4], q[5], unit(random), dust_size()});
			}
		}
		else
			for (int i = 0; i < DUST_OUTSIDE && !model.spots.empty(); ++i)
			{
				const auto &s = model.spots[static_cast<size_t>(unit(random) * static_cast<float>(model.spots.size())) % model.spots.size()];
				dust.insert(dust.end(), {s[0] + s[3] * FIELD_OFFSET, s[1] + s[4] * FIELD_OFFSET, s[2] + s[5] * FIELD_OFFSET, s[3], s[4], s[5],
					unit(random), dust_size()});
			}
	}
	session_log("cockpit: the force field: %zu triangles round the canopy, %zu round the outside; %zu sparkles on the glass, %zu outside (%.0f ms)",
		model.field[0].size() / FIELD_FLOATS / 3, model.field[1].size() / FIELD_FLOATS / 3, model.dust[0].size() / DUST_FLOATS,
		model.dust[1].size() / DUST_FLOATS, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
	for (auto &source : field_source)
		std::vector<float>().swap(source);
	for (auto &nodes : field_source_node)
		std::vector<uint16_t>().swap(nodes);
}

bool load_model(const std::string &file)
{
	model.tried = true;
	model.file = file;
	{
		const size_t v = file.rfind("-v");
		model.revision = v != std::string::npos && v + 2 < file.size() && std::isdigit(static_cast<unsigned char>(file[v + 2])) ? std::atoi(file.c_str() + v + 2) : 999;
	}
	for (auto &source : field_source)
		source.clear();
	for (auto &nodes : field_source_node)
		nodes.clear();
	if (model.file.empty())
	{
		session_log("cockpit: the cockpit model is not on the headset (looked in %s); the original instead", model_search.c_str());
		return false;
	}
	std::vector<unsigned char> glb;
	if (model.file.compare(0, 6, "asset:") == 0)
	{
#if defined(DQ_READS_ASSETS)
		// (Build 122) The model carried in the app: read through SDL, which
		// opens the APK's assets.
		if (SDL_RWops *rw = SDL_RWFromFile(model.file.c_str() + 6, "rb"))
		{
			const Sint64 n = SDL_RWsize(rw);
			if (n > 0 && n < 256LL * 1024 * 1024)
			{
				glb.resize(static_cast<size_t>(n));
				if (SDL_RWread(rw, glb.data(), 1, glb.size()) != glb.size())
					glb.clear();
			}
			SDL_RWclose(rw);
		}
#endif
	}
	else if (FILE *f = std::fopen(model.file.c_str(), "rb"))
	{
		std::fseek(f, 0, SEEK_END);
		const long n = std::ftell(f);
		std::fseek(f, 0, SEEK_SET);
		if (n > 0 && n < 256L * 1024 * 1024)
		{
			glb.resize(static_cast<size_t>(n));
			if (std::fread(glb.data(), 1, glb.size(), f) != glb.size())
				glb.clear();
		}
		std::fclose(f);
	}
	const auto u32 = [&](size_t at) {
		uint32_t v;
		std::memcpy(&v, &glb[at], 4);
		return v;
	};
	const auto fail = [&](const char *why) {
		session_log("cockpit: the cockpit model %s could not be read (%s); the original instead", model.file.c_str(), why);
		return false;
	};
	if (glb.size() < 20 || u32(0) != 0x46546C67 || u32(4) != 2)	// "glTF", version 2
		return fail("not a glTF binary");
	const uint32_t json_length = u32(12);
	if (u32(16) != 0x4E4F534A || 20 + static_cast<size_t>(json_length) + 8 > glb.size())	// "JSON"
		return fail("no JSON");
	const size_t bin_at = 20 + json_length;
	const uint32_t bin_length = u32(bin_at);
	if (u32(bin_at + 4) != 0x004E4942 || bin_at + 8 + static_cast<size_t>(bin_length) > glb.size())	// "BIN"
		return fail("no binary chunk");
	const unsigned char *bin = &glb[bin_at + 8];
	Json g;
	JsonReader reader{reinterpret_cast<const char *>(&glb[20]), reinterpret_cast<const char *>(&glb[20]) + json_length};
	if (!reader.value(g) || g.kind != Json::OBJECT)
		return fail("bad JSON");

	// An accessor's floats (or indices), checked against the buffer.
	const auto view_bytes = [&](int view_index, size_t &length) -> const unsigned char * {
		const Json &v = g["bufferViews"][static_cast<size_t>(view_index)];
		const size_t offset = static_cast<size_t>(v["byteOffset"].integer(0));
		length = static_cast<size_t>(v["byteLength"].integer(0));
		if (!v.exists() || v["buffer"].integer(0) != 0 || offset + length > bin_length)
			return nullptr;
		return bin + offset;
	};
	const auto floats = [&](int accessor, int components, std::vector<float> &out) {
		const Json &a = g["accessors"][static_cast<size_t>(accessor)];
		if (!a.exists() || a["componentType"].integer() != 5126)	// float
			return false;
		const size_t count = static_cast<size_t>(a["count"].integer(0));
		size_t length = 0;
		const unsigned char *bytes = view_bytes(a["bufferView"].integer(), length);
		const size_t offset = static_cast<size_t>(a["byteOffset"].integer(0));
		const size_t stride = static_cast<size_t>(g["bufferViews"][static_cast<size_t>(a["bufferView"].integer())]["byteStride"].integer(components * 4));
		if (!bytes || !count || offset + (count - 1) * stride + components * 4 > length)
			return false;
		out.resize(count * components);
		for (size_t i = 0; i < count; ++i)
			std::memcpy(&out[i * components], bytes + offset + i * stride, components * 4);
		return true;
	};
	// COLOR_0's first channel (v20: the cabin's shading, linear; its three
	// channels alike): floats, or normalized unsigned bytes or shorts, as
	// RGB or RGBA (the modeller's notes: read the type, normalization, offset and
	// stride).
	const auto gains = [&](int accessor, std::vector<float> &out) {
		const Json &a = g["accessors"][static_cast<size_t>(accessor)];
		const int type = a["componentType"].integer();
		const size_t size = type == 5126 ? 4 : type == 5123 ? 2 : type == 5121 ? 1 : 0;
		const std::string &shape = a["type"].text;
		const size_t components = shape == "VEC4" ? 4 : shape == "VEC3" ? 3 : 0;
		if (!a.exists() || !size || !components || (type != 5126 && !a["normalized"].boolean()))
			return false;
		const size_t count = static_cast<size_t>(a["count"].integer(0));
		size_t length = 0;
		const unsigned char *bytes = view_bytes(a["bufferView"].integer(), length);
		const size_t offset = static_cast<size_t>(a["byteOffset"].integer(0));
		const size_t stride = static_cast<size_t>(g["bufferViews"][static_cast<size_t>(a["bufferView"].integer())]["byteStride"].integer(static_cast<long>(components * size)));
		if (!bytes || !count || offset + (count - 1) * stride + components * size > length)
			return false;
		out.resize(count);
		for (size_t i = 0; i < count; ++i)
		{
			const unsigned char *at = bytes + offset + i * stride;
			if (type == 5126)
				std::memcpy(&out[i], at, 4);
			else if (type == 5123)
			{
				uint16_t v;
				std::memcpy(&v, at, 2);
				out[i] = v / 65535.0f;
			}
			else
				out[i] = *at / 255.0f;
			out[i] = std::clamp(out[i], 0.0f, 1.0f);
		}
		return true;
	};
	const auto indices = [&](int accessor, std::vector<uint32_t> &out) {
		const Json &a = g["accessors"][static_cast<size_t>(accessor)];
		const int type = a["componentType"].integer();
		const size_t size = type == 5121 ? 1 : type == 5123 ? 2 : type == 5125 ? 4 : 0;
		const size_t count = static_cast<size_t>(a["count"].integer(0));
		size_t length = 0;
		const unsigned char *bytes = view_bytes(a["bufferView"].integer(), length);
		const size_t offset = static_cast<size_t>(a["byteOffset"].integer(0));
		if (!size || !bytes || offset + count * size > length)
			return false;
		out.resize(count);
		for (size_t i = 0; i < count; ++i)
		{
			uint32_t v = 0;
			std::memcpy(&v, bytes + offset + i * size, size);
			out[i] = v;
		}
		return true;
	};

	// Its pictures: the trim atlas (cheek_finish) and the cabin's colours.
	for (size_t i = 0; i < g["images"].size(); ++i)
	{
		const Json &image = g["images"][i];
		const std::string &name = image["name"].text;
		Picture *target = name == "cheek_finish" ? &model.trim_template : name == "cabin_base" ? &model.cabin :
			name == "airframe_metal" ? &model.airframe : nullptr;
		if (!target)
			continue;
		size_t length = 0;
		const unsigned char *bytes = view_bytes(image["bufferView"].integer(), length);
		if (!bytes || !decode_png(bytes, length, *target))
			return fail("a picture could not be decoded");
	}
	if (model.trim_template.rgba.empty() || model.cabin.rgba.empty())
		return fail("its atlases are missing");

	// Its meshes, by material.
	struct Key
	{
		int mode, texture;
		std::array<float, 3> colour;
		bool outside;
		bool operator==(const Key &o) const { return mode == o.mode && texture == o.texture && colour == o.colour && outside == o.outside; }
	};
	std::vector<Key> keys;
	const auto batch_for = [&](const Key &key) -> Batch & {
		for (size_t i = 0; i < keys.size(); ++i)
			if (keys[i] == key)
				return model.batches[i];
		keys.push_back(key);
		model.batches.emplace_back();
		Batch &b = model.batches.back();
		b.mode = key.mode;
		b.texture = key.texture;
		b.colour = key.colour;
		b.outside = key.outside;
		return b;
	};
	model.batches.reserve(32);
	for (size_t n = 0; n < g["nodes"].size(); ++n)
	{
		const Json &node = g["nodes"][n];
		if (!node["mesh"].exists())
			continue;
		const std::string &node_name = node["name"].text;
		const bool outside = node_name.compare(0, 4, "EXT_") == 0;
		const bool wrapped = wrapped_by_field(node_name);
		// Transforms are applied in the model (the modeller's check); a translation
		// and scale are honoured should one turn up, rotations not.
		float scale[3] = {1, 1, 1}, move[3] = {0, 0, 0};
		for (int k = 0; k < 3; ++k)
		{
			scale[k] = node["scale"][static_cast<size_t>(k)].real(1);
			move[k] = node["translation"][static_cast<size_t>(k)].real(0);
		}
		const Json &mesh = g["meshes"][static_cast<size_t>(node["mesh"].integer())];
		for (size_t p = 0; p < mesh["primitives"].size(); ++p)
		{
			const Json &prim = mesh["primitives"][p];
			if (prim["mode"].integer(4) != 4)
				continue;
			const Json &material = g["materials"][static_cast<size_t>(prim["material"].integer())];
			const std::string &m = material["name"].text;
			const Json &factor = material["pbrMetallicRoughness"]["baseColorFactor"];
			Key key{MODE_FLAT, TEX_NONE, {to_display(factor[size_t{0}].real(0.5f)), to_display(factor[size_t{1}].real(0.5f)), to_display(factor[size_t{2}].real(0.5f))}, outside};
			if (m == "M_Hull_Cutter")
				continue;
			else if (m == "M_ArtProjected")
				key = {MODE_ART, TEX_NONE, {}, outside};
			else if (m == "M_ArtMapped")
				key = {MODE_ART_MAPPED, TEX_NONE, {}, outside};
			else if (m == "M_Atlas_Trim")
				key = {node_name == "CP_Live_Lock" ? MODE_LOCK : MODE_TRIM, TEX_TRIM, {}, outside};
			else if (m == "M_Atlas_Hardware")
				key = {MODE_ATLAS, TEX_TRIM, {}, outside};
			else if (m == "M_Atlas_Cabin")
				key = {MODE_ATLAS, TEX_CABIN, {}, outside};
			else if (m == "M_Glass")
				key = {MODE_GLASS, TEX_NONE, {}, outside};
			else if (m == "M_Glass_Rear")	// (v25) the rear window: darker, indigo (build 100)
				key = {MODE_GLASS, TEX_GLASS_REAR, {}, outside};
			else if (m == "M_Atlas_Airframe")	// (v25) the airframe's own metal, lit by the light outside
				key = {model.airframe.rgba.empty() ? MODE_HULL_FLAT : MODE_HULL, model.airframe.rgba.empty() ? TEX_NONE : TEX_AIRFRAME, key.colour, outside};
			else if (m.compare(0, 10, "M_Hull_tex") == 0 && m.size() > 10)
			{
				key = {MODE_HULL, SHIP_TEXTURE + std::atoi(m.c_str() + 10), key.colour, outside};
				if (node_name == "EXT_WingRoots" && m == "M_Hull_tex1")
					model.corner_finish = true;	// (v21: its restored wing skins)
			}
			else if (m == "M_Hull_NoseDeck")
				key = {MODE_HULL, SHIP_TEXTURE + 1, key.colour, outside};	// the ship's tex1 (the modeller's notes)
			else if (m.compare(0, 7, "M_Hull_") == 0)
				key = {MODE_HULL_FLAT, TEX_NONE, key.colour, outside};
			const Json &attributes = prim["attributes"];
			std::vector<float> position, normal, uv, gain;
			if (!floats(attributes["POSITION"].integer(), 3, position))
				return fail("a mesh without positions");
			if (!floats(attributes["NORMAL"].integer(), 3, normal) || normal.size() != position.size())
				normal.assign(position.size(), 0.0f);
			if (!attributes["TEXCOORD_0"].exists() || !floats(attributes["TEXCOORD_0"].integer(), 2, uv) || uv.size() / 2 != position.size() / 3)
				uv.assign(position.size() / 3 * 2, 0.0f);
			if (attributes["COLOR_0"].exists() && gains(attributes["COLOR_0"].integer(), gain) && gain.size() == position.size() / 3)
				model.shaded = true;
			else
				gain.assign(position.size() / 3, 1.0f);
			std::vector<uint32_t> index;
			if (prim["indices"].exists())
			{
				if (!indices(prim["indices"].integer(), index))
					return fail("bad indices");
			}
			else
			{
				index.resize(position.size() / 3);
				for (size_t i = 0; i < index.size(); ++i)
					index[i] = static_cast<uint32_t>(i);
			}
			Batch &b = batch_for(key);
			const size_t vertices = position.size() / 3;
			if (key.mode == MODE_LOCK && vertices)
			{
				float box[4] = {uv[0], uv[1], uv[0], uv[1]};
				for (size_t v = 1; v < vertices; ++v)
				{
					box[0] = std::min(box[0], uv[v * 2]);
					box[1] = std::min(box[1], uv[v * 2 + 1]);
					box[2] = std::max(box[2], uv[v * 2]);
					box[3] = std::max(box[3], uv[v * 2 + 1]);
				}
				std::copy(box, box + 4, model.lock_uv);
			}
			for (size_t t = 0; t + 2 < index.size(); t += 3)
			{
				if (index[t] >= vertices || index[t + 1] >= vertices || index[t + 2] >= vertices)
					return fail("an index out of range");
				for (int k = 0; k < 3; ++k)
				{
					const size_t v = index[t + k];
					const float x = position[v * 3] * scale[0] + move[0], y = position[v * 3 + 1] * scale[1] + move[1],
						z = position[v * 3 + 2] * scale[2] + move[2];
					if (node_name == "EXT_NoseLip")
						model.nose = std::max(model.nose, -z);
					// glTF (x, y, z) to the seat's space: (x, y, -z).
					b.data.insert(b.data.end(), {x, y, -z, normal[v * 3], normal[v * 3 + 1], -normal[v * 3 + 2], uv[v * 2], uv[v * 2 + 1], gain[v]});
					if (wrapped)	// (build 97: the force field's skin)
					{
						field_source[outside ? 1 : 0].insert(field_source[outside ? 1 : 0].end(),
							{x, y, -z, normal[v * 3], normal[v * 3 + 1], -normal[v * 3 + 2], node_name == "CP_Glass" ? 1.0f : outside ? 0.0f : 2.0f, 1.0f});
						field_source_node[outside ? 1 : 0].push_back(static_cast<uint16_t>(n));
					}
				}
				++model.triangles;
			}
		}
	}
	// The glass last (drawn after the rest).
	std::stable_partition(model.batches.begin(), model.batches.end(), [](const Batch &b) { return b.mode != MODE_GLASS; });
	// (v25, build 100) The rear window's middle and its direction up the
	// pane: across its normal and the ship's x, upward.
	for (const Batch &b : model.batches)
		if (b.mode == MODE_GLASS && b.texture == TEX_GLASS_REAR && !b.data.empty())
		{
			std::array<float, 3> sum{}, normal{};
			const size_t n = b.data.size() / VERTEX_FLOATS;
			for (size_t v = 0; v < n; ++v)
				for (size_t c = 0; c < 3; ++c)
				{
					sum[c] += b.data[v * VERTEX_FLOATS + c] / static_cast<float>(n);
					normal[c] += b.data[v * VERTEX_FLOATS + 3 + c];
				}
			std::array<float, 3> up{0, -normal[2], normal[1]};	// normal x (1, 0, 0)
			const float l = std::sqrt(up[1] * up[1] + up[2] * up[2]);
			if (l > 1e-6f)
				up = {0, up[1] / l * (up[1] < 0 ? -1.0f : 1.0f), up[2] / l * (up[1] < 0 ? -1.0f : 1.0f)};
			else
				up = {0, 1, 0};
			model.rear_glass_centre = sum;
			model.rear_glass_up = up;
			session_log("cockpit: a rear window, %zu triangles, its middle %.2f %.2f %.2f m", n / 3, sum[0], sum[1], sum[2]);
		}
	// v25's wing roots have their own metal, not the ship's tex1: the
	// front shoulders' finish by its revision (v21 on).
	if (model.revision >= 21)
		model.corner_finish = true;
	// (Build 103) Faces whose mirror image faces the other way, turned to
	// the eye: for drawing (lit from the front) and for the force field.
	{
		size_t turned = 0;
		for (Batch &b : model.batches)
			if (b.outside)
				turned += face_mirrors_to_eye(b.data, VERTEX_FLOATS);
		const size_t field_turned = face_mirrors_to_eye(field_source[1], FIELD_FLOATS);
		if (turned || field_turned)
			session_log("cockpit: %zu faces of the outside facing the other way from their mirror image on the ship's other side turned to the eye (%zu of the force field's)",
				turned, field_turned);
	}
	find_spark_spots();
	build_force_field();
	model.loaded = true;
	session_log("cockpit: the cockpit model %s: %zu triangles in %zu draws", model.file.substr(model.file.rfind('/') + 1).c_str(),
		model.triangles, model.batches.size());
	return true;
}

// --- Made from the player's picture (the modeller's finish_preview.py, ported) -------
//
// The picture as 320 x 200 art pixels (the original's), rows from the top,
// RGBA: sampled from the picture read back from the HUD.

struct Art
{
	std::array<unsigned char, 320 * 200 * 4> rgba{};
	const unsigned char *at(int x, int y) const
	{
		return &rgba[(static_cast<size_t>(std::clamp(y, 0, 199)) * 320 + std::clamp(x, 0, 319)) * 4];
	}
};

float clip01(float v)
{
	return std::clamp(v, 0.0f, 1.0f);
}

float smooth01(float w)
{
	return w * w * (3 - 2 * w);
}

// numpy's interp: piecewise linear, clamped at the ends.
float interp(float x, const float *xs, const float *ys, int n)
{
	if (x <= xs[0])
		return ys[0];
	for (int i = 1; i < n; ++i)
		if (x <= xs[i])
			return ys[i - 1] + (ys[i] - ys[i - 1]) * (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
	return ys[n - 1];
}

struct Noise
{
	std::mt19937 engine;
	std::normal_distribution<float> normal;
	Noise(unsigned seed, float sigma) : engine(seed), normal(0.0f, sigma) {}
	float operator()() { return normal(engine); }
};

// The side castings' leading edge and the posts' strips, from the picture:
// the castings from it with the bays cleaned (painted), the posts from it as
// it is (art), as the modeller's fit_paint(template, clean) and fit_beams(.., original).
void fit_trim(const Picture &templ, const Art &painted, const Art &art, Picture &out)
{
	out = templ;
	const int W = templ.width;
	const auto px = [&](Picture &p, int x, int y) { return &p.rgba[(static_cast<size_t>(y) * W + x) * 4]; };
	const auto tp = [&](int x, int y) { return &templ.rgba[(static_cast<size_t>(y) * W + x) * 4]; };
	// The coaming's paint (from v18: the exposed sill, the front sockets and
	// the side consoles' lids) in its swatch (rows 384-411, columns
	// 384-511): the pilot's own coaming colour, the median of the shoulders'
	// body pixels (averaging over 17 and under 60: no bright edge paint or
	// black gauge pixels), with its grain at the scale of its pixels, over
	// the template's own variation.
	if (W >= 512 && templ.height >= 412)
	{
		std::array<std::vector<float>, 3> body;
		for (const int x0 : {30, 272})
			for (int y = 136; y < 146; ++y)
				for (int x = x0; x < x0 + 18; ++x)
				{
					const unsigned char *p = painted.at(x, y);
					const float luminance = (p[0] + p[1] + p[2]) / 3.0f;
					if (luminance > 17 && luminance < 60)
						for (int c = 0; c < 3; ++c)
							body[c].push_back(p[c]);
				}
		const auto median = [](std::vector<float> v) {
			std::sort(v.begin(), v.end());
			const size_t n = v.size();
			return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
		};
		if (!body[0].empty())
		{
			float tone[3], patch_median[3];
			for (int c = 0; c < 3; ++c)
			{
				tone[c] = median(body[c]);
				std::vector<float> patch;
				patch.reserve(28 * 128);
				for (int y = 384; y < 412; ++y)
					for (int x = 384; x < 512; ++x)
						patch.push_back(tp(x, y)[c]);
				patch_median[c] = median(std::move(patch));
			}
			for (int y = 0; y < 28; ++y)
				for (int x = 0; x < 128; ++x)
				{
					const unsigned char *donor = painted.at(30 + (x / 2) % 18, 136 + (y / 2) % 10);
					for (int c = 0; c < 3; ++c)
					{
						const float grain = std::clamp(donor[c] - tone[c], -13.0f, 16.0f);
						const float v = tone[c] + 3 + 0.68f * grain + 0.70f * (tp(384 + x, 384 + y)[c] - patch_median[c]);
						px(out, 384 + x, 384 + y)[c] = static_cast<unsigned char>(std::clamp(v, 0.0f, 255.0f));	// truncated, as numpy's
					}
				}
		}
	}
	// The art's bottom edge over the start of each planar casting.
	static constexpr float SPANS[5][4] = {{0, 74, 0, 38}, {76, 207, 38, 124.4f}, {210, 301, 124.4f, 200.4f}, {305, 436, 200.4f, 282}, {438, 511, 282, 320}};
	for (const auto &s : SPANS)
		for (int x = static_cast<int>(s[0]); x <= static_cast<int>(s[1]); ++x)
		{
			const float u = clip01((x - s[0] - 1) / (s[1] - s[0] - 2));
			const unsigned char *raw = painted.at(std::min(319, static_cast<int>(s[2] + (s[3] - s[2]) * u)), 199);
			for (int y = 324; y <= 336; ++y)
			{
				const float w = smooth01(clip01((y - 326) / 10.0f));
				for (int c = 0; c < 3; ++c)
					px(out, x, y)[c] = static_cast<unsigned char>(std::lround((1 - w) * raw[c] + w * tp(x, y)[c]));
			}
		}
	// One material around the centre opening: the left lip mirrored.
	for (int x = 210; x < 302; ++x)
	{
		const int left = 255 - std::abs(x - 255);
		for (int y = 327; y < 383; ++y)
		{
			const float blend = smooth01(clip01((y - 326) / 7.0f));
			for (int c = 0; c < 3; ++c)
				px(out, x, y)[c] = static_cast<unsigned char>(std::lround((1 - blend) * px(out, x, y)[c] + blend * tp(std::max(210, left), y)[c]));
		}
	}
	// The two side castings' strips (rows 0-127, 128-255): the picture's
	// outer column's colours across, fresh metal grain along.
	for (int side = 0; side < 2; ++side)
	{
		const int col = side == 0 ? 0 : 319;
		float edge[128][3], smooth[128][3];
		for (int r = 0; r < 128; ++r)
		{
			const float row = 130 + (model.revision >= 24 ? r : r - 0.5f) * 0.75f;	// (v24: no half-row offset)
			for (int c = 0; c < 3; ++c)
			{
				if (row >= 200)
				{
					const float apron = std::clamp(326 + (row - 200) * 54 / 16, 326.0f, 380.0f);
					const int a = static_cast<int>(apron);
					const float f = apron - a;
					const int cx = side == 0 ? 1 : 510;
					edge[r][c] = px(out, cx, a)[c] * (1 - f) + px(out, cx, std::min(a + 1, 511))[c] * f;
				}
				else
				{
					// interp(row, arange(200) + 0.5, column)
					const float y = std::clamp(row - 0.5f, 0.0f, 199.0f);
					const int a = static_cast<int>(y);
					const float f = y - a;
					edge[r][c] = painted.at(col, a)[c] * (1 - f) + painted.at(col, std::min(a + 1, 199))[c] * f;
				}
			}
		}
		static constexpr float KERNEL[7] = {1 / 42.0f, 4 / 42.0f, 9 / 42.0f, 14 / 42.0f, 9 / 42.0f, 4 / 42.0f, 1 / 42.0f};
		for (int r = 0; r < 128; ++r)
			for (int c = 0; c < 3; ++c)
			{
				float sum = 0;
				for (int k = 0; k < 7; ++k)
					sum += KERNEL[k] * edge[std::clamp(r + k - 3, 0, 127)][c];
				smooth[r][c] = sum;
			}
		Noise fine(1482 + side, 1.7f), chips(1482 + side + 100, 2.7f), mottling(1482 + side + 200, 1.5f);
		std::vector<float> grit(128 * 512, 0.0f);
		for (int y = 0; y < 64; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const float v = fine();
				for (int dy = 0; dy < 2; ++dy)
					for (int dx = 0; dx < 2; ++dx)
						grit[(y * 2 + dy) * 512 + x * 2 + dx] += v;
			}
		for (int y = 0; y < 32; ++y)
			for (int x = 0; x < 128; ++x)
			{
				const float v = chips();
				for (int dy = 0; dy < 4; ++dy)
					for (int dx = 0; dx < 4; ++dx)
						grit[(y * 4 + dy) * 512 + x * 4 + dx] += v;
			}
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 64; ++x)
			{
				const float v = mottling();
				for (int dy = 0; dy < 8; ++dy)
					for (int dx = 0; dx < 8; ++dx)
						grit[(y * 8 + dy) * 512 + x * 8 + dx] += v;
			}
		for (int x = 0; x < 512; ++x)
		{
			// v24: the strip's first 100 columns are the picture's own outer
			// columns (two to one, from the edge inwards: the equipment cheek
			// across the old side wall's seam, its two sides meeting at 100),
			// their rows as the edge's; the fresh grain from there.
			if (model.revision >= 24 && x < 100)
			{
				const float native_x = (100 - (x + 0.5f)) / 2;
				const float colf = std::clamp((side == 0 ? native_x : 320 - native_x) - 0.5f, 0.0f, 319.0f);
				const int ix = static_cast<int>(colf);
				const float frac = colf - ix;
				for (int r = 0; r < 128; ++r)
				{
					const float row = 130 + r * 0.75f;
					for (int c = 0; c < 3; ++c)
					{
						float sample = edge[r][c];
						if (row < 200)
						{
							const float y = std::clamp(row - 0.5f, 0.0f, 199.0f);
							const int a = static_cast<int>(y);
							const float f = y - a, b = static_cast<float>(std::min(a + 1, 199));
							const auto column = [&](int yy) { return painted.at(ix, yy)[c] * (1 - frac) + painted.at(std::min(319, ix + 1), yy)[c] * frac; };
							sample = column(a) * (1 - f) + column(static_cast<int>(b)) * f;
						}
						px(out, x, side * 128 + r)[c] = static_cast<unsigned char>(std::clamp(std::lround(sample), 0L, 255L));
					}
				}
				continue;
			}
			const float contact = std::exp(-std::max(0, x - (model.revision >= 24 ? 100 : 4)) / (model.shaded ? 16.0f : 2.7f));	// (v20: from 2.7; v24: from column 100)
			for (int r = 0; r < 128; ++r)
				for (int c = 0; c < 3; ++c)
					px(out, x, side * 128 + r)[c] = static_cast<unsigned char>(
						std::clamp(std::lround(edge[r][c] * contact + (smooth[r][c] + grit[r * 512 + x]) * (1 - contact)), 0L, 255L));
		}
	}
	// The posts (rows 256-287 port, 288-319 starboard): the struts' dark
	// face and bright bevel, the median across the picture's rows 50-105,
	// with grooves at the picture's seams.
	static constexpr int POST_SEAMS[2][8] = {{29, 43, 56, 67, 78, 88, 98, 109}, {27, 40, 53, 65, 77, 87, 98, 111}};
	constexpr float POST_MIN = -103, POST_MAX = 143;
	for (int side = 0; side < 2; ++side)
	{
		std::vector<std::array<std::array<float, 3>, 32>> profiles;
		for (int y = 50; y < 106; ++y)
		{
			std::vector<int> index;
			for (int x = side * 160; x < (side + 1) * 160; ++x)
				if (art.at(x, y)[3] > 127)
					index.push_back(x);
			if (index.size() < 2)
				continue;
			if (side)
				std::reverse(index.begin(), index.end());
			const int n = static_cast<int>(index.size());
			int ridge = -1;
			for (int i = 0; i < n; ++i)
			{
				const unsigned char *p = art.at(index[i], y);
				if (i > n * 0.58f && (p[0] + p[1] + p[2]) / 3.0f >= 70)
				{
					ridge = i;
					break;
				}
			}
			if (ridge < 0)
				ridge = static_cast<int>(std::lround(0.78f * n));
			ridge = std::clamp(ridge, 1, n - 1);
			std::array<std::array<float, 3>, 32> profile;
			for (int j = 0; j < 24; ++j)
			{
				const int i = static_cast<int>(std::lround(j * (ridge - 1) / 23.0f));
				for (int c = 0; c < 3; ++c)
					profile[j][c] = art.at(index[i], y)[c];
			}
			for (int j = 0; j < 8; ++j)
			{
				const int i = static_cast<int>(std::lround(ridge + j * (n - 1 - ridge) / 7.0f));
				for (int c = 0; c < 3; ++c)
					profile[24 + j][c] = art.at(index[i], y)[c];
			}
			profiles.push_back(profile);
		}
		if (profiles.empty())
			continue;	// no struts in the picture: the template's strips stay
		float median[32][3];
		std::vector<float> values(profiles.size());
		for (int j = 0; j < 32; ++j)
			for (int c = 0; c < 3; ++c)
			{
				for (size_t k = 0; k < profiles.size(); ++k)
					values[k] = profiles[k][j][c];
				std::sort(values.begin(), values.end());
				const size_t m = values.size();
				median[j][c] = m % 2 ? values[m / 2] : (values[m / 2 - 1] + values[m / 2]) / 2;
			}
		float grooves[512] = {};
		std::vector<float> centres;
		for (float c = POST_SEAMS[side][0] - 14.0f; c > POST_MIN - 14; c -= 14)
			centres.push_back(c);
		for (const int c : POST_SEAMS[side])
			centres.push_back(static_cast<float>(c));
		for (float c = POST_SEAMS[side][7] + 11.0f; c < POST_MAX + 11; c += 11)
			centres.push_back(c);
		for (int x = 0; x < 512; ++x)
		{
			const float station = POST_MIN + (POST_MAX - POST_MIN) * x / 511.0f;
			for (const float c : centres)
			{
				const float a = (station - c) / 0.62f, b = (station - c - 1.05f) / 0.64f;
				grooves[x] += -16 * std::exp(-a * a) + 6 * std::exp(-b * b);
			}
		}
		Noise grain_noise(672 + side, 1.55f);
		std::vector<float> grain(32 * 512);
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 128; ++x)
			{
				const float v = grain_noise();
				for (int dy = 0; dy < 2; ++dy)
					for (int dx = 0; dx < 4; ++dx)
						grain[(y * 2 + dy) * 512 + x * 4 + dx] = v;
			}
		for (int j = 0; j < 32; ++j)
		{
			const float inside = clip01((j - 1) / 2.0f) * clip01((23 - j) / 2.0f);
			for (int x = 0; x < 512; ++x)
				for (int c = 0; c < 3; ++c)
					px(out, x, 256 + 32 * side + j)[c] = static_cast<unsigned char>(
						std::clamp(std::lround(median[j][c] + grain[j * 512 + x] + inside * grooves[x]), 0L, 255L));
		}
	}
	// v21: the narrow front shoulders (the swatch's columns 384-466) take
	// the grain and palette of the upper wall beside them, the port side
	// casting's strip (rows 6-18, every other column from 65), feathered
	// back into the socket enamel over the last 15 columns (the model's
	// fit_paint, revision 21; done after the strips, as hers is, from the
	// fitted ones).
	if (model.corner_finish && W >= 512 && templ.height >= 412)
		for (int y = 384; y < 412; ++y)
			for (int x = 384; x < 467; ++x)
			{
				const float weight = clip01((467 - x) / 15.0f);
				const unsigned char *rail = px(out, 65 + 2 * (x - 384), 6 + (y - 384) % 13);
				unsigned char *o = px(out, x, y);
				for (int c = 0; c < 3; ++c)
					o[c] = static_cast<unsigned char>(std::lround(o[c] * (1 - weight) + rail[c] * weight));
			}
}

// The two equipment bays without their painted slider and handle (the model
// has them in 3D), and the joint by the secondary screen mirrored from the
// port side's. clean's alpha: how much of it replaces the live picture (0
// on the live gauges, which stay live).
void clean_bays(const Art &art, Picture &clean)
{
	clean.width = 320;
	clean.height = 200;
	clean.rgba.assign(art.rgba.begin(), art.rgba.end());
	for (size_t i = 3; i < clean.rgba.size(); i += 4)
		clean.rgba[i] = 0;
	const auto px = [&](int x, int y) { return &clean.rgba[(static_cast<size_t>(y) * 320 + x) * 4]; };
	float adjacent[3];
	for (int c = 0; c < 3; ++c)
	{
		std::vector<int> v;
		for (int y = 185; y < 197; ++y)
			for (int x = 38; x < 41; ++x)
				v.push_back(art.at(x, y)[c]);
		std::sort(v.begin(), v.end());
		adjacent[c] = (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2.0f;
	}
	static constexpr float METAL[3] = {52, 54, 61};
	float tone[3];
	for (int c = 0; c < 3; ++c)
		tone[c] = 0.35f * adjacent[c] + 0.65f * METAL[c];
	Noise grain(1995, 1.85f);
	std::vector<float> noise(200 * 320);
	for (float &n : noise)
		n = grain();
	static constexpr float DIST[5] = {0, 10, 22, 32, 40}, FIRST[5] = {180, 174, 169, 165, 164};
	for (int x = 0; x < 320; ++x)
	{
		const int distance = std::min(x, 319 - x);
		const int limit = x < 160 ? 43 : 38;
		const float first = interp(static_cast<float>(distance), DIST, FIRST, 5);
		for (int y = std::max(0, static_cast<int>(first) - 3); y < 200; ++y)
		{
			const float w = smooth01(clip01((limit - distance) / 5.0f) * clip01((y - first + 3) / 5.0f));
			if (w <= 0)
				continue;
			unsigned char *o = px(x, y);
			for (int c = 0; c < 3; ++c)
			{
				const float restored = tone[c] + noise[y * 320 + x] + (190 - y) * 0.07f;
				o[c] = static_cast<unsigned char>(std::clamp((1 - w) * art.at(x, y)[c] + w * restored, 0.0f, 255.0f));
			}
			o[3] = 255;
		}
	}
	// v20: the ledge in the side walls' vertical mounting frame (a level
	// edge on that angled wall is a sloping line in the picture), and one
	// dark shoulder in place of the old stepped flange's image, painted over
	// the outer 43 columns each side below row 126.
	if (model.shaded)
	{
		Noise fleck_noise(2030, 2.0f);
		std::vector<float> fleck(101 * 161);
		for (float &n : fleck)
			n = fleck_noise();
		static constexpr float SHOULDER[3] = {25, 29, 33};
		for (int y = 0; y < 200; ++y)
			for (int x = 0; x < 320; ++x)
			{
				const float s = std::min(x + 0.5f, 319.5f - x);
				const float weight = clip01((43 - s) / 7) * clip01((y - 126) / 5.0f);
				if (weight <= 0)
					continue;
				const float depth = 0.61836f / ((160 - s) / 142 + 0.28f);
				const float z = 0.025f + (66.5625f - y - 0.5f) * 0.008450704225352114f * depth;
				const float lip = model.revision >= 24 ? smooth01(clip01((0.482f - (depth - 0.075f)) / 0.085f))	// (v24: a softer lip)
					: clip01((0.449f - (depth - 0.075f)) / 0.005f);
				const float level = 25 * std::exp(-0.5f * ((z + 0.407f) / 0.012f) * ((z + 0.407f) / 0.012f));
				const float brow = clip01((z + 0.385f) / 0.055f);
				const float f = fleck[static_cast<size_t>(y / 2) * 161 + static_cast<size_t>(x / 2)];
				unsigned char *o = px(x, y);
				for (int c = 0; c < 3; ++c)
				{
					const float paint = (tone[c] + noise[y * 320 + x] + lip * level) * (1 - brow) + (SHOULDER[c] + f) * brow;
					o[c] = static_cast<unsigned char>(std::clamp(std::lround(o[c] * (1 - weight) + paint * weight), 0L, 255L));
				}
				o[3] = 255;
			}
		// v24: the picture's outermost 4 columns each side, from row 145
		// down, towards the mean of that paint and its mirror's across the
		// picture (the two sides of the cheek's joint alike), the outermost
		// most.
		if (model.revision >= 24)
		{
			const auto paint_at = [&](int x, int y, int c) {
				const float s = std::min(x + 0.5f, 319.5f - x);
				const float depth = 0.61836f / ((160 - s) / 142 + 0.28f);
				const float z = 0.025f + (66.5625f - y - 0.5f) * 0.008450704225352114f * depth;
				const float lip = smooth01(clip01((0.482f - (depth - 0.075f)) / 0.085f));
				const float level = 25 * std::exp(-0.5f * ((z + 0.407f) / 0.012f) * ((z + 0.407f) / 0.012f));
				const float brow = clip01((z + 0.385f) / 0.055f);
				const float f = fleck[static_cast<size_t>(y / 2) * 161 + static_cast<size_t>(x / 2)];
				return (tone[c] + noise[y * 320 + x] + lip * level) * (1 - brow) + (SHOULDER[c] + f) * brow;
			};
			for (int i = 0; i < 4; ++i)
			{
				const float w = (1 - i / 4.0f) * (1 - i / 4.0f);
				for (const int x : {i, 319 - i})
					for (int y = 145; y < 200; ++y)
					{
						unsigned char *o = px(x, y);
						for (int c = 0; c < 3; ++c)
						{
							const float mean = (paint_at(x, y, c) + paint_at(319 - x, y, c)) * 0.5f;
							o[c] = static_cast<unsigned char>(std::clamp(std::lround((1 - w) * o[c] + w * mean), 0L, 255L));
						}
						o[3] = 255;
					}
			}
		}
	}
	// v31: a margin of the native cast metal outside the access lamps (the
	// left of the picture, below row 142, up to the lamps at column 43),
	// from the clean strip outboard of the lens bevels (columns 36-40)
	// clear of the painted lock, feathered in from column 21.5. It reaches
	// the side wall's strip too, which is cut from this picture.
	if (model.revision >= 31)
		for (int y = 143; y < 200; ++y)
			for (int x = 22; x < 43; ++x)
			{
				const float m = smooth01(clip01((x - 21.5f) / 10.5f)) * smooth01(clip01((y - 142) / 6.0f));
				if (m <= 0)
					continue;
				const unsigned char *donor = art.at(x < 36 ? 36 + (35 - x) % 5 : x, y);
				unsigned char *o = px(x, y);
				for (int c = 0; c < 3; ++c)
					o[c] = static_cast<unsigned char>(std::clamp(std::lround(o[c] * (1 - m) + donor[c] * m), 0L, 255L));
				o[3] = 255;
			}
	for (int y = 179; y < 200; ++y)
		for (int x = 186; x < 207; ++x)
		{
			const float w = clip01((y - 179) / 12.0f) * clip01((x - 186) / 5.0f) * clip01((207 - x) / 4.0f);
			if (w <= 0)
				continue;
			const float source = 2 * 162.4f - (x + 0.5f) - 0.5f;
			const int i = static_cast<int>(std::floor(source));
			const float stress = source - i;
			unsigned char *o = px(x, y);
			for (int c = 0; c < 3; ++c)
			{
				const float port = (1 - stress) * art.at(i, y)[c] + stress * art.at(i + 1, y)[c];
				o[c] = static_cast<unsigned char>(std::lround((1 - w) * art.at(x, y)[c] + w * port));
			}
			o[3] = 255;
		}
	// The live gauges stay live (the modeller's notes: their updates over the
	// cleaned picture); the LOCK has its own face.
	static constexpr float LIVE[9][4] = {
		{69, 130.5f, 134, 139}, {189.5f, 130.5f, 255, 139}, {154, 130, 173, 152}, {138.1f, 151.1f, 186.7f, 191.7f},
		{63, 150.5f, 120, 193.5f}, {202.5f, 150.5f, 263.5f, 193.5f}, {44.5f, 151.5f, 55.5f, 158.5f}, {44, 161.5f, 55, 168.5f},
		{43, 171.5f, 54.5f, 178.5f}};
	for (const auto &r : LIVE)
		for (int y = std::max(0, static_cast<int>(r[1])); y < std::min(200, static_cast<int>(std::ceil(r[3]))); ++y)
			for (int x = std::max(0, static_cast<int>(r[0])); x < std::min(320, static_cast<int>(std::ceil(r[2]))); ++x)
				px(x, y)[3] = 0;
}

// The picture, read back from the HUD, as art pixels.
void take_picture(const std::vector<unsigned char> &pixels, int width, int height)
{
	Art art;
	for (int y = 0; y < 200; ++y)
		for (int x = 0; x < 320; ++x)
		{
			const int sx = std::min(width - 1, static_cast<int>((x + 0.5f) * width / 320));
			const int sy = std::min(height - 1, static_cast<int>((y + 0.5f) * height / 200));
			std::memcpy(&art.rgba[(static_cast<size_t>(y) * 320 + x) * 4], &pixels[(static_cast<size_t>(sy) * width + sx) * 4], 4);
		}
	clean_bays(art, model.clean);
	Art painted;
	std::memcpy(painted.rgba.data(), model.clean.rgba.data(), painted.rgba.size());
	fit_trim(model.trim_template, painted, art, model.trim_fitted);
	model.art_ready = true;
	model.art_uploaded = false;
}

