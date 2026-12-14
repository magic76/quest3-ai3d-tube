#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// All GL and SurfaceTexture operations run on the current XR EGL context.
std::mutex gSurfaceMutex;
bool gSurfaceRequested = false;
uint64_t gSurfaceGeneration = 0;
uint64_t gPublishedGeneration = 0;
jobject gSurface = nullptr; // global reference, protected by gSurfaceMutex
jobject gBridge = nullptr;  // global reference, nativeStart -> joined nativeStop
std::atomic<bool> gSamplingEnabled{false};
std::atomic<uint64_t> gSamplingEpoch{0};
std::atomic<bool> gCurvedScreen{false};

bool clearJavaException(JNIEnv* env, const char* operation) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    LOGE("Java exception during %s", operation);
    return true;
}

struct VideoSurface {
    JNIEnv* env;
    GLuint texture;
    jclass cls = nullptr;
    jmethodID ctor = nullptr, update = nullptr, matrix = nullptr, timestamp = nullptr, release = nullptr;
    jfloatArray matrixArray = nullptr;
    float transform[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    jlong timestampNs = 0;
    bool ready = false;

    VideoSurface(JNIEnv* e, GLuint t) : env(e), texture(t) {
        cls = env->FindClass("android/graphics/SurfaceTexture");
        if (clearJavaException(env, "SurfaceTexture class") || !cls) return;
        ctor = env->GetMethodID(cls, "<init>", "(I)V");
        update = env->GetMethodID(cls, "updateTexImage", "()V");
        matrix = env->GetMethodID(cls, "getTransformMatrix", "([F)V");
        timestamp = env->GetMethodID(cls, "getTimestamp", "()J");
        release = env->GetMethodID(cls, "release", "()V");
        if (clearJavaException(env, "SurfaceTexture methods")) return;
        matrixArray = env->NewFloatArray(16);
        clearJavaException(env, "SurfaceTexture matrix allocation");
    }

    void releaseLocked() {
        if (gSurface) {
            env->CallVoidMethod(gSurface, release);
            clearJavaException(env, "SurfaceTexture.release");
            env->DeleteGlobalRef(gSurface);
            gSurface = nullptr;
        }
        ready = false;
        timestampNs = 0;
    }

    // Never wait for a Java registration caller on the XR thread.
    // Returns true only for a newly latched, usable frame.
    bool tick() {
        std::unique_lock<std::mutex> lock(gSurfaceMutex, std::try_to_lock);
        if (!lock || !matrixArray || !ctor || !update || !matrix || !timestamp || !release) return false;
        if (gSurface && (!gSurfaceRequested || gPublishedGeneration != gSurfaceGeneration)) {
            releaseLocked();
        }
        if (!gSurfaceRequested) return false;
        if (!gSurface) {
            jobject local = env->NewObject(cls, ctor, static_cast<jint>(texture));
            if (clearJavaException(env, "SurfaceTexture constructor") || !local) {
                gSurfaceRequested = false;
                return false;
            }
            gSurface = env->NewGlobalRef(local);
            env->DeleteLocalRef(local);
            if (clearJavaException(env, "SurfaceTexture global ref") || !gSurface) return false;
            gPublishedGeneration = gSurfaceGeneration;
            // Producer has not yet attached: wait for its actual notification.
            gVideoFrameDirty.store(false);
            return false;
        }
        if (!gVideoFrameDirty.exchange(false)) return false;
        env->CallVoidMethod(gSurface, update);
        if (clearJavaException(env, "SurfaceTexture.updateTexImage")) return false;
        env->CallVoidMethod(gSurface, matrix, matrixArray);
        if (clearJavaException(env, "SurfaceTexture.getTransformMatrix")) return false;
        float next[16];
        env->GetFloatArrayRegion(matrixArray, 0, 16, next);
        if (clearJavaException(env, "SurfaceTexture matrix read")) return false;
        const jlong ts = env->CallLongMethod(gSurface, timestamp);
        if (clearJavaException(env, "SurfaceTexture.getTimestamp")) return false;
        std::memcpy(transform, next, sizeof(transform));
        timestampNs = ts;
        ready = true;
        return true;
    }

    void close() {
        std::lock_guard<std::mutex> lock(gSurfaceMutex);
        releaseLocked();
        gSurfaceRequested = false;
        ++gSurfaceGeneration;
        if (matrixArray) env->DeleteLocalRef(matrixArray);
        if (cls) env->DeleteLocalRef(cls);
    }
};

struct FrameSampler {
    static constexpr int kSize = 256;
    static constexpr int kBytes = kSize * kSize * 4;
    GLuint program = 0, fbo = 0, rgba = 0, pbo = 0, vao = 0;
    GLsync fence = nullptr;
    GLint matrix = -1;
    jmethodID callback = nullptr;
    jlong pendingTimestamp = 0;
    uint64_t pendingGeneration = 0;
    std::chrono::steady_clock::time_point last{};
    bool usable = false;
    uint64_t pendingEpoch = 0;
    std::mutex dispatchMutex;
    std::condition_variable dispatchCv;
    std::array<jbyte, kBytes> dispatchBytes{};
    bool dispatchBusy = false, dispatchStop = false;
    jlong dispatchTimestamp = 0;
    uint64_t dispatchEpoch = 0;
    std::thread worker;

