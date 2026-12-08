/**
 * [Input] Detected local coding agents, persisted appearance records, and localStorage bridge assignment state.
 * [Output] ChatGPT（Codex）-first fixed Agent ordering, explicit first-run selection, shared per-channel appearance mapping, and single active desktop-channel helpers used by setup, dashboard, and gallery.
 * [Pos] lib node in pc/src/lib
 * [Sync] If this file changes, update `pc/src/.folder.md` and consumers that persist agent assignments.
 */

import { BUILTIN_TERRIER_APPEARANCE_ID } from "./builtin-appearances.js";

export const AGENT_APPEARANCE_MAP_STORAGE_KEY = "pet-manager.agent-appearance-map";
export const ENABLED_AGENTS_STORAGE_KEY = "pet-manager.enabled-agents";
export const DEFAULT_AGENT_ID = "codex";

export const FIXED_AGENT_OPTIONS = [
  {
    id: "codex",
    label: "ChatGPT（Codex）",
    detail: "ChatGPT 客户端的 Codex 任务与状态渠道",
  },
  {
    id: "claude-code",
    label: "Claude",
    detail: "Claude 客户端与本地 CLI 渠道",
  },
  {
    id: "openclaw",
    label: "OpenClaw",
    detail: "OpenClaw 本地运行时渠道",
  },
  {
    id: "mimocode",
    label: "MiMoCode",
    detail: "MiMoCode 本地会话与实时状态渠道",
  },
  {
    id: "deepseek-harness",
    label: "DeepSeek Harness",
    detail: "DeepSeek Harness 桌面对话与本地桥接渠道",
  },
  {
    id: "workbuddy",
    label: "WorkBuddy",
    detail: "WorkBuddy 状态与气泡跟随；向当前可见对话追加语音草稿",
  },
  {
    id: "antigravity",
    label: "Antigravity",
    detail: "Antigravity 状态与气泡跟随、设备端提问框与命令授权、按键语音输入",
  },
  {
    id: "gemini-app",
    label: "Gemini App",
    detail: "Gemini 桌面端按键语音输入与本地 MCP 设备提问框/气泡联动",
  },
];

export function loadEnabledAgents() {
  try {
    const raw = localStorage.getItem(ENABLED_AGENTS_STORAGE_KEY);
    if (raw) return toAgentSet(JSON.parse(raw));
  } catch {}
  return null;
}

export function saveEnabledAgents(set) {
  localStorage.setItem(ENABLED_AGENTS_STORAGE_KEY, JSON.stringify([...set]));
}

export function normalizeDetectedAgents(agents = []) {
  const detectedById = new Map((agents || []).map((agent) => [agent.id, agent]));
  return FIXED_AGENT_OPTIONS.map((option) => {
    const detected = detectedById.get(option.id);
    return {
      ...option,
      ...(detected || {}),
      // Keep product-facing names stable even when an older bridge scan is cached.
      label: option.label,
      detail: detected?.detail || option.detail,
      detected: Boolean(detected?.detected),
    };
  });
}

export function toSingleAgentSet(value) {
  const values = typeof value === "string" ? [value] : Array.isArray(value) ? value : [...(value || [])];
  const first = values[0];
  return first ? new Set([first]) : new Set();
}

/**
 * Multi-agent support (round-5): keep every enabled agent, preserving the
 * stored order and de-duplicating. The first entry stays the default display
 * target, so callers should keep the selected/followed agent first.
 */
export function toAgentSet(value) {
  const values = typeof value === "string" ? [value] : Array.isArray(value) ? value : [...(value || [])];
  const seen = new Set();
  const ordered = [];
  for (const item of values) {
    if (typeof item !== "string" || !item || seen.has(item)) continue;
    seen.add(item);
    ordered.push(item);
  }
  return new Set(ordered);
}

export function pickFirstDetectedAgentId(agents = [], preferredAgentId = "") {
  if (preferredAgentId) {
    const preferred = agents.find(
      (agent) => agent.id === preferredAgentId && agent.detected,
    );
    if (preferred) return preferred.id;
  }
  return agents.find((agent) => agent.detected)?.id || "";
}

