# 上游更新适配实施计划

**目标：** 将上游可用的改进适配到 ESP32P4-Touch43，保护已有移植与用户配置。

**架构：** 以包含本地工作快照的隔离分支为基线，按无线/形象、Agent 交互、组件、语音逐项移植行为及其测试。上游发布固件和硬件驱动不直接替换现有 4.3 寸版本；依赖不兼容时先梳理协议与完整调用链。参考 `docs/upstream-review-2026-12-07.md`。

**约束：** 维持小智、本地和 API 会话隔离；保留 TF 卡多形象、输入映射、用户选项交互、NES、4.3 寸屏幕、USB/Wi-Fi 和电池状态。不能将不同来源的应用和固件版本混作一个已验证发布。

## 步骤

- [x] 快照并核对原工作树全部修改；建立 Agent、语音和设备协议回归基线。
- [x] 适配上游 WorkBuddy 明确会话关闭及延迟事件处理，检查当前设备问答和权限转发；补充会话、队列测试并运行桥接测试。Windows 专用进程退出检测已在主机模拟，Windows 实机和 macOS 非 hook 退出情形仍需验证。
- [x] 对照上游 Wi-Fi 断线恢复、语音确认及缓存形象校验，按当前 `pet_p4_wifi_bsp.c`、`pet_p4_voice_wifi.c` 和 TF 形象代码迁移，补充行为回归。
- [x] 盘点 PetUI 依赖链，逐块移植 Mirui、凭据及资源控制能力，覆盖内存、协议与 UI 尺寸。
- [x] 比对蓝牙和实时音频改动，适配设备板型并覆盖原有对话来源（R317 ESP-SR P4 v3 AEC 修复、AFE 延迟分位诊断及音量持久化合入 `r217`；BLE HID 快捷键 + BLE 配件监控 + PSRAM NimBLE + PC 配置界面合入 `r219` 并实机验证通过）。
- [x] 构建 PC 与 P4 固件，完成自动测试、USB 与 Wi-Fi 实机验证；任何不能验证的功能明确说明。发布前保护唯一客户端的版本和恢复路径。

## 目前验证记录

- 开发板已通过 USB OTA 更新至 `0.7.106-p4-r216`；重启后只读查询确认镜像状态 valid，组件清单无警告、原存储用量未变。该固件仅包含已完成的无线恢复改动，不能视为全部上游功能已移植。
- 正式固件镜像为 3,005,056 字节，距离 3 MiB OTA 分区末尾 140,672 字节；按既有 128 KiB 预留规则仅余 9,600 字节。未经测试不更改分区布局或移除现有功能。
- 上游预测字体解码器对当前全部字形通过逐字节一致性和损坏输入测试；尚未接入正式构建，设备端启动时间、PSRAM 和长期运行尚待验证。实验启用现有 A1 字体压缩后镜像达到 3,467,488 字节，超出分区：链接图显示当前板型实际使用 A4、L2 字体，A1 压缩数据成为额外开销，不能直接开启此选项。下一步须针对实际使用的字体或其他资源寻找空间，不删除当前字体。
- 1A+1B 空间底座改造已完成编译与自动验证：
  - **1B 字库迁移**：移除 700 KiB 未压缩 `pet_p4_font_cn_a4.c` / `pet_p4_font_cn_l2.c`，切换至上游预测压缩 `pet_cn_16_predictive.bin`（306 KiB）+ SPIFFS 共享 32px A2 抗锯齿字库 `bubble32-v1.fpk`（851 KiB，占 0 字节 OTA Flash），并在 `pet_p4_renderer.c` 全文本路径（32px 标题、24px 正文、组件任意字号）接入 `pet_shared_font_lookup` 与 16px 回退。
  - **1A 分区扩容**：升级至 `p4-storage-plus2m-ota4m-appearance15m-v3`（`ota_0/1` 各 4 MiB，`storage` 保持 8.875 MiB，`appearance0` 保持 8.5 MiB 以原样容纳 8.24 MiB 内置西高地，`appearance1` 6.5 MiB；同步更新固件 `maxImageBytes`、PC `P4_FIRMWARE_MAX_IMAGE_SIZE`、工厂构建脚本、证据校验与契约测试）。
  - **实测产物**：`esp32_p4_evboard_v3` 固件 `2,645,520 B`（较前下降 **351.1 KiB**），OTA 总余量 **`1,548,784 B`（1.48 MiB，距 128 KiB 门禁净余 1.35 MiB）**，`internalStaticBytes` `333,408 B` / `430,080 B`；完整 4 MiB 工厂镜像 `pet-manager-p4-factory.bin`（`26,738,688 B`，含 `bubble32-v1.fpk` + 16 组西高地 + 29 个内置组件）生成通过；5 项字库校验、Node 14/14、Python 契约 87/87、Rust OTA 单测 4/4 全过。已完成全片线刷与实机验证。
