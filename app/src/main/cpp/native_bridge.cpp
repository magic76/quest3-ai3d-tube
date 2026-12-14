#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "shaders.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AI3DTubeXR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "AI3DTubeXR", __VA_ARGS__)

namespace {

JavaVM* gVm = nullptr;
jobject gActivity = nullptr;

std::atomic<bool> gRunning{false};
std::atomic<int> gVideoTexId{0};
std::atomic<bool> gMode3d{true};
std::atomic<float> gDepthStrength{0.025f};
std::atomic<float> gScreenDist{3.2f};
std::atomic<float> gScreenWidth{3.6f};
std::atomic<bool> gVideoFrameDirty{false};

std::mutex gDepthMutex;
std::vector<uint8_t> gDepthStaging;
int gDepthW = 256;
int gDepthH = 256;
bool gDepthDirty = false;

std::thread gXrThread;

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

void runOpenXrLoop() {
    JNIEnv* env = nullptr;
    if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
        LOGE("Failed to attach XR thread to JVM");
        return;
    }

    // 1. Initialize EGL context for OpenXR OpenGL ES
    EGLDisplay eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(eglDisplay, nullptr, nullptr);
    const EGLint cfgAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig eglConfig = nullptr;
    EGLint numCfg = 0;
    eglChooseConfig(eglDisplay, cfgAttribs, &eglConfig, 1, &numCfg);

    const EGLint ctxAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext eglContext = eglCreateContext(eglDisplay, eglConfig, EGL_NO_CONTEXT, ctxAttribs);
    const EGLint pbAttribs[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLSurface eglSurface = eglCreatePbufferSurface(eglDisplay, eglConfig, pbAttribs);
    eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);

