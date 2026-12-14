#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// Quest 3 Visible 3D Hands + Laser-Clickable 3D VR Control Button Dock!
// NO free-air pinch triggers (prevents accidental pauses/toggles).
// Point either hand's laser ray at a button below the screen and pinch to click:
//   [0] Play/Pause   [1] -10s   [2] +10s   [3] 3D/2D   [4] 3D-   [5] 3D+   [6] Flat/Curved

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

static constexpr int kHandBones[][2] = {
    {1, 2}, {2, 3}, {3, 4}, {4, 5},
    {1, 6}, {6, 7}, {7, 8}, {8, 9}, {9, 10},
    {1, 11}, {11, 12}, {12, 13}, {13, 14}, {14, 15},
    {1, 16}, {16, 17}, {17, 18}, {18, 19}, {19, 20},
    {1, 21}, {21, 22}, {22, 23}, {23, 24}, {24, 25},
};

struct HandGestures {
    static constexpr int kActionPlayPause = 1;
    static constexpr int kActionRewind10s = 2;
    static constexpr int kActionForward10s = 3;
    static constexpr int kActionCycleQuality = 4;
    static constexpr int kNumButtons = 9;

    PFN_xrCreateHandTrackerEXT createTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT destroyTracker = nullptr;
    PFN_xrLocateHandJointsEXT locateJoints = nullptr;
    XrHandTrackerEXT leftTracker = XR_NULL_HANDLE;
    XrHandTrackerEXT rightTracker = XR_NULL_HANDLE;
    jmethodID onGestureMethod = nullptr;
    bool enabled = false;

    GLuint prog = 0, vao = 0, vbo = 0;
    GLint locMvp = -1, locColor = -1, locPointSize = -1;

    struct HandVisual {
        bool active = false;
        bool pinching = false;
        bool prevPinching = false;
        XrVector3f joints[XR_HAND_JOINT_COUNT_EXT]{};
        bool jointValid[XR_HAND_JOINT_COUNT_EXT]{};
        bool aimValid = false;
        XrPosef aimPose{};
        bool hitValid = false;
        XrVector3f hitPos{};
        int hoveredBtn = -1;
        int lastHoveredBtn = -1;
        std::chrono::steady_clock::time_point lastHoverTime{};
    };
    HandVisual leftVis;
    HandVisual rightVis;
    std::chrono::steady_clock::time_point lastClickTime{};
    int lastClickedBtn = -1;

    struct BtnRect {
        float x0, y0, x1, y1, z;
    };

    void computeButtons(float screenDist, float screenWidth, BtnRect out[kNumButtons]) const {
        const float halfH = screenWidth * 0.5f * (9.0f / 16.0f);
        const float btnW = 0.28f;
        const float btnH = 0.17f;
        const float gapX = 0.045f;
        const float gapY = 0.045f;
        const float z = -screenDist + 0.08f;
        // Always stay cleanly below the bottom edge of the screen (-halfH) as the screen grows
        const float row1Y = -halfH - btnH - 0.14f;
        const float row2Y = row1Y - btnH - gapY;

        // Row 1 (5 buttons): Play/Pause, -10s, +10s, Screen-, Screen+
        const float r1W = 5 * btnW + 4 * gapX;
        const float r1X = -r1W * 0.5f;
        for (int i = 0; i < 5; ++i) {
            const float x0 = r1X + i * (btnW + gapX);
            out[i] = { x0, row1Y, x0 + btnW, row1Y + btnH, z };
        }
        // Row 2 (4 buttons): 3D/2D, 3D-, 3D+, Quality(1080p/2K/4K)
        const float r2W = 4 * btnW + 3 * gapX;
        const float r2X = -r2W * 0.5f;
        for (int i = 0; i < 4; ++i) {
            const float x0 = r2X + i * (btnW + gapX);
            out[5 + i] = { x0, row2Y, x0 + btnW, row2Y + btnH, z };
        }
    }

