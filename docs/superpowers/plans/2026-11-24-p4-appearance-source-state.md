# ESP32-P4 形象来源状态机 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 ESP32-P4 的多 Agent 形象切换改为按 `packId` 的 Flash 命中、TF 命中、PC 写 TF、内置形象回退状态机，消除来源与内部槽位混淆。

**Architecture:** 固件在 `asset/slot-query` 中公开活动来源与可信库存，并在 TF 命中时保持独立 TF 来源，不再发布 Flash 槽位 marker。桌面端只读查询后先激活精确的 Flash/TF 命中；仅在确定 `cache_miss` 时写 TF，并在失败时保持当前画面。内部 slot 0 的西高地小狗保持不可覆盖的最终回退。

**Tech Stack:** ESP-IDF C、ESP32-P4 SPIFFS/TF FATFS、Rust/Tauri、serde_json、现有 PlatformIO 与 Cargo 测试。

**Spec:** `docs/superpowers/specs/2026-11-24-p4-appearance-source-state-design.md`

## Global Constraints

- 目标身份必须是有效的 64 位小写十六进制 `packId`；不得用本地 appearance ID 或槽位号代表资源身份。
- TF 命中不得写入或依赖 Flash 槽位的 ready/manifest/active marker。
- 所有失败路径必须保持先前已激活来源；启动时无可用来源必须回退内置西高地小狗。
- PC 只能在设备明确 `cache_miss` 后写 TF；未知结果永不自动重放旧操作。
- 传输日志不得保存原始设备错误文本、资源路径或用户内容。

## Review Focus

- TF 卡中有同 `packId` 但缺 manifest：必须是未改变活动来源的 cache miss/负 ACK（Task 2 固件测试）。
- 当前画面来自 TF 时写入另一个包：不得关闭当前 TF 源或令渲染器读取半写文件（Task 2 固件测试）。
- Flash 槽内容与旧 marker 不一致：查询不得把它报告为有效缓存（Task 1 Rust 解析测试）。
- 激活 ACK 丢失：PC 必须保留未决记录、下一明确操作只读核对，不能重发旧写入（Task 3 Rust 回归测试）。
- TF 卡被拔出后重启：应加载内置小狗且 UI 不保持“形象同步中”（Task 2 固件测试与 Task 4 HIL）。

---

### Task 1: 扩展 PC 侧来源库存协议模型

**Files:**
- Modify: `pc/src-tauri/src/usb_serial/appearance_transaction.rs`
- Modify: `pc/src-tauri/src/usb_serial.rs`
- Test: `pc/src-tauri/src/usb_serial.rs`

**Interfaces:**
- Consumes: `asset/slot-query` JSON：`activeSource`、`activePackId`、`activeSlot`、`slots`、`tfPacks`。
- Produces: `P4AppearanceInventory`、`P4AppearanceSource` 和 `resolve_cached_p4_pack(transfer_id, pack_id)`，返回 `FlashHit`、`TfHit` 或 `NotFound`。

- [ ] **Step 1: 写失败测试：精确 Flash 包命中优先于 TF 包**

  在 `usb_serial.rs` 测试模块中构造含同一合法 `packId` 的 Flash slot 与 TF 列表，断言解析结果为 `FlashHit(slot)`；生产变更为将解析优先级改错或移除 Flash 校验时该测试必须失败。

- [ ] **Step 2: 运行测试确认失败**

  Run: `cd pc/src-tauri && cargo test p4_inventory_prefers_verified_flash_pack_over_tf --lib`

  Expected: FAIL，因为 `P4AppearanceInventory`/来源解析尚不存在。

- [ ] **Step 3: 实现来源库存解析与缓存解析函数**

  在 `appearance_transaction.rs` 增加 `P4AppearanceSource`、`P4AppearanceInventory` 和只接受有效 `packId` 的 JSON 解析；在 `usb_serial.rs` 用新 `asset/resolve` 或扩展查询结果驱动精确激活，禁止由 `activeSlot` 单独推断当前包。

