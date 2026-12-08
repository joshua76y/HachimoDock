/**
 * [Input] open, expectedBoardDeviceId, onClose.
 * [Output] TF-card NES ROM manager modal over USB/TCP (list, validate & upload .nes, delete).
 * [Pos] dashboard modal in pc/src/dashboard
 */

import React, { useCallback, useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Gamepad2, Upload, Trash2, RefreshCw, LoaderCircle, HardDrive, X } from "lucide-react";

function formatBytes(value) {
  const n = Number(value);
  if (!Number.isFinite(n) || n < 0) return "未知";
  if (n >= 1024 * 1024 * 1024) return `${(n / (1024 * 1024 * 1024)).toFixed(2)} GB`;
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${n} B`;
}

function bytesToBase64(bytes) {
  let binary = "";
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

export default function NesRomManagerModal({ open, expectedBoardDeviceId = "", onClose }) {
  const [state, setState] = useState(null);
  const [loading, setLoading] = useState(false);
  const [uploading, setUploading] = useState("");
  const [deleting, setDeleting] = useState("");
  const [confirmDelete, setConfirmDelete] = useState("");
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");
  const fileInputRef = useRef(null);

  const loadRoms = useCallback(async () => {
    if (!expectedBoardDeviceId) return;
    setLoading(true);
    setError("");
    try {
      const res = await invoke("usb_list_nes_roms", { expectedBoardDeviceId });
      setState(res);
    } catch (err) {
      setError(typeof err === "string" ? err : String(err));
    } finally {
      setLoading(false);
    }
  }, [expectedBoardDeviceId]);

  useEffect(() => {
    if (!open) return;
    setError("");
    setNotice("");
    setConfirmDelete("");
    loadRoms();
  }, [loadRoms, open]);

  const handleFiles = async (fileList) => {
    const files = Array.from(fileList || []);
    if (!files.length || !expectedBoardDeviceId) return;
    setError("");
    setNotice("");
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
        setUploading(`正在上传 (${i + 1}/${files.length})：${file.name}…`);
        const updated = await invoke("usb_upload_nes_rom", {
          expectedBoardDeviceId,
          fileName: file.name,
          dataBase64: bytesToBase64(buf),
        });
        setState(updated);
        uploadedCount += 1;
      }
      setNotice(`已成功上传 ${uploadedCount} 个 NES 游戏到 TF 卡（/sdcard/hachimo/NES/）。`);
    } catch (err) {
      setError(typeof err === "string" ? err : err?.message || String(err));
    } finally {
      setUploading("");
      if (fileInputRef.current) fileInputRef.current.value = "";
    }
  };

  const handleDelete = async (name) => {
    if (confirmDelete !== name) {
      setConfirmDelete(name);
      return;
    }
    setDeleting(name);
    setError("");
    setNotice("");
    try {
      const updated = await invoke("usb_delete_nes_rom", {
        expectedBoardDeviceId,
        fileName: name,
      });
      setState(updated);
      setConfirmDelete("");
      setNotice(`已删除 ${name}。`);
    } catch (err) {
      setError(typeof err === "string" ? err : String(err));
    } finally {
      setDeleting("");
    }
  };

  if (!open) return null;
  const items = Array.isArray(state?.items) ? state.items : [];
  const sdMounted = state?.sdMounted === true;
  const busy = Boolean(uploading) || Boolean(deleting) || loading;

  return (
    <div className="modal-backdrop" role="presentation" onMouseDown={() => onClose?.()}>
      <div
        className="modal-card device-diagnostics-modal nes-rom-modal"
        role="dialog"
        aria-modal="true"
        aria-label="管理 NES 游戏（TF 卡）"
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="modal-header">
          <div>
            <h3 className="modal-title">NES 游戏管理（TF 卡）</h3>
            <p className="device-diagnostics-modal__subtitle">
              直接通过 USB 管理设备 `/sdcard/hachimo/NES/` 中的 `.nes` 游戏文件
            </p>
          </div>
          <button type="button" className="icon-btn" onClick={() => onClose?.()} aria-label="关闭">
            <X size={16} />
          </button>
        </div>

        <div className="modal-body device-diagnostics-modal__body">
          <div className="device-diagnostics-modal__toolbar">
            <span>
              <HardDrive size={14} />
              {state
                ? sdMounted
                  ? `TF 卡已挂载 · 可用 ${formatBytes(state.freeBytes)} / ${formatBytes(state.capacityBytes)} · 共 ${items.length} 款游戏`
                  : "未检测到 TF 卡，请先插入 FAT32 TF 卡"
                : "正在读取设备 TF 卡…"}
            </span>
            <div className="tool-modal__toolbar-btns">
              <input
                ref={fileInputRef}
                type="file"
                accept=".nes,.NES"
                multiple
                hidden
                onChange={(e) => handleFiles(e.target.files)}
              />
              <button
                type="button"
                className="btn-primary btn-sm"
                onClick={() => fileInputRef.current?.click()}
                disabled={busy || !sdMounted || state?.nesActive}
                title={state?.nesActive ? "请先退出设备上的 NES 模拟器后再管理游戏" : "选择本地 .nes 文件上传"}
              >
                {uploading ? <LoaderCircle className="spin" size={14} /> : <Upload size={14} />}
                上传 .nes 游戏
              </button>
              <button type="button" className="icon-btn" onClick={loadRoms} disabled={busy} title="刷新列表">
                {loading ? <LoaderCircle className="spin" size={15} /> : <RefreshCw size={15} />}
              </button>
            </div>
          </div>

          {state?.nesActive && (
            <div className="device-diagnostics-modal__message" data-tone="error">
              设备当前正在运行 NES 模拟器，请先长按摇杆 K 返回主屏后再上传或删除 ROM。
            </div>
          )}
          {uploading && (
            <div className="device-diagnostics-modal__loading">
              <LoaderCircle className="spin" size={16} />
              {uploading}
            </div>
          )}
          {error && <div className="device-diagnostics-modal__message" data-tone="error">{error}</div>}
          {notice && <div className="device-diagnostics-modal__message" data-tone="success">{notice}</div>}

          <div className="tool-modal__list">
            {!loading && sdMounted && items.length === 0 && (
              <div className="device-diagnostics-modal__loading">
                <Gamepad2 size={18} />
                TF 卡中暂无 .nes 游戏，点击右上角「上传 .nes 游戏」导入（单文件 ≤ 1MB）。
              </div>
            )}
            {items.map((rom) => (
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
                  onClick={() => handleDelete(rom.name)}
                  disabled={busy || state?.nesActive}
                >
                  {deleting === rom.name ? <LoaderCircle className="spin" size={13} /> : <Trash2 size={13} />}
                  {confirmDelete === rom.name ? "确认删除" : "删除"}
                </button>
              </div>
            ))}
          </div>
        </div>
      </div>
    </div>
  );
}
