#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// Native Meta Quest 3 Hand Tracking Gestures + 3D Stereo Hand Skeleton & Aim Ray Visualizer!
// - Both hands rendered as glowing 3D bone lines + fingertip/pinch orbs in stereo space
// - Right index quick pinch (< 0.65s, < 7cm move): toggle 2D / 3D
// - Right index pinch + vertical drag (> 7cm): adjust 3D depth strength (0.00..0.08)
// - Left index quick pinch (< 0.65s, < 7cm move): play / pause
// - Left index pinch + horizontal drag (> 7cm): adjust cinema screen width (2.0m..6.0m)

static const char* kHandVertexShader = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
uniform mat4 uMvp;
uniform float uPointSize;
void main() {
    gl_Position = uMvp * vec4(aPos, 1.0);
    gl_PointSize = uPointSize;
}
)GLSL";

static const char* kHandFragmentShader = R"GLSL(#version 300 es
precision highp float;
uniform vec4 uColor;
out vec4 fragColor;
void main() {
    fragColor = uColor;
}
)GLSL";

// Bone pairs connecting XR_HAND_JOINT_* indices (26 joints total)
static constexpr int kHandBones[][2] = {
    // Thumb
    {1, 2}, {2, 3}, {3, 4}, {4, 5},
    // Index
    {1, 6}, {6, 7}, {7, 8}, {8, 9}, {9, 10},
    // Middle
    {1, 11}, {11, 12}, {12, 13}, {13, 14}, {14, 15},
    // Ring
    {1, 16}, {16, 17}, {17, 18}, {18, 19}, {19, 20},
    // Little
    {1, 21}, {21, 22}, {22, 23}, {23, 24}, {24, 25},
};

struct HandGestures {
    static constexpr int kActionPlayPause = 1;

    PFN_xrCreateHandTrackerEXT createTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT destroyTracker = nullptr;
    PFN_xrLocateHandJointsEXT locateJoints = nullptr;
    XrHandTrackerEXT leftTracker = XR_NULL_HANDLE;
    XrHandTrackerEXT rightTracker = XR_NULL_HANDLE;
    jmethodID onGestureMethod = nullptr;
    bool enabled = false;

    // Visual hand rendering state
    GLuint prog = 0, vao = 0, vbo = 0;
    GLint locMvp = -1, locColor = -1, locPointSize = -1;

    struct HandVisual {
        bool active = false;
        bool pinching = false;
        XrVector3f joints[XR_HAND_JOINT_COUNT_EXT]{};
        bool jointValid[XR_HAND_JOINT_COUNT_EXT]{};
        bool aimValid = false;
        XrPosef aimPose{};
    };
    HandVisual leftVis;
    HandVisual rightVis;

    struct PinchState {
        bool pinching = false;
        bool dragged = false;
        std::chrono::steady_clock::time_point startTime{};
        float startX = 0.0f;
        float startY = 0.0f;
        float baseValue = 0.0f;
    };
    PinchState leftPinch;
    PinchState rightPinch;

