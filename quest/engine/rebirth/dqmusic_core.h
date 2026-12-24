/*
 * Descent Quest: the game's own music played live. The core, apart from
 * Rebirth (dqmusic.cpp is the glue; tools/hosttest/music_check.cpp tries it
 * on the player's own files).
 *
 * Build 107 played Descent's songs (HMI's MIDI, .hmp) as a Sound Blaster
 * did: an OPL3 FM synthesizer (libADLMIDI) with the hog's own instrument
 * banks. Playtest (build 108): "the in-built music player is very soft, I can
 * barely hear it, and it also sounds very very different from the original,
 * not very good - almost like totally different sounds. can we make it
 * better? If needed check what other ports including DXX-Rebirth has done".
 * The music players know is the General MIDI one: the SC-55 recordings (Rebirth's
 * music pack) are the songs played on a Roland Sound Canvas, and Rebirth
 * itself, on a computer, turns each .hmp into a standard MIDI file (its
 * hmp2mid) for the system's General MIDI synthesizer (Windows' GS
 * wavetable, FluidSynth, Timidity), as DOSBox, ScummVM and the Doom ports do
 * with a SoundFont. So from build 108: the songs as Rebirth's hmp2mid makes
 * them (ported below, from the bytes), on FluidSynth (LGPL 2.1+, the SoundFont
 * synthesizer those ports use) with GeneralUser GS (S. Christian Collins;
 * free to use in software, see its LICENSE), a General MIDI and Roland GS
 * SoundFont made to sound like the Sound Canvas, with its author's reverb and
 * chorus settings for FluidSynth. The SoundFont is in the app; the songs come
 * from the player's own hog.
 */
#pragma once

#include <fluidsynth.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace descentquest_music {

// The SoundFont (in the app's assets; beside the tools when testing).
constexpr const char *SOUNDFONT = "GeneralUser-GS.sf2";

// FluidSynth's gain: the songs about as loud as the recordings are at the
// same music volume (music_check against Rebirth's SC-55 pack, the first
// minute of each: their median within a decibel; the recordings are each
// brought up to full scale, so songs differ either way by up to 7 dB).
constexpr double GAIN = 0.6;

// (Build 110; playtest: the synthesized music is "too low, can you please
// calibrate the volume on the generated music so it's the same as the
// pre-recorded music by default? no reason for them to be different")
// Build 108 matched the songs' median RMS; but the ear goes by loudness, and
// the songs differ either way. Measured as loudness (ITU-R BS.1770, LUFS:
// ffmpeg's ebur128, the whole of one pass) against each song's SC-55
// recording on the developer's machine (music_check's WAVs), each song is brought to
// its recording's loudness: decibels over GAIN, by file name (game data's
// names only, as the textures' tables). The title song and level 1's were 3
// to 3.4 dB softer than their recordings, game10's 8.5. Songs not in the
// table (Descent 2's, a mission's own) get the table's median, so they come
// out as loud as a typical recording. Checked: every song within 0.5 dB of
// its recording. Build 111: measured again with the tone below (it adds
// about 1.5 dB of loudness; two rounds, every song within 0.5 dB again). The
// limiter takes the peaks past full scale: over 3 dB of limiting at most
// 4.2% of a song's time (endlevel's, 2.7 before the tone), game02 3.0%,
// game06 2.2%, the rest under 2%.
struct song_level
{
	const char *name;
	float decibels;
};
constexpr song_level SONG_LEVELS[] = {
	{"descent.hmp", 1.4f}, {"briefing.hmp", 2.2f}, {"endlevel.hmp", -0.5f}, {"endgame.hmp", 0.7f}, {"credits.hmp", -0.1f},
	{"game01.hmp", 0.7f}, {"game02.hmp", -1.2f}, {"game03.hmp", -0.9f}, {"game04.hmp", -0.7f}, {"game05.hmp", -2.7f},
	{"game06.hmp", 0.7f}, {"game07.hmp", -4.8f}, {"game08.hmp", -2.3f}, {"game09.hmp", -2.5f}, {"game10.hmp", 7.6f},
	{"game11.hmp", -2.8f}, {"game12.hmp", -1.9f}, {"game13.hmp", -1.5f}, {"game14.hmp", -4.6f}, {"game15.hmp", 4.1f},
	{"game16.hmp", 2.4f}, {"game17.hmp", -3.7f}, {"game18.hmp", -1.1f}, {"game19.hmp", 2.1f}, {"game20.hmp", 2.8f},
	{"game21.hmp", -2.9f}, {"game22.hmp", -4.5f},
};
constexpr float SONG_LEVEL_OTHERS = -0.9f;	// (the table's median)

