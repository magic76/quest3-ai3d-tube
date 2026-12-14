#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "shaders.h"
#include "cinema_controls.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AI3DTubeXR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "AI3DTubeXR", __VA_ARGS__)

namespace {

JavaVM* gVm = nullptr;
jobject gActivity = nullptr;

std::atomic<bool> gRunning{false};
std::atomic<int> gVideoTexId{0};
std::atomic<bool> gMode3d{true};
std::atomic<float> gDepthStrength{0.012f};
std::atomic<float> gScreenDist{3.2f};
std::atomic<float> gScreenWidth{3.6f};
std::atomic<bool> gVideoFrameDirty{false};
std::atomic<bool> gIsPlaying{true};
std::atomic<int> gQualityTier{2}; // 0=1080p, 1=2K(1440p), 2=4K(2160p)
std::atomic<bool> gPickerVisible{true};
std::atomic<bool> gKeyboardVisible{false};
std::atomic<bool> gHudVisible{true};

std::mutex gDepthMutex;
std::vector<uint8_t> gDepthStaging;
int gDepthW = 256;
int gDepthH = 256;
bool gDepthDirty = false;

std::mutex gPickerMutex;
std::vector<uint8_t> gPickerStaging;
int gPickerW = 1024;
int gPickerH = 640;
bool gPickerDirty = false;

std::mutex gHudMutex;
std::vector<uint8_t> gHudStaging;
int gHudW = 1024;
int gHudH = 256;
bool gHudDirty = false;

std::thread gXrThread;
std::mutex gLifecycleMutex;

struct Mat4 {
    float m[16];
};

Mat4 mat4Multiply(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

Mat4 mat4FromFov(const XrFovf& fov, float nearZ, float farZ) {
    const float tanL = tanf(fov.angleLeft);
    const float tanR = tanf(fov.angleRight);
    const float tanD = tanf(fov.angleDown);
    const float tanU = tanf(fov.angleUp);
    const float tanW = tanR - tanL;
    const float tanH = tanU - tanD;

    Mat4 r{};
    r.m[0] = 2.0f / tanW;
    r.m[5] = 2.0f / tanH;
    r.m[8] = (tanR + tanL) / tanW;
    r.m[9] = (tanU + tanD) / tanH;
    r.m[10] = -(farZ + nearZ) / (farZ - nearZ);
    r.m[11] = -1.0f;
    r.m[14] = -(2.0f * farZ * nearZ) / (farZ - nearZ);
    return r;
}

Mat4 mat4ViewFromPose(const XrPosef& pose) {
    const XrQuaternionf& q = pose.orientation;
    const XrVector3f& p = pose.position;

    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    // Rotation matrix R (transpose = inverse)
    float r00 = 1.0f - 2.0f * (yy + zz), r01 = 2.0f * (xy - wz), r02 = 2.0f * (xz + wy);
    float r10 = 2.0f * (xy + wz), r11 = 1.0f - 2.0f * (xx + zz), r12 = 2.0f * (yz - wx);
    float r20 = 2.0f * (xz - wy), r21 = 2.0f * (yz + wx), r22 = 1.0f - 2.0f * (xx + yy);

    Mat4 v{};
    v.m[0] = r00; v.m[4] = r10; v.m[8]  = r20; v.m[12] = -(r00 * p.x + r10 * p.y + r20 * p.z);
    v.m[1] = r01; v.m[5] = r11; v.m[9]  = r21; v.m[13] = -(r01 * p.x + r11 * p.y + r21 * p.z);
    v.m[2] = r02; v.m[6] = r12; v.m[10] = r22; v.m[14] = -(r02 * p.x + r12 * p.y + r22 * p.z);
    v.m[3] = 0.0f; v.m[7] = 0.0f; v.m[11] = 0.0f; v.m[15] = 1.0f;
    return v;
}

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOGE("Shader compile failed: %s", log);
    }
    return s;
}

#include "video_pipeline.h"
#include "hand_gestures.h"

struct CinemaActions {
    XrActionSet set = XR_NULL_HANDLE;
    XrAction toggle = XR_NULL_HANDLE, stick = XR_NULL_HANDLE;
    XrAction aimL = XR_NULL_HANDLE, aimR = XR_NULL_HANDLE;
    XrAction trigL = XR_NULL_HANDLE, trigR = XR_NULL_HANDLE;
    XrSpace aimSpaceL = XR_NULL_HANDLE, aimSpaceR = XR_NULL_HANDLE;
    bool enabled = false, wasDown = false, wasActive = false;
    HandGestures::ControllerRay ctrlL{};
    HandGestures::ControllerRay ctrlR{};
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();

