# GTA:SA 安卓版实时帧数检测插件 (`libFPSMonitor.so`)

基于 **AndroidModLoader (AML)** 开发的《侠盗猎车手：圣安地列斯》安卓端实时帧率（FPS）与帧耗时（ms）显示插件，同时支持 **32 位（`armeabi-v7a`，如 2.00）** 与 **64 位（`arm64-v8a`，如 2.10 / 2.11）**。

## 功能特点

- 使用系统单调时钟 (`CLOCK_MONOTONIC`) 实时计算真实帧率与单帧耗时（如 `FPS: 60 (16.7ms)`）。
- 按帧率自动变色：`>= 50` 绿色、`30~49` 黄色、`< 30` 红色。
- 自动生成配置文件 `net.gtasa.fpsmonitor.ini`，可随时修改显示位置、字体大小、刷新间隔和是否显示耗时，无需重新编译。

## 手机端云端编译步骤（GitHub Actions）

1. 将本压缩包解压后的全部文件（注意保留 `.github/workflows/build.yml`）上传到你的 GitHub 仓库根目录（或交给你的 Agent 推送到仓库）。
2. 进入仓库的 **Actions** 页面，等待 **Build GTA SA FPSMonitor (.so)** 自动运行完成。
3. 点击最新的构建记录，在底部 **Artifacts** 下载 `libFPSMonitor-so`。
4. 解压后按你的游戏架构选择对应文件：
   - 32 位游戏（常见 2.00）：`armeabi-v7a/libFPSMonitor.so`
   - 64 位游戏（常见 2.10/2.11）：`arm64-v8a/libFPSMonitor.so`

## 安装方法

1. 确保手机上的圣安地列斯已安装 **AML (AndroidModLoader)**。
2. 将对应的 `libFPSMonitor.so` 放入：
   `/sdcard/Android/data/com.rockstargames.gtasa/mods/`（或你的 AML 对应 mods 目录）。
3. 启动游戏后即可在屏幕左上角看到实时帧率显示。

## 自定义配置 (`net.gtasa.fpsmonitor.ini`)

首次运行游戏后，插件会在 AML 的 `configs` 目录生成配置文件，可按需修改：

```ini
[Settings]
Enabled=1
ShowFrameTime=1
PosX=25.0
PosY=25.0
Scale=0.55
RefreshIntervalMs=250
```
