#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// Quest YouTube VR-style Spatial UI/UX Engine:
//  - Layered Bottom HUD (1024x384): Thick Red Seek Bar + BIG Hero Transport + 8 Wide Settings (incl. Curved/Flat)
//  - Angled 24° Right Sidebar (1024x1024): 2x4 = 8 paginated recommendations + Built-in VR Search Keyboard
//  - Single Dominant Laser Ray (Meta official pinch + Quest Touch Controller Trigger)
//  - Press-and-Release confirmation + 0.50s anti-misclick guard + 3.5s auto-hide HUD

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
    static constexpr int kActionOpenKeyboard = 6;
    static constexpr int kActionPagePrev = 7;
    static constexpr int kActionPageNext = 8;
    static constexpr int kActionPickTabBase = 20;
    static constexpr int kActionPickVideoBase = 30;
    static constexpr int kActionSeekPercentBase = 100;
    static constexpr int kActionKbKeyBase = 300;

    static constexpr int kNumHudBtns = 11;
    static constexpr int kNumBrowseZones = 16; // 0 search, 1 close, 2..5 tabs, 6..13 videos, 14 prev, 15 next

    enum TargetType { kNone = 0, kHudBtn = 1, kSeekBar = 2, kSidebarBrowse = 3, kSidebarKey = 4 };

    struct ControllerRay {
        bool active = false;
        XrPosef pose{};
        bool triggerDown = false;
    };

    struct PanelRect {
        float x0, y0, x1, y1, z;
    };

    struct UvRect {
        float u0, v0, u1, v1;
    };

    // 3D oriented plane for the Quest YouTube-style angled right sidebar
    struct AngledPanel {
        XrVector3f topLeft{};
        XrVector3f right{};  // unit vector along +u
        XrVector3f up{};     // unit vector along -v (pointing +Y)
        XrVector3f normal{}; // unit normal facing viewer
        float width = 1.65f;
        float height = 1.65f;

        XrVector3f pointAt(float u, float v, float zOffset = 0.0f) const {
            return {
                topLeft.x + right.x * (u * width) - up.x * (v * height) + normal.x * zOffset,
                topLeft.y + right.y * (u * width) - up.y * (v * height) + normal.y * zOffset,
                topLeft.z + right.z * (u * width) - up.z * (v * height) + normal.z * zOffset,
            };
        }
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

    struct DominantPointer {
        bool active = false;
        bool pressing = false;
        bool prevPressing = false;
        XrPosef pose{};
        bool hitValid = false;
        XrVector3f hitPos{};
        TargetType hoveredType = kNone;
        int hoveredIdx = -1;
        UvRect hoveredUv{};
        float hoveredSeekFrac = 0.0f;
        TargetType lastHoveredType = kNone;
        int lastHoveredIdx = -1;
        std::chrono::steady_clock::time_point lastHoverTime{};

        TargetType pressedType = kNone;
        int pressedIdx = -1;
        float pressedSeekFrac = 0.0f;
    };
    DominantPointer ptr{};

    std::chrono::steady_clock::time_point lastActivityTime = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point sidebarOpenedTime{};
    std::chrono::steady_clock::time_point lastTriggerTime{};
    bool hudVisible = true;

    PanelRect hudPanelRect(float screenDist, float screenWidth) const {
        const float halfH = screenWidth * 0.5f * (9.0f / 16.0f);
        const float hudW = 2.40f;
        const float hudH = 0.90f; // 1024x384 aspect ratio
        const float z = -screenDist + 0.14f;
        const float y1 = -halfH - 0.08f;
        return { -hudW * 0.5f, y1 - hudH, hudW * 0.5f, y1, z };
    }

    AngledPanel rightSidebarPanel(float screenDist, float screenWidth) const {
        AngledPanel ap;
        ap.width = 1.70f;
        ap.height = 1.70f;
        constexpr float kYawRad = 24.0f * 3.14159265f / 180.0f;
        const float c = std::cos(kYawRad);
        const float s = std::sin(kYawRad);
        ap.right = { c, 0.0f, s };
        ap.up = { 0.0f, 1.0f, 0.0f };
        ap.normal = { -s, 0.0f, c };
        const float edgeX = std::min(screenWidth * 0.5f + 0.14f, 2.30f);
        const float edgeZ = -screenDist + 0.16f;
        ap.topLeft = { edgeX, ap.height * 0.5f + 0.02f, edgeZ };
        return ap;
    }

    static UvRect hudButtonUv(int idx) {
        if (idx == 0) return { 0.24f, 0.36f, 0.40f, 0.64f }; // -10s
        if (idx == 1) return { 0.42f, 0.36f, 0.58f, 0.64f }; // BIG Play/Pause
        if (idx == 2) return { 0.60f, 0.36f, 0.76f, 0.64f }; // +10s
        const int k = idx - 3; // 0..7 bottom row
        const float u0 = 0.02f + k * 0.121f;
        return { u0, 0.69f, u0 + 0.112f, 0.94f };
    }

    static UvRect browseZoneUv(int zone) {
        if (zone == 0) return { 0.02f, 0.02f, 0.82f, 0.095f };  // Search bar
        if (zone == 1) return { 0.84f, 0.02f, 0.98f, 0.095f };  // Close
        if (zone >= 2 && zone <= 5) {
            const float u0 = 0.02f + (zone - 2) * 0.2425f;
            return { u0, 0.11f, u0 + 0.2325f, 0.175f };
        }
        if (zone >= 6 && zone <= 13) {
            const int idx = zone - 6;
            const int col = idx % 2;
            const int row = idx / 2;
            const float u0 = col == 0 ? 0.02f : 0.51f;
            const float u1 = col == 0 ? 0.49f : 0.98f;
            const float v0 = 0.195f + row * 0.177f;
            return { u0, v0, u1, v0 + 0.165f };
        }
        if (zone == 14) return { 0.02f, 0.91f, 0.34f, 0.98f };  // Prev page
        return { 0.66f, 0.91f, 0.98f, 0.98f };                  // Next page
    }

    static bool hitTestKeyboard(float u, float v, int& outKeyCode, UvRect& outRect) {
        // Row 0: Backspace (0) & Back (1)
        if (v >= 0.03f && v <= 0.12f) {
            if (u >= 0.62f && u <= 0.79f) { outKeyCode = 0; outRect = { 0.62f, 0.03f, 0.79f, 0.12f }; return true; }
            if (u >= 0.81f && u <= 0.98f) { outKeyCode = 1; outRect = { 0.81f, 0.03f, 0.98f, 0.12f }; return true; }
        }
        // Row 1: 8 Chinese Quick-Search Chips (10..17)
        if (v >= 0.15f && v <= 0.25f) {
            for (int i = 0; i < 8; ++i) {
                const float u0 = 0.02f + i * 0.121f;
                const float u1 = u0 + 0.112f;
                if (u >= u0 && u <= u1) { outKeyCode = 10 + i; outRect = { u0, 0.15f, u1, 0.25f }; return true; }
            }
        }
        // Rows 2..5: 4x10 QWERTY + numbers (20..59)
        for (int r = 0; r < 4; ++r) {
            const float v0 = 0.28f + r * 0.132f;
            const float v1 = v0 + 0.118f;
            if (v >= v0 && v <= v1) {
                for (int col = 0; col < 10; ++col) {
                    const float u0 = 0.02f + col * 0.0965f;
                    const float u1 = u0 + 0.088f;
                    if (u >= u0 && u <= u1) {
                        outKeyCode = 20 + r * 10 + col;
                        outRect = { u0, v0, u1, v1 };
                        return true;
                    }
                }
            }
        }
        // Row 6: Clear (60) | Space (61) | Search (62)
        if (v >= 0.83f && v <= 0.95f) {
            if (u >= 0.02f && u <= 0.24f) { outKeyCode = 60; outRect = { 0.02f, 0.83f, 0.24f, 0.95f }; return true; }
            if (u >= 0.26f && u <= 0.64f) { outKeyCode = 61; outRect = { 0.26f, 0.83f, 0.64f, 0.95f }; return true; }
            if (u >= 0.66f && u <= 0.98f) { outKeyCode = 62; outRect = { 0.66f, 0.83f, 0.98f, 0.95f }; return true; }
        }
        return false;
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
        if (enabled) LOGI("YouTube VR Spatial UI/UX enabled (Hands L=%d R=%d + Controllers)", leftTracker != XR_NULL_HANDLE, rightTracker != XR_NULL_HANDLE);
    }

    void dispatchAction(JNIEnv* env, int action) {
        if (!gBridge || !onGestureMethod) return;
        env->CallVoidMethod(gBridge, onGestureMethod, static_cast<jint>(action));
        clearJavaException(env, "gesture action dispatch");
    }

    void executeTarget(JNIEnv* env, TargetType type, int idx, float seekFrac) {
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(now - lastTriggerTime).count() < 0.16f) return;
        lastTriggerTime = now;
        lastActivityTime = now;

        if (type == kSeekBar) {
            const int pct = std::clamp(static_cast<int>(std::round(seekFrac * 100.0f)), 0, 100);
            LOGI("HUD Seek Bar -> %d%%", pct);
            dispatchAction(env, kActionSeekPercentBase + pct);
            return;
        }
        if (type == kSidebarKey) {
            LOGI("VR Keyboard Key %d", idx);
            dispatchAction(env, kActionKbKeyBase + idx);
            return;
        }
        if (type == kSidebarBrowse) {
            if (idx == 0) {
                gKeyboardVisible.store(true);
                sidebarOpenedTime = now;
                dispatchAction(env, kActionOpenKeyboard);
            } else if (idx == 1) {
                gKeyboardVisible.store(false);
                gPickerVisible.store(false);
            } else if (idx >= 2 && idx <= 5) {
                dispatchAction(env, kActionPickTabBase + (idx - 2));
            } else if (idx >= 6 && idx <= 13) {
                dispatchAction(env, kActionPickVideoBase + (idx - 6));
            } else if (idx == 14) {
                dispatchAction(env, kActionPagePrev);
            } else if (idx == 15) {
                dispatchAction(env, kActionPageNext);
            }
            return;
        }
        if (type == kHudBtn) {
            switch (idx) {
                case 0: dispatchAction(env, kActionRewind10s); break;
                case 1: dispatchAction(env, kActionPlayPause); break;
                case 2: dispatchAction(env, kActionForward10s); break;
                case 3: {
                    const bool next = !gCurvedScreen.load();
                    gCurvedScreen.store(next);
                    LOGI("HUD: Curved Screen -> %d", next ? 1 : 0);
                    break;
                }
                case 4: {
                    const float w = std::clamp(gScreenWidth.load() - 0.45f, 2.0f, 6.2f);
                    gScreenWidth.store(w);
                    break;
                }
                case 5: {
                    const float w = std::clamp(gScreenWidth.load() + 0.45f, 2.0f, 6.2f);
                    gScreenWidth.store(w);
                    break;
                }
                case 6: {
                    const bool next = !gMode3d.load();
                    gMode3d.store(next);
                    break;
                }
                case 7: {
                    const float d = std::clamp(gDepthStrength.load() - 0.004f, 0.0f, 0.032f);
                    gDepthStrength.store(d);
                    break;
                }
                case 8: {
                    const float d = std::clamp(gDepthStrength.load() + 0.004f, 0.0f, 0.032f);
                    gDepthStrength.store(d);
                    break;
                }
                case 9:
                    dispatchAction(env, kActionCycleQuality);
                    break;
                case 10: {
                    const bool next = !gPickerVisible.load();
                    gPickerVisible.store(next);
                    if (!next) gKeyboardVisible.store(false);
                    if (next) {
                        sidebarOpenedTime = now;
                        dispatchAction(env, kActionOpenPicker);
                    }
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
        return fz < -0.20f;
    }

    static bool intersectAngledPanel(const XrVector3f& o, float fx, float fy, float fz,
                                     const AngledPanel& ap, float& outU, float& outV, XrVector3f& outHit) {
        const float denom = fx * ap.normal.x + fy * ap.normal.y + fz * ap.normal.z;
        if (denom > -0.15f) return false;
        const float dx = ap.topLeft.x - o.x;
        const float dy = ap.topLeft.y - o.y;
        const float dz = ap.topLeft.z - o.z;
        const float t = (dx * ap.normal.x + dy * ap.normal.y + dz * ap.normal.z) / denom;
        if (t < 0.2f || t > 9.0f) return false;
        const float hx = o.x + fx * t;
        const float hy = o.y + fy * t;
        const float hz = o.z + fz * t;
        const float rx = hx - ap.topLeft.x;
        const float ry = hy - ap.topLeft.y;
        const float rz = hz - ap.topLeft.z;
        const float u = (rx * ap.right.x + ry * ap.right.y + rz * ap.right.z) / ap.width;
        const float v = -(rx * ap.up.x + ry * ap.up.y + rz * ap.up.z) / ap.height;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return false;
        outU = u;
        outV = v;
        outHit = { hx + ap.normal.x * 0.01f, hy + ap.normal.y * 0.01f, hz + ap.normal.z * 0.01f };
        return true;
    }

    void tick(JNIEnv* env, XrSpace space, XrTime time, bool focused,
              const ControllerRay& ctrlL, const ControllerRay& ctrlR) {
        if (!focused) return;
        const auto now = std::chrono::steady_clock::now();

        if (enabled) {
            pollHandSkeleton(leftTracker, space, time, leftHand);
            pollHandSkeleton(rightTracker, space, time, rightHand);
        }

        struct Candidate { bool ok; XrPosef pose; bool down; };
        Candidate chosen{false, {}, false};
        auto tryCandidate = [&](bool active, const XrPosef& pose, bool down) {
            if (!active) return;
            float tfx, tfy, tfz;
            if (!rayForward(pose, tfx, tfy, tfz)) return;
            if (!chosen.ok || (down && !chosen.down)) chosen = { true, pose, down };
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
        const bool sidebarOpen = gPickerVisible.load();
        const bool kbOpen = gKeyboardVisible.load();
        const PanelRect hud = hudPanelRect(screenDist, screenWidth);
        const AngledPanel sidebar = rightSidebarPanel(screenDist, screenWidth);

        float fx = 0, fy = 0, fz = 0;
        if (ptr.active && rayForward(ptr.pose, fx, fy, fz)) {
            const auto& p = ptr.pose.position;
            // Wake HUD when aiming downward toward controls or pressing
            const float st = (-screenDist - p.z) / fz;
            if (st > 0.2f && st < 9.0f) {
                const float sy = p.y + fy * st;
                if (sy < 0.05f || ptr.pressing) lastActivityTime = now;
            }
        }

        hudVisible = !gIsPlaying.load() ||
            (std::chrono::duration<float>(now - lastActivityTime).count() < 3.5f);
        gHudVisible.store(hudVisible);

        if (ptr.active && rayForward(ptr.pose, fx, fy, fz)) {
            const auto& p = ptr.pose.position;

            // 1. Hit-test Angled Right Sidebar (if open)
            if (sidebarOpen) {
                float u = 0, v = 0;
                XrVector3f hit{};
                if (intersectAngledPanel(p, fx, fy, fz, sidebar, u, v, hit)) {
                    ptr.hitValid = true;
                    ptr.hitPos = hit;
                    if (kbOpen) {
                        int keyCode = -1;
                        UvRect r{};
                        if (hitTestKeyboard(u, v, keyCode, r)) {
                            ptr.hoveredType = kSidebarKey;
                            ptr.hoveredIdx = keyCode;
                            ptr.hoveredUv = r;
                        }
                    } else {
                        for (int z = 0; z < kNumBrowseZones; ++z) {
                            const UvRect r = browseZoneUv(z);
                            if (u >= r.u0 && u <= r.u1 && v >= r.v0 && v <= r.v1) {
                                ptr.hoveredType = kSidebarBrowse;
                                ptr.hoveredIdx = z;
                                ptr.hoveredUv = r;
                                break;
                            }
                        }
                    }
                }
            }

            // 2. Hit-test Layered Bottom HUD (if visible and not hovering sidebar)
            if (hudVisible && ptr.hoveredType == kNone) {
                const float ht = (hud.z - p.z) / fz;
                if (ht > 0.2f && ht < 9.0f) {
                    const float hx = p.x + fx * ht;
                    const float hy = p.y + fy * ht;
                    const float u = (hx - hud.x0) / (hud.x1 - hud.x0);
                    const float v = (hud.y1 - hy) / (hud.y1 - hud.y0);
                    if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
                        ptr.hitValid = true;
                        ptr.hitPos = { hx, hy, hud.z + 0.01f };
                        lastActivityTime = now;
                        if (u >= 0.03f && u <= 0.97f && v >= 0.14f && v <= 0.33f) {
                            ptr.hoveredType = kSeekBar;
                            ptr.hoveredIdx = 0;
                            ptr.hoveredSeekFrac = std::clamp((u - 0.03f) / 0.94f, 0.0f, 1.0f);
                        } else {
                            for (int i = 0; i < kNumHudBtns; ++i) {
                                const UvRect r = hudButtonUv(i);
                                if (u >= r.u0 - 0.005f && u <= r.u1 + 0.005f &&
                                    v >= r.v0 - 0.008f && v <= r.v1 + 0.008f) {
                                    ptr.hoveredType = kHudBtn;
                                    ptr.hoveredIdx = i;
                                    ptr.hoveredUv = r;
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

        const bool sidebarGuarded = sidebarOpen &&
            (std::chrono::duration<float>(now - sidebarOpenedTime).count() < 0.45f);

        if (ptr.pressing && !ptr.prevPressing) {
            TargetType t = ptr.hoveredType;
            int idx = ptr.hoveredIdx;
            if (t == kNone && ptr.lastHoveredType != kNone &&
                std::chrono::duration<float>(now - ptr.lastHoverTime).count() < 0.18f) {
                t = ptr.lastHoveredType;
                idx = ptr.lastHoveredIdx;
            }
            if ((t == kSidebarBrowse || t == kSidebarKey) && sidebarGuarded) {
                t = kNone;
                idx = -1;
            }
            ptr.pressedType = t;
            ptr.pressedIdx = idx;
            ptr.pressedSeekFrac = ptr.hoveredSeekFrac;
        } else if (!ptr.pressing && ptr.prevPressing) {
            if (ptr.pressedType != kNone) {
                const bool stillSame = (ptr.hoveredType == ptr.pressedType && ptr.hoveredIdx == ptr.pressedIdx) ||
                    (ptr.lastHoveredType == ptr.pressedType && ptr.lastHoveredIdx == ptr.pressedIdx &&
                     std::chrono::duration<float>(now - ptr.lastHoverTime).count() < 0.22f);
                const bool blocked = (ptr.pressedType == kSidebarBrowse || ptr.pressedType == kSidebarKey) && sidebarGuarded;
                if (stillSame && !blocked) {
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

    void drawAngledBorder(const float* mvp, const AngledPanel& ap, const UvRect& uv, float r, float g, float b, float a) {
        const auto tl = ap.pointAt(uv.u0, uv.v0, 0.006f);
        const auto tr = ap.pointAt(uv.u1, uv.v0, 0.006f);
        const auto br = ap.pointAt(uv.u1, uv.v1, 0.006f);
        const auto bl = ap.pointAt(uv.u0, uv.v1, 0.006f);
        std::vector<float> loop = {
            tl.x, tl.y, tl.z,  tr.x, tr.y, tr.z,
            tr.x, tr.y, tr.z,  br.x, br.y, br.z,
            br.x, br.y, br.z,  bl.x, bl.y, bl.z,
            bl.x, bl.y, bl.z,  tl.x, tl.y, tl.z,
        };
        glLineWidth(4.5f);
        drawGeom(mvp, loop, GL_LINES, r, g, b, a);
    }

    void drawTexturedQuad(const float* mvp, const float* quad20, GLuint tex) {
        if (!uiProg || !tex) return;
        glUseProgram(uiProg);
        glUniformMatrix4fv(locUiMvp, 1, GL_FALSE, mvp);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glUniform1i(locUiTex, 0);
        glBindVertexArray(uiVao);
        glBindBuffer(GL_ARRAY_BUFFER, uiVbo);
        glBufferData(GL_ARRAY_BUFFER, 20 * sizeof(float), quad20, GL_DYNAMIC_DRAW);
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

        // 1. Layered YouTube VR Bottom HUD
        if (hudVisible && hudTexReady && hudTex) {
            const PanelRect hud = hudPanelRect(screenDist, screenWidth);
            const float q[] = {
                hud.x0, hud.y0, hud.z,  0.0f, 1.0f,
                hud.x1, hud.y0, hud.z,  1.0f, 1.0f,
                hud.x0, hud.y1, hud.z,  0.0f, 0.0f,
                hud.x1, hud.y1, hud.z,  1.0f, 0.0f,
            };
            drawTexturedQuad(mvp, q, hudTex);

            if (ptr.hoveredType == kHudBtn && ptr.hoveredIdx >= 0) {
                const UvRect r = ptr.hoveredUv;
                const float x0 = hud.x0 + r.u0 * (hud.x1 - hud.x0);
                const float x1 = hud.x0 + r.u1 * (hud.x1 - hud.x0);
                const float y1 = hud.y1 - r.v0 * (hud.y1 - hud.y0);
                const float y0 = hud.y1 - r.v1 * (hud.y1 - hud.y0);
                const bool down = (ptr.pressedType == kHudBtn && ptr.pressedIdx == ptr.hoveredIdx);
                drawBorder(mvp, x0, y0, x1, y1, hud.z + 0.005f, 0.012f,
                           down ? 1.0f : 0.30f, down ? 1.0f : 0.92f, 1.0f, 0.95f);
            } else if (ptr.hoveredType == kSeekBar) {
                const float sx = hud.x0 + (0.03f + ptr.hoveredSeekFrac * 0.94f) * (hud.x1 - hud.x0);
                const float sy = hud.y1 - 0.235f * (hud.y1 - hud.y0);
                drawRect(mvp, sx - 0.016f, sy - 0.055f, sx + 0.016f, sy + 0.055f, hud.z + 0.006f, 1.0f, 1.0f, 1.0f, 0.95f);
            }
        }

        // 2. Angled 24° Right Sidebar (2-col recommendations OR VR Search Keyboard)
        if (gPickerVisible.load() && pickerTexReady && pickerTex) {
            const AngledPanel ap = rightSidebarPanel(screenDist, screenWidth);
            const auto bl = ap.pointAt(0.0f, 1.0f);
            const auto br = ap.pointAt(1.0f, 1.0f);
            const auto tl = ap.pointAt(0.0f, 0.0f);
            const auto tr = ap.pointAt(1.0f, 0.0f);
            const float q[] = {
                bl.x, bl.y, bl.z,  0.0f, 1.0f,
                br.x, br.y, br.z,  1.0f, 1.0f,
                tl.x, tl.y, tl.z,  0.0f, 0.0f,
                tr.x, tr.y, tr.z,  1.0f, 0.0f,
            };
            drawTexturedQuad(mvp, q, pickerTex);

            if (ptr.hoveredType == kSidebarBrowse || ptr.hoveredType == kSidebarKey) {
                const bool down = (ptr.pressedType == ptr.hoveredType && ptr.pressedIdx == ptr.hoveredIdx);
                drawAngledBorder(mvp, ap, ptr.hoveredUv,
                                 down ? 1.0f : 0.28f, down ? 1.0f : 0.92f, 1.0f, 1.0f);
            }
        }

        // 3. Hand skeletons + Single Dominant Laser Ray
        const bool showPointer = hudVisible || gPickerVisible.load();
        if (enabled && showPointer) {
            renderSkeleton(mvp, leftHand);
            renderSkeleton(mvp, rightHand);
        }
        if (ptr.active && showPointer) {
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