// FluidSynth's gain for a song (its file name, any case, any folder before it).
inline double song_gain(const std::string &song)
{
	const size_t slash = song.find_last_of("/\\:");
	const std::string base = slash == std::string::npos ? song : song.substr(slash + 1);
	float decibels = SONG_LEVEL_OTHERS;
	for (const song_level &l : SONG_LEVELS)
	{
		const std::string_view n{l.name};
		if (n.size() == base.size() && std::equal(n.begin(), n.end(), base.begin(), [](char a, char b) {
				return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
			}))
		{
			decibels = l.decibels;
			break;
		}
	}
	return GAIN * std::pow(10.0, decibels / 20.0);
}

// A peak limiter after the music volume (dqmusic.cpp's hook): at that level
// a few drum hits go past full scale (up to 7 dB, game21); the gain comes
// down at once to keep them under CEILING and goes back up over RELEASE_SECONDS
// seconds, rather than clipping them. CEILING is under the master gain's
// knee (dqmusic.cpp), which then leaves the music as it is.
struct limiter
{
	static constexpr float CEILING = 0.84f, RELEASE_SECONDS = 0.06f;
	float gain = 1, step = 0;
	void set_rate(const int rate)
	{
		step = 1 - std::exp(-1.0f / (RELEASE_SECONDS * static_cast<float>(rate)));
	}
	// One frame (both channels, at full scale's level), limited.
	void process(float &left, float &right)
	{
		const float peak = std::max(std::fabs(left), std::fabs(right));
		const float wanted = peak > CEILING ? CEILING / peak : 1.0f;
		gain = wanted < gain ? wanted : gain + (wanted - gain) * step;
		left *= gain;
		right *= gain;
	}
};

// (Build 111; playtest: "the midi music sounds ok but is a little thin, is
// there a way to give it a bit more oomph/thicker bass?") Measured against
// the SC-55 recordings (third-octave bands, every song, at equal loudness):
// the synthesizer already has as much bass as they do (2 to 3 dB more under
// 100 Hz), and 2 to 3.5 dB less top (6 to 16 kHz). So: a low shelf for body
// where the headset's speakers can play it (BASS_DB below BASS_HZ, more than
// the recordings have, as asked), and a high shelf giving back the
// recordings' air (TREBLE_DB above TREBLE_HZ). Two biquads a channel
// (Robert Bristow-Johnson's shelves, slope 1), before the limiter. The song
// levels (SONG_LEVELS) are measured with them.
struct tone
{
	static constexpr double BASS_HZ = 160, BASS_DB = 4.0, TREBLE_HZ = 7000, TREBLE_DB = 2.5;
	struct biquad
	{
		float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
		float z1[2] = {}, z2[2] = {};
		void shelf(const bool low, const double hz, const double db, const int rate)
		{
			const double A = std::pow(10.0, db / 40), w = 2 * 3.14159265358979 * hz / rate;
			const double c = std::cos(w), alpha = std::sin(w) / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * alpha;
			const double k = low ? -1 : 1;	// (the cookbook's signs: low shelf, high shelf)
			const double B0 = A * ((A + 1) + k * (A - 1) * c + sa), B1 = -2 * k * A * ((A - 1) + k * (A + 1) * c),
				B2 = A * ((A + 1) + k * (A - 1) * c - sa), A0 = (A + 1) - k * (A - 1) * c + sa,
				A1 = 2 * k * ((A - 1) - k * (A + 1) * c), A2 = (A + 1) - k * (A - 1) * c - sa;
			b0 = static_cast<float>(B0 / A0);
			b1 = static_cast<float>(B1 / A0);
			b2 = static_cast<float>(B2 / A0);
			a1 = static_cast<float>(A1 / A0);
			a2 = static_cast<float>(A2 / A0);
			z1[0] = z1[1] = z2[0] = z2[1] = 0;
		}
		float run(const float x, const int ch)
		{
			const float y = b0 * x + z1[ch];	// (transposed direct form II)
			z1[ch] = b1 * x - a1 * y + z2[ch];
			z2[ch] = b2 * x - a2 * y;
			return y;
		}
	};
	biquad bass, treble;
	void set_rate(const int rate)
	{
		bass.shelf(true, BASS_HZ, BASS_DB, rate);
		treble.shelf(false, TREBLE_HZ, TREBLE_DB, rate);
	}
	void process(float &left, float &right)
	{
		left = treble.run(bass.run(left, 0), 0);
		right = treble.run(bass.run(right, 1), 1);
	}
};

