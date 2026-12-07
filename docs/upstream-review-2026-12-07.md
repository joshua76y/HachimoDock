# 上游更新评估（2026-12-07）

- 上游：`ai-maker-lab/HachimoDock`，本次 fetch 后 `upstream/main` 为 `042bb17`，最新发布为客户端 `0.1.287`、上游设备固件 R326（2026-12-04）。
- 当前分支：`ESP32P4-Touch43`，HEAD `8a20062`；本机安装版客户端 `0.1.252`。本地存在大量未提交和未跟踪工作，分支比已有 `origin/ESP32P4-Touch43` 远端引用领先 35 次提交（本次未刷新 origin，可能不反映远端最新状态）。
- 此前曾合入 `integration/upstream-0.1.230`，但 `dd858bc` 只是上游 0.1.230 末期的参考点，并非当前 HEAD 祖先，不应把之后的所有文件差异当作严格的“尚未实现功能”。上游自该参考点以来为 1,919 个路径变化，功能需要逐项对照现有工作区。

## 候选更新

1. 无线和已有形象：0.1.274 改进断网恢复、无线语音确认、现有形象版本校验及减少重复传输；检查 `firmware/main/pet_p4_device_wifi.c`、`firmware/main/pet_p4_lan_voice.inc` 和 `pc/src-tauri/src/lan_agent/appearance.rs`。我们已有 TF 卡形象与回退机制，必须保留并做断线、三 Agent、多形象和重复传输实机回归。
2. Agent 状态：0.1.282 修复退出 WorkBuddy 后旧气泡残留，0.1.274 改进 Cursor 启动慢时其他 Agent 状态显示。对照 `status-metrics.js`、`useAgentSessionFeed.js` 及适配器，不能破坏已有 Codex / WorkBuddy 权限、选项及跟随会话逻辑。
3. 蓝牙快捷键：上游新增 BLE 设备快捷键功能，涉及固件 BLE、PC 设置、模式切换。当前 4.3 寸板的引脚、蓝牙和 Wi-Fi 资源、业务模式隔离须重新验证。
4. PetUI：R326 新增 Mirui 场景、精灵堆叠、地形绘制及组件凭据保存；涉及 WASM 运行时、设备协议、PC、组件包和资源预算。需要按成套依赖适配，验证 800×480 画面及内存，不能只拷贝组件文件。
5. 实时音频：R317 更新语音音频处理；仅在对照小智、本地 ASR/TTS/OMLX、上游 API 的独立链路后选择性迁移，USB 和 Wi-Fi 均须测试。
6. 0.1.260 的联网问答指支持原生搜索的模型；不能将其当成本地 OMLX 自动获得网页搜索能力。它还包含组件发布预检和无线组件同步体验改进，可按需求评估。

## 合并风险与验证

- `git merge-tree --write-tree --name-only HEAD upstream/main` 对已提交 HEAD 的预演列出 105 个冲突文件，包含屏幕驱动、渲染、按键、音频、协议、设备发现、语音与 PC 界面；不包括工作区未提交内容带来的额外冲突。
- 上游自 `dd858bc` 更新的路径中，有 44 个与当前未提交文件路径重合（是交集统计，不等于 44 处文本冲突）。其中包含固件镜像二进制；不能使用上游预编译固件替换 4.3 英寸移植版本。
- 建议先保全工作区及未跟踪文件，建立隔离集成工作区，按无线/形象、Agent、组件、语音分阶段比对与适配；每阶段运行相应自动测试、构建及 USB/Wi-Fi 实机回归。区分新功能、已有相同功能与仅其他板型适用的修改。
- 保护现有能力：4.3 英寸屏幕及触控、TF 卡多形象和按 Agent 切换、USB/Wi-Fi、音量/语音、本地与 API 及小智隔离、设备选项授权、NES、可自定义按键。更新前后检查应用版本与设备固件标识。

本次仅 fetch、比较和只读合并预演；未合并、修改产品代码、安装上游客户端或烧录设备。电池/USB 插拔重启问题仍未修复。

来源：[0.1.287](https://github.com/ai-maker-lab/HachimoDock/releases/tag/v0.1.287)、[0.1.282](https://github.com/ai-maker-lab/HachimoDock/releases/tag/v0.1.282)、[0.1.274](https://github.com/ai-maker-lab/HachimoDock/releases/tag/v0.1.274)、[0.1.273](https://github.com/ai-maker-lab/HachimoDock/releases/tag/v0.1.273)、[0.1.260](https://github.com/ai-maker-lab/HachimoDock/releases/tag/v0.1.260)。
