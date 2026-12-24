// Descent Quest: sounds placed in the mine heard from where they are
// (build 70).
//
// Rebirth gives each sound a volume (by its way through the mine: round
// corners it is fainter) and a pan, left to right, by the angle from the
// ship's right. In the headset that's flat: your head doesn't count, and
// ahead, behind, above and below all sound alike. Here sounds placed in the
// mine (robots, their shots, explosions, doors, the reactor, lava, fans)
// are heard from their direction as seen from your head, through an HRTF
// (how a head and ears change a sound from each direction: Steam Audio's,
// Apache 2.0, loaded at run time as libphonon.so), and muffled when they
// come round corners. Music, and your own ship's sounds (your guns, hits,
// pickups, warnings: nothing placed, or placed on your ship), stay as
// Rebirth pans them; so does everything in Descent's own look.
//
// How: Rebirth tells dqaudio where each placed sound is (dqaudio_place,
// from digiobj.cpp: sound objects as they start and each frame, one-shot
// sounds as they start) and where the viewer is (dqaudio_listener, each
// frame). Each frame the direction of each one playing is worked out from
// the head's place and turn (dqvr_head_world), for the audio thread. A
// channel heard so has its panning left centred and dqaudio_effect
// registered with SDL_mixer (digi_mixer.cpp): on the audio thread it takes
// the channel's sound (stereo, both sides alike), muffles it (a gentle
// low-pass), and renders it for the two ears in blocks of BLOCK samples
// (Steam Audio works in whole blocks; SDL_mixer hands over any length): the
// sound is a block late, 5.8 ms. Rebirth's volume (SDL_mixer's distance
// effect) is a plain gain, before or after alike.
#include "dqaudio.h"
#include "dqvr.h"

#include <phonon.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "dqaudio", __VA_ARGS__)
#else
#include <cstdio>
#define LOGI(...) (std::fprintf(stderr, "dqaudio: " __VA_ARGS__), std::fputc('\n', stderr))
#endif

