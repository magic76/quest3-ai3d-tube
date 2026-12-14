# AGENTS.md — Multi-Agent & Parallel ChatGPT Development Rules

This repository is designed for **parallel development across multiple independent ChatGPT / AI agent conversations**. Follow these rules strictly to prevent merge conflicts and broken builds.

## 1. Strict Module Ownership (Do Not Cross Boundaries)

Each PR / conversation must own **only ONE workstream**:

- **Workstream A (Video Source)**: `app/src/main/java/com/magic76/ai3dtube/source/**`
- **Workstream B (AI Depth Engine)**: `app/src/main/java/com/magic76/ai3dtube/depth/**`
- **Workstream C (OpenXR & Shaders)**: `app/src/main/cpp/**`, `app/src/main/java/com/magic76/ai3dtube/xr/**`
- **Workstream D (VR UI & Remote Control)**: `app/src/main/java/com/magic76/ai3dtube/ui/**`

Shared wiring files (`MainActivity.kt`, `app/build.gradle.kts`, `AndroidManifest.xml`) should only be touched when necessary and with minimal, additive changes.

## 2. Preserve Public Contracts

Never break these interfaces without updating all callers in the same PR:
- `com.magic76.ai3dtube.source.VideoSource` (`supports`, `resolve`)
- `com.magic76.ai3dtube.depth.DepthEngine` (`inputWidth`, `inputHeight`, `estimate`, `close`)
- `com.magic76.ai3dtube.xr.NativeXrBridge` (JNI method signatures)
- `com.magic76.ai3dtube.ui.ControlState`

## 3. Build & Quality Gate

- Every PR must pass the **Build Quest 3 APK** GitHub Actions workflow (`gradle assembleDebug`).
- Never commit binary `.apk`, `.tflite` models (>5 MB), keystores, personal LAN IPs, or credentials.
- Keep `arm64-v8a` OpenXR + GLES3 compatibility intact for Meta Quest 3 (`minSdk 29`, `compileSdk 34`).

## 4. Handoff Protocol

Before starting a new feature, read `docs/ARCHITECTURE.md` and pick one prompt card from `docs/HANDOFF.md`. Create one branch & PR per workstream (`feat/ws-a-youtube`, `feat/ws-b-depth`, `feat/ws-c-openxr`, `feat/ws-d-ui`).
