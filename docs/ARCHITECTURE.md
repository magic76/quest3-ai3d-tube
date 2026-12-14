# Architecture (`quest3-ai3d-tube`)

## High-Level Data Flow

```text
[User URL / YouTube Link / LAN HTTP :8787]
                  │
                  ▼
     Module 1: VideoSourceRegistry (source/)
     (YouTubeSource -> DirectUrlSource)
                  │ ResolvedStream (MP4 / HLS / DASH)
                  ▼
       AndroidX Media3 ExoPlayer
       (Hardware H.264/VP9/AV1 decode)
                  │
         SurfaceTexture (OES)
          ┌───────┴───────────────────┐
          ▼                           ▼
Module 3: OpenXR Stereo       Module 2: DepthEngine (depth/)
Renderer (cpp/ + xr/)         (Async LiteRT GPU Delegate, 256x256)
- 72/90 Hz Head Tracking      - Decoupled from VR frame pacing
- Left/Right Swapchains       - Uploads GL_R8 depth texture
- GLSL DIBR Parallax Shader ◄─┘
          │
          ▼
   Meta Quest 3 Stereo Display
```

## Key Design Decisions

1. **Decoupled Frame Pacing (Anti-Motion-Sickness)**:
   - VR head tracking and OpenXR frame submission run on a dedicated native C++ thread at full 72–90 Hz.
   - AI depth inference runs asynchronously on a background thread and uploads a `GL_R8` texture via a mutex-protected staging buffer. Even if depth inference runs at 20–30 Hz, head rotation remains silky-smooth.
2. **Conservative Stereo Depth**:
   - Default `depthStrength = 0.025f` with 5-tap depth smoothing in `shaders.h` to reduce edge tearing (disocclusion artifacts) and eye strain.
3. **Zero-Friction Remote Control**:
   - `RemoteControlServer` (`:8787`) allows casting URLs and live-tuning `depthStrength` / `mode3d` from a phone (including `adb-tv-hub`) without typing inside VR.

## Stage Roadmap

- **Stage 1 (Current Baseline)**: Compilable OpenXR stereo cinema APK, direct URL playback, TFLite GPU depth engine skeleton, LAN HTTP `:8787` control bridge, GitHub Actions CI.
- **Stage 2 (Parallel Workstreams A/B/C/D)**: See `docs/HANDOFF.md`.
