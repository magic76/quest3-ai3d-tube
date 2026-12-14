# Multi-ChatGPT Parallel Handoff Guide

你可以同時開 **4 個獨立的 ChatGPT 對話**，分別貼上以下 4 張任務卡。每個對話只改自己的模組目錄，彼此不衝突，全部靠 GitHub Actions 自動編譯 APK 驗證！

---

## Workstream A — YouTube 串流解析與搜尋（`source/`）

> **可直接複製貼給 ChatGPT 對話 A：**
>
> 請協助開發公開倉庫 `magic76/quest3-ai3d-tube` 的 **Workstream A（YouTube 串流解析模組）**。
> 先閱讀 `AGENTS.md` 與 `docs/ARCHITECTURE.md`。
>
> - **負責範圍**：`app/src/main/java/com/magic76/ai3dtube/source/`（可於 `app/build.gradle.kts` 新增所需開源依賴）
> - **禁止修改**：`cpp/`、`depth/`、`ui/`
> - **目標**：
>   1. 整合開源 `NewPipeExtractor`（或等效免 API Key 開源方案），實作 `YouTubeSource : VideoSource`，支援解析標準 YouTube 影片網址（`youtube.com/watch?v=...`、`youtu.be/...`、`youtube.com/shorts/...`）回傳最適合 Quest 3 的 1080p/720p MP4 或 HLS `ResolvedStream`。
>   2. 在 `VideoSourceRegistry` 中將 `YouTubeSource` 排在 `DirectUrlSource` 之前。
>   3. 新增 `YouTubeSearchService`（輸入關鍵字回傳前 15 筆 `{title, url, thumbnailUrl, durationSec}`）供 Workstream D 的 UI 呼叫。
>   4. 確保分支 PR 通過 GitHub Actions `Build Quest 3 APK`。

---

## Workstream B — 即時影片畫面取樣 & AI 深度加速（`depth/`）

> **可直接複製貼給 ChatGPT 對話 B：**
>
> 請協助開發公開倉庫 `magic76/quest3-ai3d-tube` 的 **Workstream B（AI 深度引擎與畫面取樣）**。
> 先閱讀 `AGENTS.md` 與 `docs/ARCHITECTURE.md`。
>
> - **負責範圍**：`app/src/main/java/com/magic76/ai3dtube/depth/`（以及 `.github/workflows/build-apk.yml` 的模型自動下載步驟）
> - **禁止修改**：`source/`、`cpp/`、`ui/`
> - **目標**：
>   1. 取代 `MainActivity` 中的 `dummy` 畫面取樣：建立即時從 ExoPlayer 影片流擷取 `256×256` 縮圖的管線（例如透過獨立 `ImageReader` 或低耗 GL FBO readback），以目標 20–30 Hz 送入 `TfliteDepthEngine.estimate()`。
>   2. 在 GitHub Actions workflow 中加入自動下載開源 `MiDaS v2.1 Small`（或量化 `Depth Anything V2 Small`）TFLite 模型至 `app/src/main/assets/models/midas_v21_small.tflite`（不提交進 Git），並確認 `isModelLoaded() == true`。
>   3. 加入時間平滑（Temporal EMA smoothing）減少相鄰幀深度閃爍，並記錄平均推理毫秒數（ms）。
>   4. 確保分支 PR 通過 GitHub Actions `Build Quest 3 APK`。

---

## Workstream C — OpenXR 畫面更新、曲面巨幕 & DIBR 品質強化（`cpp/` + `xr/`）

> **可直接複製貼給 ChatGPT 對話 C：**
>
> 請協助開發公開倉庫 `magic76/quest3-ai3d-tube` 的 **Workstream C（OpenXR 原生渲染與 3D Shader）**。
> 先閱讀 `AGENTS.md` 與 `docs/ARCHITECTURE.md`。
>
> - **負責範圍**：`app/src/main/cpp/**`、`app/src/main/java/com/magic76/ai3dtube/xr/**`
> - **禁止修改**：`source/`、`depth/`、`ui/`
> - **目標**：
>   1. 補完 `SurfaceTexture.updateTexImage()` 與 OpenXR EGL Thread 的正確綁定（透過 JNI callback 在渲染迴圈安全呼叫 `updateTexImage()`），確保 ExoPlayer 影片每一幀正確顯示在巨幕上。
>   2. 將平面 Quad 升級為可切換的**微曲面巨幕（Curved Cinema Mesh）**，並優化 `shaders.h` 的 DIBR 演算法（加入前景遮擋檢測／簡易 Hole-Filling 減少邊緣撕裂）。
>   3. 補上 OpenXR 手把基本動作（A 鍵切換 2D/3D、搖桿上下調整 `depthStrength`）。
>   4. 確保分支 PR 通過 GitHub Actions `Build Quest 3 APK`。

---

## Workstream D — 空間控制面板 & 外部手機遙控整合（`ui/`）

> **可直接複製貼給 ChatGPT 對話 D：**
>
> 請協助開發公開倉庫 `magic76/quest3-ai3d-tube` 的 **Workstream D（遙控介面與選片面板）**。
> 先閱讀 `AGENTS.md` 與 `docs/ARCHITECTURE.md`。
>
> - **負責範圍**：`app/src/main/java/com/magic76/ai3dtube/ui/**`
> - **禁止修改**：`cpp/`、`depth/`、`source/`
> - **目標**：
>   1. 擴充 `RemoteControlServer`（port `8787`）：提供內建行動版網頁 UI（`GET /`），讓使用者用手機開 `http://<quest3-ip>:8787` 就能直接貼 YouTube 網址、搜尋影片、切換 2D/3D、拖動 3D 強度滑桿、調整巨幕距離與寬度、控制播放／暫停／進度。
>   2. 新增 `/play-pause`、`/seek?ms=...`、`/screen?dist=3.2&width=3.6` API 端點並回傳即時狀態 JSON。
>   3. 確保分支 PR 通過 GitHub Actions `Build Quest 3 APK`。
