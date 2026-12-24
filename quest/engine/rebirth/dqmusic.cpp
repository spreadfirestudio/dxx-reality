/*
 * Descent Quest: the game's own music, played live (dqmusic_core.h says
 * what and how: from build 108 General MIDI, FluidSynth with GeneralUser GS;
 * build 107 played them on an OPL3 FM synthesizer). Rebirth's side: a song
 * (.hmp) handed over by digi_mixer_music.cpp is read through PhysFS, made a
 * standard MIDI file as Rebirth's hmp2mid makes it, and played through
 * SDL_mixer's music hook; songs.cpp plays a song's .hmp in place of a
 * recording when the synthesizer is chosen (Options, Sound & music) or no
 * recordings are there. The SoundFont is read from the app's assets (SDL's
 * files read them on Android) on a thread of its own as the sound starts, so
 * nothing waits for it; a song asked for before then starts once it is read.
 * Also (build 108) the sound's master gain (descentquest_audio_master).
 * Built only with CPPFLAGS=-DDXX_DESCENTQUEST.
 */
#if defined(DXX_DESCENTQUEST)

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL.h>
#include <SDL_mixer.h>

#include "quest/engine/rebirth/dqmusic.h"
#include "quest/engine/rebirth/dqmusic_core.h"
#include "dqvr.h"
#include "physfsx.h"