    void init(XrInstance instance, XrSession session) {
        XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
        std::strcpy(si.actionSetName, "cinema");
        std::strcpy(si.localizedActionSetName, "Cinema");
        if (XR_FAILED(xrCreateActionSet(instance, &si, &set))) return;
        XrActionCreateInfo ai{XR_TYPE_ACTION_CREATE_INFO};
        ai.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
        std::strcpy(ai.actionName, "toggle_3d");
        std::strcpy(ai.localizedActionName, "Toggle 3D");
        if (XR_FAILED(xrCreateAction(set, &ai, &toggle))) return;
        ai = {XR_TYPE_ACTION_CREATE_INFO};
        ai.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
        std::strcpy(ai.actionName, "depth_axis");
        std::strcpy(ai.localizedActionName, "Depth strength");
        if (XR_FAILED(xrCreateAction(set, &ai, &stick))) return;
        ai = {XR_TYPE_ACTION_CREATE_INFO};
        ai.actionType = XR_ACTION_TYPE_POSE_INPUT;
        std::strcpy(ai.actionName, "aim_left");
        std::strcpy(ai.localizedActionName, "Left Aim");
        xrCreateAction(set, &ai, &aimL);
        std::strcpy(ai.actionName, "aim_right");
        std::strcpy(ai.localizedActionName, "Right Aim");
        xrCreateAction(set, &ai, &aimR);
        ai = {XR_TYPE_ACTION_CREATE_INFO};
        ai.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
        std::strcpy(ai.actionName, "trigger_left");
        std::strcpy(ai.localizedActionName, "Left Trigger");
        xrCreateAction(set, &ai, &trigL);
        std::strcpy(ai.actionName, "trigger_right");
        std::strcpy(ai.localizedActionName, "Right Trigger");
        xrCreateAction(set, &ai, &trigR);

        XrPath profile, a, y, pAimL, pAimR, pTrigL, pTrigR;
        if (XR_FAILED(xrStringToPath(instance, "/interaction_profiles/oculus/touch_controller", &profile)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/right/input/a/click", &a)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/right/input/thumbstick/y", &y)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/left/input/aim/pose", &pAimL)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/right/input/aim/pose", &pAimR)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/left/input/trigger/value", &pTrigL)) ||
            XR_FAILED(xrStringToPath(instance, "/user/hand/right/input/trigger/value", &pTrigR))) return;
        XrActionSuggestedBinding bindings[] = {
            {toggle, a}, {stick, y},
            {aimL, pAimL}, {aimR, pAimR},
            {trigL, pTrigL}, {trigR, pTrigR},
        };
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = profile;
        sb.countSuggestedBindings = 6;
        sb.suggestedBindings = bindings;
        if (XR_FAILED(xrSuggestInteractionProfileBindings(instance, &sb))) return;
        XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
        attach.countActionSets = 1;
        attach.actionSets = &set;
        enabled = XR_SUCCEEDED(xrAttachSessionActionSets(session, &attach));
        if (enabled) {
            XrActionSpaceCreateInfo sci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            sci.poseInActionSpace = {{0, 0, 0, 1}, {0, 0, 0}};
            sci.action = aimL;
            xrCreateActionSpace(session, &sci, &aimSpaceL);
            sci.action = aimR;
            xrCreateActionSpace(session, &sci, &aimSpaceR);
        } else {
            LOGE("Cinema controller bindings unavailable");
        }
    }

    void close() {
        if (aimSpaceL != XR_NULL_HANDLE) { xrDestroySpace(aimSpaceL); aimSpaceL = XR_NULL_HANDLE; }
        if (aimSpaceR != XR_NULL_HANDLE) { xrDestroySpace(aimSpaceR); aimSpaceR = XR_NULL_HANDLE; }
        if (set != XR_NULL_HANDLE) { xrDestroyActionSet(set); set = XR_NULL_HANDLE; }
    }

    void tick(XrSession session, XrSpace appSpace, XrTime time, bool focused) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        ctrlL = {};
        ctrlR = {};
        if (!enabled || !focused) { wasActive = false; return; }
        XrActiveActionSet active{set, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &active;
        if (xrSyncActions(session, &sync) != XR_SUCCESS) { wasActive = false; return; }
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
        get.action = toggle;
        XrActionStateBoolean a{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_SUCCEEDED(xrGetActionStateBoolean(session, &get, &a)) && a.isActive) {
            bool down = a.currentState == XR_TRUE;
            if (wasActive && down && !wasDown) {
                bool previous = gMode3d.load();
                while (!gMode3d.compare_exchange_weak(previous, !previous)) {}
            }
            wasDown = down;
            wasActive = true;
        } else wasActive = false;
        get.action = stick;
        XrActionStateFloat y{XR_TYPE_ACTION_STATE_FLOAT};
        if (XR_SUCCEEDED(xrGetActionStateFloat(session, &get, &y)) && y.isActive) {
            float delta = cinema::stickRate(y.currentState) * dt;
            if (delta != 0.0f) {
                float previous = gDepthStrength.load();
                while (!gDepthStrength.compare_exchange_weak(previous, cinema::strength(previous + delta))) {}
            }
        }
        auto pollCtrl = [&](XrSpace aimSpace, XrAction trigAct, HandGestures::ControllerRay& out) {
            if (aimSpace == XR_NULL_HANDLE || time == 0) return;
            XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xrLocateSpace(aimSpace, appSpace, time, &loc)) &&
                (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
                out.active = true;
                out.pose = loc.pose;
                XrActionStateGetInfo tg{XR_TYPE_ACTION_STATE_GET_INFO};
                tg.action = trigAct;
                XrActionStateFloat tv{XR_TYPE_ACTION_STATE_FLOAT};
                if (XR_SUCCEEDED(xrGetActionStateFloat(session, &tg, &tv)) && tv.isActive) {
                    out.triggerDown = tv.currentState > 0.72f;
                }
            }
        };
        pollCtrl(aimSpaceL, trigL, ctrlL);
        pollCtrl(aimSpaceR, trigR, ctrlR);
    }
};

