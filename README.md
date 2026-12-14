# Quest 3 AI 3D Tube (`quest3-ai3d-tube`)

An open-source, standalone **Meta Quest 3 OpenXR** application that converts standard 2D videos (and YouTube streams) into **real-time stereoscopic 3D** on-device using GPU-accelerated AI depth estimation — with zero PC required and zero subscription fees.

開源、免費的 **Meta Quest 3 原生 OpenXR 應用程式**：在頭盔本機利用 GPU AI 深度模型，即時將 2D 影片與 YouTube 轉為左右眼立體 3D 巨幕播放。

---

## Architecture / 模組化架構

The codebase is intentionally split into **4 independent modules** so multiple developers or parallel AI / ChatGPT sessions can work simultaneously without merge conflicts:

| Module | Directory | Responsibility |
| :--- | :--- | :--- |
| **1. Video Source** | `app/src/main/java/.../source/` | Resolve YouTube / HLS / MP4 URLs (`VideoSource` contract) |
| **2. AI Depth Engine** | `app/src/main/java/.../depth/` | Async LiteRT/TFLite GPU depth estimation (`DepthEngine` contract) |
| **3. OpenXR Stereo Renderer** | `app/src/main/cpp/` + `.../xr/` | Native C++ OpenXR stereo cinema & GLSL DIBR parallax shaders |
| **4. VR UI & Remote Bridge** | `app/src/main/java/.../ui/` | Runtime `ControlState`, LAN HTTP bridge (`:8787`), & VR controls |

See [docs/ARCHITECTURE.md](./docs/ARCHITECTURE.md) and [docs/HANDOFF.md](./docs/HANDOFF.md) for parallel ChatGPT workstream prompts.

---

## Build & Install (via GitHub Actions CI)

Every push to `main` or PR automatically builds an `arm64-v8a` Quest 3 Debug APK via `.github/workflows/build-apk.yml`.

1. Download `quest3-ai3d-tube-debug-apk` from the GitHub Actions run.
2. Install onto Meta Quest 3 via ADB:
   ```bash
   adb install -r app-debug.apk
   ```
3. Launch with a test video URL:
   ```bash
   adb shell am start -n com.magic76.ai3dtube/.MainActivity \
     --es url "https://commondatastorage.googleapis.com/gtv-videos-bucket/sample/BigBuckBunny.mp4"
   ```
4. Tune 3D depth strength live from your phone or PC on the same Wi-Fi:
   ```bash
   curl "http://<quest3-ip>:8787/3d?enabled=1&strength=0.03"
   curl "http://<quest3-ip>:8787/play?url=https%3A%2F%2F..."
   ```

---

## License

MIT License ([LICENSE](./LICENSE)). Built with Khronos OpenXR, AndroidX Media3, and TensorFlow Lite / LiteRT.