    // 2. Create GL_TEXTURE_EXTERNAL_OES for ExoPlayer + R8 depth texture
    GLuint videoTex = 0, depthTex = 0;
    glGenTextures(1, &videoTex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gVideoTexId.store(static_cast<int>(videoTex));

    glGenTextures(1, &depthTex);
    glBindTexture(GL_TEXTURE_2D, depthTex);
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

    GLint locMvp = glGetUniformLocation(prog, "uMvp");
    GLint locVideo = glGetUniformLocation(prog, "uVideoTex");
    GLint locDepth = glGetUniformLocation(prog, "uDepthTex");
    GLint locEye = glGetUniformLocation(prog, "uEyeSign");
    GLint locStrength = glGetUniformLocation(prog, "uDepthStrength");
    GLint locMode3d = glGetUniformLocation(prog, "uMode3d");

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

    const char* exts[] = { XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME };
    XrInstanceCreateInfo instInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(instInfo.applicationInfo.applicationName, "AI3DTube");
    instInfo.applicationInfo.applicationVersion = 1;
    std::strcpy(instInfo.applicationInfo.engineName, "AI3DTubeXR");
    instInfo.applicationInfo.engineVersion = 1;
    instInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    instInfo.enabledExtensionCount = 1;
    instInfo.enabledExtensionNames = exts;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateInstance(&instInfo, &instance))) {
        LOGE("xrCreateInstance failed (likely running on non-VR device)");
        gVm->DetachCurrentThread();
        return;
    }

    XrSystemGetInfo sysInfo{XR_TYPE_SYSTEM_GET_INFO};
    sysInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    if (XR_FAILED(xrGetSystem(instance, &sysInfo, &systemId))) {
        LOGE("xrGetSystem failed");
        xrDestroyInstance(instance);
        gVm->DetachCurrentThread();
        return;
    }

    PFN_xrGetOpenGLESGraphicsRequirementsKHR getReqs = nullptr;
    xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&getReqs));
    XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (getReqs) getReqs(instance, systemId, &reqs);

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
        gVm->DetachCurrentThread();
        return;
    }

    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
    XrSpace appSpace = XR_NULL_HANDLE;
    xrCreateReferenceSpace(session, &spaceInfo, &appSpace);

    uint32_t viewCount = 0;
    xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr);
    std::vector<XrViewConfigurationView> viewConfigs(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, viewCount, &viewCount, viewConfigs.data());

    std::vector<XrSwapchain> swapchains(viewCount);
    std::vector<std::vector<XrSwapchainImageOpenGLESKHR>> swapImages(viewCount);
    for (uint32_t i = 0; i < viewCount; ++i) {
        XrSwapchainCreateInfo scInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        scInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        scInfo.format = GL_SRGB8_ALPHA8;
        scInfo.sampleCount = 1;
        scInfo.width = viewConfigs[i].recommendedImageRectWidth;
        scInfo.height = viewConfigs[i].recommendedImageRectHeight;
        scInfo.faceCount = 1;
        scInfo.arraySize = 1;
        scInfo.mipCount = 1;
        xrCreateSwapchain(session, &scInfo, &swapchains[i]);

        uint32_t imgCount = 0;
        xrEnumerateSwapchainImages(swapchains[i], 0, &imgCount, nullptr);
        swapImages[i].resize(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        xrEnumerateSwapchainImages(swapchains[i], imgCount, &imgCount,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(swapImages[i].data()));
    }

    GLuint fbo = 0, vao = 0, vbo = 0;
    glGenFramebuffers(1, &fbo);
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);

    bool sessionRunning = false;
    LOGI("OpenXR Stereo Cinema loop started (%u views)", viewCount);

    while (gRunning.load()) {
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto* st = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                if (st->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    xrBeginSession(session, &bi);
                    sessionRunning = true;
                } else if (st->state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(session);
                    sessionRunning = false;
                } else if (st->state == XR_SESSION_STATE_EXITING || st->state == XR_SESSION_STATE_LOSS_PENDING) {
                    gRunning.store(false);
                }
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }

        if (!sessionRunning) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // Upload latest AI depth map if available
        {
            std::lock_guard<std::mutex> lk(gDepthMutex);
            if (gDepthDirty && !gDepthStaging.empty()) {
                glBindTexture(GL_TEXTURE_2D, depthTex);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, gDepthW, gDepthH, 0, GL_RED, GL_UNSIGNED_BYTE, gDepthStaging.data());
                gDepthDirty = false;
            }
        }

        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        if (XR_FAILED(xrWaitFrame(session, &waitInfo, &frameState))) continue;

        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        xrBeginFrame(session, &beginInfo);

        std::vector<XrCompositionLayerProjectionView> projViews(viewCount, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
        std::vector<XrView> views(viewCount, {XR_TYPE_VIEW});
        XrViewState viewState{XR_TYPE_VIEW_STATE};
        XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = frameState.predictedDisplayTime;
        locateInfo.space = appSpace;
        uint32_t outCount = 0;
        xrLocateViews(session, &locateInfo, &viewState, viewCount, &outCount, views.data());

        // Cinema quad geometry (16:9 centered at z = -gScreenDist)
        const float halfW = gScreenWidth.load() * 0.5f;
        const float halfH = halfW * (9.0f / 16.0f);
        const float z = -gScreenDist.load();
        const float quadVerts[] = {
            -halfW, -halfH, z, 0.0f, 1.0f,
             halfW, -halfH, z, 1.0f, 1.0f,
            -halfW,  halfH, z, 0.0f, 0.0f,
             halfW,  halfH, z, 1.0f, 0.0f,
        };
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quadVerts), quadVerts, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));

        if (frameState.shouldRender) {
            for (uint32_t i = 0; i < viewCount; ++i) {
                uint32_t imgIdx = 0;
                XrSwapchainImageAcquireInfo acq{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                xrAcquireSwapchainImage(swapchains[i], &acq, &imgIdx);
                XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(swapchains[i], &wi);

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
                glUniform1f(locStrength, gDepthStrength.load());
                glUniform1i(locMode3d, gMode3d.load() ? 1 : 0);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_EXTERNAL_OES, videoTex);
                glUniform1i(locVideo, 0);

                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, depthTex);
                glUniform1i(locDepth, 1);

                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

                XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(swapchains[i], &rel);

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
        endInfo.layerCount = frameState.shouldRender ? 1 : 0;
        endInfo.layers = layers;
        xrEndFrame(session, &endInfo);
    }

    for (auto sc : swapchains) xrDestroySwapchain(sc);
    xrDestroySpace(appSpace);
    xrDestroySession(session);
    xrDestroyInstance(instance);
    glDeleteFramebuffers(1, &fbo);
    glDeleteVertexArrays(1, &vao);
    glDeleteBuffers(1, &vbo);
    glDeleteProgram(prog);
    glDeleteTextures(1, &videoTex);
    glDeleteTextures(1, &depthTex);
    eglDestroySurface(eglDisplay, eglSurface);
    eglDestroyContext(eglDisplay, eglContext);
    eglTerminate(eglDisplay);
    gVm->DetachCurrentThread();
}

} // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT jboolean JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeStart(JNIEnv* env, jobject, jobject activity) {
    if (gRunning.exchange(true)) return JNI_TRUE;
    if (gActivity) env->DeleteGlobalRef(gActivity);
    gActivity = env->NewGlobalRef(activity);
    gXrThread = std::thread(runOpenXrLoop);
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeStop(JNIEnv* env, jobject) {
    gRunning.store(false);
    if (gXrThread.joinable()) gXrThread.join();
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
    jsize len = env->GetArrayLength(data);
    std::lock_guard<std::mutex> lk(gDepthMutex);
    gDepthW = width;
    gDepthH = height;
    gDepthStaging.resize(static_cast<size_t>(len));
    env->GetByteArrayRegion(data, 0, len, reinterpret_cast<jbyte*>(gDepthStaging.data()));
    gDepthDirty = true;
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSet3dParams(
    JNIEnv*, jobject, jboolean enabled, jfloat strength) {
    gMode3d.store(enabled == JNI_TRUE);
    gDepthStrength.store(strength);
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeSetScreenGeometry(
    JNIEnv*, jobject, jfloat distanceMeters, jfloat widthMeters) {
    gScreenDist.store(distanceMeters);
    gScreenWidth.store(widthMeters);
}

JNIEXPORT void JNICALL
Java_com_magic76_ai3dtube_xr_NativeXrBridge_nativeNotifyVideoFrameAvailable(JNIEnv*, jobject) {
    gVideoFrameDirty.store(true);
}

} // extern "C"