    void init(JNIEnv* env) {
        if (!gBridge) return;
        jclass bridgeClass = env->GetObjectClass(gBridge);
        callback = env->GetMethodID(bridgeClass, "onNativeVideoFrame", "([BJJ)V");
        env->DeleteLocalRef(bridgeClass);
        if (clearJavaException(env, "frame callback lookup") || !callback) return;
        GLuint vs = compileShader(GL_VERTEX_SHADER, kSampleVertexShader);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kSampleFragmentShader);
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) { LOGE("Frame sampler shader link failed"); return; }
        matrix = glGetUniformLocation(program, "uVideoTransform");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uVideoTex"), 0);
        glGenTextures(1, &rgba);
        glBindTexture(GL_TEXTURE_2D, rgba);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kSize, kSize);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rgba, 0);
        usable = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glGenBuffers(1, &pbo);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_PACK_BUFFER, kBytes, nullptr, GL_STREAM_READ);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glGenVertexArrays(1, &vao);
        if (usable) worker = std::thread([this] { dispatchLoop(); });
    }

    void dispatchLoop() {
        JNIEnv* env = nullptr;
        if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        // Reuse ONE persistent jbyteArray across frames to eliminate 7MB/s GC churn
        jbyteArray reusableBytes = env->NewByteArray(kBytes);
        clearJavaException(env, "reusable sample array");
        for (;;) {
            std::unique_lock<std::mutex> lock(dispatchMutex);
            dispatchCv.wait(lock, [this] { return dispatchStop || dispatchBusy; });
            if (dispatchStop) break;
            const jlong ts = dispatchTimestamp;
            const uint64_t epoch = dispatchEpoch;
            lock.unlock();
            // Buffer remains exclusively owned by this worker until busy clears.
            if (reusableBytes && gSamplingEnabled.load() && epoch == gSamplingEpoch.load()) {
                env->SetByteArrayRegion(reusableBytes, 0, kBytes, dispatchBytes.data());
                if (!clearJavaException(env, "sample copy")) {
                    env->CallVoidMethod(gBridge, callback, reusableBytes, ts, static_cast<jlong>(epoch));
                    clearJavaException(env, "sample dispatch");
                }
            }
            lock.lock();
            dispatchBusy = false;
        }
        if (reusableBytes) env->DeleteLocalRef(reusableBytes);
        gVm->DetachCurrentThread();
    }

    void tick(const VideoSurface& video, bool newFrame) {
        if (!usable) return;
        bool enabled = gSamplingEnabled.load();
        if (fence) {
            // Zero timeout: never wait for GPU readback on the XR thread.
            GLenum status = glClientWaitSync(fence, 0, 0);
            if (status == GL_TIMEOUT_EXPIRED) return;
            glDeleteSync(fence);
            fence = nullptr;
            if (status == GL_WAIT_FAILED) { usable = false; return; }
            if (enabled && video.ready && pendingGeneration == gPublishedGeneration &&
                pendingEpoch == gSamplingEpoch.load()) {
                std::unique_lock<std::mutex> lock(dispatchMutex, std::try_to_lock);
                if (lock && !dispatchBusy) {
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
                    const void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, kBytes, GL_MAP_READ_BIT);
                    if (data) {
                        std::memcpy(dispatchBytes.data(), data, kBytes);
                        if (glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE) {
                            dispatchTimestamp = pendingTimestamp;
                            dispatchEpoch = pendingEpoch;
                            dispatchBusy = true;
                            dispatchCv.notify_one();
                        }
                    }
                    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
                }
            }
        }
        auto now = std::chrono::steady_clock::now();
        if (!enabled || !newFrame || !video.ready ||
            now - last < std::chrono::milliseconds(30)) return;
        {
            std::unique_lock<std::mutex> lock(dispatchMutex, std::try_to_lock);
            if (!lock || dispatchBusy) return;
        }
        last = now;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, kSize, kSize);
        glUseProgram(program);
        glUniformMatrix4fv(matrix, 1, GL_FALSE, video.transform);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, video.texture);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        if (!fence) usable = false;
        pendingTimestamp = video.timestampNs;
        pendingGeneration = gPublishedGeneration;
        pendingEpoch = gSamplingEpoch.load();
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glFlush();
    }

    void close() {
        { std::lock_guard<std::mutex> lock(dispatchMutex); dispatchStop = true; }
        dispatchCv.notify_one();
        if (worker.joinable()) worker.join();
        if (fence) glDeleteSync(fence);
        glDeleteBuffers(1, &pbo);
        glDeleteVertexArrays(1, &vao);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &rgba);
        if (program) glDeleteProgram(program);
    }
};