namespace {

constexpr int CHANNELS = 64;	// SDL_mixer channels Rebirth may use (its bitset's size)
constexpr int RATE = 44100;	// Rebirth's mixer rate (digi_mixer.cpp)
constexpr int BLOCK = 256;	// samples a block: the delay added
// Placed on your own ship (closer than this, game units: 0.7 m): as Rebirth
// pans it.
constexpr float OWN_SHIP = 2.5f;
// Muffled fully: a low-pass at MUFFLED_HZ (none when clear: CLEAR_HZ).
constexpr float CLEAR_HZ = 20000, MUFFLED_HZ = 1000;
// Rebirth's pan puts a sound ahead at half its level in each ear (a linear
// pan: 1 - p, p). The HRTF renders one ahead at about its level in each:
// GAIN brings the two to the same loudness on average round the head
// (measured, t19).
constexpr float GAIN = 0.65f;

// Steam Audio, loaded at run time (if missing, sounds stay as Rebirth pans
// them).
struct Phonon
{
	decltype(&iplContextCreate) contextCreate = nullptr;
	decltype(&iplHRTFCreate) hrtfCreate = nullptr;
	decltype(&iplBinauralEffectCreate) binauralCreate = nullptr;
	decltype(&iplBinauralEffectReset) binauralReset = nullptr;
	decltype(&iplBinauralEffectApply) binauralApply = nullptr;
	IPLContext context = nullptr;
	IPLHRTF hrtf = nullptr;
	IPLAudioSettings audio{RATE, BLOCK};
};
Phonon phonon;
enum class State { untried, ready, failed };
State state = State::untried;
std::string status = "not started";

struct Channel
{
	// Set on the game thread before the effect is registered; read on the
	// audio thread.
	std::atomic<bool> spatial{false};
	// Where it is heard from: a direction in the head's frame (Steam Audio's
	// axes: x right, y up, z behind) and how muffled (0..1). Written each
	// frame on the game thread, read on the audio thread (a torn read mixes
	// two frames' values: harmless).
	std::atomic<float> dx{0}, dy{0}, dz{-1}, muffle{0};
	// Game thread: where it is, and its sound object.
	float pos[3] = {};
	const void *so = nullptr;
	// Audio thread: the block being gathered, the block being played out
	// (rendered a block ago), the low-pass's state.
	IPLBinauralEffect effect = nullptr;
	std::array<float, BLOCK> in{}, left{}, right{};
	int fill = 0;
	float low = 0, cut = 1;
	float sx = 0, sy = 0, sz = -1;	// the direction the last block was rendered from
};
std::array<Channel, CHANNELS> channels;

// Game thread: where sound objects are (before they start), the next
// one-shot's place, the viewer's place.
struct Place
{
	float pos[3];
	float muffle;
};
std::unordered_map<const void *, Place> objects;
bool one_shot_pending = false;
Place one_shot{};
float listener[3] = {};

// Statistics (the audio thread adds, the performance log takes).
std::atomic<long long> dsp_ns{0}, samples{0};
std::atomic<int> most_spatial{0};

bool load()
{
	if (state != State::untried)
		return state == State::ready;
	state = State::failed;
	void *lib = dlopen("libphonon.so", RTLD_NOW | RTLD_LOCAL);
	if (!lib)
	{
		status = std::string("Steam Audio not found (") + dlerror() + "): sounds as Rebirth pans them";
		LOGI("%s", status.c_str());
		return false;
	}
	auto get = [lib](auto &f, const char *name) {
		f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name));
		return f != nullptr;
	};
	if (!get(phonon.contextCreate, "iplContextCreate") || !get(phonon.hrtfCreate, "iplHRTFCreate") ||
		!get(phonon.binauralCreate, "iplBinauralEffectCreate") || !get(phonon.binauralReset, "iplBinauralEffectReset") ||
		!get(phonon.binauralApply, "iplBinauralEffectApply"))
	{
		status = "Steam Audio found, but not its functions: sounds as Rebirth pans them";
		LOGI("%s", status.c_str());
		return false;
	}
	IPLContextSettings cs{};
	cs.version = STEAMAUDIO_VERSION;
	if (phonon.contextCreate(&cs, &phonon.context) != IPL_STATUS_SUCCESS)
	{
		status = "Steam Audio wouldn't start: sounds as Rebirth pans them";
		LOGI("%s", status.c_str());
		return false;
	}
	IPLHRTFSettings hs{};
	hs.type = IPL_HRTFTYPE_DEFAULT;
	hs.volume = 1.0f;
	hs.normType = IPL_HRTFNORMTYPE_NONE;
	if (phonon.hrtfCreate(phonon.context, &phonon.audio, &hs, &phonon.hrtf) != IPL_STATUS_SUCCESS)
	{
		status = "Steam Audio's HRTF wouldn't load: sounds as Rebirth pans them";
		LOGI("%s", status.c_str());
		return false;
	}
	state = State::ready;
	status = "Steam Audio " + std::to_string(STEAMAUDIO_VERSION_MAJOR) + "." + std::to_string(STEAMAUDIO_VERSION_MINOR) + "." +
		std::to_string(STEAMAUDIO_VERSION_PATCH) + ", its own HRTF, " + std::to_string(BLOCK) + "-sample blocks";
	LOGI("%s", status.c_str());
	return true;
}

// The direction from the head to pos, in Steam Audio's axes, and whether
// it's far enough from the viewer to be heard from there.
bool direction(const float pos[3], float out[3])
{
	const float v[3] = {pos[0] - listener[0], pos[1] - listener[1], pos[2] - listener[2]};
	if (v[0] * v[0] + v[1] * v[1] + v[2] * v[2] < OWN_SHIP * OWN_SHIP)
		return false;
	float rows[9], offset[3];
	if (!dqvr_head_world(rows, offset))
		return false;
	const float d[3] = {v[0] - offset[0], v[1] - offset[1], v[2] - offset[2]};
	// Descent's head axes: right, up, forward; Steam Audio's: right, up,
	// behind.
	const float x = d[0] * rows[0] + d[1] * rows[1] + d[2] * rows[2];
	const float y = d[0] * rows[3] + d[1] * rows[4] + d[2] * rows[5];
	const float z = d[0] * rows[6] + d[1] * rows[7] + d[2] * rows[8];
	const float len = std::sqrt(x * x + y * y + z * z);
	if (!(len > 1e-4f))
		return false;
	out[0] = x / len;
	out[1] = y / len;
	out[2] = -z / len;
	return true;
}

