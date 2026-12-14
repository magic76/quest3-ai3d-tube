# Workstream B: live depth integration

No MainActivity, JNI, renderer, source, UI or Gradle dependency changes. The Stage 1
dummy loop remains until the local integrator removes it. Do not run both engines.

## Wiring (C / local integrator)

Create one `VideoDepthPipeline(applicationContext, NativeXrBridge::nativeUploadDepthMap)`
per playback session, before registering the optional C callback. On the EGL render
thread, after updating the external OES texture, sample the **same** video image as the
cinema shader into a 256×256 RGBA8 FBO (apply the video texture transform once, consistently).
Pass `pipeline.offerRgba(buffer, rowStride = 1024, bottomUp = true)` for glReadPixels.
For a top-down producer, use bottomUp=false. ByteArray and ByteBuffer overloads exist.
Pixel order R,G,B,A; stride is bytes; buffer.position() points to the first pixel,
and limit must cover the last row (padding after last row not required). Buffer
position/limit are unchanged; producer owns memory and can immediately reuse it.
The callback copies at most 256 KiB, never waits for inference or a contended lock;
false means drop, never retry on render thread. GL readback itself is C's responsibility
(use throttled/asynchronous readback where possible). Sampling max ~30 Hz; pending
frame is overwritten by a newer accepted frame. No accumulating queue.

Worker converts to opaque ARGB (top-down), invokes DepthEngine and applies EMA
(alpha=0.35). Output is GL_R8, row zero = bottom of the sampled FBO (v=0), x left
to right, 0..255 inverse depth (near = high). Receiver must copy the ByteArray
synchronously, as nativeUploadDepthMap does with its staging buffer. Do not flip
again on C side. Confirm same UV transform/orientation for video and depth.
Upload occurs on the depth worker, not EGL. Unregister callback and close pipeline
on a lifecycle thread before nativeStop; close joins the worker and must not be
called on render thread. Recreate pipeline on source discontinuities (seek/media
change) to reset EMA; clear native stale depth before enabling 3D again.
Keep 2D if modelLoaded is false; no fake depth is uploaded by this pipeline.

## Model / diagnostics

MiDaS v2.1 Small, FP16 weights with FLOAT32 NHWC input [1,256,256,3] and inverse
depth output [1,256,256]. Source: https://huggingface.co/litert-community/MiDaS-small/commit/b6f24f361d9e1bce8f33e970aebcb9e5e2d1a12c
SHA256: bec9bce704789e504ec306196fcb0aabe90fd25c2b9d7db382339741950890ca
Model card identifies MiDaS weights MIT (Intel ISL), EfficientNet-Lite3 Apache-2.0.
Original: https://github.com/isl-org/MiDaS ; backbone:
https://github.com/tensorflow/tpu/tree/master/models/official/efficientnet/lite
Ranftl et al., Towards Robust Monocular Depth Estimation: Mixing Datasets for
Zero-shot Cross-dataset Transfer. Preserve upstream notices with distribution.
Model downloaded to ignored assets/models/midas_v21_small.tflite by CI, no binary in git.

GPU delegate initialized, invoked and closed on one worker; legacy DepthEngine
constructor defaults to CPU because its existing coroutine can migrate threads.
GPU failure attempts CPU; incompatible tensor shapes or missing model are logged.
FP16 classic interpreter CPU compatibility and Quest GPU performance are not guaranteed.
Check logcat tags TfliteDepthEngine and VideoDepthPipeline for loaded=true, backend,
frame count and mean inference milliseconds. 20–30 Hz is a target, not a guarantee.

## Verification

Standalone JVM (from repo root, Kotlin compiler + Java required):
```sh
d=app/src/main/java/com/magic76/ai3dtube/depth
cp "$d/tests/DepthCoreChecks.kt.txt" /tmp/DepthCoreChecks.kt
kotlinc "$d/RgbaMailbox.kt" /tmp/DepthCoreChecks.kt -include-runtime -d /tmp/depth-checks.jar
java -jar /tmp/depth-checks.jar
```
Run workflow Build Quest 3 APK or use its verified download step then
`gradle assembleDebug --stacktrace`. A build does not prove interpreter load.
After local integration, verify on Quest with real video, asymmetric top/bottom
test image, rapid seeks, source switch, 2D/3D, dropped frames and shutdown;
check modelLoaded and measured throughput while tracking render frame pacing.