export function defaultAgentAppearanceMap(records = []) {
  const defaultAppearance =
    records.find((record) => record.id === BUILTIN_TERRIER_APPEARANCE_ID) || records[0];
  if (!defaultAppearance) return {};
  return Object.fromEntries(FIXED_AGENT_OPTIONS.map((agent) => [agent.id, defaultAppearance.id]));
}

export function sanitizeAgentAppearanceMap(map, records = []) {
  const validAppearanceIds = new Set(records.map((record) => record.id));
  const validAgentIds = new Set(FIXED_AGENT_OPTIONS.map((agent) => agent.id));
  const validEntries = Object.entries(map || {}).filter(
    ([agentId, appearanceId]) =>
      validAgentIds.has(agentId) &&
      typeof appearanceId === "string" &&
      validAppearanceIds.has(appearanceId),
  );
  return Object.fromEntries(validEntries);
}

export function loadAgentAppearanceMap(records = []) {
  try {
    const raw = localStorage.getItem(AGENT_APPEARANCE_MAP_STORAGE_KEY);
    if (raw) {
      const parsed = JSON.parse(raw);
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
        return { ...defaultAgentAppearanceMap(records), ...sanitizeAgentAppearanceMap(parsed, records) };
      }
    }
  } catch {}
  return defaultAgentAppearanceMap(records);
}

export function saveAgentAppearanceMap(map) {
  localStorage.setItem(AGENT_APPEARANCE_MAP_STORAGE_KEY, JSON.stringify(map));
}

/**
 * Multi-agent support (round-5): the enabled set now contains every detected
 * agent (plus the requested one), with the requested agent first so it stays
 * the default display/follow target. `detectedAgentIds` is optional; callers
 * without a scan result fall back to the historical single-agent behavior.
 */
export function assignedAgentIds(agentAppearanceMap, agentId = "", detectedAgentIds = null) {
  const detected = Array.isArray(detectedAgentIds)
    ? detectedAgentIds.filter((id) => typeof id === "string" && id)
    : [];
  if (detected.length > 0) {
    const ordered = [agentId, ...detected.filter((id) => id !== agentId)];
    return agentId ? ordered : detected;
  }
  const active = activeDesktopAssignment(agentAppearanceMap, agentId);
  return active.agentId ? [active.agentId] : [];
}

export function appearanceById(records, appearanceId) {
  return records.find((record) => record.id === appearanceId) || null;
}

export function channelLabelForId(agents, agentId) {
  return agents.find((agent) => agent.id === agentId)?.label || agentId;
}

export function firstAgentIdForAppearance(agentAppearanceMap, appearanceId) {
  return Object.entries(agentAppearanceMap || {}).find(([, id]) => id === appearanceId)?.[0] || "";
}

function firstEnabledAgentId(enabledAgents) {
  if (!enabledAgents) return "";
  const values = typeof enabledAgents === "string"
    ? [enabledAgents]
    : Array.isArray(enabledAgents)
      ? enabledAgents
      : [...enabledAgents];
  return values[0] || "";
}

export function activeDesktopAssignment(agentAppearanceMap, enabledAgents = null) {
  const enabledAgentId = firstEnabledAgentId(enabledAgents);
  if (enabledAgentId) {
    return {
      agentId: enabledAgentId,
      appearanceId: agentAppearanceMap?.[enabledAgentId] || BUILTIN_TERRIER_APPEARANCE_ID,
    };
  }

  const [agentId = "", appearanceId = ""] =
    Object.entries(agentAppearanceMap || {}).find(([, id]) => Boolean(id)) || [];
  return { agentId, appearanceId: appearanceId || (agentId ? BUILTIN_TERRIER_APPEARANCE_ID : "") };
}

export function shouldConfirmChannelSwitch(agentAppearanceMap, nextAgentId, enabledAgents = null) {
  const currentAgentId = activeDesktopAssignment(agentAppearanceMap, enabledAgents).agentId;
  return Boolean(currentAgentId && nextAgentId && currentAgentId !== nextAgentId);
}

export function assignAppearanceToAgent(map, agentId, appearanceId) {
  const next = { ...(map || {}) };
  if (!agentId) return next;
  if (!appearanceId) {
    delete next[agentId];
    return next;
  }
  next[agentId] = appearanceId;
  return next;
}