- **Step 2 (`6affe47`, `0.7.106-p4-r217`)**：合入无线确认/形象校验与 R317 音频更新（含 P4 rev v3.2 ESP-SR AEC memcpy wrap 与 DSP P95/P99 诊断），OTA 实机验证通过。
- **Step 3 (`3f86f32` + `928b809`, `0.7.106-p4-r218`)**：完成 PetUI / WAMR (`hachi_wamr`) / Mirui 3D (`pet-mirui-stack`) / 组件凭据库 (`pet_component_vault`) / WASM 音频 (`PET_P4_WASM_AUDIO`) / `p4-widget-files-v2` 固件与 PC 侧 6 个内置 WASM 包及全部 Rust 模块移植；固件 `2,841,280 B`（OTA 余量 `1.29 MiB`，`internalStaticBytes = 336,656 B`）；实机通过 `p4-widget-files-v2` 推送并运行 `wasm-2046`（`wasmFramesPublished: 834`, `wasmDroppedInputs: 0`）；PC Rust 133/133、Python 87/87 全过。
- **Step 4 (`0.7.106-p4-r219`)**：完成 NimBLE over ESP-Hosted 1.4.7 VHCI 的 BLE HID 快捷键与 BLE 配件监控移植，适配 4.3" 五按键 + 摇杆（KEY4 绿 PTT 与 Boot B 本机独占，NES/审批/提问/语音录音自动隔离，长按 B 随时退出），启用 `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y` 将 NimBLE 动态内存池迁至 PSRAM，并接入 PC 侧 `usb_bluetooth_keyboard_config` 命令与 `BluetoothShortcutPanel.jsx`。
  - **实测产物与实机验证**：固件 `2,984,912 B`（OTA 余量 **`1,209,392 B` / 1.15 MiB**，`internalStaticBytes = 338,176 B` / `430,080 B`）；实机 OTA 至 `ota_0` 启动验证 `bleHostState=1`、`bleHostError=0`、`keyboard/config` 配对广播 `bleAdvertising=true` 启停正常，Wi-Fi (`192.168.1.97`) + TF 卡 + 摇杆与按键全共存稳定，实机内部 SRAM 余量 `38,067 B`、PSRAM 余量 `15.98 MiB`；Python 87/87、JS 80/80、`vite build`、`cargo check --tests` 全过。
- **Step 5（分支收敛与桌面发布）**：清理废弃 `firmware/components/libxnes` 与 `_staged/libxnes-unused`（-15,354 行）；基于干净提交 `653579bc2197` 编译 `v1`（`2,823,872 B`，OTA 余量 `1.31 MiB`）与 `v3`（`2,985,200 B`，OTA 余量 `1.15 MiB`）正式固件并同步内置到 `pc/src-tauri/firmware/esp32-p4/`，`npm run prepare:desktop` 全部发布门禁通过；合并回 `ESP32P4-Touch43` 主分支、清理集成 worktree 并构建安装新版 macOS `HachimiDock.app`。