void runOpenXrLoop() {
    JNIEnv* env = nullptr;
    if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
        LOGE("Failed to attach XR thread to JVM");
        return;
    }

    // 1. Initialize EGL context for OpenXR OpenGL ES
    EGLDisplay eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (eglDisplay == EGL_NO_DISPLAY || !eglInitialize(eglDisplay, nullptr, nullptr)) {
        LOGE("EGL initialization failed"); gVm->DetachCurrentThread(); return;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfgAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig eglConfig = nullptr;
    EGLint numCfg = 0;
    if (!eglChooseConfig(eglDisplay, cfgAttribs, &eglConfig, 1, &numCfg) || numCfg == 0) {
        LOGE("No GLES3 EGL config"); eglTerminate(eglDisplay); gVm->DetachCurrentThread(); return;
    }

    const EGLint ctxAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext eglContext = eglCreateContext(eglDisplay, eglConfig, EGL_NO_CONTEXT, ctxAttribs);
    const EGLint pbAttribs[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLSurface eglSurface = eglCreatePbufferSurface(eglDisplay, eglConfig, pbAttribs);
    auto closeEgl = [&] {
        eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eglSurface != EGL_NO_SURFACE) eglDestroySurface(eglDisplay, eglSurface);
        if (eglContext != EGL_NO_CONTEXT) eglDestroyContext(eglDisplay, eglContext);
        eglTerminate(eglDisplay);
    };
    if (eglContext == EGL_NO_CONTEXT || eglSurface == EGL_NO_SURFACE ||
        !eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext)) {
        LOGE("Unable to make XR EGL context current");
        closeEgl(); gVm->DetachCurrentThread(); return;
    }

    // 2. Create GL_TEXTURE_EXTERNAL_OES for ExoPlayer + R8 depth + RGBA picker & HUD textures
    GLuint videoTex = 0, depthTex = 0, pickerTex = 0, hudTex = 0;
    glGenTextures(1, &videoTex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &depthTex);
    glBindTexture(GL_TEXTURE_2D, depthTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &pickerTex);
    glBindTexture(GL_TEXTURE_2D, pickerTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &hudTex);
    glBindTexture(GL_TEXTURE_2D, hudTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // 3. Compile stereo DIBR shader program
    GLuint vs = compileShader(GL_VERTEX_SHADER, kCinemaVertexShader);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, kCinemaFragmentShader);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        LOGE("Cinema shader link failed: %s", log);
        closeEgl(); gVm->DetachCurrentThread(); return;
    }

    GLint locMvp = glGetUniformLocation(prog, "uMvp");
    GLint locVideo = glGetUniformLocation(prog, "uVideoTex");
    GLint locDepth = glGetUniformLocation(prog, "uDepthTex");
    GLint locEye = glGetUniformLocation(prog, "uEyeSign");
    GLint locStrength = glGetUniformLocation(prog, "uDepthStrength");
    GLint locMode3d = glGetUniformLocation(prog, "uMode3d");
    GLint locTransform = glGetUniformLocation(prog, "uVideoTransform");

    // 4. Initialize Khronos OpenXR Loader
    PFN_xrInitializeLoaderKHR xrInitializeLoaderKHR = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&xrInitializeLoaderKHR));
    if (xrInitializeLoaderKHR) {
        XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        loaderInfo.applicationVM = gVm;
        loaderInfo.applicationContext = gActivity;
        xrInitializeLoaderKHR(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo));
    }

    std::vector<const char*> exts = {
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME
    };
    bool hasHandExt = false;
    bool hasRefreshRateExt = false;
    bool hasPerfSettingsExt = false;
    {
        uint32_t extCount = 0;
        if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr)) && extCount > 0) {
            std::vector<XrExtensionProperties> props(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
            if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, props.data()))) {
                bool hasHT = false, hasAim = false;
                for (const auto& ep : props) {
                    if (std::strcmp(ep.extensionName, XR_EXT_HAND_TRACKING_EXTENSION_NAME) == 0) hasHT = true;
                    if (std::strcmp(ep.extensionName, XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME) == 0) hasAim = true;
                    if (std::strcmp(ep.extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME) == 0) hasRefreshRateExt = true;
                    if (std::strcmp(ep.extensionName, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME) == 0) hasPerfSettingsExt = true;
                }
                if (hasHT && hasAim) {
                    exts.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
                    exts.push_back(XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME);
                    hasHandExt = true;
                }
                if (hasRefreshRateExt) {
                    exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
                }
                if (hasPerfSettingsExt) {
                    exts.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
                }
            }
        }
    }
    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = gVm;
    androidInfo.applicationActivity = gActivity;
    XrInstanceCreateInfo instInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    instInfo.next = &androidInfo;
    std::strcpy(instInfo.applicationInfo.applicationName, "AI3DTube");
    instInfo.applicationInfo.applicationVersion = 1;
    std::strcpy(instInfo.applicationInfo.engineName, "AI3DTubeXR");
    instInfo.applicationInfo.engineVersion = 1;
    instInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    instInfo.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    instInfo.enabledExtensionNames = exts.data();

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateInstance(&instInfo, &instance))) {
        LOGE("xrCreateInstance failed (likely running on non-VR device)");
        closeEgl();
        gVm->DetachCurrentThread();
        return;
    }

    XrSystemGetInfo sysInfo{XR_TYPE_SYSTEM_GET_INFO};
    sysInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(xrGetSystem(instance, &sysInfo, &systemId))) {
        LOGE("xrGetSystem failed");
        xrDestroyInstance(instance);
        closeEgl();
        gVm->DetachCurrentThread();
        return;
    }

    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReqs = nullptr;
    xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&getReqs));
    XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (!getReqs || XR_FAILED(getReqs(instance, systemId, &reqs))) {
        LOGE("OpenXR GLES requirements unavailable");
        xrDestroyInstance(instance); closeEgl(); gVm->DetachCurrentThread(); return;
    }

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = eglDisplay;
    binding.config = eglConfig;
    binding.context = eglContext;

    XrSessionCreateInfo sessInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessInfo.next = &binding;
    sessInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateSession(instance, &sessInfo, &session))) {
        LOGE("xrCreateSession failed");
        xrDestroyInstance(instance);
        closeEgl();
        gVm->DetachCurrentThread();
        return;
    }

    // Request 90Hz display refresh rate (exact 3x integer multiple of 30fps YouTube video -> eliminates 72Hz 3:2 judder)
    if (hasRefreshRateExt) {
        PFN_xrRequestDisplayRefreshRateFB reqRate = nullptr;
        xrGetInstanceProcAddr(instance, "xrRequestDisplayRefreshRateFB",
                              reinterpret_cast<PFN_xrVoidFunction*>(&reqRate));
        if (reqRate) {
            XrResult rr = reqRate(session, 90.0f);
            LOGI("Requested 90Hz display refresh rate: res=%d", static_cast<int>(rr));
        }
    }
    // Request sustained high CPU/GPU clocks so GPU MiDaS depth inference matches 30fps video smoothly
    if (hasPerfSettingsExt) {
        PFN_xrPerfSettingsSetPerformanceLevelEXT setPerf = nullptr;
        xrGetInstanceProcAddr(instance, "xrPerfSettingsSetPerformanceLevelEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&setPerf));
        if (setPerf) {
            XrResult rc = setPerf(session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
            XrResult rg = setPerf(session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
            LOGI("Requested SUSTAINED_HIGH perf level: cpu=%d gpu=%d", static_cast<int>(rc), static_cast<int>(rg));
        }
    }

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
    XrSpace appSpace = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateReferenceSpace(session, &spaceInfo, &appSpace))) {
        LOGE("Unable to create cinema reference space");
        xrDestroySession(session); xrDestroyInstance(instance); closeEgl(); gVm->DetachCurrentThread(); return;
    }
    auto closeSession = [&] {
        xrDestroySpace(appSpace);
        xrDestroySession(session);
        xrDestroyInstance(instance);
        closeEgl();
        gVm->DetachCurrentThread();
    };
    uint32_t formatCount = 0;
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, 0, &formatCount, nullptr)) || !formatCount) {
        closeSession(); return;
    }
    std::vector<int64_t> formats(formatCount);
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, formatCount, &formatCount, formats.data()))) {
        closeSession(); return;
    }
    int64_t format = GL_SRGB8_ALPHA8;
    if (std::find(formats.begin(), formats.end(), format) == formats.end()) format = GL_RGBA8;
    if (std::find(formats.begin(), formats.end(), format) == formats.end()) {
        LOGE("No compatible RGBA swapchain format"); closeSession(); return;
    }

    uint32_t viewCount = 0;
    if (XR_FAILED(xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr)) || viewCount != 2) {
        LOGE("Stereo view configuration unavailable"); closeSession(); return;
    }
    std::vector<XrViewConfigurationView> viewConfigs(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    if (XR_FAILED(xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, viewCount, &viewCount, viewConfigs.data())) || viewCount != 2) {
        closeSession(); return;
    }

    std::vector<XrSwapchain> swapchains(viewCount);
    std::vector<std::vector<XrSwapchainImageOpenGLESKHR>> swapImages(viewCount);
    auto failSwapchains = [&] {
        LOGE("Cinema swapchain setup failed");
        for (auto sc : swapchains) if (sc != XR_NULL_HANDLE) xrDestroySwapchain(sc);
        closeSession();
    };
    for (uint32_t i = 0; i < viewCount; ++i) {
        // Supersample Quest 3 eye swapchain (~1.10x, capped at 2304) for crisp detail inside 90Hz 11.1ms GPU budget
        const uint32_t targetW = std::min<uint32_t>(
            std::min<uint32_t>(viewConfigs[i].maxImageRectWidth, 2304u),
            static_cast<uint32_t>(viewConfigs[i].recommendedImageRectWidth * 1.10f)
        );
        const uint32_t targetH = std::min<uint32_t>(
            std::min<uint32_t>(viewConfigs[i].maxImageRectHeight, 2304u),
            static_cast<uint32_t>(viewConfigs[i].recommendedImageRectHeight * 1.10f)
        );
        viewConfigs[i].recommendedImageRectWidth = targetW;
        viewConfigs[i].recommendedImageRectHeight = targetH;
        XrSwapchainCreateInfo scInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        scInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        scInfo.format = format;
        scInfo.sampleCount = 1;
        scInfo.width = targetW;
        scInfo.height = targetH;
        scInfo.faceCount = 1;
        scInfo.arraySize = 1;
        scInfo.mipCount = 1;
        if (XR_FAILED(xrCreateSwapchain(session, &scInfo, &swapchains[i]))) { failSwapchains(); return; }

        uint32_t imgCount = 0;
        if (XR_FAILED(xrEnumerateSwapchainImages(swapchains[i], 0, &imgCount, nullptr)) || !imgCount) { failSwapchains(); return; }
        swapImages[i].resize(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        if (XR_FAILED(xrEnumerateSwapchainImages(swapchains[i], imgCount, &imgCount,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(swapImages[i].data())))) { failSwapchains(); return; }
    }

    GLuint fbo = 0, vao = 0, vbo = 0;
    glGenFramebuffers(1, &fbo);
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);

    VideoSurface video(env, videoTex);
    FrameSampler sampler;
    sampler.init(env);
    CinemaActions actions;
    actions.init(instance, session);
    HandGestures hands;
    hands.init(env, instance, session, hasHandExt);
    gVideoTexId.store(static_cast<int>(videoTex));
    bool depthReady = false;
    bool sessionRunning = false;
    bool focused = false;
    LOGI("OpenXR Stereo Cinema loop started (%u views)", viewCount);

    while (gRunning.load()) {
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto* st = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                focused = st->state == XR_SESSION_STATE_FOCUSED;
                if (st->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    sessionRunning = XR_SUCCEEDED(xrBeginSession(session, &bi));
                } else if (st->state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(session);
                    sessionRunning = false;
                } else if (st->state == XR_SESSION_STATE_EXITING || st->state == XR_SESSION_STATE_LOSS_PENDING) {
                    gRunning.store(false);
                }
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }

        if (!gRunning.load()) break;
        if (!sessionRunning) {
            video.tick();
            actions.tick(session, appSpace, 0, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // Upload latest AI depth map if available
        {
            std::unique_lock<std::mutex> lk(gDepthMutex, std::try_to_lock);
            if (lk && gDepthDirty && !gDepthStaging.empty()) {
                glBindTexture(GL_TEXTURE_2D, depthTex);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, gDepthW, gDepthH, 0, GL_RED, GL_UNSIGNED_BYTE, gDepthStaging.data());
                gDepthDirty = false;
                depthReady = true;
            }
        }
        // Upload latest VR picker texture if available
        {
            std::unique_lock<std::mutex> lk(gPickerMutex, std::try_to_lock);
            if (lk && gPickerDirty && !gPickerStaging.empty()) {
                glBindTexture(GL_TEXTURE_2D, pickerTex);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gPickerW, gPickerH, 0, GL_RGBA, GL_UNSIGNED_BYTE, gPickerStaging.data());
                gPickerDirty = false;
                hands.pickerTexReady = true;
            }
        }
        // Upload latest YouTube VR HUD texture if available
        {
            std::unique_lock<std::mutex> lk(gHudMutex, std::try_to_lock);
            if (lk && gHudDirty && !gHudStaging.empty()) {
                glBindTexture(GL_TEXTURE_2D, hudTex);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, gHudW, gHudH, 0, GL_RGBA, GL_UNSIGNED_BYTE, gHudStaging.data());
                gHudDirty = false;
                hands.hudTexReady = true;
            }
        }

        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        if (XR_FAILED(xrWaitFrame(session, &waitInfo, &frameState))) continue;

        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        if (XR_FAILED(xrBeginFrame(session, &beginInfo))) continue;
        actions.tick(session, appSpace, frameState.predictedDisplayTime, focused);
        hands.tick(env, appSpace, frameState.predictedDisplayTime, focused, actions.ctrlL, actions.ctrlR);
        const bool newFrame = video.tick();
        sampler.tick(video, newFrame);

        std::vector<XrCompositionLayerProjectionView> projViews(viewCount, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
        std::vector<XrView> views(viewCount, {XR_TYPE_VIEW});
        XrViewState viewState{XR_TYPE_VIEW_STATE};
        XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = frameState.predictedDisplayTime;
        locateInfo.space = appSpace;
        uint32_t outCount = 0;
        const XrResult located = xrLocateViews(session, &locateInfo, &viewState, viewCount, &outCount, views.data());
        bool render = frameState.shouldRender && XR_SUCCEEDED(located) && outCount == viewCount && viewCount > 0 &&
            (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) &&
            (viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT);

        // One geometry/control snapshot for both eyes.
        const auto verts = cinema::mesh(gScreenDist.load(), gScreenWidth.load(), gCurvedScreen.load());
        const float strength = gDepthStrength.load();
        const bool mode3d = depthReady && gMode3d.load();
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts.data(), GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));

        if (render) {
            for (uint32_t i = 0; i < viewCount; ++i) {
                uint32_t imgIdx = 0;
                XrSwapchainImageAcquireInfo acq{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                if (XR_FAILED(xrAcquireSwapchainImage(swapchains[i], &acq, &imgIdx))) { render = false; break; }
                XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = XR_INFINITE_DURATION;
                if (XR_FAILED(xrWaitSwapchainImage(swapchains[i], &wi))) { render = false; break; }

                const int w = static_cast<int>(viewConfigs[i].recommendedImageRectWidth);
                const int h = static_cast<int>(viewConfigs[i].recommendedImageRectHeight);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, swapImages[i][imgIdx].image, 0);
                glViewport(0, 0, w, h);
                glClearColor(0.02f, 0.02f, 0.04f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);

                Mat4 proj = mat4FromFov(views[i].fov, 0.1f, 50.0f);
                Mat4 view = mat4ViewFromPose(views[i].pose);
                Mat4 mvp = mat4Multiply(proj, view);

                glUseProgram(prog);
                glUniformMatrix4fv(locMvp, 1, GL_FALSE, mvp.m);
                glUniform1f(locEye, i == 0 ? -1.0f : 1.0f);
                glUniform1f(locStrength, strength);
                glUniform1i(locMode3d, mode3d ? 1 : 0);
                glUniformMatrix4fv(locTransform, 1, GL_FALSE, video.transform);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex);
                glUniform1i(locVideo, 0);

                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, depthTex);
                glUniform1i(locDepth, 1);

                glBindVertexArray(vao);
                if (video.ready) glDrawArrays(GL_TRIANGLE_STRIP, 0, cinema::kVertexCount);
                hands.render(mvp.m, gScreenDist.load(), gScreenWidth.load(), pickerTex, hudTex);
                glFlush();

                XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                if (XR_FAILED(xrReleaseSwapchainImage(swapchains[i], &rel))) { render = false; break; }

                projViews[i].pose = views[i].pose;
                projViews[i].fov = views[i].fov;
                projViews[i].subImage.swapchain = swapchains[i];
                projViews[i].subImage.imageRect = {{0, 0}, {w, h}};
            }
        }

        XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        layer.space = appSpace;
        layer.viewCount = viewCount;
        layer.views = projViews.data();
        const XrCompositionLayerBaseHeader* layers[] = {
            reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)
        };

        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = render ? 1 : 0;
        endInfo.layers = render ? layers : nullptr;
        xrEndFrame(session, &endInfo);
    }

    gVideoTexId.store(0);
    hands.close();
    sampler.close();
    video.close();
    for (auto sc : swapchains) xrDestroySwapchain(sc);
    xrDestroySpace(appSpace);
    xrDestroySession(session);
    actions.close();
    xrDestroyInstance(instance);
    glDeleteFramebuffers(1, &fbo);
    glDeleteVertexArrays(1, &vao);
    glDeleteBuffers(1, &vbo);
    glDeleteProgram(prog);
    glDeleteTextures(1, &videoTex);
    glDeleteTextures(1, &depthTex);
    glDeleteTextures(1, &pickerTex);
    glDeleteTextures(1, &hudTex);
    closeEgl();
    gVm->DetachCurrentThread();
}

} // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeStart(JNIEnv* env, jobject bridge, jobject activity) {
    std::lock_guard<std::mutex> lifecycle(gLifecycleMutex);
    if (gRunning.load()) return JNI_TRUE;
    if (gXrThread.joinable()) gXrThread.join();
    if (gActivity) env->DeleteGlobalRef(gActivity);
    if (gBridge) env->DeleteGlobalRef(gBridge);
    gActivity = env->NewGlobalRef(activity);
    gBridge = env->NewGlobalRef(bridge);
    gVideoFrameDirty.store(false);
    gRunning.store(true);
    gXrThread = std::thread([] { runOpenXrLoop(); gVideoTexId.store(0); gRunning.store(false); });
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeStop(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lifecycle(gLifecycleMutex);
    gSamplingEnabled.store(false);
    ++gSamplingEpoch;
    gRunning.store(false);
    if (gXrThread.joinable()) gXrThread.join();
    if (gBridge) { env->DeleteGlobalRef(gBridge); gBridge = nullptr; }
    { std::lock_guard<std::mutex> lock(gSurfaceMutex); gSurfaceRequested = false; ++gSurfaceGeneration; }
    { std::lock_guard<std::mutex> lock(gDepthMutex); gDepthStaging.clear(); gDepthDirty = false; }
    if (gActivity) {
        env->DeleteGlobalRef(gActivity);
        gActivity = nullptr;
    }
    gVideoTexId.store(0);
}

