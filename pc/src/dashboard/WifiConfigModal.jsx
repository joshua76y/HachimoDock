/**
 * [Input] open, expectedBoardDeviceId, onClose, optional onWifiConfigured(ip).
 * [Output] Wi-Fi provisioning modal for ESP32-P4 over USB (control/apply-wifi).
 * [Pos] dashboard modal in pc/src/dashboard
 */

import React, { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Wifi, Eye, EyeOff, LoaderCircle, RefreshCw, CheckCircle2, X } from "lucide-react";

export default function WifiConfigModal({
  open,
  expectedBoardDeviceId = "",
  onClose,
  onWifiConfigured,
}) {
  const [ssid, setSsid] = useState("");
  const [psk, setPsk] = useState("");
  const [showPsk, setShowPsk] = useState(false);
  const [statusLoading, setStatusLoading] = useState(false);
  const [submitting, setSubmitting] = useState(false);
  const [wifiState, setWifiState] = useState(null);
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");

  const loadWifiStatus = useCallback(async () => {
    if (!expectedBoardDeviceId) return null;
    setStatusLoading(true);
    try {
      const diag = await invoke("usb_get_diagnostics", { expectedBoardDeviceId });
      const wifi = diag?.wifi || {};
      const connected = Boolean(wifi?.connected && wifi?.ip);
      const next = {
        connected,
        ip: String(wifi?.ip || "").trim(),
        ssid: String(wifi?.ssid || "").trim(),
      };
      setWifiState(next);
      if (next.ip) {
        try { window.localStorage.setItem("pet-manager:tcp-host", next.ip); } catch {}
        onWifiConfigured?.(next.ip);
      }
      return next;
    } catch {
      return null;
    } finally {
      setStatusLoading(false);
    }
  }, [expectedBoardDeviceId, onWifiConfigured]);

  useEffect(() => {
    if (!open) return;
    setError("");
    setNotice("");
    loadWifiStatus();
  }, [loadWifiStatus, open]);

  const handleSubmit = async (event) => {
    event.preventDefault();
    const cleanSsid = ssid.trim();
    if (!cleanSsid) {
      setError("请输入 2.4GHz Wi-Fi 名称（SSID）。");
      return;
    }
    setSubmitting(true);
    setError("");
    setNotice("");
    try {
      await invoke("usb_apply_wifi", { ssid: cleanSsid, psk });
      setNotice("已下发 Wi-Fi 凭据到设备 NVS，正在等待设备联网获取 IP…");
      await new Promise((resolve) => setTimeout(resolve, 4000));
      const fresh = await loadWifiStatus();
      if (fresh?.connected && fresh.ip) {
        setNotice(`设备已成功连上 Wi-Fi，局域网 IP：${fresh.ip}（已自动记入无线连接地址）。`);
      } else {
        setNotice("凭据已写入设备，暂未获取到 IP；请确认路由器为 2.4GHz / 密码正确，稍后点右上角刷新查看。");
      }
    } catch (err) {
      setError(`下发 Wi-Fi 配置失败：${typeof err === "string" ? err : String(err)}`);
    } finally {
      setSubmitting(false);
    }
  };

  if (!open) return null;

  return (
    <div className="modal-backdrop" role="presentation" onMouseDown={() => onClose?.()}>
      <div
        className="modal-card device-diagnostics-modal wifi-config-modal"
        role="dialog"
        aria-modal="true"
        aria-label="配置设备 Wi-Fi"
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="modal-header">
          <div>
            <h3 className="modal-title">配置设备 Wi-Fi</h3>
            <p className="device-diagnostics-modal__subtitle">
              通过 USB 将 2.4GHz Wi-Fi 凭据持久化写入 ESP32-P4 并立即连接
            </p>
          </div>
          <button type="button" className="icon-btn" onClick={() => onClose?.()} aria-label="关闭">
            <X size={16} />
          </button>
        </div>

        <div className="modal-body device-diagnostics-modal__body">
          <div className="device-diagnostics-modal__toolbar">
            <span>
              {wifiState?.connected ? <CheckCircle2 size={14} /> : <Wifi size={14} />}
              {wifiState?.connected
                ? `当前已连接：${wifiState.ip}${wifiState.ssid ? `（${wifiState.ssid}）` : ""}`
                : "当前状态：未连接 Wi-Fi"}
            </span>
            <button
              type="button"
              className="icon-btn"
              onClick={loadWifiStatus}
              disabled={statusLoading || submitting}
              title="刷新 Wi-Fi 状态"
            >
              {statusLoading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
            </button>
          </div>

          <form className="tool-modal__form" onSubmit={handleSubmit}>
            <label className="tool-modal__field">
              <span>Wi-Fi 名称（SSID）</span>
              <input
                type="text"
                value={ssid}
                onChange={(e) => setSsid(e.target.value)}
                placeholder="仅支持 2.4GHz Wi-Fi 名称"
                autoComplete="off"
                disabled={submitting}
              />
            </label>

            <label className="tool-modal__field">
              <span>Wi-Fi 密码</span>
              <div className="tool-modal__password-wrap">
                <input
                  type={showPsk ? "text" : "password"}
                  value={psk}
                  onChange={(e) => setPsk(e.target.value)}
                  placeholder="开放网络可留空"
                  autoComplete="off"
                  disabled={submitting}
                />
                <button
                  type="button"
                  className="icon-btn"
                  onClick={() => setShowPsk((v) => !v)}
                  aria-label={showPsk ? "隐藏密码" : "显示密码"}
                >
                  {showPsk ? <EyeOff size={15} /> : <Eye size={15} />}
                </button>
              </div>
            </label>

            {error && <div className="device-diagnostics-modal__message" data-tone="error">{error}</div>}
            {notice && <div className="device-diagnostics-modal__message" data-tone="success">{notice}</div>}

            <div className="device-diagnostics-modal__actions">
              <button type="button" className="btn-secondary" onClick={() => onClose?.()} disabled={submitting}>
                取消
              </button>
              <button type="submit" className="btn-primary" disabled={submitting || !ssid.trim()}>
                {submitting ? <LoaderCircle className="spin" size={14} /> : <Wifi size={14} />}
                {submitting ? "正在配网…" : "保存并连接 Wi-Fi"}
              </button>
            </div>
          </form>
        </div>
      </div>
    </div>
  );
}
