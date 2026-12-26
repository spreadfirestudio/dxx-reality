#include <VrApi.h>
#include <VrApi_Helpers.h>
#include <VrApi_Input.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#define GO_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "DXX-Go", __VA_ARGS__)
#define GO_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "DXX-Go", __VA_ARGS__)

namespace
{
struct GoAction
{
	XrActionType type = XR_ACTION_TYPE_BOOLEAN_INPUT;
	std::string name;
	std::string binding;
};

struct GoSpace
{
	XrAction action = XR_NULL_HANDLE;
	XrPosef pose{};

	GoSpace()
	{
		pose.orientation.w = 1;
	}
};

struct GoSwapchain
{
	ovrTextureSwapChain *chain = nullptr;
	int length = 0;
	int next = 0;
	int acquired = 0;
	uint32_t width = 0;
	uint32_t height = 0;

	~GoSwapchain()
	{
		if (chain)
			vrapi_DestroyTextureSwapChain(chain);
	}
};

struct GoFoveationProfile
{
	int level = 0;
};

struct InputSnapshot
{
	bool present = false;
	bool trigger = false;
	bool click = false;
	bool back = false;
	bool touch = false;
	float x = 0;
	float y = 0;
};

struct GoState
{
	JavaVM *vm = nullptr;
	jobject activity = nullptr;
	ovrJava java{};
	bool initialised = false;
	ovrMobile *mobile = nullptr;
	ANativeWindow *window = nullptr;
	EGLDisplay display = EGL_NO_DISPLAY;
	EGLContext context = EGL_NO_CONTEXT;
	bool sessionCreated = false;
	std::atomic_bool foreground{true};
	long long frame = 0;
	float refreshRate = 60.0f;
	bool focused = true;
	int recenterCount = -1;
	ovrTracking2 tracking{};
	std::deque<XrEventDataBuffer> events;
	std::vector<std::string> paths{""};
	std::unordered_map<std::string, XrPath> pathIds;
	ovrDeviceID controller = 0;
	ovrInputTrackedRemoteCapabilities capabilities{};
	InputSnapshot current, previous;
	double hapticUntil = 0;
	float hapticAmplitude = 0;
};

GoState go;
XrInstance instanceHandle = static_cast<XrInstance>(1);
XrSystemId systemId = 1;
XrSession sessionHandle = static_cast<XrSession>(1);
XrSpace localSpace = static_cast<XrSpace>(1);

void goWindowFocusChanged(JNIEnv *, jclass, jboolean hasFocus);
ANativeWindow *currentNativeWindow();
bool enterVrSession();
void leaveVrSession();

constexpr double NANOS = 1000000000.0;

double monotonicSeconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec + now.tv_nsec * 1e-9;
}

