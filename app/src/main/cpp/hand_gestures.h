#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// YouTube VR-style Quest 3 UI/UX Engine:
//  - Unified Hand Tracking (Meta official pinch only, NO distance fallback) + Quest Touch Controller Trigger
//  - Single Dominant Laser Ray (prevents resting off-hand from stealing focus or mis-triggering)
//  - Press-and-Release confirmation (highlight on down, trigger on release over same target)
//  - 0.55s anti-misclick guard when opening the 3D Video Picker Wall
//  - 3.5s auto-hide sleek YouTube HUD with clickable red seek bar & crisp Chinese/icon labels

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

static const char* kUiQuadVertexShader = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
uniform mat4 uMvp;
out vec2 vUv;
void main() {
    gl_Position = uMvp * vec4(aPos, 1.0);
    vUv = aUv;
}
)GLSL";

static const char* kUiQuadFragmentShader = R"GLSL(#version 300 es
precision highp float;
in vec2 vUv;
uniform sampler2D uTex;
out vec4 fragColor;
void main() {
    fragColor = texture(uTex, vUv);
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
    static constexpr int kActionOpenPicker = 5;
    static constexpr int kActionPickTabBase = 20;
    static constexpr int kActionPickVideoBase = 30;
    static constexpr int kActionSeekPercentBase = 100;

    static constexpr int kNumHudBtns = 10;
    static constexpr int kNumPickerZones = 11; // 0..3 tabs, 4 close, 5..10 video cards

    enum TargetType { kNone = 0, kHudBtn = 1, kSeekBar = 2, kPickerZone = 3 };

    struct ControllerRay {
        bool active = false;
        XrPosef pose{};
        bool triggerDown = false;
    };

    struct PanelRect {
        float x0, y0, x1, y1, z;
    };

    PFN_xrCreateHandTrackerEXT createTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT destroyTracker = nullptr;
    PFN_xrLocateHandJointsEXT locateJoints = nullptr;
    XrHandTrackerEXT leftTracker = XR_NULL_HANDLE;
    XrHandTrackerEXT rightTracker = XR_NULL_HANDLE;
    jmethodID onGestureMethod = nullptr;
    bool enabled = false;

    GLuint prog = 0, vao = 0, vbo = 0;
    GLint locMvp = -1, locColor = -1, locPointSize = -1;
    GLuint uiProg = 0, uiVao = 0, uiVbo = 0;
    GLint locUiMvp = -1, locUiTex = -1;
    bool pickerTexReady = false;
    bool hudTexReady = false;

    struct HandSkeleton {
        bool active = false;
        bool pinching = false;
        bool aimValid = false;
        XrPosef aimPose{};
        XrVector3f joints[XR_HAND_JOINT_COUNT_EXT]{};
        bool jointValid[XR_HAND_JOINT_COUNT_EXT]{};
    };
    HandSkeleton leftHand{};
    HandSkeleton rightHand{};

    // Single dominant pointer state (YouTube VR / Horizon OS style)
    struct DominantPointer {
        bool active = false;
        bool pressing = false;
        bool prevPressing = false;
        XrPosef pose{};
        bool hitValid = false;
        XrVector3f hitPos{};
        TargetType hoveredType = kNone;
        int hoveredIdx = -1;
        float hoveredSeekFrac = 0.0f;
        TargetType lastHoveredType = kNone;
        int lastHoveredIdx = -1;
        std::chrono::steady_clock::time_point lastHoverTime{};

        // Press-and-release lock
        TargetType pressedType = kNone;
        int pressedIdx = -1;
        float pressedSeekFrac = 0.0f;
    };
    DominantPointer ptr{};

    std::chrono::steady_clock::time_point lastActivityTime = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point pickerOpenedTime{};
    std::chrono::steady_clock::time_point lastTriggerTime{};
    bool hudVisible = true;

    PanelRect hudPanelRect(float screenDist, float screenWidth) const {
        const float halfH = screenWidth * 0.5f * (9.0f / 16.0f);
        const float hudW = 2.30f;
        const float hudH = 0.575f; // 4:1 matching 1024x256
        const float z = -screenDist + 0.14f;
        const float y1 = -halfH - 0.10f;
        return { -hudW * 0.5f, y1 - hudH, hudW * 0.5f, y1, z };
    }

    PanelRect pickerPanelRect(float screenDist) const {
        return { -1.32f, -0.76f, 1.32f, 0.89f, -screenDist + 0.45f };
    }

    void hudButtonRect(const PanelRect& hud, int idx, float& x0, float& y0, float& x1, float& y1) const {
        const float u0 = 0.015f + idx * 0.0975f;
        const float u1 = u0 + 0.0915f;
        const float pw = hud.x1 - hud.x0;
        const float ph = hud.y1 - hud.y0;
        x0 = hud.x0 + u0 * pw;
        x1 = hud.x0 + u1 * pw;
        y1 = hud.y1 - 0.46f * ph;
        y0 = hud.y1 - 0.90f * ph;
    }

    void pickerZoneRect(const PanelRect& panel, int zone, float& x0, float& y0, float& x1, float& y1) const {
        static constexpr float tabX0[4] = { 0.02f, 0.21f, 0.40f, 0.59f };
        static constexpr float tabX1[4] = { 0.20f, 0.39f, 0.58f, 0.77f };
        static constexpr float colX0[3] = { 0.02f, 0.345f, 0.67f };
        static constexpr float colX1[3] = { 0.33f, 0.655f, 0.98f };
        static constexpr float rowY0[2] = { 0.17f, 0.58f };
        static constexpr float rowY1[2] = { 0.55f, 0.94f };
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        if (zone >= 0 && zone < 4) { u0 = tabX0[zone]; u1 = tabX1[zone]; v0 = 0.02f; v1 = 0.14f; }
        else if (zone == 4) { u0 = 0.82f; u1 = 0.98f; v0 = 0.02f; v1 = 0.14f; }
        else if (zone >= 5 && zone < 11) {
            int idx = zone - 5;
            u0 = colX0[idx % 3]; u1 = colX1[idx % 3];
            v0 = rowY0[idx / 3]; v1 = rowY1[idx / 3];
        }
        const float pw = panel.x1 - panel.x0;
        const float ph = panel.y1 - panel.y0;
        x0 = panel.x0 + u0 * pw;
        x1 = panel.x0 + u1 * pw;
        y1 = panel.y1 - v0 * ph;
        y0 = panel.y1 - v1 * ph;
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

        GLuint uvs = compileShader(GL_VERTEX_SHADER, kUiQuadVertexShader);
        GLuint ufs = compileShader(GL_FRAGMENT_SHADER, kUiQuadFragmentShader);
        uiProg = glCreateProgram();
        glAttachShader(uiProg, uvs);
        glAttachShader(uiProg, ufs);
        glLinkProgram(uiProg);
        glDeleteShader(uvs);
        glDeleteShader(ufs);
        locUiMvp = glGetUniformLocation(uiProg, "uMvp");
        locUiTex = glGetUniformLocation(uiProg, "uTex");
        glGenVertexArrays(1, &uiVao);
        glGenBuffers(1, &uiVbo);

        if (gBridge) {
            jclass cls = env->GetObjectClass(gBridge);
            onGestureMethod = env->GetMethodID(cls, "onNativeGestureAction", "(I)V");
            env->DeleteLocalRef(cls);
            clearJavaException(env, "gesture callback lookup");
        }
        if (!hasExt) return;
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
        if (enabled) LOGI("YouTube VR UI/UX Engine enabled (Hands L=%d R=%d + Controllers)", leftTracker != XR_NULL_HANDLE, rightTracker != XR_NULL_HANDLE);
    }

    void dispatchAction(JNIEnv* env, int action) {
        if (!gBridge || !onGestureMethod) return;
        env->CallVoidMethod(gBridge, onGestureMethod, static_cast<jint>(action));
        clearJavaException(env, "gesture action dispatch");
    }

    void executeTarget(JNIEnv* env, TargetType type, int idx, float seekFrac) {
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(now - lastTriggerTime).count() < 0.20f) return;
        lastTriggerTime = now;
        lastActivityTime = now;

        if (type == kSeekBar) {
            const int pct = std::clamp(static_cast<int>(std::round(seekFrac * 100.0f)), 0, 100);
            LOGI("HUD Seek Bar -> %d%%", pct);
            dispatchAction(env, kActionSeekPercentBase + pct);
            return;
        }
        if (type == kPickerZone) {
            if (idx >= 0 && idx < 4) {
                LOGI("VR Picker Tab %d", idx);
                dispatchAction(env, kActionPickTabBase + idx);
            } else if (idx == 4) {
                LOGI("VR Picker Close");
                gPickerVisible.store(false);
            } else if (idx >= 5 && idx < 11) {
                const int card = idx - 5;
                LOGI("VR Picker Play Card %d", card);
                gPickerVisible.store(false);
                dispatchAction(env, kActionPickVideoBase + card);
            }
            return;
        }
        if (type == kHudBtn) {
            switch (idx) {
                case 0: LOGI("HUD: Play/Pause"); dispatchAction(env, kActionPlayPause); break;
                case 1: LOGI("HUD: Rewind -10s"); dispatchAction(env, kActionRewind10s); break;
                case 2: LOGI("HUD: Forward +10s"); dispatchAction(env, kActionForward10s); break;
                case 3: {
                    const float w = std::clamp(gScreenWidth.load() - 0.45f, 2.0f, 6.2f);
                    gScreenWidth.store(w);
                    LOGI("HUD: Screen- -> %.2fm", w);
                    break;
                }
                case 4: {
                    const float w = std::clamp(gScreenWidth.load() + 0.45f, 2.0f, 6.2f);
                    gScreenWidth.store(w);
                    LOGI("HUD: Screen+ -> %.2fm", w);
                    break;
                }
                case 5: {
                    const bool next = !gMode3d.load();
                    gMode3d.store(next);
                    LOGI("HUD: 3D/2D -> %d", next ? 1 : 0);
                    break;
                }
                case 6: {
                    const float d = std::clamp(gDepthStrength.load() - 0.004f, 0.0f, 0.032f);
                    gDepthStrength.store(d);
                    LOGI("HUD: Depth- -> %.4f", d);
                    break;
                }
                case 7: {
                    const float d = std::clamp(gDepthStrength.load() + 0.004f, 0.0f, 0.032f);
                    gDepthStrength.store(d);
                    LOGI("HUD: Depth+ -> %.4f", d);
                    break;
                }
                case 8:
                    LOGI("HUD: Cycle Quality");
                    dispatchAction(env, kActionCycleQuality);
                    break;
                case 9: {
                    const bool next = !gPickerVisible.load();
                    gPickerVisible.store(next);
                    if (next) {
                        pickerOpenedTime = now;
                        dispatchAction(env, kActionOpenPicker);
                    }
                    LOGI("HUD: Toggle Video Picker -> %d", next ? 1 : 0);
                    break;
                }
            }
        }
    }

    void pollHandSkeleton(XrHandTrackerEXT tracker, XrSpace space, XrTime time, HandSkeleton& out) {
        out.active = false;
        out.aimValid = false;
        out.pinching = false;
        if (tracker == XR_NULL_HANDLE || !locateJoints) return;

        XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
        li.baseSpace = space;
        li.time = time;
        XrHandTrackingAimStateFB aim{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
        XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
        XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
        locs.next = &aim;
        locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
        locs.jointLocations = joints;
        if (XR_FAILED(locateJoints(tracker, &li, &locs)) || !locs.isActive) return;

        out.active = true;
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
            out.jointValid[i] = (joints[i].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
            out.joints[i] = joints[i].pose.position;
        }
        // Strictly trust Meta official aim + index pinch bit (eliminates resting-hand ghost clicks!)
        out.aimValid = (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB) != 0;
        out.aimPose = aim.aimPose;
        out.pinching = out.aimValid &&
            (((aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0) || aim.pinchStrengthIndex > 0.78f);
    }

    static bool rayForward(const XrPosef& pose, float& fx, float& fy, float& fz) {
        const auto& q = pose.orientation;
        fx = -2.0f * (q.x * q.z + q.w * q.y);
        fy = -2.0f * (q.y * q.z - q.w * q.x);
        fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
        return fz < -0.25f; // Must be intentionally pointed forward toward the cinema
    }

    void tick(JNIEnv* env, XrSpace space, XrTime time, bool focused,
              const ControllerRay& ctrlL, const ControllerRay& ctrlR) {
        if (!focused) return;
        const auto now = std::chrono::steady_clock::now();

        if (enabled) {
            pollHandSkeleton(leftTracker, space, time, leftHand);
            pollHandSkeleton(rightTracker, space, time, rightHand);
        }

        // Select ONE single dominant pointer: controllers first, then hands (right preferred unless left is pinching)
        struct Candidate { bool ok; XrPosef pose; bool down; };
        Candidate chosen{false, {}, false};
        float fx = 0, fy = 0, fz = 0;

        auto tryCandidate = [&](bool active, const XrPosef& pose, bool down) {
            if (!active) return;
            float tfx, tfy, tfz;
            if (!rayForward(pose, tfx, tfy, tfz)) return;
            if (!chosen.ok || (down && !chosen.down)) {
                chosen = { true, pose, down };
            }
        };
        if (ctrlR.active || ctrlL.active) {
            tryCandidate(ctrlR.active, ctrlR.pose, ctrlR.triggerDown);
            tryCandidate(ctrlL.active, ctrlL.pose, ctrlL.triggerDown);
        } else {
            tryCandidate(rightHand.aimValid, rightHand.aimPose, rightHand.pinching);
            tryCandidate(leftHand.aimValid, leftHand.aimPose, leftHand.pinching);
        }

        ptr.active = chosen.ok;
        ptr.pose = chosen.pose;
        ptr.pressing = chosen.down;
        ptr.hitValid = false;
        ptr.hoveredType = kNone;
        ptr.hoveredIdx = -1;

        const float screenDist = gScreenDist.load();
        const float screenWidth = gScreenWidth.load();
        const bool pickerOpen = gPickerVisible.load();
        const PanelRect hud = hudPanelRect(screenDist, screenWidth);
        const PanelRect panel = pickerPanelRect(screenDist);

        // Wake HUD if user actively points forward at screen/HUD area or presses trigger/pinch
        if (ptr.active && rayForward(ptr.pose, fx, fy, fz)) {
            const auto& p = ptr.pose.position;
            const float st = (-screenDist - p.z) / fz;
            if (st > 0.2f && st < 9.0f) {
                const float sx = p.x + fx * st;
                const float sy = p.y + fy * st;
                const float halfW = screenWidth * 0.55f;
                const float halfH = screenWidth * 0.5f * (9.0f / 16.0f) + 0.95f;
                if (std::abs(sx) <= halfW && std::abs(sy) <= halfH) {
                    // Wake HUD whenever user aims below screen center (toward HUD) or while pressing
                    if (sy < 0.05f || ptr.pressing) {
                        lastActivityTime = now;
                    }
                }
            }
        }

        hudVisible = pickerOpen || !gIsPlaying.load() ||
            (std::chrono::duration<float>(now - lastActivityTime).count() < 3.5f);
        gHudVisible.store(hudVisible);

        if (ptr.active && rayForward(ptr.pose, fx, fy, fz)) {
            const auto& p = ptr.pose.position;
            // 1. If Picker Wall is open, hit-test Picker first
            if (pickerOpen) {
                const float pt = (panel.z - p.z) / fz;
                if (pt > 0.2f && pt < 8.0f) {
                    const float hx = p.x + fx * pt;
                    const float hy = p.y + fy * pt;
                    if (hx >= panel.x0 && hx <= panel.x1 && hy >= panel.y0 && hy <= panel.y1) {
                        ptr.hitValid = true;
                        ptr.hitPos = { hx, hy, panel.z + 0.01f };
                        for (int z = 0; z < kNumPickerZones; ++z) {
                            float zx0, zy0, zx1, zy1;
                            pickerZoneRect(panel, z, zx0, zy0, zx1, zy1);
                            if (hx >= zx0 && hx <= zx1 && hy >= zy0 && hy <= zy1) {
                                ptr.hoveredType = kPickerZone;
                                ptr.hoveredIdx = z;
                                break;
                            }
                        }
                    }
                }
            }
            // 2. Hit-test YouTube VR HUD bar (if visible and not hitting Picker)
            if (hudVisible && ptr.hoveredType == kNone) {
                const float ht = (hud.z - p.z) / fz;
                if (ht > 0.2f && ht < 8.0f) {
                    const float hx = p.x + fx * ht;
                    const float hy = p.y + fy * ht;
                    if (!ptr.hitValid) {
                        ptr.hitValid = true;
                        ptr.hitPos = { hx, hy, hud.z + 0.01f };
                    }
                    const float u = (hx - hud.x0) / (hud.x1 - hud.x0);
                    const float v = (hud.y1 - hy) / (hud.y1 - hud.y0);
                    if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
                        ptr.hitValid = true;
                        ptr.hitPos = { hx, hy, hud.z + 0.01f };
                        lastActivityTime = now;
                        if (u >= 0.03f && u <= 0.97f && v >= 0.14f && v <= 0.40f) {
                            ptr.hoveredType = kSeekBar;
                            ptr.hoveredIdx = 0;
                            ptr.hoveredSeekFrac = std::clamp((u - 0.03f) / 0.94f, 0.0f, 1.0f);
                        } else if (v >= 0.42f && v <= 0.94f) {
                            for (int i = 0; i < kNumHudBtns; ++i) {
                                const float u0 = 0.015f + i * 0.0975f - 0.004f;
                                const float u1 = u0 + 0.0915f + 0.008f;
                                if (u >= u0 && u <= u1) {
                                    ptr.hoveredType = kHudBtn;
                                    ptr.hoveredIdx = i;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (ptr.hoveredType != kNone) {
            ptr.lastHoveredType = ptr.hoveredType;
            ptr.lastHoveredIdx = ptr.hoveredIdx;
            ptr.lastHoverTime = now;
        }

        // Press-and-Release state machine (Zero ghost clicks!)
        const bool pickerGuarded = pickerOpen &&
            (std::chrono::duration<float>(now - pickerOpenedTime).count() < 0.55f);

        if (ptr.pressing && !ptr.prevPressing) {
            // Pinch / Trigger DOWN: lock intended target
            TargetType t = ptr.hoveredType;
            int idx = ptr.hoveredIdx;
            if (t == kNone && ptr.lastHoveredType != kNone &&
                std::chrono::duration<float>(now - ptr.lastHoverTime).count() < 0.18f) {
                t = ptr.lastHoveredType;
                idx = ptr.lastHoveredIdx;
            }
            if (t == kPickerZone && pickerGuarded) {
                t = kNone;
                idx = -1;
            }
            ptr.pressedType = t;
            ptr.pressedIdx = idx;
            ptr.pressedSeekFrac = ptr.hoveredSeekFrac;
        } else if (!ptr.pressing && ptr.prevPressing) {
            // Pinch / Trigger UP: fire ONLY if released on the SAME locked target!
            if (ptr.pressedType != kNone) {
                const bool stillSame = (ptr.hoveredType == ptr.pressedType && ptr.hoveredIdx == ptr.pressedIdx) ||
                    (ptr.lastHoveredType == ptr.pressedType && ptr.lastHoveredIdx == ptr.pressedIdx &&
                     std::chrono::duration<float>(now - ptr.lastHoverTime).count() < 0.22f);
                if (stillSame && !(ptr.pressedType == kPickerZone && pickerGuarded)) {
                    const float sf = (ptr.hoveredType == kSeekBar) ? ptr.hoveredSeekFrac : ptr.pressedSeekFrac;
                    executeTarget(env, ptr.pressedType, ptr.pressedIdx, sf);
                }
            }
            ptr.pressedType = kNone;
            ptr.pressedIdx = -1;
        }
        ptr.prevPressing = ptr.pressing;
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

    void drawBorder(const float* mvp, float x0, float y0, float x1, float y1, float z, float t, float r, float g, float b, float a) {
        drawRect(mvp, x0, y1 - t, x1, y1, z, r, g, b, a);
        drawRect(mvp, x0, y0, x1, y0 + t, z, r, g, b, a);
        drawRect(mvp, x0, y0, x0 + t, y1, z, r, g, b, a);
        drawRect(mvp, x1 - t, y0, x1, y1, z, r, g, b, a);
    }

    void drawTexturedPanel(const float* mvp, const PanelRect& p, GLuint tex) {
        if (!uiProg || !tex) return;
        const float quad[] = {
            p.x0, p.y0, p.z,  0.0f, 1.0f,
            p.x1, p.y0, p.z,  1.0f, 1.0f,
            p.x0, p.y1, p.z,  0.0f, 0.0f,
            p.x1, p.y1, p.z,  1.0f, 0.0f,
        };
        glUseProgram(uiProg);
        glUniformMatrix4fv(locUiMvp, 1, GL_FALSE, mvp);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glUniform1i(locUiTex, 0);
        glBindVertexArray(uiVao);
        glBindBuffer(GL_ARRAY_BUFFER, uiVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    void renderSkeleton(const float* mvp, const HandSkeleton& h) {
        if (!h.active) return;
        std::vector<float> bonePts, jointPts;
        bonePts.reserve(48 * 3);
        jointPts.reserve(XR_HAND_JOINT_COUNT_EXT * 3);
        for (const auto& b : kHandBones) {
            if (h.jointValid[b[0]] && h.jointValid[b[1]]) {
                bonePts.push_back(h.joints[b[0]].x); bonePts.push_back(h.joints[b[0]].y); bonePts.push_back(h.joints[b[0]].z);
                bonePts.push_back(h.joints[b[1]].x); bonePts.push_back(h.joints[b[1]].y); bonePts.push_back(h.joints[b[1]].z);
            }
        }
        for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
            if (h.jointValid[i]) {
                jointPts.push_back(h.joints[i].x); jointPts.push_back(h.joints[i].y); jointPts.push_back(h.joints[i].z);
            }
        }
        glLineWidth(2.5f);
        if (h.pinching) {
            drawGeom(mvp, bonePts, GL_LINES, 0.25f, 1.0f, 0.55f, 0.85f);
            drawGeom(mvp, jointPts, GL_POINTS, 0.5f, 1.0f, 0.7f, 0.9f, 9.0f);
        } else {
            drawGeom(mvp, bonePts, GL_LINES, 0.45f, 0.78f, 1.0f, 0.55f);
            drawGeom(mvp, jointPts, GL_POINTS, 0.75f, 0.92f, 1.0f, 0.65f, 6.0f);
        }
    }

    void render(const float* mvp, float screenDist, float screenWidth, GLuint pickerTex, GLuint hudTex) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        // 1. Sleek YouTube VR bottom HUD (auto-hides after 3.5s)
        if (hudVisible && hudTexReady && hudTex) {
            const PanelRect hud = hudPanelRect(screenDist, screenWidth);
            drawTexturedPanel(mvp, hud, hudTex);

            if (ptr.hoveredType == kHudBtn && ptr.hoveredIdx >= 0) {
                float x0, y0, x1, y1;
                hudButtonRect(hud, ptr.hoveredIdx, x0, y0, x1, y1);
                const bool down = (ptr.pressedType == kHudBtn && ptr.pressedIdx == ptr.hoveredIdx);
                drawBorder(mvp, x0, y0, x1, y1, hud.z + 0.005f, 0.010f,
                           down ? 1.0f : 0.30f, down ? 1.0f : 0.90f, 1.0f, 0.95f);
            } else if (ptr.hoveredType == kSeekBar) {
                const float sx = hud.x0 + (0.03f + ptr.hoveredSeekFrac * 0.94f) * (hud.x1 - hud.x0);
                const float sy = hud.y1 - 0.27f * (hud.y1 - hud.y0);
                drawRect(mvp, sx - 0.015f, sy - 0.045f, sx + 0.015f, sy + 0.045f, hud.z + 0.006f, 1.0f, 1.0f, 1.0f, 0.95f);
            }
        }

        // 2. Floating 3D YouTube Video Picker Wall
        if (gPickerVisible.load() && pickerTexReady && pickerTex) {
            const PanelRect panel = pickerPanelRect(screenDist);
            drawTexturedPanel(mvp, panel, pickerTex);
            if (ptr.hoveredType == kPickerZone && ptr.hoveredIdx >= 0) {
                float x0, y0, x1, y1;
                pickerZoneRect(panel, ptr.hoveredIdx, x0, y0, x1, y1);
                const bool down = (ptr.pressedType == kPickerZone && ptr.pressedIdx == ptr.hoveredIdx);
                drawBorder(mvp, x0, y0, x1, y1, panel.z + 0.006f, 0.014f,
                           down ? 1.0f : 0.25f, down ? 1.0f : 0.92f, 1.0f, 1.0f);
            }
        }

        // 3. Render subtle hand skeletons + single dominant laser ray & cursor dot
        if (enabled && hudVisible) {
            renderSkeleton(mvp, leftHand);
            renderSkeleton(mvp, rightHand);
        }
        if (ptr.active && (hudVisible || gPickerVisible.load())) {
            const auto& p = ptr.pose.position;
            const bool hovering = ptr.hoveredType != kNone;
            std::vector<float> ray;
            if (ptr.hitValid) {
                ray = { p.x, p.y, p.z, ptr.hitPos.x, ptr.hitPos.y, ptr.hitPos.z };
                std::vector<float> dot = { ptr.hitPos.x, ptr.hitPos.y, ptr.hitPos.z };
                drawGeom(mvp, dot, GL_POINTS,
                         ptr.pressing ? 1.0f : (hovering ? 0.25f : 0.9f),
                         1.0f,
                         ptr.pressing ? 0.35f : (hovering ? 0.95f : 1.0f),
                         0.95f, ptr.pressing ? 18.0f : 13.0f);
            } else {
                float fx, fy, fz;
                rayForward(ptr.pose, fx, fy, fz);
                ray = { p.x, p.y, p.z, p.x + fx * 2.2f, p.y + fy * 2.2f, p.z + fz * 2.2f };
            }
            glLineWidth(2.5f);
            drawGeom(mvp, ray, GL_LINES,
                     ptr.pressing ? 1.0f : (hovering ? 0.25f : 0.55f),
                     hovering ? 0.95f : 0.85f,
                     1.0f, 0.75f);
        }

        glDisable(GL_BLEND);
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
        if (uiVbo) { glDeleteBuffers(1, &uiVbo); uiVbo = 0; }
        if (uiVao) { glDeleteVertexArrays(1, &uiVao); uiVao = 0; }
        if (uiProg) { glDeleteProgram(uiProg); uiProg = 0; }
        pickerTexReady = false;
        hudTexReady = false;
        enabled = false;
    }
};