JNIEXPORT jint JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeGetVideoTextureId(JNIEnv*, jobject) {
    return gVideoTexId.load();
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeUploadDepthMap(
    JNIEnv* env, jobject, jint width, jint height, jbyteArray data) {
    if (!data || width <= 0 || height <= 0 || width > 4096 || height > 4096) return;
    jsize len = env->GetArrayLength(data);
    if (static_cast<int64_t>(width) * height != len) return;
    std::lock_guard<std::mutex> lk(gDepthMutex);
    gDepthW = width;
    gDepthH = height;
    gDepthStaging.resize(static_cast<size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(gDepthStaging.data()));
    gDepthDirty = true;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetPlayingState(JNIEnv*, jobject, jboolean playing) {
    gIsPlaying.store(playing == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetQualityTier(JNIEnv*, jobject, jint tier) {
    gQualityTier.store(tier);
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeUploadPickerRgba(
    JNIEnv* env, jobject, jint width, jint height, jbyteArray rgba) {
    if (!rgba || width <= 0 || height <= 0 || width > 2048 || height > 2048) return;
    jsize len = env->GetArrayLength(rgba);
    if (static_cast<int64_t>(width) * height * 4 != len) return;
    std::lock_guard<std::mutex> lk(gPickerMutex);
    gPickerW = width;
    gPickerH = height;
    gPickerStaging.resize(static_cast<size_t>(len));
    env->GetByteArrayRegion(rgba, 0, len, reinterpret_cast<jbyte*>(gPickerStaging.data()));
    gPickerDirty = true;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetPickerVisible(JNIEnv*, jobject, jboolean visible) {
    gPickerVisible.store(visible == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeUploadHudRgba(
    JNIEnv* env, jobject, jint width, jint height, jbyteArray rgba) {
    if (!rgba || width <= 0 || height <= 0 || width > 2048 || height > 1024) return;
    jsize len = env->GetArrayLength(rgba);
    if (static_cast<int64_t>(width) * height * 4 != len) return;
    std::lock_guard<std::mutex> lk(gHudMutex);
    gHudW = width;
    gHudH = height;
    gHudStaging.resize(static_cast<size_t>(len));
    env->GetByteArrayRegion(rgba, 0, len, reinterpret_cast<jbyte*>(gHudStaging.data()));
    gHudDirty = true;
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeIsHudVisible(JNIEnv*, jobject) {
    return gHudVisible.load() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeIsPickerVisible(JNIEnv*, jobject) {
    return gPickerVisible.load() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetKeyboardVisible(JNIEnv*, jobject, jboolean visible) {
    gKeyboardVisible.store(visible == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeIsKeyboardVisible(JNIEnv*, jobject) {
    return gKeyboardVisible.load() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jfloat JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeGetScreenWidth(JNIEnv*, jobject) {
    return gScreenWidth.load();
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeGetCurvedScreen(JNIEnv*, jobject) {
    return gCurvedScreen.load() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSet3dParams(
    JNIEnv*, jobject, jboolean enabled, jfloat strength) {
    gMode3d.store(enabled == JNI_TRUE);
    gDepthStrength.store(cinema::strength(strength));
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetScreenGeometry(
    JNIEnv*, jobject, jfloat distanceMeters, jfloat widthMeters) {
    if (std::isfinite(distanceMeters)) gScreenDist.store(std::clamp(distanceMeters, 1.0f, 15.0f));
    if (std::isfinite(widthMeters)) gScreenWidth.store(std::clamp(widthMeters, 0.5f, 10.0f));
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeNotifyVideoFrameAvailable(JNIEnv*, jobject) {
    gVideoFrameDirty.store(true);
}

JNIEXPORT jobject JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeRegisterVideoSurfaceTexture(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(gSurfaceMutex);
    if (!gRunning.load()) return nullptr;
    gSurfaceRequested = true;
    if (gSurface && gPublishedGeneration == gSurfaceGeneration)
        return env->NewLocalRef(gSurface);
    return nullptr;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeReleaseVideoSurfaceTexture(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(gSurfaceMutex);
    gSurfaceRequested = false;
    ++gSurfaceGeneration;
    gVideoFrameDirty.store(false);
}
JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetCurvedScreen(JNIEnv*, jobject, jboolean enabled) {
    gCurvedScreen.store(enabled == JNI_TRUE);
}
JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeGetMode3d(JNIEnv*, jobject) {
    return gMode3d.load() ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jfloat JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeGetDepthStrength(JNIEnv*, jobject) {
    return gDepthStrength.load();
}
JNIEXPORT jlong JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetFrameSamplingEnabled(JNIEnv*, jobject, jboolean enabled) {
    gSamplingEnabled.store(false);
    const auto epoch = ++gSamplingEpoch;
    gSamplingEnabled.store(enabled == JNI_TRUE);
    return static_cast<jlong>(epoch);
}

} // extern "C"
