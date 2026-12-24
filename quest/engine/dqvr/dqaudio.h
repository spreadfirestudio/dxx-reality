/* Descent Quest: sounds placed in the mine heard from where they are
 * (build 70). See dqaudio.cpp. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Each frame (digi_sync_sounds): where the viewer is (world axes, game
 * units). Directions are worked out from it, the head's offset from it and
 * the head's orientation (dqvr_head_world). */
void dqaudio_listener(const float pos[3]);
/* Where a sound is (world axes, game units) and how muffled (0 clear .. 1:
 * heard round corners, by how much further its way through the mine is than
 * the straight line). For a sound object (so) about to start or playing on
 * channel (or -1); with so null, for the next one-shot sound started, until
 * dqaudio_place_done(). */
void dqaudio_place(const void *so, int channel, const float pos[3], float muffle);
void dqaudio_place_done(void);
/* A channel has started a sound, for sound object so (or null): whether it
 * is heard from where it is. If so, Rebirth leaves its panning centred and
 * registers dqaudio_effect and dqaudio_effect_done for it with SDL_mixer. */
int dqaudio_channel_started(int channel, const void *so);
/* Whether a channel's sound is heard from where it is (its panning left
 * centred). */
int dqaudio_spatial(int channel);
/* SDL_mixer's per-channel effect (Mix_EffectFunc_t, Mix_EffectDone_t):
 * signed 16-bit stereo, in place, on the audio thread. */
void dqaudio_effect(int channel, void *stream, int len, void *udata);
void dqaudio_effect_done(int channel, void *udata);
/* For the performance log, since the last call: the most sounds heard from
 * where they are at once, milliseconds spent working them out, seconds of
 * sound. Returns the number of values written (at most n). */
int dqaudio_take_stats(double *out, int n);
/* For the session log: what the spatial sound is running on. */
const char *dqaudio_status(void);

#ifdef __cplusplus
}
#endif