void aim(Channel &c, const float pos[3], float muffle)
{
	std::copy(pos, pos + 3, c.pos);
	float d[3];
	if (direction(pos, d))
	{
		c.dx.store(d[0], std::memory_order_relaxed);
		c.dy.store(d[1], std::memory_order_relaxed);
		c.dz.store(d[2], std::memory_order_relaxed);
	}
	c.muffle.store(std::clamp(muffle, 0.0f, 1.0f), std::memory_order_relaxed);
}

// The low-pass's coefficient for a muffle (one pole: y += k (x - y)).
float cut_for(float muffle)
{
	const float hz = CLEAR_HZ * std::pow(MUFFLED_HZ / CLEAR_HZ, muffle);
	return 1 - std::exp(-2 * 3.14159265f * hz / RATE);
}

}	// namespace

extern "C" {

void dqaudio_listener(const float pos[3])
{
	// Steam Audio loaded (and its HRTF) as play starts, not at the first
	// sound placed (a pause then would be heard and seen), in our look.
	if (state == State::untried && !dqvr_classic())
	{
		const auto t0 = std::chrono::steady_clock::now();
		if (load())
		{
			status += ", loaded in " + std::to_string(static_cast<int>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count())) + " ms";
			LOGI("%s", status.c_str());
		}
	}
	std::copy(pos, pos + 3, listener);
	// Turn every placed sound playing to the head as it is now (the head and
	// ship turn and move between a one-shot's start and its end).
	int n = 0;
	for (auto &c : channels)
		if (c.spatial.load(std::memory_order_relaxed))
		{
			aim(c, c.pos, c.muffle.load(std::memory_order_relaxed));
			++n;
		}
	int was = most_spatial.load(std::memory_order_relaxed);
	while (n > was && !most_spatial.compare_exchange_weak(was, n))
		;
}

void dqaudio_place(const void *so, int channel, const float pos[3], float muffle)
{
	if (!so)
	{
		one_shot_pending = true;
		std::copy(pos, pos + 3, one_shot.pos);
		one_shot.muffle = muffle;
		return;
	}
	auto &p = objects[so];
	std::copy(pos, pos + 3, p.pos);
	p.muffle = muffle;
	if (channel >= 0 && channel < CHANNELS && channels[channel].so == so && channels[channel].spatial.load(std::memory_order_relaxed))
		aim(channels[channel], pos, muffle);
}

void dqaudio_place_done(void)
{
	one_shot_pending = false;
}

int dqaudio_channel_started(int channel, const void *so)
{
	if (channel < 0 || channel >= CHANNELS)
		return 0;
	auto &c = channels[channel];
	c.spatial.store(false);
	c.so = nullptr;
	if (dqvr_classic() || !dqvr_settings()->spatial_sound)	// (build 105: Sound & music's 3D sound off)
		return 0;
	const Place *p = nullptr;
	if (so)
	{
		const auto it = objects.find(so);
		if (it != objects.end())
			p = &it->second;
	}
	else if (one_shot_pending)
		p = &one_shot;
	if (!p)
		return 0;
	float d[3];
	if (!direction(p->pos, d))
		return 0;	// on your own ship, or no head yet
	if (!load())
		return 0;
	if (!c.effect)
	{
		IPLBinauralEffectSettings es{phonon.hrtf};
		if (phonon.binauralCreate(phonon.context, &phonon.audio, &es, &c.effect) != IPL_STATUS_SUCCESS)
		{
			c.effect = nullptr;
			return 0;
		}
	}
	// A fresh start (the effect isn't registered yet: the audio thread
	// doesn't touch it).
	phonon.binauralReset(c.effect);
	c.in.fill(0);
	c.left.fill(0);
	c.right.fill(0);
	c.fill = 0;
	c.low = 0;
	c.cut = cut_for(p->muffle);
	c.sx = d[0];
	c.sy = d[1];
	c.sz = d[2];
	c.so = so;
	aim(c, p->pos, p->muffle);
	c.spatial.store(true);
	return 1;
}