    void init(JNIEnv* env, XrInstance instance, XrSession session, bool hasExt) {
        // Initialize simple 3D line/point shader for hands + HUD bar
        GLuint vs = compileShader(GL_VERTEX_SHADER, kHandVertexShader);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kHandFragmentShader);
        prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glLinkProgram(prog);
        glDeleteShader(vs);
        glDeleteShader(fs);
        locMvp = glGetUniformLocation(prog, "uMvp");
        locColor = glGetUniformLocation(prog, "uColor");
        locPointSize = glGetUniformLocation(prog, "uPointSize");
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);

        if (!hasExt) return;
        if (gBridge) {
            jclass cls = env->GetObjectClass(gBridge);
            onGestureMethod = env->GetMethodID(cls, "onNativeGestureAction", "(I)V");
            env->DeleteLocalRef(cls);
            clearJavaException(env, "gesture callback lookup");
        }
        xrGetInstanceProcAddr(instance, "xrCreateHandTrackerEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&createTracker));
        xrGetInstanceProcAddr(instance, "xrDestroyHandTrackerEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&destroyTracker));
        xrGetInstanceProcAddr(instance, "xrLocateHandJointsEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&locateJoints));
        if (!createTracker || !destroyTracker || !locateJoints) return;

        XrHandTrackerCreateInfoEXT ci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
        ci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        ci.hand = XR_HAND_LEFT_EXT;
        createTracker(session, &ci, &leftTracker);
        ci.hand = XR_HAND_RIGHT_EXT;
        createTracker(session, &ci, &rightTracker);
        enabled = (leftTracker != XR_NULL_HANDLE || rightTracker != XR_NULL_HANDLE);
        if (enabled) LOGI("Quest Hand Tracking + 3D Hand Visualizer enabled (L=%d R=%d)", leftTracker != XR_NULL_HANDLE, rightTracker != XR_NULL_HANDLE);
    }

    void dispatchAction(JNIEnv* env, int action) {
        if (!gBridge || !onGestureMethod) return;
        env->CallVoidMethod(gBridge, onGestureMethod, static_cast<jint>(action));
        clearJavaException(env, "gesture action dispatch");
    }

    void pollHand(JNIEnv* env, XrHandTrackerEXT tracker, XrSpace space, XrTime time, bool isRight) {
        HandVisual& vis = isRight ? rightVis : leftVis;
        vis.active = false;
        vis.pinching = false;
        vis.aimValid = false;
        if (tracker == XR_NULL_HANDLE) return;

        XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
        li.baseSpace = space;
        li.time = time;

        XrHandTrackingAimStateFB aim{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
        XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
        XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
        locs.next = &aim;
        locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
        locs.jointLocations = joints;

        if (XR_FAILED(locateJoints(tracker, &li, &locs)) || !locs.isActive) {
            if (isRight) rightPinch.pinching = false; else leftPinch.pinching = false;
            return;
        }

        vis.active = true;
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
            vis.jointValid[i] = (joints[i].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
            vis.joints[i] = joints[i].pose.position;
        }

        const bool validAim = (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB) != 0;
        vis.aimValid = validAim;
        vis.aimPose = aim.aimPose;

        // Detect pinch via Meta Aim flag OR direct thumb-tip (5) to index-tip (10) distance (< 2.4cm)
        bool isPinch = validAim && ((aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0);
        if (!isPinch && vis.jointValid[5] && vis.jointValid[10]) {
            const float dx = vis.joints[5].x - vis.joints[10].x;
            const float dy = vis.joints[5].y - vis.joints[10].y;
            const float dz = vis.joints[5].z - vis.joints[10].z;
            if (dx * dx + dy * dy + dz * dz < 0.024f * 0.024f) isPinch = true;
        }
        vis.pinching = isPinch;

        const auto& palm = joints[XR_HAND_JOINT_PALM_EXT].pose.position;
        const auto now = std::chrono::steady_clock::now();
        PinchState& st = isRight ? rightPinch : leftPinch;

        if (isPinch && !st.pinching) {
            st.pinching = true;
            st.dragged = false;
            st.startTime = now;
            st.startX = palm.x;
            st.startY = palm.y;
            st.baseValue = isRight ? gDepthStrength.load() : gScreenWidth.load();
        } else if (isPinch && st.pinching) {
            const float dx = palm.x - st.startX;
            const float dy = palm.y - st.startY;
            if (isRight && std::fabs(dy) > 0.07f) {
                st.dragged = true;
                const float next = std::clamp(st.baseValue + dy * 0.14f, 0.0f, 0.08f);
                gDepthStrength.store(next);
            } else if (!isRight && std::fabs(dx) > 0.07f) {
                st.dragged = true;
                const float nextW = std::clamp(st.baseValue + dx * 3.5f, 2.0f, 6.0f);
                gScreenWidth.store(nextW);
            }
        } else if (!isPinch && st.pinching) {
            const float heldSec = std::chrono::duration<float>(now - st.startTime).count();
            if (!st.dragged && heldSec < 0.65f) {
                if (isRight) {
                    const bool next3d = !gMode3d.load();
                    gMode3d.store(next3d);
                    LOGI("Hand gesture: Right pinch -> mode3d=%d", next3d ? 1 : 0);
                } else {
                    LOGI("Hand gesture: Left pinch -> play/pause");
                    dispatchAction(env, kActionPlayPause);
                }
            }
            st.pinching = false;
            st.dragged = false;
        }
    }

    void tick(JNIEnv* env, XrSpace space, XrTime time, bool focused) {
        if (!enabled || !focused) return;
        pollHand(env, leftTracker, space, time, false);
        pollHand(env, rightTracker, space, time, true);
    }

    void drawLinesOrPoints(const float* mvp, const std::vector<float>& pts, GLenum mode, float r, float g, float b, float a, float ptSize) {
        if (pts.empty() || !prog) return;
        glUseProgram(prog);
        glUniformMatrix4fv(locMvp, 1, GL_FALSE, mvp);
        glUniform4f(locColor, r, g, b, a);
        glUniform1f(locPointSize, ptSize);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pts.size() * sizeof(float)), pts.data(), GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
        glDrawArrays(mode, 0, static_cast<GLsizei>(pts.size() / 3));
    }

    void renderHand(const float* mvp, const HandVisual& vis) {
        if (!vis.active) return;
        std::vector<float> bonePts;
        bonePts.reserve(sizeof(kHandBones) / sizeof(kHandBones[0]) * 6);
        for (const auto& pair : kHandBones) {
            const int a = pair[0], b = pair[1];
            if (vis.jointValid[a] && vis.jointValid[b]) {
                bonePts.push_back(vis.joints[a].x); bonePts.push_back(vis.joints[a].y); bonePts.push_back(vis.joints[a].z);
                bonePts.push_back(vis.joints[b].x); bonePts.push_back(vis.joints[b].y); bonePts.push_back(vis.joints[b].z);
            }
        }
        std::vector<float> jointPts;
        jointPts.reserve(XR_HAND_JOINT_COUNT_EXT * 3);
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
            if (vis.jointValid[i]) {
                jointPts.push_back(vis.joints[i].x);
                jointPts.push_back(vis.joints[i].y);
                jointPts.push_back(vis.joints[i].z);
            }
        }

        glLineWidth(3.0f);
        if (vis.pinching) {
            // Bright emerald green when pinching!
            drawLinesOrPoints(mvp, bonePts, GL_LINES, 0.2f, 1.0f, 0.55f, 1.0f, 1.0f);
            drawLinesOrPoints(mvp, jointPts, GL_POINTS, 0.5f, 1.0f, 0.7f, 1.0f, 12.0f);
        } else {
            // Crisp sky blue when open!
            drawLinesOrPoints(mvp, bonePts, GL_LINES, 0.35f, 0.78f, 1.0f, 0.95f, 1.0f);
            drawLinesOrPoints(mvp, jointPts, GL_POINTS, 0.75f, 0.92f, 1.0f, 1.0f, 9.0f);
        }

        // Aim ray from hand forward (1.2m) so user sees pointing direction
        if (vis.aimValid) {
            const auto& q = vis.aimPose.orientation;
            const auto& p = vis.aimPose.position;
            // Forward vector (-Z rotated by quaternion)
            const float fx = -2.0f * (q.x * q.z + q.w * q.y);
            const float fy = -2.0f * (q.y * q.z - q.w * q.x);
            const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
            const float len = 1.4f;
            std::vector<float> ray = { p.x, p.y, p.z, p.x + fx * len, p.y + fy * len, p.z + fz * len };
            drawLinesOrPoints(mvp, ray, GL_LINES, vis.pinching ? 0.2f : 0.45f, vis.pinching ? 1.0f : 0.85f, 1.0f, 0.75f, 1.0f);
        }
    }

    // Minimal 3D HUD indicator bar right below the cinema screen:
    // Left half = 3D Depth Strength fill bar (blue when 3D ON, gray when 2D)
    void renderHudBar(const float* mvp, float screenDist, float screenWidth, bool mode3d, float strength) {
        const float halfH = screenWidth * 0.5f * (9.0f / 16.0f);
        const float barY = -halfH - 0.14f;
        const float barH = 0.045f;
        const float barW = 1.2f;
        const float x0 = -barW * 0.5f;
        const float z = -screenDist + 0.02f;

        // Background track
        std::vector<float> bg = {
            x0, barY, z,  x0 + barW, barY, z,  x0, barY + barH, z,
            x0 + barW, barY, z,  x0 + barW, barY + barH, z,  x0, barY + barH, z
        };
        drawLinesOrPoints(mvp, bg, GL_TRIANGLES, 0.16f, 0.19f, 0.26f, 0.9f, 1.0f);

        // Active depth fill
        const float ratio = std::clamp(strength / 0.08f, 0.04f, 1.0f);
        const float x1 = x0 + barW * ratio;
        std::vector<float> fg = {
            x0, barY, z + 0.005f,  x1, barY, z + 0.005f,  x0, barY + barH, z + 0.005f,
            x1, barY, z + 0.005f,  x1, barY + barH, z + 0.005f,  x0, barY + barH, z + 0.005f
        };
        if (mode3d) {
            drawLinesOrPoints(mvp, fg, GL_TRIANGLES, 0.23f, 0.55f, 1.0f, 1.0f, 1.0f);
        } else {
            drawLinesOrPoints(mvp, fg, GL_TRIANGLES, 0.55f, 0.55f, 0.58f, 0.9f, 1.0f);
        }
    }

    void render(const float* mvp, float screenDist, float screenWidth, bool mode3d, float strength) {
        renderHudBar(mvp, screenDist, screenWidth, mode3d, strength);
        if (!enabled) return;
        renderHand(mvp, leftVis);
        renderHand(mvp, rightVis);
    }

    void close() {
        if (destroyTracker) {
            if (leftTracker != XR_NULL_HANDLE) destroyTracker(leftTracker);
            if (rightTracker != XR_NULL_HANDLE) destroyTracker(rightTracker);
        }
        leftTracker = XR_NULL_HANDLE;
        rightTracker = XR_NULL_HANDLE;
        if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
        if (vao) { glDeleteVertexArrays(1, &vao); vao = 0; }
        if (prog) { glDeleteProgram(prog); prog = 0; }
        enabled = false;
    }
};