    void init(JNIEnv* env, XrInstance instance, XrSession session, bool hasExt) {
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
        if (enabled) LOGI("Quest Hand Tracking + 3D Button Dock enabled (L=%d R=%d)", leftTracker != XR_NULL_HANDLE, rightTracker != XR_NULL_HANDLE);
    }

    void dispatchAction(JNIEnv* env, int action) {
        if (!gBridge || !onGestureMethod) return;
        env->CallVoidMethod(gBridge, onGestureMethod, static_cast<jint>(action));
        clearJavaException(env, "gesture action dispatch");
    }

    void triggerButton(JNIEnv* env, int btnIdx) {
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(now - lastClickTime).count() < 0.25f) return;
        lastClickTime = now;
        lastClickedBtn = btnIdx;
        switch (btnIdx) {
            case 0:
                LOGI("3D Button: Play/Pause");
                dispatchAction(env, kActionPlayPause);
                break;
            case 1:
                LOGI("3D Button: Rewind -10s");
                dispatchAction(env, kActionRewind10s);
                break;
            case 2:
                LOGI("3D Button: Forward +10s");
                dispatchAction(env, kActionForward10s);
                break;
            case 3: {
                const float nextW = std::clamp(gScreenWidth.load() - 0.45f, 2.0f, 6.2f);
                gScreenWidth.store(nextW);
                LOGI("3D Button: Screen- -> %.2fm", nextW);
                break;
            }
            case 4: {
                const float nextW = std::clamp(gScreenWidth.load() + 0.45f, 2.0f, 6.2f);
                gScreenWidth.store(nextW);
                LOGI("3D Button: Screen+ -> %.2fm", nextW);
                break;
            }
            case 5: {
                const bool next = !gMode3d.load();
                gMode3d.store(next);
                LOGI("3D Button: 3D/2D -> %d", next ? 1 : 0);
                break;
            }
            case 6: {
                const float next = std::clamp(gDepthStrength.load() - 0.004f, 0.0f, 0.032f);
                gDepthStrength.store(next);
                LOGI("3D Button: Depth- -> %.4f", next);
                break;
            }
            case 7: {
                const float next = std::clamp(gDepthStrength.load() + 0.004f, 0.0f, 0.032f);
                gDepthStrength.store(next);
                LOGI("3D Button: Depth+ -> %.4f", next);
                break;
            }
            case 8:
                LOGI("3D Button: Cycle Quality (1080p/2K/4K)");
                dispatchAction(env, kActionCycleQuality);
                break;
        }
    }

    void pollHand(JNIEnv* env, XrHandTrackerEXT tracker, XrSpace space, XrTime time, const BtnRect btns[kNumButtons], bool isRight) {
        HandVisual& vis = isRight ? rightVis : leftVis;
        vis.active = false;
        vis.aimValid = false;
        vis.hitValid = false;
        vis.hoveredBtn = -1;
        if (tracker == XR_NULL_HANDLE) {
            vis.pinching = false;
            vis.prevPinching = false;
            return;
        }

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
            vis.pinching = false;
            vis.prevPinching = false;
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

        // Ray-plane intersection with button dock plane (z = btns[0].z)
        if (validAim) {
            const auto& q = aim.aimPose.orientation;
            const auto& p = aim.aimPose.position;
            const float fx = -2.0f * (q.x * q.z + q.w * q.y);
            const float fy = -2.0f * (q.y * q.z - q.w * q.x);
            const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
            if (fz < -0.1f) {
                const float t = (btns[0].z - p.z) / fz;
                if (t > 0.2f && t < 8.0f) {
                    const float hx = p.x + fx * t;
                    const float hy = p.y + fy * t;
                    vis.hitValid = true;
                    vis.hitPos = { hx, hy, btns[0].z + 0.01f };
                    constexpr float kHitPad = 0.025f;
                    for (int i = 0; i < kNumButtons; ++i) {
                        if (hx >= btns[i].x0 - kHitPad && hx <= btns[i].x1 + kHitPad &&
                            hy >= btns[i].y0 - kHitPad && hy <= btns[i].y1 + kHitPad) {
                            vis.hoveredBtn = i;
                            break;
                        }
                    }
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (vis.hoveredBtn >= 0) {
            vis.lastHoveredBtn = vis.hoveredBtn;
            vis.lastHoverTime = now;
        }

        bool isPinch = validAim && ((aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0);
        if (!isPinch && vis.jointValid[5] && vis.jointValid[10]) {
            const float dx = vis.joints[5].x - vis.joints[10].x;
            const float dy = vis.joints[5].y - vis.joints[10].y;
            const float dz = vis.joints[5].z - vis.joints[10].z;
            if (dx * dx + dy * dy + dz * dz < 0.024f * 0.024f) isPinch = true;
        }
        vis.pinching = isPinch;

        // Trigger on rising pinch edge. Allow 220ms hover-sticky grace so natural hand
        // drift during the pinch motion never drops a button click!
        if (vis.pinching && !vis.prevPinching) {
            int targetBtn = vis.hoveredBtn;
            if (targetBtn < 0 && vis.lastHoveredBtn >= 0 &&
                std::chrono::duration<float>(now - vis.lastHoverTime).count() < 0.22f) {
                targetBtn = vis.lastHoveredBtn;
            }
            if (targetBtn >= 0) {
                triggerButton(env, targetBtn);
            }
        }
        vis.prevPinching = vis.pinching;
    }

    void tick(JNIEnv* env, XrSpace space, XrTime time, bool focused) {
        if (!enabled || !focused) return;
        BtnRect btns[kNumButtons];
        computeButtons(gScreenDist.load(), gScreenWidth.load(), btns);
        pollHand(env, leftTracker, space, time, btns, false);
        pollHand(env, rightTracker, space, time, btns, true);
    }

    void drawGeom(const float* mvp, const std::vector<float>& pts, GLenum mode, float r, float g, float b, float a, float ptSize = 1.0f) {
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

    void drawRect(const float* mvp, float x0, float y0, float x1, float y1, float z, float r, float g, float b, float a) {
        std::vector<float> v = { x0, y0, z,  x1, y0, z,  x0, y1, z,  x1, y0, z,  x1, y1, z,  x0, y1, z };
        drawGeom(mvp, v, GL_TRIANGLES, r, g, b, a);
    }

    void renderButtonIcon(const float* mvp, int idx, const BtnRect& b) {
        const float cx = (b.x0 + b.x1) * 0.5f;
        const float cy = (b.y0 + b.y1) * 0.5f;
        const float z = b.z + 0.008f;
        const float s = 0.042f;
        switch (idx) {
            case 0: // Play triangle / Pause bars
                if (gIsPlaying.load()) {
                    drawRect(mvp, cx - s * 0.65f, cy - s, cx - s * 0.2f, cy + s, z, 1, 1, 1, 1);
                    drawRect(mvp, cx + s * 0.2f, cy - s, cx + s * 0.65f, cy + s, z, 1, 1, 1, 1);
                } else {
                    std::vector<float> tri = { cx - s * 0.6f, cy - s, z,  cx + s * 0.9f, cy, z,  cx - s * 0.6f, cy + s, z };
                    drawGeom(mvp, tri, GL_TRIANGLES, 1, 1, 1, 1);
                }
                break;
            case 1: { // Rewind <<
                std::vector<float> t = {
                    cx, cy - s*0.7f, z,  cx - s*0.9f, cy, z,  cx, cy + s*0.7f, z,
                    cx + s*0.8f, cy - s*0.7f, z,  cx - s*0.1f, cy, z,  cx + s*0.8f, cy + s*0.7f, z
                };
                drawGeom(mvp, t, GL_TRIANGLES, 1, 1, 1, 1);
                break;
            }
            case 2: { // Forward >>
                std::vector<float> t = {
                    cx - s*0.8f, cy - s*0.7f, z,  cx + s*0.1f, cy, z,  cx - s*0.8f, cy + s*0.7f, z,
                    cx, cy - s*0.7f, z,  cx + s*0.9f, cy, z,  cx, cy + s*0.7f, z
                };
                drawGeom(mvp, t, GL_TRIANGLES, 1, 1, 1, 1);
                break;
            }
            case 3: // Screen Smaller (small box)
                drawRect(mvp, cx - s*0.65f, cy - s*0.42f, cx + s*0.65f, cy + s*0.42f, z, 1, 1, 1, 1);
                break;
            case 4: // Screen Larger (large box)
                drawRect(mvp, cx - s*1.15f, cy - s*0.72f, cx + s*1.15f, cy + s*0.72f, z, 1, 1, 1, 1);
                break;
            case 5: { // 3D stereo glasses icon
                drawRect(mvp, cx - s*1.1f, cy - s*0.55f, cx - s*0.15f, cy + s*0.55f, z, 1, 1, 1, 1);
                drawRect(mvp, cx + s*0.15f, cy - s*0.55f, cx + s*1.1f, cy + s*0.55f, z, 1, 1, 1, 1);
                break;
            }
            case 6: // 3D Minus -
                drawRect(mvp, cx - s, cy - s*0.22f, cx + s, cy + s*0.22f, z, 1, 1, 1, 1);
                break;
            case 7: // 3D Plus +
                drawRect(mvp, cx - s, cy - s*0.22f, cx + s, cy + s*0.22f, z, 1, 1, 1, 1);
                drawRect(mvp, cx - s*0.22f, cy - s, cx + s*0.22f, cy + s, z, 1, 1, 1, 1);
                break;
            case 8: { // Quality tier bars: 1 bar=1080p, 2 bars=2K, 3 bars=4K
                const int tier = gQualityTier.load();
                drawRect(mvp, cx - s*0.95f, cy - s*0.6f, cx - s*0.45f, cy + s*0.1f, z, 1, 1, 1, 1);
                if (tier >= 1) drawRect(mvp, cx - s*0.25f, cy - s*0.6f, cx + s*0.25f, cy + s*0.45f, z, 1, 1, 1, 1);
                if (tier >= 2) drawRect(mvp, cx + s*0.45f, cy - s*0.6f, cx + s*0.95f, cy + s*0.8f, z, 1, 1, 1, 1);
                break;
            }
        }
    }

    void renderHand(const float* mvp, const HandVisual& vis) {
        if (!vis.active) return;
        std::vector<float> bonePts;
        for (const auto& pair : kHandBones) {
            const int a = pair[0], b = pair[1];
            if (vis.jointValid[a] && vis.jointValid[b]) {
                bonePts.push_back(vis.joints[a].x); bonePts.push_back(vis.joints[a].y); bonePts.push_back(vis.joints[a].z);
                bonePts.push_back(vis.joints[b].x); bonePts.push_back(vis.joints[b].y); bonePts.push_back(vis.joints[b].z);
            }
        }
        std::vector<float> jointPts;
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
            if (vis.jointValid[i]) {
                jointPts.push_back(vis.joints[i].x);
                jointPts.push_back(vis.joints[i].y);
                jointPts.push_back(vis.joints[i].z);
            }
        }

        glLineWidth(3.0f);
        if (vis.pinching) {
            drawGeom(mvp, bonePts, GL_LINES, 0.2f, 1.0f, 0.55f, 1.0f);
            drawGeom(mvp, jointPts, GL_POINTS, 0.5f, 1.0f, 0.7f, 1.0f, 11.0f);
        } else {
            drawGeom(mvp, bonePts, GL_LINES, 0.35f, 0.78f, 1.0f, 0.95f);
            drawGeom(mvp, jointPts, GL_POINTS, 0.75f, 0.92f, 1.0f, 1.0f, 8.0f);
        }

        if (vis.aimValid) {
            const auto& p = vis.aimPose.position;
            std::vector<float> ray;
            if (vis.hitValid) {
                ray = { p.x, p.y, p.z, vis.hitPos.x, vis.hitPos.y, vis.hitPos.z };
                std::vector<float> dot = { vis.hitPos.x, vis.hitPos.y, vis.hitPos.z };
                drawGeom(mvp, dot, GL_POINTS, vis.hoveredBtn >= 0 ? 0.2f : 1.0f, 1.0f, vis.hoveredBtn >= 0 ? 0.5f : 1.0f, 1.0f, 16.0f);
            } else {
                const auto& q = vis.aimPose.orientation;
                const float fx = -2.0f * (q.x * q.z + q.w * q.y);
                const float fy = -2.0f * (q.y * q.z - q.w * q.x);
                const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
                ray = { p.x, p.y, p.z, p.x + fx * 2.0f, p.y + fy * 2.0f, p.z + fz * 2.0f };
            }
            drawGeom(mvp, ray, GL_LINES, vis.hoveredBtn >= 0 ? 0.2f : 0.45f, vis.hoveredBtn >= 0 ? 1.0f : 0.85f, 1.0f, 0.8f);
        }
    }

    void render(const float* mvp, float screenDist, float screenWidth, bool mode3d, float strength) {
        BtnRect btns[kNumButtons];
        computeButtons(screenDist, screenWidth, btns);

        // 1. Render 9 clickable 3D control buttons (2 neat rows)
        const auto now = std::chrono::steady_clock::now();
        const bool flashActive = std::chrono::duration<float>(now - lastClickTime).count() < 0.16f;
        for (int i = 0; i < kNumButtons; ++i) {
            const bool hovered = (leftVis.hoveredBtn == i || rightVis.hoveredBtn == i);
            const bool flashed = flashActive && (lastClickedBtn == i);
            float r = 0.16f, g = 0.20f, b = 0.28f;
            if (i == 0) { r = gIsPlaying.load() ? 0.85f : 0.16f; g = gIsPlaying.load() ? 0.55f : 0.72f; b = 0.22f; }
            else if (i == 3 || i == 4) { r = 0.14f; g = 0.42f; b = 0.48f; } // Screen Size -/+
            else if (i == 5) { r = mode3d ? 0.20f : 0.28f; g = mode3d ? 0.50f : 0.30f; b = mode3d ? 0.95f : 0.34f; }
            else if (i == 8) {
                const int tier = gQualityTier.load();
                if (tier == 0) { r = 0.16f; g = 0.62f; b = 0.36f; }       // Green = 1080p
                else if (tier == 1) { r = 0.20f; g = 0.48f; b = 0.92f; }  // Blue = 2K
                else { r = 0.56f; g = 0.28f; b = 0.88f; }                 // Purple = 4K
            }
            if (hovered) { r = std::min(1.0f, r + 0.28f); g = std::min(1.0f, g + 0.28f); b = std::min(1.0f, b + 0.28f); }
            if (flashed) { r = 1.0f; g = 1.0f; b = 1.0f; }
            drawRect(mvp, btns[i].x0, btns[i].y0, btns[i].x1, btns[i].y1, btns[i].z, r, g, b, 0.95f);
            renderButtonIcon(mvp, i, btns[i]);
        }

        // 2. Thin depth strength indicator bar directly above Row 1
        const float barY = btns[0].y1 + 0.03f;
        const float barH = 0.025f;
        const float x0 = btns[0].x0;
        const float xMax = btns[4].x1;
        drawRect(mvp, x0, barY, xMax, barY + barH, btns[0].z, 0.14f, 0.17f, 0.24f, 0.9f);
        const float ratio = std::clamp(strength / 0.032f, 0.03f, 1.0f);
        drawRect(mvp, x0, barY, x0 + (xMax - x0) * ratio, barY + barH, btns[0].z + 0.004f,
                 mode3d ? 0.23f : 0.5f, mode3d ? 0.62f : 0.5f, mode3d ? 1.0f : 0.52f, 1.0f);

        // 3. Render both visible 3D hands + aim rays + cursor dot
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