// A file in a hog (Descent's DHF archive: "DHF", then each file's name in 13
// bytes, its size in 4, its bytes), by name, any case; empty if not there.
// (music_check's: the game reads its files through PhysFS.)
inline std::vector<uint8_t> read_from_hog(const char *hog_path, const char *wanted)
{
	std::vector<uint8_t> out;
	FILE *const f = std::fopen(hog_path, "rb");
	if (!f)
		return out;
	char magic[3];
	if (std::fread(magic, 1, 3, f) == 3 && std::memcmp(magic, "DHF", 3) == 0)
		for (unsigned char header[17]; std::fread(header, 1, 17, f) == 17;)
		{
			char name[14] = {};
			std::memcpy(name, header, 13);
			const int32_t size = static_cast<int32_t>(header[13] | header[14] << 8 | header[15] << 16 | static_cast<uint32_t>(header[16]) << 24);
			if (size < 0)
				break;
			bool same = true;
			for (size_t i = 0;; ++i)
			{
				if (std::tolower(static_cast<unsigned char>(name[i])) != std::tolower(static_cast<unsigned char>(wanted[i])))
				{
					same = false;
					break;
				}
				if (!name[i])
					break;
			}
			if (same)
			{
				out.resize(static_cast<size_t>(size));
				if (size && std::fread(out.data(), 1, out.size(), f) != out.size())
					out.clear();
				break;
			}
			if (std::fseek(f, size, SEEK_CUR) != 0)
				break;
		}
	std::fclose(f);
	return out;
}

namespace detail {

inline uint32_t le32(const std::vector<uint8_t> &d, size_t at)
{
	return d[at] | d[at + 1] << 8 | d[at + 2] << 16 | static_cast<uint32_t>(d[at + 3]) << 24;
}

inline void be32(std::vector<uint8_t> &out, size_t at, uint32_t v)
{
	out[at] = static_cast<uint8_t>(v >> 24);
	out[at + 1] = static_cast<uint8_t>(v >> 16);
	out[at + 2] = static_cast<uint8_t>(v >> 8);
	out[at + 3] = static_cast<uint8_t>(v);
}

// One HMP track as a MIDI track's events (Rebirth's hmptrk2mid, with bounds
// checked): HMP's delta times (7 bits a byte, least significant first, the
// last byte's top bit set) as MIDI's (most significant first, the top bit
// set on all but the last); events as they are, the status left out when it
// repeats (running status); up to the end-of-track meta event.
inline bool track(const uint8_t *data, const int size, std::vector<uint8_t> &out)
{
	const uint8_t *const end = data + size;
	uint8_t last = 0;
	while (data < end)
	{
		if (data[0] & 0x80)
			out.push_back(data[0] & 0x7f);
		else
		{
			int n = 1;
			while (data + n < end && (data[n] & 0x80) == 0)
				if (++n == 4)
					return false;
			if (data + n >= end)
				return false;
			for (int k = 0; k <= n; ++k)
				out.push_back(static_cast<uint8_t>((data[n - k] & 0x7f) | (k != n ? 0x80 : 0)));
			data += n;
		}
		if (++data >= end)
			return false;
		if (data[0] == 0xff)
		{
			if (data + 3 > end || data + 3 + data[2] > end)
				return false;
			out.insert(out.end(), data, data + 3 + data[2]);
			if (data[1] == 0x2f)
				return true;
			data += 3 + data[2];
			continue;
		}
		const uint8_t status = data[0];
		if (!(status & 0x80))
			return false;
		const int length = ((status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0) ? 2 : ((status & 0xf0) == 0xf0 ? 0 : 3);
		if (!length || data + length > end)
			return false;
		if (status != last)
			out.push_back(status);
		out.insert(out.end(), data + 1, data + length);
		data += length;
		last = status;
	}
	return true;
}

}

// A song (.hmp's bytes) as a standard MIDI file, as Rebirth's hmp2mid makes
// it (hmp_open's reading, then its conversion): format 1, a tempo track
// (0x188000 us a quarter) and HMP's tracks after its first, the division
// 1.6 times HMP's tempo. Empty if it isn't one.
inline std::vector<uint8_t> hmp_to_midi(const std::vector<uint8_t> &hmp)
{
	std::vector<uint8_t> out;
	if (hmp.size() < 0x308 || std::memcmp(hmp.data(), "HMIMIDIP", 8) != 0)
		return out;
	const uint32_t tracks = detail::le32(hmp, 0x30);
	if (tracks < 1 || tracks > 32)
		return out;
	const int32_t tempo = static_cast<int32_t>(detail::le32(hmp, 0x38));
	std::vector<std::pair<size_t, int>> where;
	for (size_t at = 0x308, i = 0; i < tracks; ++i)
	{
		if (at + 12 > hmp.size())
			return out;
		const int length = static_cast<int>(detail::le32(hmp, at + 4)) - 12;
		at += 12;
		if (length < 0 || at + static_cast<size_t>(length) > hmp.size())
			return out;
		where.emplace_back(at, length);
		at += static_cast<size_t>(length);
	}
	const int16_t division = static_cast<int16_t>(tempo * 1.6);
	out = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1,
		static_cast<uint8_t>(tracks >> 8), static_cast<uint8_t>(tracks),
		static_cast<uint8_t>(static_cast<uint16_t>(division) >> 8), static_cast<uint8_t>(division),
		'M', 'T', 'r', 'k', 0, 0, 0, 11, 0, 0xff, 0x51, 0x03, 0x18, 0x80, 0x00, 0, 0xff, 0x2f, 0};
	for (size_t i = 1; i < where.size(); ++i)
	{
		const size_t header = out.size();
		out.insert(out.end(), {'M', 'T', 'r', 'k', 0, 0, 0, 0});
		if (!detail::track(hmp.data() + where[i].first, where[i].second, out))
			return {};
		detail::be32(out, header + 4, static_cast<uint32_t>(out.size() - header - 8));
	}
	return out;
}

