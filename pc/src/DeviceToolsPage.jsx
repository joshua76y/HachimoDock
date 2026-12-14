/**
 * [Input] active, binding, initialTab, onUnbind. Consumes useDeviceContext() and useToast().
 * [Output] Standalone top-level "设备工具" workspace uniting Hook/MCP self-check & installer,
 *          TF-card NES ROM manager, ESP32-P4 Wi-Fi provisioning, and live diagnostics/maintenance.
 * [Pos] top-level sidebar page in pc/src
 */

import React, { useCallback, useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import {
  Activity,
  AlertTriangle,
  ArrowUpLeft,
  Check,
  CheckCircle2,
  Copy,
  Eye,
  EyeOff,
  FileUp,
  Gamepad2,
  HardDrive,
  LoaderCircle,
  Power,
  RefreshCw,
  RotateCcw,
  Send,
  Trash2,
  Unlink,
  Upload,
  Wifi,
  Wrench,
} from "lucide-react";
import PageShell from "./shell/PageShell.jsx";
import Card from "./shell/Card.jsx";
import { useDeviceContext } from "./shell/DeviceContext.jsx";
import { useToast } from "./shell/ToastStack.jsx";
import FirmwareUpdateModal from "./dashboard/FirmwareUpdateModal.jsx";

const TABS = [
  { id: "hooks", label: "Hook / MCP 接入", icon: Wrench },
  { id: "nes", label: "NES 游戏库", icon: Gamepad2 },
  { id: "wifi", label: "Wi-Fi 配网", icon: Wifi },
  { id: "diagnostics", label: "诊断与维护", icon: Activity },
];

const RESET_LABELS = {
  power_on: "上电启动",
  external_pin: "外部复位",
  software: "软件重启",
  panic: "程序异常",
  interrupt_watchdog: "中断看门狗",
  task_watchdog: "任务看门狗",
  watchdog: "看门狗",
  brownout: "供电欠压",
  power_glitch: "电源抖动",
  cpu_lockup: "CPU 锁死",
  usb: "USB 复位",
  jtag: "JTAG 复位",
};

function formatBytes(value) {
  const n = Number(value);
  if (!Number.isFinite(n) || n < 0) return "未知";
  if (n >= 1024 * 1024 * 1024) return `${(n / (1024 * 1024 * 1024)).toFixed(2)} GB`;
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${n} B`;
}

function formatDuration(value) {
  const seconds = Math.max(0, Math.floor((Number(value) || 0) / 1000));
  const hours = Math.floor(seconds / 3600);
  const minutes = Math.floor((seconds % 3600) / 60);
  const rest = seconds % 60;
  if (hours) return `${hours} 小时 ${minutes} 分`;
  if (minutes) return `${minutes} 分 ${rest} 秒`;
  return `${rest} 秒`;
}

function formatUsMs(value) {
  const us = Number(value);
  if (!Number.isFinite(us) || us <= 0) return "未知";
  return `${(us / 1000).toFixed(1)} ms`;
}

function formatPanicSummary(panic) {
  if (!panic || typeof panic !== "object") return "固件未提供";
  if (!panic.available) return "无";
  const sites = Array.isArray(panic.sites) ? panic.sites : [];
  if (sites.length > 0) {
    const s = sites[0];
    const pc = Number.isFinite(Number(s?.pc)) ? `0x${Number(s.pc).toString(16)}` : "?";
    return `Core ${s?.core ?? "?"} PC=${pc} cause=${s?.cause ?? "?"}`;
  }
  return "检测到异常现场";
}

function formatBleSummary(report) {
  if (!report || report.bleHostState === undefined || report.bleHostState === null) {
    return "未启用或固件未提供";
  }
  const stateLabel = Number(report.bleHostState) > 0 ? "就绪" : "未就绪";
  const conns = Number(report.bleConnections) || 0;
  const adv = report.bleAdvertising ? " · 广播中" : "";
  return `${stateLabel} · 已连接 ${conns}${adv}`;
}

function bytesToBase64(bytes) {
  let binary = "";
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

function Metric({ label, value, tone = "" }) {
  return (
    <div className="device-diagnostics-modal__metric" data-tone={tone || undefined}>
      <dt>{label}</dt>
      <dd>{value}</dd>
    </div>
  );
}

export default function DeviceToolsPage({
  active = false,
  binding = null,
  initialTab = "hooks",
  onUnbind,
}) {
  const { usb, refresh } = useDeviceContext();
  const { push } = useToast();
  const [tab, setTab] = useState(initialTab || "hooks");

  useEffect(() => {
    if (initialTab && TABS.some((item) => item.id === initialTab)) {
      setTab(initialTab);
    }
  }, [initialTab]);

  const boardId = usb?.boardDeviceId || binding?.boardDeviceId || "";
  const isP4Connected = Boolean(
    usb?.connected && String(usb?.runtime || "").toLowerCase() === "esp-p4" && boardId,
  );

  // ---- Tab 1: Hook / MCP ----
  const [hooksReport, setHooksReport] = useState(null);
  const [hooksLoading, setHooksLoading] = useState(false);
  const [syncingId, setSyncingId] = useState("");
  const [hooksError, setHooksError] = useState("");
  const [hooksNotice, setHooksNotice] = useState("");
  const [copiedMcp, setCopiedMcp] = useState(false);

  const inspectHooks = useCallback(async () => {
    setHooksLoading(true);
    setHooksError("");
    try {
      setHooksReport(await invoke("inspect_agent_hooks_and_mcp"));
    } catch (err) {
      setHooksError(typeof err === "string" ? err : String(err));
    } finally {
      setHooksLoading(false);
    }
  }, []);

  const handleSyncHook = async (agentId) => {
    setSyncingId(agentId);
    setHooksError("");
    setHooksNotice("");
    try {
      const res = await invoke("sync_agent_hook_or_mcp", { agentId });
      if (res?.report) setHooksReport(res.report);
      const failed = Array.isArray(res?.results)
        ? res.results.filter((item) => item?.ok !== true)
        : [];
      if (failed.length > 0) {
        setHooksError(failed.map((item) => `${item.id}: ${item.error || "失败"}`).join("；"));
      } else {
        setHooksNotice(
          agentId === "all"
            ? "已一键同步全部 Agent Hook 与 MCP 配置。"
            : `已同步 ${agentId} 配置。`,
        );
      }
      refresh?.().catch(() => {});
    } catch (err) {
      setHooksError(typeof err === "string" ? err : String(err));
    } finally {
      setSyncingId("");
    }
  };

  const handleCopyMcp = async () => {
    if (!hooksReport?.mcpSnippet) return;
    try {
      await navigator.clipboard.writeText(hooksReport.mcpSnippet);
      setCopiedMcp(true);
      setTimeout(() => setCopiedMcp(false), 2000);
    } catch {
      setHooksError("复制失败，请手动选中下方 JSON 复制。");
    }
  };

  // ---- Tab 2: NES ROM Manager ----
  const [nesState, setNesState] = useState(null);
  const [nesLoading, setNesLoading] = useState(false);
  const [nesUploading, setNesUploading] = useState("");
  const [nesDeleting, setNesDeleting] = useState("");
  const [nesConfirmDelete, setNesConfirmDelete] = useState("");
  const [nesError, setNesError] = useState("");
  const [nesNotice, setNesNotice] = useState("");
  const [nesDragging, setNesDragging] = useState(false);
  const fileInputRef = useRef(null);

  const loadNesRoms = useCallback(async () => {
    if (!isP4Connected) return;
    setNesLoading(true);
    setNesError("");
    try {
      setNesState(await invoke("usb_list_nes_roms", { expectedBoardDeviceId: boardId }));
    } catch (err) {
      setNesError(typeof err === "string" ? err : String(err));
    } finally {
      setNesLoading(false);
    }
  }, [boardId, isP4Connected]);

  const handleNesFiles = async (fileList) => {
    const files = Array.from(fileList || []);
    if (!files.length || !isP4Connected) return;
    setNesError("");
    setNesNotice("");
    let uploadedCount = 0;
    try {
      for (let i = 0; i < files.length; i += 1) {
        const file = files[i];
        if (!/\.nes$/i.test(file.name)) {
          throw new Error(`「${file.name}」不是 .nes 文件`);
        }
        if (file.size < 16 || file.size > 1024 * 1024) {
          throw new Error(`「${file.name}」大小超出限制（16B ~ 1MB）`);
        }
        const buf = new Uint8Array(await file.arrayBuffer());
        if (buf[0] !== 0x4e || buf[1] !== 0x45 || buf[2] !== 0x53 || buf[3] !== 0x1a) {
          throw new Error(`「${file.name}」不是有效的 iNES ROM（缺少 NES 文件头）`);
        }
        setNesUploading(`正在上传 (${i + 1}/${files.length})：${file.name}…`);
        const updated = await invoke("usb_upload_nes_rom", {
          expectedBoardDeviceId: boardId,
          fileName: file.name,
          dataBase64: bytesToBase64(buf),
        });
        setNesState(updated);
        uploadedCount += 1;
      }
      setNesNotice(`已成功上传 ${uploadedCount} 个 NES 游戏到 TF 卡（/sdcard/hachimo/NES/）。`);
    } catch (err) {
      setNesError(typeof err === "string" ? err : err?.message || String(err));
    } finally {
      setNesUploading("");
      if (fileInputRef.current) fileInputRef.current.value = "";
    }
  };

  const handleDeleteRom = async (name) => {
    if (nesConfirmDelete !== name) {
      setNesConfirmDelete(name);
      return;
    }
    setNesDeleting(name);
    setNesError("");
    setNesNotice("");
    try {
      const updated = await invoke("usb_delete_nes_rom", {
        expectedBoardDeviceId: boardId,
        fileName: name,
      });
      setNesState(updated);
      setNesConfirmDelete("");
      setNesNotice(`已删除 ${name}。`);
    } catch (err) {
      setNesError(typeof err === "string" ? err : String(err));
    } finally {
      setNesDeleting("");
    }
  };

  // ---- Tab 3 & 4: Diagnostics + Wi-Fi + Maintenance ----
  const [diagReport, setDiagReport] = useState(null);
  const [diagLoading, setDiagLoading] = useState(false);
  const [diagError, setDiagError] = useState("");
  const [diagNotice, setDiagNotice] = useState("");
  const [copiedDiag, setCopiedDiag] = useState(false);
  const [maintAction, setMaintAction] = useState("");
  const [maintConfirm, setMaintConfirm] = useState("");
  const [firmwareModalOpen, setFirmwareModalOpen] = useState(false);

  const [wifiSsid, setWifiSsid] = useState("");
  const [wifiPassword, setWifiPassword] = useState("");
  const [showWifiPwd, setShowWifiPwd] = useState(false);
  const [wifiSaving, setWifiSaving] = useState(false);
  const [wifiError, setWifiError] = useState("");
  const [wifiNotice, setWifiNotice] = useState("");

  const loadDiagnostics = useCallback(async () => {
    if (!isP4Connected) return;
    setDiagLoading(true);
    setDiagError("");
    try {
      const next = await invoke("usb_get_diagnostics", { expectedBoardDeviceId: boardId });
      setDiagReport(next);
      const currentSsid = next?.wifi?.ssid || next?.runtime?.wifiSsid || "";
      if (currentSsid) {
        setWifiSsid((prev) => prev || currentSsid);
      }
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setDiagLoading(false);
    }
  }, [boardId, isP4Connected]);

  const handleApplyWifi = async (event) => {
    event.preventDefault();
    const trimmedSsid = wifiSsid.trim();
    if (!trimmedSsid) {
      setWifiError("请输入 2.4 GHz Wi-Fi 名称（SSID）。");
      return;
    }
    if (!isP4Connected) {
      setWifiError("请先通过 USB 连接 ESP32-P4 设备。");
      return;
    }
    setWifiSaving(true);
    setWifiError("");
    setWifiNotice("");
    try {
      await invoke("usb_apply_wifi", { ssid: trimmedSsid, psk: wifiPassword });
      setWifiNotice(`已将「${trimmedSsid}」下发到设备，正在连接 Wi-Fi…`);
      setTimeout(async () => {
        try {
          const fresh = await invoke("usb_get_diagnostics", { expectedBoardDeviceId: boardId });
          setDiagReport(fresh);
          const ip = fresh?.wifi?.ip || fresh?.runtime?.wifiIp || "";
          if (ip) {
            try { localStorage.setItem("pet-manager:tcp-host", ip); } catch {}
            setWifiNotice(`设备已连上 Wi-Fi，IP：${ip}（已写入无线连接缓存）。`);
          }
        } catch {}
      }, 4000);
    } catch (err) {
      setWifiError(typeof err === "string" ? err : String(err));
    } finally {
      setWifiSaving(false);
    }
  };

  const handleCopyDiagJson = async () => {
    if (!diagReport) return;
    try {
      await navigator.clipboard.writeText(JSON.stringify(diagReport, null, 2));
      setCopiedDiag(true);
      setDiagNotice("已复制完整设备诊断 JSON 到剪贴板。");
      setTimeout(() => setCopiedDiag(false), 2000);
    } catch {
      setDiagError("复制诊断 JSON 失败，请检查系统剪贴板权限。");
    }
  };

  const handleReturnHome = async () => {
    if (!isP4Connected) return;
    setMaintAction("return-home");
    setDiagError("");
    setDiagNotice("");
    try {
      await invoke("usb_set_screen_page", { page: "main", expectedBoardDeviceId: boardId });
      setDiagNotice("已通知 ESP32-P4 切回桌宠主屏。");
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setMaintAction("");
    }
  };

  const handleSendTest = async () => {
    if (!isP4Connected) return;
    setMaintAction("send-test");
    setDiagError("");
    setDiagNotice("");
    try {
      await invoke("usb_send_speech", {
        text: "HachimiDock 通道测试正常 ✨",
        title: "连接测试",
        durationMs: 6000,
      });
      setDiagNotice("已向设备发送测试气泡消息。");
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setMaintAction("");
    }
  };

  const handleCopyDesktopId = async () => {
    const id = binding?.desktopDeviceId || "";
    if (!id) {
      setDiagError("当前未读取到桌面设备 ID。");
      return;
    }
    try {
      await navigator.clipboard.writeText(id);
      setDiagNotice(`已复制桌面设备 ID：${id}`);
    } catch {
      setDiagError("复制桌面设备 ID 失败。");
    }
  };

  const handleResetInputs = async () => {
    if (maintConfirm !== "reset-inputs") {
      setMaintConfirm("reset-inputs");
      return;
    }
    setMaintAction("reset-inputs");
    setDiagError("");
    setDiagNotice("");
    try {
      const res = await invoke("usb_reset_input_config", { expectedBoardDeviceId: boardId });
      setDiagNotice(res?.message || "按键和摇杆已恢复默认映射，形象素材未改动。");
      setMaintConfirm("");
      await loadDiagnostics();
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setMaintAction("");
    }
  };

  const handleReboot = async () => {
    if (maintConfirm !== "reboot") {
      setMaintConfirm("reboot");
      return;
    }
    setMaintAction("reboot");
    setDiagError("");
    setDiagNotice("");
    try {
      const res = await invoke("usb_reboot_device", { expectedBoardDeviceId: boardId });
      setDiagNotice(res?.message || "设备正在重启，USB 会短暂断开。");
      setMaintConfirm("");
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setMaintAction("");
    }
  };

  const handleUnbind = async () => {
    if (!binding?.boardDeviceId) return;
    if (maintConfirm !== "unbind") {
      setMaintConfirm("unbind");
      return;
    }
    setMaintAction("unbind");
    setDiagError("");
    try {
      await invoke("remove_device_binding", { boardDeviceId: binding.boardDeviceId });
      push?.({ tone: "success", title: "已解绑设备", message: binding.boardDeviceId });
      setMaintConfirm("");
      onUnbind?.();
    } catch (err) {
      setDiagError(typeof err === "string" ? err : String(err));
    } finally {
      setMaintAction("");
    }
  };

  // Auto-load current tab data when page becomes active or tab switches
  useEffect(() => {
    if (!active) return;
    if (tab === "hooks") {
      inspectHooks();
    } else if (tab === "nes") {
      if (isP4Connected) loadNesRoms();
    } else if (tab === "wifi" || tab === "diagnostics") {
      if (isP4Connected) loadDiagnostics();
    }
  }, [active, tab, isP4Connected, inspectHooks, loadNesRoms, loadDiagnostics]);

  if (!active) return null;

  const hookItems = Array.isArray(hooksReport?.items) ? hooksReport.items : [];
  const hookInstalledCount = hookItems.filter((item) => item.installed).length;
  const nesItems = Array.isArray(nesState?.items) ? nesState.items : [];
  const sdMounted = nesState?.sdMounted === true;
  const sdCapacity = Number(nesState?.capacityBytes) || 0;
  const sdFree = Number(nesState?.freeBytes) || 0;
  const sdUsedPct = sdCapacity > 0
    ? Math.max(0, Math.min(100, Math.round(((sdCapacity - sdFree) / sdCapacity) * 100)))
    : 0;
  const nesBusy = Boolean(nesUploading) || Boolean(nesDeleting) || nesLoading;

  const runtime = diagReport?.runtime || {};
  const touchHealth = runtime.touchHealth || {};
  const touchReady = runtime.touchReady === true ? "已就绪" : runtime.touchReady === false ? "未就绪" : "未提供状态";
  const memory = diagReport?.memory || {};
  const storage = diagReport?.storage || {};
  const desktopBuild = diagReport?.desktopBuild || {};
  const resetReason = RESET_LABELS[diagReport?.lastResetReason] || diagReport?.lastResetReason || "未知";
  const storageUsage = storage.totalBytes
    ? `${formatBytes(storage.usedBytes)} / ${formatBytes(storage.totalBytes)}`
    : "未知";
  const wifiConnected = diagReport?.wifi?.connected === true || Boolean(diagReport?.wifi?.ip);
  const wifiIp = diagReport?.wifi?.ip || diagReport?.runtime?.wifiIp || "";

  return (
    <PageShell
      title="设备工具"
      subtitle="集中管理 Agent Hook/MCP 接入、TF 卡 NES 游戏库、Wi-Fi 配网以及 ESP32-P4 诊断维护"
      actions={(
        <span className={`device-tools__badge ${isP4Connected ? "is-online" : "is-offline"}`}>
          {isP4Connected ? `ESP32-P4 在线 · ${boardId}` : "ESP32-P4 未连接"}
        </span>
      )}
    >
      <div className="device-tools__tabs" role="tablist" aria-label="设备工具分区">
        {TABS.map((item) => {
          const Icon = item.icon;
          const selected = tab === item.id;
          return (
            <button
              key={item.id}
              type="button"
              role="tab"
              aria-selected={selected}
              className={`device-tools__tab ${selected ? "is-active" : ""}`}
              onClick={() => setTab(item.id)}
            >
              <Icon size={15} />
              <span>{item.label}</span>
            </button>
          );
        })}
      </div>

      {tab === "hooks" && (
        <Card
          title="Agent Hook / MCP 一键自检与安装"
          subtitle="检查并修复本机各 Agent（Antigravity、Codex、Gemini、DeepSeek Harness、Claude Code、WorkBuddy、MiMoCode）的设备气泡、提问与审批接入"
          actions={(
            <div className="tool-modal__toolbar-btns">
              <button
                type="button"
                className="btn-primary btn-sm"
                onClick={() => handleSyncHook("all")}
                disabled={Boolean(syncingId) || hooksLoading}
              >
                {syncingId === "all" ? <LoaderCircle className="spin" size={14} /> : <Wrench size={14} />}
                一键全部同步
              </button>
              <button
                type="button"
                className="icon-btn"
                onClick={inspectHooks}
                disabled={hooksLoading || Boolean(syncingId)}
                title="重新检测"
              >
                {hooksLoading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
              </button>
            </div>
          )}
        >
          <div className="device-diagnostics-modal__toolbar">
            <span className={hooksReport && !hooksReport.socketReady ? "is-fault" : ""}>
              {hooksReport?.socketReady ? <CheckCircle2 size={14} /> : <AlertTriangle size={14} />}
              {hooksReport
                ? `设备弹窗通道 ${hooksReport.socketReady ? "已就绪" : "未启动"} · 已配置 ${hookInstalledCount}/${hookItems.length}`
                : "正在检测本机配置…"}
            </span>
          </div>

          {hooksError && <div className="device-diagnostics-modal__message" data-tone="error">{hooksError}</div>}
          {hooksNotice && <div className="device-diagnostics-modal__message" data-tone="success">{hooksNotice}</div>}

          <div className="device-tools__list">
            {hookItems.map((item) => {
              const busy = syncingId === item.id || syncingId === "all";
              return (
                <div className="tool-modal__row" key={item.id}>
                  <div className="tool-modal__row-main">
                    <div className="tool-modal__row-head">
                      <strong>{item.name}</strong>
                      <span className={`tool-modal__pill ${item.installed ? "is-ok" : "is-warn"}`}>
                        {item.installed ? "已配置" : "未配置"}
                      </span>
                      <span className="tool-modal__kind">{item.kind}</span>
                      {!item.detected && <span className="tool-modal__muted">未检测到客户端</span>}
                    </div>
                    <p className="tool-modal__detail">{item.detail}</p>
                    <code className="tool-modal__path">{item.configPath}</code>
                  </div>
                  <button
                    type="button"
                    className="btn-secondary btn-sm"
                    onClick={() => handleSyncHook(item.id)}
                    disabled={Boolean(syncingId) || hooksLoading}
                  >
                    {busy ? <LoaderCircle className="spin" size={13} /> : null}
                    {item.installed ? "重新同步" : "一键安装"}
                  </button>
                </div>
              );
            })}
          </div>

          {hooksReport?.mcpSnippet && (
            <div className="tool-modal__snippet">
              <div className="tool-modal__snippet-head">
                <strong>Gemini / 其他客户端标准 MCP 配置片段</strong>
                <button type="button" className="btn-secondary btn-sm" onClick={handleCopyMcp}>
                  {copiedMcp ? <Check size={13} /> : <Copy size={13} />}
                  {copiedMcp ? "已复制" : "复制 JSON"}
                </button>
              </div>
              <pre>{hooksReport.mcpSnippet}</pre>
            </div>
          )}
        </Card>
      )}

      {tab === "nes" && (
        <Card
          title="NES 游戏库管理（TF 卡）"
          subtitle="通过 USB 直接查看、上传与删除设备 /sdcard/hachimo/NES/ 目录中的 .nes 游戏 ROM（单文件 ≤ 1 MB）"
          actions={(
            <div className="tool-modal__toolbar-btns">
              <input
                ref={fileInputRef}
                type="file"
                accept=".nes,.NES"
                multiple
                hidden
                onChange={(e) => handleNesFiles(e.target.files)}
              />
              <button
                type="button"
                className="btn-primary btn-sm"
                onClick={() => fileInputRef.current?.click()}
                disabled={!isP4Connected || nesBusy || !sdMounted || nesState?.nesActive}
                title={nesState?.nesActive ? "请先退出设备上的 NES 模拟器后再管理游戏" : "选择本地 .nes 文件上传"}
              >
                {nesUploading ? <LoaderCircle className="spin" size={14} /> : <Upload size={14} />}
                上传 .nes 游戏
              </button>
              <button
                type="button"
                className="icon-btn"
                onClick={loadNesRoms}
                disabled={!isP4Connected || nesBusy}
                title="刷新列表"
              >
                {nesLoading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
              </button>
            </div>
          )}
        >
          {!isP4Connected ? (
            <div className="device-diagnostics-modal__message" data-tone="error">
              当前未检测到在线的 ESP32-P4 设备，请先通过 USB 或 Wi-Fi 连接设备后再管理 TF 卡中的 NES 游戏。
            </div>
          ) : (
            <>
              <div className="device-diagnostics-modal__toolbar">
                <span>
                  <HardDrive size={14} />
                  {nesState
                    ? sdMounted
                      ? `TF 卡已挂载 · 可用 ${formatBytes(sdFree)} / ${formatBytes(sdCapacity)} · 共 ${nesItems.length} 款游戏`
                      : "未检测到 TF 卡，请先插入 FAT32 TF 卡"
                    : "正在读取设备 TF 卡…"}
                </span>
              </div>

              {sdMounted && sdCapacity > 0 && (
                <div className="device-tools__storage-bar" aria-label={`TF 卡已用 ${sdUsedPct}%`}>
                  <div className="device-tools__storage-fill" style={{ width: `${sdUsedPct}%` }} />
                </div>
              )}

              {nesState?.nesActive && (
                <div className="device-diagnostics-modal__message" data-tone="error">
                  设备当前正在运行 NES 模拟器，请先长按摇杆 K 返回主屏后再上传或删除 ROM。
                </div>
              )}
              {nesUploading && (
                <div className="device-diagnostics-modal__loading">
                  <LoaderCircle className="spin" size={16} />
                  {nesUploading}
                </div>
              )}
              {nesError && <div className="device-diagnostics-modal__message" data-tone="error">{nesError}</div>}
              {nesNotice && <div className="device-diagnostics-modal__message" data-tone="success">{nesNotice}</div>}

              {sdMounted && !nesState?.nesActive && (
                <div
                  className={`device-tools__dropzone ${nesDragging ? "is-dragging" : ""}`}
                  onDragOver={(e) => { e.preventDefault(); setNesDragging(true); }}
                  onDragLeave={() => setNesDragging(false)}
                  onDrop={(e) => {
                    e.preventDefault();
                    setNesDragging(false);
                    handleNesFiles(e.dataTransfer?.files);
                  }}
                  onClick={() => !nesBusy && fileInputRef.current?.click()}
                  role="button"
                  tabIndex={0}
                  onKeyDown={(e) => { if (e.key === "Enter" || e.key === " ") fileInputRef.current?.click(); }}
                >
                  <Upload size={18} />
                  <span>拖拽 `.nes` 游戏文件到这里，或点击选择导入（自动校验 iNES 文件头）</span>
                </div>
              )}

              <div className="device-tools__list">
                {!nesLoading && sdMounted && nesItems.length === 0 && (
                  <div className="device-diagnostics-modal__loading">
                    <Gamepad2 size={18} />
                    TF 卡中暂无 .nes 游戏，可拖拽或点击上方按钮导入。
                  </div>
                )}
                {nesItems.map((rom) => (
                  <div className="tool-modal__row" key={rom.name}>
                    <div className="tool-modal__row-main">
                      <div className="tool-modal__row-head">
                        <Gamepad2 size={14} />
                        <strong>{rom.name}</strong>
                        <span className="tool-modal__kind">{formatBytes(rom.size)}</span>
                      </div>
                    </div>
                    <button
                      type="button"
                      className="btn-secondary btn-sm"
                      onClick={() => handleDeleteRom(rom.name)}
                      disabled={nesBusy || nesState?.nesActive}
                    >
                      {nesDeleting === rom.name ? <LoaderCircle className="spin" size={13} /> : <Trash2 size={13} />}
                      {nesConfirmDelete === rom.name ? "确认删除" : "删除"}
                    </button>
                  </div>
                ))}
              </div>
            </>
          )}
        </Card>
      )}

      {tab === "wifi" && (
        <Card
          title="配置 ESP32-P4 设备 Wi-Fi"
          subtitle="通过 USB 向板端写入 Wi-Fi 凭证，连上局域网后支持无线状态同步、Wi-Fi 语音与远程 OTA"
          actions={(
            <button
              type="button"
              className="icon-btn"
              onClick={loadDiagnostics}
              disabled={!isP4Connected || diagLoading}
              title="刷新网络状态"
            >
              {diagLoading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
            </button>
          )}
        >
          {!isP4Connected ? (
            <div className="device-diagnostics-modal__message" data-tone="error">
              当前未连接 ESP32-P4 设备，请先插上 USB 数据线后再配置 Wi-Fi。
            </div>
          ) : (
            <>
              <div className="device-diagnostics-modal__toolbar">
                <span>
                  <Wifi size={14} />
                  {diagReport
                    ? wifiConnected
                      ? `Wi-Fi 已连接 · IP ${wifiIp || "获取中"}`
                      : "Wi-Fi 未连接（请填写下方 2.4 GHz 热点信息）"
                    : "正在读取设备当前网络状态…"}
                </span>
              </div>

              {wifiError && <div className="device-diagnostics-modal__message" data-tone="error">{wifiError}</div>}
              {wifiNotice && <div className="device-diagnostics-modal__message" data-tone="success">{wifiNotice}</div>}

              <form className="tool-modal__form device-tools__wifi-form" onSubmit={handleApplyWifi}>
                <label className="tool-modal__field">
                  <span>Wi-Fi 名称（SSID）</span>
                  <input
                    type="text"
                    value={wifiSsid}
                    onChange={(e) => setWifiSsid(e.target.value)}
                    placeholder="例如：MyHome_2.4G"
                    autoComplete="off"
                    disabled={wifiSaving}
                  />
                </label>
                <label className="tool-modal__field">
                  <span>Wi-Fi 密码（开放网络可留空）</span>
                  <div className="device-tools__pwd-wrap">
                    <input
                      type={showWifiPwd ? "text" : "password"}
                      value={wifiPassword}
                      onChange={(e) => setWifiPassword(e.target.value)}
                      placeholder="请输入 Wi-Fi 密码"
                      autoComplete="off"
                      disabled={wifiSaving}
                    />
                    <button
                      type="button"
                      className="icon-btn"
                      onClick={() => setShowWifiPwd((v) => !v)}
                      aria-label={showWifiPwd ? "隐藏密码" : "显示密码"}
                    >
                      {showWifiPwd ? <EyeOff size={15} /> : <Eye size={15} />}
                    </button>
                  </div>
                </label>
                <div className="device-tools__form-actions">
                  <button type="submit" className="btn-primary" disabled={wifiSaving || !wifiSsid.trim()}>
                    {wifiSaving ? <LoaderCircle className="spin" size={14} /> : <Wifi size={14} />}
                    {wifiSaving ? "正在下发配网…" : "保存并连接 Wi-Fi"}
                  </button>
                </div>
              </form>
            </>
          )}
        </Card>
      )}

      {tab === "diagnostics" && (
        <div className="device-tools__diag-grid">
          <Card
            title="ESP32-P4 实时运行诊断"
            subtitle="查看固件分区、内存碎片、渲染耗时、触控健康度与原生崩溃现场"
            actions={(
              <div className="tool-modal__toolbar-btns">
                <button
                  type="button"
                  className="btn-secondary btn-sm"
                  onClick={handleCopyDiagJson}
                  disabled={!diagReport || diagLoading}
                >
                  {copiedDiag ? <Check size={14} /> : <Copy size={14} />}
                  {copiedDiag ? "已复制" : "复制 JSON"}
                </button>
                <button
                  type="button"
                  className="icon-btn"
                  onClick={loadDiagnostics}
                  disabled={!isP4Connected || diagLoading}
                  title="刷新诊断"
                >
                  {diagLoading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
                </button>
              </div>
            )}
          >
            {!isP4Connected ? (
              <div className="device-diagnostics-modal__message" data-tone="error">
                当前未连接 ESP32-P4 设备，连接后可查看实时诊断数据。
              </div>
            ) : (
              <>
                <div className="device-diagnostics-modal__toolbar">
                  <span className={diagReport?.lastResetWasFault ? "is-fault" : ""}>
                    {diagReport?.lastResetWasFault && <AlertTriangle size={14} />}
                    最近复位：{resetReason}
                  </span>
                </div>
                {diagError && <div className="device-diagnostics-modal__message" data-tone="error">{diagError}</div>}
                {diagNotice && <div className="device-diagnostics-modal__message" data-tone="success">{diagNotice}</div>}
                {diagReport && (
                  <dl className="device-diagnostics-modal__metrics">
                    <Metric label="运行时间" value={formatDuration(runtime.uptimeMs)} />
                    <Metric
                      label="固件 / 分区 / 镜像状态"
                      value={`${runtime.firmware || "未知"} / ${runtime.runningPartition || "未知"} / ${runtime.imageState || "未知"}`}
                    />
                    <Metric label="设备构建" value={runtime.buildId || "旧固件未提供"} />
                    <Metric label="PC 构建" value={desktopBuild.buildId || "未知"} />
                    <Metric label="协议 Schema（设备 / PC）" value={`${runtime.protocolSchema || "?"} / ${desktopBuild.protocolSchema || "?"}`} />
                    <Metric label="启动 / 故障复位" value={`${diagReport.bootCount || 0} / ${diagReport.faultResetCount || 0}`} tone={diagReport.lastResetWasFault ? "warning" : ""} />
                    <Metric label="电池检测电压" value={diagReport.batteryMillivolts > 0 ? `${diagReport.batteryMillivolts} mV（校准值）` : "未知或固件未提供"} />
                    <Metric label="页面 / Agent" value={`${runtime.screenPage || "未知"} / ${runtime.agentState || "idle"}`} />
                    <Metric label="触屏状态" value={touchReady} tone={runtime.touchReady === false ? "warning" : ""} />
                    <Metric label="触控控制器 / 初始化" value={`${touchHealth.controller || "未识别"} / ${touchHealth.stage || "未知"}`} />
                    <Metric label="堆内存（当前 / 最低）" value={`${formatBytes(memory.freeHeapBytes)} / ${formatBytes(memory.minimumFreeHeapBytes)}`} />
                    <Metric
                      label="内部 RAM（空闲 / 最大连续块）"
                      value={memory.freeInternalBytes !== undefined
                        ? `${formatBytes(memory.freeInternalBytes)} / ${formatBytes(memory.largestInternalBlockBytes)}`
                        : "旧固件未提供"}
                    />
                    <Metric
                      label="DMA 内存（空闲 / 最大连续块）"
                      value={memory.freeDmaBytes !== undefined
                        ? `${formatBytes(memory.freeDmaBytes)} / ${formatBytes(memory.largestDmaBlockBytes)}`
                        : "旧固件未提供"}
                    />
                    <Metric label="PSRAM（当前 / 最低）" value={`${formatBytes(memory.freePsramBytes)} / ${formatBytes(memory.minimumFreePsramBytes)}`} />
                    <Metric label="渲染耗时（P95 / 峰值）" value={`${formatUsMs(runtime.renderP95Us)} / ${formatUsMs(runtime.renderMaxUs)}`} />
                    <Metric
                      label="上次原生崩溃"
                      value={formatPanicSummary(diagReport.previousNativePanic)}
                      tone={diagReport.previousNativePanic?.available ? "warning" : ""}
                    />
                    <Metric label="BLE 键盘状态" value={formatBleSummary(diagReport)} />
                    <Metric label="形象存储 / 槽位" value={`${storageUsage} / ${storage.activeAppearanceSlot ?? "?"}`} />
                  </dl>
                )}
                {diagLoading && !diagReport && (
                  <div className="device-diagnostics-modal__loading">
                    <LoaderCircle className="spin" size={18} />
                    正在读取设备诊断…
                  </div>
                )}
              </>
            )}
          </Card>

          <Card
            title="固件升级与应急维护"
            subtitle="集中放置常用调试、恢复与设备管理操作（保留形象素材与可回滚固件）"
          >
            <div className="device-tools__action-grid">
              <button
                type="button"
                className="btn-primary"
                onClick={() => setFirmwareModalOpen(true)}
                disabled={!isP4Connected}
              >
                <FileUp size={15} />
                升级 ESP32-P4 固件
              </button>
              <button
                type="button"
                className="btn-secondary"
                onClick={handleReturnHome}
                disabled={!isP4Connected || Boolean(maintAction)}
              >
                {maintAction === "return-home" ? <LoaderCircle className="spin" size={15} /> : <ArrowUpLeft size={15} />}
                设备返回主屏
              </button>
              <button
                type="button"
                className="btn-secondary"
                onClick={handleSendTest}
                disabled={!isP4Connected || Boolean(maintAction)}
              >
                {maintAction === "send-test" ? <LoaderCircle className="spin" size={15} /> : <Send size={15} />}
                发送测试消息
              </button>
              <button
                type="button"
                className="btn-secondary"
                onClick={handleCopyDesktopId}
                disabled={!binding?.desktopDeviceId}
              >
                <Copy size={15} />
                复制桌面设备 ID
              </button>
              <button
                type="button"
                className="btn-secondary"
                onClick={handleResetInputs}
                disabled={!isP4Connected || Boolean(maintAction)}
              >
                {maintAction === "reset-inputs" ? <LoaderCircle className="spin" size={15} /> : <RotateCcw size={15} />}
                {maintConfirm === "reset-inputs" ? "再次点击确认恢复" : "恢复默认按键"}
              </button>
              <button
                type="button"
                className="btn-secondary"
                onClick={handleReboot}
                disabled={!isP4Connected || Boolean(maintAction)}
              >
                {maintAction === "reboot" ? <LoaderCircle className="spin" size={15} /> : <Power size={15} />}
                {maintConfirm === "reboot" ? "再次点击确认重启" : "重启设备"}
              </button>
              {binding?.boardDeviceId && (
                <button
                  type="button"
                  className="btn-secondary device-tools__danger-btn"
                  onClick={handleUnbind}
                  disabled={Boolean(maintAction)}
                >
                  {maintAction === "unbind" ? <LoaderCircle className="spin" size={15} /> : <Unlink size={15} />}
                  {maintConfirm === "unbind" ? "再次点击确认解绑" : "解绑设备"}
                </button>
              )}
            </div>
          </Card>
        </div>
      )}

      <FirmwareUpdateModal
        open={firmwareModalOpen}
        onClose={() => setFirmwareModalOpen(false)}
        expectedBoardDeviceId={boardId}
        currentFirmware={usb?.firmware || runtime.firmware || ""}
      />
    </PageShell>
  );
}
