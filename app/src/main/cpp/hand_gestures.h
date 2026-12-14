#pragma once
// Included by native_bridge.cpp inside its anonymous namespace.
// Native Meta Quest 3 Hand Tracking Gestures (XR_EXT_hand_tracking + XR_FB_hand_tracking_aim):
// - Right index quick pinch (< 0.35s): toggle 2D / 3D
// - Right index pinch + vertical drag: adjust 3D depth strength (0.00..0.08)
// - Left index quick pinch (< 0.35s): play / pause (JNI callback)
// - Left index pinch + horizontal drag: adjust cinema screen width (2.0m..6.0m)

struct HandGestures {
    static constexpr int kActionPlayPause = 1;

    PFN_xrCreateHandTrackerEXT createTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT destroyTracker = nullptr;
    PFN_xrLocateHandJointsEXT locateJoints = nullptr;
    XrHandTrackerEXT leftTracker = XR_NULL_HANDLE;
    XrHandTrackerEXT rightTracker = XR_NULL_HANDLE;
    jmethodID onGestureMethod = nullptr;
    bool enabled = false;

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
        if (enabled) LOGI("Quest Hand Tracking gestures enabled (L=%d R=%d)", leftTracker != XR_NULL_HANDLE, rightTracker != XR_NULL_HANDLE);
    }

    void dispatchAction(JNIEnv* env, int action) {
        if (!gBridge || !onGestureMethod) return;
        env->CallVoidMethod(gBridge, onGestureMethod, static_cast<jint>(action));
        clearJavaException(env, "gesture action dispatch");
    }

    void pollHand(JNIEnv* env, XrHandTrackerEXT tracker, XrSpace space, XrTime time, bool isRight) {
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

        const bool validAim = (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB) != 0;
        const bool isPinch = validAim && ((aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0);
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
            if (isRight && std::fabs(dy) > 0.03f) {
                st.dragged = true;
                const float next = std::clamp(st.baseValue + dy * 0.16f, 0.0f, 0.08f);
                gDepthStrength.store(next);
            } else if (!isRight && std::fabs(dx) > 0.04f) {
                st.dragged = true;
                const float nextW = std::clamp(st.baseValue + dx * 4.0f, 2.0f, 6.0f);
                gScreenWidth.store(nextW);
            }
        } else if (!isPinch && st.pinching) {
            const float heldSec = std::chrono::duration<float>(now - st.startTime).count();
            if (!st.dragged && heldSec < 0.40f) {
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

    void close() {
        if (destroyTracker) {
            if (leftTracker != XR_NULL_HANDLE) destroyTracker(leftTracker);
            if (rightTracker != XR_NULL_HANDLE) destroyTracker(rightTracker);
        }
        leftTracker = XR_NULL_HANDLE;
        rightTracker = XR_NULL_HANDLE;
        enabled = false;
    }
};
