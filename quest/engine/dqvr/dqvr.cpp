// Descent Quest: OpenXR for D1X-Rebirth on Meta Quest. See dqvr.h.
//
// The OpenXR loader (libopenxr_loader.so, packaged in the APK) is opened with
// dlopen, so nothing here links against it directly. All OpenXR functions are
// fetched through xrGetInstanceProcAddr.

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES

#include "dqvr.h"
#include "dqaudio.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <jni.h>
#include <dlfcn.h>
#include <android/log.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <SDL_system.h>
#include <SDL_rwops.h>
#define DQ_READS_ASSETS 1	/* (build 122) the cockpit model read from the APK's assets (dqcockpit3d_load.inc) */

#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <deque>
#include <set>
#include <random>
#include <unordered_map>
#include <cctype>
#include <cerrno>
#include <dirent.h>
#include <zlib.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>	/* (build 125) which headset: ro.product.device */
#endif
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <sys/stat.h>
#include <time.h>

#define LOG_TAG "DescentQuest"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#ifndef GL_FRAMEBUFFER_SRGB_EXT
#define GL_FRAMEBUFFER_SRGB_EXT 0x8DB9
#endif

// The fixed-function emulation that Rebirth draws through (quest/engine/dqgl).
extern "C" {
void dqgl_MatrixMode(GLenum mode);
void dqgl_LoadMatrixf(const GLfloat *m);
void dqgl_set_haze(int on, const GLfloat color[3], GLfloat start, GLfloat distance, GLfloat strength,
	GLfloat scale_x, GLfloat scale_y);
void dqgl_set_haze_glow(int on);
void dqgl_set_mark_emissive(int on);
void dqgl_set_emissive(GLfloat strength);
void dqgl_set_texture_upscale(int factor);
void dqgl_upload_upscaled(int most);
void dqgl_upload_upscaled_within(int most, float ms);
int dqgl_flat_pending(void);
void dqgl_set_pixel_lights(int count, const GLfloat *lights);
void dqgl_set_pixel_lighting(GLfloat most);
void dqgl_set_bump(GLfloat bump, GLfloat shine);
void dqgl_set_detail_distance(GLfloat full, GLfloat none);
int dqgl_background_pending(void);
void dqgl_set_texture_material(GLuint texture, int material);
void dqgl_set_world_up(GLfloat x, GLfloat y, GLfloat z);
void dqgl_set_corners(int count, const GLfloat *planes);
void dqgl_set_pixel_light_exclusion(GLfloat x, GLfloat y, GLfloat z, GLfloat radius);
void dqgl_set_corner_strength(GLfloat strength);
void dqgl_set_sprite(int on, GLfloat pull);
void dqgl_set_surface(int surface);
void dqgl_set_surface_strength(GLfloat strength);
void dqgl_set_time(GLfloat seconds);
void dqgl_set_classic(int on);
void dqgl_set_model_textures(int on);
void dqgl_set_clip_plane(int on, const GLfloat plane[4]);
void dqgl_set_edges(int count, const GLfloat *planes, const GLfloat *lights, const GLuint *textures, GLfloat reach);
void dqgl_set_edge_ends(const GLfloat *lines, const GLfloat *end_lights);
void dqgl_set_next_frame(GLuint next, GLfloat progress, int motion);
void dqgl_keep_frames(int on);
void dqgl_prepare_frame_motion(GLuint a, GLuint b);
void dqgl_set_edge_colours(const GLfloat *rgb);
void dqgl_set_edge_tint(GLfloat r, GLfloat g, GLfloat b);
void dqgl_set_probe(int mask);
unsigned dqgl_upload_count(void);
void dqgl_set_volume(GLfloat strength, int sphere);
void dqgl_set_eye_shift(GLfloat x, GLfloat y);
void dqgl_set_feather(GLfloat texels);
void dqgl_set_disc(GLfloat cx, GLfloat cy, GLfloat rx, GLfloat ry, GLfloat soft);
void dqgl_set_seamless(int on);
void dqgl_set_disc_glow(GLfloat width, GLfloat strength, GLfloat limb);
void dqgl_set_picture(int on);
void dqgl_set_sky(int on);
void dqgl_set_seams(int count, const GLfloat *planes, const GLfloat *maps, GLfloat reach, GLuint texture);
int dqgl_take_stats(double *out, int n);
void dqgl_set_flat_art(int mode);
void dqgl_set_flat_plain(int which);
void dqgl_set_flat_target(int on);
void dqgl_set_viewport_scale(GLfloat scale, GLint dx, GLint dy);
}

namespace {

constexpr GLenum DQGL_MODELVIEW = 0x1700, DQGL_PROJECTION = 0x1701;

// Textures enlarged in the background put in place per frame, at most (in
// 256x256 textures' worth: a 512x512 sprite frame counts as four).
constexpr int UPSCALED_PER_FRAME = 8;
// While a level warms up in the dark (build 90): three times as many.
constexpr int WARMUP_UPSCALED_PER_FRAME = 24;
// And the time a frame may spend on them (build 92): in play, 2 ms (a frame
// has 11.1 ms, the game's thread uses about 6); in the warm-up, in the dark,
// 30 (the count above is the limit there).
constexpr float UPSCALED_MS_PER_FRAME = 2.0f, WARMUP_UPSCALED_MS_PER_FRAME = 30.0f;

// Rebirth's near and far planes, in world units.
constexpr float NEAR_PLANE = 0.1f, FAR_PLANE = 5000.0f;

// The build's number (CMakeLists.txt: GitHub Actions' run number).
#ifndef DQ_BUILD_NUMBER
#define DQ_BUILD_NUMBER 0
#endif

// --- OpenXR function table -------------------------------------------------

PFN_xrGetInstanceProcAddr pxrGetInstanceProcAddr = nullptr;

#define DQVR_XR_FUNCTIONS(X) \
	X(xrEnumerateInstanceExtensionProperties) \
	X(xrCreateInstance) \
	X(xrDestroyInstance) \
	X(xrGetInstanceProperties) \
	X(xrGetSystem) \
	X(xrGetSystemProperties) \
	X(xrEnumerateViewConfigurationViews) \
	X(xrGetOpenGLESGraphicsRequirementsKHR) \
	X(xrCreateSession) \
	X(xrDestroySession) \
	X(xrBeginSession) \
	X(xrEndSession) \
	X(xrRequestExitSession) \
	X(xrCreateReferenceSpace) \
	X(xrEnumerateSwapchainFormats) \
	X(xrCreateSwapchain) \
	X(xrEnumerateSwapchainImages) \
	X(xrAcquireSwapchainImage) \
	X(xrWaitSwapchainImage) \
	X(xrReleaseSwapchainImage) \
	X(xrPollEvent) \
	X(xrWaitFrame) \
	X(xrBeginFrame) \
	X(xrEndFrame) \
	X(xrLocateViews) \
	X(xrLocateSpace) \
	X(xrCreateActionSpace) \
	X(xrResultToString) \
	X(xrRequestDisplayRefreshRateFB) \
	X(xrEnumerateDisplayRefreshRatesFB) \
	X(xrStringToPath) \
	X(xrCreateActionSet) \
	X(xrCreateAction) \
	X(xrSuggestInteractionProfileBindings) \
	X(xrAttachSessionActionSets) \
	X(xrSyncActions) \
	X(xrGetActionStateFloat) \
	X(xrGetActionStateBoolean) \
	X(xrGetActionStateVector2f) \
	X(xrGetActionStatePose) \
	X(xrApplyHapticFeedback) \
	X(xrCreateFoveationProfileFB) \
	X(xrDestroyFoveationProfileFB) \
	X(xrUpdateSwapchainFB) \
	X(xrPathToString) \
	X(xrEnumeratePerformanceMetricsCounterPathsMETA) \
	X(xrSetPerformanceMetricsStateMETA) \
	X(xrQueryPerformanceMetricsCounterMETA)

#define DQVR_DECLARE(name) PFN_##name p##name = nullptr;
DQVR_XR_FUNCTIONS(DQVR_DECLARE)
#undef DQVR_DECLARE

void load_functions(XrInstance instance)
{
#define DQVR_LOAD(name) \
	if (pxrGetInstanceProcAddr(instance, #name, reinterpret_cast<PFN_xrVoidFunction *>(&p##name)) != XR_SUCCESS) \
		p##name = nullptr;
	DQVR_XR_FUNCTIONS(DQVR_LOAD)
#undef DQVR_LOAD
}

// --- state -----------------------------------------------------------------

struct EyeTarget
{
	XrSwapchain swapchain = XR_NULL_HANDLE;
	int32_t width = 0, height = 0;
	std::vector<XrSwapchainImageOpenGLESKHR> images;
	std::vector<GLuint> framebuffers;
	GLuint depth = 0;
	uint32_t acquired = 0;
};

enum Action
{
	LEFT_STICK, RIGHT_STICK,
	LEFT_TRIGGER, RIGHT_TRIGGER,
	LEFT_GRIP, RIGHT_GRIP,
	BUTTON_A, BUTTON_B, BUTTON_X, BUTTON_Y,
	LEFT_STICK_CLICK, RIGHT_STICK_CLICK,
	MENU,
	LEFT_AIM, RIGHT_AIM,
	HAPTIC_LEFT, HAPTIC_RIGHT,
	ACTION_COUNT
};

struct ActionInfo
{
	const char *name;
	const char *description;
	XrActionType type;
	const char *binding;
};

const ActionInfo action_info[ACTION_COUNT] = {
	{"left_stick", "Move", XR_ACTION_TYPE_VECTOR2F_INPUT, "/user/hand/left/input/thumbstick"},
	{"right_stick", "Turn", XR_ACTION_TYPE_VECTOR2F_INPUT, "/user/hand/right/input/thumbstick"},
	{"left_trigger", "Fire secondary", XR_ACTION_TYPE_FLOAT_INPUT, "/user/hand/left/input/trigger/value"},
	{"right_trigger", "Fire primary", XR_ACTION_TYPE_FLOAT_INPUT, "/user/hand/right/input/trigger/value"},
	{"left_grip", "Roll left", XR_ACTION_TYPE_FLOAT_INPUT, "/user/hand/left/input/squeeze/value"},
	{"right_grip", "Roll right", XR_ACTION_TYPE_FLOAT_INPUT, "/user/hand/right/input/squeeze/value"},
	{"button_a", "Slide up", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/right/input/a/click"},
	{"button_b", "Next primary", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/right/input/b/click"},
	{"button_x", "Slide down", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/left/input/x/click"},
	{"button_y", "Next secondary", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/left/input/y/click"},
	{"left_stick_click", "Flare", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/left/input/thumbstick/click"},
	{"right_stick_click", "Drop bomb", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/right/input/thumbstick/click"},
	{"menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, "/user/hand/left/input/menu/click"},
	{"left_aim", "Point (left)", XR_ACTION_TYPE_POSE_INPUT, "/user/hand/left/input/aim/pose"},
	{"right_aim", "Point (right)", XR_ACTION_TYPE_POSE_INPUT, "/user/hand/right/input/aim/pose"},
	{"haptic_left", "Vibration (left)", XR_ACTION_TYPE_VIBRATION_OUTPUT, "/user/hand/left/output/haptic"},
	{"haptic_right", "Vibration (right)", XR_ACTION_TYPE_VIBRATION_OUTPUT, "/user/hand/right/output/haptic"},
};

constexpr float DEAD_ZONE = 0.15f;

// Distance haze: a dark blue-grey, lit a little by the light around it (see
// dqgl): stale air that darkens the distance (lighter, it looked milky).
// Clear for the first two rooms or so.
constexpr GLfloat HAZE_COLOR[3] = {0.07f, 0.072f, 0.085f};
constexpr float HAZE_START = 10.0f;	// metres of clear air around you
// Outside the mine (the exit sequence): not the mine's haze but a thin,
// cool fog over the moon's surface: clear nearby, softening the hills and
// the far ground. Without any, the view looked harsh (build 59). The sky
// (the planet, the stars) stays clear (dqvr_set_sky).
constexpr GLfloat OUTSIDE_FOG_COLOR[3] = {0.05f, 0.055f, 0.07f};
constexpr float OUTSIDE_FOG_START = 25.0f, OUTSIDE_FOG_DISTANCE = 140.0f, OUTSIDE_FOG_STRENGTH = 0.8f;	// metres, metres, 0..1

struct VR
{
	bool initialised = false;
	bool available = false;
	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system = XR_NULL_SYSTEM_ID;
	XrSession session = XR_NULL_HANDLE;
	XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
	bool session_running = false;
	XrSpace local_space = XR_NULL_HANDLE;
	std::array<EyeTarget, 2> eyes;
	std::array<XrView, 2> views{};
	XrFrameState frame_state{XR_TYPE_FRAME_STATE};
	bool in_frame = false;
	XrActionSet action_set = XR_NULL_HANDLE;
	std::array<XrAction, ACTION_COUNT> actions{};
	bool actions_ready = false;
	std::array<XrSpace, 2> aim_space{XR_NULL_HANDLE, XR_NULL_HANDLE};	// the controllers' pointing poses (menus)
	bool has_refresh_rate = false;
	bool has_foveation = false;	// XR_FB_foveation and the extensions it needs
	bool has_performance_metrics = false;	// XR_META_performance_metrics (metrics_start)
	bool has_layer_settings = false;	// XR_FB_composition_layer_settings: the menus' panel supersampled
	bool srgb_write_control = false;
	bool eye_srgb = false;	// the eye images are sRGB (their values are stored gamma-encoded)
};

VR vr;

// Performance, summed over ten-second windows for the log.
struct Perf
{
	double window_start = 0, last_wait = 0, frame_start = 0, period = 0;
	int frames = 0, late = 0;
	double interval_sum = 0, interval_max = 0, cpu_sum = 0, cpu_max = 0;
	double light_sum[3] = {}, head_sum[3] = {};
	int light_samples = 0, head_samples = 0;
	// Per-pixel dynamic lights (dqvr_set_pixel_lights): the most in an eye's
	// view, and the most of those left out (over DQVR_MAX_PIXEL_LIGHTS).
	int pixel_lights_most = 0, pixel_lights_left_out = 0;
	// The GPU's time for each frame's drawing (the sum of its stages', see
	// GpuTiming), and for each stage.
	double gpu_sum = 0, gpu_max = 0;
	int gpu_frames = 0;
	double stage_sum[8] = {};
	char summary[256] = {};
	bool summary_ready = false;
};
Perf perf;

// The GPU's time for each stage of a frame (each eye's world, its glow, what
// is drawn over it: cockpit, HUD, gunsight; the HUD's picture; the rest),
// from timer queries read back a few frames later
// (GL_EXT_disjoint_timer_query). A tile-based GPU draws a framebuffer's
// work in one pass when the next framebuffer is bound, so each stage starts
// just after a framebuffer is bound, where the last pass has ended.
enum PerfStage { STAGE_OTHER, STAGE_WORLD_L, STAGE_WORLD_R, STAGE_GLOW_L, STAGE_GLOW_R, STAGE_OVER_L, STAGE_OVER_R, STAGE_HUD, STAGE_COUNT };
const char *const STAGE_NAMES[STAGE_COUNT] = {"other", "world L", "world R", "glow L", "glow R", "over L", "over R", "HUD"};
struct GpuTiming
{
	EGLContext context = EGL_NO_CONTEXT;
	bool available = false, open = false;
	// Enough for the results to come back several frames late (build 62's
	// 64 for 8 frames lost about a frame in five: their queries were all
	// still out).
	static constexpr int QUERIES = 160, FRAMES = 16;
	std::array<GLuint, QUERIES> queries{};
	std::array<int, QUERIES> stage{}, frame{};	// frame -1: not pending
	int next = 0, open_stage = 0, frame_number = 0;
	// Each recent frame's sum so far, its stages', its queries still to come
	// back, and the effects probe's step it was drawn in (-1: none).
	std::array<double, FRAMES> frame_ms{};
	std::array<std::array<double, STAGE_COUNT>, FRAMES> frame_stage_ms{};
	std::array<int, FRAMES> frame_left{};
	std::array<bool, FRAMES> frame_spoilt{};
	std::array<int, FRAMES> frame_probe{};
	// The frame each slot belongs to (-1: none). A slot is cleared when its
	// frame first uses it, not at the frame's start: the HUD's picture is
	// drawn after a frame's end, so its query is the next frame's first.
	// (Up to build 63 the slot was cleared at the frame's start, under that
	// query: its result then counted down the frame's queries one too many,
	// the frame looked whole one result early, and the right eye's last
	// stages, glow and over-the-world, went missing from frames' totals.)
	std::array<int, FRAMES> slot_frame{};
};
GpuTiming gpu_timing;
PFNGLGENQUERIESEXTPROC pglGenQueriesEXT;
PFNGLBEGINQUERYEXTPROC pglBeginQueryEXT;
PFNGLENDQUERYEXTPROC pglEndQueryEXT;
PFNGLGETQUERYOBJECTUIVEXTPROC pglGetQueryObjectuivEXT;
PFNGLGETQUERYOBJECTUI64VEXTPROC pglGetQueryObjectui64vEXT;

double seconds_now()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return static_cast<double>(t.tv_sec) + t.tv_nsec * 1e-9;
}

// --- The session log and screenshots ---------------------------------------
// Both go in the game's data folder, where tools/get-screenshots.cmd (and
// install-latest.cmd, before installing) collect them: dxx-reality.log, a
// fresh one each session, with the performance summaries; and screenshots/,
// with what the left eye saw and how (for comparing with the original game).

std::string data_path(const char *name)
{
	const char *home = std::getenv("D1X_REBIRTH_HOME");
	return std::string(home ? home : "") + name;
}

// The session log's lines are written on a thread of their own (build 92).
// Until then each line opened the file, wrote and closed it on the game's
// thread: on the headset's shared storage that took milliseconds a line, and
// the half dozen lines logged together every 10 s (perf: and the rest, then
// the robot census) cost a frame each time: build 91's calm stretches had a
// late frame in nearly every 10 s, the slowest frame of each 16 to 21 ms.
// Now a line is formatted here (with its time) and queued; the writer keeps
// the file open, writes whatever is queued and flushes it at once, so a line
// reaches the file within a millisecond or so, as before, but costs the game
// nothing to speak of.
struct SessionLogWriter
{
	std::mutex mutex;
	std::condition_variable wake;
	std::deque<std::string> lines;
	std::string path;
	bool started = false;
};

SessionLogWriter &session_log_writer()
{
	static SessionLogWriter *w = new SessionLogWriter;	// never destroyed: its thread outlives exit
	return *w;
}

// (Build 147) Earlier launches kept: the last session's log is added to the
// end of dxx-reality-previous.log, after a line marking the launch, and that
// file keeps its newest PREVIOUS_LOG_MOST bytes (cut at a line; many hours
// of play: a 90-minute session's log is about 400 KB). So a tester who restarts the game for each setting sends
// every launch in one bug report (Setup collects the file as before). From
// build 120 to 146 the file held the last session alone. Done on the log's
// own thread, before the new log is opened; if any step fails, the old way
// (the last session's renamed to the previous) and nothing is lost.
constexpr long PREVIOUS_LOG_MOST = 4L << 20;
const char PREVIOUS_LOG_MARK[] = "---- the next launch ----\n";

// A file's last `most` bytes, from the start of a line; false if it can't be
// read (out empty).
bool read_file_tail(const std::string &path, long most, std::string &out)
{
	out.clear();
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f)
		return false;
	bool ok = std::fseek(f, 0, SEEK_END) == 0;
	const long size = ok ? std::ftell(f) : -1;
	ok = ok && size >= 0;
	const long from = ok && size > most ? size - most : 0;
	ok = ok && std::fseek(f, from, SEEK_SET) == 0;
	if (ok && size > from)
	{
		out.resize(static_cast<size_t>(size - from));
		ok = std::fread(&out[0], 1, out.size(), f) == out.size();
	}
	std::fclose(f);
	if (!ok)
	{
		out.clear();
		return false;
	}
	if (from > 0)
	{
		const size_t line = out.find('\n');
		out.erase(0, line == std::string::npos ? out.size() : line + 1);
	}
	return true;
}

void keep_last_session_log(const std::string &last, const std::string &previous)
{
	std::string tail;
	if (FILE *there = std::fopen(last.c_str(), "rb"))
		std::fclose(there);
	else
		return;	// no last session (the first start)
	if (!read_file_tail(last, PREVIOUS_LOG_MOST - static_cast<long>(sizeof(PREVIOUS_LOG_MARK)), tail))
	{
		std::rename(last.c_str(), previous.c_str());
		return;
	}
	if (!tail.empty() && tail.back() != '\n')
		tail += '\n';
	std::string earlier;
	const long room = PREVIOUS_LOG_MOST - static_cast<long>(tail.size() + sizeof(PREVIOUS_LOG_MARK));
	if (room > 0 && read_file_tail(previous, room, earlier) && !earlier.empty() && earlier.back() != '\n')
		earlier += '\n';
	const std::string temp = previous + ".tmp";
	bool ok = false;
	if (FILE *out = std::fopen(temp.c_str(), "wb"))
	{
		ok = std::fwrite(earlier.data(), 1, earlier.size(), out) == earlier.size();
		if (ok && !earlier.empty() && !tail.empty())
			ok = std::fputs(PREVIOUS_LOG_MARK, out) >= 0;
		ok = ok && std::fwrite(tail.data(), 1, tail.size(), out) == tail.size();
		ok = std::fclose(out) == 0 && ok;
	}
	if (ok && std::rename(temp.c_str(), previous.c_str()) == 0)
	{
		std::remove(last.c_str());
		return;
	}
	std::remove(temp.c_str());
	std::rename(last.c_str(), previous.c_str());	// the old way
}

void session_log_thread(SessionLogWriter *w)
{
	FILE *f = nullptr;
	std::deque<std::string> batch;
	for (;;)
	{
		{
			std::unique_lock<std::mutex> lock(w->mutex);
			w->wake.wait(lock, [w] { return !w->lines.empty(); });
			batch.swap(w->lines);
		}
		if (!f)
		{
			// (Build 120) The last session's kept as dxx-reality-previous.log,
			// so a launch that went wrong can be looked at after the next.
			const std::string previous = data_path("dxx-reality-previous.log");
			// (Build 128) Named dxx-reality.log from then (descentquest.log
			// before): the old one, the last session's, kept as the previous.
			const std::string old = data_path("descentquest.log");
			if (std::rename(old.c_str(), previous.c_str()) == 0)
				std::remove(data_path("descentquest-previous.log").c_str());
			else
				keep_last_session_log(w->path, previous);	// (build 147: added to the earlier ones)
			f = std::fopen(w->path.c_str(), "w");	// a new log each session, as before
		}
		if (f)
		{
			for (const auto &line : batch)
				std::fputs(line.c_str(), f);
			std::fflush(f);
		}
		batch.clear();
	}
}

void session_log(const char *format, ...)
{
	const time_t now = time(nullptr);
	char stamp[32];
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
	char text[1024];
	va_list args, again;
	va_start(args, format);
	va_copy(again, args);
	const int length = std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	std::string line = std::string(stamp) + " ";
	if (length >= static_cast<int>(sizeof(text)))
	{
		// Longer than the buffer (the headset's figures): formatted whole.
		std::string whole(static_cast<size_t>(length) + 1, '\0');
		std::vsnprintf(&whole[0], whole.size(), format, again);
		whole.resize(static_cast<size_t>(length));
		line += whole;
	}
	else if (length > 0)
		line += text;
	va_end(again);
	line += '\n';
	SessionLogWriter &w = session_log_writer();
	{
		std::lock_guard<std::mutex> lock(w.mutex);
		if (!w.started)
		{
			w.started = true;
			w.path = data_path("dxx-reality.log");	// (build 128: descentquest.log before)
			std::thread(session_log_thread, &w).detach();
		}
		w.lines.push_back(std::move(line));
	}
	w.wake.notify_one();
}

// (Build 120) A step of a launch in launches.log (DescentActivity.java notes
// each launch and close there): appended at once, on the calling thread
// (a few lines a launch), so a launch that hangs leaves its last step.
void launch_note(const char *format, ...)
{
	char text[256];
	va_list args;
	va_start(args, format);
	std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	const time_t now = time(nullptr);
	char stamp[32];
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
	if (FILE *f = std::fopen(data_path("launches.log").c_str(), "a"))
	{
		std::fprintf(f, "%s %s\n", stamp, text);
		std::fclose(f);
	}
}

// A PNG writer without compression (Windows can open it; nothing to link).
uint32_t crc32_of(const unsigned char *data, size_t size, uint32_t crc = 0)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t n = 0; n < 256; ++n)
		{
			uint32_t c = n;
			for (int k = 0; k < 8; ++k)
				c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[n] = c;
		}
	crc = ~crc;
	for (size_t i = 0; i < size; ++i)
		crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
	return ~crc;
}

bool write_png(const std::string &path, int width, int height, const std::vector<unsigned char> &rgb)	// rows from the top
{
	// The image rows, each after a "no filter" byte, in a zlib stream of
	// stored (uncompressed) blocks.
	const size_t row = static_cast<size_t>(width) * 3;
	std::vector<unsigned char> raw;
	raw.reserve((row + 1) * height);
	for (int y = 0; y < height; ++y)
	{
		raw.push_back(0);
		raw.insert(raw.end(), rgb.begin() + static_cast<std::ptrdiff_t>(y * row), rgb.begin() + static_cast<std::ptrdiff_t>((y + 1) * row));
	}
	std::vector<unsigned char> z{0x78, 0x01};
	z.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
	for (size_t at = 0; at < raw.size() || at == 0; at += 65535)
	{
		const size_t len = std::min<size_t>(65535, raw.size() - at);
		const bool last = at + len >= raw.size();
		z.insert(z.end(), {static_cast<unsigned char>(last ? 1 : 0), static_cast<unsigned char>(len & 0xff), static_cast<unsigned char>(len >> 8),
			static_cast<unsigned char>(~len & 0xff), static_cast<unsigned char>((~len >> 8) & 0xff)});
		z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + len));
		if (last)
			break;
	}
	uint32_t a = 1, b = 0;	// Adler-32 of the raw data
	for (const unsigned char v : raw)
	{
		a = (a + v) % 65521;
		b = (b + a) % 65521;
	}
	const uint32_t adler = (b << 16) | a;
	z.insert(z.end(), {static_cast<unsigned char>(adler >> 24), static_cast<unsigned char>(adler >> 16), static_cast<unsigned char>(adler >> 8),
		static_cast<unsigned char>(adler)});
	FILE *f = std::fopen(path.c_str(), "wb");
	if (!f)
		return false;
	const auto chunk = [f](const char *type, const unsigned char *data, size_t size) {
		const unsigned char head[8] = {static_cast<unsigned char>(size >> 24), static_cast<unsigned char>(size >> 16),
			static_cast<unsigned char>(size >> 8), static_cast<unsigned char>(size), static_cast<unsigned char>(type[0]),
			static_cast<unsigned char>(type[1]), static_cast<unsigned char>(type[2]), static_cast<unsigned char>(type[3])};
		std::fwrite(head, 1, 8, f);
		if (size)
			std::fwrite(data, 1, size, f);
		const uint32_t crc = crc32_of(data, size, crc32_of(head + 4, 4));
		const unsigned char tail[4] = {static_cast<unsigned char>(crc >> 24), static_cast<unsigned char>(crc >> 16),
			static_cast<unsigned char>(crc >> 8), static_cast<unsigned char>(crc)};
		std::fwrite(tail, 1, 4, f);
	};
	static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
	std::fwrite(signature, 1, 8, f);
	const unsigned char ihdr[13] = {static_cast<unsigned char>(width >> 24), static_cast<unsigned char>(width >> 16), static_cast<unsigned char>(width >> 8),
		static_cast<unsigned char>(width), static_cast<unsigned char>(height >> 24), static_cast<unsigned char>(height >> 16),
		static_cast<unsigned char>(height >> 8), static_cast<unsigned char>(height), 8, 2, 0, 0, 0};
	chunk("IHDR", ihdr, sizeof(ihdr));
	chunk("IDAT", z.data(), z.size());
	chunk("IEND", nullptr, 0);
	const bool ok = !std::ferror(f);
	std::fclose(f);
	return ok;
}

bool screenshot_requested = false;	// set by holding the menu button
bool world_only = false;	// dqvr_set_world_only: no cockpit, HUD or gunsight
// The view's orientation for each eye as its world was drawn this frame
// (dqvr_eye_world: rows, Descent's axes), and the frame it was given in.
float view_rows[2][9] = {};
long view_rows_frame[2] = {-1, -1};
long frame_serial = 0;	// counts frames (dqvr_begin_frame)
bool outside = false;	// dqvr_set_outside: the view outside the mine, in clear air
int screenshot_waited = 0;	// frame swaps since it was requested, not yet taken
std::string screenshot_right;	// the right eye's file to write too (the exit sequence), or ""
constexpr double SCREENSHOT_HOLD_SECONDS = 1.0;	// (build 128: 0.8 until then; the dev mode menu says 1 s)
constexpr int SCREENSHOT_WAIT_SWAPS = 3;	// then nothing here draws the eyes: dropped
bool input_read = false;	// the controllers read since the last frame swap (dqvr_get_input)
bool eyes_drawn = false;	// a frame went to the headset since the last frame swap (dqvr_end_frame)
void present_screen();	// the screen on a panel, when the game drew no eyes (below)
int probe_measuring();	// the effects probe's step being measured, or -1 (below)
void metrics_log();	// the headset's own figures (below)
void steady_gpu_frame(double ms);	// the steady frame rate: a frame's GPU time (below)
void steady_log();	// and its line in the log
void probe_add_frame(int step, const std::array<double, STAGE_COUNT> &stage_ms);
bool probe_frame_spoilt();
void bind_screen();	// Rebirth's own drawing (menus) goes to the virtual screen's framebuffer (below)
void note_game_view();	// the game's view was shown: no pointer (below)
void read_pointer();	// the pointer, the buttons as keys (below)
void note_menu_over_game();	// the game's view was shown with a menu over it (below)
bool pointer_was_shown();	// the last frame showed the pointer (a screen, or a menu over the game) (below)
// Held as a screen gave way to the game's view (the click that saved, or Done
// on the keyboard): the game sees that trigger released until it is let go,
// so the ship doesn't fire (note_game_view, dqvr_get_input).
// (Build 104: every button, each now whatever action the Controls page gives
// it; until then the triggers, and Y pressed as Escape: not a weapon change
// or the automap.)
bool button_from_screen[DQVR_BUTTONS] = {};
void hold_buttons_from_screen()
{
	for (bool &b : button_from_screen)
		b = true;
}
// (Build 104) Waiting for a button for the Controls page (dqvr_capture_*):
// each button counts once let go first; the first pressed.
struct ButtonCapture
{
	bool on = false;
	bool ready[DQVR_BUTTONS] = {};
	int result = -1;
};
ButtonCapture capture;
bool screen_passive = false;	// nothing to point at on the screen (dqvr_set_screen_passive)
constexpr float TRIGGER_RELEASED = 0.35f;	// as the pointer's TRIGGER_LET_GO
constexpr float TRIGGER_PRESSED = 0.55f;	// (build 104: a trigger or grip as a button) as the pointer's TRIGGER_PRESS
// (Build 104) The controls' names: the buttons as the Controls page shows
// them; the actions there, and (KEY) in dxx-reality.ini, as control_KEY.
constexpr const char *BUTTON_NAMES[DQVR_BUTTONS] = {"A", "B", "X", "Y", "Left trigger", "Right trigger", "Left grip", "Right grip",
	"Left stick (press)", "Right stick (press)"};
struct ControlAction
{
	const char *name, *key;
	bool held;
};
constexpr ControlAction CONTROL_ACTIONS[DQVR_DOS] = {
	{"Fire primary weapon", "fire_primary", true},
	{"Fire secondary weapon", "fire_secondary", true},
	{"Next primary weapon", "next_primary", false},
	{"Next secondary weapon", "next_secondary", false},
	{"Roll left", "roll_left", true},
	{"Roll right", "roll_right", true},
	{"Slide up", "slide_up", true},
	{"Slide down", "slide_down", true},
	{"Drop a flare", "flare", false},
	{"Drop a bomb", "bomb", false},
};
// Which action a button has (-1 none: not after check_controls).
int action_on(const dqvr_settings_t &s, const int button)
{
	for (int a = 0; a < DQVR_DOS; ++a)
		if (s.control[a] == button)
			return a;
	return -1;
}
// Multisampled drawing into a texture (EXT_multisampled_render_to_texture),
// if the GPU has it (create_swapchains): the eyes' images, and the menus'.
PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC framebuffer_texture_ms = nullptr;
GLsizei screen_samples = 0;

// The menus' panels (build 72; see "Other screens", below).
constexpr int SCREEN_SCALE = 2;
constexpr int SCREEN_IMAGE_W = DQVR_SCREEN_WIDTH * SCREEN_SCALE, SCREEN_IMAGE_H = DQVR_SCREEN_HEIGHT * SCREEN_SCALE;
constexpr int KEYBOARD_IMAGE_H = DQVR_KEYBOARD_HEIGHT * SCREEN_SCALE;
constexpr int SCREEN_TEXTURE_H = SCREEN_IMAGE_H + KEYBOARD_IMAGE_H;	// the keyboard's rows on top
constexpr float SCREEN_PANEL_WIDTH = 2.0f, SCREEN_PANEL_HEIGHT = 1.5f, SCREEN_PANEL_DISTANCE = 2.2f;
// The keyboard: as wide as most of the screen's text, its pixels shaped as
// the screen's (1.2 times taller than wide); its middle below the screen and
// nearer, facing your eyes (its top edge just under the screen's bottom).
constexpr float KEYBOARD_PANEL_WIDTH = 1.5f;
constexpr float KEYBOARD_PANEL_HEIGHT = KEYBOARD_PANEL_WIDTH * DQVR_KEYBOARD_HEIGHT / DQVR_KEYBOARD_WIDTH * 1.2f;
constexpr float KEYBOARD_PANEL_Y = -0.98f, KEYBOARD_PANEL_Z = 1.8f;
// The controls' reminder (build 102): the top DQVR_HINT_HEIGHT rows of the
// keyboard's, shown when it isn't on a strip as wide as the screen and with
// its pixels' shape, HINT_GAP under the screen's bottom edge at its distance
// (about 20 degrees below straight ahead; its text about 1 degree tall).
constexpr int HINT_IMAGE_H = DQVR_HINT_HEIGHT * SCREEN_SCALE;
constexpr float HINT_PANEL_HEIGHT = SCREEN_PANEL_HEIGHT * DQVR_HINT_HEIGHT / DQVR_SCREEN_HEIGHT, HINT_GAP = 0.03f;
// (Build 103) Its text grey, whatever the palette (the title screens' made
// it yellowish), and fainter (playtest: "make them a little less bright"):
// Rebirth draws it white and mid grey, shown at this.
constexpr std::array<float, 3> HINT_COLOUR = {0.42f, 0.43f, 0.47f};
constexpr GLfloat SCREEN_BACKDROP[3] = {0.012f, 0.012f, 0.016f};

struct ScreenTarget
{
	EGLContext context = EGL_NO_CONTEXT;
	GLuint texture = 0, framebuffer = 0;
	int levels = 1;
};
ScreenTarget screen_target;
bool keyboard_drawn = false;	// Rebirth drew the keyboard since the last frame shown
bool hint_drawn = false;	// Rebirth drew the controls' reminder since the last frame shown

// The panels as compositor layers: the screen's and the keyboard's own
// images (each copied from its part of the screen's texture every frame, with
// mipmaps made), shown at a pose in the seat's tracking space.
struct MenuLayer
{
	XrSwapchain swapchain = XR_NULL_HANDLE;
	int32_t width = 0, height = 0;
	int levels = 1;
	std::vector<XrSwapchainImageOpenGLESKHR> images;
	std::vector<GLuint> framebuffers;
	uint32_t acquired = 0;
};
struct MenuLayers
{
	bool tried = false, ready = false;
	std::array<MenuLayer, 3> layer;	// the screen, the keyboard, the controls' reminder
	bool hint_ready = false;	// the reminder's layer made (else it is drawn into the eyes)
	EGLContext context = EGL_NO_CONTEXT;
};
MenuLayers menu_layers;
// This frame's layers, for dqvr_end_frame: whether the panels are layers,
// whether the keyboard is shown, and where (OpenXR's tracking space).
struct MenuFrame
{
	bool layers = false, keyboard = false, hint = false;
	bool hide_screen = false;	// (build 104) the panel not shown yet (present_screen's wait)
	XrPosef screen_pose{}, keyboard_pose{}, hint_pose{};
};
MenuFrame menu_frame;
// (Build 120; playtest: "When i load a new game, sometimes there is a blank
// screen for a while during loading. Can we not display the 'preparing for
// descent' screen to make it clearer that it's loading?") The loading box
// ("Prepare for Descent...", dqmenu.cpp's descentquest_note_loading) was the
// last thing the panel showed before a level loaded; then the game's frames
// came with the view dark while the level warmed up and the cockpit was
// built (up to level_warmup, 5 s, and more), and the panel was gone. Now the
// panel's layer, still holding that box, is shown over the dark view at the
// same place until the view starts to open (update_curtain), or another
// screen is shown.
struct LoadingPanel
{
	bool screen_now = false;	// the screen being shown is the loading box
	bool ready = false;	// the panel's layer holds it, to be kept up over the dark view
	bool shown = false;	// kept up over the game's frames
	double since = -1;
	XrPosef pose{};
};
LoadingPanel loading_panel;
float curtain_open = 0;	// the curtain (below): 0 dark .. 1 open
// (Build 104) The panel waiting for its pictures to be enlarged and the seat
// to be found (present_screen): since when (-1 not), and whether its layer
// holds this run of screens' last picture (not after the game's view).
struct PanelWait
{
	double since = -1;
	bool shown = false;
	bool gave_up = false;	// waited PANEL_WAIT_SECONDS: shown as they are until they're done
};
PanelWait panel_wait;
constexpr double PANEL_WAIT_SECONDS = 1.5;

// This frame's slot, cleared if the frame hasn't used it yet.
int claim_slot(GpuTiming &g)
{
	const int slot = g.frame_number % GpuTiming::FRAMES;
	if (g.slot_frame[slot] != g.frame_number)
	{
		g.slot_frame[slot] = g.frame_number;
		g.frame_ms[slot] = 0;
		g.frame_stage_ms[slot] = {};
		g.frame_left[slot] = 0;
		g.frame_spoilt[slot] = false;
		g.frame_probe[slot] = -1;
	}
	return slot;
}

// Ends the stage being timed (if any) and starts timing another.
void perf_stage(int stage)
{
	GpuTiming &g = gpu_timing;
	if (!g.available)
		return;
	if (g.open)
	{
		pglEndQueryEXT(GL_TIME_ELAPSED_EXT);
		g.open = false;
	}
	if (stage < 0)
		return;
	const int slot = claim_slot(g);
	if (g.frame[g.next] >= 0)
	{
		// All queries still out (a frame or so behind): this frame's total
		// would be short.
		g.frame_spoilt[slot] = true;
		return;
	}
	pglBeginQueryEXT(GL_TIME_ELAPSED_EXT, g.queries[g.next]);
	g.stage[g.next] = stage;
	g.frame[g.next] = g.frame_number;
	++g.frame_left[g.frame_number % GpuTiming::FRAMES];
	g.next = (g.next + 1) % GpuTiming::QUERIES;
	g.open = true;
}

void perf_gpu_begin()
{
	GpuTiming &g = gpu_timing;
	const EGLContext context = eglGetCurrentContext();
	if (g.context != context)
	{
		g = {};
		g.context = context;
		g.frame.fill(-1);
		g.slot_frame.fill(-1);
		const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
		pglGenQueriesEXT = reinterpret_cast<PFNGLGENQUERIESEXTPROC>(eglGetProcAddress("glGenQueriesEXT"));
		pglBeginQueryEXT = reinterpret_cast<PFNGLBEGINQUERYEXTPROC>(eglGetProcAddress("glBeginQueryEXT"));
		pglEndQueryEXT = reinterpret_cast<PFNGLENDQUERYEXTPROC>(eglGetProcAddress("glEndQueryEXT"));
		pglGetQueryObjectuivEXT = reinterpret_cast<PFNGLGETQUERYOBJECTUIVEXTPROC>(eglGetProcAddress("glGetQueryObjectuivEXT"));
		pglGetQueryObjectui64vEXT = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
		g.available = extensions && std::strstr(extensions, "GL_EXT_disjoint_timer_query") && pglGenQueriesEXT && pglBeginQueryEXT &&
			pglEndQueryEXT && pglGetQueryObjectuivEXT && pglGetQueryObjectui64vEXT;
		if (g.available)
			pglGenQueriesEXT(GpuTiming::QUERIES, g.queries.data());
		LOGI("dqvr: GPU timing %s", g.available ? "available" : "not available");
	}
	if (!g.available)
		return;
	// The probe's step and half as this frame's eyes are drawn (the HUD's
	// query, which claimed the slot, came before the frame began).
	g.frame_probe[claim_slot(g)] = probe_measuring();
	perf_stage(STAGE_OTHER);
}

void perf_gpu_end()
{
	GpuTiming &g = gpu_timing;
	if (!g.available)
		return;
	perf_stage(-1);
	// A frame that put images in textures: not one for the probe.
	if (probe_frame_spoilt())
	{
		const int slot = g.frame_number % GpuTiming::FRAMES;
		if (g.slot_frame[slot] == g.frame_number)
			g.frame_probe[slot] = -1;
	}
	++g.frame_number;
	GLint disjoint = 0;
	glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
	for (int i = 0; i < GpuTiming::QUERIES; ++i)
	{
		const int frame = g.frame[i];
		if (frame < 0)
			continue;
		const int slot = frame % GpuTiming::FRAMES;
		if (frame <= g.frame_number - GpuTiming::FRAMES || g.slot_frame[slot] != frame)
		{
			g.frame[i] = -1;	// too old to sum (shouldn't happen)
			continue;
		}
		GLuint ready = 0;
		pglGetQueryObjectuivEXT(g.queries[i], GL_QUERY_RESULT_AVAILABLE_EXT, &ready);
		if (!ready)
			continue;
		GLuint64 ns = 0;
		pglGetQueryObjectui64vEXT(g.queries[i], GL_QUERY_RESULT_EXT, &ns);
		g.frame[i] = -1;
		const double ms = ns * 1e-6;
		if (disjoint)
			g.frame_spoilt[slot] = true;
		else
		{
			g.frame_stage_ms[slot][g.stage[i]] += ms;
			g.frame_ms[slot] += ms;
		}
		// A frame's total and its stages', once all its stages are back (and
		// it's over): only whole frames, so that the stages add up to it.
		if (--g.frame_left[slot] == 0 && frame < g.frame_number && !g.frame_spoilt[slot])
		{
			perf.gpu_sum += g.frame_ms[slot];
			perf.gpu_max = std::max(perf.gpu_max, g.frame_ms[slot]);
			++perf.gpu_frames;
			steady_gpu_frame(g.frame_ms[slot]);
			for (int k = 0; k < STAGE_COUNT; ++k)
				perf.stage_sum[k] += g.frame_stage_ms[slot][k];
			probe_add_frame(g.frame_probe[slot], g.frame_stage_ms[slot]);
		}
	}
}

// (Build 107; playtest: "on occasion within the game one of the controllers,
// usually the right one, will randomly vibrate for a couple of seconds. what
// is causing that?") Each vibration's cause counted, and logged with the
// performance every 10 s: "haptics: ...".
struct HapticCount
{
	const char *why = nullptr;
	int pulses = 0;
	float seconds = 0;
};
std::array<HapticCount, 12> haptic_counts{};

void count_haptic(const char *why, float seconds)
{
	for (auto &h : haptic_counts)
		if (!h.why || h.why == why || std::strcmp(h.why, why) == 0)
		{
			h.why = why;
			++h.pulses;
			h.seconds += seconds;
			return;
		}
}

void log_haptics()
{
	char line[512];
	int at = snprintf(line, sizeof(line), "haptics:");
	bool any = false;
	for (auto &h : haptic_counts)
	{
		if (!h.why)
			break;
		if (at < static_cast<int>(sizeof(line)))
			at += snprintf(line + at, sizeof(line) - at, "%s %s %d (%.1f s)", any ? "," : "", h.why, h.pulses, h.seconds);
		any = true;
		h = {};
	}
	if (any)
		session_log("%s", line);
}

// Each controller there or gone (after build 111): one that drops out and
// comes back is written to the session log. A controller restarts when its
// battery loses contact or runs low, and it buzzes as it comes back, so a
// buzz with a line here was the controller; one with nothing here or under
// "haptics:" came from the headset's system. Only while the game has the
// controllers (focused): the system's menu takes them away from it.
void watch_controllers()
{
	// (Build 115: written when it comes back, or after 2 s still gone, so a
	// drop just before the system takes the controllers, as the Meta button
	// opens its menu, isn't counted: build 114 logged both then.)
	static int was[2] = {-1, -1};	// -1: not looked at since the game had them
	static double gone_at[2] = {};
	static bool told[2] = {};
	if (!vr.actions_ready || !pxrGetActionStatePose || vr.session_state != XR_SESSION_STATE_FOCUSED)
	{
		was[0] = was[1] = -1;
		gone_at[0] = gone_at[1] = 0;
		told[0] = told[1] = false;
		return;
	}
	static const char *const name[2] = {"left", "right"};
	const double now = seconds_now();
	for (int h = DQVR_HAND_LEFT; h <= DQVR_HAND_RIGHT; ++h)
	{
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[h == DQVR_HAND_LEFT ? LEFT_AIM : RIGHT_AIM];
		XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
		if (XR_FAILED(pxrGetActionStatePose(vr.session, &info, &state)))
			continue;
		const int there = state.isActive ? 1 : 0;
		if (was[h] == 1 && !there)
		{
			gone_at[h] = now;
			told[h] = false;
		}
		else if (was[h] == 0 && there && gone_at[h] > 0)
		{
			session_log("controllers: the %s one dropped out for %.1f s and came back", name[h], now - gone_at[h]);
			gone_at[h] = 0;
		}
		else if (!there && gone_at[h] > 0 && !told[h] && now - gone_at[h] >= 2)
		{
			session_log("controllers: the %s one dropped out (gone 2 s)", name[h]);
			told[h] = true;
		}
		if (there)
			gone_at[h] = 0;
		was[h] = there;
	}
}

void perf_frame_end()
{
	watch_controllers();
	const double now = seconds_now();
	const double cpu = (now - perf.frame_start) * 1000;
	perf.cpu_sum += cpu;
	perf.cpu_max = std::max(perf.cpu_max, cpu);
	const double window = now - perf.window_start;
	if (window < 10 || perf.frames < 2)
		return;
	const int n = perf.frames;
	const int lights = std::max(perf.light_samples, 1);
	char gpu[64] = "GPU time n/a";
	const int heads = std::max(perf.head_samples, 1);
	if (perf.gpu_frames)
		snprintf(gpu, sizeof(gpu), "GPU avg %.1f max %.1f ms", perf.gpu_sum / perf.gpu_frames, perf.gpu_max);
	snprintf(perf.summary, sizeof(perf.summary),
		"perf: %.1f fps (display %.0f Hz), %d late frames, frame interval avg %.1f max %.1f ms, CPU avg %.1f max %.1f ms, %s; light %.2f %.2f %.2f; "
		"head %+.3f %+.3f %+.3f m; dynamic lights most %d, left out %d",
		n / window, perf.period > 0 ? 1 / perf.period : 0.0, perf.late, perf.interval_sum / std::max(n - 1, 1), perf.interval_max,
		perf.cpu_sum / n, perf.cpu_max, gpu, perf.light_sum[0] / lights, perf.light_sum[1] / lights, perf.light_sum[2] / lights,
		perf.head_sum[0] / heads, perf.head_sum[1] / heads, perf.head_sum[2] / heads, perf.pixel_lights_most, perf.pixel_lights_left_out);
	perf.summary_ready = true;
	LOGI("dqvr: %s", perf.summary);
	session_log("%s", perf.summary);
	log_haptics();
	{
		// Where the time went: each stage's GPU time, and what was drawn,
		// per frame on average.
		char line[768];
		int at = snprintf(line, sizeof(line), "perf stages: GPU ms/frame");
		const int timed = std::max(perf.gpu_frames, 1);
		for (int i = 0; i < STAGE_COUNT && at < static_cast<int>(sizeof(line)); ++i)
			at += snprintf(line + at, sizeof(line) - at, "%s %s %.2f", i ? "," : "", STAGE_NAMES[i], perf.stage_sum[i] / timed);
		double d[15] = {};
		dqgl_take_stats(d, 15);
		if (at < static_cast<int>(sizeof(line)))
			snprintf(line + at, sizeof(line) - at,
				"; draws/frame %.0f (lit %.0f, walls %.0f, models %.0f, sprites %.0f, shaped %.0f, frame-blended %.0f, no alpha test %.0f), "
				"vertices/frame %.0f; lights per lit draw %.2f, faint lights left out/frame %.0f of %.0f; uploads %.0f (%.1f ms main thread); "
				"worker enlarging %.0f ms, motion %.0f ms",
				d[0] / n, d[2] / n, d[3] / n, d[4] / n, d[5] / n, d[6] / n, d[7] / n, d[12] / n, d[1] / n, d[13] / std::max(d[2], 1.0),
				d[14] / n, (d[13] + d[14]) / n, d[8], d[9], d[10], d[11]);
		LOGI("dqvr: %s", line);
		session_log("%s", line);
	}
	{
		// Sounds heard from where they are (dqaudio): how many at most, and
		// their working out, on the audio thread, as a share of one core.
		double a[3] = {};
		dqaudio_take_stats(a, 3);
		static std::string last_status;
		if (last_status != dqaudio_status())
		{
			last_status = dqaudio_status();
			session_log("audio: %s", last_status.c_str());
		}
		if (a[2] > 0)
			session_log("audio: placed sounds most %.0f at once; spatial %.2f ms per second of play (%.2f%% of a core), %.1f s of sound",
				a[0], a[1] / window, a[1] / window / 10, a[2]);
	}
	metrics_log();
	steady_log();
	const Perf kept = perf;
	perf = {};
	perf.window_start = now;
	perf.last_wait = kept.last_wait;
	perf.period = kept.period;
	std::memcpy(perf.summary, kept.summary, sizeof(perf.summary));
	perf.summary_ready = true;
}

// --- the effects probe ------------------------------------------------------
// What each of our effects costs the GPU: the menu button held 3 s (a
// screenshot is taken on the way, at 0.8 s) starts it, in our look. For
// PROBE_STEP_SECONDS at a time one eye is drawn without one effect (or, for
// the "saving" steps, the way before), the other as always: both eyes see
// the same at the same moment, so the difference between them is that
// effect's cost, wherever you are and however you move. Halfway through
// each step the eyes swap (the right eye without it, then the left), so a
// difference the eyes have anyway (the left is drawn first; Rebirth puts
// a texture's first use in the eye that meets it first) cancels out: the
// cost is the average of the two halves, and the two halves are logged too,
// as a check. Each half's first half second isn't measured (the change
// settling, timer results coming back late), nor frames that put images in
// textures (their GPU work lands in one eye). Steps with nothing changed,
// first and last, should come out near 0. The session log gets a line a
// step and a summary. It shows: one eye without an effect for a while.
// The masks are dqgl's DQGL_PROBE_* (dqgl.cpp).
constexpr double PROBE_STEP_SECONDS = 4.0, PROBE_SETTLE_SECONDS = 0.5;	// (build 120: LOOK_HOLD_SECONDS, 3 s, gone with the look switch)
constexpr double AUTOMAP_HOLD_SECONDS = 0.4;	// Y held this long opens the automap (dqvr_get_input)
struct ProbeStep
{
	const char *name;
	int dqgl_mask;
	bool no_glow, old_order;
	bool saving;	// the step puts the old way back: its cost is what the new way saves
	bool no_particles = false;
};
// (Since build 66 without the steps builds 63 and 64 found near 0: corner
// shading, haze, no alpha test, faint lights; since 67, build 66's: edges on
// models, seams (in the reactor room), the light skip. dqgl's masks for them
// still work.) The dearest first, so a probe cut short still has them.
const ProbeStep PROBE_STEPS[] = {
	{"nothing (should be about 0)", 0, false, false, false},
	{"per-pixel lights", 1, false, false, false},
	{"glow", 0, true, false, false},
	{"bumps and shine", 2, false, false, false},
	{"softened edges on walls", 8, false, false, false},
	{"seams blended across walls", 16, false, false, false},
	{"walls near to far (Rebirth's order instead)", 0, false, true, true},
	{"nothing, again", 0, false, false, false},
};
constexpr int PROBE_COUNT = static_cast<int>(sizeof(PROBE_STEPS) / sizeof(PROBE_STEPS[0]));
struct Probe
{
	int step = -1;	// -1: not running
	double step_start = 0;
	int eye = -1;	// the eye being drawn (dqvr_bind_eye to dqvr_finish_eye)
	int off_eye = 1;	// the eye without the effect: the right in a step's first half, the left in its second
	int measuring = -1;	// this frame's step and half (step * 2 + half), or -1: settling
	unsigned uploads_at_start = 0;	// dqgl_upload_count when the frame began
	// Per step and half, each eye's GPU ms over its measured frames: the
	// world, the glow, what's drawn over it.
	struct Sum
	{
		double ms[2][3] = {};
		int frames = 0;
	};
	std::array<std::array<Sum, 2>, PROBE_COUNT> sums{};
};
Probe probe;

bool probe_possible();

void probe_start()
{
	if (probe.step >= 0)
		return;
	if (!probe_possible())
	{
		session_log("probe: only in our look (not Descent's own or split)");
		return;
	}
	probe.sums = {};
	probe.step = 0;
	probe.step_start = seconds_now();
	probe.off_eye = 1;
	probe.measuring = -1;
	dqvr_haptic(DQVR_HAND_BOTH, 0.8f, 0.25f);
	session_log("probe: started: each effect left out of one eye in turn, %.0f s each (the eyes swap halfway), about %.0f s in all",
		PROBE_STEP_SECONDS, PROBE_STEP_SECONDS * PROBE_COUNT);
	LOGI("dqvr: effects probe started");
}

int probe_measuring()
{
	return probe.step >= 0 ? probe.measuring : -1;
}

void probe_add_frame(int tag, const std::array<double, STAGE_COUNT> &stage_ms)
{
	if (tag < 0 || tag >= PROBE_COUNT * 2)
		return;
	auto &sum = probe.sums[tag / 2][tag % 2];
	const int stages[2][3] = {{STAGE_WORLD_L, STAGE_GLOW_L, STAGE_OVER_L}, {STAGE_WORLD_R, STAGE_GLOW_R, STAGE_OVER_R}};
	for (int eye = 0; eye < 2; ++eye)
		for (int k = 0; k < 3; ++k)
			sum.ms[eye][k] += stage_ms[stages[eye][k]];
	++sum.frames;
}

// Each eye's GPU ms a frame in a step's half (world, glow and what's over
// it), and the world alone.
double probe_eye_ms(const Probe::Sum &sum, int eye)
{
	return sum.frames ? (sum.ms[eye][0] + sum.ms[eye][1] + sum.ms[eye][2]) / sum.frames : 0;
}

// A step's cost, a frame, both eyes: in each half, what the eye with the
// effect took more than the one without (or, for the old way, less); the
// average of the halves. Its line in the log as the step ends.
double probe_step_cost(int i, double half_cost[2], int *frames)
{
	*frames = 0;
	for (int h = 0; h < 2; ++h)
	{
		const auto &sum = probe.sums[i][h];
		const int off = h == 0 ? 1 : 0, on = 1 - off;
		const double d = probe_eye_ms(sum, on) - probe_eye_ms(sum, off);
		half_cost[h] = 2 * (PROBE_STEPS[i].saving ? -d : d);
		*frames += sum.frames;
	}
	return (half_cost[0] + half_cost[1]) / 2;
}

void probe_log_step(int i)
{
	double half_cost[2];
	int frames;
	const double cost = probe_step_cost(i, half_cost, &frames);
	const auto &a = probe.sums[i][0];
	session_log("probe: %s %s: %s %.2f ms a frame (halves %.2f, %.2f; %d frames; an eye with it %.2f ms, without %.2f)",
		PROBE_STEPS[i].saving ? "with" : "without", PROBE_STEPS[i].name, PROBE_STEPS[i].saving ? "the new way saves" : "costs", cost,
		half_cost[0], half_cost[1], frames, probe_eye_ms(a, 0), probe_eye_ms(a, 1));
}

// The summary of the steps done (all, or those before it stopped).
void probe_finish(int done, const char *why)
{
	char summary[1024];
	int at = snprintf(summary, sizeof(summary), "probe: %sGPU ms a frame, both eyes (an eye with everything: %.2f ms):", why,
		probe_eye_ms(probe.sums[0][0], 0));
	for (int i = 1; i < done && at < static_cast<int>(sizeof(summary)); ++i)
	{
		if (i == PROBE_COUNT - 1)
			break;
		double half_cost[2];
		int frames;
		const double cost = probe_step_cost(i, half_cost, &frames);
		at += snprintf(summary + at, sizeof(summary) - at, "%s %s %.2f", i > 1 ? "," : "", PROBE_STEPS[i].name, cost);
	}
	session_log("%s", summary);
	LOGI("dqvr: %s", summary);
	probe.step = -1;
	probe.measuring = -1;
	dqvr_haptic(DQVR_HAND_BOTH, 0.8f, 0.12f);
}

// Once a frame (dqvr_begin_frame): the step, its half, whether this frame is
// measured.
void probe_update()
{
	if (probe.step < 0)
		return;
	if (!probe_possible())
	{
		// The look changed, or the exit sequence began (no cockpit, the view
		// outside): what's done so far.
		session_log("probe: stopped after %d of %d steps (%s)", probe.step, PROBE_COUNT,
			world_only || outside ? "the exit sequence" : "the look changed");
		probe_finish(probe.step, "stopped early: ");
		return;
	}
	const double now = seconds_now();
	if (now - probe.step_start >= PROBE_STEP_SECONDS)
	{
		probe_log_step(probe.step);
		if (++probe.step >= PROBE_COUNT)
		{
			probe_finish(PROBE_COUNT, "");
			return;
		}
		probe.step_start = now;
		dqvr_haptic(DQVR_HAND_LEFT, 0.3f, 0.03f);
	}
	const double t = now - probe.step_start, half_length = PROBE_STEP_SECONDS / 2;
	const int half = t < half_length ? 0 : 1;
	probe.off_eye = half == 0 ? 1 : 0;
	probe.measuring = t - half * half_length < PROBE_SETTLE_SECONDS ? -1 : probe.step * 2 + half;
	probe.uploads_at_start = dqgl_upload_count();
}

// At a frame's end (before its timer results are counted): a frame that put
// images in textures isn't measured.
bool probe_frame_spoilt()
{
	return probe.step >= 0 && dqgl_upload_count() != probe.uploads_at_start;
}

// Each eye as it starts and ends (dqvr_bind_eye, dqvr_finish_eye).
void probe_eye(int eye)
{
	probe.eye = eye;
	dqgl_set_probe(eye >= 0 && eye == probe.off_eye && probe.step >= 0 ? PROBE_STEPS[probe.step].dqgl_mask : 0);
}

bool probe_no_glow(int eye)
{
	return probe.step >= 0 && eye == probe.off_eye && PROBE_STEPS[probe.step].no_glow;
}

const char *result_string(XrResult r)
{
	static char buffer[XR_MAX_RESULT_STRING_SIZE];
	if (pxrResultToString && vr.instance != XR_NULL_HANDLE && pxrResultToString(vr.instance, r, buffer) == XR_SUCCESS)
		return buffer;
	snprintf(buffer, sizeof(buffer), "XrResult %d", static_cast<int>(r));
	return buffer;
}

bool check(XrResult r, const char *what)
{
	if (XR_SUCCEEDED(r))
		return true;
	LOGE("dqvr: %s failed: %s", what, result_string(r));
	return false;
}

// --- the headset's own figures (XR_META_performance_metrics) ---------------
// The app's and the compositor's GPU and CPU time a frame, the GPU's
// utilisation and so on, as the runtime measures them (VrApi's figures in
// logcat, there only while the install script reads it): sampled a few
// times a second, their average and most logged with each perf: line
// ("headset:"). Our own timers miss part of the app's GPU time (on a tiled
// GPU, loading and storing each pass's image), so these are the budget's
// real measure.
struct HeadsetMetrics
{
	bool on = false;
	std::vector<XrPath> paths;
	std::vector<std::string> names;
	std::vector<double> sum, most;
	std::vector<const char *> units;
	std::vector<int> samples;
	int frame = 0;
};
HeadsetMetrics metrics;

void metrics_start()
{
	if (!vr.has_performance_metrics || !pxrEnumeratePerformanceMetricsCounterPathsMETA || !pxrSetPerformanceMetricsStateMETA ||
		!pxrQueryPerformanceMetricsCounterMETA || !pxrPathToString)
		return;
	XrPerformanceMetricsStateMETA state{XR_TYPE_PERFORMANCE_METRICS_STATE_META};
	state.enabled = XR_TRUE;
	if (!check(pxrSetPerformanceMetricsStateMETA(vr.session, &state), "xrSetPerformanceMetricsStateMETA"))
		return;
	uint32_t count = 0;
	if (!check(pxrEnumeratePerformanceMetricsCounterPathsMETA(vr.instance, 0, &count, nullptr), "xrEnumeratePerformanceMetricsCounterPathsMETA") ||
		count == 0)
		return;
	metrics.paths.resize(count);
	if (!check(pxrEnumeratePerformanceMetricsCounterPathsMETA(vr.instance, count, &count, metrics.paths.data()),
			"xrEnumeratePerformanceMetricsCounterPathsMETA"))
		return;
	metrics.paths.resize(count);
	std::string all;
	for (const XrPath p : metrics.paths)
	{
		char text[XR_MAX_PATH_LENGTH] = {};
		uint32_t length = 0;
		pxrPathToString(vr.instance, p, sizeof(text), &length, text);
		std::string name = text;
		const std::string prefix = "/perfmetrics_meta/";
		if (name.compare(0, prefix.size(), prefix) == 0)
			name = name.substr(prefix.size());
		metrics.names.push_back(name);
		all += (all.empty() ? "" : ", ") + name;
	}
	metrics.sum.assign(count, 0);
	metrics.most.assign(count, 0);
	metrics.units.assign(count, "");
	metrics.samples.assign(count, 0);
	metrics.on = true;
	LOGI("dqvr: headset figures: %s", all.c_str());
	session_log("headset figures: %s", all.c_str());
}

// Every few frames (dqvr_begin_frame).
void metrics_sample()
{
	if (!metrics.on || ++metrics.frame % 9)
		return;
	for (size_t i = 0; i < metrics.paths.size(); ++i)
	{
		XrPerformanceMetricsCounterMETA counter{XR_TYPE_PERFORMANCE_METRICS_COUNTER_META};
		if (pxrQueryPerformanceMetricsCounterMETA(vr.session, metrics.paths[i], &counter) != XR_SUCCESS)
			continue;
		double value;
		if (counter.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_FLOAT_VALUE_VALID_BIT_META)
			value = counter.floatValue;
		else if (counter.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_UINT_VALUE_VALID_BIT_META)
			value = counter.uintValue;
		else
			continue;
		switch (counter.counterUnit)
		{
			case XR_PERFORMANCE_METRICS_COUNTER_UNIT_PERCENTAGE_META: metrics.units[i] = "%"; break;
			case XR_PERFORMANCE_METRICS_COUNTER_UNIT_MILLISECONDS_META: metrics.units[i] = " ms"; break;
			case XR_PERFORMANCE_METRICS_COUNTER_UNIT_BYTES_META: metrics.units[i] = " B"; break;
			case XR_PERFORMANCE_METRICS_COUNTER_UNIT_HERTZ_META: metrics.units[i] = " Hz"; break;
			default: metrics.units[i] = ""; break;
		}
		metrics.sum[i] += value;
		metrics.most[i] = metrics.samples[i] ? std::max(metrics.most[i], value) : value;
		++metrics.samples[i];
	}
}

// With each perf: line (perf_frame_end).
void metrics_log()
{
	if (!metrics.on)
		return;
	std::string line = "headset:";
	bool any = false;
	for (size_t i = 0; i < metrics.paths.size(); ++i)
	{
		if (!metrics.samples[i])
			continue;
		char item[160];
		snprintf(item, sizeof(item), "%s %s %.2f (most %.2f)%s", any ? "," : "", metrics.names[i].c_str(), metrics.sum[i] / metrics.samples[i],
			metrics.most[i], metrics.units[i]);
		line += item;
		any = true;
		metrics.sum[i] = 0;
		metrics.most[i] = 0;
		metrics.samples[i] = 0;
	}
	if (!any)
		return;
	LOGI("dqvr: %s", line.c_str());
	session_log("%s", line.c_str());
}

bool has_extension(const std::vector<XrExtensionProperties> &available, const char *name)
{
	for (const auto &e : available)
		if (!std::strcmp(e.extensionName, name))
			return true;
	return false;
}

bool open_loader()
{
	void *lib = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_LOCAL);
	if (!lib)
	{
		LOGE("dqvr: cannot load libopenxr_loader.so: %s", dlerror());
		return false;
	}
	pxrGetInstanceProcAddr = reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(lib, "xrGetInstanceProcAddr"));
	if (!pxrGetInstanceProcAddr)
	{
		LOGE("dqvr: xrGetInstanceProcAddr not found in the loader");
		return false;
	}
	return true;
}

bool initialise_loader(JavaVM *vm, jobject activity)
{
	PFN_xrInitializeLoaderKHR initialise = nullptr;
	if (pxrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", reinterpret_cast<PFN_xrVoidFunction *>(&initialise)) != XR_SUCCESS || !initialise)
	{
		LOGE("dqvr: xrInitializeLoaderKHR not available");
		return false;
	}
	XrLoaderInitInfoAndroidKHR info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
	info.applicationVM = vm;
	info.applicationContext = activity;
	return check(initialise(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR *>(&info)), "xrInitializeLoaderKHR");
}

bool create_instance(JavaVM *vm, jobject activity)
{
	// Functions usable before an instance exists: only these may be asked
	// for without one (asking for the rest drew a loader error each at
	// startup, and a stricter runtime could fail them); the rest once the
	// instance exists (below).
	const auto global = [](const char *name, PFN_xrVoidFunction *out) {
		if (pxrGetInstanceProcAddr(XR_NULL_HANDLE, name, out) != XR_SUCCESS)
			*out = nullptr;
	};
	global("xrEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_xrVoidFunction *>(&pxrEnumerateInstanceExtensionProperties));
	global("xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction *>(&pxrCreateInstance));
	uint32_t count = 0;
	if (!pxrEnumerateInstanceExtensionProperties || !check(pxrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr), "xrEnumerateInstanceExtensionProperties"))
		return false;
	std::vector<XrExtensionProperties> available(count, {XR_TYPE_EXTENSION_PROPERTIES});
	pxrEnumerateInstanceExtensionProperties(nullptr, count, &count, available.data());

	std::vector<const char *> enabled{
		XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
		XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
	};
	for (const char *required : enabled)
		if (!has_extension(available, required))
		{
			LOGE("dqvr: the runtime lacks %s", required);
			return false;
		}
	if (has_extension(available, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME))
	{
		enabled.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
		vr.has_refresh_rate = true;
	}
	// Fixed foveated rendering: the edges of each eye's image, which the
	// lenses blur anyway, are drawn at lower resolution.
	if (has_extension(available, XR_FB_FOVEATION_EXTENSION_NAME) &&
		has_extension(available, XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME) &&
		has_extension(available, XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME))
	{
		enabled.push_back(XR_FB_FOVEATION_EXTENSION_NAME);
		enabled.push_back(XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME);
		enabled.push_back(XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME);
		vr.has_foveation = true;
	}
	// The headset's own performance figures (metrics_start).
	if (has_extension(available, XR_META_PERFORMANCE_METRICS_EXTENSION_NAME))
	{
		enabled.push_back(XR_META_PERFORMANCE_METRICS_EXTENSION_NAME);
		vr.has_performance_metrics = true;
	}
	// The menus' panel (a layer of its own) filtered more finely by the
	// compositor: its text is seen smaller than its image (build 72).
	if (has_extension(available, XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME))
	{
		enabled.push_back(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
		vr.has_layer_settings = true;
	}

	XrInstanceCreateInfoAndroidKHR android_info{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
	android_info.applicationVM = vm;
	android_info.applicationActivity = activity;

	XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
	info.next = &android_info;
	// (Release 1.0) The name the headset's VR system knows the app by.
	std::strncpy(info.applicationInfo.applicationName, "DXX-Reality", XR_MAX_APPLICATION_NAME_SIZE - 1);
	info.applicationInfo.applicationVersion = 1;
	std::strncpy(info.applicationInfo.engineName, "D1X-Rebirth", XR_MAX_ENGINE_NAME_SIZE - 1);
	info.applicationInfo.engineVersion = 1;
	info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
	info.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
	info.enabledExtensionNames = enabled.data();
	if (!pxrCreateInstance || !check(pxrCreateInstance(&info, &vr.instance), "xrCreateInstance"))
		return false;
	load_functions(vr.instance);

	XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
	if (XR_SUCCEEDED(pxrGetInstanceProperties(vr.instance, &properties)))
		LOGI("dqvr: OpenXR runtime %s %u.%u.%u", properties.runtimeName,
			XR_VERSION_MAJOR(properties.runtimeVersion), XR_VERSION_MINOR(properties.runtimeVersion), XR_VERSION_PATCH(properties.runtimeVersion));
	return true;
}

bool create_session()
{
	XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO};
	system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	if (!check(pxrGetSystem(vr.instance, &system_info, &vr.system), "xrGetSystem"))
		return false;
	XrSystemProperties system_properties{XR_TYPE_SYSTEM_PROPERTIES};
	if (XR_SUCCEEDED(pxrGetSystemProperties(vr.instance, vr.system, &system_properties)))
		LOGI("dqvr: system \"%s\"", system_properties.systemName);

	// The spec requires this call before creating a session.
	XrGraphicsRequirementsOpenGLESKHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
	if (!check(pxrGetOpenGLESGraphicsRequirementsKHR(vr.instance, vr.system, &requirements), "xrGetOpenGLESGraphicsRequirementsKHR"))
		return false;

	XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
	binding.display = eglGetCurrentDisplay();
	binding.context = eglGetCurrentContext();
	EGLint config_id = 0;
	eglQueryContext(binding.display, binding.context, EGL_CONFIG_ID, &config_id);
	const EGLint attributes[] = {EGL_CONFIG_ID, config_id, EGL_NONE};
	EGLint found = 0;
	EGLConfig config = nullptr;
	eglChooseConfig(binding.display, attributes, &config, 1, &found);
	binding.config = config;
	if (binding.display == EGL_NO_DISPLAY || binding.context == EGL_NO_CONTEXT)
	{
		LOGE("dqvr: no current EGL context");
		return false;
	}

	XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
	session_info.next = &binding;
	session_info.systemId = vr.system;
	if (!check(pxrCreateSession(vr.instance, &session_info, &vr.session), "xrCreateSession"))
		return false;

	XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
	space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	space_info.poseInReferenceSpace.orientation.w = 1;
	return check(pxrCreateReferenceSpace(vr.session, &space_info, &vr.local_space), "xrCreateReferenceSpace");
}

XrPath path(const char *text)
{
	XrPath p = XR_NULL_PATH;
	pxrStringToPath(vr.instance, text, &p);
	return p;
}

// Touch controller actions. A failure here leaves VR working without input.
void create_actions()
{
	XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
	std::strcpy(set_info.actionSetName, "flight");
	std::strcpy(set_info.localizedActionSetName, "Flight");
	if (!check(pxrCreateActionSet(vr.instance, &set_info, &vr.action_set), "xrCreateActionSet"))
		return;

	std::vector<XrActionSuggestedBinding> bindings;
	for (int i = 0; i < ACTION_COUNT; ++i)
	{
		XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
		info.actionType = action_info[i].type;
		std::strncpy(info.actionName, action_info[i].name, XR_MAX_ACTION_NAME_SIZE - 1);
		std::strncpy(info.localizedActionName, action_info[i].description, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
		if (!check(pxrCreateAction(vr.action_set, &info, &vr.actions[i]), "xrCreateAction"))
			return;
		bindings.push_back({vr.actions[i], path(action_info[i].binding)});
	}

	XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
	suggested.interactionProfile = path("/interaction_profiles/oculus/touch_controller");
	suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
	suggested.suggestedBindings = bindings.data();
	if (!check(pxrSuggestInteractionProfileBindings(vr.instance, &suggested), "xrSuggestInteractionProfileBindings"))
		return;

	XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
	attach.countActionSets = 1;
	attach.actionSets = &vr.action_set;
	if (check(pxrAttachSessionActionSets(vr.session, &attach), "xrAttachSessionActionSets"))
	{
		vr.actions_ready = true;
		LOGI("dqvr: Touch controller actions ready");
		// Where each controller points (the menus' pointer).
		for (int hand = 0; hand < 2; ++hand)
		{
			XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
			space.action = vr.actions[hand ? RIGHT_AIM : LEFT_AIM];
			space.poseInActionSpace.orientation.w = 1;
			if (!pxrCreateActionSpace || !check(pxrCreateActionSpace(vr.session, &space, &vr.aim_space[hand]), "xrCreateActionSpace"))
				vr.aim_space[hand] = XR_NULL_HANDLE;
		}
	}
}

float dead_zone(float v)
{
	const float a = std::fabs(v);
	if (a < DEAD_ZONE)
		return 0;
	return std::copysign((a - DEAD_ZONE) / (1 - DEAD_ZONE), v);
}

int64_t choose_format()
{
	uint32_t count = 0;
	pxrEnumerateSwapchainFormats(vr.session, 0, &count, nullptr);
	std::vector<int64_t> formats(count);
	pxrEnumerateSwapchainFormats(vr.session, count, &count, formats.data());
	// Rebirth's colours are already gamma-encoded. With an sRGB swapchain and
	// sRGB write conversion switched off, they reach the display unchanged.
	if (vr.srgb_write_control)
		for (auto f : formats)
			if (f == GL_SRGB8_ALPHA8)
				return f;
	for (auto f : formats)
		if (f == GL_RGBA8)
			return f;
	return formats.empty() ? GL_RGBA8 : formats[0];
}

// Fixed foveated rendering (0 off .. 3 high): the middle of each eye's image
// is drawn at full resolution, rings further out at a half and a quarter. It
// saves GPU time where the lenses blur anyway. From build 90 the level can
// change as the game runs: the setting's in the game, a step or two higher
// while the GPU is busy (the steady frame rate, below), and none on the
// menus' screens and the automap (playtest: not needed there), where the
// eyes' images hold little but the automap's lines and the pointer.
int foveation_applied = -1;	// the level the eyes' images were last given
bool foveation_unavailable = false;

void set_foveation(int level, const char *why)
{
	level = std::clamp(level, 0, 3);
	if (level == foveation_applied || foveation_unavailable)
		return;
	if (!vr.has_foveation || !pxrCreateFoveationProfileFB || !pxrDestroyFoveationProfileFB || !pxrUpdateSwapchainFB)
	{
		LOGI("dqvr: fixed foveated rendering unavailable");
		session_log("foveation: unavailable");
		foveation_unavailable = true;
		return;
	}
	XrFoveationLevelProfileCreateInfoFB level_info{XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB};
	level_info.level = static_cast<XrFoveationLevelFB>(level);
	level_info.verticalOffset = 0;
	level_info.dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB;
	XrFoveationProfileCreateInfoFB profile_info{XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB};
	profile_info.next = &level_info;
	XrFoveationProfileFB profile = XR_NULL_HANDLE;
	foveation_applied = level;	// tried once per change, whatever comes of it
	if (!check(pxrCreateFoveationProfileFB(vr.session, &profile_info, &profile), "xrCreateFoveationProfileFB"))
		return;
	bool ok = true;
	for (auto &target : vr.eyes)
	{
		XrSwapchainStateFoveationFB state{XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB};
		state.profile = profile;
		ok = check(pxrUpdateSwapchainFB(target.swapchain, reinterpret_cast<XrSwapchainStateBaseHeaderFB *>(&state)), "xrUpdateSwapchainFB") && ok;
	}
	pxrDestroyFoveationProfileFB(profile);
	static const char *const names[] = {"off", "low", "medium", "high"};
	LOGI("dqvr: fixed foveated rendering %s (%s)%s", names[level], why, ok ? "" : " (not applied)");
	session_log("foveation: %s (%s)%s", names[level], why, ok ? "" : " (not applied)");
}

// As the swapchains are made: the setting's level.
void apply_foveation()
{
	set_foveation(dqvr_settings()->foveation, "as set");
}

// --- The steady frame rate (build 90) -----------------------------------------
// Playtest (after build 89): "run pretty smoothly without major drops away from
// 90 fps even in heavy sections", by "a smooth/gradual (non jarring)
// reduction in fidelity ... when things get busy": not jittery, "i don't want
// the image suddenly changing at once", and flexible enough that there are
// almost never major drops. Build 88's session: in the heavy fights the
// headset's GPU time a frame averaged 10 to 12 ms (90 Hz allows 11.1), its
// CPU time 5 to 9 ms: the GPU sets the pace, so it is the GPU's work that
// is eased.
//
// One number, the pressure (0 .. 1), follows how busy the GPU is: it rises
// while the GPU's time a frame (smoothed over about a tenth of a second) is
// over the aim (steady_aim, 10 ms), the faster the further over (1.5 ms over:
// from none to all in under a second), and a little at once for each frame
// missed while the GPU is within half a millisecond of the aim (frames missed
// for the CPU's sake, a texture put in place, aren't the GPU's to ease); it
// falls slowly (from all to none in
// about 14 s) while the GPU is a millisecond or more under the aim, and holds
// in between, so it settles rather than see-saws. What it eases, each by
// degrees, one after another as it rises:
// - lights (0 to 0.6): the dynamic lights least seen (faint, small and far
//   away: their brightness times how much of the view their reach covers) dim
//   and go, down to a quarter of them at most (never your ship's own light or
//   the doors'; build 91 kept a quarter, from build 92 15%); each fades
//   over a fraction of a second, so none pops. Each
//   light a wall carries costs its work at every pixel of it.
// - relief and shine (0.25 to 0.75): drawn in from the far distance to about
//   11 m at most, fading out over the last 40% (dqgl_set_detail_distance);
//   past it walls are drawn flat, and the relief's work isn't done there.
//   (Build 92 also faded corner shading, softened edges and seam blending
//   this way: the wall shader with them was slower everywhere, the HUD's
//   drawing included, so build 93 took them out again: BUILD_LOG.)
// - foveation (from 0.6, and a second step from 0.9, as steady_foveation
//   allows): one step at a time, at most one a second, back down only once
//   the pressure has stayed low for 3 s. The one change that is a step, not
//   a fade: it is at the edges of the view, where the lenses blur anyway.
// The headset's own figure for the app's GPU time (XR_META_performance_
// metrics) is the measure; our timers (read back a frame or two late) give
// it frame by frame, plus what they miss (on a tiled GPU, loading and
// storing each pass's image), learnt from the headset's figure as it goes.
// Off on the menus' screens and the automap (it holds), in the effects probe
// and while a level warms up (none eased). Logged every 10 s (steady:).
constexpr float STEADY_RISE = 1.2f / 1.5f;	// pressure a second per ms over the aim
constexpr float STEADY_FALL = 0.07f;	// pressure a second while well under it
constexpr float STEADY_UNDER = 1.0f;	// ms under the aim before it falls
constexpr float STEADY_LATE_STEP = 0.04f;	// added for a frame missed near the limit
constexpr float STEADY_LATE_WITHIN = 0.5f;	// ms under the aim, at most, for that
constexpr float STEADY_LIGHTS_UNTIL = 0.6f;	// lights eased fully at this pressure
constexpr float STEADY_RELIEF_FROM = 0.25f, STEADY_RELIEF_UNTIL = 0.75f;
// (Build 115; playtest: fine with foveation keeping the frame rate, if not
// janky): its first step sooner (0.4, from 0.6), before frames are missed,
// and back only after 5 s low (from 3), so it doesn't go back and forth.
constexpr float STEADY_FOVEATION_UP[2] = {0.4f, 0.9f}, STEADY_FOVEATION_DOWN[2] = {0.15f, 0.6f};
constexpr double STEADY_FOVEATION_GAP = 1.0, STEADY_FOVEATION_LOW_FOR = 5.0;
constexpr float RELIEF_FAR_FROM = 200, RELIEF_FAR_NEAREST = 40;	// world units (40: about 11 m at 3.6 a metre)
constexpr float RELIEF_FADE = 0.4f;	// the far part over which relief fades out
constexpr float LIGHTS_KEPT_LEAST = 0.15f;	// of the lights, at most eased (build 91: a quarter; playtesting showed nothing)
constexpr int LIGHTS_KEPT_ALWAYS = 6;

struct Steady
{
	float pressure = 0;
	float gpu = 0;	// the GPU's time a frame, estimated, smoothed (ms)
	bool gpu_valid = false;
	float own = 0;	// our timers' frame time, smoothed more (ms), to learn the offset by
	float offset = 2.5f;	// what our timers miss, ms (learnt from the headset's figure)
	int metric = -2;	// the headset's app/gpu_frametime among metrics' counters (-1 none, -2 not looked for)
	double headset_value = -1;
	double last = 0;	// the last frame's time
	float dt = 0;	// its length (s)
	bool game_view = false;	// this frame is the game's view
	float lights = 0, relief = 0;	// how far each is eased (0 .. 1)
	int foveation_steps = 0;
	double foveation_changed = 0, low_since = -1;
	float light_threshold = 0;	// lights less important than this fade, those under half of it go
	long lights_frame = -1;	// the frame the threshold was last worked out in
	long ignore_until = 0;	// frames whose GPU time isn't taken (a warm-up's, coming back late)
	// For the log (steady:, with each perf: line).
	double pressure_sum = 0;
	float pressure_most = 0;
	int frames = 0, steps_frames[3] = {};
	double gpu_sum = 0;
	int gpu_frames = 0, late_eased = 0;
	double lights_seen = 0, lights_dimmed = 0, lights_out = 0;
	int light_frames = 0;
	float relief_nearest = 0;	// 0: not drawn in
};
Steady steady;

float smooth01(float x)
{
	x = std::clamp(x, 0.0f, 1.0f);
	return x * x * (3 - 2 * x);
}

bool warmup_active();

// A whole frame's GPU time from our timers (perf_gpu_end), ms. Not a level's
// warm-up's (putting textures in place), nor for a few frames after it.
void steady_gpu_frame(double ms)
{
	if (warmup_active() || frame_serial < steady.ignore_until)
		return;
	if (!steady.gpu_valid)
	{
		steady.gpu = static_cast<float>(ms) + steady.offset;
		steady.own = static_cast<float>(ms);
		steady.gpu_valid = true;
		return;
	}
	steady.gpu += (static_cast<float>(ms) + steady.offset - steady.gpu) * 0.12f;
	steady.own += (static_cast<float>(ms) - steady.own) * 0.03f;
	steady.gpu_sum += steady.gpu;
	++steady.gpu_frames;
}

// The headset's figure for the app's GPU time, read each frame: what our
// timers miss is learnt from it, over a couple of seconds.
void steady_read_headset()
{
	if (steady.metric == -2)
	{
		steady.metric = -1;
		for (size_t i = 0; i < metrics.names.size(); ++i)
			if (metrics.names[i] == "app/gpu_frametime")
				steady.metric = static_cast<int>(i);
	}
	if (steady.metric < 0 || !metrics.on || !steady.gpu_valid)
		return;
	XrPerformanceMetricsCounterMETA counter{XR_TYPE_PERFORMANCE_METRICS_COUNTER_META};
	if (pxrQueryPerformanceMetricsCounterMETA(vr.session, metrics.paths[static_cast<size_t>(steady.metric)], &counter) != XR_SUCCESS)
		return;
	double value;
	if (counter.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_FLOAT_VALUE_VALID_BIT_META)
		value = counter.floatValue;
	else if (counter.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_UINT_VALUE_VALID_BIT_META)
		value = counter.uintValue;
	else
		return;
	// Only fresh figures, in a frame's range (not a level's loading).
	if (value == steady.headset_value || value <= 0.5 || value > 40)
		return;
	steady.headset_value = value;
	steady.offset += (std::clamp(static_cast<float>(value) - steady.own, 0.0f, 6.0f) - steady.offset) * 0.02f;
}

// Once a frame (dqvr_begin_frame, before the eyes' images are taken), with
// the time since the last frame (ms) and whether this frame is the game's.
void steady_frame(double now, double interval_ms, bool game_view)
{
	const dqvr_settings_t &set = *dqvr_settings();
	steady.dt = steady.last > 0 ? static_cast<float>(std::clamp(now - steady.last, 0.0, 0.1)) : 0.0f;
	steady.last = now;
	steady.game_view = game_view;
	steady_read_headset();
	const bool probing = probe_measuring() >= 0;
	if (!set.steady || probing || warmup_active())
	{
		steady.pressure = 0;
		steady.foveation_steps = 0;
		steady.low_since = -1;
		if (probing)
			steady.light_threshold = 0;	// the probe measures every effect as set, at once
	}
	else if (game_view && steady.gpu_valid)
	{
		// (Build 125) The aim is for 90 Hz's frame; a slower display (72
		// Hz) has that much longer.
		const float aim = set.steady_aim * (perf.period > 0.001 ? static_cast<float>(perf.period * 90.0) : 1.0f);
		float &p = steady.pressure;
		if (steady.gpu > aim)
			p += (steady.gpu - aim) * STEADY_RISE * steady.dt;
		else if (steady.gpu < aim - STEADY_UNDER)
			p -= STEADY_FALL * steady.dt;
		// A frame missed (a vsync passed) while the GPU is near its limit
		// (not one missed for the CPU: a texture put in place, a hitch).
		if (perf.period > 0 && interval_ms > 1500 * perf.period && steady.gpu > aim - STEADY_LATE_WITHIN)
		{
			p += STEADY_LATE_STEP;
			++steady.late_eased;
		}
		p = std::clamp(p, 0.0f, 1.0f);
		// Foveation: up a step at once (at most one a second), down only once
		// the pressure has stayed low for a while.
		const int most = std::clamp(set.steady_foveation, 0, 2);
		int &steps = steady.foveation_steps;
		const bool gap = now - steady.foveation_changed >= STEADY_FOVEATION_GAP;
		if (steps < most && p >= STEADY_FOVEATION_UP[steps] && gap)
		{
			++steps;
			steady.foveation_changed = now;
			steady.low_since = -1;
		}
		else if (steps > 0 && p <= STEADY_FOVEATION_DOWN[steps - 1])
		{
			if (steady.low_since < 0)
				steady.low_since = now;
			else if (now - steady.low_since >= STEADY_FOVEATION_LOW_FOR && gap)
			{
				--steps;
				steady.foveation_changed = now;
				steady.low_since = -1;
			}
		}
		else
			steady.low_since = -1;
		steps = std::min(steps, most);
	}
	const float p = steady.pressure;
	steady.lights = smooth01(p / STEADY_LIGHTS_UNTIL) * std::clamp(set.steady_lights, 0.0f, 1.0f);
	steady.relief = smooth01((p - STEADY_RELIEF_FROM) / (STEADY_RELIEF_UNTIL - STEADY_RELIEF_FROM)) * std::clamp(set.steady_relief, 0.0f, 1.0f);
	if (steady.relief > 0)
	{
		// (Not named "far": Android's headers define far and near as nothing.)
		const float reach = RELIEF_FAR_FROM * std::pow(RELIEF_FAR_NEAREST / RELIEF_FAR_FROM, steady.relief);
		dqgl_set_detail_distance(reach * (1 - RELIEF_FADE), reach);
		steady.relief_nearest = steady.relief_nearest > 0 ? std::min(steady.relief_nearest, reach) : reach;
	}
	else
		dqgl_set_detail_distance(0, 0);
	// The eyes' images' foveation: none on a screen or the automap.
	set_foveation(game_view ? set.foveation + steady.foveation_steps : 0, !game_view ? "a screen or the automap" :
		steady.foveation_steps ? "the game, busy" : "the game");
	if (game_view)
	{
		steady.pressure_sum += p;
		steady.pressure_most = std::max(steady.pressure_most, p);
		++steady.frames;
		++steady.steps_frames[std::clamp(steady.foveation_steps, 0, 2)];
	}
}

// This eye's dynamic lights, eased (dqvr_set_pixel_lights): into `out`, the
// ones kept, the fading ones dimmed. Returns how many.
int steady_ease_lights(int count, const float *lights, std::vector<float> &out)
{
	struct Light { float importance; bool always; };
	static std::vector<Light> info;
	static std::vector<float> ranked;
	info.resize(static_cast<size_t>(count));
	ranked.clear();
	for (int i = 0; i < count; ++i)
	{
		const float *l = lights + i * 8;
		float w = l[7];
		const bool door = w > 7.5f;
		if (door)
			w -= 8;
		const bool own = w > 3.5f;
		if (own)
			w -= 4;
		const bool dim = w > 1.5f;
		const float d = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
		const float reach = dim ? 4 * std::sqrt(std::max(l[3], 0.0f)) : l[3];
		const float bright = std::max({l[4], l[5], l[6]});
		const float importance = bright * std::min(1.0f, reach / std::max(d, 1.0f));
		info[static_cast<size_t>(i)] = {importance, door || own};
		if (!door && !own)
			ranked.push_back(importance);
	}
	// Once a frame (the first eye): the threshold, eased towards the
	// importance of the first light past those kept.
	if (steady.lights_frame != frame_serial)
	{
		steady.lights_frame = frame_serial;
		const int n = static_cast<int>(ranked.size());
		const int keep = std::max(LIGHTS_KEPT_ALWAYS,
			static_cast<int>(std::ceil(n * (1 - (1 - LIGHTS_KEPT_LEAST) * steady.lights))));
		float target = 0;
		if (steady.lights > 0 && n > keep)
		{
			std::nth_element(ranked.begin(), ranked.begin() + keep, ranked.end(), std::greater<float>());
			target = ranked[static_cast<size_t>(keep)];
		}
		const float tau = target > steady.light_threshold ? 0.25f : 0.6f;
		steady.light_threshold += (target - steady.light_threshold) * (1 - std::exp(-steady.dt / tau));
		if (steady.light_threshold < 1e-5f && target == 0)
			steady.light_threshold = 0;
	}
	const float t = steady.light_threshold;
	out.clear();
	int kept = 0, dimmed = 0, gone = 0;
	for (int i = 0; i < count; ++i)
	{
		const float *l = lights + i * 8;
		float scale = 1;
		if (t > 0 && !info[static_cast<size_t>(i)].always)
			scale = smooth01((info[static_cast<size_t>(i)].importance - 0.5f * t) / (0.5f * t));
		if (scale < 0.02f)
		{
			++gone;
			continue;
		}
		out.insert(out.end(), l, l + 8);
		if (scale < 1)
		{
			float *c = &out[out.size() - 8];
			c[4] *= scale;
			c[5] *= scale;
			c[6] *= scale;
			++dimmed;
		}
		++kept;
	}
	steady.lights_seen += count;
	steady.lights_dimmed += dimmed;
	steady.lights_out += gone;
	++steady.light_frames;
	return kept;
}

// With each perf: line.
void steady_log()
{
	const dqvr_settings_t &set = *dqvr_settings();
	if (set.steady && steady.frames > 0)
	{
		const int f = steady.frames;
		const int lf = std::max(steady.light_frames, 1);
		char relief[48] = "relief not drawn in";
		if (steady.relief_nearest > 0)
			snprintf(relief, sizeof(relief), "relief drawn in to %.0f units", steady.relief_nearest);
		session_log("steady: pressure avg %.2f most %.2f (aim %.2f ms, GPU estimate avg %.2f ms, our timers miss %.2f); "
			"foveation +1 %.0f%% +2 %.0f%% of frames; lights dimmed %.1f, gone %.1f of %.1f an eye; %s; %d missed frames eased",
			steady.pressure_sum / f, steady.pressure_most, set.steady_aim, steady.gpu_frames ? steady.gpu_sum / steady.gpu_frames : 0.0,
			steady.offset, 100.0 * steady.steps_frames[1] / f, 100.0 * steady.steps_frames[2] / f,
			steady.lights_dimmed / lf, steady.lights_out / lf, steady.lights_seen / lf, relief, steady.late_eased);
	}
	steady.pressure_sum = 0;
	steady.pressure_most = 0;
	steady.frames = 0;
	steady.steps_frames[0] = steady.steps_frames[1] = steady.steps_frames[2] = 0;
	steady.gpu_sum = 0;
	steady.gpu_frames = 0;
	steady.late_eased = 0;
	steady.lights_seen = steady.lights_dimmed = steady.lights_out = 0;
	steady.light_frames = 0;
	steady.relief_nearest = 0;
}

// --- A level's warm-up (build 90) ----------------------------------------------
// Playtest: "since the very start of the level is slower, maybe ... allow the
// level to load a bit more before the level becomes playable? not extending
// the wait massively but at least to avoid the initial stutter". Build 88's
// level starts: in the first 10 s, 511 textures enlarged in the background
// (4 s of the two workers' time) were put in place 8 a frame, 2 s of the
// main thread's time: 53 late frames. Now, once Rebirth has loaded a level
// and cached its textures (dqvr_level_loaded), it draws the level but
// doesn't run it (dqvr_level_warming: no time passes), with the view dark,
// while the rest are finished and put in place three times as fast, until
// none are left and frames come quickly again, or level_warmup seconds have
// passed since its first frame (then the rest go in as before); then the
// view opens over 0.4 s, as at the start, and the level runs. Logged
// (warm-up:).
constexpr double WARMUP_LEAST = 0.35;	// s held at least, the view dark
constexpr int WARMUP_QUICK_FRAMES = 10;	// on time in a row, with none left, to end it
struct Warmup
{
	bool active = false;
	double loaded = -1, first_frame = -1;
	int pending_at_start = 0, quick = 0, frames = 0;
};
Warmup warmup;

bool warmup_active()
{
	return warmup.active;
}

// Once a frame (dqvr_begin_frame) while warming up: whether it is over.
void warmup_frame(double now, double interval_ms, bool game_view)
{
	if (!warmup.active || !game_view)
		return;
	if (warmup.first_frame < 0)
		warmup.first_frame = now;
	++warmup.frames;
	const int pending = dqgl_background_pending();
	if (pending == 0 && perf.period > 0 && interval_ms < 1500 * perf.period)
		++warmup.quick;
	else
		warmup.quick = 0;
	const double held = now - warmup.first_frame;
	const double most = std::max(static_cast<double>(dqvr_settings()->level_warmup), WARMUP_LEAST);
	if ((held >= WARMUP_LEAST && warmup.quick >= WARMUP_QUICK_FRAMES) || held >= most)
	{
		warmup.active = false;
		steady.gpu_valid = false;	// its frames' GPU time isn't the level's
		steady.ignore_until = frame_serial + 8;
		session_log("warm-up: %.1f s held (%d frames), %.1f s after the level was loaded; %d textures to finish at the start, %d left%s",
			held, warmup.frames, now - warmup.loaded, warmup.pending_at_start, pending, held >= most && pending ? " (the rest go in as it runs)" : "");
	}
}

bool create_swapchains()
{
	uint32_t count = 0;
	pxrEnumerateViewConfigurationViews(vr.instance, vr.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count, nullptr);
	if (count != 2)
	{
		LOGE("dqvr: expected 2 views, got %u", count);
		return false;
	}
	std::array<XrViewConfigurationView, 2> config_views{{{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
	pxrEnumerateViewConfigurationViews(vr.instance, vr.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, config_views.data());

	const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
	vr.srgb_write_control = extensions && std::strstr(extensions, "GL_EXT_sRGB_write_control");

	// Anti-aliasing: tile-based GPUs like the Quest's resolve multisampling
	// on chip as each tile is written out, so it costs little.
	GLsizei samples = 0;
	PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC renderbuffer_storage_ms = nullptr;
	if (extensions && std::strstr(extensions, "GL_EXT_multisampled_render_to_texture"))
	{
		framebuffer_texture_ms = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC>(
			eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
		renderbuffer_storage_ms = reinterpret_cast<PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC>(
			eglGetProcAddress("glRenderbufferStorageMultisampleEXT"));
		GLint max_samples = 0;
		glGetIntegerv(GL_MAX_SAMPLES_EXT, &max_samples);
		if (framebuffer_texture_ms && renderbuffer_storage_ms && dqvr_settings()->anti_aliasing > 1)
			samples = std::min<GLsizei>(dqvr_settings()->anti_aliasing, max_samples);
		// The menus' image 4x whatever the setting (build 72): smooth text
		// and lines.
		if (framebuffer_texture_ms)
			screen_samples = std::min<GLsizei>(4, max_samples);
	}
	LOGI("dqvr: anti-aliasing %s", samples > 1 ? (samples >= 4 ? "4x" : "2x") : "off");
	GLfloat max_anisotropy = 0;
	if (extensions && std::strstr(extensions, "GL_EXT_texture_filter_anisotropic"))
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_anisotropy);
	LOGI("dqvr: anisotropic filtering %d (the GPU allows up to %.0f)", dqvr_settings()->anisotropic_filtering, max_anisotropy);
	const int64_t format = choose_format();
	vr.eye_srgb = format == GL_SRGB8_ALPHA8;
	/* (Build 147) Graphics > Quality's Resolution: the eye images at a share
	 * of the size the headset recommends (100% that size exactly, as every
	 * build before), each side rounded to a multiple of 8 and kept within
	 * what the headset allows. Everything drawn into them (the glow's images,
	 * the cockpit's dust, screenshots, the projection layer) takes its size
	 * from the images; the menus' panels are layers of their own, unchanged.
	 * Read as the images are made: from the next start, as anti-aliasing. */
	const int percent = dqvr_settings()->resolution;
	const auto eye_side = [percent](uint32_t recommended, uint32_t most) {
		if (percent >= 100 || recommended < 64)
			return static_cast<int32_t>(recommended);
		uint32_t side = (recommended * static_cast<uint32_t>(percent) + 50) / 100;
		side = (side + 4) / 8 * 8;
		if (most >= 64)
			side = std::min(side, most);
		return static_cast<int32_t>(std::max<uint32_t>(side, 64));
	};
	LOGI("dqvr: eye images %dx%d (%d%% of the recommended %ux%u), format 0x%llx",
		eye_side(config_views[0].recommendedImageRectWidth, config_views[0].maxImageRectWidth),
		eye_side(config_views[0].recommendedImageRectHeight, config_views[0].maxImageRectHeight), percent,
		config_views[0].recommendedImageRectWidth, config_views[0].recommendedImageRectHeight,
		static_cast<unsigned long long>(format));
	session_log("resolution: %d%%: eye images %dx%d (the headset recommends %ux%u)", percent,
		eye_side(config_views[0].recommendedImageRectWidth, config_views[0].maxImageRectWidth),
		eye_side(config_views[0].recommendedImageRectHeight, config_views[0].maxImageRectHeight),
		config_views[0].recommendedImageRectWidth, config_views[0].recommendedImageRectHeight);

	for (int eye = 0; eye < 2; ++eye)
	{
		auto &target = vr.eyes[eye];
		target.width = eye_side(config_views[eye].recommendedImageRectWidth, config_views[eye].maxImageRectWidth);
		target.height = eye_side(config_views[eye].recommendedImageRectHeight, config_views[eye].maxImageRectHeight);

		XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
		// Images that can be foveated (no flags needed with OpenGL ES).
		XrSwapchainCreateInfoFoveationFB foveation_info{XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB};
		if (vr.has_foveation)
			info.next = &foveation_info;
		info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
		info.format = format;
		info.sampleCount = 1;
		info.width = static_cast<uint32_t>(target.width);
		info.height = static_cast<uint32_t>(target.height);
		info.faceCount = 1;
		info.arraySize = 1;
		info.mipCount = 1;
		if (!check(pxrCreateSwapchain(vr.session, &info, &target.swapchain), "xrCreateSwapchain"))
			return false;

		uint32_t image_count = 0;
		pxrEnumerateSwapchainImages(target.swapchain, 0, &image_count, nullptr);
		target.images.assign(image_count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
		pxrEnumerateSwapchainImages(target.swapchain, image_count, &image_count,
			reinterpret_cast<XrSwapchainImageBaseHeader *>(target.images.data()));

		// (Build 107) Depth and a stencil: the modelled cockpit marks its cabin's
		// solid surfaces in the stencil, and the force field isn't drawn over
		// them (dqcockpit3d.inc, draw_cockpit_model): where its skin came inside
		// the cabin (by the wings' roots, behind the seat) it showed there.
		glGenRenderbuffers(1, &target.depth);
		glBindRenderbuffer(GL_RENDERBUFFER, target.depth);
		if (samples > 1)
			renderbuffer_storage_ms(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, target.width, target.height);
		else
			glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, target.width, target.height);
		glBindRenderbuffer(GL_RENDERBUFFER, 0);

		target.framebuffers.resize(image_count);
		glGenFramebuffers(static_cast<GLsizei>(image_count), target.framebuffers.data());
		for (uint32_t i = 0; i < image_count; ++i)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffers[i]);
			if (samples > 1)
				framebuffer_texture_ms(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.images[i].image, 0, samples);
			else
				glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.images[i].image, 0);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, target.depth);
			const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			if (status != GL_FRAMEBUFFER_COMPLETE)
				LOGE("dqvr: eye %d framebuffer %u incomplete: 0x%x", eye, i, status);
		}
		bind_screen();
	}
	apply_foveation();
	return true;
}

bool headset_is_lighter();	// (build 125) the older graphics chip (below)

void request_refresh_rate()
{
	if (!vr.has_refresh_rate || !pxrEnumerateDisplayRefreshRatesFB || !pxrRequestDisplayRefreshRateFB)
		return;
	uint32_t count = 0;
	pxrEnumerateDisplayRefreshRatesFB(vr.session, 0, &count, nullptr);
	std::vector<float> rates(count);
	pxrEnumerateDisplayRefreshRatesFB(vr.session, count, &count, rates.data());
	float best = 0;
#if DQ_OCULUS_GO
	const float most = 60.5f;
#else
	const float most = headset_is_lighter() ? 72.5f : 90.5f;	// (build 125: the older chip at 72 Hz)
#endif
	for (float r : rates)
		if (r <= most && r > best)
			best = r;
	if (best > 0 && XR_SUCCEEDED(pxrRequestDisplayRefreshRateFB(vr.session, best)))
		LOGI("dqvr: display refresh rate %.0f Hz", best);
}

// SDL_mixer's pause for all sound, when the game is built with it.
extern "C" void Mix_PauseAudio(int pause_on) __attribute__((weak));

void pause_sound(bool pause)
{
	static bool paused = false;
	if (pause == paused || !Mix_PauseAudio)
		return;
	paused = pause;
	Mix_PauseAudio(pause ? 1 : 0);
	LOGI("dqvr: sound %s", pause ? "paused" : "resumed");
	session_log("sound %s", pause ? "paused" : "resumed");
}

// Where your head is when you sit normally, in the tracking space (Descent's
// axes, metres): the seat's origin, which the cockpit and the world view are
// placed around. The tracking space starts wherever the headset was when the
// game started (often while it was being put on), so with seat_auto the game
// takes the seat from where your head settles a moment after you are in, and
// again after you recentre (holding the Meta button). Until then the view
// stays dark (see the curtain), so that nothing jumps when it is set.
struct Seat
{
	float origin[3] = {0, 0, 0};
	bool set = false;
	double focused_at = -1;	// when you were first in (the session focused)
	double wait_until = 0;	// don't settle before this time
	double deadline = 0;	// settle by this time, wherever your head is
	double steady_since = -1;
	float steady_at[3] = {0, 0, 0};
};
Seat seat;
constexpr double SEAT_SETTLE_SECONDS = 1.0, SEAT_STEADY_SECONDS = 0.6, SEAT_DEADLINE_SECONDS = 4.0;
constexpr double RECENTRE_SETTLE_SECONDS = 0.3, RECENTRE_DEADLINE_SECONDS = 1.2;
constexpr float SEAT_STEADY_METRES = 0.02f;

#if DQ_OCULUS_GO
void go_reset_tilt_origin();
#endif

void reset_seat(double wait, double deadline)
{
	const double now = seconds_now();
	seat.set = false;
	seat.origin[0] = seat.origin[1] = seat.origin[2] = 0;
	seat.wait_until = now + wait;
	seat.deadline = now + deadline;
	seat.steady_since = -1;
}

void handle_events()
{
	XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
	while (pxrPollEvent(vr.instance, &event) == XR_SUCCESS)
	{
		switch (event.type)
		{
			case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
			{
				const auto &changed = *reinterpret_cast<const XrEventDataSessionStateChanged *>(&event);
				vr.session_state = changed.state;
				LOGI("dqvr: session state %d", static_cast<int>(changed.state));
				switch (changed.state)
				{
					case XR_SESSION_STATE_VISIBLE:
						// Shown, but the controllers go to the system (its menu
						// over the game): noted, as nothing is read meanwhile.
						if (seat.focused_at >= 0)
							session_log("headset: visible, not focused (the controllers aren't the game's)");
						break;
					case XR_SESSION_STATE_FOCUSED:
						// You have the headset on: settle into the seat.
						if (seat.focused_at >= 0)
							session_log("headset: focused again");
						if (seat.focused_at < 0)
						{
							// Before this the headset isn't on you and holds the
							// game back (perf-report.py leaves those windows out).
							seat.focused_at = seconds_now();
							session_log("headset: focused, you're in");
						}
						if (!seat.set)
							reset_seat(SEAT_SETTLE_SECONDS, SEAT_DEADLINE_SECONDS);
						break;
					case XR_SESSION_STATE_READY:
					{
						XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
						begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
						if (check(pxrBeginSession(vr.session, &begin), "xrBeginSession"))
						{
							vr.session_running = true;
							request_refresh_rate();
							static bool noted = false;
							if (!noted)
								launch_note("game: the headset's session began");
							noted = true;
						}
						else
							launch_note("game: the headset's session could not begin");
						pause_sound(false);
						break;
					}
					case XR_SESSION_STATE_STOPPING:
						// Hidden (quitting, or the system's home): silence.
						pause_sound(true);
						pxrEndSession(vr.session);
						vr.session_running = false;
						break;
					case XR_SESSION_STATE_EXITING:
					case XR_SESSION_STATE_LOSS_PENDING:
						// The player quit: go now, rather than playing on unseen
						// until Android stops the app.
						pause_sound(true);
						vr.session_running = false;
						LOGI("dqvr: exiting");
						session_log("exiting");
						std::exit(0);
					default:
						break;
				}
				break;
			}
			case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
				// Recentred: the tracking space now starts at your head; find
				// the seat again once you settle (the view goes dark meanwhile).
				LOGI("dqvr: recentred");
				reset_seat(RECENTRE_SETTLE_SECONDS, RECENTRE_DEADLINE_SECONDS);
#if DQ_OCULUS_GO
				go_reset_tilt_origin();
#endif
				break;
			case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
				LOGW("dqvr: instance loss pending");
				vr.session_running = false;
				break;
			default:
				break;
		}
		event = {XR_TYPE_EVENT_DATA_BUFFER};
	}
}

// OpenXR (x right, y up, z back) to Descent (x right, y up, z forward).
void to_descent(const XrVector3f &v, float out[3])
{
	out[0] = v.x;
	out[1] = v.y;
	out[2] = -v.z;
}

// Settle the seat where your head (between your eyes) stays still for a
// moment, once the wait is over; or, at the deadline, wherever it is.
void update_seat()
{
	float a[3], b[3], centre[3];
	to_descent(vr.views[0].pose.position, a);
	to_descent(vr.views[1].pose.position, b);
	for (int i = 0; i < 3; ++i)
	{
		centre[i] = (a[i] + b[i]) / 2;
		perf.head_sum[i] += centre[i] - seat.origin[i];	// for the log: your head, relative to the seat
	}
	++perf.head_samples;
	if (seat.set || !dqvr_settings()->seat_auto || vr.session_state != XR_SESSION_STATE_FOCUSED)
		return;
	const double now = seconds_now();
	const float dx = centre[0] - seat.steady_at[0], dy = centre[1] - seat.steady_at[1], dz = centre[2] - seat.steady_at[2];
	const bool moved = seat.steady_since < 0 || dx * dx + dy * dy + dz * dz > SEAT_STEADY_METRES * SEAT_STEADY_METRES;
	if (moved)
	{
		std::copy(centre, centre + 3, seat.steady_at);
		seat.steady_since = now;
	}
	const bool settled = !moved && now >= seat.wait_until && now - seat.steady_since >= SEAT_STEADY_SECONDS;
	if (!settled && now < seat.deadline)
		return;
	std::copy(centre, centre + 3, seat.origin);
	seat.set = true;
	const char *const how = settled ? "" : " (did not settle; set at the deadline)";
	LOGI("dqvr: seat set at %+.3f %+.3f %+.3f m from where tracking started%s", centre[0], centre[1], centre[2], how);
	session_log("seat set at %+.3f %+.3f %+.3f m from where tracking started%s", centre[0], centre[1], centre[2], how);
}

XrVector3f rotate(const XrQuaternionf &q, const XrVector3f &v)
{
	// v' = v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)
	const XrVector3f u{q.x, q.y, q.z};
	const XrVector3f c1{u.y * v.z - u.z * v.y + q.w * v.x,
		u.z * v.x - u.x * v.z + q.w * v.y,
		u.x * v.y - u.y * v.x + q.w * v.z};
	const XrVector3f c2{u.y * c1.z - u.z * c1.y, u.z * c1.x - u.x * c1.z, u.x * c1.y - u.y * c1.x};
	return {v.x + 2 * c2.x, v.y + 2 * c2.y, v.z + 2 * c2.z};
}

#if DQ_OCULUS_GO
XrQuaternionf go_quaternion_inverse(const XrQuaternionf &q)
{
	const float length_squared = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
	if (length_squared < 1e-6f)
		return {0, 0, 0, 1};
	const float scale = 1.0f / length_squared;
	return {-q.x * scale, -q.y * scale, -q.z * scale, q.w * scale};
}

XrQuaternionf go_quaternion_multiply(const XrQuaternionf &a, const XrQuaternionf &b)
{
	return {
		a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
		a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
		a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
	};
}

bool go_tilt_origin_known = false;
XrQuaternionf go_tilt_origin{0, 0, 0, 1};

void go_reset_tilt_origin()
{
	go_tilt_origin_known = false;
}

void go_tilt_steering(float out[2])
{
	out[0] = out[1] = 0;
	if (vr.aim_space[1] == XR_NULL_HANDLE || !pxrLocateSpace || pointer_was_shown())
	{
		go_reset_tilt_origin();
		return;
	}
	XrSpaceLocation where{XR_TYPE_SPACE_LOCATION};
	if (XR_FAILED(pxrLocateSpace(vr.aim_space[1], vr.local_space, vr.frame_state.predictedDisplayTime, &where)))
	{
		go_reset_tilt_origin();
		return;
	}
	constexpr XrSpaceLocationFlags known = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
	if ((where.locationFlags & known) != known)
	{
		go_reset_tilt_origin();
		return;
	}
	const XrQuaternionf relative = go_quaternion_multiply(go_quaternion_inverse(vr.views[0].pose.orientation), where.pose.orientation);
	if (!go_tilt_origin_known)
	{
		go_tilt_origin = relative;
		go_tilt_origin_known = true;
		return;
	}
	const XrQuaternionf difference = go_quaternion_multiply(relative, go_quaternion_inverse(go_tilt_origin));
	const XrVector3f direction = rotate(difference, {0, 0, -1});
	out[0] = dead_zone(std::clamp(direction.x * 2.0f, -1.0f, 1.0f));
	out[1] = dead_zone(std::clamp(-direction.y * 2.0f, -1.0f, 1.0f));
}
#endif

// Keys from the controllers' buttons for Rebirth (dqvr_next_key): each a
// press and its release, taken in order.
std::deque<int> pending_keys;
void queue_key(int key)
{
	if (pending_keys.size() < 32)
		pending_keys.push_back(key);
}

// The effects probe, asked for in the Testing menu: started once the game's
// view is drawn again (dqvr_begin_frame).
bool probe_requested = false;
bool presenting_screen = false;	// present_screen's frame (not the game's view)
// A menu over the game (the Graphics page in flight, dqvr_set_menu_over_game):
// the game's view drawn under it, the pointer read in the game's frame.
bool menu_over_game = false;
bool pointer_in_game_frame = false;	// read in this frame's dqvr_begin_frame
bool reading_over_game = false;	// read_pointer, from the game's frame: the panel's place over the game

// The menu button, down or not this frame. A tap is Escape (in flight, the
// game's menu; in menus, back). Held past SCREENSHOT_HOLD_SECONDS (a tap in
// the left hand says so) and let go, a screenshot. Until build 72 a tap
// switched the look and holding 3 s started the effects probe (now in the
// Testing menu); the screenshot was taken as the second passed, not on
// letting go. Until build 120, held on to LOOK_HOLD_SECONDS it went through
// the looks (dqvr_next_look); now the split view is dev mode's (playtest:
// "get rid of any controller shortcuts that toggle the render switch").
// Build 128 (for the public version): screenshots only with dev mode on (the
// dev mode menu says how); otherwise the button is the menu's however long it
// is held (a player holding it a little long got a screenshot, not the menu).
// Returns 1 when a tap ends.
int track_menu(bool down)
{
	static double down_at = -1;
	static bool held = false;
	const double now = seconds_now();
	if (down)
	{
		if (down_at < 0)
		{
			down_at = now;
			held = false;
		}
		else if (!held && dqvr_dev_mode() && now - down_at >= SCREENSHOT_HOLD_SECONDS)
		{
			held = true;
			dqvr_haptic(DQVR_HAND_LEFT, 0.6f, 0.08f);
		}
		return 0;
	}
	if (down_at < 0)
		return 0;
	down_at = -1;
	if (!held)
	{
		queue_key(DQVR_KEY_ESCAPE);
		return 1;
	}
	{
		screenshot_requested = true;
		screenshot_waited = 0;
		session_log("screenshot requested (the menu button held and let go)");
	}
	return 0;
}

// Sync the controllers and read whether the menu button is down: for a
// frame where nothing else read them (dqvr_poll_events).
bool read_menu_alone(bool *down)
{
	if (!vr.actions_ready || !vr.session_running || vr.session_state != XR_SESSION_STATE_FOCUSED)
		return false;
	XrActiveActionSet active{vr.action_set, XR_NULL_PATH};
	XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
	sync.countActiveActionSets = 1;
	sync.activeActionSets = &active;
	if (XR_FAILED(pxrSyncActions(vr.session, &sync)))
		return false;
	XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
	info.action = vr.actions[MENU];
	XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
	*down = XR_SUCCEEDED(pxrGetActionStateBoolean(vr.session, &info, &state)) && state.isActive && state.currentState;
	return true;
}

}

extern "C" {

int dqvr_init(void)
{
	if (vr.initialised)
	{
		// (Build 120) Not in a fresh process (DescentActivity starts the game
		// in one): what this process set up before is all there is.
		static bool noted = false;
		if (!noted)
			launch_note("game: VR set up again in the same process: its last session is all there is");
		noted = true;
		return vr.available;
	}
	vr.initialised = true;
	launch_note("game: started; setting up VR");

	dqvr_settings();	// load or create dxx-reality.ini
	dqgl_set_texture_upscale(dqvr_settings()->texture_upscale);
	dqgl_set_bump(dqvr_settings()->bump, dqvr_settings()->shine);
	dqgl_set_corner_strength(dqvr_settings()->corners);

	JNIEnv *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
	jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
	JavaVM *vm = nullptr;
	if (!env || !activity || env->GetJavaVM(&vm) != JNI_OK)
	{
		LOGE("dqvr: no Java VM or activity");
		return 0;
	}
	// Keep a global reference: OpenXR holds on to the activity.
	activity = env->NewGlobalRef(activity);

	if (!open_loader() || !initialise_loader(vm, activity) || !create_instance(vm, activity) ||
		!create_session() || !create_swapchains())
	{
		LOGE("dqvr: VR is not available; staying in flat mode");
		launch_note("game: VR not available");
		return 0;
	}
	launch_note("game: VR set up (an OpenXR session made)");
	create_actions();
	metrics_start();
	vr.available = true;
	LOGI("dqvr: ready (%.1f world units per metre, %s steering)", dqvr_settings()->units_per_meter,
		dqvr_settings()->head_steering ? "head" : "stick");
	session_log("session started: build %d, %.1f world units per metre, %s steering", DQ_BUILD_NUMBER, dqvr_settings()->units_per_meter,
		dqvr_settings()->head_steering ? "head" : "stick");
	LOGI("dqvr: build %d", DQ_BUILD_NUMBER);
	return 1;
}

int dqvr_session_running(void)
{
	return vr.available && vr.session_running;
}

void dqvr_poll_events(void)
{
	if (!vr.available)
		return;
	handle_events();
	// A screen where the game drew no eyes (the level's end, menus,
	// loading): shown on a panel ahead, rather than leaving the headset on
	// the last frame, frozen. It reads the controllers itself (the pointer,
	// the buttons as keys, the menu button).
	const bool screen = !eyes_drawn && vr.session_running;
	// Otherwise, once a frame (Rebirth's frame swap): if nothing read the
	// controllers this frame, the menu button is still watched.
	if (!input_read && !screen)
	{
		bool down = false;
		if (read_menu_alone(&down))
			track_menu(down);
	}
	if (screen)
		present_screen();
	else if (pointer_in_game_frame)
		note_menu_over_game();
	else
		note_game_view();
	pointer_in_game_frame = false;
	input_read = false;
	eyes_drawn = false;
	// A screenshot asked for where nothing could be drawn is dropped,
	// rather than taken by surprise later.
	if (screenshot_requested && ++screenshot_waited > SCREENSHOT_WAIT_SWAPS)
	{
		screenshot_requested = false;
		session_log("screenshot not taken: nothing in the headset is being drawn on this screen");
	}
}

int dqvr_begin_frame(void)
{
	if (!vr.available)
		return 0;
	handle_events();
	if (!vr.session_running)
		return 0;
	// The effects probe asked for in the Testing menu, once the game's view
	// is back.
	if (probe_requested && !presenting_screen)
	{
		probe_requested = false;
		probe_start();
	}

	XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
	vr.frame_state = {XR_TYPE_FRAME_STATE};
	if (!check(pxrWaitFrame(vr.session, &wait, &vr.frame_state), "xrWaitFrame"))
		return 0;
	{
		const double now = seconds_now();
		perf.period = vr.frame_state.predictedDisplayPeriod * 1e-9;
		if (perf.window_start == 0)
			perf.window_start = now;
		const double interval = perf.last_wait > 0 ? (now - perf.last_wait) * 1000 : 0;
		if (perf.last_wait > 0)
		{
			perf.interval_sum += interval;
			perf.interval_max = std::max(perf.interval_max, interval);
			if (perf.period > 0 && interval > 1500 * perf.period)
				++perf.late;
		}
		perf.last_wait = perf.frame_start = now;
		++perf.frames;
		// The time moving surfaces (lava) follow.
		dqgl_set_time(static_cast<float>(std::fmod(now, 10000.0)));
		probe_update();
		metrics_sample();
		++frame_serial;
		// The steady frame rate and a level's warm-up (build 90): this
		// frame is the game's unless a screen or the automap began it.
		warmup_frame(now, interval, !presenting_screen);
		steady_frame(now, interval, !presenting_screen);
	}
	XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
	if (!check(pxrBeginFrame(vr.session, &begin), "xrBeginFrame"))
		return 0;
	vr.in_frame = true;

	bool render = vr.frame_state.shouldRender;
	if (render)
	{
		XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
		locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
		locate.displayTime = vr.frame_state.predictedDisplayTime;
		locate.space = vr.local_space;
		XrViewState view_state{XR_TYPE_VIEW_STATE};
		uint32_t count = 0;
		vr.views = {{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
		render = XR_SUCCEEDED(pxrLocateViews(vr.session, &locate, &view_state, 2, &count, vr.views.data())) &&
			(view_state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);
		if (render && (view_state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT))
			update_seat();
	}
	if (!render)
	{
		XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
		end.displayTime = vr.frame_state.predictedDisplayTime;
		end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		pxrEndFrame(vr.session, &end);
		vr.in_frame = false;
		return 0;
	}

	for (auto &target : vr.eyes)
	{
		XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		pxrAcquireSwapchainImage(target.swapchain, &acquire, &target.acquired);
		XrSwapchainImageWaitInfo image_wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
		image_wait.timeout = XR_INFINITE_DURATION;
		pxrWaitSwapchainImage(target.swapchain, &image_wait);
	}
	// A menu over the game: its pointer, read in the game's frame (its pose
	// at this frame's time).
	if (menu_over_game && !presenting_screen)
	{
		reading_over_game = true;
		read_pointer();
		reading_over_game = false;
		pointer_in_game_frame = true;
	}
	perf_gpu_begin();
	return 1;
}

void dqvr_bind_eye(int eye)
{
	// Textures enlarged in the background since the last frame, a few at a
	// time (each is a quarter of a megabyte, with its mipmaps to make).
	if (eye == 0)
		dqgl_upload_upscaled_within(warmup.active ? WARMUP_UPSCALED_PER_FRAME : UPSCALED_PER_FRAME,
			warmup.active ? WARMUP_UPSCALED_MS_PER_FRAME : UPSCALED_MS_PER_FRAME);
	auto &target = vr.eyes[eye & 1];
	glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffers[target.acquired]);
	dqgl_set_viewport_scale(1, 0, 0);
	dqgl_set_flat_target(0);
	perf_stage(eye & 1 ? STAGE_WORLD_R : STAGE_WORLD_L);
	if (vr.srgb_write_control)
		glDisable(GL_FRAMEBUFFER_SRGB_EXT);
	glViewport(0, 0, target.width, target.height);
	glDisable(GL_SCISSOR_TEST);
	glDepthMask(GL_TRUE);
	glStencilMask(0xFF);
	glClearColor(0, 0, 0, 0);
	glClearStencil(0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);	// (build 107: the stencil too: nothing to load)
	// While the world is drawn, alpha marks surfaces that give off light (the
	// compositor ignores this layer's alpha).
	dqgl_set_mark_emissive(1);
	dqgl_set_emissive(0);
	probe_eye(eye);
}

void dqvr_apply_eye_viewport(int eye)
{
	const auto &target = vr.eyes[eye & 1];
	glViewport(0, 0, target.width, target.height);
}

void dqvr_eye_view(int eye, struct dqvr_eye_view_t *view)
{
	const XrView &v = vr.views[eye & 1];
	to_descent(v.pose.position, view->position);
	for (int i = 0; i < 3; ++i)
		view->position[i] -= seat.origin[i];	// relative to the seat
	to_descent(rotate(v.pose.orientation, {1, 0, 0}), view->rvec);
	to_descent(rotate(v.pose.orientation, {0, 1, 0}), view->uvec);
	to_descent(rotate(v.pose.orientation, {0, 0, -1}), view->fvec);
	view->tan_left = std::tan(v.fov.angleLeft);
	view->tan_right = std::tan(v.fov.angleRight);
	view->tan_down = std::tan(v.fov.angleDown);
	view->tan_up = std::tan(v.fov.angleUp);
}

void dqvr_end_frame(void)
{
	if (!vr.in_frame)
		return;
	bind_screen();

	std::array<XrCompositionLayerProjectionView, 2> layer_views{};
	for (int eye = 0; eye < 2; ++eye)
	{
		auto &target = vr.eyes[eye];
		XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		pxrReleaseSwapchainImage(target.swapchain, &release);

		auto &lv = layer_views[eye];
		lv = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
		lv.pose = vr.views[eye].pose;
		lv.fov = vr.views[eye].fov;
		lv.subImage.swapchain = target.swapchain;
		lv.subImage.imageRect.offset = {0, 0};
		lv.subImage.imageRect.extent = {target.width, target.height};
		lv.subImage.imageArrayIndex = 0;
	}

	XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
	layer.space = vr.local_space;
	layer.viewCount = 2;
	layer.views = layer_views.data();
	std::vector<const XrCompositionLayerBaseHeader *> layers;
	// A screen shown (present_screen): the panels first, as layers of their
	// own, then the eyes' images over them, see-through but for the pointer.
	std::array<XrCompositionLayerQuad, 3> quads{};
	XrCompositionLayerSettingsFB quad_settings{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
	quad_settings.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB;
	if (menu_frame.layers)
	{
		for (int i = 0; i < 3; ++i)
		{
			if (menu_frame.hide_screen || (i == 1 && !menu_frame.keyboard) || (i == 2 && !menu_frame.hint))
				continue;	// (build 104: none while the panel waits, before it is first shown)
			auto &q = quads[i];
			const auto &l = menu_layers.layer[i];
			q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
			if (vr.has_layer_settings)
				q.next = &quad_settings;
			q.space = vr.local_space;
			q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
			q.subImage.swapchain = l.swapchain;
			q.subImage.imageRect.offset = {0, 0};
			q.subImage.imageRect.extent = {l.width, l.height};
			q.subImage.imageArrayIndex = 0;
			q.pose = i == 2 ? menu_frame.hint_pose : i ? menu_frame.keyboard_pose : menu_frame.screen_pose;
			q.size = i == 2 ? XrExtent2Df{SCREEN_PANEL_WIDTH, HINT_PANEL_HEIGHT}
				: i ? XrExtent2Df{KEYBOARD_PANEL_WIDTH, KEYBOARD_PANEL_HEIGHT} : XrExtent2Df{SCREEN_PANEL_WIDTH, SCREEN_PANEL_HEIGHT};
			layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader *>(&q));
		}
		layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
	}
	const bool screen_frame = menu_frame.layers;
	menu_frame = {};
	layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer));
	// (Build 120) The loading box kept up over the dark view (LoadingPanel),
	// over the eyes' images.
	XrCompositionLayerQuad loading_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
	if (!screen_frame && loading_panel.ready && menu_layers.ready && curtain_open <= 0)
	{
		const auto &l = menu_layers.layer[0];
		if (vr.has_layer_settings)
			loading_quad.next = &quad_settings;
		loading_quad.space = vr.local_space;
		loading_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		loading_quad.subImage.swapchain = l.swapchain;
		loading_quad.subImage.imageRect.offset = {0, 0};
		loading_quad.subImage.imageRect.extent = {l.width, l.height};
		loading_quad.subImage.imageArrayIndex = 0;
		loading_quad.pose = loading_panel.pose;
		loading_quad.size = XrExtent2Df{SCREEN_PANEL_WIDTH, SCREEN_PANEL_HEIGHT};
		layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader *>(&loading_quad));
		if (!loading_panel.shown)
			loading_panel.since = seconds_now();
		loading_panel.shown = true;
	}
	{
		// (Build 120) The first frame shown, in launches.log.
		static bool noted = false;
		if (!noted)
			launch_note("game: its first frame shown");
		noted = true;
	}

	XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
	end.displayTime = vr.frame_state.predictedDisplayTime;
	end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
	end.layerCount = static_cast<uint32_t>(layers.size());
	end.layers = layers.data();
	perf_gpu_end();
	check(pxrEndFrame(vr.session, &end), "xrEndFrame");
#if DQ_OCULUS_GO
	bind_screen();
#endif
	vr.in_frame = false;
	eyes_drawn = true;
	perf_frame_end();
}

void dqvr_setup_eye_projection(int eye, float *scale_x, float *scale_y)
{
	dqvr_apply_eye_viewport(eye);
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight);
	const float td = std::tan(fov.angleDown), tu = std::tan(fov.angleUp);
	// Rebirth divides view-space x by tan_x and y by tan_y, so its symmetric
	// projection covers the wider side of the eye's (asymmetric) field of view.
	const float tan_x = std::max(std::fabs(tl), std::fabs(tr));
	const float tan_y = std::max(std::fabs(td), std::fabs(tu));
	*scale_x = 1.0f / tan_x;
	*scale_y = 1.0f / tan_y;
	// Asymmetric frustum in that scaled space; Rebirth hands GL (x, y, -z).
	const float l = tl / tan_x * NEAR_PLANE, r = tr / tan_x * NEAR_PLANE;
	const float b = td / tan_y * NEAR_PLANE, t = tu / tan_y * NEAR_PLANE;
	const float n = NEAR_PLANE, f = FAR_PLANE;
	GLfloat m[16] = {};
	m[0] = 2 * n / (r - l);
	m[5] = 2 * n / (t - b);
	m[8] = (r + l) / (r - l);
	m[9] = (t + b) / (t - b);
	m[10] = -(f + n) / (f - n);
	m[11] = -1;
	m[14] = -2 * f * n / (f - n);
	dqgl_MatrixMode(DQGL_PROJECTION);
	dqgl_LoadMatrixf(m);
	dqgl_MatrixMode(DQGL_MODELVIEW);

	const auto *cfg = dqvr_settings();
	const float units = cfg->units_per_meter;
	// Sprite volume: the point between the eyes, from this eye, along its
	// right and up (Rebirth's units).
	{
		dqvr_eye_view_t here, other;
		dqvr_eye_view(eye & 1, &here);
		dqvr_eye_view((eye & 1) ^ 1, &other);
		float half[3];
		for (int k = 0; k < 3; ++k)
			half[k] = (other.position[k] - here.position[k]) / 2 * units;
		dqgl_set_eye_shift(half[0] * here.rvec[0] + half[1] * here.rvec[1] + half[2] * here.rvec[2],
			half[0] * here.uvec[0] + half[1] * here.uvec[1] + half[2] * here.uvec[2]);
	}
	// The haze is the mine's air; outside (the exit sequence), a thin fog
	// over the surface instead (the planet and stars clear of it).
	if (outside)
		dqgl_set_haze(cfg->haze, OUTSIDE_FOG_COLOR, OUTSIDE_FOG_START * units, OUTSIDE_FOG_DISTANCE * units, OUTSIDE_FOG_STRENGTH,
			tan_x, tan_y);
	else
		dqgl_set_haze(cfg->haze, HAZE_COLOR, HAZE_START * units, cfg->haze_distance * units, cfg->haze_strength,
			tan_x, tan_y);
}

float dqvr_units_per_meter(void)
{
	return dqvr_settings()->units_per_meter;
}

int dqvr_get_input(struct dqvr_input_t *input)
{
	*input = {};
	if (!vr.actions_ready || !vr.session_running || vr.session_state != XR_SESSION_STATE_FOCUSED)
	{
#if DQ_OCULUS_GO
		go_reset_tilt_origin();
#endif
		return 0;
	}

	XrActiveActionSet active{vr.action_set, XR_NULL_PATH};
	XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
	sync.countActiveActionSets = 1;
	sync.activeActionSets = &active;
	if (XR_FAILED(pxrSyncActions(vr.session, &sync)))
		return 0;
	input_read = true;
	// The game reading its controls while the pointer was last shown: the
	// first frame after a screen (build 94). Until then the held trigger
	// was only caught at that frame's swap (note_game_view), after the game
	// had read it: the click that saved a game (or chose anything else on a
	// screen), still held, fired one shot as the game came back (playtest,
	// after build 93; build 76 had stopped the rest, not that first one).
	// Now from this read on: released to the game until let go, as before.
	if (pointer_was_shown())
		hold_buttons_from_screen();

	const auto stick = [](Action a, float out[2]) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
		if (XR_SUCCEEDED(pxrGetActionStateVector2f(vr.session, &info, &state)) && state.isActive)
		{
			out[0] = dead_zone(state.currentState.x);
			out[1] = dead_zone(state.currentState.y);
		}
	};
	const auto value = [](Action a) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
		if (XR_SUCCEEDED(pxrGetActionStateFloat(vr.session, &info, &state)) && state.isActive)
			return state.currentState < DEAD_ZONE ? 0.0f : (state.currentState - DEAD_ZONE) / (1 - DEAD_ZONE);
		return 0.0f;
	};
	const auto button = [](Action a, int &down, int *pressed) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
		if (XR_SUCCEEDED(pxrGetActionStateBoolean(vr.session, &info, &state)) && state.isActive)
		{
			down = state.currentState;
			if (pressed)
				*pressed = state.currentState && state.changedSinceLastSync;
		}
	};

	stick(LEFT_STICK, input->left_stick);
	stick(RIGHT_STICK, input->right_stick);
#if DQ_OCULUS_GO
	float tilt[2];
	go_tilt_steering(tilt);
	if (tilt[0] != 0 || tilt[1] != 0)
	{
		input->right_stick[0] = std::clamp(input->right_stick[0] + tilt[0], -1.0f, 1.0f);
		input->right_stick[1] = std::clamp(input->right_stick[1] + tilt[1], -1.0f, 1.0f);
	}
#endif
	// The buttons (build 104: each giving the action the Controls page puts
	// on it): how far each is pressed, 0..1, the triggers and grips by how
	// hard, the rest 0 or 1.
	float raw[DQVR_BUTTONS] = {};
	{
		const struct
		{
			Action action;
			int button;
		} digital[] = {{BUTTON_A, DQVR_BUTTON_A}, {BUTTON_B, DQVR_BUTTON_B}, {BUTTON_X, DQVR_BUTTON_X}, {BUTTON_Y, DQVR_BUTTON_Y},
			{LEFT_STICK_CLICK, DQVR_BUTTON_LEFT_STICK}, {RIGHT_STICK_CLICK, DQVR_BUTTON_RIGHT_STICK}};
		for (const auto &d : digital)
		{
			int down = 0;
			button(d.action, down, nullptr);
			raw[d.button] = down ? 1.0f : 0.0f;
		}
		raw[DQVR_BUTTON_LEFT_TRIGGER] = value(LEFT_TRIGGER);
		raw[DQVR_BUTTON_RIGHT_TRIGGER] = value(RIGHT_TRIGGER);
		raw[DQVR_BUTTON_LEFT_GRIP] = value(LEFT_GRIP);
		raw[DQVR_BUTTON_RIGHT_GRIP] = value(RIGHT_GRIP);
	}
	// A button still held from the screen just closed: released, to the
	// game, until it is let go (button_from_screen): the click that saved
	// doesn't fire, B pressed to go back doesn't change weapons.
	static bool held_logged[DQVR_BUTTONS] = {};	// (build 94: once a hold, so a session shows it)
	for (int b = 0; b < DQVR_BUTTONS; ++b)
	{
		bool &from_screen = button_from_screen[b];
		if (from_screen && raw[b] < TRIGGER_RELEASED)
			from_screen = false;
		if (from_screen)
		{
			if (!held_logged[b])
				session_log("input: %s held over from a screen: not used until let go", BUTTON_NAMES[b]);
			held_logged[b] = true;
			raw[b] = 0;
		}
		else
			held_logged[b] = false;
	}
	// Down, with some give for the triggers and grips (pressed past
	// TRIGGER_PRESSED, let go below TRIGGER_RELEASED).
	static bool was_down[DQVR_BUTTONS] = {};
	bool pressed_now[DQVR_BUTTONS] = {};
	for (int b = 0; b < DQVR_BUTTONS; ++b)
	{
		const bool down = was_down[b] ? raw[b] > TRIGGER_RELEASED : raw[b] > TRIGGER_PRESSED;
		pressed_now[b] = down && !was_down[b];
		was_down[b] = down;
	}
	// The buttons themselves (kconfig: B leaves the automap).
	input->left_trigger = raw[DQVR_BUTTON_LEFT_TRIGGER];
	input->right_trigger = raw[DQVR_BUTTON_RIGHT_TRIGGER];
	input->left_grip = raw[DQVR_BUTTON_LEFT_GRIP];
	input->right_grip = raw[DQVR_BUTTON_RIGHT_GRIP];
	input->a = was_down[DQVR_BUTTON_A];
	input->b = was_down[DQVR_BUTTON_B];
	input->x = was_down[DQVR_BUTTON_X];
	input->y = was_down[DQVR_BUTTON_Y];
	input->a_pressed = pressed_now[DQVR_BUTTON_A];
	input->b_pressed = pressed_now[DQVR_BUTTON_B];
	input->x_pressed = pressed_now[DQVR_BUTTON_X];
	input->y_pressed = pressed_now[DQVR_BUTTON_Y];
	input->left_stick_pressed = pressed_now[DQVR_BUTTON_LEFT_STICK];
	input->right_stick_pressed = pressed_now[DQVR_BUTTON_RIGHT_STICK];
	// Each action from its button; a single press as it is pressed, but on
	// the automap's button as it is let go.
	const dqvr_settings_t &set = *dqvr_settings_for_edit();	// (build 105: ours, not the original look's copy, which a change on the Controls page doesn't reach)
	const int automap = set.automap_button;
	for (int a = 0; a < DQVR_DOS; ++a)
	{
		const int b = set.control[a];
		input->action[a] = raw[b];
		if (!CONTROL_ACTIONS[a].held && b != automap)
			input->action_pressed[a] = pressed_now[b];
	}
	// The automap's button (Y unless changed): held AUTOMAP_HOLD_SECONDS,
	// the automap (a tap in that hand says so), before it is let go (build
	// 75); let go sooner, its own action (build 88: the next secondary
	// weapon).
	{
		static double since = -1;
		static bool held = false;
		const double now = seconds_now();
		const int own = action_on(set, automap);
		if (was_down[automap])
		{
			if (since < 0)
			{
				since = now;
				held = false;
			}
			else if (!held && now - since >= AUTOMAP_HOLD_SECONDS)
			{
				held = true;
				input->automap_pressed = 1;
				const bool left = automap == DQVR_BUTTON_X || automap == DQVR_BUTTON_Y || automap == DQVR_BUTTON_LEFT_TRIGGER ||
					automap == DQVR_BUTTON_LEFT_GRIP || automap == DQVR_BUTTON_LEFT_STICK;
				dqvr_haptic(left ? DQVR_HAND_LEFT : DQVR_HAND_RIGHT, 0.5f, 0.05f);
			}
		}
		else if (since >= 0)
		{
			if (!held)
			{
				input->automap_tapped = 1;
				if (own >= 0 && !CONTROL_ACTIONS[own].held)
					input->action_pressed[own] = 1;
			}
			since = -1;
		}
	}
	// The menu button: a press is Escape (the game's menu); held, a
	// screenshot or the look (track_menu).
	int menu = 0;
	button(MENU, menu, nullptr);
	input->menu_pressed = track_menu(menu != 0);
	return 1;
}

}

// --- Rebirth's console output to logcat --------------------------------------
// Rebirth prints its messages to stdout, which Android discards. Send them to
// logcat (tag "Rebirth") so they land in the install script's logs.

namespace {

int stdio_pipe[2] = {-1, -1};

void *forward_stdio(void *)
{
	FILE *in = fdopen(stdio_pipe[0], "r");
	if (!in)
		return nullptr;
	char line[1024];
	while (std::fgets(line, sizeof(line), in))
	{
		std::size_t n = std::strlen(line);
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = 0;
		if (n)
			__android_log_write(ANDROID_LOG_INFO, "Rebirth", line);
	}
	return nullptr;
}

__attribute__((constructor)) void redirect_stdio_to_logcat()
{
	if (pipe(stdio_pipe) != 0)
		return;
	setvbuf(stdout, nullptr, _IOLBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);
	dup2(stdio_pipe[1], STDOUT_FILENO);
	dup2(stdio_pipe[1], STDERR_FILENO);
	pthread_t thread;
	if (pthread_create(&thread, nullptr, forward_stdio, nullptr) == 0)
		pthread_detach(thread);
}

}

// --- settings, body frame, head steering and the gunsight ------------------

namespace {

struct V3
{
	float x = 0, y = 0, z = 0;
};

V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 normalize(V3 a)
{
	const float l = std::sqrt(dot(a, a));
	return l > 0 ? a * (1 / l) : a;
}

// Orientation as rows: right, up, forward (Descent's axes: x right, y up,
// z forward, which is left-handed: right = up x forward).
struct M3
{
	V3 r{1, 0, 0}, u{0, 1, 0}, f{0, 0, 1};
};

M3 from_floats(const float m[9])
{
	return {{m[0], m[1], m[2]}, {m[3], m[4], m[5]}, {m[6], m[7], m[8]}};
}

void to_floats(const M3 &m, float out[9])
{
	const V3 rows[3] = {m.r, m.u, m.f};
	for (int i = 0; i < 3; ++i)
	{
		out[i * 3] = rows[i].x;
		out[i * 3 + 1] = rows[i].y;
		out[i * 3 + 2] = rows[i].z;
	}
}

// A vector given in a frame's own axes, expressed in the frame's parent.
V3 in_parent(const M3 &frame, V3 v)
{
	return frame.r * v.x + frame.u * v.y + frame.f * v.z;
}

// Rotate v about the unit axis k by angle a (radians).
V3 rotate_about(V3 v, V3 k, float a)
{
	const float c = std::cos(a), s = std::sin(a);
	return v * c + cross(k, v) * s + k * (dot(k, v) * (1 - c));
}

void orthonormalize(M3 &m)
{
	m.f = normalize(m.f);
	m.r = normalize(cross(m.u, m.f));
	m.u = cross(m.f, m.r);
}

// Version 2: world scale 3.6 (was 4.0). Version 3: haze, coloured light,
// anti-aliasing. Version 4: denser haze (70 m, 0.75), dynamic light 1.1.
// Version 5: HUD panels, vibration. Version 6: dynamic light 1.0, per-shot
// vibration setting. Version 7: full 3D cockpit, Descent's own reticle.
// Version 8: reticle size and opacity, turning momentum. Version 9: more
// turning momentum (0.23 s). Version 10: cockpit eye height, dashboard
// distance, glass tint. Version 11: eyes 2.5 cm lower and 7.5 cm forward in
// the cockpit, glass halfway back, steadier rolling and knocks.
// Version 12: the seat found from where your head settles (seat_auto),
// rolling a little quicker, glass 15% fainter.
// Version 13: the cockpit back where playtesting liked it in build 25 (eight
// screenshots, with the head at the seat): eyes 2.5 cm below and 7.5 cm
// ahead of its eye point.
// Version 14: gentle auto-levelling on (auto_level, now a speed), glow 20%
// softer.
// Version 15: auto-levelling 20% stronger, glass 10% fainter.
// Version 16: glass another 10% fainter.
// Version 17: fixed foveated rendering (foveation), medium.
// Version 18: per-pixel dynamic lighting (pixel_lighting), on.
// Version 19: bump mapping and shine (bump, shine), 1.
// Version 20: corner shading (corners), 1; a nearer, stronger haze (24 m,
// 0.8) that starts 6 m out.
// Version 21: particles (particles), 1; lava's shimmer (surface_motion), on.
// Version 22: haze 10% weaker (0.72), glow 0.72.
// Version 23: stick steering again (the menu button no longer switches it).
// Version 24: softened edges (edges), 1.
// Version 25: glass 15% fainter (0.1), haze 5% stronger (0.756).
// Version 26: glass a further 10% fainter (0.09), its glare a setting of its
// own (glass_glare, 0.026: 10% stronger than it was).
// Version 27: glass 25% less milky again (0.0675), its glare as it was.
// Version 30: glass 10% less milky (0.0492), its glare as it was.
// Version 31: glass 10% less milky again (0.0443), its glare 15% stronger (0.0299).
// Version 32: glass 10% less milky again (0.0399), its glare 5% stronger (0.0314).
constexpr int SETTINGS_VERSION = 33;
constexpr float DEFAULT_TURN_SMOOTHING = 0.23f;
constexpr float DEFAULT_DYNAMIC_LIGHT = 1.0f;
constexpr float DEFAULT_HAZE_DISTANCE = 24.0f, DEFAULT_HAZE_STRENGTH = 0.756f;
constexpr float DEFAULT_UNITS_PER_METER = 3.6f;
constexpr dqvr_settings_t DEFAULTS{
	DEFAULT_UNITS_PER_METER,
	0,	// head_steering
	1,	// reticle
	0.35f, 0.72f,	// reticle_size, reticle_opacity
	0, 0, 0.36f,	// ship_wiggle, turn_roll, auto_level
	1, DEFAULT_HAZE_DISTANCE, DEFAULT_HAZE_STRENGTH,	// haze, haze_distance, haze_strength
	1,	// colored_light
	DEFAULT_DYNAMIC_LIGHT,	// dynamic_light
	4,	// anti_aliasing
	1,	// hud
	1,	// haptics
	1,	// haptic_shots
	1,	// cockpit
	DEFAULT_TURN_SMOOTHING, 0.85f,	// turn_smoothing, turn_speed
	-0.025f,	// cockpit_eye_height
	0.68f,	// dashboard_distance
	0.0399f,	// glass_tint
	0.0314f,	// glass_glare
	0.075f,	// cockpit_eye_forward
	0.66f,	// roll_speed
	0.36f,	// roll_smoothing
	0.35f,	// impact_spin
	1,	// seat_auto
	8,	// anisotropic_filtering
	0.72f,	// glow
	1.5f,	// object_light
	4,	// texture_upscale
	2,	// foveation
	1,	// pixel_lighting
	1.0f,	// bump
	1.0f,	// shine
	1.0f,	// corners
	1.0f,	// particles
	1,	// surface_motion
	1.0f,	// edges
	0,	// test_all_weapons
	2,	// cockpit_model (build 122: always 2, the cockpit model; not saved)
	1.0f,	// door_lights
	0.5f,	// cloak_cockpit
	1,	// steady
	10.0f,	// steady_aim
	1.0f,	// steady_lights
	1.0f,	// steady_relief
	1,	// steady_foveation
	5.0f,	// level_warmup (build 115: from 3; playtest: "take slightly longer to load textures on start of level (but not too long)")
	1,	// weapon_boxes
	1.0f,	// invulnerable_glow
	0,	// original_look
	// control (build 104): as before the Controls page (builds 75 to 103)
	{DQVR_BUTTON_RIGHT_TRIGGER, DQVR_BUTTON_LEFT_TRIGGER, DQVR_BUTTON_B, DQVR_BUTTON_Y, DQVR_BUTTON_LEFT_GRIP, DQVR_BUTTON_RIGHT_GRIP,
		DQVR_BUTTON_A, DQVR_BUTTON_X, DQVR_BUTTON_RIGHT_STICK, DQVR_BUTTON_LEFT_STICK},
	DQVR_BUTTON_Y,	// automap_button
	1,	// spatial_sound
	1,	// music_recorded (build 107)
	1.0f,	// screen_glare (build 113)
	0,	// test_any_level (build 113; not saved)
	0,	// dev_mode (build 120; from build 121 the pilot's, not saved here)
	0,	// menu_art (build 143: the high-resolution pack's when there; build 144: else the originals as they are)
	100,	// resolution (build 147: the headset's recommended size, as every build before)
};
dqvr_settings_t settings = DEFAULTS;

/* (Build 125, from the release thread) Headsets with the older graphics
 * chip (XR2 Gen 1: about half as fast, with less memory), which the
 * manifest lists, get lighter defaults, detected at start: kept safe
 * rather than tuned, as none is here to test on. Everything the game uses
 * is there on them (the OpenXR extensions are each asked for only if
 * present; the controllers' profile is the Touch one). On "hollywood" and
 * "seacliff": textures enlarged 2x (not 4x: a quarter of their memory), 2x
 * anti-aliasing (not 4x), high foveation, and the display at 72 Hz
 * (request_refresh_rate), the steady frame rate's aim scaled to it; from
 * build 149 the eye images at 80% (Graphics > Quality's Resolution: the
 * cousin's Quest 2 test, December 19, about 70 fps in play against 63 at
 * 100%, little visible difference). Saved settings are kept as set; Reset
 * puts these. Other headsets: unchanged. */
const char *headset_device()
{
	static char device[92] = {};
#if defined(__ANDROID__)
	if (!device[0])
		__system_property_get("ro.product.device", device);
#endif
	return device;
}

bool headset_is_lighter()
{
#if DQ_OCULUS_GO
	return true;
#else
	static const bool lighter = std::strcmp(headset_device(), "hollywood") == 0 || std::strcmp(headset_device(), "seacliff") == 0;
	return lighter;
#endif
}

const dqvr_settings_t &device_defaults()
{
	static const dqvr_settings_t d = [] {
		dqvr_settings_t s = DEFAULTS;
		if (headset_is_lighter())
		{
			s.texture_upscale = 2;
			s.anti_aliasing = 2;
			s.foveation = 3;
			s.resolution = 80;	// (build 149)
		}
		return s;
	}();
	return d;
}
// Each action on a button of its own, the automap on a single press's:
// else (a file edited by hand) the defaults.
bool check_controls(dqvr_settings_t &s)
{
	bool used[DQVR_BUTTONS] = {};
	bool ok = true;
	for (int a = 0; a < DQVR_DOS; ++a)
	{
		const int b = s.control[a];
		ok = ok && b >= 0 && b < DQVR_BUTTONS && !used[b];
		if (b >= 0 && b < DQVR_BUTTONS)
			used[b] = true;
	}
	if (!ok)
	{
		std::copy(std::begin(DEFAULTS.control), std::end(DEFAULTS.control), s.control);
		s.automap_button = DEFAULTS.automap_button;
	}
	const int with = s.automap_button >= 0 && s.automap_button < DQVR_BUTTONS ? action_on(s, s.automap_button) : -1;
	if (with < 0 || CONTROL_ACTIONS[with].held)
	{
		s.automap_button = s.control[DQVR_DO_NEXT_SECONDARY];
		ok = false;
	}
	return ok;
}
dqvr_settings_t settings_at_start = DEFAULTS;	// as the game started (dqvr_init): what takes effect on restart
bool settings_loaded = false;
/* (Build 122: no cockpit_file or cockpit_newest: one cockpit; old lines
 * are ignored.) */

// The look (the left menu button, dqvr_next_look): ours, Descent's own (for
// comparison), split: each eye's view drawn in two halves, ours on the left
// and Descent's on the right (dqvr_begin_half), or split with no cockpit,
// HUD or gunsight (a clean comparison of the world). classic: Descent's look
// is being drawn (all of it, or the right half), and classic_settings the
// settings as Rebirth and our code see them then, every enhancement off.
enum Look { LOOK_OURS, LOOK_ORIGINAL, LOOK_SPLIT, LOOK_SPLIT_CLEAN, LOOKS };
int look = LOOK_OURS;
bool split_look()
{
	return look == LOOK_SPLIT || look == LOOK_SPLIT_CLEAN;
}
// The effects probe runs in our look only, not in the exit sequence.
bool probe_possible()
{
	return look == LOOK_OURS && !world_only && !outside;
}
bool classic = false;
int split_half = 0;	// in the split look, the half being drawn: -1 left (ours), +1 right
float split_fraction = 0.5f;	// and where the halves meet across Rebirth's canvas
dqvr_settings_t classic_settings;

void update_classic_settings()
{
	dqvr_settings_t c = settings;
	c.haze = 0;
	c.colored_light = 0;
	c.dynamic_light = 1;	// Descent's own
	c.anisotropic_filtering = 0;
	c.glow = 0;
	c.object_light = 0;	// Descent's own
	c.pixel_lighting = 0;
	c.bump = c.shine = c.corners = 0;
	c.particles = 0;
	c.surface_motion = 0;
	c.edges = 0;
	/* (Build 125, playtest: the Original look as close to Descent as it
	 * can be, the 3D cockpit without the remaster's effects): the cockpit
	 * opaque when cloaked, no force field, no glass tint or glare on the
	 * windows or the screens. (Shine, the shots' see-through, plasma's,
	 * sprite volume, missiles' trails and glow were already Descent's own
	 * here.) Back as they were set with the Remastered look. */
	c.glass_tint = 0;
	c.glass_glare = 0;
	c.screen_glare = 0;
	c.cloak_cockpit = 1;
	c.invulnerable_glow = 0;
	classic_settings = c;
}

std::string settings_path()
{
	const char *home = std::getenv("D1X_REBIRTH_HOME");
	return std::string(home ? home : "") + "dxx-reality.ini";	// (build 128: descentquest.ini before)
}

// (Build 143) The high-resolution pack in the game's folder, by its name in
// any case (Setup copies it as d1xr-hires.dxa; by hand it could differ).
bool find_hires_pack()
{
	const char *home = std::getenv("D1X_REBIRTH_HOME");
	DIR *d = opendir(home && *home ? home : ".");
	if (!d)
		return false;
	bool found = false;
	static const char name[] = "d1xr-hires.dxa";
	while (const dirent *e = readdir(d))
	{
		size_t i = 0;
		for (; name[i] && e->d_name[i] && std::tolower(static_cast<unsigned char>(e->d_name[i])) == name[i]; ++i)
		{
		}
		if (!name[i] && !e->d_name[i])
		{
			found = true;
			break;
		}
	}
	closedir(d);
	return found;
}

void save_settings()
{
	FILE *f = std::fopen(settings_path().c_str(), "w");
	if (!f)
	{
		LOGW("dqvr: cannot write %s", settings_path().c_str());
		return;
	}
	std::fprintf(f,
		"# DXX-Reality settings\n"
		"version=%d\n"
		"# Gunsight where the guns point: 0 none, 1 Descent's own, 2 a small plus.\n"
		"reticle=%d\n"
		"# Descent's reticle: size (1 = as in the original's view) and opacity (0..1).\n"
		"reticle_size=%.2f\n"
		"reticle_opacity=%.2f\n"
		"# Original ship motions (1 = on): idle bobbing, banking into turns.\n"
		"ship_wiggle=%d\n"
		"turn_roll=%d\n"
		"# The ship levels itself, gently: 0 off, else its top speed as a fraction of Descent's own (45 degrees a second).\n"
		"auto_level=%.2f\n"
		"# Distance haze: on/off, distance in meters (larger = thinner), strength 0..1.\n"
		"haze=%d\n"
		"haze_distance=%.1f\n"
		"haze_strength=%.3f\n"
		"# Lasers, flares and explosions light the walls in their own color.\n"
		"colored_light=%d\n"
		"# Strength of the light cast by lasers, flares and explosions (1 = original).\n"
		"dynamic_light=%.2f\n"
		"# Anti-aliasing samples per pixel: 0 (off), 2 or 4. Takes effect on restart.\n"
		"anti_aliasing=%d\n"
		"# Cockpit gauges and messages on panels below your view.\n"
		"hud=%d\n"
		"# Controller vibration, and the light tap in your right hand per shot.\n"
		"haptics=%d\n"
		"haptic_shots=%d\n"
		"# 1: Descent's full cockpit, in 3D. 0: just its status bar, as a dashboard panel.\n"
		"cockpit=%d\n"
		"# Turning and rolling: seconds to build up and die away (0 = instant), and speed (1 = original).\n"
		"turn_smoothing=%.2f\n"
		"turn_speed=%.2f\n"
		"# The 3D cockpit: your eyes above (+) or below (-) its own eye point (meters),\n"
		"# the dashboard's distance (meters), how much the glass shows (0 clear .. 1 opaque),\n"
		"# and how strongly its diagonal glare streaks show on top of that.\n"
		"cockpit_eye_height=%.3f\n"
		"cockpit_eye_forward=%.3f\n"
		"dashboard_distance=%.2f\n"
		"glass_tint=%.4f\n"
		"glass_glare=%.4f\n"
		"# Rolling (grips): rate as a fraction of turning, and seconds to build up and die away.\n"
		"roll_speed=%.2f\n"
		"roll_smoothing=%.2f\n"
		"# How much hits, blasts and force fields turn the ship (1 = Descent's own, 0 = not at all).\n"
		"impact_spin=%.2f\n"
		"# 1: the seat is where your head settles a few seconds after you put the headset on (and after\n"
		"# recentring); 0: where the headset was when the game started.\n"
		"seat_auto=%d\n"
		"# Textures seen at a slant stay sharp: 0 off, else the most samples, 2 to 16. Takes effect on restart.\n"
		"anisotropic_filtering=%d\n"
		"# A soft glow round what gives off light (lights, lava, screens, shots, explosions): 0 off, 1 as designed, up to 2.\n"
		"glow=%.2f\n"
		"# Robots and other objects are lit this many times the light the walls around them show (0: Descent's own, brighter).\n"
		"object_light=%.2f\n"
		"# Small textures (walls, robots, sprites) enlarged smoothly when loaded: 1 (off), 2 or 4 times. Takes effect on restart.\n"
		"texture_upscale=%d\n"
		"# Fixed foveated rendering, which draws the edges of the view (blurred by the lenses anyway) at lower\n"
		"# resolution to save GPU time: 0 off, 1 low, 2 medium, 3 high. In the game; none on the menus and the automap.\n"
		"foveation=%d\n"
		"# Light from lasers, flares, explosions and your ship lights the walls pixel by pixel (1), or only\n"
		"# at their corners, smeared across them, as in the original (0).\n"
		"pixel_lighting=%d\n"
		"# Relief on rock and metal walls, lit by the level's and the moving lights: 0 off, 1 as designed, up to 2.\n"
		"bump=%.2f\n"
		"# Shine on metal walls: 0 off, 1 as designed, up to 2. Both need pixel_lighting=1.\n"
		"shine=%.2f\n"
		"# Shading where walls meet in inside corners: 0 off, 1 as designed, up to 2. Needs pixel_lighting=1.\n"
		"corners=%.2f\n"
		"# Sparks from explosions and hits, embers off lava, motes in energy centers, trails behind blob shots:\n"
		"# 0 off, 1 as designed, up to 2.\n"
		"particles=%.2f\n"
		"# Lava shimmers and its heat swells: 1 on, 0 off.\n"
		"surface_motion=%d\n"
		"# Edges softened, as real corners are: over about 2 cm the walls' color and light\n"
		"# ease towards each other's and the edge looks slightly rounded. 0 off, 1 as designed, up to 2.\n"
		"edges=%.2f\n"
		"# How strongly the keyed doors' colored lights color the door and walls round them:\n"
		"# 0 not at all (their strips still glow), 1 as designed, up to 2.\n"
		"door_lights=%.2f\n"
		"# How opaque the 3D cockpit is while you're cloaked: 0.5 half seen through, 1 not at all.\n"
		"cloak_cockpit=%.2f\n"
		"# The steady frame rate: when the GPU gets busy, the least noticeable detail is eased off, gradually,\n"
		"# and back when it isn't. 1 on, 0 off.\n"
		"steady=%d\n"
		"# The GPU time a frame it aims to stay under, ms (90 frames a second allow 11.1).\n"
		"steady_aim=%.2f\n"
		"# How far the fainter, farther dynamic lights may be dimmed: 0 never, 1 down to 15%% of them.\n"
		"steady_lights=%.2f\n"
		"# How near relief and shine may draw in: 0 never, 1 to about 11 m.\n"
		"steady_relief=%.2f\n"
		"# How many steps foveation may go up: 0, 1 or 2 (never past high).\n"
		"steady_foveation=%d\n"
		"# A level's first moments held in the dark, at most this many seconds, while its textures are finished\n"
		"# (no stutter as it starts): 0 off.\n"
		"level_warmup=%.1f\n"
		"# The cockpit's weapon screens (Gameplay): 0 Descent's, 1 mirrored (each weapon in the other screen),\n"
		"# 3 the screens swapped, each as Descent's.\n"
		"weapon_boxes=%d\n"
		"# While invulnerable, the force field round the ship and its sparkles: 0 none, 1 as designed, up to 2.\n"
		"invulnerable_glow=%.2f\n"
		"# The look: 0 ours, 1 Descent's own (every enhancement off), as the game starts.\n"
		"original_look=%d\n"
		"# Controls (Options > Controls): each action's button: 0 A, 1 B, 2 X, 3 Y, 4 the left trigger, 5 the right\n"
		"# trigger, 6 the left grip, 7 the right grip, 8 the left stick pressed in, 9 the right stick pressed in;\n"
		"# each on a button of its own. The automap opens on a button held whose own action is a single press.\n",
		SETTINGS_VERSION, settings.reticle,
		settings.reticle_size, settings.reticle_opacity,
		settings.ship_wiggle, settings.turn_roll, settings.auto_level,
		settings.haze, settings.haze_distance, settings.haze_strength,
		settings.colored_light, settings.dynamic_light, settings.anti_aliasing,
		settings.hud, settings.haptics, settings.haptic_shots, settings.cockpit,
		settings.turn_smoothing, settings.turn_speed,
		settings.cockpit_eye_height, settings.cockpit_eye_forward, settings.dashboard_distance, settings.glass_tint,
		settings.glass_glare,
		settings.roll_speed, settings.roll_smoothing, settings.impact_spin, settings.seat_auto,
		settings.anisotropic_filtering, settings.glow, settings.object_light, settings.texture_upscale,
		settings.foveation, settings.pixel_lighting, settings.bump, settings.shine, settings.corners,
		settings.particles, settings.surface_motion, settings.edges,
		settings.door_lights, settings.cloak_cockpit, settings.steady, settings.steady_aim, settings.steady_lights,
		settings.steady_relief, settings.steady_foveation, settings.level_warmup, settings.weapon_boxes, settings.invulnerable_glow,
		settings.original_look);
	for (int a = 0; a < DQVR_DOS; ++a)
		std::fprintf(f, "control_%s=%d\n", CONTROL_ACTIONS[a].key, settings.control[a]);
	std::fprintf(f, "automap_button=%d\n", settings.automap_button);
	std::fprintf(f, "# Sounds heard from where they are in the mine (1), or as Descent pans them, in stereo (0).\n"
		"spatial_sound=%d\n", settings.spatial_sound);
	std::fprintf(f, "# Music: a music pack's recordings, if there (1), or the game's own on the synthesizer (0).\n"
		"music_recorded=%d\n", settings.music_recorded);
	std::fprintf(f, "# The glass on the dashboard's screens (its sheen and glare streaks): 0 none, 1 as designed, up to 2.\n"
		"screen_glare=%.2f\n", settings.screen_glare);
	std::fprintf(f, "# The menus' and briefings' pictures and the fonts (Graphics), from the next start: 0 the high-resolution\n"
		"# pack's when it is there (else as 1), 1 Descent's originals as they are, 2 the originals with the pictures upscaled.\n"
		"menu_art=%d\n", settings.menu_art);
	std::fprintf(f, "# The eye images' size as a percentage of the headset's recommended size (Graphics > Quality),\n"
		"# from the next start: 100, 90, 85 or 80. Lower is softer but lighter on the GPU.\n"
		"resolution=%d\n", settings.resolution);
	/* (Build 121: dev mode is the pilot's, in the pilot's file; an old dev_mode line is ignored.) */
	std::fclose(f);
}

void load_settings()
{
	settings_loaded = true;
	settings = device_defaults();	// (build 125: the older chip's lighter ones)
	session_log("headset: \"%s\"%s", headset_device(),
		headset_is_lighter() ? ": lighter defaults (textures 2x, anti-aliasing 2x, high foveation, 72 Hz, resolution 80%)" : "");
	/* (Build 128) The settings were descentquest.ini until then: taken over
	 * under the new name, so nothing set is lost. */
	{
		const char *home = std::getenv("D1X_REBIRTH_HOME");
		const std::string old = std::string(home ? home : "") + "descentquest.ini";
		if (FILE *existing = std::fopen(settings_path().c_str(), "r"))
			std::fclose(existing);
		else if (std::rename(old.c_str(), settings_path().c_str()) == 0)
			session_log("settings: descentquest.ini taken over as dxx-reality.ini");
	}
	FILE *f = std::fopen(settings_path().c_str(), "r");
	if (!f)
	{
		save_settings();	// write the defaults so they are easy to find
		return;
	}
	int version = 1;
	char line[256];
	while (std::fgets(line, sizeof(line), f))
	{
		char key[64];
		float value;
		if (line[0] == '#' || std::sscanf(line, " %63[a-z_] = %f", key, &value) != 2)
			continue;
		const std::string k = key;
		if (k == "version")
			version = static_cast<int>(value);
		/* (Build 111) The world's scale is fixed (DEFAULT_UNITS_PER_METER): the
		 * cockpit is modelled at it, and another scale bent its geometry.
		 * An old units_per_meter line is ignored. */
		/* (Build 122; playtest: "Steer with your head should not be
		 * available at all") Head steering stays off: an old head_steering
		 * line is ignored, and none is written (its code kept). */
		else if (k == "reticle")
			settings.reticle = std::clamp(static_cast<int>(value), 0, 2);
		else if (k == "ship_wiggle")
			settings.ship_wiggle = value != 0;
		else if (k == "turn_roll")
			settings.turn_roll = value != 0;
		else if (k == "auto_level")
			settings.auto_level = std::clamp(value, 0.0f, 1.0f);
		else if (k == "haze")
			settings.haze = value != 0;
		else if (k == "haze_distance" && value > 0)
			settings.haze_distance = value;
		else if (k == "haze_strength")
			settings.haze_strength = std::clamp(value, 0.0f, 1.0f);
		else if (k == "colored_light")
			settings.colored_light = value != 0;
		else if (k == "dynamic_light")
			settings.dynamic_light = std::clamp(value, 0.0f, 3.0f);
		else if (k == "hud")
			settings.hud = value != 0;
		else if (k == "haptics")
			settings.haptics = value != 0;
		else if (k == "haptic_shots")
			settings.haptic_shots = value != 0;
		else if (k == "cockpit")
			settings.cockpit = value != 0;
		else if (k == "reticle_size" && value > 0)
			settings.reticle_size = std::min(value, 2.0f);
		else if (k == "reticle_opacity")
			settings.reticle_opacity = std::clamp(value, 0.0f, 1.0f);
		else if (k == "turn_smoothing")
			settings.turn_smoothing = std::clamp(value, 0.0f, 2.0f);
		else if (k == "turn_speed" && value > 0)
			settings.turn_speed = std::min(value, 1.5f);
		else if (k == "cockpit_eye_height")
			settings.cockpit_eye_height = std::clamp(value, -0.3f, 0.3f);
		else if (k == "dashboard_distance")
			settings.dashboard_distance = std::clamp(value, 0.45f, 1.2f);
		else if (k == "glass_tint")
			settings.glass_tint = std::clamp(value, 0.0f, 1.0f);
		else if (k == "glass_glare")
			settings.glass_glare = std::clamp(value, 0.0f, 1.0f);
		else if (k == "cockpit_eye_forward")
			settings.cockpit_eye_forward = std::clamp(value, -0.3f, 0.3f);
		else if (k == "roll_speed")
			settings.roll_speed = std::clamp(value, 0.1f, 1.5f);
		else if (k == "roll_smoothing")
			settings.roll_smoothing = std::clamp(value, 0.0f, 2.0f);
		else if (k == "impact_spin")
			settings.impact_spin = std::clamp(value, 0.0f, 1.0f);
		else if (k == "seat_auto")
			settings.seat_auto = value != 0;
		else if (k == "anisotropic_filtering")
			settings.anisotropic_filtering = value >= 2 ? std::min(static_cast<int>(value), 16) : 0;
		else if (k == "glow")
			settings.glow = std::clamp(value, 0.0f, 2.0f);
		else if (k == "object_light")
			settings.object_light = std::clamp(value, 0.0f, 4.0f);
		else if (k == "texture_upscale")
			settings.texture_upscale = value >= 4 ? 4 : value >= 2 ? 2 : 1;
		else if (k == "foveation")
			settings.foveation = std::clamp(static_cast<int>(value), 0, 3);
		else if (k == "pixel_lighting")
			settings.pixel_lighting = value != 0;
		else if (k == "bump")
			settings.bump = std::clamp(value, 0.0f, 2.0f);
		else if (k == "shine")
			settings.shine = std::clamp(value, 0.0f, 2.0f);
		else if (k == "corners")
			settings.corners = std::clamp(value, 0.0f, 2.0f);
		else if (k == "particles")
			settings.particles = std::clamp(value, 0.0f, 2.0f);
		else if (k == "surface_motion")
			settings.surface_motion = value != 0;
		else if (k == "edges")
			settings.edges = std::clamp(value, 0.0f, 2.0f);
		else if (k == "test_all_weapons")
			;	/* (build 108; playtest: "make the test menu toggle for all weapons enabled be off by
				 * default unless I turn it on"): not kept; off at each start, as the Testing menu's
				 * cloak and invulnerability */
		/* (Build 122) One 3D cockpit, the model: an old cockpit_model line is ignored. */
		else if (k == "door_lights")
			settings.door_lights = std::clamp(value, 0.0f, 2.0f);
		else if (k == "cloak_cockpit")
			settings.cloak_cockpit = std::clamp(value, 0.1f, 1.0f);
		else if (k == "steady")
			settings.steady = value != 0;
		else if (k == "steady_aim")
			settings.steady_aim = std::clamp(value, 8.0f, 11.0f);
		else if (k == "steady_lights")
			settings.steady_lights = std::clamp(value, 0.0f, 1.0f);
		else if (k == "steady_relief")
			settings.steady_relief = std::clamp(value, 0.0f, 1.0f);
		else if (k == "steady_foveation")
			settings.steady_foveation = std::clamp(static_cast<int>(value), 0, 2);
		else if (k == "level_warmup")
			settings.level_warmup = std::clamp(value, 0.0f, 5.0f);
		else if (k == "weapon_boxes")
			settings.weapon_boxes = std::clamp(static_cast<int>(value), 0, 3) == 2 ? 1 : std::clamp(static_cast<int>(value), 0, 3);	// (build 108: "mirrored 2" gone; mirrored)
		else if (k == "invulnerable_glow")
			settings.invulnerable_glow = std::clamp(value, 0.0f, 2.0f);
		else if (k == "original_look")
			settings.original_look = value != 0;
		else if (k == "automap_button")
			settings.automap_button = static_cast<int>(value);
		else if (k == "spatial_sound")
			settings.spatial_sound = value != 0;
		else if (k == "music_recorded")
			settings.music_recorded = value != 0;
		else if (k == "screen_glare")
			settings.screen_glare = std::clamp(value, 0.0f, 2.0f);
		else if (k == "menu_art")
			settings.menu_art = std::clamp(static_cast<int>(value), 0, 2);
		else if (k == "resolution")	// (build 147) one of the four offered: the nearest;
		{	// (build 148) nonsense (not a number, under 50 or over 200) keeps the default
			if (std::isfinite(value) && value >= 50 && value <= 200)
				settings.resolution = value >= 95 ? 100 : value >= 87.5f ? 90 : value >= 82.5f ? 85 : 80;
		}
		else if (k.compare(0, 8, "control_") == 0)
		{
			for (int a = 0; a < DQVR_DOS; ++a)
				if (k.compare(8, std::string::npos, CONTROL_ACTIONS[a].key) == 0)
					settings.control[a] = static_cast<int>(value);
		}
		else if (k == "anti_aliasing")
			settings.anti_aliasing = value >= 4 ? 4 : value >= 2 ? 2 : 0;
	}
	std::fclose(f);
	if (!check_controls(settings))	// (build 104)
		LOGI("dqvr: the controls in the settings were not each on a button of their own, or the automap was on a held one: put right");
	if (version < SETTINGS_VERSION)
	{
		// Settings whose defaults changed since that version take the new default.
		if (version < 2)
			settings.units_per_meter = DEFAULT_UNITS_PER_METER;
		if (version < 4)
		{
			settings.haze_distance = DEFAULT_HAZE_DISTANCE;
			settings.haze_strength = DEFAULT_HAZE_STRENGTH;
		}
		if (version < 6)
			settings.dynamic_light = DEFAULT_DYNAMIC_LIGHT;
		if (version < 9)
			settings.turn_smoothing = DEFAULT_TURN_SMOOTHING;
		if (version < 12)
		{
			settings.glass_tint = DEFAULTS.glass_tint;
			settings.roll_speed = DEFAULTS.roll_speed;
			settings.roll_smoothing = DEFAULTS.roll_smoothing;
		}
		if (version < 13)
		{
			settings.cockpit_eye_height = DEFAULTS.cockpit_eye_height;
			settings.cockpit_eye_forward = DEFAULTS.cockpit_eye_forward;
		}
		if (version < 14)
			settings.glow = DEFAULTS.glow;
		if (version < 15)
			settings.auto_level = DEFAULTS.auto_level;
		if (version < 16)
			settings.glass_tint = DEFAULTS.glass_tint;
		if (version < 20)
		{
			settings.haze_distance = DEFAULT_HAZE_DISTANCE;
			settings.haze_strength = DEFAULT_HAZE_STRENGTH;
		}
		if (version < 22)
		{
			settings.haze_strength = DEFAULT_HAZE_STRENGTH;
			settings.glow = DEFAULTS.glow;
		}
		// The menu button no longer switches the steering: head steering
		// switched on with it would stay on.
		if (version < 23)
			settings.head_steering = DEFAULTS.head_steering;
		// The glass's tint, not the haze, was most of the milkiness.
		if (version < 25)
		{
			settings.glass_tint = DEFAULTS.glass_tint;
			settings.haze_strength = DEFAULT_HAZE_STRENGTH;
		}
		// Less milky still, its glare a little stronger (and separate).
		if (version < 26)
		{
			settings.glass_tint = DEFAULTS.glass_tint;
			settings.glass_glare = DEFAULTS.glass_glare;
		}
		if (version < 29)	// builds 56 to 58: 25% less, then 10% less twice
			settings.glass_tint = DEFAULTS.glass_tint;
		if (version < 30)	// build 67: 10% less
			settings.glass_tint = DEFAULTS.glass_tint;
		if (version < 31)	// build 69: 10% less again, its glare 15% stronger
		{
			settings.glass_tint = DEFAULTS.glass_tint;
			settings.glass_glare = DEFAULTS.glass_glare;
		}
		if (version < 32)	// build 81: 10% less again, its glare 5% stronger
		{
			settings.glass_tint = DEFAULTS.glass_tint;
			settings.glass_glare = DEFAULTS.glass_glare;
		}
		if (version < 33 && std::fabs(settings.level_warmup - 3.0f) < 0.05f)	// build 115: the warm-up's most 5 s (was 3)
			settings.level_warmup = DEFAULTS.level_warmup;
		save_settings();
		LOGI("dqvr: settings updated from version %d to %d", version, SETTINGS_VERSION);
	}
}

// The head's orientation (rows, Descent axes) from the last located views.
M3 head_orientation()
{
	M3 h;
	if (!vr.available)
		return h;
	const XrQuaternionf &q = vr.views[0].pose.orientation;
	if (q.x == 0 && q.y == 0 && q.z == 0 && q.w == 0)
		return h;
	float a[3];
	to_descent(rotate(q, {1, 0, 0}), a);
	h.r = {a[0], a[1], a[2]};
	to_descent(rotate(q, {0, 1, 0}), a);
	h.u = {a[0], a[1], a[2]};
	to_descent(rotate(q, {0, 0, -1}), a);
	h.f = {a[0], a[1], a[2]};
	return h;
}

// Body frame for head steering: where "straight ahead" is for your seat.
M3 body;
bool body_valid = false;

// Per eye, what dqvr_eye_world() worked out this frame (for the gunsight,
// and where sounds are heard from: dqvr_head_world).
struct EyeWorld
{
	bool valid = false;
	bool seen = false;	// worked out at least once
	M3 eye;
	M3 ship;
	V3 offset;	// from the viewer's place, world axes, game units
};
std::array<EyeWorld, 2> eye_world;

constexpr float TURN_RATE = 1.6f;	// rad/s at full stick (about 90 degrees/s)
constexpr float ROLL_RATE = 1.6f;
constexpr float STEER_GAIN = 1 / 0.35f;	// full rate beyond about 20 degrees off
constexpr float STEER_LEAD = 0.06f;	// seconds: damping, and anticipates head motion
constexpr float STEER_DEAD_BAND = 0.015f;	// about 1 degree

// Steering errors (pitch, yaw, roll) from the previous game frame.
std::array<float, 3> last_error{};
bool last_error_valid = false;

float steer(int axis, float error, float frametime)
{
	float rate = 0;
	if (last_error_valid && frametime > 0)
	{
		float delta = error - last_error[axis];
		// Errors are angles; take the short way round.
		if (delta > static_cast<float>(M_PI))
			delta -= 2 * static_cast<float>(M_PI);
		else if (delta < -static_cast<float>(M_PI))
			delta += 2 * static_cast<float>(M_PI);
		rate = delta / frametime;
	}
	last_error[axis] = error;
	const float command = error + STEER_LEAD * rate;
	if (std::fabs(command) < STEER_DEAD_BAND)
		return 0;
	return std::clamp(command * STEER_GAIN, -1.0f, 1.0f);
}

// --- Overlays: the gunsight, the HUD panels and the screen flash -------------

// One small shader for everything drawn over the scene. Its output is
// premultiplied alpha (blend ONE, ONE_MINUS_SRC_ALPHA).
//   u_mode 0: solid u_color
//   u_mode 1: the HUD texture, times u_color
//   u_mode 2: a glow in u_color towards the edges of the view (additive)
//   u_mode 3: a texture, opaque (the menus' panel; build 72)
//   u_mode 4: a dot (u_color) with a dark rim, over the quad's uv (the pointer's)
//   u_mode 5: a beam (u_color): soft across (uv x), fading along (uv y; the pointer's ray)
//   u_mode 7: a texture's brightness (its brightest channel) in u_color, opaque (build 103:
//             the controls' reminder, grey whatever palette Rebirth drew it in)
GLuint overlay_program = 0;
EGLContext overlay_context = EGL_NO_CONTEXT;
GLint u_overlay_mvp = -1, u_overlay_mode = -1, u_overlay_color = -1, u_overlay_tex = -1, u_overlay_center = -1;

const char *const overlay_vs = R"(#version 300 es
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
uniform mat4 u_mvp;
out vec2 v_uv;
out vec2 v_ndc;
void main()
{
	gl_Position = u_mvp * vec4(a_pos, 1.0);
	v_uv = a_uv;
	v_ndc = gl_Position.xy / gl_Position.w;
}
)";

const char *const overlay_fs = R"(#version 300 es
precision mediump float;
in vec2 v_uv;
in vec2 v_ndc;
uniform int u_mode;
uniform vec4 u_color;
uniform sampler2D u_tex;
uniform vec2 u_center;
out vec4 o_color;
void main()
{
	if (u_mode == 1)
	{
		vec4 c = texture(u_tex, v_uv);
		if (c.a < 0.004)
			discard;
		o_color = c * u_color;
	}
	else if (u_mode == 2)
	{
		float a = smoothstep(0.45, 1.35, length(v_ndc - u_center));
		o_color = vec4(u_color.rgb * (a * u_color.a), 0.0);
	}
	else if (u_mode == 3)	// (build 107: scaled by u_color, the automap's backdrop dimmed)
		o_color = vec4(texture(u_tex, v_uv).rgb * u_color.rgb, 1.0);
	else if (u_mode == 8)
	{
		// (Build 121) words lifted from the virtual screen, in one colour
		// (u_color): their brightness, premultiplied (draw_float_texts).
		vec4 c = texture(u_tex, v_uv);
		if (c.a < 0.004)
			discard;
		float l = min(c.a, max(c.r, max(c.g, c.b)) * 1.3);
		o_color = vec4(u_color.rgb * l, c.a) * u_color.a;
	}
	else if (u_mode == 7)
	{
		vec3 c = texture(u_tex, v_uv).rgb;
		o_color = vec4(max(c.r, max(c.g, c.b)) * u_color.rgb, 1.0);
	}
	else if (u_mode == 4)
	{
		float r = length(v_uv * 2.0 - 1.0);
		float w = fwidth(r);
		float disc = 1.0 - smoothstep(1.0 - w, 1.0, r);
		float rim = smoothstep(0.62 - w, 0.62, r);
		vec3 c = mix(u_color.rgb, vec3(0.05, 0.05, 0.07), rim);
		float a = disc * mix(u_color.a, 0.75, rim);
		o_color = vec4(c * a, a);
	}
	else if (u_mode == 5)
	{
		float across = 1.0 - abs(v_uv.x * 2.0 - 1.0);
		float a = u_color.a * smoothstep(0.0, 0.7, across) * mix(1.0, 0.35, v_uv.y);
		o_color = vec4(u_color.rgb * a, a);
	}
	else if (u_mode == 6)
	{
		// A soft-edged disc (the automap's dots), premultiplied.
		float r = length(v_uv * 2.0 - 1.0);
		float w = fwidth(r);
		float a = u_color.a * (1.0 - smoothstep(1.0 - w, 1.0, r));
		o_color = vec4(u_color.rgb * a, a);
	}
	else
		o_color = vec4(u_color.rgb * u_color.a, u_color.a);
}
)";

GLuint compile_shader(GLenum kind, const char *source)
{
	const GLuint shader = glCreateShader(kind);
	glShaderSource(shader, 1, &source, nullptr);
	glCompileShader(shader);
	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok)
	{
		char log[1024];
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		LOGE("dqvr: overlay shader failed to compile: %s", log);
	}
	return shader;
}

bool ensure_overlay_program()
{
	const EGLContext context = eglGetCurrentContext();
	if (overlay_program && overlay_context == context)
		return true;
	const GLuint v = compile_shader(GL_VERTEX_SHADER, overlay_vs);
	const GLuint f = compile_shader(GL_FRAGMENT_SHADER, overlay_fs);
	overlay_program = glCreateProgram();
	glAttachShader(overlay_program, v);
	glAttachShader(overlay_program, f);
	glLinkProgram(overlay_program);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(overlay_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		LOGE("dqvr: overlay shader failed to link");
		return false;
	}
	u_overlay_mvp = glGetUniformLocation(overlay_program, "u_mvp");
	u_overlay_mode = glGetUniformLocation(overlay_program, "u_mode");
	u_overlay_color = glGetUniformLocation(overlay_program, "u_color");
	u_overlay_tex = glGetUniformLocation(overlay_program, "u_tex");
	u_overlay_center = glGetUniformLocation(overlay_program, "u_center");
	overlay_context = context;
	return true;
}

using Mat4 = std::array<GLfloat, 16>;	// column-major

constexpr Mat4 IDENTITY{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

Mat4 mul(const Mat4 &a, const Mat4 &b)
{
	Mat4 r{};
	for (int c = 0; c < 4; ++c)
		for (int row = 0; row < 4; ++row)
		{
			GLfloat sum = 0;
			for (int k = 0; k < 4; ++k)
				sum += a[k * 4 + row] * b[c * 4 + k];
			r[c * 4 + row] = sum;
		}
	return r;
}

// Draw xyz (+ optional uv) vertices with the overlay shader.
void draw_overlay(GLenum primitive, const std::vector<GLfloat> &xyzuv, int mode, const Mat4 &mvp,
	float r, float g, float b, float a)
{
	if (xyzuv.empty())
		return;
	glUniformMatrix4fv(u_overlay_mvp, 1, GL_FALSE, mvp.data());
	glUniform1i(u_overlay_mode, mode);
	glUniform4f(u_overlay_color, r, g, b, a);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), xyzuv.data());
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), xyzuv.data() + 3);
	glDrawArrays(primitive, 0, static_cast<GLsizei>(xyzuv.size() / 5));
}

// What the gunsight shows (from Rebirth, once per frame).
bool gunsight_primary = false, gunsight_secondary = false, gunsight_locked = false;
int gunsight_missile_side = 0;	// (build 125) -1 left, 1 right, 0 the middle

// Rebirth's screen flash.
std::array<float, 3> flash{};

// The HUD: Rebirth's virtual screen, drawn into a texture.
struct Hud
{
	GLuint framebuffer = 0, texture = 0;
	int width = 0, height = 0;
	EGLContext context = EGL_NO_CONTEXT;
	bool drawing = false;	// between dqvr_hud_begin and dqvr_hud_end
	bool ready = false;	// the texture holds a drawn HUD
};
Hud hud;

// (Build 121) Words floating in front of you: lines the game writes over its
// view where no cockpit or HUD panel can show them (the death view's "Fire to
// continue..." and "GAME OVER"; hud.cpp), taken from the virtual screen
// while the HUD is drawn (dqvr_float_text) and shown by draw_float_texts.
struct FloatText
{
	bool valid = false;
	int x = 0, y = 0, w = 0, h = 0;	// in the virtual screen, pixels, y down
};
std::array<FloatText, 2> float_text_drawing{}, float_text_shown{};	// 0 "GAME OVER", 1 "Fire to continue..."
double float_text_at = -1;	// when the HUD holding float_text_shown was drawn
bool float_text_unlogged = false;	// the line being written is one of them (dqvr_hud_text)

// HUD panels: bands of the virtual screen shown on curved panels fixed in the
// cockpit (in the seat's space: metres, Descent's axes, origin at your head's
// starting position). Each is a slice of a cone around you, facing your eyes.
struct Panel
{
	float pitch_deg;	// below eye level, to the panel's centre
	float v_bottom, v_top;	// the band of the virtual screen (0 = bottom)
};
constexpr Panel PANELS[] = {
	{30.0f, 0.0f, 0.31f},	// dashboard: the status bar's gauges, and the "LOCK" warning above them
	{17.0f, 0.875f, 1.0f},	// messages: the top of the screen
};
constexpr float PANEL_RADIUS = 0.75f;	// metres from your head
constexpr float PANEL_HALF_ANGLE = 25.0f;	// degrees either side of straight ahead
constexpr int PANEL_COLUMNS = 24;

std::vector<GLfloat> panel_mesh(const Panel &p, int screen_w, int screen_h)
{
	constexpr float DEG = static_cast<float>(M_PI) / 180;
	const float phi = p.pitch_deg * DEG, alpha = PANEL_HALF_ANGLE * DEG;
	const float width = 2 * alpha * PANEL_RADIUS;
	const float height = width * (p.v_top - p.v_bottom) * screen_h / screen_w;
	std::vector<GLfloat> out;
	for (int i = 0; i <= PANEL_COLUMNS; ++i)
	{
		const float u = static_cast<float>(i) / PANEL_COLUMNS;
		const float theta = -alpha + 2 * alpha * u;
		const V3 d{std::sin(theta) * std::cos(phi), -std::sin(phi), std::cos(theta) * std::cos(phi)};
		const V3 t{std::sin(theta) * std::sin(phi), std::cos(phi), std::cos(theta) * std::sin(phi)};
		const V3 bottom = d * PANEL_RADIUS + t * (-height / 2), top = d * PANEL_RADIUS + t * (height / 2);
		out.insert(out.end(), {bottom.x, bottom.y, bottom.z, u, p.v_bottom});
		out.insert(out.end(), {top.x, top.y, top.z, u, p.v_top});
	}
	return out;
}

// From the seat's space to this eye's clip space.
Mat4 seat_to_clip(int eye)
{
	dqvr_eye_view_t v;
	dqvr_eye_view(eye, &v);
	const V3 r{v.rvec[0], v.rvec[1], v.rvec[2]}, u{v.uvec[0], v.uvec[1], v.uvec[2]}, f{v.fvec[0], v.fvec[1], v.fvec[2]};
	const V3 pos{v.position[0], v.position[1], v.position[2]};
	// OpenGL eye space looks down -z.
	const Mat4 view{
		r.x, u.x, -f.x, 0,
		r.y, u.y, -f.y, 0,
		r.z, u.z, -f.z, 0,
		-dot(r, pos), -dot(u, pos), dot(f, pos), 1,
	};
	const float tl = v.tan_left, tr = v.tan_right, td = v.tan_down, tu = v.tan_up;
	constexpr float n = 0.05f, fa = 100.0f;
	const Mat4 proj{
		2 / (tr - tl), 0, 0, 0,
		0, 2 / (tu - td), 0, 0,
		(tr + tl) / (tr - tl), (tu + td) / (tu - td), -(fa + n) / (fa - n), -1,
		0, 0, -2 * fa * n / (fa - n), 0,
	};
	return mul(proj, view);
}

// Where straight ahead (of the seat) is in this eye's normalized device
// coordinates: the centre of the flash vignette.
std::array<float, 2> eye_centre_ndc(int eye)
{
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight);
	const float td = std::tan(fov.angleDown), tu = std::tan(fov.angleUp);
	return {-(tr + tl) / (tr - tl), -(tu + td) / (tu - td)};
}

// Where Rebirth's 3D view sits on the virtual screen, and its projection: the
// same mapping from screen pixels to directions that the original game used,
// so that the cockpit and reticle line up with the world as they did there.
struct HudView
{
	int x = 0, y = 0, w = 0, h = 0;	// the 3D view, in virtual screen pixels (y down)
	float aspect = 1.2f, zoom = 0.5625f;	// Rebirth's screen aspect and Render_zoom
	bool operator==(const HudView &o) const
	{
		return x == o.x && y == o.y && w == o.w && h == o.h && aspect == o.aspect && zoom == o.zoom;
	}
};
HudView hud_view;

// Tangents of the angles right and up, from the forward direction, for a pixel
// of the virtual screen (Rebirth's g3_start_frame and scale_matrix).
std::array<float, 2> pixel_to_tan(const HudView &v, float px, float py)
{
	const float s = v.aspect * v.h / v.w;
	const float scale_x = s <= 1 ? s : 1, scale_y = s <= 1 ? 1 : 1 / s;
	const float kx = v.zoom / scale_x, ky = v.zoom / scale_y;
	return {(px - (v.x + v.w / 2.0f)) / (v.w / 2.0f) * kx, ((v.y + v.h / 2.0f) - py) / (v.h / 2.0f) * ky};
}

// Descent's reticle, around the centre of the 3D view: its extent in virtual
// screen pixels at 1024x640 (the cross, the gun lights either side and the
// missile lights below), scaled with the screen.
struct PixelRect
{
	float x0, y0, x1, y1;
};
PixelRect reticle_rect(const HudView &v, int screen_w)
{
	const float k = screen_w / 1024.0f, cx = v.x + v.w / 2.0f, cy = v.y + v.h / 2.0f;
	return {cx - 56 * k, cy - 16 * k, cx + 56 * k, cy + 42 * k};
}

// --- The 3D cockpit -----------------------------------------------------------
//
// Built around Descent's own full-cockpit picture (the virtual screen), so that
// from your head's normal position the view is the original one. In the seat's
// space (metres, Descent's axes, origin at your head's starting position):
//  - The dashboard: the picture's dashboard pixels on a surface facing you
//    about 0.75 m ahead, wrapping round you at the sides, with a little relief
//    (the centre console stands out, the gauge screens are set in).
//  - The canopy, shaped after the Pyro-GX's: a raked windshield starting
//    beyond a flat ledge behind the dashboard, a flat roof close overhead,
//    side glass sloping out down to low sills. Its frame is solid: the
//    picture's struts lie on the inside of the windshield, with thickness,
//    and carry on over your head as bars along the roof's edges.
//  - Plain parts the picture never showed: footwell, seat, rear bulkhead.
//  - Outside the glass, the ship's nose and shoulders.
//  - The HUD text that floated over the view (lives, score, messages),
//    faintly on the windshield.
// The picture is projected onto all of this from your head's normal position
// (the original game's projection, per pixel), so from there every part shows
// exactly what the original showed; parts the picture never covered are
// plainly shaded in its colours. Which pixels are dashboard, strut or text is
// worked out from the picture itself, the first time it is drawn, so none of
// the game's art is kept here. The relief follows Descent 1's layout.
// Everything is lit a little by the light around the ship (the outside fully).

V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }

float smoothstep(float a, float b, float x)
{
	const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}

// The picture as last read back from the HUD texture (rows from the top).
std::vector<unsigned char> cockpit_pixels;
int cockpit_pixels_width = 0, cockpit_pixels_height = 0;
HudView cockpit_pixels_view;
bool cockpit_need_pixels = true;	// read the picture back at the end of the next settled HUD frame
int hud_view_frames = 0;	// HUD frames drawn since the 3D view last changed
constexpr int COCKPIT_SETTLE_FRAMES = 45;
int cockpit_retry_frames = 0;	// frames to wait before trying again after a failed layout

// The light around the ship (from Rebirth: a segment's static light plus the
// dynamic light in it; 1.5 to 5 in level 1's first minute), a slow average of it, and what
// the cockpit makes of them: the inside follows the general light level a
// little and flickers with flashes; the outside is lit like any object.
std::array<float, 3> cockpit_light{1.5f, 1.5f, 1.5f}, cockpit_light_average{1.5f, 1.5f, 1.5f};
// Light around the ship is measured by Rebirth's compute_object_light, which
// from build 29 follows the walls' light (object_light); before, 2.5. Build
// 29's session (median 1.0, against 2.1 before) puts the same typical
// brightness at 1.2.
constexpr float TYPICAL_LIGHT = 1.2f;
std::array<float, 3> cockpit_light_inside()
{
	const float average = (cockpit_light_average[0] + cockpit_light_average[1] + cockpit_light_average[2]) / 3;
	const float level = std::clamp(average / TYPICAL_LIGHT, 0.35f, 1.0f);
	std::array<float, 3> out;
	for (int c = 0; c < 3; ++c)
	{
		const float flash = std::clamp(cockpit_light[c] / std::max(cockpit_light_average[c], 0.3f), 0.7f, 1.6f);
		out[c] = 1 + (level * flash - 1) * 0.4f;
	}
	return out;
}
std::array<float, 3> cockpit_light_outside()
{
	return {std::clamp(cockpit_light[0] / TYPICAL_LIGHT, 0.1f, 1.2f), std::clamp(cockpit_light[1] / TYPICAL_LIGHT, 0.1f, 1.2f),
		std::clamp(cockpit_light[2] / TYPICAL_LIGHT, 0.1f, 1.2f)};
}

// What each part of the picture is.
enum : unsigned char { PART_NONE = 0, PART_DASHBOARD = 1, PART_STRUT = 2, PART_TEXT = 3 };

// A strut's extent along one row of the picture.
struct StrutRow
{
	int row;
	int c0, c1;	// leftmost and rightmost strut pixel
};

struct CockpitLayout
{
	int w = 0, h = 0;
	HudView view;
	std::vector<unsigned char> part;	// per pixel
	std::vector<float> dash_top;	// per column: the dashboard's top edge (pixel row)
	std::vector<StrutRow> strut[2];	// per side, top to bottom
	float lip_row = 0;	// the dashboard's top edge in the middle
	float colour[3] = {0.3f, 0.32f, 0.34f};	// the struts' average colour
	float edge_colour[3] = {0.5f, 0.52f, 0.5f};	// their inner edges' (lit) colour
};

// Roughly where the struts' feet join the dashboard, as fractions of the
// screen's width; the exact columns are found in the picture.
constexpr float STRUT_FOOT[2][2] = {{226 / 1024.0f, 306 / 1024.0f}, {718 / 1024.0f, 807 / 1024.0f}};

bool work_out_layout(CockpitLayout &L, const std::vector<unsigned char> &rgba, int w, int h, const HudView &view)
{
	L = {};
	L.w = w;
	L.h = h;
	L.view = view;
	const float k = w / 1024.0f;
	const auto opaque = [&](int x, int y) { return rgba[(static_cast<size_t>(y) * w + x) * 4 + 3] > 0; };
	// The dashboard: everything below its top edge, found per column from the
	// bottom of the screen up.
	std::vector<int> top(w);
	size_t dashboard_pixels = 0;
	for (int x = 0; x < w; ++x)
	{
		int y = h - 1;
		if (opaque(x, y))
			while (y > 0 && opaque(x, y - 1))
				--y;
		else
			y = h;
		top[x] = y;
		dashboard_pixels += h - y;
	}
	if (dashboard_pixels < static_cast<size_t>(w) * h / 10)
		return false;	// no full cockpit in the picture
	// Where a strut's foot stands on the dashboard, its top edge runs straight
	// under the strut: the foot is the columns standing well above the line
	// between the dashboard's edge either side.
	L.dash_top.assign(top.begin(), top.end());
	for (const auto &zone : STRUT_FOOT)
	{
		const int lo = std::max(static_cast<int>(zone[0] * w - 20 * k), 0), hi = std::min(static_cast<int>(zone[1] * w + 20 * k), w - 1);
		int first = -1, last = -1;
		for (int x = lo; x <= hi; ++x)
		{
			const float base = top[lo] + (top[hi] - top[lo]) * static_cast<float>(x - lo) / (hi - lo);
			if (top[x] < base - 8 * h / 640.0f)
			{
				if (first < 0)
					first = x;
				last = x;
			}
		}
		if (first < 0)
			continue;
		const int x0 = std::max(first - 1, 0), x1 = std::min(last + 1, w - 1);
		for (int x = x0; x <= x1; ++x)
			L.dash_top[x] = top[x0] + (top[x1] - top[x0]) * static_cast<float>(x - x0) / std::max(x1 - x0, 1);
	}
	L.lip_row = L.dash_top[w / 2];
	L.part.assign(static_cast<size_t>(w) * h, PART_NONE);
	for (int x = 0; x < w; ++x)
		for (int y = 0; y < h; ++y)
			if (opaque(x, y) && y >= L.dash_top[x])
				L.part[static_cast<size_t>(y) * w + x] = PART_DASHBOARD;
	// Above it, the large connected regions are the struts; small ones are
	// HUD text and the reticle.
	const size_t min_strut = static_cast<size_t>(3000.0f * w * h / (1024 * 640));
	std::vector<unsigned char> seen(static_cast<size_t>(w) * h, 0);
	std::vector<int> stack, region;
	std::vector<std::vector<int>> specks;	// tiny regions: bits of a strut's edge, or of text
	double sum[3] = {};
	size_t strut_pixels = 0;
	for (int y0 = 0; y0 < h; ++y0)
		for (int x0 = 0; x0 < w; ++x0)
		{
			const size_t i0 = static_cast<size_t>(y0) * w + x0;
			if (seen[i0] || !opaque(x0, y0) || y0 >= L.dash_top[x0])
				continue;
			region.clear();
			stack.assign(1, static_cast<int>(i0));
			seen[i0] = 1;
			while (!stack.empty())
			{
				const int i = stack.back();
				stack.pop_back();
				region.push_back(i);
				const int x = i % w, y = i / w;
				const int nx[4] = {x + 1, x - 1, x, x}, ny[4] = {y, y, y + 1, y - 1};
				for (int n = 0; n < 4; ++n)
				{
					if (nx[n] < 0 || nx[n] >= w || ny[n] < 0 || ny[n] >= h)
						continue;
					const size_t j = static_cast<size_t>(ny[n]) * w + nx[n];
					if (!seen[j] && opaque(nx[n], ny[n]) && ny[n] < L.dash_top[nx[n]])
					{
						seen[j] = 1;
						stack.push_back(static_cast<int>(j));
					}
				}
			}
			if (region.size() < min_strut)
			{
				for (const int i : region)
					L.part[i] = PART_TEXT;
				if (region.size() <= 16)
					specks.push_back(region);
				continue;
			}
			for (const int i : region)
			{
				L.part[i] = PART_STRUT;
				for (int c = 0; c < 3; ++c)
					sum[c] += rgba[static_cast<size_t>(i) * 4 + c];
			}
			strut_pixels += region.size();
		}
	// Specks right next to a strut are part of its edge.
	for (const auto &speck : specks)
	{
		bool near = false;
		for (const int i : speck)
			for (int dy = -4; dy <= 4 && !near; ++dy)
				for (int dx = -4; dx <= 4 && !near; ++dx)
				{
					const int x = i % w + dx, y = i / w + dy;
					near = x >= 0 && x < w && y >= 0 && y < h && L.part[static_cast<size_t>(y) * w + x] == PART_STRUT;
				}
		if (near)
			for (const int i : speck)
				L.part[i] = PART_STRUT;
	}
	if (strut_pixels)
		for (int c = 0; c < 3; ++c)
			L.colour[c] = static_cast<float>(sum[c] / strut_pixels / 255);
	// Each strut's extent, row by row (every 4 rows at 640 high).
	const int step = std::max(h / 160, 1);
	for (int y = 0; y < h; y += step)
		for (int s = 0; s < 2; ++s)
		{
			int c0 = -1, c1 = -1;
			for (int x = s ? w / 2 : 0; x < (s ? w : w / 2); ++x)
				if (L.part[static_cast<size_t>(y) * w + x] == PART_STRUT)
				{
					if (c0 < 0)
						c0 = x;
					c1 = x;
				}
			if (c0 >= 0)
				L.strut[s].push_back({y, c0, c1});
		}
	// The colour along the struts' inner edges (towards the middle), where
	// the picture shows them catching the light.
	double edge[3] = {};
	int edge_pixels = 0;
	for (int s = 0; s < 2; ++s)
		for (const StrutRow &r : L.strut[s])
			for (int i = 0; i < 3; ++i)
			{
				const int x = s ? r.c0 + i : r.c1 - i;
				for (int c = 0; c < 3; ++c)
					edge[c] += rgba[(static_cast<size_t>(r.row) * w + x) * 4 + c];
				++edge_pixels;
			}
	if (edge_pixels)
		for (int c = 0; c < 3; ++c)
			L.edge_colour[c] = static_cast<float>(edge[c] / edge_pixels / 255);
	return L.strut[0].size() > 8 && L.strut[1].size() > 8;
}

// The cockpit's dimensions (seat space, metres).
constexpr float DASH_LEAN = 0.45f;	// its face leans back: z changes this much per metre of height
constexpr float DASH_SIDE_X = 0.47f;	// where it wraps round at the sides
constexpr float LEDGE_DEPTH = 0.10f;	// flat ledge between the dashboard and the windshield
constexpr float ROOF_Y = 0.19f, ROOF_FRONT = 0.14f;	// flat roof: height, and where the windshield meets it
constexpr float SIDE_X = 0.55f;	// the side glass's bottom edge, out from your head
constexpr float FRAME_THICKNESS = 0.035f;	// struts and roof bars
constexpr float STRUT_SIDE_SHOWING = 0.6f;	// how much of a strut's inner side shows from your seat (1 = square to the glass, 0 = edge on)
constexpr float BACK = -0.42f, FLOOR_Y = -1.05f, FOOTWELL_Y = -0.80f, FOOTWELL_FRONT = 1.15f;
constexpr float NOSE_Y = -0.50f, NOSE_Z = 1.55f, NOSE_X = 0.16f, SHOULDER_X = 0.70f, SHOULDER_Y = -0.80f;

struct CockpitShape
{
	const CockpitLayout &L;
	float dash_z = 0.68f;	// the dashboard's top edge, ahead of your eyes (dashboard_distance)
	float lip_ty = 0, dash_y = 0;	// the dashboard's top edge: its direction, and its height
	V3 base, slope, normal;	// the windshield: bottom edge (middle), unit vector up it, unit normal towards you
	float length = 0;	// up the windshield, to the roof
	float glass_d = 0, inner_d = 0;	// planes: dot(normal, p) = d, for the glass and the frame's inner face

	explicit CockpitShape(const CockpitLayout &layout) : L(layout)
	{
		dash_z = dqvr_settings()->dashboard_distance;
		lip_ty = tan_at_row(L.lip_row);
		dash_y = dash_z * lip_ty;
		base = {0, dash_y, dash_z + LEDGE_DEPTH};
		const V3 top{0, ROOF_Y, ROOF_FRONT};
		length = std::sqrt(dot(top - base, top - base));
		slope = normalize(top - base);
		normal = {0, slope.z, -slope.y};
		if (dot(normal, -base) < 0)
			normal = -normal;
		glass_d = dot(normal, base);
		inner_d = glass_d + FRAME_THICKNESS;
	}
	float tan_at_row(float py) const { return pixel_to_tan(L.view, 0, py)[1]; }
	float tan_at_column(float px) const { return pixel_to_tan(L.view, px, 0)[0]; }
	float dash_depth(float tx, float ty) const
	{
		const float t = (dash_z - DASH_LEAN * dash_y) / (1 - DASH_LEAN * ty);
		const float r = std::fabs(tx) * t / DASH_SIDE_X;
		return t / std::pow(1 + std::pow(r, 6.0f), 1 / 6.0f);	// wrapping round at the sides
	}
	// Relief of Descent 1's dashboard, in metres towards you, at a pixel (in
	// 1024x640 units). The screens, the shield display included, stay flat.
	static float soft_box(float px, float py, float x0, float x1, float y0, float y1)
	{
		constexpr float E = 3;
		return smoothstep(x0 - E, x0 + E, px) * (1 - smoothstep(x1 - E, x1 + E, px)) *
			smoothstep(y0 - E, y0 + E, py) * (1 - smoothstep(y1 - E, y1 + E, py));
	}
	static float relief(float px, float py)
	{
		float r = 0.02f * soft_box(px, py, 430, 616, 371, 700);	// the centre console stands out
		r -= 0.012f * (soft_box(px, py, 196, 389, 477, 627) + soft_box(px, py, 644, 851, 477, 627));	// gauge screens, set in
		r -= 0.006f * (soft_box(px, py, 222, 432, 415, 449) + soft_box(px, py, 598, 816, 415, 449));	// energy bars, set in
		return r;
	}
	V3 dash_point(float px, float py, bool with_relief = true) const
	{
		const auto t = pixel_to_tan(L.view, px, py);
		float z = dash_depth(t[0], t[1]);
		if (with_relief)
			z -= relief(std::clamp(px, 0.0f, static_cast<float>(L.w)) * 1024 / L.w, std::clamp(py, 0.0f, static_cast<float>(L.h)) * 640 / L.h);
		return V3{t[0], t[1], 1} * z;
	}
	// On the frame's inner face (or the glass): along a pixel row, and at a
	// height up the windshield (0 at its bottom edge, 1 at the roof).
	float row_distance(float ty, float d) const { return d / dot(normal, V3{0, ty, 1}); }
	float height(V3 p, float d) const { return dot(p - (base + normal * (d - glass_d)), slope) / length; }
	V3 at(float x, float s, float d) const
	{
		const V3 p = base + normal * (d - glass_d) + slope * (s * length);
		return {x, p.y, p.z};
	}
	// A point pushed out along its direction from your head onto the glass.
	V3 onto_glass(V3 p) const { return p * (glass_d / dot(normal, p)); }
};

// Triangles with normals: x y z nx ny nz, by material.
enum Material { MAT_PLAIN, MAT_EDGE, MAT_DASHBOARD, MAT_FRAME, MAT_LEDGE, MAT_OUTSIDE, MAT_GLASS, MATERIALS };

struct ShellBuilder
{
	std::array<std::vector<GLfloat>, MATERIALS> out;

	void tri(Material m, V3 a, V3 b, V3 c, V3 n)
	{
		for (const V3 &p : {a, b, c})
			out[m].insert(out[m].end(), {p.x, p.y, p.z, n.x, n.y, n.z});
	}
	// A flat polygon (fanned from its first point) facing your head, or, for
	// a solid, away from a point inside it.
	void poly(Material m, const std::vector<V3> &p, const V3 *inside = nullptr)
	{
		for (size_t i = 1; i + 1 < p.size(); ++i)
		{
			V3 n = normalize(cross(p[i] - p[0], p[i + 1] - p[0]));
			const V3 centre = (p[0] + p[i] + p[i + 1]) * (1.0f / 3);
			if (inside ? dot(n, centre - *inside) < 0 : dot(n, centre) > 0)
				n = -n;
			tri(m, p[0], p[i], p[i + 1], n);
		}
	}
	void quad(Material m, V3 a, V3 b, V3 c, V3 d, const V3 *inside = nullptr) { poly(m, {a, b, c, d}, inside); }
	void box(Material m, V3 centre, V3 size)
	{
		const V3 h = size * 0.5f;
		V3 c[8];
		for (int i = 0; i < 8; ++i)
			c[i] = centre + V3{(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z};
		const int f[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
		for (const auto &q : f)
			quad(m, c[q[0]], c[q[1]], c[q[2]], c[q[3]], &centre);
	}
	// A strip between two edges (pairs of points), facing your head.
	void strip(Material m, const std::vector<V3> &a, const std::vector<V3> &b)
	{
		for (size_t i = 0; i + 1 < a.size() && i + 1 < b.size(); ++i)
			quad(m, a[i], a[i + 1], b[i + 1], b[i]);
	}
	// A bar of rectangular section along a path, its wide face towards your head.
	void beam(Material m, const std::vector<V3> &path, float width, float depth)
	{
		std::vector<std::array<V3, 4>> rings;
		std::vector<V3> centres;
		for (size_t i = 0; i < path.size(); ++i)
		{
			const V3 d = normalize(path[std::min(i + 1, path.size() - 1)] - path[i ? i - 1 : 0]);
			const V3 side = normalize(cross(d, normalize(-path[i])));
			const V3 towards = normalize(cross(side, d));
			const V3 p = path[i];
			rings.push_back({p + side * (-width / 2), p + side * (width / 2), p + side * (width / 2) + towards * -depth,
				p + side * (-width / 2) + towards * -depth});
			centres.push_back(p + towards * (-depth / 2));
		}
		for (size_t i = 0; i + 1 < rings.size(); ++i)
			for (int k = 0; k < 4; ++k)
			{
				const V3 inside = (centres[i] + centres[i + 1]) * 0.5f;
				quad(m, rings[i][k], rings[i][(k + 1) % 4], rings[i + 1][(k + 1) % 4], rings[i + 1][k], &inside);
			}
	}
};

// HUD text on the windshield: rectangles of the picture (in 1024x640 units)
// placed as decals, and everything else that floats over the view projected
// onto the windshield along its original direction.
struct GlassText
{
	float x0, y0, x1, y1;	// in the picture
};
// Build 120 (playtest: the score just added, shown under the score, "the
// numbers ... get cut off on the bottom half"): the score's rectangle holds
// two lines, the score and under it what was just added (gauges.cpp,
// hud_show_score_added, a line down), in either of Descent's fonts: the
// high-resolution pack's (lines 16 rows apart at 640 high, the second to row
// 32) or the original's (19 apart, to row 38). Its top stays where the
// one-line rectangle's was (SCORE_PLACED_ROWS), so the score doesn't move.
constexpr GlassText LIVES{16, 0, 116, 28}, SCORE{848, 0, 1024, 42};	// placed in the windshield's top corners
constexpr float SCORE_PLACED_ROWS = 22;	// the one-line rectangle's height, which its place was worked out from
constexpr float GLASS_TEXT_GAP = 0.035f;	// metres from the strut (its side shows from your seat)
constexpr float GLASS_TEXT_HEIGHT = 0.85f;	// up the windshield (0 bottom, 1 roof): about 35 degrees up
constexpr float GLASS_TEXT_SCALE = 0.00054f;	// metres per pixel (at 1024 wide); pixels are 1.2 times taller
constexpr float GLASS_TEXT_GROWTH = 1.8f;	// build 95 (playtest: about 80% bigger), from the outer top corner
constexpr float GLASS_TEXT_OPACITY = 0.6f;
// Rows at the top of the view (at 640 high) where HUD messages appear: four
// messages and, at the sixth line, the reactor's countdown (gamerend.cpp,
// render_countdown_gauge). Build 120: 140 (from 120), so the countdown fits
// in the original font too (rows 118 to 134; the pack's, 99 to 112).
constexpr int MESSAGE_BAND = 140;

// (Build 120) What the glass shows of the picture's text, for the check of
// what the game writes over its view (dqvr_hud_text): the corners' boxes,
// the band's last row, and where on the band (its columns, its rows) the
// boxes lie on the glass, so text laid on the band there would cross them.
struct GlassCover
{
	bool valid = false;
	HudView view;
	int band_end = 0;	// the band: rows view.y .. band_end
	PixelRect lives{}, score{};	// the boxes, in the picture
	float lives_band_x1 = 0, score_band_x0 = 0;	// the boxes' inner edges on the glass, as columns of the band
	float lives_band_y1 = 0, score_band_y1 = 0;	// their bottoms on the glass, as rows of the band
};
GlassCover glass_cover;

struct CockpitMeshes
{
	std::array<GLuint, MATERIALS> buffer{};
	std::array<GLsizei, MATERIALS> vertices{};
	GLuint text = 0, part_texture = 0;
	GLsizei text_vertices = 0;
	EGLContext context = EGL_NO_CONTEXT;
	HudView view;
	int width = 0, height = 0;
	float colour[3] = {}, edge_colour[3] = {};
	bool built = false;
};
CockpitMeshes cockpit;

GLuint upload(GLuint buffer, const std::vector<GLfloat> &data)
{
	if (!buffer)
		glGenBuffers(1, &buffer);
	glBindBuffer(GL_ARRAY_BUFFER, buffer);
	glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(GLfloat)), data.data(), GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	return buffer;
}

// Least-squares line through (x, y) points: y = a + b x.
std::array<float, 2> fit_line(const std::vector<std::array<float, 2>> &points)
{
	double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
	for (const auto &p : points)
	{
		n += 1;
		sx += p[0];
		sy += p[1];
		sxx += p[0] * p[0];
		sxy += p[0] * p[1];
	}
	const double det = n * sxx - sx * sx;
	if (n < 2 || std::fabs(det) < 1e-9)
		return {static_cast<float>(n ? sy / n : 0), 0};
	const double b = (n * sxy - sx * sy) / det;
	return {static_cast<float>((sy - b * sx) / n), static_cast<float>(b)};
}

void build_cockpit(const CockpitLayout &L)
{
	const CockpitShape C{L};
	const int w = L.w, h = L.h;
	const float k = w / 1024.0f;
	ShellBuilder S;

	// The dashboard: the picture in cells, each on the dashboard's surface
	// (the shader keeps only its dashboard pixels).
	const int cell = std::max(w / 128, 1);
	const PixelRect ret = reticle_rect(L.view, w);
	for (int y0 = 0; y0 < h; y0 += cell)
		for (int x0 = 0; x0 < w; x0 += cell)
		{
			const int x1 = std::min(x0 + cell, w), y1 = std::min(y0 + cell, h);
			bool dashboard = false;
			for (int y = y0; y < y1 && !dashboard; ++y)
				for (int x = x0; x < x1 && !dashboard; ++x)
					dashboard = L.part[static_cast<size_t>(y) * w + x] == PART_DASHBOARD;
			if (!dashboard)
				continue;
			const V3 a = C.dash_point(x0, y0), b = C.dash_point(x1, y0), c = C.dash_point(x1, y1), d = C.dash_point(x0, y1);
			S.quad(MAT_DASHBOARD, a, b, c, d);
		}

	// The struts: on the windshield's inside, from the picture's rows where
	// it shows them (a pixel's margin all round; the shader trims to the
	// picture), extended beyond it in the direction they run, up to the roof.
	// Their tops fold over into bars along the roof's edges.
	// Where the frame's inner face meets the roof bars' (ROOF_Y - thickness).
	const float fold = ((ROOF_Y - FRAME_THICKNESS) - (C.base.y + C.normal.y * FRAME_THICKNESS)) / (C.slope.y * C.length);
	// Your eyes' place in the cockpit when you sit at your seat.
	const V3 seat_eye{0, dqvr_settings()->cockpit_eye_height, dqvr_settings()->cockpit_eye_forward};
	float inner_at_fold[2] = {}, outer_at_fold[2] = {};
	std::vector<float> strut_heights[2], strut_inner[2];	// top to bottom
	const auto strut_inner_x = [&](int s, float hgt) {
		const auto &H = strut_heights[s], &X = strut_inner[s];
		for (size_t i = 0; i + 1 < H.size(); ++i)
			if (hgt <= H[i] && hgt >= H[i + 1])
				return X[i] + (X[i + 1] - X[i]) * (H[i] - hgt) / std::max(H[i] - H[i + 1], 1e-6f);
		return X.empty() ? 0.0f : (hgt > H.front() ? X.front() : X.back());
	};
	for (int s = 0; s < 2; ++s)
	{
		const float side = s ? 1.0f : -1.0f;
		std::vector<V3> inner, outer;
		std::vector<std::array<float, 2>> inner_trend, width_trend;
		std::vector<float> heights, inner_x, outer_x;
		std::vector<bool> outer_known;
		for (const StrutRow &r : L.strut[s])
		{
			const float ty = C.tan_at_row(r.row + 0.5f);
			const float t = C.row_distance(ty, C.inner_d);
			const V3 p{0, ty * t, t};
			const float hgt = C.height(p, C.inner_d);
			// Inner edge: towards the middle; outer: towards the side.
			const float ci = s ? r.c0 - 1.5f : r.c1 + 2.5f, co = s ? r.c1 + 2.5f : r.c0 - 1.5f;
			const bool cut = s ? r.c1 >= w - 1 : r.c0 <= 0;
			heights.push_back(hgt);
			inner_x.push_back(C.tan_at_column(ci) * t);
			outer_x.push_back(C.tan_at_column(co) * t);
			outer_known.push_back(!cut);
		}
		const size_t n = heights.size();
		// Trends near the top: the inner edge's line, and the strut's width
		// where both edges are in the picture.
		for (size_t i = 0; i < n && inner_trend.size() < 16; ++i)
			inner_trend.push_back({heights[i], inner_x[i]});
		for (size_t i = 0; i < n && width_trend.size() < 16; ++i)
			if (outer_known[i])
				width_trend.push_back({heights[i], std::fabs(inner_x[i] - outer_x[i])});
		const auto inner_line = fit_line(inner_trend), width_line = fit_line(width_trend);
		const auto width_at = [&](float hgt) { return std::max(width_line[0] + width_line[1] * hgt, 0.04f); };
		for (size_t i = 0; i < n; ++i)
			if (!outer_known[i])
				outer_x[i] = inner_x[i] + side * width_at(heights[i]);
		// From the top of the picture's strut up to the fold.
		std::vector<float> H, XI, XO;
		const float top_h = n ? heights[0] : 0;
		for (int i = 4; i >= 1; --i)
		{
			const float hgt = top_h + (fold - top_h) * i / 4;
			if (hgt <= top_h + 1e-4f)
				continue;
			const float xi = inner_line[0] + inner_line[1] * hgt;
			H.push_back(hgt);
			XI.push_back(xi);
			XO.push_back(xi + side * width_at(hgt));
		}
		for (size_t i = 0; i < n; ++i)
		{
			H.push_back(heights[i]);
			XI.push_back(inner_x[i]);
			XO.push_back(outer_x[i]);
		}
		inner_at_fold[s] = XI.front();
		outer_at_fold[s] = XO.front();
		strut_heights[s] = H;
		strut_inner[s] = XI;
		const size_t extension = H.size() - n;	// points above the picture's strut
		for (size_t i = 0; i < H.size(); ++i)
		{
			inner.push_back(C.at(XI[i], H[i], C.inner_d));
			outer.push_back(C.at(XO[i], H[i], C.inner_d));
		}
		// The face you see: the picture's strut, and plain above it.
		S.strip(MAT_PLAIN, {inner.begin(), inner.begin() + extension + 1}, {outer.begin(), outer.begin() + extension + 1});
		S.strip(MAT_FRAME, {inner.begin() + extension, inner.end()}, {outer.begin() + extension, outer.end()});
		// Its sides. The inner one (towards the middle) leans part of the way
		// into line with your view from your seat: each eye sees the inner
		// side of the strut across from it, and square to the glass those
		// made the opening look narrower than the original's. You still see
		// some of it, in the colour of the picture's lit edge. The outer one
		// is square to the glass.
		std::vector<V3> inner_glass, outer_glass;
		for (size_t i = 0; i < inner.size(); ++i)
		{
			const V3 square = inner[i] - C.normal * FRAME_THICKNESS;
			const V3 ray = inner[i] - seat_eye;
			const V3 in_line = seat_eye + ray * ((C.glass_d - dot(C.normal, seat_eye)) / dot(C.normal, ray));
			inner_glass.push_back(in_line + (square - in_line) * STRUT_SIDE_SHOWING);
			outer_glass.push_back(outer[i] - C.normal * FRAME_THICKNESS);
		}
		S.strip(MAT_EDGE, inner, inner_glass);
		S.strip(MAT_PLAIN, outer, outer_glass);
		// Over your head: a bar along the roof's edge, back to the bulkhead.
		const V3 a = inner.front(), b = outer.front();
		const V3 a_back{a.x, a.y, BACK}, b_back{b.x, b.y, BACK};
		S.quad(MAT_PLAIN, a, b, b_back, a_back);
		S.quad(MAT_EDGE, a, a_back, V3{a.x, ROOF_Y, BACK}, V3{a.x, ROOF_Y, a.z});
	}
	const float roof_x[2] = {std::fabs(outer_at_fold[0]), std::fabs(outer_at_fold[1])};
	// A bar across the top of the windshield, between the struts.
	float roof_front = ROOF_FRONT;
	{
		const float bar = 0.02f / C.length;
		const V3 a = C.at(inner_at_fold[0], fold, C.inner_d), b = C.at(inner_at_fold[1], fold, C.inner_d);
		const V3 c = C.at(inner_at_fold[1], fold - bar, C.inner_d), d = C.at(inner_at_fold[0], fold - bar, C.inner_d);
		S.quad(MAT_PLAIN, a, b, c, d);
		S.quad(MAT_EDGE, d, c, c - C.normal * FRAME_THICKNESS, d - C.normal * FRAME_THICKNESS);
		S.quad(MAT_PLAIN, a, b, {b.x, ROOF_Y, b.z}, {a.x, ROOF_Y, a.z});	// up to the roof
		roof_front = a.z;
	}
	// The roof, flat, between the bars and above them.
	S.quad(MAT_PLAIN, {-roof_x[0], ROOF_Y, roof_front}, {roof_x[1], ROOF_Y, roof_front}, {roof_x[1], ROOF_Y, BACK}, {-roof_x[0], ROOF_Y, BACK});

	float ledge_front_z = C.dash_z;
	// The ledge: flat, from the dashboard's top edge out to the windshield,
	// between the struts' feet (the picture is shown on it where the struts
	// stand, so that from your normal position it changes nothing there).
	{
		std::vector<V3> front, back;
		const float foot_l = L.strut[0].back().c0, foot_r = L.strut[1].back().c1 + 1.0f;
		for (int i = 0; i <= 32; ++i)
		{
			const float px = foot_l + (foot_r - foot_l) * i / 32;
			const V3 p = C.dash_point(px, L.dash_top[std::clamp(static_cast<int>(px), 0, w - 1)], false);
			front.push_back(p);
			back.push_back({std::clamp(p.x, -SIDE_X, SIDE_X), C.dash_y, C.base.z});
		}
		S.strip(MAT_LEDGE, front, back);
		// Its corners out to the side glass, level with the sills.
		for (int s = 0; s < 2; ++s)
		{
			const float side = s ? 1.0f : -1.0f;
			const V3 f = s ? front.back() : front.front(), b = s ? back.back() : back.front();
			S.quad(MAT_LEDGE, f, b, V3{SIDE_X * side, C.dash_y, C.base.z}, V3{SIDE_X * side, C.dash_y, f.z});
			ledge_front_z = f.z;
		}
	}

	// Glass: the windshield and the side windows, down to the sills.
	const float sill_y = C.dash_y;
	S.quad(MAT_GLASS, {-SIDE_X, sill_y, C.base.z}, {SIDE_X, sill_y, C.base.z}, {roof_x[1], ROOF_Y, ROOF_FRONT}, {-roof_x[0], ROOF_Y, ROOF_FRONT});
	for (int s = 0; s < 2; ++s)
	{
		const float side = s ? 1.0f : -1.0f;
		S.quad(MAT_GLASS, {SIDE_X * side, sill_y, C.base.z}, {roof_x[s] * side, ROOF_Y, ROOF_FRONT}, {roof_x[s] * side, ROOF_Y, BACK}, {SIDE_X * side, sill_y, BACK});
		// The side consoles in the picture end beside you; behind them a low
		// sill, and the wall below it down to the floor.
		const V3 edge_top = C.dash_point(s ? static_cast<float>(w) : 0.0f, L.dash_top[s ? w - 1 : 0], false);
		const V3 edge_bottom = C.dash_point(s ? static_cast<float>(w) : 0.0f, static_cast<float>(h), false);
		const float wall_x = edge_top.x;
		S.quad(MAT_PLAIN, {wall_x, edge_top.y, edge_top.z}, {SIDE_X * side, edge_top.y, edge_top.z}, {SIDE_X * side, sill_y, edge_top.z}, {wall_x, sill_y, edge_top.z});
		S.quad(MAT_PLAIN, {wall_x, sill_y, ledge_front_z}, {SIDE_X * side, sill_y, ledge_front_z}, {SIDE_X * side, sill_y, BACK}, {wall_x, sill_y, BACK});
		S.poly(MAT_PLAIN, {{wall_x, sill_y, BACK}, {wall_x, sill_y, edge_top.z}, {wall_x, edge_bottom.y, edge_bottom.z},
			{wall_x, FOOTWELL_Y, edge_bottom.z + 0.05f}, {wall_x, FLOOR_Y, edge_bottom.z + 0.05f}, {wall_x, FLOOR_Y, BACK}});
		S.quad(MAT_PLAIN, {wall_x, FLOOR_Y, edge_bottom.z}, {wall_x, FLOOR_Y, FOOTWELL_FRONT}, {wall_x, FOOTWELL_Y, FOOTWELL_FRONT}, {wall_x, FOOTWELL_Y, edge_bottom.z});
	}
	// Under the dashboard: a plain panel down from the picture's bottom edge,
	// then the footwell.
	const int step = std::max(static_cast<int>(16 * k), 1);
	for (int x = 0; x < w; x += step)
	{
		const V3 a = C.dash_point(static_cast<float>(x), static_cast<float>(h)), b = C.dash_point(static_cast<float>(std::min(x + step, w)), static_cast<float>(h));
		S.quad(MAT_PLAIN, a, b, {b.x, FOOTWELL_Y, b.z + 0.05f}, {a.x, FOOTWELL_Y, a.z + 0.05f});
	}
	const float wall = DASH_SIDE_X;
	S.quad(MAT_PLAIN, {-wall, FOOTWELL_Y, 0.55f}, {wall, FOOTWELL_Y, 0.55f}, {wall, FOOTWELL_Y, FOOTWELL_FRONT}, {-wall, FOOTWELL_Y, FOOTWELL_FRONT});
	S.quad(MAT_PLAIN, {-wall, FLOOR_Y, FOOTWELL_FRONT}, {wall, FLOOR_Y, FOOTWELL_FRONT}, {wall, FOOTWELL_Y, FOOTWELL_FRONT}, {-wall, FOOTWELL_Y, FOOTWELL_FRONT});
	S.quad(MAT_PLAIN, {-wall, FLOOR_Y, BACK}, {wall, FLOOR_Y, BACK}, {wall, FLOOR_Y, FOOTWELL_FRONT}, {-wall, FLOOR_Y, FOOTWELL_FRONT});
	// Behind you: the bulkhead, the canopy's rear frame, the seat.
	S.quad(MAT_PLAIN, {-wall, FLOOR_Y, BACK}, {wall, FLOOR_Y, BACK}, {wall, sill_y, BACK}, {-wall, sill_y, BACK});
	S.quad(MAT_PLAIN, {-SIDE_X, sill_y, BACK}, {SIDE_X, sill_y, BACK}, {roof_x[1], ROOF_Y, BACK}, {-roof_x[0], ROOF_Y, BACK});
	S.beam(MAT_PLAIN, {{-SIDE_X, sill_y, BACK + 0.025f}, {-roof_x[0], ROOF_Y - 0.01f, BACK + 0.025f}, {roof_x[1], ROOF_Y - 0.01f, BACK + 0.025f},
		{SIDE_X, sill_y, BACK + 0.025f}}, 0.05f, 0.03f);
	S.box(MAT_PLAIN, {0, -0.45f, -0.31f}, {0.46f, 0.75f, 0.08f});	// seat back
	S.box(MAT_PLAIN, {0, -0.02f, -0.20f}, {0.26f, 0.18f, 0.08f});	// headrest
	S.box(MAT_PLAIN, {0, -0.83f, -0.03f}, {0.46f, 0.06f, 0.50f});	// seat

	// Outside: the ship's nose ahead, below the windshield, and its shoulders
	// below the side windows.
	{
		const V3 bl{-SIDE_X, sill_y, C.base.z}, br{SIDE_X, sill_y, C.base.z};
		const V3 nl{-NOSE_X, NOSE_Y, NOSE_Z}, nr{NOSE_X, NOSE_Y, NOSE_Z};
		const V3 inside{0, -0.8f, 0.6f};
		S.quad(MAT_OUTSIDE, bl, br, nr, nl, &inside);
		S.quad(MAT_OUTSIDE, nl, nr, {NOSE_X, NOSE_Y - 0.15f, NOSE_Z - 0.05f}, {-NOSE_X, NOSE_Y - 0.15f, NOSE_Z - 0.05f}, &inside);
		for (int s = 0; s < 2; ++s)
		{
			const float side = s ? 1.0f : -1.0f;
			const V3 b = s ? br : bl, n = s ? nr : nl;
			const V3 shoulder_front{SHOULDER_X * side, SHOULDER_Y, C.base.z - 0.15f};
			S.quad(MAT_OUTSIDE, b, {SIDE_X * side, sill_y, BACK - 0.2f}, {SHOULDER_X * side, SHOULDER_Y, BACK - 0.2f}, shoulder_front, &inside);
			S.poly(MAT_OUTSIDE, {b, shoulder_front, {n.x + 0.1f * side, NOSE_Y - 0.1f, NOSE_Z - 0.25f}, n}, &inside);
		}
	}

	// HUD text on the windshield.
	std::vector<GLfloat> text;
	const auto in_rect = [&](const GlassText &r, int x0, int y0, int x1, int y1) {
		return x1 > r.x0 * k && x0 < r.x1 * k && y1 > r.y0 * h / 640 && y0 < r.y1 * h / 640;
	};
	// Only where text can be: the band at the top of the view where messages
	// appear, and wherever there was text when the picture was read (each cell
	// drawn costs a texture read over its whole area, in both eyes).
	const float text_d = C.glass_d + 0.002f;
	const int message_band = L.view.y + MESSAGE_BAND * h / 640;
	// Build 104 (playtest: "when messages pop up on the windshield they are
	// flat in front of you rather than displayed on the plane of the window
	// ... like the lives and score"): the band where messages appear is laid
	// on the glass as the lives and the score are, at their size, its top
	// level with theirs and its middle ahead, foreshortened with the glass;
	// no longer pushed out along each pixel's direction (which keeps its
	// look from your eyes, as if flat in front of you).
	const float band_scale = GLASS_TEXT_SCALE * GLASS_TEXT_GROWTH;	// metres per pixel at 1024 wide
	const V3 band_top = C.at(0, GLASS_TEXT_HEIGHT, text_d) + C.slope * ((LIVES.y1 - LIVES.y0) * GLASS_TEXT_SCALE * 1.2f / 2);
	const float band_middle = L.view.x + L.view.w * 0.5f;
	const auto on_band = [&](const float px, const float py) {
		const float across = (px - band_middle) / k * band_scale, down = (py - L.view.y) * 640 / h * band_scale * 1.2f;
		return band_top + V3{across, 0, 0} - C.slope * down;
	};
	for (int y0 = 0; y0 < L.view.y + L.view.h; y0 += cell)
		for (int x0 = 0; x0 < w; x0 += cell)
		{
			const int x1 = std::min(x0 + cell, w), y1 = std::min(y0 + cell, h);
			if ((x1 > ret.x0 && x0 < ret.x1 && y1 > ret.y0 && y0 < ret.y1) || in_rect(LIVES, x0, y0, x1, y1) || in_rect(SCORE, x0, y0, x1, y1))
				continue;
			bool cockpit_part = false, text_now = false;
			for (int y = y0; y < y1 && !cockpit_part; ++y)
				for (int x = x0; x < x1 && !cockpit_part; ++x)
				{
					const unsigned char p = L.part[static_cast<size_t>(y) * w + x];
					cockpit_part = p == PART_DASHBOARD || p == PART_STRUT;
					text_now = text_now || p == PART_TEXT;
				}
			if (cockpit_part || (y0 >= message_band && !text_now))
				continue;
			const int corners[6][2] = {{x0, y0}, {x1, y0}, {x0, y1}, {x0, y1}, {x1, y0}, {x1, y1}};
			std::vector<GLfloat> quad;
			bool ok = true;
			if (y0 < message_band && y0 >= L.view.y)
			{
				for (const auto &c : corners)
				{
					const V3 p = on_band(static_cast<float>(c[0]), static_cast<float>(c[1]));
					quad.insert(quad.end(), {p.x, p.y, p.z, static_cast<float>(c[0]) / w, 1 - static_cast<float>(c[1]) / h});
				}
				text.insert(text.end(), quad.begin(), quad.end());
				continue;
			}
			for (const auto &c : corners)
			{
				const auto t = pixel_to_tan(L.view, static_cast<float>(c[0]), static_cast<float>(c[1]));
				const V3 dir{t[0], t[1], 1};
				const float along = dot(dir, C.normal);
				const float dist = std::fabs(along) > 1e-4f ? text_d / along : -1;
				ok = ok && dist > 0.05f && dist < 3;
				const V3 p = dir * dist;
				quad.insert(quad.end(), {p.x, p.y, p.z, static_cast<float>(c[0]) / w, 1 - static_cast<float>(c[1]) / h});
			}
			if (ok)
				text.insert(text.end(), quad.begin(), quad.end());
		}
	const float k_picture = k;	// (the loop's k is the side)
	GlassCover cover;
	cover.view = L.view;
	cover.band_end = message_band;
	const auto box = [&](const GlassText &r) {
		return PixelRect{std::floor(r.x0 * k), std::floor(r.y0 * h / 640), std::ceil(r.x1 * k), std::ceil(r.y1 * h / 640)};
	};
	cover.lives = box(LIVES);
	cover.score = box(SCORE);
	for (int k = 0; k < 2; ++k)
	{
		// High on the windshield, just inside the strut, as seen from your
		// seat. From build 95 GLASS_TEXT_GROWTH times as big, grown down and
		// inwards: its top and its edge by the strut stay where they were.
		const GlassText &r = k ? SCORE : LIVES;
		const float side = k ? 1.0f : -1.0f;
		const V3 up = C.slope, right{1, 0, 0};
		const float hw = (r.x1 - r.x0) * GLASS_TEXT_SCALE * GLASS_TEXT_GROWTH / 2;
		// (Build 120: the top where the score's one-line rectangle had it.)
		const float placed_rows = k ? SCORE_PLACED_ROWS : r.y1 - r.y0;
		const float hh_before = placed_rows * GLASS_TEXT_SCALE * 1.2f / 2, hh = (r.y1 - r.y0) * GLASS_TEXT_SCALE * 1.2f / 2 * GLASS_TEXT_GROWTH;
		const V3 edge = C.onto_glass(C.at(strut_inner_x(k, GLASS_TEXT_HEIGHT), GLASS_TEXT_HEIGHT, C.inner_d));
		const V3 centre = C.at(edge.x - side * (GLASS_TEXT_GAP + hw), GLASS_TEXT_HEIGHT, text_d) + up * (hh_before - hh);
		const float k_scale = k_picture;
		{
			// (Build 120) Where the box lies on the band, for the check.
			const float inner_x = centre.x - side * hw;
			const float down = dot(band_top - (centre - up * hh), C.slope);
			const float column = band_middle + (inner_x - band_top.x) / band_scale * k_scale;
			const float row = L.view.y + down / (band_scale * 1.2f) * h / 640;
			(k ? cover.score_band_x0 : cover.lives_band_x1) = column;
			(k ? cover.score_band_y1 : cover.lives_band_y1) = row;
		}
		// Row by row, only what isn't the cockpit picture's own (build 95):
		// the corner of the left strut reaches into the lives' rectangle, and
		// showed on the glass as a dark mark by the ship (playtest). A row's
		// runs of other pixels, each a quad.
		const int px0 = static_cast<int>(std::floor(r.x0 * k_scale)), px1 = std::min(static_cast<int>(std::ceil(r.x1 * k_scale)), w);
		const int py0 = static_cast<int>(std::floor(r.y0 * h / 640)), py1 = std::min(static_cast<int>(std::ceil(r.y1 * h / 640)), h);
		const auto place = [&](const float x, const float y) {
			const float across = (x / k_scale - r.x0) / (r.x1 - r.x0), down = (y * 640 / h - r.y0) / (r.y1 - r.y0);
			return centre + right * (hw * (2 * across - 1)) + up * (hh * (1 - 2 * down));
		};
		for (int y = py0; y < py1; ++y)
			for (int x = px0; x < px1;)
			{
				const auto own = [&](const int at) {
					const unsigned char p = L.part[static_cast<size_t>(y) * w + at];
					return p == PART_DASHBOARD || p == PART_STRUT;
				};
				if (own(x))
				{
					++x;
					continue;
				}
				int end = x + 1;
				while (end < px1 && !own(end))
					++end;
				// Clipped to the rectangle (its edges may cut a pixel).
				const float fx0 = std::max(static_cast<float>(x), r.x0 * k_scale), fx1 = std::min(static_cast<float>(end), r.x1 * k_scale);
				const float fy0 = std::max(static_cast<float>(y), r.y0 * h / 640), fy1 = std::min(static_cast<float>(y + 1), r.y1 * h / 640);
				x = end;
				if (fx1 <= fx0 || fy1 <= fy0)
					continue;
				const float u0 = fx0 / w, u1 = fx1 / w, v0 = 1 - fy1 / h, v1 = 1 - fy0 / h;
				const V3 a = place(fx0, fy1), b = place(fx1, fy1), c = place(fx1, fy0), d = place(fx0, fy0);
				text.insert(text.end(), {a.x, a.y, a.z, u0, v0, b.x, b.y, b.z, u1, v0, d.x, d.y, d.z, u0, v1,
					d.x, d.y, d.z, u0, v1, b.x, b.y, b.z, u1, v0, c.x, c.y, c.z, u1, v1});
			}
	}

	cover.valid = true;
	glass_cover = cover;
	session_log("cockpit: the glass's text: the band to row %d; the boxes' inner edges at columns %.0f and %.0f of the band, their bottoms at rows %.0f and %.0f",
		cover.band_end, cover.lives_band_x1, cover.score_band_x0, cover.lives_band_y1, cover.score_band_y1);

	// Upload: the meshes, and which part each pixel of the picture is.
	const EGLContext context = eglGetCurrentContext();
	if (cockpit.context != context)
		cockpit = {};
	for (int m = 0; m < MATERIALS; ++m)
	{
		cockpit.buffer[m] = upload(cockpit.buffer[m], S.out[m]);
		cockpit.vertices[m] = static_cast<GLsizei>(S.out[m].size() / 6);
	}
	cockpit.text = upload(cockpit.text, text);
	cockpit.text_vertices = static_cast<GLsizei>(text.size() / 5);
	std::vector<unsigned char> parts(L.part.size());
	for (int y = 0; y < h; ++y)	// bottom row first, as in the HUD texture
		std::memcpy(&parts[static_cast<size_t>(y) * w], &L.part[static_cast<size_t>(h - 1 - y) * w], w);
	for (auto &p : parts)
		p = static_cast<unsigned char>(p * 80);
	GLint previous = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
	if (!cockpit.part_texture)
		glGenTextures(1, &cockpit.part_texture);
	glBindTexture(GL_TEXTURE_2D, cockpit.part_texture);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, parts.data());
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
	cockpit.context = context;
	cockpit.view = L.view;
	cockpit.width = w;
	cockpit.height = h;
	std::copy(std::begin(L.colour), std::end(L.colour), cockpit.colour);
	std::copy(std::begin(L.edge_colour), std::end(L.edge_colour), cockpit.edge_colour);
	cockpit.built = true;
	LOGI("dqvr: cockpit built: dashboard %d, frame %d, plain %d, outside %d, glass %d vertices, text %d; strut rows %zu %zu, top edge row %.0f",
		cockpit.vertices[MAT_DASHBOARD], cockpit.vertices[MAT_FRAME], cockpit.vertices[MAT_PLAIN], cockpit.vertices[MAT_OUTSIDE],
		cockpit.vertices[MAT_GLASS], cockpit.text_vertices, L.strut[0].size(), L.strut[1].size(), L.lip_row);
	LOGI("dqvr: cockpit view %d,%d %dx%d aspect %.3f zoom %.4f; dashboard %.2f m, eyes %+.3f m up %+.3f m forward", L.view.x, L.view.y,
		L.view.w, L.view.h, L.view.aspect, L.view.zoom, C.dash_z, dqvr_settings()->cockpit_eye_height, dqvr_settings()->cockpit_eye_forward);
	session_log("cockpit built: strut rows %zu %zu, top edge row %.0f; dashboard %.2f m, eyes %+.3f m up %+.3f m forward", L.strut[0].size(),
		L.strut[1].size(), L.lip_row, C.dash_z, dqvr_settings()->cockpit_eye_height, dqvr_settings()->cockpit_eye_forward);
}

// The cockpit's shader. The picture is projected from the cockpit's eye point
// (your head's normal position): each fragment finds its pixel from its own
// direction, by the original game's projection (u_proj: u = x/z * u_proj.x +
// u_proj.y, v = y/z * u_proj.z + u_proj.w), and which part of the picture
// that pixel is from the parts mask.
//   u_mode 0: plain, shaded in u_color
//   u_mode 1: the dashboard: its pixels of the picture, nothing else
//   u_mode 2: the struts: their pixels of the picture; plain outside it
//   u_mode 3: the ledge: the struts' pixels where they stand on it, else plain
//   u_mode 4: outside the ship, lit by the light around it (u_light_outside)
//   u_mode 5: glass
// Positions are in the cockpit's space (eye point at the origin); u_eye is
// this eye's position in it. Output is premultiplied alpha.
GLuint shell_program = 0;
EGLContext shell_context = EGL_NO_CONTEXT;
GLint u_shell_mvp = -1, u_shell_mode = -1, u_shell_color = -1, u_shell_eye = -1, u_shell_proj = -1, u_shell_light = -1;
GLint u_shell_light_outside = -1, u_shell_glass = -1, u_shell_glare = -1, u_shell_picture = -1, u_shell_parts = -1;
GLint u_shell_glass_colour = -1;
// The glass's colour (lit as the cockpit is; glow_make takes it back out).
constexpr float GLASS_COLOUR[3] = {0.46f, 0.55f, 0.64f};
/* v25's rear window (build 100, the model's M_Glass_Rear; playtest: "more
 * dark/indigo (not milky) tinted than the front windows and it should have
 * a glare effect too"): what is behind it times REAR_GLASS_THROUGH (about
 * half the red and green, four fifths of the blue: dark indigo, as the model's
 * linear 0.075, 0.062, 0.19 is), then a faint sheen (REAR_GLASS_SHOWS of
 * REAR_GLASS_SHEEN) and the glare setting's streaks, REAR_GLASS_GLARE times
 * as strong (the pane is small and behind you).
 * Build 104 (playtest: "make the rear window 10% less tinted"): what it takes
 * away, 10% less (build 100's 0.50, 0.47, 0.80 through; its sheen 0.015). */
constexpr float REAR_GLASS_THROUGH[3] = {0.55f, 0.523f, 0.82f};
constexpr float REAR_GLASS_SHEEN[3] = {0.60f, 0.58f, 0.90f};
constexpr float REAR_GLASS_SHOWS = 0.0135f, REAR_GLASS_GLARE = 1.6f;
/* (Build 110) The dashboard screens' glass (the modelled cockpit, cockpit3d_fs's
 * screen_glass): its sheen SCREEN_SHEEN times the windshield's tint, its
 * streaks SCREEN_GLARE times its glare setting. Build 111: about three times
 * build 110's (0.8, 2.4: about 4% of full light at a streak's middle, hardly
 * seen); now about 13% at a streak's middle, 3% for the sheen, at the
 * default tint and glare. */
constexpr float SCREEN_SHEEN = 2.2f, SCREEN_GLARE = 5.0f;

const char *const shell_vs = R"(#version 300 es
layout(location = 0) in vec3 a_pos;
layout(location = 2) in vec3 a_normal;
uniform mat4 u_mvp;
out vec3 v_pos;
out vec3 v_normal;
void main()
{
	gl_Position = u_mvp * vec4(a_pos, 1.0);
	v_pos = a_pos;
	v_normal = a_normal;
}
)";

const char *const shell_fs = R"(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 v_pos;
in vec3 v_normal;
uniform int u_mode;
uniform vec3 u_color;
uniform vec3 u_eye;
uniform vec4 u_proj;
uniform vec3 u_light;
uniform vec3 u_light_outside;
uniform float u_glass;
uniform float u_glare;
uniform vec3 u_glass_colour;
uniform sampler2D u_picture;
uniform sampler2D u_parts;
out vec4 o_color;
vec3 plain(vec3 n, vec3 base)
{
	// Light from ahead and a little above, through the windshield; darker
	// lower down.
	float wrap = 0.5 + 0.5 * dot(n, normalize(vec3(0.2, 0.35, -0.9)));
	return base * 1.15 * (0.4 + 0.6 * wrap) * mix(0.5, 1.0, smoothstep(-1.0, 0.1, v_pos.y));
}
void main()
{
	vec3 n = normalize(v_normal);
	if (u_mode == 5)
	{
		// Evenly tinted, more so at shallow angles, with a broad soft sheen
		// (the glare: a strength of its own).
		vec3 v = normalize(v_pos - u_eye);
		float grazing = pow(1.0 - abs(dot(n, v)), 3.0);
		// The glare's two streaks run diagonally across each pane: across the
		// windshield's width (x), as always; along the side windows (z,
		// build 81: they ran level there), rising forward so they cross the
		// front post, on about as much of the glass as on the windshield.
		float side = smoothstep(0.55, 0.85, abs(n.x));
		float d = v_pos.y + 0.55 * mix(v_pos.x, 0.10 - v_pos.z, side);
		float sheen = exp(-pow((d - 0.03) / 0.07, 2.0)) + 0.5 * exp(-pow((d + 0.14) / 0.035, 2.0));
		float a = clamp(u_glass * (1.0 + 0.94 * grazing) + u_glare * sheen, 0.0, 0.95);
		o_color = vec4(u_glass_colour * u_light * a, a);
		return;
	}
	if (u_mode == 4)
	{
		o_color = vec4(plain(n, u_color) * u_light_outside, 1.0);
		return;
	}
	if (u_mode == 0)
	{
		o_color = vec4(plain(n, u_color) * u_light, 1.0);
		return;
	}
	// The picture is sampled here, outside any branch that differs between
	// neighbouring pixels (u_mode is the same for all): texture() needs the
	// pixel's neighbours to pick its mipmap level, and inside such a branch
	// some GPUs pick a wrong one.
	float z = max(v_pos.z, 0.05);
	vec2 uv = vec2(v_pos.x / z * u_proj.x + u_proj.y, v_pos.y / z * u_proj.z + u_proj.w);
	vec4 picture = texture(u_picture, uv);
	vec4 color = vec4(plain(n, u_color) * u_light, 1.0);
	bool drop = false;
	if (u_mode >= 1 && u_mode <= 3 && v_pos.z > 0.05)
	{
		bool inside = uv.x >= 0.0 && uv.y >= 0.0 && uv.x < 1.0 && uv.y < 1.0;
		int part = 0;	// 0 none, 1 dashboard, 2 strut, 3 text
		if (inside)
		{
			ivec2 size = textureSize(u_parts, 0);
			float value = texelFetch(u_parts, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r;
			part = int(value * 255.0 / 80.0 + 0.5);
		}
		// A strut's pixel (or, should the mask be missing, any opaque pixel
		// that is not the dashboard's or text).
		bool strut = part == 2 || (part == 0 && inside && picture.a > 0.5);
		if (u_mode == 1)
		{
			if (part == 1)
				color.rgb = picture.rgb * u_light;
			else
				drop = true;
		}
		else if (strut)
			color.rgb = picture.rgb * u_light;
		else if (u_mode == 2 && inside)
			drop = true;
	}
	else if (u_mode == 1)
		drop = true;
	if (drop)
		discard;
	o_color = color;
}
)";

bool ensure_shell_program()
{
	const EGLContext context = eglGetCurrentContext();
	if (shell_program && shell_context == context)
		return true;
	const GLuint v = compile_shader(GL_VERTEX_SHADER, shell_vs);
	const GLuint f = compile_shader(GL_FRAGMENT_SHADER, shell_fs);
	shell_program = glCreateProgram();
	glAttachShader(shell_program, v);
	glAttachShader(shell_program, f);
	glLinkProgram(shell_program);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(shell_program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		LOGE("dqvr: cockpit shader failed to link");
		shell_program = 0;
		return false;
	}
	u_shell_mvp = glGetUniformLocation(shell_program, "u_mvp");
	u_shell_mode = glGetUniformLocation(shell_program, "u_mode");
	u_shell_color = glGetUniformLocation(shell_program, "u_color");
	u_shell_eye = glGetUniformLocation(shell_program, "u_eye");
	u_shell_proj = glGetUniformLocation(shell_program, "u_proj");
	u_shell_light = glGetUniformLocation(shell_program, "u_light");
	u_shell_light_outside = glGetUniformLocation(shell_program, "u_light_outside");
	u_shell_glass = glGetUniformLocation(shell_program, "u_glass");
	u_shell_glass_colour = glGetUniformLocation(shell_program, "u_glass_colour");
	u_shell_glare = glGetUniformLocation(shell_program, "u_glare");
	u_shell_picture = glGetUniformLocation(shell_program, "u_picture");
	u_shell_parts = glGetUniformLocation(shell_program, "u_parts");
	shell_context = context;
	return true;
}

// Is the cockpit mesh out of date? If so, build it from the picture when one
// has been read back for the current view; otherwise ask for one.
bool cockpit_ready()
{
	const EGLContext context = eglGetCurrentContext();
	if (cockpit.built && cockpit.context == context && cockpit.view == hud_view && cockpit.width == hud.width && cockpit.height == hud.height)
		return true;
	if (!cockpit_pixels.empty() && cockpit_pixels_view == hud_view && cockpit_pixels_width == hud.width && cockpit_pixels_height == hud.height)
	{
		CockpitLayout layout;
		const bool ok = work_out_layout(layout, cockpit_pixels, cockpit_pixels_width, cockpit_pixels_height, hud_view);
		cockpit_pixels.clear();
		if (ok)
		{
			build_cockpit(layout);
			return true;
		}
		LOGI("dqvr: no full cockpit in the picture yet (struts found: %zu %zu rows)", layout.strut[0].size(), layout.strut[1].size());
		cockpit_retry_frames = 90;
		return false;
	}
	if (cockpit_retry_frames > 0)
		--cockpit_retry_frames;
	else
		cockpit_need_pixels = true;
	return false;
}

// --- The cockpit seen through while you're cloaked (build 86) ---------------
// Playtest: about half transparent (cloak_cockpit), so it's clear the ship is
// cloaked: the shape, its textures and its displays. Drawn in two passes:
// its depth alone (so its parts still hide each other, and nothing of it is
// seen through itself), then over that depth blended by its opacity, the
// glass and the text on it as always. Each cockpit's draw clears the depth
// only in the first, and blends its solid parts in the second.
float cloak_mix = 0;	// 0 not cloaked .. 1 cloaked, eased
bool cloaked_now = false;
std::chrono::steady_clock::time_point cloak_last{};
float cloak_gauge_shown = 1;	// (build 100) the ship gauge's cloak fade: 0 hidden .. 1 shown
std::chrono::steady_clock::time_point cloak_gauge_at{};
int cockpit_pass = 0;	// 0 all of it, as ever; 1 its depth alone; 2 seen through, over that depth

float cockpit_opacity()
{
	// (Build 125: the look's, so the Original look's cockpit stays opaque.)
	return 1 + (dqvr_settings()->cloak_cockpit - 1) * cloak_mix * cloak_mix * (3 - 2 * cloak_mix);
}

// --- Invulnerable: the force field (build 97) -------------------------------
// Build 96 laid a faint shimmer over the ship (playtest: "super super
// underwhelming"). Now, on the modelled cockpits, a force field: a second skin a
// little off the whole ship, its canopy and glass too, glowing and pulsing,
// with sparkles like fairy dust (dqcockpit3d_load.inc's build_force_field,
// dqcockpit3d.inc's draw_force_field): unmistakable, "hell yeah, I'm
// invulnerable". Descent's ship gauge (its 10 frames: a blue-white band
// round the ship, a few glints flashing on it) is where its colour, its
// sparkles and its blinking in the last 4 s come from. The state from the
// game once a frame (dqvr_set_invulnerable), on the game's time.
constexpr float FIELD_END_SECONDS = 0.7f;	// it breaks up over this, once over
/* Build 99: and it comes together over this as it comes on: its breaking up
 * run backwards (playtest: "maybe you can use the same animation as the
 * fade-out at the end but in reverse, that animation looks extremely cool"),
 * its pieces appearing with burning edges, its sparkles drawn in from where
 * they were thrown; then its flare. (Build 97's wave from the nose back
 * went.) */
constexpr float FIELD_FORM_SECONDS = 0.7f;
struct Invulnerable
{
	bool on = false;
	double time = 0;	// the game's, seconds
	double on_since = -100, off_since = -100;
	float blink = 1;	// its last 4 s: as the gauge, on for the second half of each second, else low
	bool timed = false;
} invulnerable;

struct FieldNow
{
	float strength = 0;	// 0: not drawn
	float since_on = 100;	// seconds since it came together (its flare, its burst of sparkles)
	float ending = 0;	// 0, or how far through breaking up (0..1); coming together: from 1 to 0
};

// The force field now (as see-through as the cockpit when cloaked, by half).
FieldNow force_field_now()
{
	FieldNow now;
	const float scale = dqvr_settings()->invulnerable_glow * (0.5f + 0.5f * cockpit_opacity());	// (build 125: the look's)
	if (invulnerable.on)
	{
		const float since = static_cast<float>(invulnerable.time - invulnerable.on_since);
		if (since < FIELD_FORM_SECONDS)
		{
			now.ending = std::max(1 - since / FIELD_FORM_SECONDS, 0.001f);
			now.since_on = 0;
		}
		else
			now.since_on = since - FIELD_FORM_SECONDS;
		now.strength = scale * invulnerable.blink;
	}
	else if (const float gone = static_cast<float>(invulnerable.time - invulnerable.off_since); gone >= 0 && gone < FIELD_END_SECONDS)
	{
		now.ending = std::max(gone / FIELD_END_SECONDS, 0.001f);
		now.strength = scale;
	}
	return now;
}

void cockpit_clear_depth()
{
	if (cockpit_pass != 2)
	{
		glStencilMask(0xFF);
		glClearStencil(0);
		glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);	// (build 107: the cabin's marks too)
	}
}

void cockpit_solid_blend()
{
	if (cockpit_pass != 2)
		return;
	glEnable(GL_BLEND);
	glBlendColor(0, 0, 0, cockpit_opacity());
	// Its colour over what's behind; the glow's marks under it kept in
	// proportion (as its cover: finish_eye).
	glBlendFuncSeparate(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_ZERO, GL_ONE_MINUS_CONSTANT_ALPHA);
}

// (Build 122: the original 3D cockpit is no longer drawn: the cockpit model
// is the game's one 3D cockpit. Its layout, picture and glass text, above,
// are what the model is built on.)

// --- The light in the cockpit (build 122: from the early remastered cockpit, removed)
namespace cabin_light {
#include "dqcockpit_light.inc"
}

// --- the modelled Pyro-GX cockpit (build 77) -------------------------------------
/* (Build 122; playtest: "The game should just have one 3d cockpit which is
 * the final ... one", "keep the ability to swap out cockpit in the future
 * but it should not be a menu option"): the cockpit model, the final one
 * carried in the app (assets/cockpit/), or a cockpit.glb beside descent.hog
 * in its place (dqcockpit3d.inc, known_files). No other cockpit is drawn: the
 * original's layout, picture and glass text are what the model is built
 * on. */
namespace cockpit3d {
#include "dqcockpit3d.inc"
}

// The 3D cockpit: the model (the original's text on the glass with it).
// (Build 122) Nothing while it loads; if it could not be read, the flat HUD's
// panels, so the gauges are still seen (until then the original cockpit
// stood in).
void draw_hud_panels(int eye);	// (below: the flat HUD)
void draw_chosen_cockpit(int eye)
{
	if (cockpit3d::draw(eye))
		return;
	if (cockpit3d::model.tried && !cockpit3d::model.loaded)
		draw_hud_panels(eye);
}

// ...seen through while cloaked (above).
void draw_cockpit(int eye)
{
	if (cockpit_opacity() >= 0.995f)
	{
		draw_chosen_cockpit(eye);
		return;
	}
	GLfloat blend_colour[4];
	glGetFloatv(GL_BLEND_COLOR, blend_colour);
	cockpit_pass = 1;
	glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	draw_chosen_cockpit(eye);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	cockpit_pass = 2;
	draw_chosen_cockpit(eye);
	cockpit_pass = 0;
	glBlendColor(blend_colour[0], blend_colour[1], blend_colour[2], blend_colour[3]);
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
}

// Is the chosen cockpit ready to be seen (update_curtain)?
bool chosen_cockpit_built()
{
	return cockpit.built;	// (the model is built on the original's layout)
}

// A screenshot of what this eye has drawn, written (on another thread) as
// screenshots/shot-N.png with shot-N.txt describing the view: its field of
// view, where the eye was, and the cockpit's settings.
std::string take_screenshot(int eye, const std::string &named = std::string())
{
	const auto &target = vr.eyes[eye & 1];
	const int w = target.width, h = target.height;
	if (w <= 0 || h <= 0)
		return std::string();
	std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
	const XrView v = vr.views[eye & 1];
	dqvr_eye_view_t view;
	dqvr_eye_view(eye, &view);
	const dqvr_settings_t settings = *dqvr_settings();
	static constexpr const char *looks[LOOKS] = {"enhanced", "original", "split", "split-clean"};
	const char *const look_name = looks[look];
	const std::string dir = data_path("screenshots");
	mkdir(dir.c_str(), 0775);
	static int count = 0;
	const time_t now = time(nullptr);
	char name[64];
	strftime(name, sizeof(name), "shot-%Y%m%d-%H%M%S", localtime(&now));
	const std::string base = named.empty() ? dir + "/" + name + "-" + std::to_string(++count) : named;
	const char *const view_name = world_only ? "world-only" : "ship";
	std::thread([=, rgba = std::move(rgba)]() {
		std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
		for (int y = 0; y < h; ++y)	// read bottom row first; PNG wants the top first
			for (int x = 0; x < w; ++x)
				for (int c = 0; c < 3; ++c)
					rgb[(static_cast<size_t>(y) * w + x) * 3 + c] = rgba[(static_cast<size_t>(h - 1 - y) * w + x) * 4 + c];
		const bool ok = write_png(base + ".png", w, h, rgb);
		if (FILE *f = std::fopen((base + ".txt").c_str(), "w"))
		{
			std::fprintf(f,
				"eye=%s\nimage=%dx%d\n"
				"# Field of view, radians from straight ahead (left and down negative)\n"
				"fov_left=%.5f\nfov_right=%.5f\nfov_up=%.5f\nfov_down=%.5f\n"
				"# Eye position and axes in the seat's space (meters, Descent's axes: x right, y up, z forward)\n"
				"position=%.4f %.4f %.4f\nright=%.4f %.4f %.4f\nup=%.4f %.4f %.4f\nforward=%.4f %.4f %.4f\n"
				"cockpit_eye_height=%.3f\ncockpit_eye_forward=%.3f\ndashboard_distance=%.2f\nglass_tint=%.4f\nglass_glare=%.4f\n"
				"cockpit_view=%d %d %d %d %.4f %.4f\n"
				"# The look (the left menu button): ours, Descent's own, split (ours left, Descent's right), or split-clean (no cockpit)\n"
				"look=%s\n"
				"# ship: the ship's view; world-only: the exit sequence outside (no cockpit; build 110: not looking back in the tunnel), both eyes saved\n"
				"view=%s\n"
				"# The 3D cockpit model's file\n"
				"cockpit=%s\n",
				eye ? "right" : "left", w, h, v.fov.angleLeft, v.fov.angleRight, v.fov.angleUp, v.fov.angleDown,
				view.position[0], view.position[1], view.position[2], view.rvec[0], view.rvec[1], view.rvec[2],
				view.uvec[0], view.uvec[1], view.uvec[2], view.fvec[0], view.fvec[1], view.fvec[2],
				settings.cockpit_eye_height, settings.cockpit_eye_forward, settings.dashboard_distance, settings.glass_tint,
				settings.glass_glare, hud_view.x, hud_view.y, hud_view.w, hud_view.h, hud_view.aspect, hud_view.zoom, look_name, view_name,
				cockpit3d::model.file.c_str());
			std::fclose(f);
		}
		LOGI("dqvr: screenshot %s.png %s", base.c_str(), ok ? "saved" : "could not be written");
		session_log("screenshot %s.png %s", base.c_str(), ok ? "saved" : "could not be written");
	}).detach();
	return base;
}

// Descent's own reticle, cut out of the virtual screen and shown at infinity
// along the ship's forward axis, turned with the ship. Smaller than in the
// original's full field of view (reticle_size): on a monitor the whole view
// fitted in a fraction of your vision.

void draw_original_reticle(int eye, const EyeWorld &w)
{
	if (!hud.ready || hud.context != eglGetCurrentContext() || hud_view.w <= 0)
		return;
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight);
	const float td = std::tan(fov.angleDown), tu = std::tan(fov.angleUp);
	const PixelRect r = reticle_rect(hud_view, hud.width);
	const auto centre = pixel_to_tan(hud_view, hud_view.x + hud_view.w / 2.0f, hud_view.y + hud_view.h / 2.0f);
	std::vector<GLfloat> quad;
	bool visible = true;
	const auto vertex = [&](float px, float py) {
		const auto t = pixel_to_tan(hud_view, px, py);
		const float size = dqvr_settings()->reticle_size;
		const float ox = (t[0] - centre[0]) * size, oy = (t[1] - centre[1]) * size;
		const V3 dir = w.ship.f + w.ship.r * ox + w.ship.u * oy;
		const V3 e{dot(dir, w.eye.r), dot(dir, w.eye.u), dot(dir, w.eye.f)};
		if (e.z < 0.1f)
			visible = false;
		quad.insert(quad.end(), {(2 * e.x / e.z - (tr + tl)) / (tr - tl), (2 * e.y / e.z - (tu + td)) / (tu - td), 0,
			px / hud.width, 1 - py / hud.height});
	};
	vertex(r.x0, r.y1);
	vertex(r.x1, r.y1);
	vertex(r.x0, r.y0);
	vertex(r.x0, r.y0);
	vertex(r.x1, r.y1);
	vertex(r.x1, r.y0);
	if (!visible)
		return;
	glBindTexture(GL_TEXTURE_2D, hud.texture);
	glUniform1i(u_overlay_tex, 0);
	const float opacity = dqvr_settings()->reticle_opacity;
	draw_overlay(GL_TRIANGLES, quad, 1, IDENTITY, opacity, opacity, opacity, opacity);
}

void draw_gunsight(int eye)
{
	auto &w = eye_world[eye & 1];
	const bool valid = w.valid;
	w.valid = false;
	if (!valid || !dqvr_settings()->reticle)
		return;
	if (dqvr_settings()->reticle == 1)
	{
		draw_original_reticle(eye, w);
		return;
	}
	// The ship's forward direction, seen from this eye. The gunsight sits at
	// infinity, so only the direction matters, not the eye's position.
	const V3 d{dot(w.ship.f, w.eye.r), dot(w.ship.f, w.eye.u), dot(w.ship.f, w.eye.f)};
	if (d.z < 0.1f)
		return;
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight);
	const float td = std::tan(fov.angleDown), tu = std::tan(fov.angleUp);
	const float cx = d.x / d.z, cy = d.y / d.z;
	const auto vertex = [&](float tx, float ty, std::vector<GLfloat> &out) {
		out.insert(out.end(), {(2 * (cx + tx) - (tr + tl)) / (tr - tl), (2 * (cy + ty) - (tu + td)) / (tu - td), 0, 0, 0});
	};
	const auto rect = [&](float x0, float y0, float x1, float y1, std::vector<GLfloat> &out) {
		vertex(x0, y0, out);
		vertex(x1, y0, out);
		vertex(x0, y1, out);
		vertex(x0, y1, out);
		vertex(x1, y0, out);
		vertex(x1, y1, out);
	};
	const auto disc = [&](float x, float y, float radius, std::vector<GLfloat> &out) {
		constexpr int SIDES = 10;
		for (int i = 0; i < SIDES; ++i)
		{
			const float a0 = 2 * static_cast<float>(M_PI) * i / SIDES, a1 = 2 * static_cast<float>(M_PI) * (i + 1) / SIDES;
			vertex(x, y, out);
			vertex(x + radius * std::cos(a0), y + radius * std::sin(a0), out);
			vertex(x + radius * std::cos(a1), y + radius * std::sin(a1), out);
		}
	};

	// (Build 125; playtest: "size and transparency settings do not work on
	// the small gunsight ... remove the green dots on the side. The missile
	// indicators should be one brighter and one dimmer depending on which
	// side the next missile will be fired from (like it is on the main
	// gunsight), and should be green and not yellow".) Sized and made
	// see-through by the Graphics page's Sight size and Sight opacity, as
	// it was at their defaults.
	const float size = std::clamp(dqvr_settings()->reticle_size / DEFAULTS.reticle_size, 0.2f, 3.0f);
	const float opacity = std::clamp(dqvr_settings()->reticle_opacity / DEFAULTS.reticle_opacity, 0.0f, 1.4f);
	if (opacity <= 0.002f)
		return;

	// A small, faint plus sign about 1.1 degrees across (at the default
	// size), built from three rectangles that do not overlap so that the
	// translucency is even.
	const float ARM = 0.0095f * size, HALF_WIDTH = 0.0011f * size;
	std::vector<GLfloat> plus;
	rect(-ARM, -HALF_WIDTH, ARM, HALF_WIDTH, plus);	// horizontal bar
	rect(-HALF_WIDTH, HALF_WIDTH, HALF_WIDTH, ARM, plus);	// upper arm
	rect(-HALF_WIDTH, -ARM, HALF_WIDTH, -HALF_WIDTH, plus);	// lower arm

	// The missile lights below it, as in Descent's own reticle: the side the
	// next missile leaves from bright, the other dim; for the guns in the
	// middle (proximity bombs, smart and mega missiles) one light in the
	// middle. All dim when none is ready.
	const float DOT = 0.0017f * size, BELOW = -0.0135f * size, APART = 0.0075f * size;
	std::vector<GLfloat> bright, dim;
	const auto light = [&](float x, bool lit) { disc(x, BELOW, DOT, lit ? bright : dim); };
	if (gunsight_missile_side == 0)
		light(0, gunsight_secondary);
	else
	{
		light(-APART, gunsight_secondary && gunsight_missile_side < 0);
		light(APART, gunsight_secondary && gunsight_missile_side > 0);
	}

	const Mat4 &ndc = IDENTITY;
	const auto alpha = [&](float a) { return std::min(a * opacity, 1.0f); };
	draw_overlay(GL_TRIANGLES, plus, 0, ndc, 0.55f, 1.0f, 0.65f, alpha(0.45f));
	draw_overlay(GL_TRIANGLES, bright, 0, ndc, 0.55f, 1.0f, 0.65f, alpha(0.65f));
	draw_overlay(GL_TRIANGLES, dim, 0, ndc, 0.45f, 0.75f, 0.5f, alpha(0.2f));
}

void draw_hud_panels(int eye)
{
	if (!hud.ready || hud.context != eglGetCurrentContext())
		return;
	glBindTexture(GL_TEXTURE_2D, hud.texture);
	glUniform1i(u_overlay_tex, 0);
	const Mat4 mvp = seat_to_clip(eye);
	for (const Panel &p : PANELS)
		draw_overlay(GL_TRIANGLE_STRIP, panel_mesh(p, hud.width, hud.height), 1, mvp, 1, 1, 1, 1);
}

void draw_flash(int eye)
{
	const float r = std::max(flash[0], 0.0f), g = std::max(flash[1], 0.0f), b = std::max(flash[2], 0.0f);
	if (r + g + b < 0.01f)
		return;
	const auto c = eye_centre_ndc(eye);
	glUniform2f(u_overlay_center, c[0], c[1]);
	const std::vector<GLfloat> screen{
		-1, -1, 0, 0, 0,  1, -1, 0, 0, 0,  -1, 1, 0, 0, 0,  1, 1, 0, 0, 0,
	};
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);	// the marks kept (finish_eye)
	draw_overlay(GL_TRIANGLE_STRIP, screen, 2, IDENTITY, std::min(r, 1.0f), std::min(g, 1.0f), std::min(b, 1.0f), 1);
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
}

// --- Words floating in front of you (build 121) -----------------------------

// Rebirth's death view has no cockpit (it is letterboxed), so the lines it
// writes over the view, "Fire to continue..." and, on the last ship, "GAME
// OVER", had nowhere to be seen. They are shown in green, standing in the air
// a couple of metres in front of you, where you were looking when they came
// up (playtest: "show it in green text floating in the air in front of the
// player - menu panel would be incongrous"). In the seat's space, so they go
// with the view as the death camera moves.
constexpr float FLOAT_TEXT_DISTANCE = 2.0f;	// metres
constexpr float FLOAT_TEXT_HEIGHT[2] = {0.20f, 0.065f};	// the letters' height, metres: "GAME OVER", "Fire to continue..."
constexpr float FLOAT_TEXT_RAISE[2] = {0.07f, -0.13f};	// above (below) your eyes, metres
constexpr float FLOAT_TEXT_COLOUR[3] = {0.30f, 1.0f, 0.35f};
constexpr double FLOAT_TEXT_FADE_SECONDS = 0.4;
double float_text_since = -1;	// when they came up
V3 float_text_centre{}, float_text_forward{0, 0, 1};	// where they stand (the seat's space)

void draw_float_texts(int eye)
{
	const double now = seconds_now();
	const bool any = float_text_shown[0].valid || float_text_shown[1].valid;
	if (!any || now - float_text_at > 0.25 || !hud.ready || hud.context != eglGetCurrentContext() || hud.width <= 0 || hud.height <= 0)
	{
		float_text_since = -1;
		return;
	}
	if (float_text_since < 0)
	{
		// Where you are looking now, level.
		dqvr_eye_view_t v;
		dqvr_eye_view(eye, &v);
		V3 f{v.fvec[0], 0, v.fvec[2]};
		const float length = std::sqrt(f.x * f.x + f.z * f.z);
		f = length > 0.1f ? f * (1 / length) : V3{0, 0, 1};
		float_text_forward = f;
		float_text_centre = V3{v.position[0], v.position[1], v.position[2]} + f * FLOAT_TEXT_DISTANCE;
		float_text_since = now;
		session_log("death view: %s%s%s shown in front of you", float_text_shown[0].valid ? "\"GAME OVER\"" : "",
			float_text_shown[0].valid && float_text_shown[1].valid ? " and " : "", float_text_shown[1].valid ? "\"Fire to continue...\"" : "");
	}
	const float fade = std::clamp(static_cast<float>((now - float_text_since) / FLOAT_TEXT_FADE_SECONDS), 0.0f, 1.0f);
	const V3 f = float_text_forward, right{f.z, 0, -f.x}, up{0, 1, 0};
	// A virtual screen pixel's width over its height (Rebirth's 4:3 screen).
	const float pixel_aspect = 4.0f / 3 * hud.height / hud.width;
	glBindTexture(GL_TEXTURE_2D, hud.texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);	// (the HUD's smaller levels aren't made)
	glUniform1i(u_overlay_tex, 0);
	const Mat4 mvp = seat_to_clip(eye);
	for (size_t i = 0; i < float_text_shown.size(); ++i)
	{
		const FloatText &t = float_text_shown[i];
		if (!t.valid || t.h <= 0)
			continue;
		constexpr int PAD = 2;	// pixels round the letters, for their soft edges
		const float metre_per_row = FLOAT_TEXT_HEIGHT[i] / t.h;
		const float half_w = (t.w + 2 * PAD) * 0.5f * metre_per_row * pixel_aspect, half_h = (t.h + 2 * PAD) * 0.5f * metre_per_row;
		const V3 c = float_text_centre + up * FLOAT_TEXT_RAISE[i];
		const float u0 = static_cast<float>(t.x - PAD) / hud.width, u1 = static_cast<float>(t.x + t.w + PAD) / hud.width;
		const float v_top = 1 - static_cast<float>(t.y - PAD) / hud.height, v_bottom = 1 - static_cast<float>(t.y + t.h + PAD) / hud.height;
		const V3 bl = c + right * -half_w + up * -half_h, br = c + right * half_w + up * -half_h;
		const V3 tl = c + right * -half_w + up * half_h, tr = c + right * half_w + up * half_h;
		const std::vector<GLfloat> quad{
			bl.x, bl.y, bl.z, u0, v_bottom,
			br.x, br.y, br.z, u1, v_bottom,
			tl.x, tl.y, tl.z, u0, v_top,
			tr.x, tr.y, tr.z, u1, v_top,
		};
		draw_overlay(GL_TRIANGLE_STRIP, quad, 8, mvp, FLOAT_TEXT_COLOUR[0], FLOAT_TEXT_COLOUR[1], FLOAT_TEXT_COLOUR[2], fade);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
}

// --- The curtain: dark until you are seated and the cockpit is ready --------

// The view stays dark until the seat is set and the cockpit built, then fades
// in, so that nothing visibly jumps or appears while they are set up. It
// closes again while the seat is found after you recentre.
constexpr double CURTAIN_FADE_SECONDS = 0.4, CURTAIN_COCKPIT_WAIT_SECONDS = 6.0;
double curtain_time = -1;	// (curtain_open: with LoadingPanel, above)

void update_curtain()
{
	const double now = seconds_now();
	const double dt = curtain_time < 0 ? 0 : now - curtain_time;
	curtain_time = now;
	const dqvr_settings_t &set = *dqvr_settings();
	const bool seated = seat.set || !set.seat_auto;
	const bool cockpit_ready = chosen_cockpit_built() || !set.hud || !set.cockpit ||
		(seat.focused_at >= 0 && now - seat.focused_at > CURTAIN_COCKPIT_WAIT_SECONDS);
	const float was = curtain_open;
	if (!seated || !cockpit_ready || warmup.active)	// (dark while a level warms up: build 90)
		curtain_open = 0;
	else
		curtain_open = std::min(1.0f, curtain_open + static_cast<float>(dt / CURTAIN_FADE_SECONDS));
	if (was < 1 && curtain_open >= 1 && seat.focused_at >= 0)
	{
		session_log("view open, %.1f s after you were in", now - seat.focused_at);
		static bool noted = false;
		if (!noted)
			launch_note("game: the view open (in the game)");
		noted = true;
	}
	// (Build 120) The loading box kept up until the view starts to open.
	if (curtain_open > 0 && loading_panel.ready)
	{
		if (loading_panel.shown)
			session_log("loading: the box kept up over the dark view for %.1f s", now - loading_panel.since);
		loading_panel = LoadingPanel{};
	}
}


void draw_curtain()
{
	if (curtain_open >= 1)
		return;
	const float a = 1 - smoothstep(0, 1, curtain_open);
	glUniform2f(u_overlay_center, 0, 0);
	const std::vector<GLfloat> screen{
		-1, -1, 0, 0, 0,  1, -1, 0, 0, 0,  -1, 1, 0, 0, 0,  1, 1, 0, 0, 0,
	};
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);	// the marks kept (finish_eye)
	draw_overlay(GL_TRIANGLE_STRIP, screen, 0, IDENTITY, 0, 0, 0, a);
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
}

// --- Other screens: the level's end, menus, loading, on a panel --------------

// Rebirth draws them as on a flat screen, which the headset doesn't show; it
// kept showing the game's last frame, frozen, moved with your head: turning,
// you came to its edges, black beyond (doubled: each eye's picture has its
// own field of view; build 58's "box"). Rebirth's own drawing goes to an
// image of its virtual screen (where the window's was bound, bind_screen),
// and on a frame swap with no frame of the game's since the last, that
// picture is shown on a panel ahead of the seat, in the dark.
//
// From build 72 (the menus): the image is twice the virtual screen's size
// (SCREEN_SCALE: dqgl multiplies Rebirth's viewports and lines), drawn with
// 4x multisampling, so text and lines are smooth; Descent's 2D art is
// enlarged for it as it loads (dqgl, dqart.h). The panel is 4:3 (the virtual
// screen's 16:10 shown 1.2 times taller), the shape of the monitors Descent
// was drawn for: its 320x200 art had tall pixels, and its hires 640x480 art
// was square-pixelled at 4:3. It is a layer of its own for the compositor
// (XrCompositionLayerQuad: sampled once, straight from its image, with
// mipmaps and supersampling, rather than drawn into each eye's image and
// resampled again through the lenses' correction: crisper text), and the
// pointer's ray and dot are drawn in the eyes' images over it (that layer
// see-through elsewhere). If the layer can't be made, the panel is drawn
// into the eyes' images, as before. Above the screen's image, in the same
// texture, is the keyboard's (Rebirth draws it there while a name is typed,
// dqvr_keyboard_begin): a second panel, below the first, tilted to face you.

void bind_screen()
{
	const EGLContext context = eglGetCurrentContext();
	if (context == EGL_NO_CONTEXT)
		return;
	if (screen_target.context != context)
	{
		screen_target = {};
		GLint previous = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
		glGenTextures(1, &screen_target.texture);
		glBindTexture(GL_TEXTURE_2D, screen_target.texture);
		int levels = 1;
		while ((std::max(SCREEN_IMAGE_W, SCREEN_TEXTURE_H) >> levels) > 0)
			++levels;
		screen_target.levels = levels;
		glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, SCREEN_IMAGE_W, SCREEN_TEXTURE_H);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
		glGenFramebuffers(1, &screen_target.framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, screen_target.framebuffer);
		if (framebuffer_texture_ms && screen_samples > 1)
			framebuffer_texture_ms(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, screen_target.texture, 0, screen_samples);
		else
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, screen_target.texture, 0);
		const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			LOGE("dqvr: screen framebuffer incomplete: 0x%x", status);
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			return;
		}
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
		screen_target.context = context;
		LOGI("dqvr: screen %dx%d for menus and other screens, drawn at %dx%d (keyboard above, %d rows), %dx multisampled",
			DQVR_SCREEN_WIDTH, DQVR_SCREEN_HEIGHT, SCREEN_IMAGE_W, SCREEN_IMAGE_H, KEYBOARD_IMAGE_H, screen_samples > 1 ? screen_samples : 1);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, screen_target.framebuffer);
	glViewport(0, 0, SCREEN_IMAGE_W, SCREEN_IMAGE_H);
	dqgl_set_viewport_scale(SCREEN_SCALE, 0, 0);
	dqgl_set_flat_target(1);
}


bool create_menu_layer(MenuLayer &l, int32_t w, int32_t h, int64_t format)
{
	l.width = w;
	l.height = h;
	int levels = 1;
	while ((std::max(w, h) >> levels) > 0)
		++levels;
	XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
	info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
	info.format = format;
	info.sampleCount = 1;
	info.width = static_cast<uint32_t>(w);
	info.height = static_cast<uint32_t>(h);
	info.faceCount = 1;
	info.arraySize = 1;
	info.mipCount = static_cast<uint32_t>(levels);
	if (XR_FAILED(pxrCreateSwapchain(vr.session, &info, &l.swapchain)))
	{
		// Without mipmaps, if the runtime won't have them.
		levels = 1;
		info.mipCount = 1;
		if (!check(pxrCreateSwapchain(vr.session, &info, &l.swapchain), "xrCreateSwapchain (menu panel)"))
			return false;
	}
	l.levels = levels;
	uint32_t count = 0;
	pxrEnumerateSwapchainImages(l.swapchain, 0, &count, nullptr);
	l.images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
	pxrEnumerateSwapchainImages(l.swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader *>(l.images.data()));
	l.framebuffers.resize(count);
	glGenFramebuffers(static_cast<GLsizei>(count), l.framebuffers.data());
	for (uint32_t i = 0; i < count; ++i)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, l.framebuffers[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, l.images[i].image, 0);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			LOGE("dqvr: menu panel framebuffer %u incomplete", i);
			return false;
		}
	}
	return true;
}

bool ensure_menu_layers()
{
#if DQ_OCULUS_GO
	return false;
#else
	const EGLContext context = eglGetCurrentContext();
	if (menu_layers.tried)
		return menu_layers.ready && menu_layers.context == context;
	menu_layers.tried = true;
	const int64_t format = choose_format();
	menu_layers.ready = create_menu_layer(menu_layers.layer[0], SCREEN_IMAGE_W, SCREEN_IMAGE_H, format) &&
		create_menu_layer(menu_layers.layer[1], SCREEN_IMAGE_W, KEYBOARD_IMAGE_H, format);
	menu_layers.hint_ready = menu_layers.ready && create_menu_layer(menu_layers.layer[2], SCREEN_IMAGE_W, HINT_IMAGE_H, format);
	menu_layers.context = context;
	LOGI("dqvr: menus' panel %s (%d mip levels; compositor supersampling %s)",
		menu_layers.ready ? "a compositor layer" : "drawn into the eyes' images (no layer)", menu_layers.layer[0].levels,
		vr.has_layer_settings ? "on" : "unavailable");
	session_log("menus: the panel %s", menu_layers.ready ? "is a layer of its own" : "is drawn into the eyes' images (its layer couldn't be made)");
	return menu_layers.ready;
#endif
}

// Copies rows [v0, v1) of the screen's texture (as fractions) into a layer's
// next image, with its mipmaps.
void fill_menu_layer(MenuLayer &l, float v0, float v1, const int mode = 3, const std::array<float, 3> &colour = {1, 1, 1})
{
	XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
	if (XR_FAILED(pxrAcquireSwapchainImage(l.swapchain, &acquire, &l.acquired)))
		return;
	XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
	wait.timeout = XR_INFINITE_DURATION;
	pxrWaitSwapchainImage(l.swapchain, &wait);
	glBindFramebuffer(GL_FRAMEBUFFER, l.framebuffers[l.acquired]);
	if (vr.srgb_write_control)
		glDisable(GL_FRAMEBUFFER_SRGB_EXT);
	glViewport(0, 0, l.width, l.height);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, screen_target.texture);
	const std::vector<GLfloat> quad{
		-1, -1, 0, 0, v0,  1, -1, 0, 1, v0,  -1, 1, 0, 0, v1,  1, 1, 0, 1, v1,
	};
	draw_overlay(GL_TRIANGLE_STRIP, quad, mode, IDENTITY, colour[0], colour[1], colour[2], 1);
	const GLuint image = l.images[l.acquired].image;
	if (l.levels > 1)
	{
		glBindTexture(GL_TEXTURE_2D, image);
		glGenerateMipmap(GL_TEXTURE_2D);
	}
	XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
	pxrReleaseSwapchainImage(l.swapchain, &release);
}

// A panel in the seat's space (Descent's axes, metres): its middle, its
// right and up (unit), and its size.
struct PanelPlace
{
	V3 centre, right, up;
	float width, height;
	V3 normal() const { return normalize(cross(up, right)); }	// towards you (Descent's axes are left-handed)
};

PanelPlace screen_place()
{
	return {{0, 0, SCREEN_PANEL_DISTANCE}, {1, 0, 0}, {0, 1, 0}, SCREEN_PANEL_WIDTH, SCREEN_PANEL_HEIGHT};
}

// The panel over the game (dqvr_set_menu_over_game): smaller and lower, the
// menu drawn at the bottom of the screen's picture (the Graphics page, about
// 970x475 of its 1024x640) landing between about 3 and 22 degrees below
// straight ahead, about 1.3 m wide at 2.2 m (its text about 1.4 degrees
// tall), so the middle of the view is the game's.
constexpr float OVER_GAME_SCALE = 0.7f, OVER_GAME_Y = -0.38f;
PanelPlace over_game_place()
{
	return {{0, OVER_GAME_Y, SCREEN_PANEL_DISTANCE}, {1, 0, 0}, {0, 1, 0}, SCREEN_PANEL_WIDTH * OVER_GAME_SCALE,
		SCREEN_PANEL_HEIGHT * OVER_GAME_SCALE};
}

// The controls' reminder: under the screen, upright, at its distance.
PanelPlace hint_place()
{
	return {{0, -(SCREEN_PANEL_HEIGHT / 2 + HINT_GAP + HINT_PANEL_HEIGHT / 2), SCREEN_PANEL_DISTANCE}, {1, 0, 0}, {0, 1, 0}, SCREEN_PANEL_WIDTH,
		HINT_PANEL_HEIGHT};
}

PanelPlace keyboard_place()
{
	// Tilted back to face your eyes: its up leans away from you.
	const V3 centre{0, KEYBOARD_PANEL_Y, KEYBOARD_PANEL_Z};
	const V3 towards_eye = normalize(V3{0, -KEYBOARD_PANEL_Y, -KEYBOARD_PANEL_Z});
	const V3 up = normalize(V3{0, -towards_eye.z, towards_eye.y});
	return {centre, {1, 0, 0}, up, KEYBOARD_PANEL_WIDTH, KEYBOARD_PANEL_HEIGHT};
}

// A panel's pose in OpenXR's tracking space (x right, y up, z back), from the
// seat. A quad layer shows its front along its +z.
XrPosef panel_pose(const PanelPlace &p)
{
	XrPosef pose{};
	pose.position = {seat.origin[0] + p.centre.x, seat.origin[1] + p.centre.y, -(seat.origin[2] + p.centre.z)};
	// Tilted about x only: its up (Descent's axes) is (0, cos a, sin a), a
	// lean away from you; OpenXR's z is backwards, so a rotation of -a.
	const float a = std::atan2(p.up.z, p.up.y);
	pose.orientation = {std::sin(-a / 2), 0, 0, std::cos(-a / 2)};
	return pose;
}

// The panel as vertices for the eyes' images (bottom row first), its texture
// rows [v0, v1).
std::vector<GLfloat> panel_vertices(const PanelPlace &p, float v0, float v1)
{
	const V3 r = p.right * (p.width / 2), u = p.up * (p.height / 2);
	const V3 a = p.centre - r - u, b = p.centre + r - u, c = p.centre - r + u, d = p.centre + r + u;
	return {a.x, a.y, a.z, 0, v0, b.x, b.y, b.z, 1, v0, c.x, c.y, c.z, 0, v1, d.x, d.y, d.z, 1, v1};
}

// --- The pointer ------------------------------------------------------------

// Read once a frame a screen is shown (present_screen): each controller's
// pointing pose, its trigger, the buttons and sticks (as keys), the menu
// button. The pointing hand is the one whose trigger was pulled last.
struct Pointer
{
	bool shown = false;	// a screen was shown at the last frame swap
	int on = DQVR_POINTER_NONE;
	float x = 0, y = 0;	// on that panel, in its pixels (dqvr.h)
	bool down = false;	// the pointing hand's trigger
	int hand = 1;	// 0 left, 1 right
	bool trigger[2] = {false, false};
	bool ray = false;	// the pointing hand's pose is known: its ray drawn
	V3 from, to;	// the ray, in the seat's space
	PanelPlace at{};	// the panel it ends on (for the dot), if on one
	// The sticks' directions held, as arrow keys repeating.
	int held_key = 0;
	double held_since = 0, repeated_at = 0;
	// Held as the game's view gave way to a screen (firing, thrust): nothing
	// until let go (a trigger) or back in the middle (the sticks), so the
	// menu that opens isn't clicked or scrolled by what flew the ship.
	bool trigger_from_game[2] = {false, false};
	bool stick_from_game = false;
	bool passive_down = false;	// the trigger as last read on a passive screen
	// (Build 107) A grip held: delete (dqvr_pointer_update). Let go first
	// (not held over from the game's view); when it began; sent once.
	bool grip_ready = false, grip_sent = false;
	double grip_since = -1;
};
Pointer pointer;
constexpr double GRIP_DELETE_SECONDS = 0.8;
constexpr float TRIGGER_PRESS = 0.55f, TRIGGER_LET_GO = 0.35f;
constexpr float STICK_PRESS = 0.6f;
constexpr double KEY_REPEAT_AFTER = 0.45, KEY_REPEAT_EVERY = 0.11;
constexpr float RAY_LENGTH = 3.0f;	// metres, pointing at nothing

// Where a ray from `from` along `dir` meets a panel, in its pixels (0..w,
// 0..h, from the top left), and where (t along the ray); false if it misses.
bool hit_panel(const PanelPlace &p, V3 from, V3 dir, float pixels_w, float pixels_h, float *x, float *y, float *t)
{
	const V3 n = p.normal();
	const float facing = dot(dir, n);
	if (facing > -1e-4f)
		return false;	// along it, or away from it
	const float along = dot(p.centre - from, n) / facing;
	if (along <= 0)
		return false;
	const V3 hit = from + dir * along - p.centre;
	const float u = dot(hit, p.right) / p.width + 0.5f, v = 0.5f - dot(hit, p.up) / p.height;
	if (u < 0 || u > 1 || v < 0 || v > 1)
		return false;
	*x = u * pixels_w;
	*y = v * pixels_h;
	*t = along;
	return true;
}

void read_pointer()
{
	pointer.on = DQVR_POINTER_NONE;
	pointer.ray = false;
	if (!vr.actions_ready || !vr.session_running || vr.session_state != XR_SESSION_STATE_FOCUSED)
	{
		pointer.down = pointer.trigger[0] = pointer.trigger[1] = false;
		return;
	}
	if (!input_read)
	{
		XrActiveActionSet active{vr.action_set, XR_NULL_PATH};
		XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
		sync.countActiveActionSets = 1;
		sync.activeActionSets = &active;
		if (XR_FAILED(pxrSyncActions(vr.session, &sync)))
			return;
		input_read = true;
	}
	const auto value = [](Action a) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
		return XR_SUCCEEDED(pxrGetActionStateFloat(vr.session, &info, &state)) && state.isActive ? state.currentState : 0.0f;
	};
	const auto pressed = [](Action a, bool *down) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
		const bool ok = XR_SUCCEEDED(pxrGetActionStateBoolean(vr.session, &info, &state)) && state.isActive;
		if (down)
			*down = ok && state.currentState;
		return ok && state.currentState && state.changedSinceLastSync;
	};
	const auto stick = [](Action a, float out[2]) {
		XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = vr.actions[a];
		XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
		out[0] = out[1] = 0;
		if (XR_SUCCEEDED(pxrGetActionStateVector2f(vr.session, &info, &state)) && state.isActive)
		{
			out[0] = state.currentState.x;
			out[1] = state.currentState.y;
		}
	};
	// The first screen after the game's view (pointer.trigger_from_game).
	const bool fresh = !pointer.shown;
	// The menu button: Escape, a screenshot, the look (track_menu).
	bool menu = false;
	pressed(MENU, &menu);
	track_menu(menu);
	// (Build 104) Waiting for a button for the Controls page: the first
	// pressed (each once let go), nothing pointed at or pressed as a key; the
	// triggers held as it ends left alone until let go (as from the game).
	if (capture.on)
	{
		float raw[DQVR_BUTTONS] = {};
		const struct
		{
			Action action;
			int button;
		} digital[] = {{BUTTON_A, DQVR_BUTTON_A}, {BUTTON_B, DQVR_BUTTON_B}, {BUTTON_X, DQVR_BUTTON_X}, {BUTTON_Y, DQVR_BUTTON_Y},
			{LEFT_STICK_CLICK, DQVR_BUTTON_LEFT_STICK}, {RIGHT_STICK_CLICK, DQVR_BUTTON_RIGHT_STICK}};
		for (const auto &d : digital)
		{
			bool down = false;
			pressed(d.action, &down);
			raw[d.button] = down ? 1.0f : 0.0f;
		}
		raw[DQVR_BUTTON_LEFT_TRIGGER] = value(LEFT_TRIGGER);
		raw[DQVR_BUTTON_RIGHT_TRIGGER] = value(RIGHT_TRIGGER);
		raw[DQVR_BUTTON_LEFT_GRIP] = value(LEFT_GRIP);
		raw[DQVR_BUTTON_RIGHT_GRIP] = value(RIGHT_GRIP);
		for (int b = 0; b < DQVR_BUTTONS; ++b)
		{
			if (!capture.ready[b])
				capture.ready[b] = raw[b] < TRIGGER_LET_GO;
			else if (raw[b] > TRIGGER_PRESS && capture.result < 0)
			{
				capture.result = b;
				dqvr_haptic(b == DQVR_BUTTON_X || b == DQVR_BUTTON_Y || b == DQVR_BUTTON_LEFT_TRIGGER || b == DQVR_BUTTON_LEFT_GRIP ||
					b == DQVR_BUTTON_LEFT_STICK ? DQVR_HAND_LEFT : DQVR_HAND_RIGHT, 0.4f, 0.04f);
			}
		}
		for (int hand = 0; hand < 2; ++hand)
		{
			pointer.trigger[hand] = raw[hand ? DQVR_BUTTON_RIGHT_TRIGGER : DQVR_BUTTON_LEFT_TRIGGER] > TRIGGER_LET_GO;
			pointer.trigger_from_game[hand] = pointer.trigger[hand];
		}
		pointer.down = false;
		pointer.held_key = 0;
		pointer.stick_from_game = true;
		return;
	}
	// Buttons as keys: A or X Enter, B or Y Escape.
	if ((pressed(BUTTON_A, nullptr) || pressed(BUTTON_X, nullptr)) && !fresh)
		queue_key(DQVR_KEY_ENTER);
	if ((pressed(BUTTON_B, nullptr) || pressed(BUTTON_Y, nullptr)) && !fresh)
		queue_key(DQVR_KEY_ESCAPE);
	// (Build 107; playtest: delete a pilot or a saved game "maybe a long press
	// of something") Either grip held GRIP_DELETE_SECONDS: delete (Ctrl-D,
	// once a hold), felt in that hand; the lists say so under the panel and
	// ask before deleting. Not a grip held over from the game's view.
	{
		const float lg = value(LEFT_GRIP), rg = value(RIGHT_GRIP), g = std::max(lg, rg);
		const double now = seconds_now();
		if (g < TRIGGER_LET_GO || fresh)
		{
			pointer.grip_ready = g < TRIGGER_LET_GO;
			pointer.grip_since = -1;
			pointer.grip_sent = false;
		}
		else if (pointer.grip_ready && g > TRIGGER_PRESS)
		{
			if (pointer.grip_since < 0)
				pointer.grip_since = now;
			else if (!pointer.grip_sent && now - pointer.grip_since >= GRIP_DELETE_SECONDS)
			{
				pointer.grip_sent = true;
				queue_key(DQVR_KEY_DELETE);
				dqvr_haptic(lg >= rg ? DQVR_HAND_LEFT : DQVR_HAND_RIGHT, 0.4f, 0.05f);
			}
		}
	}
	// The sticks as arrow keys (either; the further pushed), repeating while held.
	{
		float l[2], r[2];
		stick(LEFT_STICK, l);
		stick(RIGHT_STICK, r);
		const float *s = std::hypot(l[0], l[1]) >= std::hypot(r[0], r[1]) ? l : r;
		int key = 0;
		if (std::fabs(s[1]) >= std::fabs(s[0]))
			key = s[1] > STICK_PRESS ? DQVR_KEY_UP : s[1] < -STICK_PRESS ? DQVR_KEY_DOWN : 0;
		else
			key = s[0] > STICK_PRESS ? DQVR_KEY_RIGHT : s[0] < -STICK_PRESS ? DQVR_KEY_LEFT : 0;
		const double now = seconds_now();
		if (fresh)
		{
			pointer.held_key = key;
			pointer.stick_from_game = key != 0;
		}
		else if (pointer.stick_from_game)
		{
			pointer.held_key = 0;
			pointer.stick_from_game = key != 0;
		}
		else if (key != pointer.held_key)
		{
			pointer.held_key = key;
			pointer.held_since = pointer.repeated_at = now;
			if (key)
				queue_key(key);
		}
		else if (key && now - pointer.held_since >= KEY_REPEAT_AFTER && now - pointer.repeated_at >= KEY_REPEAT_EVERY)
		{
			pointer.repeated_at = now;
			queue_key(key);
		}
	}
	// The triggers: the one pulled last points.
	for (int hand = 0; hand < 2; ++hand)
	{
		const float v = value(hand ? RIGHT_TRIGGER : LEFT_TRIGGER);
		const bool was = fresh ? v > TRIGGER_LET_GO : pointer.trigger[hand];
		pointer.trigger[hand] = was ? v > TRIGGER_LET_GO : v > TRIGGER_PRESS;
		if (fresh)
			pointer.trigger_from_game[hand] = pointer.trigger[hand];
		else if (!pointer.trigger[hand])
			pointer.trigger_from_game[hand] = false;
		if (pointer.trigger[hand] && !was)
		{
			pointer.hand = hand;
			dqvr_haptic(hand ? DQVR_HAND_RIGHT : DQVR_HAND_LEFT, 0.25f, 0.02f);
		}
	}
	pointer.down = pointer.trigger[pointer.hand] && !pointer.trigger_from_game[pointer.hand];
	// Nothing to point at: no ray; a trigger pulled goes on, as a key would.
	if (screen_passive && !keyboard_drawn)
	{
		if (pointer.down && !pointer.passive_down)
		{
			queue_key(DQVR_KEY_ENTER);
			/* (Build 107; playtest: in the credits the right trigger "starts
			 * the credits from the beginning rather than going back to main
			 * menu") Held on into the screen it opens (the main menu), the
			 * trigger was a new click there, on what was pointed at before
			 * (Credits). Now held over, as from the game: nothing until let
			 * go. */
			pointer.trigger_from_game[pointer.hand] = true;
		}
		pointer.passive_down = pointer.down;
		pointer.down = false;
		return;
	}
	pointer.passive_down = pointer.down;
	// Its ray: from the pointing hand's pose, to a panel or into the dark.
	const XrSpace space = vr.aim_space[pointer.hand];
	if (space == XR_NULL_HANDLE || !pxrLocateSpace)
		return;
	XrSpaceLocation where{XR_TYPE_SPACE_LOCATION};
	if (XR_FAILED(pxrLocateSpace(space, vr.local_space, vr.frame_state.predictedDisplayTime, &where)))
		return;
	constexpr XrSpaceLocationFlags known = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
	if ((where.locationFlags & known) != known)
		return;
	float p[3], d[3];
	to_descent(where.pose.position, p);
	to_descent(rotate(where.pose.orientation, {0, 0, -1}), d);
	pointer.from = {p[0] - seat.origin[0], p[1] - seat.origin[1], p[2] - seat.origin[2]};
	const V3 dir = normalize({d[0], d[1], d[2]});
	pointer.to = pointer.from + dir * RAY_LENGTH;
	pointer.ray = true;
	float x, y, t;
	// The keyboard first: it is nearer, below the screen.
	if (keyboard_drawn && hit_panel(keyboard_place(), pointer.from, dir, DQVR_KEYBOARD_WIDTH, DQVR_KEYBOARD_HEIGHT, &x, &y, &t))
	{
		pointer.on = DQVR_POINTER_KEYBOARD;
		pointer.at = keyboard_place();
	}
	else if (const PanelPlace screen = reading_over_game ? over_game_place() : screen_place();
		hit_panel(screen, pointer.from, dir, DQVR_SCREEN_WIDTH, DQVR_SCREEN_HEIGHT, &x, &y, &t))
	{
		pointer.on = DQVR_POINTER_SCREEN;
		pointer.at = screen;
	}
	else
		return;
	pointer.x = x;
	pointer.y = y;
	pointer.to = pointer.from + dir * t;
}

// The game's view was shown at the frame swap: no pointer (the controllers
// fly the ship).
void note_game_view()
{
	if (pointer.shown)
		hold_buttons_from_screen();
	panel_wait.shown = false;	// (build 104) what the panel last showed is from before
	pointer.shown = false;
	pointer.on = DQVR_POINTER_NONE;
	pointer.down = false;
	pointer.held_key = 0;
}

// The game's view was shown with a menu over it (the pointer read in its
// frame, dqvr_begin_frame): the menu has the pointer.
void note_menu_over_game()
{
	pointer.shown = true;
}

bool pointer_was_shown()
{
	return pointer.shown;
}

// The ray (a thin beam facing the eye, fading along) and, where it meets a
// panel, a dot on it.
constexpr float RAY_WIDTH = 0.004f, DOT_RADIUS = 0.016f;
void draw_pointer(int eye)
{
	if (!pointer.ray)
		return;
	dqvr_eye_view_t v;
	dqvr_eye_view(eye, &v);
	const V3 eye_at{v.position[0], v.position[1], v.position[2]};
	const Mat4 mvp = seat_to_clip(eye);
	const V3 along = pointer.to - pointer.from;
	const V3 side = normalize(cross(along, eye_at - pointer.from)) * (RAY_WIDTH / 2);
	const V3 a = pointer.from - side, b = pointer.from + side, c = pointer.to - side, d = pointer.to + side;
	const std::vector<GLfloat> beam{a.x, a.y, a.z, 0, 0, b.x, b.y, b.z, 1, 0, c.x, c.y, c.z, 0, 1, d.x, d.y, d.z, 1, 1};
	draw_overlay(GL_TRIANGLE_STRIP, beam, 5, mvp, 0.92f, 0.95f, 1.0f, 0.55f);
	if (pointer.on == DQVR_POINTER_NONE)
		return;
	const float radius = pointer.on == DQVR_POINTER_KEYBOARD ? DOT_RADIUS * 0.75f : DOT_RADIUS;
	const V3 centre = pointer.to + pointer.at.normal() * 0.003f;
	const V3 r = pointer.at.right * radius, u = pointer.at.up * radius;
	const V3 p0 = centre - r - u, p1 = centre + r - u, p2 = centre - r + u, p3 = centre + r + u;
	const std::vector<GLfloat> dot_quad{p0.x, p0.y, p0.z, 0, 0, p1.x, p1.y, p1.z, 1, 0, p2.x, p2.y, p2.z, 0, 1, p3.x, p3.y, p3.z, 1, 1};
	const float glow = pointer.down ? 1.0f : 0.9f;
	draw_overlay(GL_TRIANGLE_STRIP, dot_quad, 4, mvp, glow, glow, glow, 1);
}

// A menu over the game (dqvr_set_menu_over_game), at the end of each eye
// (dqvr_finish_eye: the overlay program in use, blending premultiplied, the
// glow's marks cleared under what is drawn): the menus' picture of the last
// frame on the panel, see-through but for the menu's own box
// (dqvr_clear_screen; drawn into a cleared picture, its colours are
// premultiplied), over the cockpit and HUD, and the pointer over that. Drawn
// into the eyes' images (no layer of its own: the ray must cross it in
// front of the game's view); the menus' frame lags the game's by one.
void draw_menu_over_game(int eye)
{
	if (screen_target.context != eglGetCurrentContext() || !screen_target.texture)
		return;
	GLint active = 0, texture = 0;
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	glBindTexture(GL_TEXTURE_2D, screen_target.texture);
	if (eye == 0)
		glGenerateMipmap(GL_TEXTURE_2D);
	const float v_screen = static_cast<float>(SCREEN_IMAGE_H) / SCREEN_TEXTURE_H;
	draw_overlay(GL_TRIANGLE_STRIP, panel_vertices(over_game_place(), 0, v_screen), 1, seat_to_clip(eye), 1, 1, 1, 1);
	draw_pointer(eye);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
	glActiveTexture(static_cast<GLenum>(active));
}

void present_screen()
{
	const EGLContext context = eglGetCurrentContext();
	if (context == EGL_NO_CONTEXT || screen_target.context != context || !ensure_overlay_program())
		return;
	GLint viewport[4], program = 0, texture = 0, array_buffer = 0, vao = 0, active = 0;
	GLfloat clear[4];
	glGetIntegerv(GL_VIEWPORT, viewport);
	glGetIntegerv(GL_CURRENT_PROGRAM, &program);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
	glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
	const GLboolean depth = glIsEnabled(GL_DEPTH_TEST), blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
	GLint src_rgb, dst_rgb, src_a, dst_a;
	glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
	glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
	glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_a);
	glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_a);
	GLboolean depth_mask = GL_TRUE;
	glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);

	presenting_screen = true;
	const bool begun = dqvr_begin_frame();
	presenting_screen = false;
	if (begun)
	{
		read_pointer();
		const bool keyboard = keyboard_drawn;
		const bool hint = hint_drawn && !keyboard;
		const bool layers = ensure_menu_layers();
		const bool hint_layer = hint && layers && menu_layers.hint_ready;
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glDisable(GL_SCISSOR_TEST);
		glDisable(GL_BLEND);
		glUseProgram(overlay_program);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindVertexArray(0);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glUniform1i(u_overlay_tex, 0);
		const float v_screen = static_cast<float>(SCREEN_IMAGE_H) / SCREEN_TEXTURE_H;
		const float v_hint = 1 - static_cast<float>(HINT_IMAGE_H) / SCREEN_TEXTURE_H;	// the reminder's rows, at the top
		// (Build 104; playtest: "the 3d depth of the lettering in the intro and
		// main menu etc looks good, but there is a weird jitter where i think
		// initially the letters are drawn in 2d and then they pop into 3d but
		// with a slight shift ... I think i saw the same happen a few times
		// with the 'prepare for descent' box"): a screen's pictures were shown
		// plain while being enlarged (with their relief, in the background),
		// then changed; and the panel was shown before the seat was found,
		// then moved with it. Now the panel waits for both: it keeps what it
		// showed (or, new after the game's view, isn't shown) until its
		// pictures are ready (PANEL_WAIT_SECONDS at most) and the seat is set.
		const double now = seconds_now();
		const bool seated = seat.set || !dqvr_settings()->seat_auto;	// (found within SEAT_DEADLINE_SECONDS)
		const int pending = dqgl_flat_pending();
		if (!pending)
		{
			if (panel_wait.since >= 0 && now - panel_wait.since > 0.05)
				session_log("menus: the panel waited %.2f s for its pictures", now - panel_wait.since);
			panel_wait.since = -1;
			panel_wait.gave_up = false;
		}
		else if (!panel_wait.gave_up)
		{
			if (panel_wait.since < 0)
				panel_wait.since = now;
			else if (now - panel_wait.since >= PANEL_WAIT_SECONDS)
			{
				panel_wait.gave_up = true;
				session_log("menus: the panel shown after %.1f s with %d pictures still being enlarged", PANEL_WAIT_SECONDS, pending);
			}
		}
		const bool waiting = layers && (!seated || (pending && !panel_wait.gave_up));
		menu_frame.hide_screen = waiting && !panel_wait.shown;
		if (layers && !waiting)
		{
			fill_menu_layer(menu_layers.layer[0], 0, v_screen);
			panel_wait.shown = true;
		}
		// (Build 120) Whether the panel's layer now holds the loading box,
		// to be kept up after it (LoadingPanel).
		if (!loading_panel.screen_now)
			loading_panel.ready = false;
		else if (layers && !waiting)
			loading_panel.ready = true;
		loading_panel.screen_now = false;
		loading_panel.shown = false;
		if (layers)
		{
			if (keyboard)
				fill_menu_layer(menu_layers.layer[1], v_screen, 1);
			if (hint_layer)
				fill_menu_layer(menu_layers.layer[2], v_hint, 1, 7, HINT_COLOUR);
		}
		// Drawn into the eyes' images (no layer; or a screenshot, which reads
		// the left eye's): mipmaps of the screen's texture.
		const bool screenshot_now = screenshot_requested;
		if (!layers || screenshot_now || (hint && !hint_layer))
		{
			glBindTexture(GL_TEXTURE_2D, screen_target.texture);
			glGenerateMipmap(GL_TEXTURE_2D);
		}
		const PanelPlace screen = screen_place(), keys = keyboard_place();
		for (int eye = 0; eye < 2; ++eye)
		{
			dqvr_bind_eye(eye);	// cleared see-through (the layers show through)
			dqgl_set_mark_emissive(0);
			glUseProgram(overlay_program);
			glDisable(GL_DEPTH_TEST);
			glDisable(GL_CULL_FACE);
			glDisable(GL_SCISSOR_TEST);
			glDisable(GL_BLEND);
			if (!layers || (screenshot_now && eye == 0))
			{
				glClearColor(SCREEN_BACKDROP[0], SCREEN_BACKDROP[1], SCREEN_BACKDROP[2], 1);
				glClear(GL_COLOR_BUFFER_BIT);
				glActiveTexture(GL_TEXTURE0);
				glBindTexture(GL_TEXTURE_2D, screen_target.texture);
				draw_overlay(GL_TRIANGLE_STRIP, panel_vertices(screen, 0, v_screen), 3, seat_to_clip(eye), 1, 1, 1, 1);
				if (keyboard)
					draw_overlay(GL_TRIANGLE_STRIP, panel_vertices(keys, v_screen, 1), 3, seat_to_clip(eye), 1, 1, 1, 1);
			}
			if (hint && (!hint_layer || (screenshot_now && eye == 0)))
			{
				glActiveTexture(GL_TEXTURE0);
				glBindTexture(GL_TEXTURE_2D, screen_target.texture);
				draw_overlay(GL_TRIANGLE_STRIP, panel_vertices(hint_place(), v_hint, 1), 7, seat_to_clip(eye), HINT_COLOUR[0], HINT_COLOUR[1], HINT_COLOUR[2], 1);
			}
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			draw_pointer(eye);
			if (screenshot_requested && eye == 0)
			{
				screenshot_requested = false;
				take_screenshot(eye);
			}
		}
		glDisableVertexAttribArray(0);
		glDisableVertexAttribArray(1);
		menu_frame.layers = layers;
		menu_frame.keyboard = keyboard;
		menu_frame.hint = hint_layer;
		menu_frame.hint_pose = panel_pose(hint_place());
		menu_frame.screen_pose = panel_pose(screen);
		loading_panel.pose = menu_frame.screen_pose;
		menu_frame.keyboard_pose = panel_pose(keys);
		dqvr_end_frame();	// binds the screen's framebuffer again
		pointer.shown = true;
	}
	keyboard_drawn = false;
	hint_drawn = false;

	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glUseProgram(static_cast<GLuint>(program));
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
	glActiveTexture(static_cast<GLenum>(active));
	glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(array_buffer));
	glBindVertexArray(static_cast<GLuint>(vao));
	glClearColor(clear[0], clear[1], clear[2], clear[3]);
	glDepthMask(depth_mask);
	if (depth)
		glEnable(GL_DEPTH_TEST);
	else
		glDisable(GL_DEPTH_TEST);
	if (cull)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);
	if (blend)
		glEnable(GL_BLEND);
	else
		glDisable(GL_BLEND);
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
	glBlendFuncSeparate(src_rgb, dst_rgb, src_a, dst_a);
}

// --- The automap (build 75) -----------------------------------------------------

// Rebirth's automap in VR (quest/engine/rebirth/dqautomap.inc): its frame,
// title, help and the level's name, drawn by Rebirth into the menus'
// picture, on a screen far ahead (as large to the eye as the menus' panel);
// the map in front of it, a model in stereo. The point the view turns about
// (your ship, at first) is a metre ahead, the model scaled so that the
// original view's camera is where your eyes are (its distance from that
// point becomes the metre), and turned as the view is: the original's
// picture, seen with depth, from where you sit. Zooming grows or shrinks it
// about that point; turning turns it. Lines are strips a pixel or two wide
// with soft edges, their coverage from the distance to their middle (smooth
// whatever the eyes' multisampling, steady as the head moves); dots are soft
// discs facing you.
// (Build 107; playtest: recentred, "the ship appears more centered in the
// background frame (currently it seems to sit below the center)") Where the
// frame's view is: Rebirth's automap view (automap.cpp) is centred 0.5115
// of the screen down, so the point the view turns about is that far below
// the screen's middle as seen from the seat, not 0.08 m (4.6 degrees) down.
constexpr float AUTOMAP_VIEW_CENTRE_DOWN = 1.0f / 6 + 0.5f / 1.45f;	// of the screen's height, from the top
constexpr V3 AUTOMAP_ANCHOR{0, -(AUTOMAP_VIEW_CENTRE_DOWN - 0.5f) * SCREEN_PANEL_HEIGHT / SCREEN_PANEL_DISTANCE, 1.0f};	// seat space: the point the view turns about
// (Build 107; playtest: "dim the background a little so it doesn't visually
// interfere as much with the automap itself") The frame, title and help.
constexpr float AUTOMAP_BACKDROP_BRIGHTNESS = 0.6f;
constexpr float AUTOMAP_SCREEN_DISTANCE = 6.0f;	// the frame, title and help behind it

struct AutomapFrame
{
	bool begun = false;
	dqvr_automap_view_t view{};
	Mat4 model = IDENTITY;	// Rebirth's world to the seat's space
	V3 head_right{1, 0, 0}, head_up{0, 1, 0};	// in the world, for the discs
	float scale = 0;	// metres a unit
};
AutomapFrame automap_frame;

const char *const automap_line_vs = R"(#version 300 es
// A line as a strip facing the eye, its width in pixels: the ends taken to
// the eye's pixels (clipped to the near plane first), moved across the line
// by half its width and a pixel for the soft edge, and along it as much.
layout(location = 0) in vec2 a_corner;	// x: 0 at the line's start, 1 at its end; y: its side, -1 or 1
layout(location = 1) in vec3 a_from;	// the line (one an instance), Rebirth's units
layout(location = 2) in vec3 a_to;
layout(location = 3) in vec4 a_colour;	// rgb, and the width in pixels
uniform mat4 u_mvp;
uniform vec2 u_half_viewport;
out vec3 v_colour;
out float v_across;	// pixels from the line's middle
out float v_half;	// half its width
void main()
{
	vec4 a = u_mvp * vec4(a_from, 1.0), b = u_mvp * vec4(a_to, 1.0);
	const float NEAR = 0.02;
	v_colour = a_colour.rgb;
	v_half = 0.5 * a_colour.a;
	v_across = 0.0;
	if (a.w < NEAR && b.w < NEAR)
	{
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0);	// behind you: outside the view
		return;
	}
	if (a.w < NEAR)
		a = mix(a, b, (NEAR - a.w) / (b.w - a.w));
	else if (b.w < NEAR)
		b = mix(b, a, (NEAR - b.w) / (a.w - b.w));
	vec2 pa = a.xy / a.w * u_half_viewport, pb = b.xy / b.w * u_half_viewport;
	vec2 d = pb - pa;
	float len = length(d);
	vec2 along = len > 0.001 ? d / len : vec2(1.0, 0.0);
	vec2 across = vec2(-along.y, along.x);
	float reach = v_half + 1.0;
	vec4 p = a_corner.x < 0.5 ? a : b;
	vec2 shift = across * (a_corner.y * reach) + along * (a_corner.x < 0.5 ? -reach : reach);
	p.xy += shift / u_half_viewport * p.w;
	gl_Position = p;
	v_across = a_corner.y * reach;
}
)";

const char *const automap_line_fs = R"(#version 300 es
precision mediump float;
in vec3 v_colour;
in float v_across;
in float v_half;
out vec4 o_color;
void main()
{
	// How much of this pixel the line covers, premultiplied; a line under a
	// pixel wide is drawn a pixel wide and fainter (as much light in all).
	float h = max(v_half, 0.5);
	float cover = clamp(h + 0.5 - abs(v_across), 0.0, 1.0) * min(1.0, 2.0 * v_half);
	o_color = vec4(v_colour * cover, cover);
}
)";

GLuint automap_program = 0, automap_buffer = 0, automap_corners = 0, automap_vao = 0;
GLint u_automap_mvp = -1, u_automap_half = -1;
EGLContext automap_context = EGL_NO_CONTEXT;

bool ensure_automap_program()
{
	const EGLContext context = eglGetCurrentContext();
	if (automap_program && automap_context == context)
		return true;
	const GLuint v = compile_shader(GL_VERTEX_SHADER, automap_line_vs);
	const GLuint f = compile_shader(GL_FRAGMENT_SHADER, automap_line_fs);
	const GLuint program = glCreateProgram();
	glAttachShader(program, v);
	glAttachShader(program, f);
	glLinkProgram(program);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok)
	{
		glDeleteProgram(program);
		LOGE("dqvr: automap shader failed to link");
		return false;
	}
	automap_program = program;
	u_automap_mvp = glGetUniformLocation(program, "u_mvp");
	u_automap_half = glGetUniformLocation(program, "u_half_viewport");
	// The strip's four corners (shared), the lines (one an instance, filled
	// each frame), in a vertex array of their own (the divisors stay there).
	static constexpr GLfloat corners[] = {0, -1, 0, 1, 1, -1, 1, 1};
	glGenVertexArrays(1, &automap_vao);
	glGenBuffers(1, &automap_corners);
	glGenBuffers(1, &automap_buffer);
	glBindVertexArray(automap_vao);
	glBindBuffer(GL_ARRAY_BUFFER, automap_corners);
	glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
	glBindBuffer(GL_ARRAY_BUFFER, automap_buffer);
	constexpr GLsizei stride = sizeof(dqvr_automap_line_t);
	static_assert(sizeof(dqvr_automap_line_t) == 10 * sizeof(float), "a line is ten floats");
	for (GLuint i = 1; i <= 3; ++i)
	{
		glEnableVertexAttribArray(i);
		glVertexAttribDivisor(i, 1);
	}
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(dqvr_automap_line_t, from)));
	glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(dqvr_automap_line_t, to)));
	glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(dqvr_automap_line_t, rgb)));
	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	automap_context = context;
	session_log("automap: drawn in VR");
	return true;
}

// The screen behind the map: the menus' panel's size to the eye, further.
PanelPlace automap_screen_place()
{
	constexpr float k = AUTOMAP_SCREEN_DISTANCE / SCREEN_PANEL_DISTANCE;
	return {{0, 0, AUTOMAP_SCREEN_DISTANCE}, {1, 0, 0}, {0, 1, 0}, SCREEN_PANEL_WIDTH * k, SCREEN_PANEL_HEIGHT * k};
}

// Rebirth's GL state, kept across a frame dqvr draws on its own (as
// present_screen keeps it).
struct SavedGl
{
	GLint viewport[4] = {}, program = 0, texture = 0, array_buffer = 0, vao = 0, active = 0;
	GLfloat clear[4] = {};
	GLboolean depth = GL_FALSE, blend = GL_FALSE, cull = GL_FALSE, scissor = GL_FALSE, depth_mask = GL_TRUE;
	GLint src_rgb = GL_ONE, dst_rgb = GL_ZERO, src_a = GL_ONE, dst_a = GL_ZERO;
	void save()
	{
		glGetIntegerv(GL_VIEWPORT, viewport);
		glGetIntegerv(GL_CURRENT_PROGRAM, &program);
		glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
		glActiveTexture(GL_TEXTURE0);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
		glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
		glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
		glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
		depth = glIsEnabled(GL_DEPTH_TEST);
		blend = glIsEnabled(GL_BLEND);
		cull = glIsEnabled(GL_CULL_FACE);
		scissor = glIsEnabled(GL_SCISSOR_TEST);
		glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
		glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
		glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_a);
		glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_a);
		glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
	}
	void restore() const
	{
		const auto set = [](GLenum what, GLboolean on) {
			if (on)
				glEnable(what);
			else
				glDisable(what);
		};
		glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
		glUseProgram(static_cast<GLuint>(program));
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
		glActiveTexture(static_cast<GLenum>(active));
		glBindVertexArray(static_cast<GLuint>(vao));
		glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(array_buffer));
		glClearColor(clear[0], clear[1], clear[2], clear[3]);
		glDepthMask(depth_mask);
		set(GL_DEPTH_TEST, depth);
		set(GL_CULL_FACE, cull);
		set(GL_BLEND, blend);
		set(GL_SCISSOR_TEST, scissor);
		glBlendFuncSeparate(src_rgb, dst_rgb, src_a, dst_a);
	}
};
SavedGl automap_saved;

// From Rebirth's world to the seat's space: the anchor plus the scaled,
// turned offset from the view's target (the view's rows: right, up, forward).
Mat4 automap_model(const dqvr_automap_view_t &v, const float s)
{
	const V3 r{v.rvec[0], v.rvec[1], v.rvec[2]}, u{v.uvec[0], v.uvec[1], v.uvec[2]}, f{v.fvec[0], v.fvec[1], v.fvec[2]};
	const V3 c{v.target[0], v.target[1], v.target[2]};
	const V3 &A = AUTOMAP_ANCHOR;
	return {
		s * r.x, s * u.x, s * f.x, 0,
		s * r.y, s * u.y, s * f.y, 0,
		s * r.z, s * u.z, s * f.z, 0,
		A.x - s * dot(r, c), A.y - s * dot(u, c), A.z - s * dot(f, c), 1,
	};
}

// A direction or an offset in the seat's space, back to the world's (the
// view's rows transposed).
V3 automap_to_world(const dqvr_automap_view_t &v, const V3 d)
{
	return V3{v.rvec[0], v.rvec[1], v.rvec[2]} * d.x + V3{v.uvec[0], v.uvec[1], v.uvec[2]} * d.y + V3{v.fvec[0], v.fvec[1], v.fvec[2]} * d.z;
}

// --- Glow: a soft halo round the level's lights ------------------------------

// Once an eye is drawn: the bright pixels of what gives off light (lights,
// lava, screens, shots, explosions, sparks: marked in the image's alpha by
// dqgl as the world is drawn) are gathered into an image a quarter of the
// size, blurred; that is shrunk to a sixteenth and blurred again, wider
// (glow_make); and both are added over the next frame's view of that eye,
// after the world and before the cockpit (glow_add; setting: glow). Since
// build 67 the halos are a frame old, turned to where the eye looks now
// (the ship's and the head's turn between the two frames: u_view), so each
// eye is drawn in one pass: until then the glow was made from the eye just
// drawn and added in a second pass over it, which took the GPU loading the
// whole eye image back from memory and storing it again. The cockpit, HUD
// and gunsight clear the marks under them (they don't glow, nor what's
// behind them); the glass, the screen flashes and the opening fade leave
// them, the glass's tint and haze taken back out (u_glass, u_milk). The
// image the halos are made from has this frame's halos in it (added before
// the cockpit): they are taken back out as it is read (u_undo; build 67
// left them in, so each frame's halos fed the next: lava close up and
// explosions washed out milky white). Lit walls never glow, however bright: close to a big lamp they fill
// so much of the view that the wide halo would match them and wash the
// whole area out to white. The halos are added as a screen (each pixel
// gains in proportion to how far it is from white, so what is already
// bright gains little) and are capped softly, so a light filling much of
// the view can't whiten everything round it either. Sprites (shots,
// explosions, sparks) glow twice as strongly as walls.
#ifndef GL_TEXTURE_SRGB_DECODE_EXT
#define GL_TEXTURE_SRGB_DECODE_EXT 0x8A48
#endif
#ifndef GL_SKIP_DECODE_EXT
#define GL_SKIP_DECODE_EXT 0x8A4A
#endif
constexpr float GLOW_FROM = 0.45f, GLOW_FULL = 0.80f;	// brightness (0..1, as shown) where what gives off light starts to glow, and glows fully
constexpr float GLOW_TIGHT = 0.22f, GLOW_WIDE = 2.1f;	// the two halos' strengths (before the cap)
constexpr float GLOW_MOST = 0.5f;	// the halos' soft cap

struct Glow
{
	EGLContext context = EGL_NO_CONTEXT;
	GLuint program = 0;
	GLint u_mode = -1, u_src = -1, u_src2 = -1, u_src3 = -1, u_texel = -1, u_weights = -1, u_threshold = -1, u_space = -1;
	GLint u_view = -1, u_tan = -1, u_glass = -1, u_milk = -1, u_undo = -1, u_split = -1;
	// A quarter of the eye's size: 0 the left eye's halo, 1 for blurring, 4
	// the right eye's, 6 the bright pixels gathered (before blurring); a
	// sixteenth: 2 the left's wide halo, 3 for blurring, 5 the right's.
	static constexpr int TEXTURES = 7;
	GLuint texture[TEXTURES] = {}, framebuffer[TEXTURES] = {};
	// Each eye's halos: made (and not since cleared), and the view's
	// orientation then (rows, Descent's axes; valid: given that frame).
	bool ready[2] = {};
	float rows[2][9] = {};
	bool rows_valid[2] = {};
	// Each eye's halos as added this frame (glow_add), to take them back out
	// of the image they're made from next (glow_make): whether they were,
	// the turn and tangents, the weights, and where the split look stopped
	// them (the image's width as 1).
	struct Added
	{
		bool done = false;
		GLfloat view[9] = {}, tangents[4] = {}, weights[4] = {}, split = 1;
	} added[2];
	int w4 = 0, h4 = 0, w16 = 0, h16 = 0;
	bool skip_decode = false;	// EXT_texture_sRGB_decode: read the eye images as stored
	std::vector<GLuint> prepared;	// eye images set up for reading
	bool failed = false;
};
Glow glow;

const char *const glow_vs = R"(#version 300 es
layout(location = 0) in vec2 a_pos;
out vec2 v_uv;
void main()
{
	v_uv = a_pos * 0.5 + 0.5;
	gl_Position = vec4(a_pos, 0.0, 1.0);
}
)";

const char *const glow_fs = R"(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform int u_mode;	// 0 gather the bright pixels, 1 blur along u_texel, 2 shrink, 3 add to the view
uniform mat3 u_view;	// mode 3: where the view's directions were when the halos were made
uniform vec4 u_tan;	// mode 3: the eye's view, as tangents: left, right, down, up (left = right: as it is)
uniform sampler2D u_src;
uniform sampler2D u_src2;	// modes 0 and 3: the tight halo (added this frame, or to add)
uniform sampler2D u_src3;	// modes 0 and 3: the wide halo
uniform bool u_undo;	// mode 0: take this frame's halos back out of the eye image
uniform float u_split;	// mode 0: they were added left of this (the image's width as 1)
uniform float u_glass;	// mode 0: how much the cockpit's glass lets through (1: none)
uniform vec3 u_milk;	// mode 0: what the glass adds (its haze; 0: none)
uniform vec2 u_texel;	// modes 0, 2: a texel of the source; mode 1: the blur's step
uniform vec4 u_weights;	// mode 3: the tight halo, the wide one, overall, the soft cap
uniform vec2 u_threshold;	// brightness where what gives off light starts to glow, and glows fully
uniform int u_space;	// mode 0, the eye image: 0 linear as stored (blended as stored), 1 sRGB read as linear, 2 sRGB read as stored
out vec4 o_color;
// The halos as added at this point of the view (mode 3's colour): from the
// frame before, where this direction was then. (The gathering works them
// out once a pixel: worked out in each of its four reads, Mesa found no
// halos at all; two reads worked. Cause not found; t17 checks it.)
vec3 halo(vec2 at, mat3 view, vec4 tangents, vec4 weights)
{
	vec2 uv = at;
	if (tangents.y > tangents.x)
	{
		vec3 p = view * vec3(mix(tangents.x, tangents.y, at.x), mix(tangents.z, tangents.w, at.y), 1.0);
		if (p.z <= 0.0)
			return vec3(0.0);
		uv = (p.xy / p.z - tangents.xz) / (tangents.yw - tangents.xz);
	}
	// Capped softly (the halos rise as before when faint, and level off
	// towards the cap). Read at level 0 (the halos have no other): this
	// runs inside branches that differ between neighbouring pixels, where
	// texture()'s level isn't defined.
	vec3 g = (textureLod(u_src2, uv, 0.0).rgb * weights.x + textureLod(u_src3, uv, 0.0).rgb * weights.y) * (2.0 * weights.z);
	return weights.w * (1.0 - exp(-g / weights.w));
}
vec3 to_linear(vec3 c)
{
	return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}
vec3 to_stored(vec3 c)
{
	return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
}
vec3 bright(vec4 c, vec3 h)
{
	// The world as it was under the glass and the halos: in the space the
	// eye is blended in (linear for an sRGB image), the glass's haze and
	// tint taken off, then the halo h (added as a screen: x = w + h (1 - w)).
	vec3 world = u_space == 2 ? to_linear(c.rgb) : c.rgb;
	world = clamp((max(world - u_milk, 0.0) / u_glass - h) / (1.0 - h), 0.0, 1.0);
	vec3 rgb = u_space == 1 ? pow(world, vec3(1.0 / 2.2)) : u_space == 2 ? to_stored(world) : world;
	// Brightness: between luminance (white and yellow lights) and the
	// strongest channel (so red and blue lights count too).
	float b = 0.5 * (dot(rgb, vec3(0.299, 0.587, 0.114)) + max(rgb.r, max(rgb.g, rgb.b)));
	// Only what gives off light glows (alpha: how strongly; walls up to 0.8
	// for full strength, sprites up to 1 for twice that, see dqgl).
	float strength = mix(c.a * 1.25, 2.0, smoothstep(0.82, 0.92, c.a));
	return rgb * (strength * smoothstep(u_threshold.x, u_threshold.y, b));
}
vec3 four(vec2 o)
{
	// Four filtered reads cover the 4x4 texels under this pixel.
	return texture(u_src, v_uv + vec2(-o.x, -o.y)).rgb + texture(u_src, v_uv + vec2(o.x, -o.y)).rgb +
		texture(u_src, v_uv + vec2(-o.x, o.y)).rgb + texture(u_src, v_uv + vec2(o.x, o.y)).rgb;
}
void main()
{
	if (u_mode == 0)
	{
		vec2 o = u_texel;
		// This frame's halos, taken back out: as added at this pixel's
		// middle (they change little over its four reads: a quarter of a
		// pixel of theirs).
		vec3 h = u_undo && v_uv.x < u_split ? halo(v_uv, u_view, u_tan, u_weights) : vec3(0.0);
		vec3 s = bright(texture(u_src, v_uv + vec2(-o.x, -o.y)), h) + bright(texture(u_src, v_uv + vec2(o.x, -o.y)), h) +
			bright(texture(u_src, v_uv + vec2(-o.x, o.y)), h) + bright(texture(u_src, v_uv + vec2(o.x, o.y)), h);
		// At half scale: sprites can reach 2, and the images hold up to 1.
		o_color = vec4(s * 0.125, 1.0);
	}
	else if (u_mode == 1)
	{
		// Nine-tap Gaussian, in five filtered reads.
		vec3 s = texture(u_src, v_uv).rgb * 0.2270270;
		s += (texture(u_src, v_uv + u_texel * 1.3846154).rgb + texture(u_src, v_uv - u_texel * 1.3846154).rgb) * 0.3162162;
		s += (texture(u_src, v_uv + u_texel * 3.2307692).rgb + texture(u_src, v_uv - u_texel * 3.2307692).rgb) * 0.0702703;
		o_color = vec4(s, 1.0);
	}
	else if (u_mode == 2)
		o_color = vec4(four(u_texel) * 0.25, 1.0);
	else
		// Added as a screen (glow_add's blending).
		o_color = vec4(halo(v_uv, u_view, u_tan, u_weights), 0.0);
}
)";

bool ensure_glow(int width, int height)
{
	const EGLContext context = eglGetCurrentContext();
	if (glow.failed && glow.context == context)
		return false;
	if (glow.context != context)
	{
		glow = {};
		glow.context = context;
		const GLuint v = compile_shader(GL_VERTEX_SHADER, glow_vs), f = compile_shader(GL_FRAGMENT_SHADER, glow_fs);
		glow.program = glCreateProgram();
		glAttachShader(glow.program, v);
		glAttachShader(glow.program, f);
		glLinkProgram(glow.program);
		glDeleteShader(v);
		glDeleteShader(f);
		GLint ok = 0;
		glGetProgramiv(glow.program, GL_LINK_STATUS, &ok);
		if (!ok)
		{
			LOGE("dqvr: glow shader failed to link");
			glow.failed = true;
			return false;
		}
		glow.u_mode = glGetUniformLocation(glow.program, "u_mode");
		glow.u_src = glGetUniformLocation(glow.program, "u_src");
		glow.u_src2 = glGetUniformLocation(glow.program, "u_src2");
		glow.u_texel = glGetUniformLocation(glow.program, "u_texel");
		glow.u_weights = glGetUniformLocation(glow.program, "u_weights");
		glow.u_threshold = glGetUniformLocation(glow.program, "u_threshold");
		glow.u_src3 = glGetUniformLocation(glow.program, "u_src3");
		glow.u_space = glGetUniformLocation(glow.program, "u_space");
		glow.u_view = glGetUniformLocation(glow.program, "u_view");
		glow.u_tan = glGetUniformLocation(glow.program, "u_tan");
		glow.u_glass = glGetUniformLocation(glow.program, "u_glass");
		glow.u_milk = glGetUniformLocation(glow.program, "u_milk");
		glow.u_undo = glGetUniformLocation(glow.program, "u_undo");
		glow.u_split = glGetUniformLocation(glow.program, "u_split");
		const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
		glow.skip_decode = extensions && std::strstr(extensions, "GL_EXT_texture_sRGB_decode");
	}
	const int w4 = (width + 3) / 4, h4 = (height + 3) / 4, w16 = (w4 + 3) / 4, h16 = (h4 + 3) / 4;
	if (glow.w4 != w4 || glow.h4 != h4)
	{
		if (glow.texture[0])
		{
			glDeleteFramebuffers(Glow::TEXTURES, glow.framebuffer);
			glDeleteTextures(Glow::TEXTURES, glow.texture);
		}
		glGenTextures(Glow::TEXTURES, glow.texture);
		glGenFramebuffers(Glow::TEXTURES, glow.framebuffer);
		glow.ready[0] = glow.ready[1] = false;
		glow.added[0].done = glow.added[1].done = false;
		for (int i = 0; i < Glow::TEXTURES; ++i)
		{
			const bool quarter = i == 0 || i == 1 || i == 4 || i == 6;
			glBindTexture(GL_TEXTURE_2D, glow.texture[i]);
			glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, quarter ? w4 : w16, quarter ? h4 : h16);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glBindFramebuffer(GL_FRAMEBUFFER, glow.framebuffer[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glow.texture[i], 0);
			if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			{
				LOGE("dqvr: glow framebuffer %d incomplete", i);
				glow.failed = true;
				return false;
			}
		}
		glow.w4 = w4;
		glow.h4 = h4;
		glow.w16 = w16;
		glow.h16 = h16;
		LOGI("dqvr: glow at %dx%d and %dx%d", w4, h4, w16, h16);
	}
	return true;
}

// In the split look, where the halves meet in an eye's image: the ship's
// straight ahead, left to right (so the split stays in the middle of the
// cockpit as you look around; at infinity, so both eyes see one line), as a
// tangent across this eye's view (beyond its edges when the ship's straight
// ahead is out of view).
float split_tan(int eye)
{
	dqvr_eye_view_t view;
	dqvr_eye_view(eye, &view);
	// The seat's forward (0, 0, 1), in this eye's axes.
	const float x = view.rvec[2], z = view.fvec[2];
	if (z > 0.05f)
		return x / z;
	return x < 0 ? -1e3f : 1e3f;
}

int split_x(int eye)
{
	const auto &target = vr.eyes[eye & 1];
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight);
	return std::clamp(static_cast<int>(std::lround((split_tan(eye) - tl) / (tr - tl) * target.width)), 0, target.width);
}

// The split look: a faint dark line between the halves, two pixels wide.
void draw_split_line(int eye)
{
	if (!split_look())
		return;
	const auto &target = vr.eyes[eye & 1];
	const float x = 2.0f * split_x(eye) / target.width - 1, half = 1.0f / target.width;
	const std::vector<GLfloat> line{x - half, -1, 0, 0, 0, x + half, -1, 0, 0, 0, x - half, 1, 0, 0, 0,
		x - half, 1, 0, 0, 0, x + half, -1, 0, 0, 0, x + half, 1, 0, 0, 0};
	draw_overlay(GL_TRIANGLES, line, 0, IDENTITY, 0, 0, 0, 0.45f);
}


// The glow's halos made from this eye's view a frame ago, added over it now
// (after the world, before the cockpit; in the eye's own pass). Leaves the
// eye's framebuffer bound; the caller sets up its own program, blending and
// vertex arrays afterwards.
void glow_add(int eye)
{
	const float strength = dqvr_settings()->glow;
	const int e = eye & 1;
	const auto &target = vr.eyes[e];
	if (strength <= 0 || target.width <= 0 || !glow.ready[e] || glow.failed)
		return;
	GLint texture1 = 0, texture2 = 0;
	glActiveTexture(GL_TEXTURE2);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture2);
	glBindTexture(GL_TEXTURE_2D, glow.texture[e ? 5 : 2]);
	glActiveTexture(GL_TEXTURE1);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture1);
	glBindTexture(GL_TEXTURE_2D, glow.texture[e ? 4 : 0]);
	glActiveTexture(GL_TEXTURE0);
	const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
	dqvr_apply_eye_viewport(eye);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glUseProgram(glow.program);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindVertexArray(0);
	for (GLuint i = 1; i < 4; ++i)
		glDisableVertexAttribArray(i);
	static constexpr GLfloat quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
	glUniform1i(glow.u_src, 0);
	glUniform1i(glow.u_src2, 1);
	glUniform1i(glow.u_src3, 2);
	glUniform1i(glow.u_mode, 3);
	auto &added = glow.added[e];
	const GLfloat weights[4] = {GLOW_TIGHT, GLOW_WIDE, strength, GLOW_MOST};
	glUniform4fv(glow.u_weights, 1, weights);
	// The turn since: the directions now (rows this frame) in the view of
	// then: M = then * now^T, column-major. Without both, as it is.
	GLfloat m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	GLfloat tangents[4] = {0, 0, 0, 0};
	if (glow.rows_valid[e] && view_rows_frame[e] == frame_serial)
	{
		const float *then = glow.rows[e], *now = view_rows[e];
		for (int row = 0; row < 3; ++row)
			for (int col = 0; col < 3; ++col)
				m[col * 3 + row] = then[row * 3] * now[col * 3] + then[row * 3 + 1] * now[col * 3 + 1] + then[row * 3 + 2] * now[col * 3 + 2];
		const XrFovf &fov = vr.views[e].fov;
		tangents[0] = std::tan(fov.angleLeft);
		tangents[1] = std::tan(fov.angleRight);
		tangents[2] = std::tan(fov.angleDown);
		tangents[3] = std::tan(fov.angleUp);
	}
	glUniformMatrix3fv(glow.u_view, 1, GL_FALSE, m);
	glUniform4fv(glow.u_tan, 1, tangents);
	// As added, for glow_make to take back out.
	added.done = true;
	std::copy(m, m + 9, added.view);
	std::copy(tangents, tangents + 4, added.tangents);
	std::copy(weights, weights + 4, added.weights);
	added.split = split_look() ? static_cast<GLfloat>(split_x(eye)) / target.width : 1.0f;
	// Added as a screen: view + glow * (1 - view); the alpha (the marks)
	// as it is.
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
	// The split look: none over Descent's half (the right).
	if (split_look())
	{
		glEnable(GL_SCISSOR_TEST);
		glScissor(0, 0, split_x(eye), target.height);
	}
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisable(GL_SCISSOR_TEST);
	glDisableVertexAttribArray(0);
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture2));
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture1));
	glActiveTexture(GL_TEXTURE0);
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
}

// The halos from this eye's view as drawn (world, cockpit and all; the marks
// cleared under the cockpit), for the next frame (glow_add). After the eye's
// last drawing: reading its image ends the GPU's pass over it. What the
// glass lets through (1: no glass) and the haze it adds, and this frame's
// halos (glow.added), are taken back out as the image is read. Puts back the
// state it changes, the eye's framebuffer bound again.
void glow_make(int eye, float glass, const float milk[3])
{
	const float strength = dqvr_settings()->glow;
	const int e = eye & 1;
	const auto &target = vr.eyes[e];
	glow.ready[e] = false;
	if (strength <= 0 || target.width <= 0)
		return;
	GLint eye_framebuffer = 0, eye_image = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &eye_framebuffer);
	if (eye_framebuffer)
		glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &eye_image);
	if (!eye_image)
		return;
	GLint viewport[4], program = 0, texture0 = 0, texture1 = 0, texture2 = 0, active = 0, array_buffer = 0, vao = 0;
	GLint src_rgb, dst_rgb, src_a, dst_a;
	glGetIntegerv(GL_VIEWPORT, viewport);
	glGetIntegerv(GL_CURRENT_PROGRAM, &program);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
	glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
	glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
	glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_a);
	glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_a);
	const GLboolean depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), blend = glIsEnabled(GL_BLEND),
		scissor = glIsEnabled(GL_SCISSOR_TEST);
	glActiveTexture(GL_TEXTURE2);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture2);
	glActiveTexture(GL_TEXTURE1);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture1);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture0);
	const bool ready = ensure_glow(target.width, target.height);
	if (ready)
	{
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(eye_image));
		if (std::find(glow.prepared.begin(), glow.prepared.end(), static_cast<GLuint>(eye_image)) == glow.prepared.end())
		{
			// Filtered reads of the image as stored (it has no mipmaps).
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			if (glow.skip_decode)
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
			glow.prepared.push_back(static_cast<GLuint>(eye_image));
		}
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glDisable(GL_BLEND);
		glDisable(GL_SCISSOR_TEST);
		glUseProgram(glow.program);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindVertexArray(0);
		for (GLuint i = 1; i < 4; ++i)
			glDisableVertexAttribArray(i);
		static constexpr GLfloat quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
		glUniform1i(glow.u_src, 0);
		glUniform1i(glow.u_src2, 1);
		glUniform1i(glow.u_src3, 2);
		glUniform2f(glow.u_threshold, GLOW_FROM, GLOW_FULL);
		glUniform1i(glow.u_space, !vr.eye_srgb ? 0 : glow.skip_decode ? 2 : 1);
		glUniform1f(glow.u_glass, std::max(glass, 0.5f));
		glUniform3fv(glow.u_milk, 1, milk);
		const int tight = e ? 4 : 0, wide = e ? 5 : 2;
		// This frame's halos, as added: still in their textures until the
		// gathering below is blurred into them.
		const auto &added = glow.added[e];
		glUniform1i(glow.u_undo, added.done);
		if (added.done)
		{
			glUniformMatrix3fv(glow.u_view, 1, GL_FALSE, added.view);
			glUniform4fv(glow.u_tan, 1, added.tangents);
			glUniform4fv(glow.u_weights, 1, added.weights);
			glUniform1f(glow.u_split, added.split);
		}
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, glow.texture[tight]);
		glActiveTexture(GL_TEXTURE2);
		glBindTexture(GL_TEXTURE_2D, glow.texture[wide]);
		glActiveTexture(GL_TEXTURE0);
		bool timing = false;
		const auto pass = [&](int mode, GLuint source, int target_index, int w, int h, float tx, float ty) {
			glBindFramebuffer(GL_FRAMEBUFFER, glow.framebuffer[target_index]);
			if (!timing)
			{
				perf_stage(eye & 1 ? STAGE_GLOW_R : STAGE_GLOW_L);
				timing = true;
			}
			glViewport(0, 0, w, h);
			glBindTexture(GL_TEXTURE_2D, source);
			glUniform1i(glow.u_mode, mode);
			glUniform2f(glow.u_texel, tx, ty);
			glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		};
		pass(0, static_cast<GLuint>(eye_image), 6, glow.w4, glow.h4, 1.0f / target.width, 1.0f / target.height);
		// The halos just taken out are read no more: unbound before they're
		// drawn into.
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, 0);
		glActiveTexture(GL_TEXTURE2);
		glBindTexture(GL_TEXTURE_2D, 0);
		glActiveTexture(GL_TEXTURE0);
		pass(1, glow.texture[6], 1, glow.w4, glow.h4, 1.0f / glow.w4, 0);
		pass(1, glow.texture[1], tight, glow.w4, glow.h4, 0, 1.0f / glow.h4);
		pass(2, glow.texture[tight], wide, glow.w16, glow.h16, 1.0f / glow.w4, 1.0f / glow.h4);
		pass(1, glow.texture[wide], 3, glow.w16, glow.h16, 1.0f / glow.w16, 0);
		pass(1, glow.texture[3], wide, glow.w16, glow.h16, 0, 1.0f / glow.h16);
		glDisableVertexAttribArray(0);
		glow.ready[e] = true;
		glow.rows_valid[e] = view_rows_frame[e] == frame_serial;
		std::copy(view_rows[e], view_rows[e] + 9, glow.rows[e]);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(eye_framebuffer));
	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glUseProgram(static_cast<GLuint>(program));
	glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(array_buffer));
	glBindVertexArray(static_cast<GLuint>(vao));
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture2));
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture1));
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture0));
	glActiveTexture(static_cast<GLenum>(active));
	glBlendFuncSeparate(src_rgb, dst_rgb, src_a, dst_a);
	if (depth)
		glEnable(GL_DEPTH_TEST);
	if (cull)
		glEnable(GL_CULL_FACE);
	if (blend)
		glEnable(GL_BLEND);
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
}

// --- Saved games' pictures (build 104) ---------------------------------------
// Playtest: "When you save game, in the load game menu all the screenshots are
// blank". Rebirth draws the view again into a 100x50 canvas and reads the
// screen back; in VR that read the menus' image. Instead, every few frames of
// flight, the middle of the left eye's view ahead (half as tall as wide, from
// a little over half its width) is drawn small into a texture of its own (a
// draw on the GPU; nothing read back), and read only when a game is saved
// (dqvr_view_thumbnail). Its values as stored in the eye's image: read
// undecoded where that can be said (as the glow reads it), else decoded and
// written back encoded.
struct ViewThumbnail
{
	EGLContext context = EGL_NO_CONTEXT;
	GLuint texture = 0, framebuffer = 0;
	bool have = false;
	unsigned frames = 0;
};
ViewThumbnail view_thumbnail;
constexpr int VIEW_THUMB_W = 400, VIEW_THUMB_H = 200;
constexpr unsigned VIEW_THUMB_EVERY = 6;	// frames

void keep_view_thumbnail()
{
	if (view_thumbnail.frames++ % VIEW_THUMB_EVERY != 0 || !ensure_overlay_program())
		return;
	const auto &eye = vr.eyes[0];
	if (eye.width <= 0 || eye.height <= 0 || eye.acquired >= eye.images.size())
		return;
	const EGLContext context = eglGetCurrentContext();
	GLint framebuffer = 0, program = 0, texture = 0, active = 0, array_buffer = 0, vao = 0, viewport[4];
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
	glGetIntegerv(GL_CURRENT_PROGRAM, &program);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
	glGetIntegerv(GL_VIEWPORT, viewport);
	const GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
	if (view_thumbnail.context != context)
	{
		view_thumbnail = {};
		view_thumbnail.frames = 1;
		glGenTextures(1, &view_thumbnail.texture);
		glBindTexture(GL_TEXTURE_2D, view_thumbnail.texture);
		glTexStorage2D(GL_TEXTURE_2D, 1, vr.eye_srgb && !glow.skip_decode ? GL_SRGB8_ALPHA8 : GL_RGBA8, VIEW_THUMB_W, VIEW_THUMB_H);
		glGenFramebuffers(1, &view_thumbnail.framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, view_thumbnail.framebuffer);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, view_thumbnail.texture, 0);
		view_thumbnail.context = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE ? context : EGL_NO_CONTEXT;
	}
	if (view_thumbnail.context == context)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, view_thumbnail.framebuffer);
		const bool encode = vr.eye_srgb && !glow.skip_decode;	// read decoded: written back encoded
		if (vr.srgb_write_control && encode)
			glEnable(GL_FRAMEBUFFER_SRGB_EXT);
		glViewport(0, 0, VIEW_THUMB_W, VIEW_THUMB_H);
		glDisable(GL_BLEND);
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glDisable(GL_SCISSOR_TEST);
		glUseProgram(overlay_program);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindVertexArray(0);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glUniform1i(u_overlay_tex, 0);
		glBindTexture(GL_TEXTURE_2D, eye.images[eye.acquired].image);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);	// (it has no mipmaps)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		if (vr.eye_srgb && glow.skip_decode)
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
		// Around where straight ahead is in the eye's image (its field of
		// view is lopsided), 55% of its width across, half that up.
		const XrFovf &fov = vr.views[0].fov;
		const float tl = std::tan(fov.angleLeft), tr = std::tan(fov.angleRight), td = std::tan(fov.angleDown), tu = std::tan(fov.angleUp);
		const float cu = -tl / (tr - tl), cv = -td / (tu - td);
		const float hu = 0.275f, hv = hu * eye.width / (2.0f * eye.height);
		const float u0 = std::clamp(cu - hu, 0.0f, 1 - 2 * hu), u1 = u0 + 2 * hu;
		const float v0 = std::clamp(cv - hv, 0.0f, 1 - 2 * hv), v1 = v0 + 2 * hv;
		const std::vector<GLfloat> quad{
			-1, -1, 0, u0, v0,  1, -1, 0, u1, v0,  -1, 1, 0, u0, v1,  1, 1, 0, u1, v1,
		};
		draw_overlay(GL_TRIANGLE_STRIP, quad, 3, IDENTITY, 1, 1, 1, 1);
		glDisableVertexAttribArray(0);
		glDisableVertexAttribArray(1);
		if (vr.srgb_write_control && encode)
			glDisable(GL_FRAMEBUFFER_SRGB_EXT);
		view_thumbnail.have = true;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(framebuffer));
	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glUseProgram(static_cast<GLuint>(program));
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
	glActiveTexture(static_cast<GLenum>(active));
	glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(array_buffer));
	glBindVertexArray(static_cast<GLuint>(vao));
	if (blend)
		glEnable(GL_BLEND);
	if (depth)
		glEnable(GL_DEPTH_TEST);
	if (cull)
		glEnable(GL_CULL_FACE);
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
}

}

extern "C" {

void dqvr_set_emissive(float strength)
{
	dqgl_set_emissive(strength);
}

void dqvr_set_sprite(int on, float pull)
{
	dqgl_set_sprite(on, pull);
}

static float model_alpha = 0;

void dqvr_set_model_alpha(float alpha)
{
	model_alpha = alpha;
}

float dqvr_model_alpha(void)
{
	return model_alpha;
}

void dqvr_set_next_frame(unsigned int texture, float progress, int motion)
{
	dqgl_set_next_frame(texture, progress, motion);
}

void dqvr_keep_frames(int on)
{
	dqgl_keep_frames(on);
}

void dqvr_prepare_frame_motion(unsigned int from, unsigned int to)
{
	dqgl_prepare_frame_motion(from, to);
}

void dqvr_set_edge_colours(const float *rgb)
{
	dqgl_set_edge_colours(rgb);
}

void dqvr_set_edge_tint(float r, float g, float b)
{
	dqgl_set_edge_tint(r, g, b);
}

void dqvr_set_volume(float strength, int sphere)
{
	dqgl_set_volume(strength, sphere);
}

void dqvr_set_feather(float texels)
{
	dqgl_set_feather(texels);
}

void dqvr_set_disc(float cx, float cy, float rx, float ry, float soft)
{
	dqgl_set_disc(cx, cy, rx, ry, soft);
}

void dqvr_set_outside(int on)
{
	outside = on != 0;
}

void dqvr_set_seamless(int on)
{
	dqgl_set_seamless(on);
}

void dqvr_set_disc_glow(float width, float strength, float limb)
{
	dqgl_set_disc_glow(width, strength, limb);
}

void dqvr_set_picture(int on)
{
	dqgl_set_picture(on);
}

void dqvr_set_sky(int on)
{
	dqgl_set_sky(on);
}

void dqvr_set_surface(int surface)
{
	// (Build 104: the veins whatever surface_motion, which is lava's motion.)
	dqgl_set_surface(surface == DQVR_SURFACE_LAVA && !dqvr_settings()->surface_motion ? 0 : surface);
}

void dqvr_set_surface_strength(float strength)
{
	dqgl_set_surface_strength(strength);
}

void dqvr_set_pixel_lights(int count, const float *lights, int wanted)
{
	// The steady frame rate (build 90): the least seen lights eased off
	// while the GPU is busy.
	static std::vector<float> eased;
	if (steady.lights > 0 || steady.light_threshold > 0)
	{
		count = steady_ease_lights(count, lights, eased);
		lights = eased.data();
	}
	dqgl_set_pixel_lights(count, lights);
	// For the cockpit model's hull, after this eye's world (build 107).
	cabin_light::cockpit_eye_lights.assign(lights, lights + static_cast<size_t>(std::max(count, 0)) * 8);
	perf.pixel_lights_most = std::max(perf.pixel_lights_most, wanted);
	perf.pixel_lights_left_out = std::max(perf.pixel_lights_left_out, wanted - count);
}

void dqvr_set_pixel_lighting(float most)
{
	dqgl_set_pixel_lighting(most);
}

void dqvr_model_picture_begin(float scale_x, float scale_y, float distance)
{
	static constexpr GLfloat none[3] = {0, 0, 0};
	dqgl_set_haze(0, none, 0, 0, 0, scale_x, scale_y);	// (no haze; the view's scale, for the lights)
	const float d = std::max(distance, 0.1f);
	// GL's eye space (z backwards), the model's middle at (0, 0, -d): each
	// light's place, reach, colour and how much it shows relief (as
	// lighting.cpp's add()). Reaching eight times as far as the model is: no
	// falloff to speak of across it.
	const GLfloat lights[2 * 8] = {
		-0.9f * d, 0.8f * d, -0.35f * d, 8 * d, 0.80f, 0.76f, 0.70f, 1,	// key: warm white
		0.8f * d, 0.3f * d, -1.8f * d, 8 * d, 0.30f, 0.36f, 0.48f, 1,	// rim: cool
	};
	dqgl_set_pixel_lights(2, lights);
	dqgl_set_pixel_light_exclusion(0, 0, 0, 0);
	dqgl_set_pixel_lighting(1);
}

void dqvr_model_picture_end(void)
{
	static constexpr GLfloat none[3] = {0, 0, 0};
	dqgl_set_pixel_lighting(0);
	dqgl_set_pixel_lights(0, nullptr);
	dqgl_set_haze(0, none, 0, 0, 0, 1, 1);
}

void dqvr_set_world_up(float x, float y, float z)
{
	dqgl_set_world_up(x, y, z);
}

void dqvr_set_texture_material(unsigned texture, int material)
{
	dqgl_set_texture_material(texture, material);
}

void dqvr_set_corners(int count, const float *planes)
{
	dqgl_set_corners(count, planes);
}

void dqvr_set_edges(int count, const float *planes, const float *lights, const unsigned *textures, float reach)
{
	dqgl_set_edges(count, planes, lights, textures, reach);
}

void dqvr_set_edge_ends(const float *lines, const float *end_lights)
{
	dqgl_set_edge_ends(lines, end_lights);
}

void dqvr_set_seams(int count, const float *planes, const float *maps, float reach, unsigned texture)
{
	dqgl_set_seams(count, planes, maps, reach, texture);
}

void dqvr_set_pixel_light_exclusion(float x, float y, float z, float radius)
{
	dqgl_set_pixel_light_exclusion(x, y, z, radius);
}

// (Build 146; playtest: "if a user uses the setup to install the extras,
// then the game setting for the next play should use the higher-quality
// assets by default, even if the user had previously toggled them to
// something else ... for either one or both extras") Setup notes the packs
// a run added in extras-added.txt, one name a line. Read as the settings are
// first read (before the menus' pictures and fonts are decided), it sets
// those back to the packs' (the high-resolution menus and fonts: menu_art 0;
// the recorded music: music_recorded 1), saves the settings, and goes: once
// for each time Setup adds them. (Emptied if it can't be deleted, so it
// isn't applied again.)
static void apply_extras_added()
{
	const std::string path = data_path("extras-added.txt");
	FILE *f = std::fopen(path.c_str(), "r");
	if (!f)
		return;
	bool hires = false, music = false;
	char line[256];
	while (std::fgets(line, sizeof(line), f))
	{
		std::string name(line);
		while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
			name.pop_back();
		for (auto &c : name)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (name == "d1xr-hires.dxa")
			hires = true;
		else if (name == "d1xr-sc55-music.dxa")
			music = true;
	}
	std::fclose(f);
	if (hires)
		settings.menu_art = 0;
	if (music)
		settings.music_recorded = 1;
	if (hires || music)
		save_settings();
	// (Build 155: "added", as the shareware's welcome adds the high-resolution
	// pack too since build 154; the log said "Setup added".)
	session_log("extras: added (by Setup or the welcome's download)%s%s%s", hires ? " the high-resolution menus and fonts" : "", hires && music ? " and" : "",
		music ? " the recorded music" : hires ? "" : " nothing this game knows");
	if (std::remove(path.c_str()) != 0)
	{
		if (FILE *empty = std::fopen(path.c_str(), "w"))
			std::fclose(empty);
		session_log("extras: extras-added.txt couldn't be deleted: emptied");
	}
}

// (Build 143) The menus' pictures and fonts, decided as the settings are
// first read (before Rebirth opens its add-ons and loads its fonts): -1
// until then.
static int menu_art_in_use = -1;
static bool hires_pack_there = false;

int dqvr_menu_art_for(int setting)
{
	dqvr_settings();
	return setting == 2 ? 2 : setting == 0 && hires_pack_there ? 0 : 1;
}

int dqvr_hires_pack_installed(void)
{
	dqvr_settings();
	return hires_pack_there;
}

int dqvr_menu_art(void)
{
	dqvr_settings();
	return menu_art_in_use;
}

const struct dqvr_settings_t *dqvr_settings(void)
{
	if (!settings_loaded)
	{
		load_settings();
		apply_extras_added();	// (build 146: before what takes effect at the start is kept)
		settings_at_start = settings;
		// (Build 143, Graphics > Menus and fonts; playtest: the original
		// menus "look absolutely awful in VR". Build 144, playtest: "the
		// upscaled menus and fonts actually look worse than the originals
		// ... if the high-res fonts/menus are not available, the game
		// defaults to original, and original upscaled is just an option")
		// Kept until the game next starts: the pack's files are opened or
		// not as it starts, and the fonts loaded then.
		hires_pack_there = find_hires_pack();
		menu_art_in_use = dqvr_menu_art_for(settings.menu_art);
		// (Build 145; playtest: "the actual typed fonts, which are made of
		// actual individual pixels, get smoothed out when upscaled so it
		// looks absolutely terrible ... everything is upscaled except the
		// typed fonts") Original: pictures and fonts as they are (3);
		// upscaled: the pictures enlarged, the fonts as they are (2); the
		// pack's: both enlarged, as before (0).
		dqgl_set_flat_plain(menu_art_in_use == 1 ? 3 : menu_art_in_use == 2 ? 2 : 0);
		static const char *const MENU_ART_NAMES[] = {"the high-resolution pack's", "Descent's originals as they are", "Descent's originals, the pictures upscaled"};
		session_log("menus: pictures and fonts: %s (the setting %d; the high-resolution pack %s)", MENU_ART_NAMES[menu_art_in_use],
			settings.menu_art, hires_pack_there ? "there" : "not there");
		// (Build 103) Starting in the look last chosen (the Graphics menu).
		if (settings.original_look)
		{
			update_classic_settings();
			look = LOOK_ORIGINAL;
			classic = true;
			dqgl_set_classic(1);
		}
	}
	return classic ? &classic_settings : &settings;
}

void dqvr_next_look(void)
{
	dqvr_settings();
	update_classic_settings();
	look = (look + 1) % LOOKS;
	classic = look == LOOK_ORIGINAL;
	split_half = 0;
	dqgl_set_classic(classic);
	static constexpr const char *names[LOOKS] = {"enhanced", "Descent's own (for comparison)", "split: Remastered left, original right",
		"split, no cockpit: Remastered left, original right"};
	LOGI("dqvr: look %s", names[look]);
	session_log("look: %s", names[look]);
}

int dqvr_classic(void)
{
	return classic;
}

const char *dqvr_button_name(int button)
{
	return button >= 0 && button < DQVR_BUTTONS ? BUTTON_NAMES[button] : "";
}

const char *dqvr_action_name(int action)
{
	return action >= 0 && action < DQVR_DOS ? CONTROL_ACTIONS[action].name : "";
}

int dqvr_action_is_held(int action)
{
	return action >= 0 && action < DQVR_DOS && CONTROL_ACTIONS[action].held;
}

void dqvr_assign_control(int action, int button)
{
	if (action < 0 || action >= DQVR_DOS || button < 0 || button >= DQVR_BUTTONS)
		return;
	const int had = settings.control[action], other = action_on(settings, button);
	const int with_automap = action_on(settings, settings.automap_button);
	settings.control[action] = button;
	if (other >= 0 && other != action)
		settings.control[other] = had;
	// The automap stays on its button while the action there is a single
	// press; else it goes with the action it was with.
	const int now_with = action_on(settings, settings.automap_button);
	if (now_with < 0 || CONTROL_ACTIONS[now_with].held)
		settings.automap_button = settings.control[with_automap];
	check_controls(settings);
	session_log("controls: %s on %s%s%s; the automap on %s", CONTROL_ACTIONS[action].name, BUTTON_NAMES[button],
		other >= 0 && other != action ? ", " : "", other >= 0 && other != action ? CONTROL_ACTIONS[other].name : "",
		BUTTON_NAMES[settings.automap_button]);
	save_settings();
}

int dqvr_assign_automap(int button)
{
	if (button < 0 || button >= DQVR_BUTTONS)
		return 0;
	const int with = action_on(settings, button);
	if (with < 0 || CONTROL_ACTIONS[with].held)
		return 0;
	settings.automap_button = button;
	session_log("controls: the automap on %s (held; %s as it is let go sooner)", BUTTON_NAMES[button], CONTROL_ACTIONS[with].name);
	save_settings();
	return 1;
}

void dqvr_reset_controls(void)
{
	std::copy(std::begin(DEFAULTS.control), std::end(DEFAULTS.control), settings.control);
	settings.automap_button = DEFAULTS.automap_button;
	session_log("controls: back to the defaults");
	save_settings();
}

void dqvr_capture_begin(void)
{
	capture = {};
	capture.on = true;
}

int dqvr_capture_poll(void)
{
	return capture.on ? capture.result : -1;
}

void dqvr_capture_end(void)
{
	capture.on = false;
}

int dqvr_original_look(void)
{
	dqvr_settings();
	return settings.original_look;
}

void dqvr_set_original_look(int on)
{
	dqvr_settings();
	update_classic_settings();
	look = on ? LOOK_ORIGINAL : LOOK_OURS;
	classic = on != 0;
	split_half = 0;
	dqgl_set_classic(classic);
	settings.original_look = on != 0;
	save_settings();
	session_log("look: %s (the Graphics menu, saved)", on ? "Descent's own" : "enhanced");
}

int dqvr_probe_no_particles(void)
{
	return probe.step >= 0 && probe.eye >= 0 && probe.eye == probe.off_eye && PROBE_STEPS[probe.step].no_particles;
}

int dqvr_walls_near_first(void)
{
	return !(probe.step >= 0 && probe.eye >= 0 && probe.eye == probe.off_eye && PROBE_STEPS[probe.step].old_order);
}

int dqvr_eye_halves(void)
{
	return split_look() ? 2 : 1;
}

void dqvr_begin_half(int eye, int half)
{
	split_half = half ? 1 : -1;
	classic = half != 0;
	dqgl_set_classic(classic);
	const auto &target = vr.eyes[eye & 1];
	const int x = split_x(eye);
	// Rebirth's canvas spans the wider side of the eye's view either way
	// (dqvr_setup_eye_projection).
	const XrFovf &fov = vr.views[eye & 1].fov;
	const float wide = std::max(std::fabs(std::tan(fov.angleLeft)), std::fabs(std::tan(fov.angleRight)));
	split_fraction = std::clamp(0.5f * (1 + split_tan(eye) / wide), 0.0f, 1.0f);
	glEnable(GL_SCISSOR_TEST);
	if (half)
		glScissor(x, 0, target.width - x, target.height);
	else
		glScissor(0, 0, x, target.height);
}

void dqvr_end_halves(int)
{
	glDisable(GL_SCISSOR_TEST);
	split_half = 0;
	classic = look == LOOK_ORIGINAL;
	dqgl_set_classic(classic);
}

int dqvr_split_half(void)
{
	return split_half;
}

float dqvr_split_fraction(void)
{
	return split_fraction;
}

void dqvr_set_model_textures(int on)
{
	dqgl_set_model_textures(on);
}

void dqvr_set_clip_plane(int on, const float plane[4])
{
	dqgl_set_clip_plane(on, plane);
}

void dqvr_set_depth_always(int on)
{
	glDepthFunc(on ? GL_ALWAYS : GL_LEQUAL);	/* Rebirth's own: GL_LEQUAL (ogl.cpp) */
}

// Gentle auto-levelling. Descent's own rolls the ship at a constant 45
// degrees a second, starting and stopping abruptly 5.6 degrees short of
// level, whenever you are not looking along the level's up and down; in VR
// that is the whole mine rolling round you unbidden. Here the speed builds up
// smoothly, is at most auto_level of Descent's, slows as
// level nears (the remaining angle closes with a time constant of 0.24 s over
// auto_level: 0.67 s at the default), and pauses while you roll. Since build
// 31 it starts almost as soon as you stop rolling, as Descent's does: 0.1 s
// after, building up over 0.1 s.
float dqvr_level_roll(float delta_degrees, int rolling, float frametime)
{
	constexpr double HOLD_SECONDS = 0.1;
	constexpr float RAMP_SECONDS = 0.1f, DESCENT_RATE = 45.0f, NEAR_ENOUGH = 0.2f;
	const float strength = dqvr_settings()->auto_level;
	const float ease_seconds = 0.24f / std::max(strength, 0.05f);
	static float rate = 0;	// degrees a second
	static double last_call = -1, rolled_at = -1;
	const double now = seconds_now();
	if (last_call < 0 || now - last_call > 0.2)
		rate = 0;	// not levelling just now (looking up or down): start afresh
	last_call = now;
	if (rolling)
	{
		rolled_at = now;
		rate = 0;
		return 0;
	}
	float target = 0;
	if (now - rolled_at > HOLD_SECONDS && std::fabs(delta_degrees) > NEAR_ENOUGH)
		target = std::copysign(std::min(DESCENT_RATE * strength, std::fabs(delta_degrees) / ease_seconds), delta_degrees);
	rate += (target - rate) * std::min(1.0f, frametime / RAMP_SECONDS);
	float roll = rate * frametime;
	if (std::fabs(roll) > std::fabs(delta_degrees) || roll * delta_degrees < 0)
		roll = roll * delta_degrees < 0 ? 0 : delta_degrees;
	return roll;
}

void dqvr_set_head_steering(int on)
{
	dqvr_settings();
	settings.head_steering = on != 0;
	update_classic_settings();
	body_valid = false;
	save_settings();
	LOGI("dqvr: %s steering", on ? "head" : "stick");
}

// While cloaked, the cockpit seen through (build 86, dqvr.h; its drawing in
// draw_cockpit). Exported: build 86 first had it in the namespace above, so
// the game could not load (dlopen: "cannot locate symbol").
void dqvr_set_cloaked(int cloaked)
{
	const auto now = std::chrono::steady_clock::now();
	const float seconds = cloak_last.time_since_epoch().count() == 0 ? 0.0f :
		std::min(std::chrono::duration<float>(now - cloak_last).count(), 0.1f);
	cloak_last = now;
	if ((cloaked != 0) != cloaked_now)
	{
		cloaked_now = cloaked != 0;
		session_log("cockpit: %s", cloaked_now ? "cloaked: seen through" : "uncloaked");
	}
	/* Build 100, playtest: "as cloaking is about to expire, can you have the
	 * effect blink in and out in sync with the animation on the dashboard?"
	 * While cloaked and the ship gauge is being drawn, the see-through is
	 * the gauge's own fade (the ship hidden as the cockpit is seen through):
	 * its fade out as the cloak starts (0.27 s), then in its last 3 s its
	 * flicker (out and back in every 0.53 s). Otherwise, and as it ends, the
	 * fade as before. */
	const bool with_gauge = cloaked_now && cloak_gauge_at.time_since_epoch().count() != 0 &&
		std::chrono::duration<float>(now - cloak_gauge_at).count() < 0.25f;
	constexpr float FADE_SECONDS = 0.35f;
	if (with_gauge)
		cloak_mix = 1 - cloak_gauge_shown;
	else
		cloak_mix = std::clamp(cloak_mix + (cloaked_now ? 1 : -1) * seconds / FADE_SECONDS, 0.0f, 1.0f);
}

void dqvr_set_cloak_gauge(float shown)
{
	cloak_gauge_shown = std::clamp(shown, 0.0f, 1.0f);
	cloak_gauge_at = std::chrono::steady_clock::now();
}

// While invulnerable, the force field (build 97, dqvr.h; its drawing in
// cockpit3d::draw_force_field). Its times on the game's clock; a clock gone back
// (a new game) starts afresh, with no wave.
void dqvr_set_invulnerable(int on, float seconds_left, double game_seconds)
{
	if (invulnerable.timed && game_seconds < invulnerable.time - 1)
	{
		invulnerable.on_since = game_seconds - 100;
		invulnerable.off_since = -100;
	}
	const float seconds = invulnerable.timed ? static_cast<float>(std::clamp(game_seconds - invulnerable.time, 0.0, 0.1)) : 0.0f;
	invulnerable.time = game_seconds;
	invulnerable.timed = true;
	if ((on != 0) != invulnerable.on)
	{
		invulnerable.on = on != 0;
		(invulnerable.on ? invulnerable.on_since : invulnerable.off_since) = game_seconds;
		session_log("cockpit: %s", invulnerable.on ? "invulnerable: the force field is up" : "invulnerable no more: the force field breaks up");
	}
	// In its last 4 s it blinks as the gauge does (on for the second half of
	// each second), hard: low, then back up within 50 ms.
	const bool shown = !invulnerable.on || seconds_left > 4 || game_seconds - std::floor(game_seconds) >= 0.5;
	const float target = shown ? 1.0f : 0.12f;
	invulnerable.blink += (target - invulnerable.blink) * std::min(1.0f, seconds / 0.05f);
}

// The ship's shield seen from outside (build 101, dqvr.h).
float dqvr_ship_shield(void)
{
	const FieldNow now = force_field_now();
	if (now.strength <= 0.002f)
		return 0;
	// Build 104 (playtest: "still barely visible in the exit sequence - maybe
	// make it a lot less transparent"): seen from outside, not dimmed with
	// the cockpit (in the exit sequence it isn't drawn: force_field_now
	// halved it), and a shallower pulse (build 101's dipped to a tenth).
	const float glow = now.strength / (0.5f + 0.5f * cockpit_opacity());
	float s = glow * (0.8f + 0.2f * std::sin(static_cast<float>(std::fmod(invulnerable.time, 3600.0)) * 5.236f));	// its 1.2 s pulse
	if (now.ending > 0)
		s *= invulnerable.on ? 1 - now.ending : (1 - now.ending) * (1 - now.ending);	// coming on, then breaking up
	s *= 1 + 1.3f * std::exp(-now.since_on * 3.5f);	// its flare
	return std::min(s, 2.0f);
}

void dqvr_level_loaded(void)
{
	/* Build 100: a level starts with no cloak and no force field (the game
	 * has just taken them off, init_player_stats_level): what was up as the
	 * last level ended goes at once, without its ending (playtest: the next
	 * level "opened with the invulnerability coming off animation right at
	 * the first moment"). The Testing menu's "until turned off" lines put
	 * theirs back on the first frame in flight. */
	if (invulnerable.on || cloaked_now || cloak_mix > 0)
		session_log("cockpit: a new level: the cloak and force field taken off");
	invulnerable = Invulnerable{};
	cloaked_now = false;
	cloak_mix = 0;
	cloak_gauge_at = {};
	if (!vr.session_running || dqvr_settings()->level_warmup <= 0)
		return;
	warmup = {};
	warmup.active = true;
	warmup.loaded = seconds_now();
	warmup.pending_at_start = dqgl_background_pending();
}

int dqvr_level_warming(void)
{
	return warmup.active && vr.session_running ? 1 : 0;
}

// The drawn cockpit's nose (build 86, dqvr.h).
float dqvr_cockpit_nose(void)
{
	if (look == LOOK_SPLIT_CLEAN || world_only || !settings.hud || !settings.cockpit)
		return 0;
	if (settings.cockpit_model >= 2)
		if (const float nose = cockpit3d::nose_units(); nose > 0)
			return nose;
	return -1;
}

void dqvr_set_world_only(int on)
{
	// The session log notes when the view leaves the ship (the exit
	// sequence outside: from build 110 the view stays the ship's while the
	// camera looks back in the tunnel) and returns.
	if (world_only != (on != 0))
		session_log(on ? "view: the world alone (the exit sequence outside)" : "view: the ship's again");
	world_only = on != 0;
}

void dqvr_eye_world(int eye, const float ship[9], int use_body, float orient[9], float offset[3])
{
	const M3 s = from_floats(ship);
	const M3 &base = (use_body && dqvr_settings()->head_steering && body_valid) ? body : s;
	dqvr_eye_view_t v;
	dqvr_eye_view(eye, &v);
	M3 e;
	e.r = in_parent(base, {v.rvec[0], v.rvec[1], v.rvec[2]});
	e.u = in_parent(base, {v.uvec[0], v.uvec[1], v.uvec[2]});
	e.f = in_parent(base, {v.fvec[0], v.fvec[1], v.fvec[2]});
	const V3 o = in_parent(base, {v.position[0], v.position[1], v.position[2]});
	to_floats(e, orient);
	offset[0] = o.x;
	offset[1] = o.y;
	offset[2] = o.z;
	// The view's orientation this frame, for turning the glow made a frame
	// ago to it (glow_add).
	std::copy(orient, orient + 9, view_rows[eye & 1]);
	view_rows_frame[eye & 1] = frame_serial;
	auto &w = eye_world[eye & 1];
	w.valid = use_body != 0;	// the gunsight belongs to the player's ship
	w.seen = true;
	w.eye = e;
	w.ship = s;
	w.offset = o;
}

// Where sounds are heard from (dqaudio): the head's orientation (the left
// eye's: both turn alike) and the middle between the eyes, as an offset from
// the viewer's place, as last drawn.
int dqvr_head_world(float orient[9], float offset[3])
{
	const auto &l = eye_world[0], &r = eye_world[1];
	if (!l.seen)
		return 0;
	to_floats(l.eye, orient);
	const V3 o = r.seen ? (l.offset + r.offset) * 0.5f : l.offset;
	offset[0] = o.x;
	offset[1] = o.y;
	offset[2] = o.z;
	return 1;
}

void dqvr_head_steering(const float ship[9], float turn, float roll, float frametime, float out[3])
{
	out[0] = out[1] = out[2] = 0;
	if (!dqvr_settings()->head_steering)
	{
		body_valid = false;
		return;
	}
	const M3 s = from_floats(ship);
	if (!body_valid)
	{
		body = s;
		body_valid = true;
		last_error_valid = false;
	}
	// Turn and roll the body with the stick and buttons.
	if (turn != 0)
	{
		const float a = turn * TURN_RATE * frametime;
		body.r = rotate_about(body.r, body.u, a);
		body.f = rotate_about(body.f, body.u, a);
	}
	if (roll != 0)
	{
		// A positive angle about forward lifts the right side: that is a left roll.
		const float a = -roll * ROLL_RATE * frametime;
		body.r = rotate_about(body.r, body.f, a);
		body.u = rotate_about(body.u, body.f, a);
	}
	orthonormalize(body);

	// Point the ship where you are looking, and keep its roll level with
	// your body (not your head, so that tilting your head does not roll it).
	const M3 h = head_orientation();
	const V3 target_f = in_parent(body, h.f);
	const float x = dot(target_f, s.r), y = dot(target_f, s.u), z = dot(target_f, s.f);
	const float yaw = std::atan2(x, z);
	const float pitch = std::atan2(-y, std::sqrt(x * x + z * z));
	const float up_x = dot(body.u, s.r), up_y = dot(body.u, s.u);
	// Looking nearly straight up or down, "level" is undefined: leave roll alone.
	const float roll_error = up_x * up_x + up_y * up_y > 0.1f ? std::atan2(up_x, up_y) : 0.0f;
	out[0] = steer(0, pitch, frametime);
	out[1] = steer(1, yaw, frametime);
	out[2] = -steer(2, roll_error, frametime);
	last_error_valid = true;
}

void dqvr_finish_eye(int eye)
{
	static constexpr GLfloat none[3] = {0, 0, 0};
	dqgl_set_haze(0, none, 0, 0, 0, 1, 1);
	dqgl_set_mark_emissive(0);

	if (ensure_overlay_program())
	{
		const GLboolean depth = glIsEnabled(GL_DEPTH_TEST), blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE);
		GLint src_rgb, dst_rgb, src_a, dst_a, texture;
		glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
		glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
		glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_a);
		glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_a);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);

		if (eye == 0)
			update_curtain();
		// The glow made from this eye a frame ago (glow_make, below).
		glow.added[eye & 1].done = false;
		if (curtain_open > 0 && !probe_no_glow(eye))
			glow_add(eye);
		dqvr_apply_eye_viewport(eye);
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glEnable(GL_BLEND);
		// Premultiplied; what's drawn over the world clears the glow's marks
		// (the alpha) under it, in proportion to its cover: the cockpit, HUD
		// and gunsight don't glow, nor does what they hide (OVERLAY_KEEP_MARKS:
		// the glass, flashes and the opening fade, which leave them).
		glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
		glUseProgram(overlay_program);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindVertexArray(0);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);

		if (look == LOOK_SPLIT_CLEAN || world_only)
			eye_world[eye & 1].valid = false;	// the world alone: no cockpit, HUD or gunsight
		else if (!dqvr_settings()->hud)
			draw_gunsight(eye);
		else if (dqvr_settings()->cockpit)
		{
			// The gunsight is at infinity, so the cockpit is in front of it.
			draw_gunsight(eye);
			draw_cockpit(eye);
		}
		else
		{
			draw_hud_panels(eye);
			draw_gunsight(eye);
		}
		draw_split_line(eye);
		if (!(look == LOOK_SPLIT_CLEAN || world_only))
			draw_float_texts(eye);
		draw_flash(eye);
		draw_curtain();
		if (pointer_in_game_frame)
			draw_menu_over_game(eye);

		glDisableVertexAttribArray(0);
		glDisableVertexAttribArray(1);
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
		if (depth)
			glEnable(GL_DEPTH_TEST);
		if (cull)
			glEnable(GL_CULL_FACE);
		if (!blend)
			glDisable(GL_BLEND);
		glBlendFuncSeparate(src_rgb, dst_rgb, src_a, dst_a);
	}

	// A screenshot: the left eye's view; in the exit sequence's views
	// without the ship (where what differs between the eyes matters), the
	// right eye's too, beside it (-right).
	if (screenshot_requested && eye == 0)
	{
		screenshot_requested = false;
		const std::string base = take_screenshot(eye);
		screenshot_right = world_only && !base.empty() ? base + "-right" : std::string();
	}
	else if (eye == 1 && !screenshot_right.empty())
	{
		take_screenshot(eye, screenshot_right);
		screenshot_right.clear();
	}

	// The depth buffer is not needed after the eye is drawn: saying so lets a
	// tile-based GPU skip writing it (and its samples) back to memory.
	const GLenum depth_attachments[2] = {GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT};	// (build 107: and the stencil)
	glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, depth_attachments);
	// The glow from this eye as drawn, for its next frame. The cockpit's
	// glass (where you look through it, head on) lets through 1 - its tint
	// and adds its colour, lit as the cockpit is, by its tint: both taken
	// back out (cockpit_shell's mode 5).
	const bool glass = dqvr_settings()->hud && dqvr_settings()->cockpit && look != LOOK_SPLIT_CLEAN && !world_only;
	if (curtain_open > 0 && !probe_no_glow(eye))
	{
		const float tint = glass ? dqvr_settings()->glass_tint : 0.0f;
		const auto light = cockpit_light_inside();
		const float milk[3] = {GLASS_COLOUR[0] * light[0] * tint, GLASS_COLOUR[1] * light[1] * tint, GLASS_COLOUR[2] * light[2] * tint};
		glow_make(eye, 1 - tint, milk);
	}
	else
		glow.ready[eye & 1] = false;
	// (Build 104) The view for saved games' pictures: in flight, all of it
	// shown (not a menu over it, the exit sequence or a level's start).
	if (eye == 0 && !pointer_in_game_frame && !world_only && curtain_open >= 1 && look != LOOK_SPLIT && look != LOOK_SPLIT_CLEAN)
		keep_view_thumbnail();
	probe_eye(-1);
}

int dqvr_view_thumbnail(unsigned char *rgb, int width, int height)
{
	if (!view_thumbnail.have || view_thumbnail.context != eglGetCurrentContext() || width <= 0 || height <= 0 ||
		width > VIEW_THUMB_W || height > VIEW_THUMB_H)
		return 0;
	std::vector<unsigned char> rgba(static_cast<size_t>(VIEW_THUMB_W) * VIEW_THUMB_H * 4);
	GLint framebuffer = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, view_thumbnail.framebuffer);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadPixels(0, 0, VIEW_THUMB_W, VIEW_THUMB_H, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
	glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(framebuffer));
	// Each pixel the average of its block (rows from the top).
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			const int sx0 = x * VIEW_THUMB_W / width, sx1 = (x + 1) * VIEW_THUMB_W / width;
			const int sy0 = y * VIEW_THUMB_H / height, sy1 = (y + 1) * VIEW_THUMB_H / height;
			unsigned sum[3] = {0, 0, 0}, n = 0;
			for (int sy = sy0; sy < sy1; ++sy)
				for (int sx = sx0; sx < sx1; ++sx, ++n)
					for (int c = 0; c < 3; ++c)
						sum[c] += rgba[(static_cast<size_t>(VIEW_THUMB_H - 1 - sy) * VIEW_THUMB_W + sx) * 4 + c];
			for (int c = 0; c < 3; ++c)
				rgb[(static_cast<size_t>(y) * width + x) * 3 + c] = static_cast<unsigned char>(n ? sum[c] / n : 0);
		}
	session_log("saved game: its picture from the view in flight (%dx%d)", width, height);
	return 1;
}

// (Build 120; playtest: "check to make sure there are no other glitches like
// that where messages displayed on the windshield would be cut off or
// overlap each other", and that all in-game messages are on the windshield)
// What the game writes over its view (font.cpp's gr_string, between
// dqvr_hud_texts(1) and (0) round the view's text, gamerend.cpp), checked
// against what the cockpit's glass shows of the picture's text
// (glass_cover): a line wholly in the lives' or the score's box, or wholly
// in the band at the top that is laid on the glass and clear of where the
// boxes lie on it, is shown whole; anything else is logged, once a line
// (its digits as #): what, where in the picture, and why.
bool hud_texts_on = false;

/* (Build 120) The screen Rebirth is drawing is the loading box (dqmenu.cpp,
 * descentquest_note_loading): kept up after it (LoadingPanel). */
void dqvr_note_loading_screen(void)
{
	loading_panel.screen_now = true;
}

void dqvr_hud_texts(int on)
{
	hud_texts_on = on != 0;
}

void dqvr_hud_text(const char *text, int x, int y, int w, int h)
{
	if (float_text_unlogged)
	{
		float_text_unlogged = false;	// (build 121) shown in front of you instead
		return;
	}
	if (!hud_texts_on || !text || !*text || !vr.available || !dqvr_settings()->hud || !dqvr_settings()->cockpit || look != LOOK_OURS)
		return;
	const GlassCover &c = glass_cover;
	const char *why = nullptr;
	const auto within = [&](const PixelRect &r) { return x >= r.x0 && y >= r.y0 && x + w <= r.x1 && y + h <= r.y1; };
	const auto touches = [&](const PixelRect &r) { return x < r.x1 && x + w > r.x0 && y < r.y1 && y + h > r.y0; };
	if (!c.valid || !(c.view == hud_view))
		why = "no cockpit is drawn in this view (it changed), so none of its text is shown";
	else if (within(c.lives) || within(c.score))
		return;
	else if (touches(c.lives) || touches(c.score))
		why = "partly in the lives' or the score's box: cut there";
	else if (y + h <= c.view.y || y >= c.band_end)
		why = "below the band laid on the glass (or above the view): not shown";
	else if (y < c.view.y || y + h > c.band_end)
		why = "runs out of the band laid on the glass: cut";
	else if ((x < c.lives_band_x1 && y < c.lives_band_y1) || (x + w > c.score_band_x0 && y < c.score_band_y1))
		why = "on the glass, over the lives' or the score's box";
	if (!why)
		return;
	static std::set<std::string> logged;
	std::string line(text);
	for (char &ch : line)
		if (ch >= '0' && ch <= '9')
			ch = '#';
	if (logged.size() < 40 && logged.insert(line).second)
		session_log("hud: \"%s\" (columns %d to %d, rows %d to %d): %s", line.c_str(), x, x + w, y, y + h, why);
}

int dqvr_hud_begin(int width, int height)
{
	// (Build 103) Drawn with the HUD off too, only not shown: without it,
	// Rebirth's HUD and what came after it (a menu opened in flight) were
	// drawn into the last eye's image at its size, and the menu's panel
	// came up blank (playtest, "HUD panels" off). The same path either way.
	if (!vr.available || !vr.session_running || width <= 0 || height <= 0)
		return 0;
	const EGLContext context = eglGetCurrentContext();
	if (!hud.framebuffer || hud.width != width || hud.height != height || hud.context != context)
	{
		if (hud.framebuffer && hud.context == context)
		{
			glDeleteFramebuffers(1, &hud.framebuffer);
			glDeleteTextures(1, &hud.texture);
		}
		hud = {};
		GLint previous = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
		glGenTextures(1, &hud.texture);
		glBindTexture(GL_TEXTURE_2D, hud.texture);
		int levels = 1;
		while ((std::max(width, height) >> levels) > 0)
			++levels;
		glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, width, height);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
		glGenFramebuffers(1, &hud.framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, hud.framebuffer);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hud.texture, 0);
		const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			LOGE("dqvr: HUD framebuffer incomplete: 0x%x", status);
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			return 0;
		}
		hud.width = width;
		hud.height = height;
		hud.context = context;
		LOGI("dqvr: HUD %dx%d", width, height);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, hud.framebuffer);
	dqgl_set_viewport_scale(1, 0, 0);
	dqgl_set_flat_target(0);
	perf_stage(STAGE_HUD);
	glViewport(0, 0, width, height);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	hud.drawing = true;
	float_text_drawing = {};
	return 1;
}

/* (Build 121) A line the game is writing over its view, to be shown floating
 * in front of you (draw_float_texts). */
int dqvr_float_text(int slot, int x, int y, int w, int h)
{
	if (!hud.drawing || slot < 0 || slot >= static_cast<int>(float_text_drawing.size()) || w <= 0 || h <= 0)
		return 0;
	float_text_drawing[static_cast<size_t>(slot)] = {true, x, y, w, h};
	float_text_unlogged = true;
	return 1;
}

void dqvr_hud_end(void)
{
	if (!hud.drawing)
		return;
	hud.drawing = false;
	float_text_shown = float_text_drawing;
	float_text_at = seconds_now();
	++hud_view_frames;
	// The first frames after a change can hold leftovers of other screens:
	// wait for the picture to settle.
	if (cockpit_need_pixels && dqvr_settings()->cockpit && hud_view_frames >= COCKPIT_SETTLE_FRAMES)
	{
		// Read the picture back once, to work out the 3D cockpit's layout
		// (rows from the top).
		const size_t row = static_cast<size_t>(hud.width) * 4;
		std::vector<unsigned char> bottom_up(row * hud.height);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		glPixelStorei(GL_PACK_ALIGNMENT, 4);
		glReadPixels(0, 0, hud.width, hud.height, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());
		cockpit_pixels.resize(bottom_up.size());
		for (int y = 0; y < hud.height; ++y)
			std::memcpy(&cockpit_pixels[y * row], &bottom_up[(hud.height - 1 - y) * row], row);
		cockpit_pixels_width = hud.width;
		cockpit_pixels_height = hud.height;
		cockpit_pixels_view = hud_view;
		cockpit_need_pixels = false;
	}
	GLint previous = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
	glBindTexture(GL_TEXTURE_2D, hud.texture);
	glGenerateMipmap(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
	bind_screen();
	perf_stage(STAGE_OTHER);
	hud.ready = true;
}

void dqvr_haze_glow(int on)
{
	dqgl_set_haze_glow(on);
}

void dqvr_set_hud_view(int x, int y, int w, int h, float aspect, float zoom)
{
	if (x != hud_view.x || y != hud_view.y || w != hud_view.w || h != hud_view.h || aspect != hud_view.aspect || zoom != hud_view.zoom)
		hud_view_frames = 0;
	hud_view.x = x;
	hud_view.y = y;
	hud_view.w = w;
	hud_view.h = h;
	hud_view.aspect = aspect;
	hud_view.zoom = zoom;
}

void dqvr_set_flash(float r, float g, float b)
{
	flash = {r, g, b};
}

void dqvr_set_ship_textures(int count, const unsigned *names)
{
	cockpit3d::ship_texture_count = std::clamp(count, 0, static_cast<int>(cockpit3d::ship_textures.size()));
	for (int i = 0; i < cockpit3d::ship_texture_count; ++i)
		cockpit3d::ship_textures[static_cast<size_t>(i)] = names[i];
}

void dqvr_set_cockpit_ambient(int count, const float *samples)
{
	cabin_light::cockpit_ambient_samples.assign(samples, samples + static_cast<size_t>(std::clamp(count, 0, 6)) * 6);
}

void dqvr_set_cockpit_light(float r, float g, float b)
{
	cockpit_light = {r, g, b};
	for (int c = 0; c < 3; ++c)
		cockpit_light_average[c] += (cockpit_light[c] - cockpit_light_average[c]) * 0.01f;	// about a second
	perf.light_sum[0] += r;
	perf.light_sum[1] += g;
	perf.light_sum[2] += b;
	++perf.light_samples;
}

int dqvr_perf_summary(char *out, int size)
{
	if (!perf.summary_ready || !out || size <= 0)
		return 0;
	perf.summary_ready = false;
	snprintf(out, static_cast<size_t>(size), "%s", perf.summary);
	return 1;
}

void dqvr_set_gunsight(int primary_ready, int secondary_ready, int locked)
{
	gunsight_primary = primary_ready != 0;
	gunsight_secondary = secondary_ready != 0;
	gunsight_locked = locked != 0;
}

void dqvr_set_missile_side(int side)
{
	gunsight_missile_side = side < 0 ? -1 : side > 0 ? 1 : 0;
}

void dqvr_haptic(int hand, float amplitude, float seconds)
{
	dqvr_haptic_for(hand, amplitude, seconds, "menus and buttons");
}

void dqvr_haptic_for(int hand, float amplitude, float seconds, const char *why)
{
	if (!vr.actions_ready || !vr.session_running || !dqvr_settings()->haptics || amplitude <= 0 || seconds <= 0)
		return;
	count_haptic(why ? why : "other", seconds);
	XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
	vibration.amplitude = std::min(amplitude, 1.0f);
	vibration.duration = static_cast<XrDuration>(seconds * 1e9f);
	vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
	for (int h = DQVR_HAND_LEFT; h <= DQVR_HAND_RIGHT; ++h)
		if (hand == DQVR_HAND_BOTH || hand == h)
		{
			XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
			info.action = vr.actions[h == DQVR_HAND_LEFT ? HAPTIC_LEFT : HAPTIC_RIGHT];
			pxrApplyHapticFeedback(vr.session, &info, reinterpret_cast<const XrHapticBaseHeader *>(&vibration));
		}
}

int dqvr_body_frame(float b[9])
{
	if (!body_valid)
		return 0;
	to_floats(body, b);
	return 1;
}

void dqvr_reset_body(void)
{
	body_valid = false;
}

}

// --- Menus in VR: the pointer, keys and keyboard for Rebirth (build 72) ------

extern "C" {

int dqvr_pointer(struct dqvr_pointer_t *out)
{
	*out = {};
	if (!vr.available || !pointer.shown)
		return 0;
	out->on = pointer.on;
	out->x = pointer.x;
	out->y = pointer.y;
	out->down = pointer.down;
	return 1;
}

void dqvr_log(const char *line)
{
	session_log("%s", line);
}

void dqvr_set_screen_passive(int passive)
{
	screen_passive = passive != 0;
}

int dqvr_next_key(void)
{
	if (pending_keys.empty())
		return 0;
	const int key = pending_keys.front();
	pending_keys.pop_front();
	return key;
}

int dqvr_keyboard_begin(void)
{
	if (!vr.available || !vr.session_running || screen_target.context != eglGetCurrentContext())
		return 0;
	GLint bound = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
	if (static_cast<GLuint>(bound) != screen_target.framebuffer)
		return 0;
	// Rebirth's coordinates 0..DQVR_KEYBOARD_HEIGHT from the top land in the
	// texture's top rows (above the screen's): the viewport is the screen's,
	// moved up by the keyboard's height; the scissor keeps the screen's rows.
	glViewport(0, KEYBOARD_IMAGE_H, SCREEN_IMAGE_W, SCREEN_IMAGE_H);
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, SCREEN_IMAGE_H, SCREEN_IMAGE_W, KEYBOARD_IMAGE_H);
	dqgl_set_viewport_scale(SCREEN_SCALE, 0, KEYBOARD_IMAGE_H);
	keyboard_drawn = true;
	return 1;
}

int dqvr_hint_begin(void)
{
	if (!vr.available || !vr.session_running || eyes_drawn || screen_target.context != eglGetCurrentContext())
		return 0;
	GLint bound = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
	if (static_cast<GLuint>(bound) != screen_target.framebuffer)
		return 0;
	// As the keyboard (dqvr_keyboard_begin), its top rows only, cleared.
	glViewport(0, KEYBOARD_IMAGE_H, SCREEN_IMAGE_W, SCREEN_IMAGE_H);
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, SCREEN_TEXTURE_H - HINT_IMAGE_H, SCREEN_IMAGE_W, HINT_IMAGE_H);
	GLfloat clear[4];
	glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glClearColor(clear[0], clear[1], clear[2], clear[3]);
	dqgl_set_viewport_scale(SCREEN_SCALE, 0, KEYBOARD_IMAGE_H);
	hint_drawn = true;
	return 1;
}

void dqvr_hint_end(void)
{
	dqvr_keyboard_end();
}

void dqvr_keyboard_end(void)
{
	glDisable(GL_SCISSOR_TEST);
	glViewport(0, 0, SCREEN_IMAGE_W, SCREEN_IMAGE_H);
	dqgl_set_viewport_scale(SCREEN_SCALE, 0, 0);
}

void dqvr_pointer_tick(void)
{
	dqvr_haptic(pointer.hand ? DQVR_HAND_RIGHT : DQVR_HAND_LEFT, 0.2f, 0.015f);
}

static float text_gain = 1;
void dqvr_set_text_gain(float gain)
{
	text_gain = std::clamp(gain, 0.0f, 4.0f);
}
float dqvr_text_gain(void)
{
	return text_gain;
}

void dqvr_set_flat_art(int mode)
{
	dqgl_set_flat_art(mode);
}

struct dqvr_settings_t *dqvr_settings_for_edit(void)
{
	dqvr_settings();
	return &settings;
}

const struct dqvr_settings_t *dqvr_settings_defaults(void)
{
	return &device_defaults();	// (build 125: the headset's)
}

const struct dqvr_settings_t *dqvr_settings_at_start(void)
{
	dqvr_settings();
	return &settings_at_start;
}

void dqvr_settings_changed(void)
{
	dqvr_settings();
	// Read as they are drawn, except these, which dqgl keeps.
	dqgl_set_bump(settings.bump, settings.shine);
	dqgl_set_corner_strength(settings.corners);
	update_classic_settings();
}

void dqvr_settings_save(void)
{
	dqvr_settings();
	save_settings();
	session_log("settings: saved (the Graphics page)");
}

void dqvr_end_now(const char *why)
{
	LOGI("dqvr: Android ending the app %s: ended now", why);
	session_log("exiting: Android ending the app %s: ended now", why);
	launch_note("closed: the process ended (%d), %s", static_cast<int>(getpid()), why);
	// The session log's writer (its own thread) a moment for its last lines.
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	_exit(0);
}

void dqvr_set_menu_over_game(int on)
{
	if (menu_over_game == (on != 0))
		return;
	menu_over_game = on != 0;
	session_log("menus: %s", on ? "the Graphics page over the game's view" : "the panel alone again");
}

int dqvr_menu_over_game(void)
{
	return menu_over_game && vr.available && vr.session_running;
}

void dqvr_clear_screen(void)
{
	GLint bound = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
	if (!screen_target.framebuffer || static_cast<GLuint>(bound) != screen_target.framebuffer)
		return;
	GLfloat clear[4];
	glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
	const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glClearColor(clear[0], clear[1], clear[2], clear[3]);
	if (scissor)
		glEnable(GL_SCISSOR_TEST);
}

int dqvr_automap_begin(const struct dqvr_automap_view_t *view, float head[3])
{
	automap_frame.begun = false;
	if (!vr.available || !vr.session_running || eglGetCurrentContext() == EGL_NO_CONTEXT || !view)
		return 0;
	automap_saved.save();
	presenting_screen = true;	// no probe starting under the automap
	const bool begun = dqvr_begin_frame();
	presenting_screen = false;
	if (!begun)
	{
		automap_saved.restore();
		return 0;
	}
	auto &F = automap_frame;
	F.begun = true;
	F.view = *view;
	F.scale = AUTOMAP_ANCHOR.z / std::max(view->distance, 1.0f);
	F.model = automap_model(F.view, F.scale);
	// Your head: between your eyes, back in the world.
	dqvr_eye_view_t l, r;
	dqvr_eye_view(0, &l);
	dqvr_eye_view(1, &r);
	const V3 mid{(l.position[0] + r.position[0]) / 2, (l.position[1] + r.position[1]) / 2, (l.position[2] + r.position[2]) / 2};
	const V3 off = automap_to_world(F.view, (mid + AUTOMAP_ANCHOR * -1) * (1 / F.scale));
	head[0] = view->target[0] + off.x;
	head[1] = view->target[1] + off.y;
	head[2] = view->target[2] + off.z;
	F.head_right = normalize(automap_to_world(F.view, {l.rvec[0], l.rvec[1], l.rvec[2]}));
	F.head_up = normalize(automap_to_world(F.view, {l.uvec[0], l.uvec[1], l.uvec[2]}));
	return 1;
}

void dqvr_automap_draw(const struct dqvr_automap_line_t *lines, int line_count, const struct dqvr_automap_disc_t *discs, int disc_count)
{
	auto &F = automap_frame;
	if (!F.begun)
		return;
	F.begun = false;
	const bool overlay = ensure_overlay_program();
	const bool programs = overlay && ensure_automap_program();
	const bool picture = screen_target.context == eglGetCurrentContext() && screen_target.texture;
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glActiveTexture(GL_TEXTURE0);
	if (picture)
	{
		glBindTexture(GL_TEXTURE_2D, screen_target.texture);
		glGenerateMipmap(GL_TEXTURE_2D);
	}
	if (programs && line_count > 0)
	{
		glBindBuffer(GL_ARRAY_BUFFER, automap_buffer);
		glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(line_count * sizeof(*lines)), lines, GL_STREAM_DRAW);
	}
	const float v_screen = static_cast<float>(SCREEN_IMAGE_H) / SCREEN_TEXTURE_H;
	for (int eye = 0; eye < 2; ++eye)
	{
		dqvr_bind_eye(eye);
		dqgl_set_mark_emissive(0);
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glDisable(GL_SCISSOR_TEST);
		glClearColor(0, 0, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		if (!programs)
			continue;
		const Mat4 clip = seat_to_clip(eye);
		const Mat4 mvp = mul(clip, F.model);
		// The frame, title and help, far behind.
		glUseProgram(overlay_program);
		glBindVertexArray(0);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glUniform1i(u_overlay_tex, 0);
		glDisable(GL_BLEND);
		if (picture)
		{
			glBindTexture(GL_TEXTURE_2D, screen_target.texture);
			draw_overlay(GL_TRIANGLE_STRIP, panel_vertices(automap_screen_place(), 0, v_screen), 3, clip,
				AUTOMAP_BACKDROP_BRIGHTNESS, AUTOMAP_BACKDROP_BRIGHTNESS, AUTOMAP_BACKDROP_BRIGHTNESS, 1);
		}
		// The map.
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		if (line_count > 0)
		{
			const auto &target = vr.eyes[eye & 1];
			glUseProgram(automap_program);
			glBindVertexArray(automap_vao);
			glUniformMatrix4fv(u_automap_mvp, 1, GL_FALSE, mvp.data());
			glUniform2f(u_automap_half, target.width * 0.5f, target.height * 0.5f);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, line_count);
			glBindVertexArray(0);
			glUseProgram(overlay_program);
		}
		for (int i = 0; i < disc_count; ++i)
		{
			const auto &d = discs[i];
			const V3 c{d.centre[0], d.centre[1], d.centre[2]};
			const V3 rr = F.head_right * d.radius, uu = F.head_up * d.radius;
			const V3 p0 = c + rr * -1 + uu * -1, p1 = c + rr + uu * -1, p2 = c + rr * -1 + uu, p3 = c + rr + uu;
			const std::vector<GLfloat> quad{p0.x, p0.y, p0.z, 0, 0, p1.x, p1.y, p1.z, 1, 0, p2.x, p2.y, p2.z, 0, 1, p3.x, p3.y, p3.z, 1, 1};
			draw_overlay(GL_TRIANGLE_STRIP, quad, 6, mvp, d.rgb[0], d.rgb[1], d.rgb[2], 1);
		}
		glDisableVertexAttribArray(0);
		glDisableVertexAttribArray(1);
		if (screenshot_requested && eye == 0)
		{
			screenshot_requested = false;
			take_screenshot(eye);
		}
	}
	dqvr_end_frame();	// binds the screen's framebuffer again
	automap_saved.restore();
}

void dqvr_set_test_all_weapons(int on)
{
	dqvr_settings();
	if (settings.test_all_weapons == (on != 0))
		return;
	settings.test_all_weapons = on != 0;	/* (not in the ini; from build 127 the pilot's: dqvr_set_dev_toggles) */
	session_log("testing: every weapon on new ships %s", on ? "on" : "off");
}

void dqvr_set_test_any_level(int on)
{
	dqvr_settings();
	if (settings.test_any_level == (on != 0))
		return;
	settings.test_any_level = on != 0;	/* (not in the ini; from build 127 the pilot's) */
	session_log("testing: every level in New Game %s", on ? "on" : "off");
}

int dqvr_dev_mode(void)
{
	dqvr_settings();
	return settings.dev_mode;
}

void dqvr_set_dev_mode(int on)
{
	dqvr_settings();
	if (settings.dev_mode == (on != 0))
		return;
	settings.dev_mode = on != 0;	/* (build 121: the pilot's, kept in the pilot's file by playsave.cpp) */
	session_log("dev mode %s", on ? "on (the pilot's)" : "off");
	if (!on)
	{
		// What it turned on goes off with it.
		if (settings.test_all_weapons)
			dqvr_set_test_all_weapons(0);
		dqvr_set_test_any_level(0);
		if (dqvr_test_cloak())
			dqvr_set_test_cloak(0);
		if (dqvr_test_invulnerable())
			dqvr_set_test_invulnerable(0);
		dqvr_set_test_all_keys(0);
		dqvr_set_split_view(0);
	}
}

int dqvr_split_view(void)
{
	return split_look();
}

void dqvr_set_split_view(int on)
{
	dqvr_settings();
	if (split_look() == (on != 0))
		return;
	update_classic_settings();
	look = on ? LOOK_SPLIT : settings.original_look ? LOOK_ORIGINAL : LOOK_OURS;
	classic = look == LOOK_ORIGINAL;
	split_half = 0;
	dqgl_set_classic(classic);
	session_log("look: %s", on ? "split: Remastered left, original right (dev mode)" : settings.original_look ? "Descent's own" : "enhanced");
}

/* The title screen's version (build 113; playtest: the red line under the
 * menu said Rebirth's). A release build sets DQ_RELEASE_VERSION ("1.0");
 * until then each test build shows its CI run's number. */
const char *dqvr_version_text(void)
{
#ifdef DQ_RELEASE_VERSION
	return "DXX-Reality v" DQ_RELEASE_VERSION;
#else
	static char text[48];
	if (!text[0])
		std::snprintf(text, sizeof(text), "DXX-Reality Test Build %d", DQ_BUILD_NUMBER);
	return text;
#endif
}

void dqvr_set_weapon_boxes(int layout)
{
	static const char *const names[] = {"original", "mirrored", "mirrored", "flipped"};
	dqvr_settings();
	settings.weapon_boxes = std::clamp(layout, 0, 3) == 2 ? 1 : std::clamp(layout, 0, 3);	// (no "mirrored 2" from build 108)
	/* (Build 124) Gameplay saves through here (weapon screens, leveling
	 * strength, turning speed): the Original look's copy of the settings
	 * takes them too, or in that look they waited for the next start. */
	update_classic_settings();
	save_settings();
	session_log("settings: weapon screens %s", names[settings.weapon_boxes]);
}

// The Testing menu's cloak and invulnerability (build 95). From build 127
// the pilot's, with dev mode (dqvr_set_dev_toggles).
static bool test_cloak = false, test_invulnerable = false;
static bool test_all_keys = false;	// (build 129) "Grant all keycards"

int dqvr_test_all_keys(void)
{
	return test_all_keys;
}

void dqvr_set_test_all_keys(int on)
{
	if (test_all_keys != (on != 0))
		session_log("testing: every access card %s", on ? "on" : "off");
	test_all_keys = on != 0;
}

int dqvr_test_cloak(void)
{
	return test_cloak;
}

int dqvr_test_invulnerable(void)
{
	return test_invulnerable;
}

void dqvr_set_test_cloak(int on)
{
	if (test_cloak != (on != 0))
		session_log("testing: cloak %s", on ? "on" : "off");
	test_cloak = on != 0;
}

static int test_powers_asked = 0;	// (build 98: the "for 30 s" lines, until taken)

void dqvr_request_test_power(int which)
{
	test_powers_asked |= which;
	session_log("testing: %s for 30 s asked for", which & DQVR_TEST_CLOAK ? "cloak" : "invulnerable");
}

int dqvr_take_test_powers(void)
{
	const int asked = test_powers_asked;
	test_powers_asked = 0;
	return asked;
}

void dqvr_set_test_invulnerable(int on)
{
	if (test_invulnerable != (on != 0))
		session_log("testing: invulnerable %s", on ? "on" : "off");
	test_invulnerable = on != 0;
}

int dqvr_dev_toggles(void)
{
	dqvr_settings();
	return (settings.test_all_weapons ? DQVR_DEV_ALL_WEAPONS : 0) | (settings.test_any_level ? DQVR_DEV_ANY_LEVEL : 0) |
		(test_cloak ? DQVR_DEV_CLOAK : 0) | (test_invulnerable ? DQVR_DEV_INVULNERABLE : 0) |
		(split_look() ? DQVR_DEV_SPLIT_VIEW : 0) | (test_all_keys ? DQVR_DEV_ALL_KEYS : 0);
}

void dqvr_set_dev_toggles(int toggles)
{
	dqvr_settings();
	if (!settings.dev_mode)
		toggles = 0;	// (only with dev mode on)
	dqvr_set_test_all_weapons(toggles & DQVR_DEV_ALL_WEAPONS);
	dqvr_set_test_any_level(toggles & DQVR_DEV_ANY_LEVEL);
	dqvr_set_test_cloak(toggles & DQVR_DEV_CLOAK);
	dqvr_set_test_invulnerable(toggles & DQVR_DEV_INVULNERABLE);
	dqvr_set_split_view(toggles & DQVR_DEV_SPLIT_VIEW);
	dqvr_set_test_all_keys(toggles & DQVR_DEV_ALL_KEYS);
}

void dqvr_request_probe(void)
{
	probe_requested = true;
	session_log("probe: asked for (the Testing menu); it starts when the game's view is back");
}

}
