import React, { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import Button from "../shell/Button.jsx";
import Switch from "../shell/Switch.jsx";
import {
  BLUETOOTH_KEYBOARD_KEYS,
  BLUETOOTH_KEYBOARD_MODIFIERS,
  BLUETOOTH_SHORTCUT_KEYS,
  verifiedKeyboardState,
} from "../lib/bluetooth-shortcut.js";

const P4_43_CONTROL_GROUPS = [
  {
    id: "key1",
    label: "按键 1（红）",
    gestures: [
      { label: "单击", slot: 0 },
      { label: "双击", slot: 1 },
      { label: "长按", slot: 2 },
    ],
  },
  {
    id: "key2",
    label: "按键 2（黄）",
    gestures: [
      { label: "单击", slot: 3 },
      { label: "双击", slot: 4 },
      { label: "长按", slot: 5 },
    ],
  },
  {
    id: "key3",
    label: "按键 3（蓝）",
    gestures: [
      { label: "单击", slot: 6 },
      { label: "双击", slot: 7 },
      { label: "长按", slot: 8 },
    ],
  },
  {
    id: "joy_k",
    label: "摇杆中按 (K)",
    gestures: [
      { label: "短按", slot: 9 },
      { label: "长按", slot: 11 },
    ],
  },
  {
    id: "joy_dir",
    label: "摇杆方向",
    gestures: [
      { label: "上", slot: 12 },
      { label: "下", slot: 14 },
      { label: "左", slot: 16 },
      { label: "右", slot: 18 },
    ],
  },
];

function chordLabel(chord) {
  if (chord == null) return "未读取";
  if (!chord) return "未设置";
  const key = BLUETOOTH_KEYBOARD_KEYS.find(({ usage }) => usage === (chord & 0xff));
  const modifiers = BLUETOOTH_KEYBOARD_MODIFIERS.filter(({ mask }) => ((chord >> 8) & mask) !== 0);
  return [...modifiers.map(({ label }) => label), key?.label].filter(Boolean).join(" + ") || "未设置";
}

function statusSummary(config) {
  if (!config) return "等待读取蓝牙键盘状态…";
  if (config.radioState < 0) return "蓝牙无线初始化失败，本机按键不受影响。";
  if (!config.enabled) return "蓝牙快捷键已关闭，设备物理按键按本机配置工作。";
  if (config.connected) return "蓝牙 HID 键盘已连接（HachimiDock）。按键 4（绿 PTT）与 Boot (B) 仍为本机保留，长按 B 可退出蓝牙模式。";
  if (config.pairing) return "正在广播配对，请在电脑蓝牙设置中选择 HachimiDock。";
  return config.paired
    ? "蓝牙快捷键已开启，正在等待已配对电脑回连。"
    : "蓝牙快捷键已开启，点击“开始配对”进入 60 秒可发现窗口。";
}

export default function BluetoothShortcutPanel({ usb }) {
  const connected = usb?.connected === true;
  const board = usb?.boardDeviceId || "";
  const supported = connected && usb?.capabilities?.bluetoothKeyboardConfig === "p4-ble-keyboard-config-v1";
  const extended = usb?.capabilities?.bluetoothKeyboardExtendedChords === true;
  const modifierOptions = BLUETOOTH_KEYBOARD_MODIFIERS.filter(({ mask }) => extended || mask <= 8);
  const keyOptions = extended ? BLUETOOTH_KEYBOARD_KEYS : BLUETOOTH_SHORTCUT_KEYS;

  const [config, setConfig] = useState(null);
  const [slot, setSlot] = useState(0);
  const [draftChord, setDraftChord] = useState(null);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");

  const callConfig = useCallback(async (params = {}) => {
    if (!board) throw new Error("未识别目标设备");
    const reply = await invoke("usb_bluetooth_keyboard_config", {
      boardDeviceId: board,
      ...params,
    });
    return verifiedKeyboardState(reply, board, params);
  }, [board]);

  const refresh = useCallback(async () => {
    if (!supported || !board) return;
    try {
      const state = await callConfig({});
      setConfig(state);
      setError("");
    } catch (err) {
      setError(err?.message || String(err));
    }
  }, [supported, board, callConfig]);

  useEffect(() => {
    setConfig(null);
    setDraftChord(null);
    setError("");
    setNotice("");
    if (supported && board) {
      void refresh();
    }
  }, [supported, board, refresh]);

  const savedChord = config?.keys?.[slot] ?? 0;
  const currentChord = draftChord ?? savedChord;
  const currentMask = currentChord >> 8;
  const currentUsage = currentChord & 0xff;
  const dirty = draftChord !== null && draftChord !== savedChord;

  async function handleToggleEnabled(nextEnabled) {
    if (!config || pending) return;
    setPending(true);
    setNotice("");
    setError("");
    try {
      const state = await callConfig({ enabled: Boolean(nextEnabled) });
      setConfig(state);
      setNotice(state.enabled ? "蓝牙快捷键模式已开启" : "蓝牙快捷键模式已关闭");
    } catch (err) {
      setError(err?.message || String(err));
    } finally {
      setPending(false);
    }
  }

  async function handlePair() {
    if (!config || pending) return;
    setPending(true);
    setNotice("");
    setError("");
    try {
      const state = await callConfig({ enabled: true, pair: true });
      setConfig(state);
      setNotice("已进入蓝牙配对广播（60 秒），请在电脑蓝牙设置连接 HachimiDock");
    } catch (err) {
      setError(err?.message || String(err));
    } finally {
      setPending(false);
    }
  }

  async function handleForget() {
    if (!config || pending) return;
    setPending(true);
    setNotice("");
    setError("");
    try {
      const state = await callConfig({ forget: true });
      setConfig(state);
      setNotice("已清除蓝牙配对信息");
    } catch (err) {
      setError(err?.message || String(err));
    } finally {
      setPending(false);
    }
  }

  async function handleSaveSlot() {
    if (!config || pending) return;
    setPending(true);
    setNotice("");
    setError("");
    try {
      const state = await callConfig({ slot, chord: currentChord });
      setConfig(state);
      setDraftChord(null);
      setNotice(`已保存槽位 #${slot}：${chordLabel(currentChord)}`);
    } catch (err) {
      setError(err?.message || String(err));
    } finally {
      setPending(false);
    }
  }

  if (!connected) {
    return <p className="muted-text">请先通过 USB 连接 ESP32-P4 设备以配置蓝牙快捷键。</p>;
  }
  if (!supported) {
    return <p className="muted-text">当前连接的设备固件未启用蓝牙 HID 快捷键（需 r219 及以上固件）。</p>;
  }

  return (
    <div style={{ display: "flex", flexDirection: "column", gap: "12px" }}>
      <div style={{ display: "flex", flexWrap: "wrap", alignItems: "center", justifyContent: "space-between", gap: "8px" }}>
        <Switch
          checked={Boolean(config?.enabled)}
          disabled={!config || pending}
          label="启用蓝牙 HID 快捷键模式"
          onCheckedChange={handleToggleEnabled}
        />
        <div style={{ display: "flex", gap: "8px", flexWrap: "wrap" }}>
          <Button variant="secondary" size="small" disabled={!config || pending} onClick={handlePair}>
            开始配对
          </Button>
          {config?.paired && (
            <Button variant="ghost" size="small" disabled={pending} onClick={handleForget}>
              清除配对
            </Button>
          )}
          <Button variant="ghost" size="small" disabled={pending} onClick={refresh}>
            刷新状态
          </Button>
        </div>
      </div>

      <p className="muted-text" style={{ margin: 0 }}>{statusSummary(config)}</p>
      <p className="muted-text" style={{ margin: 0, fontSize: "12px" }}>
        保护策略：按键 4（绿 PTT）与 Boot (B) 始终保持本机独占；进入 NES 游戏、工具审批、提问页或语音录音时自动暂停蓝牙上报；长按 Boot (B) 可随时关闭蓝牙模式。
      </p>

      {error && <p style={{ margin: 0, color: "var(--color-danger, #c93b3b)", fontSize: "13px" }}>{error}</p>}
      {notice && <p style={{ margin: 0, color: "var(--color-success, #2a8a4b)", fontSize: "13px" }}>{notice}</p>}

      {config && (
        <div style={{ display: "grid", gridTemplateColumns: "repeat(auto-fit, minmax(220px, 1fr))", gap: "12px" }}>
          <div style={{ display: "flex", flexDirection: "column", gap: "8px" }}>
            {P4_43_CONTROL_GROUPS.map((group) => (
              <div key={group.id} style={{ border: "1px solid var(--border-subtle, #e2e2e6)", borderRadius: "8px", padding: "8px" }}>
                <div style={{ fontWeight: 600, fontSize: "13px", marginBottom: "6px" }}>{group.label}</div>
                <div style={{ display: "flex", flexWrap: "wrap", gap: "6px" }}>
                  {group.gestures.map((gesture) => {
                    const active = gesture.slot === slot;
                    const bound = config.keys?.[gesture.slot] ?? 0;
                    return (
                      <Button
                        key={gesture.slot}
                        variant={active ? "primary" : "secondary"}
                        size="small"
                        onClick={() => {
                          setSlot(gesture.slot);
                          setDraftChord(null);
                          setNotice("");
                        }}
                      >
                        {gesture.label}: {chordLabel(bound)}
                      </Button>
                    );
                  })}
                </div>
              </div>
            ))}
          </div>

          <div style={{ border: "1px solid var(--border-subtle, #e2e2e6)", borderRadius: "8px", padding: "12px", display: "flex", flexDirection: "column", gap: "10px" }}>
            <div style={{ fontWeight: 600, fontSize: "13px" }}>
              当前编辑：槽位 #{slot}（{chordLabel(currentChord)}）
            </div>

            <div>
              <div style={{ fontSize: "12px", marginBottom: "6px", opacity: 0.8 }}>修饰键（可多选）</div>
              <div style={{ display: "flex", flexWrap: "wrap", gap: "6px" }}>
                {modifierOptions.map((mod) => {
                  const active = (currentMask & mod.mask) !== 0;
                  return (
                    <Button
                      key={mod.mask}
                      variant={active ? "primary" : "secondary"}
                      size="small"
                      disabled={pending}
                      onClick={() => {
                        const nextMask = active ? (currentMask & ~mod.mask) : (currentMask | mod.mask);
                        setDraftChord((nextMask << 8) | currentUsage);
                      }}
                    >
                      {mod.label}
                    </Button>
                  );
                })}
              </div>
            </div>

            <div>
              <label style={{ display: "block", fontSize: "12px", marginBottom: "6px", opacity: 0.8 }}>
                主键
              </label>
              <select
                value={currentUsage}
                disabled={pending}
                onChange={(event) => {
                  const nextUsage = Number(event.target.value) & 0xff;
                  setDraftChord((currentMask << 8) | nextUsage);
                }}
                style={{ width: "100%", padding: "6px 8px", borderRadius: "6px" }}
              >
                <option value={0}>无主键（清空 / 仅修饰键）</option>
                {keyOptions.map((item) => (
                  <option key={item.usage} value={item.usage}>{item.label}</option>
                ))}
              </select>
            </div>

            <div style={{ display: "flex", gap: "8px", flexWrap: "wrap" }}>
              <Button variant="primary" size="small" disabled={!dirty || pending} onClick={handleSaveSlot}>
                保存快捷键
              </Button>
              <Button variant="ghost" size="small" disabled={pending || currentChord === 0} onClick={() => setDraftChord(0)}>
                清空当前槽位
              </Button>
              {dirty && (
                <Button variant="ghost" size="small" disabled={pending} onClick={() => setDraftChord(null)}>
                  撤销修改
                </Button>
              )}
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