namespace dcx {

namespace {

// --- The SoundFont, through SDL's files (the app's assets on Android) -------

void *sf_open(const char *name)
{
	return SDL_RWFromFile(name, "rb");
}

int sf_read(void *buffer, fluid_long_long_t count, void *handle)
{
	if (count <= 0)
		return FLUID_OK;
	return SDL_RWread(static_cast<SDL_RWops *>(handle), buffer, 1, static_cast<size_t>(count)) == static_cast<size_t>(count) ? FLUID_OK : FLUID_FAILED;
}

int sf_seek(void *handle, fluid_long_long_t offset, int origin)
{
	const int whence = origin == SEEK_CUR ? RW_SEEK_CUR : origin == SEEK_END ? RW_SEEK_END : RW_SEEK_SET;
	return SDL_RWseek(static_cast<SDL_RWops *>(handle), offset, whence) < 0 ? FLUID_FAILED : FLUID_OK;
}

int sf_close(void *handle)
{
	return SDL_RWclose(static_cast<SDL_RWops *>(handle)) == 0 ? FLUID_OK : FLUID_FAILED;
}

fluid_long_long_t sf_tell(void *handle)
{
	return SDL_RWtell(static_cast<SDL_RWops *>(handle));
}

// The master gain (build 108; descentquest_audio_master below): everything
// SDL_mixer mixes doubled after the mix, eased into full scale past KNEE.
constexpr float MASTER = 2.0f, KNEE = 0.85f;

// --- The state -------------------------------------------------------------

// play, stop and the loading thread take `control`; the hook (SDL_mixer's
// audio thread) runs only while hooked, and Mix_HookMusic waits for it to
// finish before it changes the hook, so it never meets a change half made.
std::mutex control;
fluid_settings_t *settings = nullptr;
fluid_synth_t *synth = nullptr;
fluid_player_t *player = nullptr;
bool loading_started = false, load_failed = false;
int out_rate = 0, out_channels = 0;
Uint16 out_format = 0;
bool hooked = false;	// a song playing, or waiting for the SoundFont
struct
{
	std::vector<uint8_t> midi;
	int loop = 0;
	std::string name;
	bool waiting = false;
} pending;
std::atomic<bool> paused{false};
// (Build 157) A fade-out (descentquest_music_fade_out, only for the
// shareware's escape): of how many frames, how many left; off for every
// other song (start_locked and stop_locked turn it off).
std::atomic<bool> fading{false};
std::atomic<int64_t> fade_frames{1}, fade_left{0};
std::atomic<float> volume{0.5f};	// Rebirth's music volume (0..16) as a fraction (before the master gain)
std::atomic<int64_t> render_ns{0}, rendered_frames{0};
std::string playing;	// the song (for the log)
std::vector<float> scratch;
descentquest_music::limiter limit;	// (the hook's)
descentquest_music::tone shape;	// (build 111; the hook's)

void log_line(const char *format, ...) __attribute__((format(printf, 1, 2)));
void log_line(const char *format, ...)
{
	char line[512];
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	dqvr_log(line);
}

// SDL_mixer's music hook (its audio thread, the device locked): the song's
// next samples, at the music volume; silence while paused, while the
// SoundFont is read, and after a song that doesn't repeat has ended (its
// reverb dying away first).
void hook(void *, Uint8 *stream, int len)
{
	const int bytes_per_sample = SDL_AUDIO_BITSIZE(out_format) / 8;
	const int samples = len / std::max(bytes_per_sample, 1);	// (both channels)
	if (!player || paused.load(std::memory_order_relaxed))
	{
		SDL_memset(stream, 0, static_cast<size_t>(len));
		return;
	}
	// (Build 157) A fade-out done: silence, the synthesizer no longer run.
	const bool fade = fading.load(std::memory_order_acquire);
	int64_t left = fade ? fade_left.load(std::memory_order_relaxed) : 0;
	if (fade && left <= 0)
	{
		SDL_memset(stream, 0, static_cast<size_t>(len));
		return;
	}
	const auto started = std::chrono::steady_clock::now();
	const int frames = samples / std::max(out_channels, 1);
	scratch.resize(static_cast<size_t>(samples));
	if (fluid_synth_write_float(synth, frames, scratch.data(), 0, 2, scratch.data(), 1, 2) != FLUID_OK)
		std::fill(scratch.begin(), scratch.end(), 0.0f);
	// At the level it will have after the master gain, limited, then
	// halved for it.
	const float g = volume.load(std::memory_order_relaxed) * MASTER;
	const float fade_total = static_cast<float>(std::max<int64_t>(fade_frames.load(std::memory_order_relaxed), 1));
	for (int i = 0; i + 1 < samples; i += 2)
	{
		float l = scratch[static_cast<size_t>(i)] * g, r = scratch[static_cast<size_t>(i) + 1] * g;
		if (fade)
		{
			// (Build 157) Down to silence along the square of what is left.
			const float f = left > 0 ? static_cast<float>(left) / fade_total : 0.0f;
			l *= f * f;
			r *= f * f;
			if (left > 0)
				--left;
		}
		shape.process(l, r);	// (build 111: body and air, dqmusic_core.h's tone)
		limit.process(l, r);
		scratch[static_cast<size_t>(i)] = l / MASTER;
		scratch[static_cast<size_t>(i) + 1] = r / MASTER;
	}
	if (fade)
		fade_left.store(left, std::memory_order_relaxed);
	if (out_format == AUDIO_F32SYS)
	{
		float *const out = reinterpret_cast<float *>(stream);
		for (int i = 0; i < samples; ++i)
			out[i] = std::clamp(scratch[static_cast<size_t>(i)], -1.0f, 1.0f);
	}
	else
	{
		int16_t *const out = reinterpret_cast<int16_t *>(stream);
		for (int i = 0; i < samples; ++i)
			out[i] = static_cast<int16_t>(std::lround(std::clamp(scratch[static_cast<size_t>(i)], -1.0f, 1.0f) * 32767.0f));
	}
	render_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count(), std::memory_order_relaxed);
	rendered_frames.fetch_add(frames, std::memory_order_relaxed);
}

// What the last song cost, into the log, as the next starts or music stops.
void log_last()
{
	const int64_t frames = rendered_frames.exchange(0), ns = render_ns.exchange(0);
	if (playing.empty() || frames <= 0 || out_rate <= 0)
		return;
	const double seconds = static_cast<double>(frames) / out_rate;
	log_line("music: %s: %.0f s played, synthesizing it %.2f%% of a core", playing.c_str(), seconds, 100.0 * (static_cast<double>(ns) * 1e-9) / seconds);
}

// (control held) The song off: the hook taken off (it doesn't run after
// this), the player gone, the synthesizer's notes cut.
void stop_locked()
{
	pending.waiting = false;
	if (!hooked)
		return;
	Mix_HookMusic(nullptr, nullptr);
	hooked = false;
	fading.store(false, std::memory_order_release);	// (build 157; the hook is off)
	if (player)
	{
		fluid_player_stop(player);
		delete_fluid_player(player);
		player = nullptr;
		fluid_synth_system_reset(synth);
	}
	log_last();
	playing.clear();
}

// (control held, the SoundFont read) A song on: a player for it, the hook on.
bool start_locked(const std::vector<uint8_t> &midi, const int loop, const std::string &name)
{
	player = new_fluid_player(synth);
	if (!player || fluid_player_add_mem(player, midi.data(), midi.size()) != FLUID_OK)
	{
		log_line("music: %s not played: the synthesizer took no song", name.c_str());
		if (player)
			delete_fluid_player(player);
		player = nullptr;
		return false;
	}
	fluid_player_set_loop(player, loop ? -1 : 1);
	// (Build 110) As loud as the song's recording (dqmusic_core.h's SONG_LEVELS).
	fluid_synth_set_gain(synth, static_cast<float>(descentquest_music::song_gain(name)));
	fluid_player_play(player);
	limit = {};
	limit.set_rate(out_rate);
	shape.set_rate(out_rate);
	fading.store(false, std::memory_order_release);	// (build 157: every song starts unfaded; the hook is off)
	playing = name;
	render_ns = 0;
	rendered_frames = 0;
	log_line("music: %s, synthesized%s, %+.1f dB as its recording", name.c_str(), loop ? ", repeating" : "",
		20 * std::log10(descentquest_music::song_gain(name) / descentquest_music::GAIN));
	Mix_HookMusic(&hook, nullptr);	// (locks the audio device: the hook isn't running meanwhile)
	hooked = true;
	return true;
}

// (control held) The synthesizer made and the SoundFont read on a thread of
// its own (reading about 32 MB takes a moment); then the song asked for
// meanwhile, if any, started.
void start_loading_locked()
{
	if (loading_started)
		return;
	loading_started = true;
	std::thread([] {
		const auto started = std::chrono::steady_clock::now();
		fluid_settings_t *const s = descentquest_music::make_settings(out_rate);
		static const descentquest_music::file_callbacks files{&sf_open, &sf_read, &sf_seek, &sf_close, &sf_tell};
		fluid_synth_t *const made = s ? descentquest_music::make_synth(s, &files, descentquest_music::SOUNDFONT) : nullptr;
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		const std::lock_guard<std::mutex> lock(control);
		if (!made)
		{
			load_failed = true;
			if (s)
				delete_fluid_settings(s);
			log_line("music: the SoundFont %s not read: no synthesized music", descentquest_music::SOUNDFONT);
			if (pending.waiting)
			{
				pending.waiting = false;
				hooked = false;
			}
			return;
		}
		settings = s;
		synth = made;
		log_line("music: the synthesizer: FluidSynth %s, %s, %d Hz, read in %.0f ms", fluid_version_str(), descentquest_music::SOUNDFONT, out_rate, ms);
		if (pending.waiting)
		{
			pending.waiting = false;
			hooked = false;
			start_locked(pending.midi, pending.loop, pending.name);
			pending.midi.clear();
		}
	}).detach();
}

}