JNIEnv *environment()
{
	JNIEnv *env = nullptr;
	if (!go.vm)
		return nullptr;
	if (go.vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_OK && env)
	{
		go.java.Env = env;
		return env;
	}
	if (go.vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
		return nullptr;
	go.java.Env = env;
	return env;
}

template<typename T, typename H>
T *object(H handle)
{
	return reinterpret_cast<T *>(handle);
}

XrResult capacityCount(uint32_t input, uint32_t *output, uint32_t actual)
{
	if (!output)
		return XR_ERROR_VALIDATION_FAILURE;
	*output = actual;
	return input != 0 && input < actual ? XR_ERROR_SIZE_INSUFFICIENT : XR_SUCCESS;
}

void pushEvent(const XrEventDataBuffer &buffer)
{
	go.events.push_back(buffer);
}

void pushState(XrSessionState state)
{
	XrEventDataBuffer buffer{};
	buffer.type = XR_TYPE_EVENT_DATA_BUFFER;
	auto changed = reinterpret_cast<XrEventDataSessionStateChanged *>(&buffer);
	changed->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
	changed->session = sessionHandle;
	changed->state = state;
	changed->time = static_cast<XrTime>(monotonicSeconds() * NANOS);
	pushEvent(buffer);
}

XrPath pathId(const char *text)
{
	if (!text || !*text)
		return XR_NULL_PATH;
	auto found = go.pathIds.find(text);
	if (found != go.pathIds.end())
		return found->second;
	go.paths.emplace_back(text);
	const XrPath id = go.paths.size() - 1;
	go.pathIds.emplace(go.paths.back(), id);
	return id;
}

const char *pathText(XrPath path)
{
	return path < go.paths.size() ? go.paths[path].c_str() : "";
}

void findController()
{
	if (!go.mobile)
		return;
	for (uint32_t i = 0;; ++i)
	{
		ovrInputCapabilityHeader header{};
		if (vrapi_EnumerateInputDevices(go.mobile, i, &header) < 0)
			break;
		if (header.Type != ovrControllerType_TrackedRemote)
			continue;
		ovrInputTrackedRemoteCapabilities caps{};
		caps.Header = header;
		if (vrapi_GetInputDeviceCapabilities(go.mobile, &caps.Header) >= 0)
		{
			go.controller = header.DeviceID;
			go.capabilities = caps;
			GO_LOGI("Go controller %u connected", go.controller);
			return;
		}
	}
	go.controller = 0;
	go.capabilities = {};
}

InputSnapshot readController()
{
	InputSnapshot input;
	if (!go.mobile || !go.controller)
		findController();
	if (!go.mobile || !go.controller)
		return input;
	ovrInputStateTrackedRemote state{};
	state.Header.ControllerType = ovrControllerType_TrackedRemote;
	if (vrapi_GetCurrentInputState(go.mobile, go.controller, &state.Header) < 0)
	{
		go.controller = 0;
		return input;
	}
	input.present = true;
	input.trigger = state.Buttons & (ovrButton_A | ovrButton_Trigger);
	input.click = state.Buttons & ovrButton_Enter;
	input.back = state.Buttons & ovrButton_Back;
	input.touch = state.TrackpadStatus != 0;
	if (input.touch)
	{
		const float mx = std::max<uint16_t>(go.capabilities.TrackpadMaxX, 1);
		const float my = std::max<uint16_t>(go.capabilities.TrackpadMaxY, 1);
		input.x = std::clamp(state.TrackpadPosition.x / mx * 2.0f - 1.0f, -1.0f, 1.0f);
		input.y = std::clamp(1.0f - state.TrackpadPosition.y / my * 2.0f, -1.0f, 1.0f);
	}
	return input;
}

bool rightAction(const GoAction &action)
{
	return action.binding.find("/user/hand/left/") == std::string::npos;
}

XrVector2f stickValue(const GoAction &action, const InputSnapshot &in)
{
	if (!in.touch)
		return {0, 0};
	const bool left = !rightAction(action);
	if (in.click)
		return left ? XrVector2f{in.x, 0} : XrVector2f{0, in.y};
	return left ? XrVector2f{0, in.y} : XrVector2f{in.x, 0};
}

float floatValue(const GoAction &action, const InputSnapshot &input)
{
	if (action.binding.find("/input/trigger/") != std::string::npos)
		return input.trigger && (rightAction(action) ? !input.click : input.click) ? 1.0f : 0.0f;
	return 0;
}

bool boolValue(const GoAction &action)
{
	return action.name == "menu" ? go.current.back : false;
}

XrResult unavailableIfNoSession()
{
	return go.mobile ? XR_SUCCESS : XR_ERROR_SESSION_NOT_RUNNING;
}

void goWindowFocusChanged(JNIEnv *, jclass, jboolean hasFocus)
{
	go.foreground = hasFocus == JNI_TRUE;
}

XRAPI_ATTR XrResult XRAPI_CALL goInitializeLoader(const XrLoaderInitInfoBaseHeaderKHR *base)
{
	if (!base || base->type != XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR)
		return XR_ERROR_VALIDATION_FAILURE;
	const auto *info = reinterpret_cast<const XrLoaderInitInfoAndroidKHR *>(base);
	go.vm = static_cast<JavaVM *>(info->applicationVM);
	go.java.Vm = go.vm;
	go.java.ActivityObject = static_cast<jobject>(info->applicationContext);
	go.java.Env = environment();
	JNIEnv *env = go.java.Env;
	if (!env)
		return XR_ERROR_RUNTIME_FAILURE;
	jclass activityClass = env->FindClass("io/github/spreadfirestudio/dxxreality/DescentActivity");
	if (activityClass)
	{
		const JNINativeMethod method{"nativeGoWindowFocusChanged", "(Z)V", reinterpret_cast<void *>(&goWindowFocusChanged)};
		env->RegisterNatives(activityClass, &method, 1);
		env->DeleteLocalRef(activityClass);
	}
	if (env->ExceptionCheck())
	{
		env->ExceptionClear();
		return XR_ERROR_RUNTIME_FAILURE;
	}
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goEnumerateExtensions(const char *, uint32_t input, uint32_t *output, XrExtensionProperties *properties)
{
	static const char *const names[] = {
		XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
		XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
		XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,
		XR_FB_FOVEATION_EXTENSION_NAME,
		XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME,
		XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME,
	};
	const uint32_t count = std::size(names);
	const XrResult result = capacityCount(input, output, count);
	if (!properties || input == 0)
		return result;
	const uint32_t copied = std::min(input, count);
	for (uint32_t i = 0; i < copied; ++i)
	{
		properties[i].extensionVersion = 1;
		std::strncpy(properties[i].extensionName, names[i], XR_MAX_EXTENSION_NAME_SIZE - 1);
		properties[i].extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = 0;
	}
	return result;
}

XRAPI_ATTR XrResult XRAPI_CALL goCreateInstance(const XrInstanceCreateInfo *info, XrInstance *instance)
{
	if (!info || !instance || !go.vm)
		return XR_ERROR_VALIDATION_FAILURE;
	JNIEnv *env = environment();
	if (!env)
		return XR_ERROR_RUNTIME_FAILURE;
	const auto *android = info->next;
	while (android && static_cast<const XrBaseInStructure *>(android)->type != XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR)
		android = static_cast<const XrBaseInStructure *>(android)->next;
	if (android)
	{
		const auto *platform = reinterpret_cast<const XrInstanceCreateInfoAndroidKHR *>(android);
		if (platform->applicationVM)
			go.vm = static_cast<JavaVM *>(platform->applicationVM);
		if (platform->applicationActivity)
			go.java.ActivityObject = static_cast<jobject>(platform->applicationActivity);
	}
	if (go.activity)
		env->DeleteGlobalRef(go.activity);
	go.activity = env->NewGlobalRef(go.java.ActivityObject);
	go.java.ActivityObject = go.activity;
	go.java.Vm = go.vm;
	go.java.Env = env;
	const ovrInitParms parms = vrapi_DefaultInitParms(&go.java);
	if (vrapi_Initialize(&parms) != VRAPI_INITIALIZE_SUCCESS)
	{
		GO_LOGE("vrapi_Initialize failed");
		return XR_ERROR_RUNTIME_FAILURE;
	}
	go.initialised = true;
	*instance = instanceHandle;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goDestroyInstance(XrInstance)
{
	if (go.mobile)
	{
		vrapi_LeaveVrMode(go.mobile);
		go.mobile = nullptr;
	}
	if (go.window)
	{
		ANativeWindow_release(go.window);
		go.window = nullptr;
	}
	if (go.initialised)
		vrapi_Shutdown();
	go.initialised = false;
	if (go.vm && go.activity)
	{
		JNIEnv *env = environment();
		if (env)
			env->DeleteGlobalRef(go.activity);
	}
	go.activity = nullptr;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goInstanceProperties(XrInstance, XrInstanceProperties *properties)
{
	if (!properties)
		return XR_ERROR_VALIDATION_FAILURE;
	properties->runtimeVersion = XR_MAKE_VERSION(VRAPI_MAJOR_VERSION, VRAPI_MINOR_VERSION, VRAPI_PATCH_VERSION);
	std::strncpy(properties->runtimeName, "Oculus Go VrApi", XR_MAX_RUNTIME_NAME_SIZE - 1);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goGetSystem(XrInstance, const XrSystemGetInfo *info, XrSystemId *system)
{
	if (!info || !system || info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
		return XR_ERROR_FORM_FACTOR_UNSUPPORTED;
	*system = systemId;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goSystemProperties(XrInstance, XrSystemId, XrSystemProperties *properties)
{
	if (!properties)
		return XR_ERROR_VALIDATION_FAILURE;
	properties->systemId = systemId;
	properties->vendorId = 0x2833;
	std::strncpy(properties->systemName, "Oculus Go", XR_MAX_SYSTEM_NAME_SIZE - 1);
	properties->graphicsProperties.maxSwapchainImageWidth = 4096;
	properties->graphicsProperties.maxSwapchainImageHeight = 4096;
	properties->graphicsProperties.maxLayerCount = ovrMaxLayerCount;
	properties->trackingProperties.orientationTracking = XR_TRUE;
	properties->trackingProperties.positionTracking = XR_FALSE;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goViewConfigurations(XrInstance, XrSystemId, XrViewConfigurationType type,
	uint32_t input, uint32_t *output, XrViewConfigurationView *views)
{
	if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
		return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
	const XrResult result = capacityCount(input, output, 2);
	if (!views || input == 0)
		return result;
	const uint32_t width = std::max(64, vrapi_GetSystemPropertyInt(&go.java, VRAPI_SYS_PROP_SUGGESTED_EYE_TEXTURE_WIDTH));
	const uint32_t height = std::max(64, vrapi_GetSystemPropertyInt(&go.java, VRAPI_SYS_PROP_SUGGESTED_EYE_TEXTURE_HEIGHT));
	for (uint32_t i = 0; i < std::min(input, 2u); ++i)
	{
		views[i].recommendedImageRectWidth = width;
		views[i].recommendedImageRectHeight = height;
		views[i].maxImageRectWidth = 4096;
		views[i].maxImageRectHeight = 4096;
		views[i].recommendedSwapchainSampleCount = 1;
		views[i].maxSwapchainSampleCount = 1;
	}
	return result;
}

XRAPI_ATTR XrResult XRAPI_CALL goGraphicsRequirements(XrInstance, XrSystemId, XrGraphicsRequirementsOpenGLESKHR *requirements)
{
	if (!requirements)
		return XR_ERROR_VALIDATION_FAILURE;
	requirements->minApiVersionSupported = XR_MAKE_VERSION(3, 0, 0);
	requirements->maxApiVersionSupported = XR_MAKE_VERSION(3, 2, 0);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goCreateSession(XrInstance, const XrSessionCreateInfo *info, XrSession *session)
{
	if (!info || !session || go.sessionCreated)
		return XR_ERROR_VALIDATION_FAILURE;
	const auto *next = info->next;
	while (next && static_cast<const XrBaseInStructure *>(next)->type != XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR)
		next = static_cast<const XrBaseInStructure *>(next)->next;
	if (!next)
		return XR_ERROR_GRAPHICS_DEVICE_INVALID;
	const auto *binding = reinterpret_cast<const XrGraphicsBindingOpenGLESAndroidKHR *>(next);
	go.display = binding->display;
	go.context = binding->context;
	go.sessionCreated = true;
	if (!enterVrSession())
	{
		go.sessionCreated = false;
		return XR_ERROR_RUNTIME_FAILURE;
	}
	*session = sessionHandle;
	return XR_SUCCESS;
}

ANativeWindow *currentNativeWindow()
{
	JNIEnv *env = environment();
	if (!env)
		return nullptr;
	jclass activityClass = env->FindClass("org/libsdl/app/SDLActivity");
	jmethodID getSurface = activityClass ? env->GetStaticMethodID(activityClass, "getNativeSurface", "()Landroid/view/Surface;") : nullptr;
	jobject surface = getSurface ? env->CallStaticObjectMethod(activityClass, getSurface) : nullptr;
	if (env->ExceptionCheck())
	{
		env->ExceptionDescribe();
		env->ExceptionClear();
	}
	ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
	if (surface)
		env->DeleteLocalRef(surface);
	if (activityClass)
		env->DeleteLocalRef(activityClass);
	return window;
}

bool enterVrSession()
{
	if (!go.sessionCreated || go.mobile)
		return false;
	if (go.window)
		ANativeWindow_release(go.window);
	go.window = currentNativeWindow();
	if (!go.window)
		return false;
	ovrModeParms parms = vrapi_DefaultModeParms(&go.java);
	parms.Flags |= VRAPI_MODE_FLAG_NATIVE_WINDOW | VRAPI_MODE_FLAG_RESET_WINDOW_FULLSCREEN;
	parms.Display = reinterpret_cast<unsigned long long>(go.display);
	parms.WindowSurface = reinterpret_cast<unsigned long long>(go.window);
	parms.ShareContext = reinterpret_cast<unsigned long long>(go.context);
	eglMakeCurrent(go.display, EGL_NO_SURFACE, EGL_NO_SURFACE, go.context);
	go.mobile = vrapi_EnterVrMode(&parms);
	if (!go.mobile)
	{
		GO_LOGE("vrapi_EnterVrMode failed");
		ANativeWindow_release(go.window);
		go.window = nullptr;
		return false;
	}
	vrapi_SetTrackingSpace(go.mobile, VRAPI_TRACKING_SPACE_LOCAL);
	vrapi_SetClockLevels(go.mobile, 2, 2);
	go.frame = 0;
	go.controller = 0;
	pushState(XR_SESSION_STATE_READY);
	GO_LOGI("VrApi session created");
	return true;
}

void leaveVrSession()
{
	if (go.mobile)
		vrapi_LeaveVrMode(go.mobile);
	go.mobile = nullptr;
	if (go.window)
		ANativeWindow_release(go.window);
	go.window = nullptr;
}

XRAPI_ATTR XrResult XRAPI_CALL goDestroySession(XrSession)
{
	leaveVrSession();
	go.sessionCreated = false;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goBeginSession(XrSession, const XrSessionBeginInfo *)
{
	if (!go.mobile)
		return XR_ERROR_SESSION_NOT_READY;
	pushState(XR_SESSION_STATE_SYNCHRONIZED);
	pushState(XR_SESSION_STATE_VISIBLE);
	pushState(XR_SESSION_STATE_FOCUSED);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goEndSession(XrSession)
{
	pushState(XR_SESSION_STATE_IDLE);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goRequestExit(XrSession)
{
	pushState(XR_SESSION_STATE_EXITING);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo *, XrSpace *space)
{
	if (!space)
		return XR_ERROR_VALIDATION_FAILURE;
	*space = localSpace;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goFormats(XrSession, uint32_t input, uint32_t *output, int64_t *formats)
{
	const XrResult result = capacityCount(input, output, 1);
	if (formats && input)
		formats[0] = GL_RGBA8;
	return result;
}

XRAPI_ATTR XrResult XRAPI_CALL goCreateSwapchain(XrSession, const XrSwapchainCreateInfo *info, XrSwapchain *handle)
{
	if (!info || !handle || info->format != GL_RGBA8 || info->faceCount != 1 || info->arraySize != 1)
		return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
	auto *swapchain = new GoSwapchain;
	swapchain->chain = vrapi_CreateTextureSwapChain3(VRAPI_TEXTURE_TYPE_2D, info->format,
		info->width, info->height, static_cast<int>(info->mipCount), 3);
	if (!swapchain->chain)
	{
		delete swapchain;
		return XR_ERROR_RUNTIME_FAILURE;
	}
	swapchain->length = vrapi_GetTextureSwapChainLength(swapchain->chain);
	swapchain->width = info->width;
	swapchain->height = info->height;
	*handle = reinterpret_cast<XrSwapchain>(swapchain);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goSwapchainImages(XrSwapchain handle, uint32_t input, uint32_t *output, XrSwapchainImageBaseHeader *images)
{
	auto *swapchain = object<GoSwapchain>(handle);
	if (!swapchain || !swapchain->chain)
		return XR_ERROR_HANDLE_INVALID;
	const XrResult result = capacityCount(input, output, swapchain->length);
	if (!images || input == 0)
		return result;
	auto *const glImages = reinterpret_cast<XrSwapchainImageOpenGLESKHR *>(images);
	for (uint32_t i = 0; i < std::min<uint32_t>(input, swapchain->length); ++i)
	{
		if (glImages[i].type != XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR)
			return XR_ERROR_VALIDATION_FAILURE;
		glImages[i].image = vrapi_GetTextureSwapChainHandle(swapchain->chain, i);
	}
	return result;
}

XRAPI_ATTR XrResult XRAPI_CALL goAcquire(XrSwapchain handle, const XrSwapchainImageAcquireInfo *, uint32_t *index)
{
	auto *swapchain = object<GoSwapchain>(handle);
	if (!swapchain || !swapchain->chain || !index)
		return XR_ERROR_HANDLE_INVALID;
	swapchain->acquired = swapchain->next;
	swapchain->next = (swapchain->next + 1) % swapchain->length;
	*index = swapchain->acquired;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goWaitImage(XrSwapchain, const XrSwapchainImageWaitInfo *)
{
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goReleaseImage(XrSwapchain, const XrSwapchainImageReleaseInfo *)
{
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goPollEvent(XrInstance, XrEventDataBuffer *event)
{
	if (!event)
		return XR_ERROR_VALIDATION_FAILURE;
	if (!go.events.empty())
	{
		*event = go.events.front();
		go.events.pop_front();
		return XR_SUCCESS;
	}
	if (go.mobile)
	{
		ovrEventDataBuffer vrEvent{};
		vrapi_PollEvent(&vrEvent.EventHeader);
		switch (vrEvent.EventHeader.EventType)
		{
			case VRAPI_EVENT_FOCUS_GAINED:
			case VRAPI_EVENT_VISIBILITY_GAINED:
				go.focused = true;
				pushState(XR_SESSION_STATE_FOCUSED);
				break;
			case VRAPI_EVENT_FOCUS_LOST:
			case VRAPI_EVENT_VISIBILITY_LOST:
				go.focused = false;
				pushState(XR_SESSION_STATE_VISIBLE);
				break;
			default:
				break;
		}
		if (!go.events.empty())
		{
			*event = go.events.front();
			go.events.pop_front();
			return XR_SUCCESS;
		}
	}
	return XR_EVENT_UNAVAILABLE;
}

XRAPI_ATTR XrResult XRAPI_CALL goWaitFrame(XrSession, const XrFrameWaitInfo *, XrFrameState *state)
{
	if (!state)
		return XR_ERROR_VALIDATION_FAILURE;
	if (!go.foreground.load())
		leaveVrSession();
	else if (!go.mobile && go.sessionCreated)
		enterVrSession();
	if (!go.mobile)
	{
		const timespec delay{0, static_cast<long>(NANOS / 60.0f)};
		nanosleep(&delay, nullptr);
		state->predictedDisplayTime = static_cast<XrTime>(monotonicSeconds() * NANOS);
		state->predictedDisplayPeriod = static_cast<XrDuration>(NANOS / go.refreshRate);
		state->shouldRender = XR_FALSE;
		return XR_SUCCESS;
	}
	const XrResult ready = unavailableIfNoSession();
	if (XR_FAILED(ready))
		return ready;
	++go.frame;
	const double displayTime = vrapi_GetPredictedDisplayTime(go.mobile, go.frame);
	go.tracking = vrapi_GetPredictedTracking2(go.mobile, displayTime);
	const int recenter = vrapi_GetSystemStatusInt(&go.java, VRAPI_SYS_STATUS_RECENTER_COUNT);
	if (go.recenterCount >= 0 && recenter != go.recenterCount)
	{
		XrEventDataBuffer event{};
		auto *changed = reinterpret_cast<XrEventDataReferenceSpaceChangePending *>(&event);
		changed->type = XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING;
		changed->session = sessionHandle;
		changed->referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		changed->changeTime = static_cast<XrTime>(displayTime * NANOS);
		changed->poseValid = XR_FALSE;
		changed->poseInPreviousSpace.orientation.w = 1;
		pushEvent(event);
	}
	go.recenterCount = recenter;
	state->predictedDisplayTime = static_cast<XrTime>(displayTime * NANOS);
	state->predictedDisplayPeriod = static_cast<XrDuration>(NANOS / go.refreshRate);
	state->shouldRender = go.focused ? XR_TRUE : XR_FALSE;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goBeginFrame(XrSession, const XrFrameBeginInfo *)
{
	return XR_SUCCESS;
}

XrPosef eyePose(int eye)
{
	XrPosef pose{};
	const auto &head = go.tracking.HeadPose.Pose;
	pose.orientation = {head.Orientation.x, head.Orientation.y, head.Orientation.z, head.Orientation.w};
	pose.position = {head.Position.x, head.Position.y, head.Position.z};
	const auto &m = go.tracking.Eye[eye].ViewMatrix.M;
	const XrVector3f translated{
		-(m[0][0] * m[0][3] + m[1][0] * m[1][3] + m[2][0] * m[2][3]),
		-(m[0][1] * m[0][3] + m[1][1] * m[1][3] + m[2][1] * m[2][3]),
		-(m[0][2] * m[0][3] + m[1][2] * m[1][3] + m[2][2] * m[2][3]),
	};
	pose.position = translated;
	return pose;
}

XrFovf eyeFov(int eye)
{
	float left, right, up, down;
	ovrMatrix4f_ExtractFov(&go.tracking.Eye[eye].ProjectionMatrix, &left, &right, &up, &down);
	constexpr float radians = 3.14159265358979323846f / 180.0f;
	return {-left * radians, right * radians, up * radians, -down * radians};
}

XRAPI_ATTR XrResult XRAPI_CALL goLocateViews(XrSession, const XrViewLocateInfo *info, XrViewState *state,
	uint32_t capacity, uint32_t *count, XrView *views)
{
	if (!info || !count || info->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
		return XR_ERROR_VALIDATION_FAILURE;
	*count = 2;
	if (state)
		state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT |
			XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
	if (capacity == 0)
		return XR_SUCCESS;
	if (capacity < 2 || !views)
		return XR_ERROR_SIZE_INSUFFICIENT;
	for (int eye = 0; eye < 2; ++eye)
	{
		views[eye].type = XR_TYPE_VIEW;
		views[eye].pose = eyePose(eye);
		views[eye].fov = eyeFov(eye);
	}
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goLocateSpace(XrSpace handle, XrSpace baseSpace, XrTime time, XrSpaceLocation *location)
{
	if (!location)
		return XR_ERROR_VALIDATION_FAILURE;
	if (handle == localSpace)
	{
		location->pose.orientation = {0, 0, 0, 1};
		location->pose.position = {0, 0, 0};
		location->locationFlags = baseSpace == localSpace
			? XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT : 0;
		return XR_SUCCESS;
	}
	auto *space = object<GoSpace>(handle);
	if (!space || !go.mobile)
		return XR_ERROR_HANDLE_INVALID;
	auto *action = object<GoAction>(space->action);
	if (!action || !go.controller)
	{
		location->locationFlags = 0;
		return XR_SUCCESS;
	}
	ovrTracking tracking{};
	if (vrapi_GetInputTrackingState(go.mobile, go.controller, static_cast<double>(time) / NANOS, &tracking) < 0)
	{
		location->locationFlags = 0;
		return XR_SUCCESS;
	}
	location->pose.orientation = {tracking.HeadPose.Pose.Orientation.x, tracking.HeadPose.Pose.Orientation.y,
		tracking.HeadPose.Pose.Orientation.z, tracking.HeadPose.Pose.Orientation.w};
	location->pose.position = {tracking.HeadPose.Pose.Position.x, tracking.HeadPose.Pose.Position.y, tracking.HeadPose.Pose.Position.z};
	location->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
		XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goStringToPath(XrInstance, const char *text, XrPath *path)
{
	if (!path)
		return XR_ERROR_VALIDATION_FAILURE;
	*path = pathId(text);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goPathToString(XrInstance, XrPath path, uint32_t capacity, uint32_t *used, char *text)
{
	const char *value = pathText(path);
	if (!*value)
		return XR_ERROR_PATH_INVALID;
	const uint32_t length = std::strlen(value) + 1;
	if (used)
		*used = length;
	if (capacity == 0)
		return XR_SUCCESS;
	if (!text || capacity < length)
		return XR_ERROR_SIZE_INSUFFICIENT;
	std::memcpy(text, value, length);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goCreateActionSet(XrInstance, const XrActionSetCreateInfo *, XrActionSet *set)
{
	if (!set)
		return XR_ERROR_VALIDATION_FAILURE;
	*set = static_cast<XrActionSet>(1);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goCreateAction(XrActionSet, const XrActionCreateInfo *info, XrAction *handle)
{
	if (!info || !handle)
		return XR_ERROR_VALIDATION_FAILURE;
	auto *action = new GoAction;
	action->type = info->actionType;
	action->name = info->actionName;
	*handle = reinterpret_cast<XrAction>(action);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goSuggestBindings(XrInstance, const XrInteractionProfileSuggestedBinding *suggested)
{
	if (!suggested)
		return XR_ERROR_VALIDATION_FAILURE;
	for (uint32_t i = 0; i < suggested->countSuggestedBindings; ++i)
	{
		auto *action = object<GoAction>(suggested->suggestedBindings[i].action);
		if (action)
			action->binding = pathText(suggested->suggestedBindings[i].binding);
	}
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goAttachActions(XrSession, const XrSessionActionSetsAttachInfo *)
{
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goActionSpace(XrSession, const XrActionSpaceCreateInfo *info, XrSpace *handle)
{
	if (!info || !handle)
		return XR_ERROR_VALIDATION_FAILURE;
	auto *space = new GoSpace;
	space->action = info->action;
	space->pose = info->poseInActionSpace;
	*handle = reinterpret_cast<XrSpace>(space);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goSyncActions(XrSession, const XrActionsSyncInfo *)
{
	if (!go.mobile)
		return XR_SESSION_NOT_FOCUSED;
	go.previous = go.current;
	go.current = readController();
	const double now = monotonicSeconds();
	const float amplitude = go.controller && now < go.hapticUntil ? go.hapticAmplitude : 0.0f;
	if (go.controller)
		vrapi_SetHapticVibrationSimple(go.mobile, go.controller, amplitude);
	return XR_SUCCESS;
}

template<typename State>
XrResult actionState(XrAction handle, State *state)
{
	auto *action = object<GoAction>(handle);
	if (!action || !state)
		return XR_ERROR_HANDLE_INVALID;
	state->isActive = go.current.present && (action->type != XR_ACTION_TYPE_POSE_INPUT || rightAction(*action));
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goActionFloat(XrSession, const XrActionStateGetInfo *info, XrActionStateFloat *state)
{
	const XrResult result = actionState(info ? info->action : XR_NULL_HANDLE, state);
	if (XR_FAILED(result))
		return result;
	const auto *action = object<GoAction>(info->action);
	const float current = floatValue(*action, go.current);
	state->currentState = state->isActive ? current : 0;
	state->changedSinceLastSync = current != floatValue(*action, go.previous) ? XR_TRUE : XR_FALSE;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goActionBoolean(XrSession, const XrActionStateGetInfo *info, XrActionStateBoolean *state)
{
	const XrResult result = actionState(info ? info->action : XR_NULL_HANDLE, state);
	if (XR_FAILED(result))
		return result;
	const auto *action = object<GoAction>(info->action);
	const bool current = boolValue(*action);
	bool previous = false;
	if (action->name == "menu")
		previous = go.previous.back;
	state->currentState = state->isActive && current ? XR_TRUE : XR_FALSE;
	state->changedSinceLastSync = current != previous ? XR_TRUE : XR_FALSE;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goActionVector(XrSession, const XrActionStateGetInfo *info, XrActionStateVector2f *state)
{
	const XrResult result = actionState(info ? info->action : XR_NULL_HANDLE, state);
	if (XR_FAILED(result))
		return result;
	const auto *action = object<GoAction>(info->action);
	const XrVector2f current = stickValue(*action, go.current);
	const XrVector2f previous = stickValue(*action, go.previous);
	state->currentState = state->isActive ? current : XrVector2f{0, 0};
	state->changedSinceLastSync = current.x != previous.x || current.y != previous.y ? XR_TRUE : XR_FALSE;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goActionPose(XrSession, const XrActionStateGetInfo *info, XrActionStatePose *state)
{
	return actionState(info ? info->action : XR_NULL_HANDLE, state);
}

XRAPI_ATTR XrResult XRAPI_CALL goHaptic(XrSession, const XrHapticActionInfo *info, const XrHapticBaseHeader *data)
{
	if (!info || !data || data->type != XR_TYPE_HAPTIC_VIBRATION)
		return XR_ERROR_VALIDATION_FAILURE;
	const auto *vibration = reinterpret_cast<const XrHapticVibration *>(data);
	go.hapticAmplitude = std::clamp(vibration->amplitude, 0.0f, 1.0f);
	const double seconds = vibration->duration < 0 ? 0.1 : static_cast<double>(vibration->duration) / NANOS;
	go.hapticUntil = std::max(go.hapticUntil, monotonicSeconds() + seconds);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goResultString(XrInstance, XrResult result, char *text)
{
	if (!text)
		return XR_ERROR_VALIDATION_FAILURE;
	const char *name = result == XR_SUCCESS ? "XR_SUCCESS" : "XR_ERROR_VRAPI_FAILURE";
	std::strncpy(text, name, XR_MAX_RESULT_STRING_SIZE - 1);
	text[XR_MAX_RESULT_STRING_SIZE - 1] = 0;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goRefreshRates(XrSession, uint32_t input, uint32_t *output, float *rates)
{
	const int count = std::max(1, vrapi_GetSystemPropertyInt(&go.java, VRAPI_SYS_PROP_NUM_SUPPORTED_DISPLAY_REFRESH_RATES));
	const XrResult result = capacityCount(input, output, count);
	if (!rates || input == 0)
		return result;
	const int copied = vrapi_GetSystemPropertyFloatArray(&go.java, VRAPI_SYS_PROP_SUPPORTED_DISPLAY_REFRESH_RATES, rates, input);
	if (copied <= 0)
	{
		rates[0] = 60.0f;
		if (output)
			*output = 1;
	}
	else if (output)
		*output = copied;
	return result;
}

XRAPI_ATTR XrResult XRAPI_CALL goRequestRefresh(XrSession, float rate)
{
	if (!go.mobile)
		return XR_ERROR_SESSION_NOT_RUNNING;
	if (vrapi_SetDisplayRefreshRate(go.mobile, rate) < 0)
		return XR_ERROR_RUNTIME_FAILURE;
	go.refreshRate = rate;
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goFoveationProfile(XrSession, const XrFoveationProfileCreateInfoFB *info, XrFoveationProfileFB *handle)
{
	if (!info || !handle)
		return XR_ERROR_VALIDATION_FAILURE;
	auto *profile = new GoFoveationProfile;
	for (const auto *next = static_cast<const XrBaseInStructure *>(info->next); next; next = next->next)
		if (next->type == XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB)
			profile->level = reinterpret_cast<const XrFoveationLevelProfileCreateInfoFB *>(next)->level;
	*handle = reinterpret_cast<XrFoveationProfileFB>(profile);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goDestroyFoveation(XrFoveationProfileFB handle)
{
	delete object<GoFoveationProfile>(handle);
	return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL goUpdateSwapchain(XrSwapchain, const XrSwapchainStateBaseHeaderFB *state)
{
	if (!state || state->type != XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB)
		return XR_ERROR_VALIDATION_FAILURE;
	const auto *foveation = reinterpret_cast<const XrSwapchainStateFoveationFB *>(state);
	const auto *profile = object<GoFoveationProfile>(foveation->profile);
	if (!profile)
		return XR_ERROR_HANDLE_INVALID;
	vrapi_SetPropertyInt(&go.java, VRAPI_FOVEATION_LEVEL, std::clamp(profile->level, 0, 3));
	return XR_SUCCESS;
}

ovrMatrix4f quadModelView(const XrCompositionLayerQuad &quad, int eye)
{
	const auto &position = quad.pose.position;
	const auto &q = quad.pose.orientation;
	const ovrQuatf orientation{q.x, q.y, q.z, q.w};
	ovrMatrix4f model = ovrMatrix4f_CreateFromQuaternion(&orientation);
	const ovrMatrix4f scale = ovrMatrix4f_CreateScale(quad.size.width * 0.5f, quad.size.height * 0.5f, 1.0f);
	const ovrMatrix4f translation = ovrMatrix4f_CreateTranslation(position.x, position.y, position.z);
	model = ovrMatrix4f_Multiply(&model, &scale);
	model = ovrMatrix4f_Multiply(&translation, &model);
	return ovrMatrix4f_Multiply(&go.tracking.Eye[eye].ViewMatrix, &model);
}

XRAPI_ATTR XrResult XRAPI_CALL goEndFrame(XrSession, const XrFrameEndInfo *info)
{
	if (!info)
		return XR_ERROR_VALIDATION_FAILURE;
	if (!go.mobile)
		return XR_SUCCESS;
	std::vector<ovrLayerProjection2> storage;
	storage.reserve(info->layerCount);
	std::vector<const ovrLayerHeader2 *> layers;
	layers.reserve(info->layerCount);
	for (uint32_t i = 0; i < info->layerCount; ++i)
	{
		const auto *header = info->layers[i];
		if (!header)
			continue;
		if (header->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION)
		{
			const auto *projection = reinterpret_cast<const XrCompositionLayerProjection *>(header);
			if (projection->viewCount != 2)
				continue;
			storage.emplace_back(vrapi_DefaultLayerProjection2());
			auto &layer = storage.back();
			layer.HeadPose = go.tracking.HeadPose;
			if (projection->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)
			{
				layer.Header.SrcBlend = VRAPI_FRAME_LAYER_BLEND_SRC_ALPHA;
				layer.Header.DstBlend = VRAPI_FRAME_LAYER_BLEND_ONE_MINUS_SRC_ALPHA;
			}
			for (int eye = 0; eye < 2; ++eye)
			{
				auto *swapchain = object<GoSwapchain>(projection->views[eye].subImage.swapchain);
				if (!swapchain)
					return XR_ERROR_HANDLE_INVALID;
				layer.Textures[eye].ColorSwapChain = swapchain->chain;
				layer.Textures[eye].SwapChainIndex = swapchain->acquired;
				layer.Textures[eye].TexCoordsFromTanAngles = ovrMatrix4f_TanAngleMatrixFromProjection(&go.tracking.Eye[eye].ProjectionMatrix);
			}
			layers.push_back(&layer.Header);
		}
		else if (header->type == XR_TYPE_COMPOSITION_LAYER_QUAD)
		{
			const auto *quad = reinterpret_cast<const XrCompositionLayerQuad *>(header);
			auto *swapchain = object<GoSwapchain>(quad->subImage.swapchain);
			if (!swapchain)
				return XR_ERROR_HANDLE_INVALID;
			storage.emplace_back(vrapi_DefaultLayerProjection2());
			auto &layer = storage.back();
			layer.HeadPose = go.tracking.HeadPose;
			layer.Header.SrcBlend = VRAPI_FRAME_LAYER_BLEND_SRC_ALPHA;
			layer.Header.DstBlend = VRAPI_FRAME_LAYER_BLEND_ONE_MINUS_SRC_ALPHA;
			for (int eye = 0; eye < 2; ++eye)
			{
				const ovrMatrix4f modelView = quadModelView(*quad, eye);
				layer.Textures[eye].ColorSwapChain = swapchain->chain;
				layer.Textures[eye].SwapChainIndex = swapchain->acquired;
				layer.Textures[eye].TexCoordsFromTanAngles = ovrMatrix4f_TanAngleMatrixFromUnitSquare(&modelView);
			}
			layers.push_back(&layer.Header);
		}
	}
	ovrLayerProjection2 black;
	if (layers.empty())
	{
		black = vrapi_DefaultLayerBlackProjection2();
		black.HeadPose = go.tracking.HeadPose;
		layers.push_back(&black.Header);
	}
	ovrSubmitFrameDescription2 description{};
	description.SwapInterval = 1;
	description.FrameIndex = go.frame;
	description.DisplayTime = static_cast<double>(info->displayTime) / NANOS;
	description.LayerCount = layers.size();
	description.Layers = layers.data();
	const ovrResult result = vrapi_SubmitFrame2(go.mobile, &description);
	if (result < 0)
	{
		GO_LOGE("vrapi_SubmitFrame2 failed: %d", result);
		return XR_ERROR_RUNTIME_FAILURE;
	}
	return XR_SUCCESS;
}

using Function = PFN_xrVoidFunction;
struct NamedFunction
{
	const char *name;
	Function function;
};

template<typename T>
Function functionPointer(T function)
{
	return reinterpret_cast<Function>(function);
}

const NamedFunction functions[] = {
	{"xrInitializeLoaderKHR", functionPointer(goInitializeLoader)},
	{"xrEnumerateInstanceExtensionProperties", functionPointer(goEnumerateExtensions)},
	{"xrCreateInstance", functionPointer(goCreateInstance)},
	{"xrDestroyInstance", functionPointer(goDestroyInstance)},
	{"xrGetInstanceProperties", functionPointer(goInstanceProperties)},
	{"xrGetSystem", functionPointer(goGetSystem)},
	{"xrGetSystemProperties", functionPointer(goSystemProperties)},
	{"xrEnumerateViewConfigurationViews", functionPointer(goViewConfigurations)},
	{"xrGetOpenGLESGraphicsRequirementsKHR", functionPointer(goGraphicsRequirements)},
	{"xrCreateSession", functionPointer(goCreateSession)},
	{"xrDestroySession", functionPointer(goDestroySession)},
	{"xrBeginSession", functionPointer(goBeginSession)},
	{"xrEndSession", functionPointer(goEndSession)},
	{"xrRequestExitSession", functionPointer(goRequestExit)},
	{"xrCreateReferenceSpace", functionPointer(goReferenceSpace)},
	{"xrEnumerateSwapchainFormats", functionPointer(goFormats)},
	{"xrCreateSwapchain", functionPointer(goCreateSwapchain)},
	{"xrEnumerateSwapchainImages", functionPointer(goSwapchainImages)},
	{"xrAcquireSwapchainImage", functionPointer(goAcquire)},
	{"xrWaitSwapchainImage", functionPointer(goWaitImage)},
	{"xrReleaseSwapchainImage", functionPointer(goReleaseImage)},
	{"xrPollEvent", functionPointer(goPollEvent)},
	{"xrWaitFrame", functionPointer(goWaitFrame)},
	{"xrBeginFrame", functionPointer(goBeginFrame)},
	{"xrEndFrame", functionPointer(goEndFrame)},
	{"xrLocateViews", functionPointer(goLocateViews)},
	{"xrLocateSpace", functionPointer(goLocateSpace)},
	{"xrCreateActionSpace", functionPointer(goActionSpace)},
	{"xrResultToString", functionPointer(goResultString)},
	{"xrRequestDisplayRefreshRateFB", functionPointer(goRequestRefresh)},
	{"xrEnumerateDisplayRefreshRatesFB", functionPointer(goRefreshRates)},
	{"xrStringToPath", functionPointer(goStringToPath)},
	{"xrCreateActionSet", functionPointer(goCreateActionSet)},
	{"xrCreateAction", functionPointer(goCreateAction)},
	{"xrSuggestInteractionProfileBindings", functionPointer(goSuggestBindings)},
	{"xrAttachSessionActionSets", functionPointer(goAttachActions)},
	{"xrSyncActions", functionPointer(goSyncActions)},
	{"xrGetActionStateFloat", functionPointer(goActionFloat)},
	{"xrGetActionStateBoolean", functionPointer(goActionBoolean)},
	{"xrGetActionStateVector2f", functionPointer(goActionVector)},
	{"xrGetActionStatePose", functionPointer(goActionPose)},
	{"xrApplyHapticFeedback", functionPointer(goHaptic)},
	{"xrCreateFoveationProfileFB", functionPointer(goFoveationProfile)},
	{"xrDestroyFoveationProfileFB", functionPointer(goDestroyFoveation)},
	{"xrUpdateSwapchainFB", functionPointer(goUpdateSwapchain)},
	{"xrPathToString", functionPointer(goPathToString)},
};
}

extern "C" XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char *name, PFN_xrVoidFunction *function)
{
	if (!name || !function)
		return XR_ERROR_VALIDATION_FAILURE;
	for (const auto &entry : functions)
		if (std::strcmp(name, entry.name) == 0)
		{
			*function = entry.function;
			return XR_SUCCESS;
		}
	*function = nullptr;
	return XR_ERROR_FUNCTION_UNSUPPORTED;
}

extern "C" XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateApiLayerProperties(uint32_t input, uint32_t *output, XrApiLayerProperties *)
{
	if (!output)
		return XR_ERROR_VALIDATION_FAILURE;
	*output = 0;
	return input == 0 ? XR_SUCCESS : XR_SUCCESS;
}