// The synthesizer's settings: the output's rate; the songs timed by the
// samples rendered (the player runs inside fluid_synth_write_*); GeneralUser
// GS's author's reverb and chorus for FluidSynth (its README, 3.0.2, on the
// FDN reverb they were tuned with); one core; no audio driver of its own
// (SDL_mixer's music hook takes the samples).
inline fluid_settings_t *make_settings(const double rate)
{
	fluid_settings_t *const s = new_fluid_settings();
	if (!s)
		return nullptr;
	fluid_settings_setnum(s, "synth.sample-rate", rate);
	fluid_settings_setnum(s, "synth.gain", GAIN);
	fluid_settings_setint(s, "synth.cpu-cores", 1);
	fluid_settings_setint(s, "synth.polyphony", 128);
	fluid_settings_setstr(s, "player.timing-source", "sample");
	fluid_settings_setint(s, "synth.reverb.active", 1);
	fluid_settings_setstr(s, "synth.reverb.engine", "fdn");
	fluid_settings_setnum(s, "synth.reverb.damp", 0.3);
	fluid_settings_setnum(s, "synth.reverb.level", 0.7);
	fluid_settings_setnum(s, "synth.reverb.room-size", 0.5);
	fluid_settings_setnum(s, "synth.reverb.width", 0.8);
	fluid_settings_setint(s, "synth.chorus.active", 1);
	fluid_settings_setnum(s, "synth.chorus.depth", 3.6);
	fluid_settings_setnum(s, "synth.chorus.level", 0.55);
	fluid_settings_setint(s, "synth.chorus.nr", 4);
	fluid_settings_setnum(s, "synth.chorus.speed", 0.36);
	return s;
}

// The synthesizer with the SoundFont, read through `open` and the rest (the
// game: SDL's, which read the app's assets; the tool: stdio's); null if it
// can't be made or the SoundFont not read.
struct file_callbacks
{
	fluid_sfloader_callback_open_t open;
	fluid_sfloader_callback_read_t read;
	fluid_sfloader_callback_seek_t seek;
	fluid_sfloader_callback_close_t close;
	fluid_sfloader_callback_tell_t tell;
};

inline fluid_synth_t *make_synth(fluid_settings_t *const settings, const file_callbacks *const files, const char *const soundfont)
{
	fluid_synth_t *const synth = new_fluid_synth(settings);
	if (!synth)
		return nullptr;
	if (files)
	{
		fluid_sfloader_t *const loader = new_fluid_defsfloader(settings);
		if (!loader || fluid_sfloader_set_callbacks(loader, files->open, files->read, files->seek, files->tell, files->close) != FLUID_OK)
		{
			if (loader)
				delete_fluid_sfloader(loader);
			delete_fluid_synth(synth);
			return nullptr;
		}
		fluid_synth_add_sfloader(synth, loader);	// (the synth owns it now)
	}
	if (fluid_synth_sfload(synth, soundfont, 1) == FLUID_FAILED)
	{
		delete_fluid_synth(synth);
		return nullptr;
	}
	return synth;
}

}
