/*
 * Descent Quest: the game's own music played live (build 107; from build
 * 108 on General MIDI: dqmusic.cpp, dqmusic_core.h), and the sound's master
 * gain (build 108).
 */
#pragma once

namespace dcx {

/* Play a song (.hmp, by its name in the game's files) on the synthesizer,
 * repeating or not, through SDL_mixer's music hook: false if it can't (not a
 * song, no SoundFont), for Rebirth to try its own way. */
bool descentquest_music_play_hmp(const char *filename, int loop);
/* Stop it (the hook taken off), and log what it cost. */
void descentquest_music_stop();
/* (Build 157) Fade the song the synthesizer is playing down to silence over
 * so many seconds (it stays "playing" until stopped; the next song or a stop
 * ends it): false if the synthesizer isn't playing one. Only for the
 * shareware's escape (songs.cpp). */
bool descentquest_music_fade_out(float seconds);
/* Rebirth's music volume (0..16 from build 108); paused (1), playing (0),
 * or switched (-1). */
void descentquest_music_set_volume(int rebirth_volume);
void descentquest_music_pause(int how);
/* Whether a song is on the synthesizer now. */
bool descentquest_music_hooked();
/* Whether a music pack's recordings are there (Rebirth's add-ons). */
bool descentquest_recorded_music_available();
/* Whether songs are played on the synthesizer: chosen (Options, Sound &
 * music), or no recordings. */
bool descentquest_music_synthesized();

/* The master gain (build 108): everything SDL_mixer mixes doubled, eased
 * below full scale (SDL_mixer's post-mix), so the sound effects' and the
 * music's volumes, set half as loud, have room above their old top. */
void descentquest_audio_master_install();
/* SDL_mixer's volume (0..128) for the sound effects' volume (Rebirth's,
 * 0..16): Rebirth's square law, halved for the master gain. */
int descentquest_effects_mix_volume(int rebirth_volume);

}