- [ ] **Step 4: 运行测试确认通过**

  Run: `cd pc/src-tauri && cargo test p4_inventory_prefers_verified_flash_pack_over_tf --lib`

  Expected: PASS。

- [ ] **Step 5: 写失败测试：失效槽位和不完整 TF 条目均不能命中**

  使用 `valid:false` Flash slot 和 `complete:false` TF 条目，断言返回 `NotFound`；生产代码若接受任一条目则测试失败。

- [ ] **Step 6: 实现最小校验并运行聚焦测试**

  Run: `cd pc/src-tauri && cargo test p4_inventory_ --lib`

  Expected: PASS。

### Task 2: 固件隔离 TF 来源并提供原子回退

**Files:**
- Modify: `firmware/main/pet_p4_protocol.c`
- Modify: `firmware/main/pet_p4_raw_assets.c`
- Modify: `firmware/main/pet_p4_raw_assets.h`
- Test: `firmware/test/test_pet_p4_protocol.c`（或现有 P4 协议宿主测试文件）

**Interfaces:**
- Consumes: `asset/resolve`/扩展 `asset/slot-query` 中的 `packId` 与 `transferId`。
- Produces: 可信 `activeSource` (`builtin`/`flash`/`tf`)、`activePackId`、可选 `activeSlot`，以及 `cache_miss` 负 ACK；TF 命中路径不写 Flash 槽位 marker。

- [ ] **Step 1: 写失败测试：TF 包激活不改变 Flash 槽位 marker**

  在现有协议宿主 fixture 中准备有效 TF manifest/image 与不同 Flash slot 包，激活 TF `packId` 后断言活动来源为 `tf` 且 Flash ready/active marker 内容未变；若继续调用 marker 发布路径则失败。

- [ ] **Step 2: 运行宿主测试确认失败**

  Run: 使用现有 `firmware/test` 的 P4 协议目标运行该单测。

  Expected: FAIL，因为当前 `handle_asset_activate` 会发布 TF manifest/ready 与 active-slot marker。

- [ ] **Step 3: 实现显式活动来源和 TF 激活分支**

  为运行时状态增加来源枚举与 pack ID；将 `handle_asset_activate` 拆成明确的 Flash 命中与 TF 命中路径。TF 路径只打开、验证并绑定卡源，完成 RAM 快照后发布 `activeSource=tf`，不写 SPIFFS 槽位 marker。所有验证失败返回 `cache_miss` 或负 ACK，且不改变先前来源。

- [ ] **Step 4: 运行 TF 来源聚焦测试确认通过**

  Run: 使用相同宿主测试目标运行新增测试。

  Expected: PASS。

- [ ] **Step 5: 写失败测试：当前 TF 形象在另一包写卡失败时保持可播放**

  将当前来源设为 TF 包 A，模拟包 B 的 TF 临时写或 manifest 发布失败，断言来源仍为 TF 包 A 且渲染资源未关闭。

- [ ] **Step 6: 实现 staging/启动回退并验证**

  修改 TF 写入/删除生命周期，使活动包不可被原地替换；启动恢复优先验证已记录来源，来源不可用时装载 slot 0 内置小狗。运行 Task 2 全部测试，Expected: PASS。

### Task 3: 将 PC 同步编排改为“解析→命中激活→仅写 TF”

**Files:**
- Modify: `pc/src-tauri/src/usb_serial.rs`
- Modify: `pc/src-tauri/src/usb_serial/transfer_log.rs`
- Test: `pc/src-tauri/src/usb_serial.rs`
- Test: `pc/src-tauri/src/usb_serial/transfer_log.rs`

**Interfaces:**
- Consumes: Task 1 的 `resolve_cached_p4_pack`、Task 2 的来源协议 ACK。
- Produces: `sync_appearance_p4_with_stages` 仅在 `NotFound` 后调用 `write_prepared_p4_appearance_to_tf`；日志记录受限来源类别与阶段。