int dqaudio_spatial(int channel)
{
	return channel >= 0 && channel < CHANNELS && channels[channel].spatial.load(std::memory_order_relaxed) && !dqvr_classic() &&
		dqvr_settings()->spatial_sound;
}

void dqaudio_effect(int channel, void *stream, int len, void *)
{
	if (channel < 0 || channel >= CHANNELS)
		return;
	auto &c = channels[channel];
	if (!c.spatial.load(std::memory_order_acquire) || !c.effect)
		return;
	const auto t0 = std::chrono::steady_clock::now();
	auto *s = static_cast<int16_t *>(stream);
	const int frames = len / 4;
	const float target = cut_for(c.muffle.load(std::memory_order_relaxed));
	for (int i = 0; i < frames; ++i)
	{
		// Rebirth's panning is centred: both sides alike.
		float x = (s[i * 2] + s[i * 2 + 1]) * (0.5f / 32768);
		c.low += c.cut * (x - c.low);
		c.in[c.fill] = c.low;
		const float l = c.left[c.fill] * GAIN, r = c.right[c.fill] * GAIN;
		s[i * 2] = static_cast<int16_t>(std::clamp(l * 32768.0f, -32768.0f, 32767.0f));
		s[i * 2 + 1] = static_cast<int16_t>(std::clamp(r * 32768.0f, -32768.0f, 32767.0f));
		if (++c.fill == BLOCK)
		{
			c.fill = 0;
			// The next block's direction: eased a little towards where it is
			// now (a frame's turn at a time, never jumps), the low-pass
			// towards its muffle.
			float tx = c.dx.load(std::memory_order_relaxed), ty = c.dy.load(std::memory_order_relaxed), tz = c.dz.load(std::memory_order_relaxed);
			c.sx += 0.5f * (tx - c.sx);
			c.sy += 0.5f * (ty - c.sy);
			c.sz += 0.5f * (tz - c.sz);
			const float n = std::sqrt(c.sx * c.sx + c.sy * c.sy + c.sz * c.sz);
			if (n > 1e-3f)
			{
				c.sx /= n;
				c.sy /= n;
				c.sz /= n;
			}
			else
			{
				c.sx = tx;
				c.sy = ty;
				c.sz = tz;
			}
			c.cut += 0.5f * (target - c.cut);
			IPLBinauralEffectParams params{};
			params.direction = {c.sx, c.sy, c.sz};
			params.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
			params.spatialBlend = 1.0f;
			params.hrtf = phonon.hrtf;
			float *in[1] = {c.in.data()};
			float *out[2] = {c.left.data(), c.right.data()};
			IPLAudioBuffer ib{1, BLOCK, in}, ob{2, BLOCK, out};
			phonon.binauralApply(c.effect, &params, &ib, &ob);
		}
	}
	dsp_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
	samples.fetch_add(frames, std::memory_order_relaxed);
}

void dqaudio_effect_done(int channel, void *)
{
	if (channel >= 0 && channel < CHANNELS)
		channels[channel].spatial.store(false);
}

int dqaudio_take_stats(double *out, int n)
{
	const double v[3] = {static_cast<double>(most_spatial.exchange(0)), dsp_ns.exchange(0) / 1e6, samples.exchange(0) / static_cast<double>(RATE)};
	const int k = std::min(n, 3);
	std::copy(v, v + k, out);
	return k;
}

const char *dqaudio_status(void)
{
	return status.c_str();
}

}	// extern "C"