bool descentquest_music_play_hmp(const char *const filename, const int loop)
{
	descentquest_music_stop();
	std::vector<uint8_t> hmp;
	{
		auto &&[f, error] = PHYSFSX_openReadBuffered(filename);
		(void)error;
		if (!f)
			return false;
		const PHYSFS_sint64 length = PHYSFS_fileLength(f);
		if (length <= 0 || length > (1 << 20))
			return false;
		hmp.resize(static_cast<size_t>(length));
		if (PHYSFS_readBytes(f, hmp.data(), hmp.size()) != length)
			return false;
	}
	auto midi = descentquest_music::hmp_to_midi(hmp);
	if (midi.empty())
	{
		log_line("music: %s isn't a song the synthesizer reads", filename);
		return false;
	}
	const std::lock_guard<std::mutex> lock(control);
	if (load_failed)
		return false;
	if (!out_rate)
	{
		int channels = 0;
		if (!Mix_QuerySpec(&out_rate, &out_format, &channels) || channels != 2 || (out_format != AUDIO_S16SYS && out_format != AUDIO_F32SYS))
		{
			log_line("music: the mixer's output (%d Hz, format 0x%x, %d channels) isn't one the synthesizer writes", out_rate, out_format, channels);
			out_rate = 0;
			return false;
		}
		out_channels = channels;
	}
	if (!synth)
	{
		start_loading_locked();
		pending.midi = std::move(midi);
		pending.loop = loop;
		pending.name = filename;
		pending.waiting = true;
		hooked = true;	// (as far as Rebirth knows, playing)
		return true;
	}
	return start_locked(midi, loop, filename);
}

