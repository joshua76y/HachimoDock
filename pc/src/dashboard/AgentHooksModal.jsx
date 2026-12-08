/**
 * [Input] open, onClose, optional onSynced callback.
 * [Output] Self-check & one-click installer modal for all local Agent Hooks
 *          (Antigravity, Codex, Claude Code, WorkBuddy, MiMoCode) and Gemini MCP.
 * [Pos] dashboard modal in pc/src/dashboard
 */

import React, { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { CheckCircle2, AlertTriangle, RefreshCw, LoaderCircle, Wrench, Copy, X } from "lucide-react";

export default function AgentHooksModal({ open, onClose, onSynced }) {
  const [report, setReport] = useState(null);
  const [loading, setLoading] = useState(false);
  const [syncingId, setSyncingId] = useState("");
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");
  const [copied, setCopied] = useState(false);

  const inspect = useCallback(async () => {
    setLoading(true);
    setError("");
    try {
      const next = await invoke("inspect_agent_hooks_and_mcp");
      setReport(next);
    } catch (err) {
      setError(typeof err === "string" ? err : String(err));
    } finally {
      setLoading(false);
    }
  }, []);

  useEffect(() => {
    if (!open) return;
    setNotice("");
    setError("");
    setCopied(false);
    inspect();
  }, [inspect, open]);

  const handleSync = async (agentId) => {
    setSyncingId(agentId);
    setError("");
    setNotice("");
    try {
      const res = await invoke("sync_agent_hook_or_mcp", { agentId });
      if (res?.report) setReport(res.report);
      const failed = Array.isArray(res?.results)
        ? res.results.filter((r) => r?.ok !== true)
        : [];
      if (failed.length > 0) {
        setError(failed.map((r) => `${r.id}: ${r.error || "失败"}`).join("；"));
      } else {
        setNotice(agentId === "all" ? "已一键同步全部 Agent Hook 与 MCP 配置。" : `已同步 ${agentId} 配置。`);
      }
      onSynced?.();
    } catch (err) {
      setError(typeof err === "string" ? err : String(err));
    } finally {
      setSyncingId("");
    }
  };

  const handleCopySnippet = async () => {
    if (!report?.mcpSnippet) return;
    try {
      await navigator.clipboard.writeText(report.mcpSnippet);
      setCopied(true);
      setTimeout(() => setCopied(false), 2000);
    } catch {
      setError("复制失败，请手动选中下方 JSON 复制。");
    }
  };

  if (!open) return null;
  const items = Array.isArray(report?.items) ? report.items : [];
  const installedCount = items.filter((item) => item.installed).length;

  return (
    <div className="modal-backdrop" role="presentation" onMouseDown={() => onClose?.()}>
      <div
        className="modal-card device-diagnostics-modal agent-hooks-modal"
        role="dialog"
        aria-modal="true"
        aria-label="Hook 与 MCP 一键自检安装"
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="modal-header">
          <div>
            <h3 className="modal-title">Hook / MCP 一键自检与安装</h3>
            <p className="device-diagnostics-modal__subtitle">
              检查本机各 Agent 的设备气泡、提问框与权限审批接入状态
            </p>
          </div>
          <button type="button" className="icon-btn" onClick={() => onClose?.()} aria-label="关闭">
            <X size={16} />
          </button>
        </div>

        <div className="modal-body device-diagnostics-modal__body">
          <div className="device-diagnostics-modal__toolbar">
            <span className={report && !report.socketReady ? "is-fault" : ""}>
              {report?.socketReady ? <CheckCircle2 size={14} /> : <AlertTriangle size={14} />}
              {report
                ? `设备弹窗通道 ${report.socketReady ? "已就绪" : "未启动"} · 已配置 ${installedCount}/${items.length}`
                : "正在检测本机配置…"}
            </span>
            <div className="tool-modal__toolbar-btns">
              <button
                type="button"
                className="btn-primary btn-sm"
                onClick={() => handleSync("all")}
                disabled={Boolean(syncingId) || loading}
              >
                {syncingId === "all" ? <LoaderCircle className="spin" size={14} /> : <Wrench size={14} />}
                一键全部同步
              </button>
              <button
                type="button"
                className="icon-btn"
                onClick={inspect}
                disabled={loading || Boolean(syncingId)}
                title="重新检测"
              >
                {loading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
              </button>
            </div>
          </div>

          {error && <div className="device-diagnostics-modal__message" data-tone="error">{error}</div>}
          {notice && <div className="device-diagnostics-modal__message" data-tone="success">{notice}</div>}

          <div className="tool-modal__list">
            {items.map((item) => {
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
                    onClick={() => handleSync(item.id)}
                    disabled={Boolean(syncingId) || loading}
                  >
                    {busy ? <LoaderCircle className="spin" size={13} /> : null}
                    {item.installed ? "重新同步" : "一键安装"}
                  </button>
                </div>
              );
            })}
          </div>

          {report?.mcpSnippet && (
            <div className="tool-modal__snippet">
              <div className="tool-modal__snippet-head">
                <strong>Gemini / 其他客户端 MCP 配置片段</strong>
                <button type="button" className="btn-secondary btn-sm" onClick={handleCopySnippet}>
                  <Copy size={13} />
                  {copied ? "已复制" : "复制 JSON"}
                </button>
              </div>
              <pre>{report.mcpSnippet}</pre>
            </div>
          )}
        </div>
      </div>
    </div>
  );
}