- [ ] **Step 1: 写失败测试：TF 命中不调用写入且以 TF 来源完成**

  使用连接/ACK fixture 模拟 `TfHit`，断言同步返回零传输、没有 TF chunk 写命令、最终激活来源为 `tf`；生产代码仍使用 slot 1 `asset/activate` 时必须失败。

- [ ] **Step 2: 运行测试确认失败**

  Run: `cd pc/src-tauri && cargo test p4_tf_cache_hit_skips_transfer --lib`

  Expected: FAIL，因为当前路径将 TF 命中伪装为 slot 1 激活。

- [ ] **Step 3: 用来源解析替换 slot 1 TF 探测**

  调整 `sync_appearance_p4_with_stages`：Flash/TF 命中只调用目标来源激活；`NotFound` 才调用现有带 ACK 重试的 TF 写入，再重新查询并激活。删除 PC 对 TF 使用 `slot:1` 的隐含约定。

- [ ] **Step 4: 运行聚焦测试确认通过**

  Run: `cd pc/src-tauri && cargo test p4_tf_cache_hit_skips_transfer --lib`

  Expected: PASS。

- [ ] **Step 5: 写失败测试：TF 写入失败时不报告未知同步或永久 loading**

  模拟明确负 ACK 的 TF 写入，断言同步返回已分类错误、没有后续激活提交，并且日志仅含 `tf_write_failed` 与安全类别字段。

- [ ] **Step 6: 实现分类失败和日志白名单后验证**

  Run: `cd pc/src-tauri && cargo test p4_tf_ --lib && cargo test transfer_log --lib`

  Expected: PASS。

### Task 4: UI 状态收束、构建与真机验收

**Files:**
- Modify: `pc/src/lib/desktop-pet-assignment.js`（仅在必要时）
- Modify: `pc/src/lib/desktop-pet-assignment.test.js`（仅在必要时）
- Build: `firmware/platformio.ini` 版本号与 ESP32-P4 构建产物

**Interfaces:**
- Consumes: Task 3 的已分类成功/失败结果。
- Produces: 同步状态在成功、明确失败、取消和回退后结束；对用户显示来源/回退，而非无限“形象同步中”。

- [ ] **Step 1: 写失败测试：明确失败后 UI 不保留同步进度**

  在 `desktop-pet-assignment.test.js` 模拟 `tf_write_failed`，断言 Promise 拒绝为可读错误且调用方可清理进度；不得保存新的 active appearance 或 bridge profile。

- [ ] **Step 2: 运行 Node 测试确认失败**

  Run: `cd pc && node --test src/lib/desktop-pet-assignment.test.js`

  Expected: FAIL，若现有错误归一化掩盖了分类状态。

- [ ] **Step 3: 最小化修正 UI 错误映射并运行测试**

  保持未知结果的保守语义；仅为确认未提交的 TF 写入失败提供可重试文案。Run 同一 Node 测试，Expected: PASS。

- [ ] **Step 4: 运行完整构建与回归**

  Run: `cd pc && npm test`; `cd pc/src-tauri && cargo test --lib`; `cd firmware && pio run -e esp32_p4_evboard`。

  Expected: 全部 PASS。

- [ ] **Step 5: 安装并进行真机验收**

  通过 OTA/USB 安装新固件与唯一桌面端发布包；在同一台板子上验证：内置小狗、三个已在 TF 卡的 Agent、一个缺失包首次写卡、拔卡重启回退。每次记录活动来源、重启计数和传输字节数。

## Self-review

- 设计中的查找顺序、来源隔离、失败保留、内置回退、隐私日志和多 Agent 验收均有对应任务。
- Task 1 定义的 `P4AppearanceInventory` 与 `resolve_cached_p4_pack` 被 Task 3 使用，类型与来源枚举一致。
- 五个最高风险输入均列在 Review Focus，并在 Task 1–4 中各自有可执行验证。
- PC 与固件改动不可独立交付，因此按同一串行计划执行；每个任务仍有单独的红绿测试循环。