void descentquest_music_stop()
{
	const std::lock_guard<std::mutex> lock(control);
	stop_locked();
}

bool descentquest_music_fade_out(const float seconds)
{
	const std::lock_guard<std::mutex> lock(control);
	// (Build 157) Only a song the synthesizer is playing (not one still
	// waiting for the SoundFont): the caller stops anything else outright.
	if (!hooked || !player || pending.waiting || out_rate <= 0)
		return false;
	if (fading.load(std::memory_order_acquire))
		return true;	// (already fading)
	const int64_t frames = std::max<int64_t>(1, static_cast<int64_t>(seconds * static_cast<float>(out_rate)));
	fade_frames.store(frames, std::memory_order_relaxed);
	fade_left.store(frames, std::memory_order_relaxed);
	fading.store(true, std::memory_order_release);	// (the hook reads the two above after this)
	log_line("music: %s faded out over %.1f s", playing.c_str(), seconds);
	return true;
}

void descentquest_music_set_volume(const int rebirth_volume)
{
	// Build 108: 0..16, 8 as loud as build 107's top (the master gain doubles it).
	volume = std::clamp(rebirth_volume, 0, 16) / 16.0f;
}

void descentquest_music_pause(const int how)
{
	if (how < 0)
		paused = !paused;
	else
		paused = how != 0;
}

bool descentquest_music_hooked()
{
	const std::lock_guard<std::mutex> lock(control);
	return hooked;
}

bool descentquest_recorded_music_available()
{
	// A music pack (Rebirth's d1xr-sc55-music.dxa, d1xr-opl3-music.dxa):
	// the title song recorded.
	for (const char *const name : {"descent.ogg", "descent.flac", "descent.mp3"})
	{
		char buffer[16];
		std::snprintf(buffer, sizeof(buffer), "%s", name);	// (PHYSFSX_exists_ignorecase may change its case)
		if (PHYSFSX_exists_ignorecase(buffer))
			return true;
	}
	return false;
}

bool descentquest_music_synthesized()
{
	return !dqvr_settings_for_edit()->music_recorded || !descentquest_recorded_music_available();
}

// --- The master gain (build 108) -------------------------------------------

namespace {

// Everything SDL_mixer mixes (sounds, music) is set half as loud as before
// and doubled here (MASTER, above), so the volumes can go up to twice their
// old top (playtest: the sliders' "baseline ... more in the middle so there is
// room to both increase and decrease"). Above KNEE of full scale it is eased
// into full scale rather than clipped.

inline float master(float x)
{
	x *= MASTER;
	const float a = std::fabs(x);
	if (a <= KNEE)
		return x;
	const float y = KNEE + (1 - KNEE) * std::tanh((a - KNEE) / (1 - KNEE));
	return x < 0 ? -y : y;
}

void postmix(void *, Uint8 *stream, int len)
{
	int rate = 0, channels = 0;
	Uint16 format = 0;
	if (!Mix_QuerySpec(&rate, &format, &channels))
		return;
	if (format == AUDIO_F32SYS)
	{
		float *const s = reinterpret_cast<float *>(stream);
		for (int i = 0, n = len / 4; i < n; ++i)
			s[i] = master(s[i]);
	}
	else if (format == AUDIO_S16SYS)
	{
		int16_t *const s = reinterpret_cast<int16_t *>(stream);
		for (int i = 0, n = len / 2; i < n; ++i)
			s[i] = static_cast<int16_t>(std::lround(master(s[i] * (1.0f / 32768.0f)) * 32767.0f));
	}
}

}

void descentquest_audio_master_install()
{
	Mix_SetPostMix(&postmix, nullptr);
}

int descentquest_effects_mix_volume(const int rebirth_volume)
{
	// Rebirth's: 64 of SDL_mixer's 128 at its top, 8, as the square of the
	// volume; halved for the master gain, and on past 8 (up to 16: 128).
	const int v = std::clamp(rebirth_volume, 0, 16);
	return v ? std::max(1, (v * v * 32 + 32) / 64) : 0;
}

}

#endif
