/**
 * [Input] Followed Agent Session feed, P4 identity/connection, visibility policy, and dashboard notifications.
 * [Output] Exact visible-card selection, foreground-voice lease reconciliation, temporary routing target, encoder handling, and serialized P4 Session downlinks.
 * [Pos] Dashboard-to-device Session synchronization boundary.
 * [Sync] If this file changes, update `pc/src/dashboard/.folder.md` and `pc/src/.folder.md`.
 */

import { useCallback, useEffect, useMemo, useReducer, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import {
  deviceSessionTerminalUntilMs,
  deviceSessionTransitionRevision,
  filterActiveDeviceSessions,
  hasVerifiedUnknownActivity,
} from "../lib/session-display.js";
import {
  buildP4DeviceSessionTransportPayload,
  enqueueP4SessionBinding,
  p4SessionDisplayTitle,
  p4SessionActivitySignature,
} from "../lib/p4-session-service.js";

import { splitLongMessage, moveLongMessageChunk, longMessageRevision } from "../lib/long-message-pages.js";

export const P4_MANUAL_SESSION_TIMEOUT_MS = 5 * 60_000;
export const P4_SESSION_LEASE_REFRESH_MS = 4_000;
const P4_DEVICE_SESSION_LIMIT = 8;
const P4_AGENT_CARD_LABELS = Object.freeze({
  codex: "CODEX",
  "claude-code": "CLAUDE",
  workbuddy: "WORKBUDDY",
  "deepseek-harness": "DEEPSEEK",
  mimocode: "MIMOCODE",
  openclaw: "OPENCLAW",
  antigravity: "ANTIGRAVITY",
  "gemini-app": "GEMINI",
});

export function createMissingSessionNoticeGate() {
  let lastContext = null;
  let lastEventAt = -Infinity;
  return {
    allow(context, now = performance.now()) {
      const allowed = context !== lastContext || now - lastEventAt >= 5_000;
      // Update on every event, so a held/floating input cannot keep producing
      // warnings. A new attempt after five quiet seconds can notify again.
      lastContext = context;
      lastEventAt = now;
      return allowed;
    },
    reset() {
      lastContext = null;
      lastEventAt = -Infinity;
    },
  };
}

function normalizeText(value) {
  return typeof value === "string" ? value.trim() : "";
}

function clampUtf8Text(value, maxBytes) {
  let output = "";
  for (const char of String(value || "")) {
    if (new TextEncoder().encode(output + char).length > maxBytes) break;
    output += char;
  }
  return output;
}

export function cycleVoiceSessionId(currentSessionId, sessions, direction) {
  const sessionIds = [...new Set((Array.isArray(sessions) ? sessions : [])
    .map((session) => normalizeText(session?.id))
    .filter(Boolean))];
  if (!sessionIds.length) return "auto";
  const normalizedCurrent = normalizeText(currentSessionId);
  const currentIndex = normalizedCurrent && normalizedCurrent !== "auto"
    ? sessionIds.indexOf(normalizedCurrent)
    : 0;
  if (currentIndex < 0) return sessionIds[0];
  if (sessionIds.length === 1) return sessionIds[0];
  return sessionIds[
    (currentIndex + (direction < 0 ? -1 : 1) + sessionIds.length) % sessionIds.length
  ];
}

// The firmware keeps a complete cross-Agent card queue so that messages from
// every enabled Agent remain visible. Directional input, however, must stay
// inside the Agent currently focused by the dashboard; firmware's optimistic
// global cursor is reconciled by the binding written after this decision.
export function sessionsForP4AgentSwitch(sessions, agentId) {
  const normalizedAgentId = normalizeText(agentId);
  if (!normalizedAgentId) return [];
  return (Array.isArray(sessions) ? sessions : []).filter(
    (session) => normalizeText(session?.agentId) === normalizedAgentId,
  );
}

export function p4SessionSwitchTarget(currentSessionId, sessions, agentId, direction) {
  return cycleVoiceSessionId(
    currentSessionId,
    sessionsForP4AgentSwitch(sessions, agentId),
    direction,
  );
}

function isRedundantAgentTitle(title, agentId, agentLabel) {
  const norm = (value) => normalizeText(value).toLowerCase().replace(/[\s\-_·]+/g, "");
  const t = norm(title);
  if (!t) return true;
  const redundant = new Set(
    [
      agentId,
      agentLabel,
      `${agentLabel}会话`,
      `${agentId}会话`,
      "antigravity",
      "antigravity会话",
      "workbuddy",
      "workbuddy会话",
      "geminiapp",
      "geminiapp会话",
      "gemini",
      "deepseekharness",
      "deepseek",
      "codex",
      "codex会话",
      "claude",
      "claudecode",
      "claude会话",
      "mimocode",
      "mimocode会话",
      "openclaw",
      "openclaw会话",
      "会话",
    ].map(norm).filter(Boolean),
  );
  return redundant.has(t);
}

function basenameFromCwd(cwd) {
  const cleaned = normalizeText(cwd).replace(/[\\/]+$/, "");
  if (!cleaned) return "";
  const parts = cleaned.split(/[\\/]/).filter(Boolean);
  return parts[parts.length - 1] || "";
}

export function formatDeviceSessionTitle(session, fallbackSessionId = "") {
  const rawTitle = p4SessionDisplayTitle(session);
  const agentId = normalizeText(session?.agentId).toLowerCase();
  const agentLabel = P4_AGENT_CARD_LABELS[agentId] || agentId.toUpperCase();
  const title = isRedundantAgentTitle(rawTitle, agentId, agentLabel)
    ? basenameFromCwd(session?.cwd)
    : rawTitle;
  if (title) return agentLabel ? `${agentLabel} · ${title}` : title;
  const sessionId = normalizeText(session?.sourceSessionId) || normalizeText(session?.id) || normalizeText(fallbackSessionId);
  const fallback = sessionId && sessionId !== "auto" ? `会话 ${sessionId.slice(0, 8)}` : "";
  if (agentLabel && fallback) return `${agentLabel} · ${fallback}`;
  return agentLabel || fallback;
}

export function p4SessionBindingTarget(session, fallbackAgentId = "") {
  return {
    agentId: normalizeText(session?.agentId) || normalizeText(fallbackAgentId),
    sessionId: normalizeText(session?.sourceSessionId) || normalizeText(session?.id),
  };
}

export function isDeviceSessionTargetUnique(selectedSession, sessions) {
  const selectedTitle = formatDeviceSessionTitle(selectedSession);
  if (!selectedTitle) return false;
  const titleMatches = (Array.isArray(sessions) ? sessions : []).filter(
    (session) => formatDeviceSessionTitle(session) === selectedTitle,
  );
  if (titleMatches.length <= 1) return true;
  const selectedCwd = normalizeText(selectedSession?.cwd);
  if (!selectedCwd) return false;
  return titleMatches.filter(
    (session) => normalizeText(session?.cwd) === selectedCwd,
  ).length === 1;
}

export function formatDeviceSessionContent(session, title = "", limit = 383) {
  if (normalizeText(session?.state).toLowerCase() === "stopped") return "已停止";
  const liveContent = normalizeText(session?.displayContent);
  if (liveContent) return limit ? clampUtf8Text(liveContent, limit) : liveContent;
  if (hasVerifiedUnknownActivity(session)) return "运行中 · 具体阶段未确认";
  const summary = normalizeText(session?.summary);
  if (!summary || summary.startsWith("<recommended_plugins>")) return "";
  if (limit && summary === normalizeText(title)) return "";
  return limit ? clampUtf8Text(summary, limit) : summary;
}

export function useP4SessionSync({
  enabled,
  boardDeviceId,
  agentId,
  usbConnected,
  usbConnectionId = "",
  usbBootId = "",
  displayEnabled,
  sessions,
  routingSessions,
  sessionsLoaded,
  unreadOtherAgents = 0,
  dismissedSessions,
  onDismissSessions,
  onAgentChange,
  formatSessionOption,
  push,
}) {
  const [selection, setSelection] = useState({ sessionId: "auto", selectedAt: 0 });
  const [bindingSyncRevision, requestBindingSync] = useReducer(
    (revision) => revision + 1,
    0,
  );
  const pendingNoticeRef = useRef(null);
  const missingSessionNoticeRef = useRef(null);
  if (!missingSessionNoticeRef.current) {
    missingSessionNoticeRef.current = createMissingSessionNoticeGate();
  }
  const bindingQueueRef = useRef(Promise.resolve());
  const bindingScope = useMemo(() => ({}), [enabled, boardDeviceId, agentId, usbConnected, usbConnectionId, usbBootId]);
  const bindingScopeRef = useRef(bindingScope);
  bindingScopeRef.current = bindingScope;
  useEffect(() => {
    bindingScopeRef.current = bindingScope;
    return () => { if (bindingScopeRef.current === bindingScope) bindingScopeRef.current = null; };
  }, [bindingScope]);
  const sessionId = selection.sessionId;

  const visibleSessions = useMemo(() => (
    sessionsForP4AgentSwitch(sessions, agentId).filter((session) => {
      const id = normalizeText(session?.id);
      return !id || dismissedSessions?.[id] !== p4SessionActivitySignature(session);
    })
  ), [dismissedSessions, sessions, agentId]);
  const selectableSessions = useMemo(
    () => displayEnabled ? visibleSessions : [],
    [displayEnabled, visibleSessions],
  );
  const switchCandidates = useMemo(
    () => sessionsForP4AgentSwitch(selectableSessions, agentId),
    [agentId, selectableSessions],
  );
  const explicitDshSessionRequired = agentId === "deepseek-harness" && (!sessionId || sessionId === "auto");
  const agentRoutingSessions = sessionsForP4AgentSwitch(routingSessions, agentId);
  const autoRoutingSession = explicitDshSessionRequired ? null : selectableSessions[0] || agentRoutingSessions[0] || null;
  const selectedRoutingSession = (sessionId === "auto"
    ? autoRoutingSession
    : agentRoutingSessions.find(
      (session) => normalizeText(session?.id) === normalizeText(sessionId),
    )) || null;
  const selectedVisibleSession = sessionId === "auto"
    ? (explicitDshSessionRequired ? null : selectableSessions[0] || null)
    : selectableSessions.find(
      (session) => normalizeText(session?.id) === normalizeText(sessionId),
    ) || null;
  const selectedTargetSession = selectedRoutingSession || selectedVisibleSession;
  const selectedSessionTitle = selectedTargetSession
    ? formatDeviceSessionTitle(selectedTargetSession, sessionId)
    : "";
  const selectedDeviceSessionTitle = selectedVisibleSession
    ? formatDeviceSessionTitle(selectedVisibleSession, sessionId)
    : "";
  const selectedSessionCwd = normalizeText(selectedTargetSession?.cwd);
  const selectedSessionTitleUnique = isDeviceSessionTargetUnique(
    selectedTargetSession,
    routingSessions,
  );
  const selectedBindingTarget = p4SessionBindingTarget(selectedTargetSession, agentId);
  const bindingAgentId = selectedBindingTarget.agentId || normalizeText(agentId);
  const bindingSessionId = selectedBindingTarget.sessionId;
  const selectedSessionIndex = selectedVisibleSession
    ? selectableSessions.findIndex((session) => session === selectedVisibleSession) + 1
    : 0;
  const fullContent = formatDeviceSessionContent(selectedVisibleSession, p4SessionDisplayTitle(selectedVisibleSession), 0);
  const messageParts = useMemo(() => {
    const parts = splitLongMessage(fullContent, 383);
    if (parts.truncated) parts.chunks.push("（内容超过上限，后续已截断）");
    return parts;
  }, [fullContent]);
  const messageRevision = useMemo(() => longMessageRevision(fullContent), [fullContent]);
  const messageOwner = JSON.stringify([boardDeviceId, bindingAgentId, bindingSessionId, normalizeText(selectedVisibleSession?.id)]);
  const [messageCursor, setMessageCursor] = useState({ owner: "", content: "", index: 0, tail: false });
  const messageIndex = messageCursor.owner === messageOwner && messageCursor.content === fullContent
    ? Math.min(messageCursor.index, Math.max(0, messageParts.chunks.length - 1)) : 0;
  const messageRef = useRef(null);
  messageRef.current = { owner: messageOwner, content: fullContent, index: messageIndex,
    count: messageParts.chunks.length, revision: messageRevision, sessionId: clampUtf8Text(bindingSessionId || "auto", 127) };
  const deviceSessions = useMemo(() => selectableSessions.map((session) => {
    const title = formatDeviceSessionTitle(session);
    const sourceTitle = p4SessionDisplayTitle(session);
    return {
      id: clampUtf8Text(normalizeText(session?.id), 127),
      title: clampUtf8Text(title, 191),
      cwd: clampUtf8Text(normalizeText(session?.cwd), 2048),
      content: session === selectedVisibleSession
        ? (messageParts.chunks[messageIndex] || "")
        : formatDeviceSessionContent(session, sourceTitle),
      // Device's generic active visual is not a claimed lifecycle stage. The
      // source row remains state=unknown with its independent live evidence.
      state: hasVerifiedUnknownActivity(session) ? "working" : normalizeText(session?.state).toLowerCase() || "idle",
      transitionRevision: deviceSessionTransitionRevision(session),
      terminalUntilMs: deviceSessionTerminalUntilMs(session),
    };
  }), [selectableSessions, selectedVisibleSession, messageParts, messageIndex]);
  const deviceSessionsSignature = JSON.stringify(deviceSessions);
  const activeSessionIds = useMemo(
    () => filterActiveDeviceSessions(selectableSessions)
      .slice(0, P4_DEVICE_SESSION_LIMIT)
      .map((session) => clampUtf8Text(normalizeText(session?.id), 127))
      .filter(Boolean),
    [selectableSessions],
  );
  const activeSessionIdsSignature = JSON.stringify(activeSessionIds);
  const cardsEnabled = displayEnabled && deviceSessions.length > 0;

  const onSessionChange = useCallback((nextSessionId) => {
    const value = nextSessionId || "auto";
    setSelection({
      sessionId: value,
      selectedAt: value === "auto" ? 0 : Date.now(),
    });
  }, []);

  useEffect(() => {
    setSelection({ sessionId: "auto", selectedAt: 0 });
    pendingNoticeRef.current = null;
  }, [boardDeviceId]);

  useEffect(() => {
    if (!enabled || !boardDeviceId || !bindingAgentId) return undefined;
    const timer = setInterval(requestBindingSync, P4_SESSION_LEASE_REFRESH_MS);
    return () => clearInterval(timer);
  }, [bindingAgentId, boardDeviceId, enabled]);

  useEffect(() => {
    if (sessionId === "auto") return undefined;
    const selectedStillExists = switchCandidates.some(
      (session) => normalizeText(session?.id) === normalizeText(sessionId),
    );
    if (!selectedStillExists) {
      onSessionChange("auto");
      return undefined;
    }
    if (bindingAgentId === "deepseek-harness") return undefined;
    const elapsed = Date.now() - selection.selectedAt;
    const delay = Math.max(0, P4_MANUAL_SESSION_TIMEOUT_MS - elapsed);
    const timer = setTimeout(() => onSessionChange("auto"), delay);
    return () => clearTimeout(timer);
  }, [bindingAgentId, onSessionChange, selection.selectedAt, sessionId, switchCandidates]);

  useEffect(() => {
    if (!enabled || !boardDeviceId || !bindingAgentId) return;
    const pendingNotice = pendingNoticeRef.current;
    const matchedNotice = pendingNotice?.sessionId === sessionId ? pendingNotice : null;
    const notice = matchedNotice?.message || "";
    const confirmedEmptyQueue = sessionsLoaded && selectableSessions.length === 0;
    if (
      ["codex", "claude-code"].includes(bindingAgentId)
      && !selectedRoutingSession
      && !confirmedEmptyQueue
    ) return;
    const autoFollow = sessionId === "auto" && Boolean(selectedRoutingSession);
    const requestedSessionId = autoFollow
      ? bindingSessionId
      : sessionId === "auto" ? "auto" : bindingSessionId || sessionId;
    if (matchedNotice) pendingNoticeRef.current = null;
    const isCurrent = () => bindingScopeRef.current === bindingScope;
    const bindingPromise = enqueueP4SessionBinding(bindingQueueRef.current, isCurrent,
      () => invoke("set_p4_session_binding", {
        input: {
          boardDeviceId,
          agentId: bindingAgentId,
          expectedConnectionId: usbConnectionId,
          expectedBootId: usbBootId,
          sessionId: requestedSessionId,
          autoFollow,
          sessionTitle: selectedSessionTitle,
          deviceTitle: selectedDeviceSessionTitle,
          sessionCwd: selectedSessionCwd,
          sessionTitleUnique: selectedSessionTitleUnique,
          locateDesktop: Boolean(matchedNotice),
          sessionIndex: selectedSessionIndex,
          sessionCount: selectableSessions.length,
          sessions: buildP4DeviceSessionTransportPayload(deviceSessions),
          activeSessionIds,
          unreadOtherAgents,
          messageRevision,
          messageChunkIndex: messageIndex,
          messageChunkCount: Math.max(1, messageParts.chunks.length),
          messageChunkTail: messageCursor.owner === messageOwner && messageCursor.content === fullContent && messageCursor.tail,
          messageTruncated: messageParts.truncated,
          displayEnabled: cardsEnabled,
          notice,
        },
      }));
    bindingQueueRef.current = bindingPromise.catch(() => undefined);
    bindingPromise
      .then((result) => {
        if (!isCurrent() || !result) return;
        const resultSessionId = normalizeText(result?.sessionId) || "auto";
        if (resultSessionId !== requestedSessionId || !matchedNotice) return;
        const location = normalizeText(result?.desktopLocation).toLowerCase();
        const locationError = normalizeText(result?.desktopLocationError);
        const desktopAgentLabel = bindingAgentId === "claude-code" ? "Claude" : "ChatGPT（Codex）";
        if (["codex", "claude-code"].includes(bindingAgentId) && location !== "located") {
          push?.({
            tone: "warning",
            title: `会话已切换，${desktopAgentLabel} 定位失败`,
            message: locationError || matchedNotice.sessionLabel,
          });
          return;
        }
        push?.({
          tone: "success",
          title: ["codex", "claude-code"].includes(bindingAgentId)
            ? `${matchedNotice.title}并定位`
            : matchedNotice.title,
          message: matchedNotice.sessionLabel,
        });
      })
      .catch((error) => {
        if (!isCurrent()) return;
        console.warn("[p4] failed to update target session", error);
        if (matchedNotice) {
          push?.({ tone: "error", title: "会话切换失败", message: String(error) });
        }
      });
  }, [
    activeSessionIdsSignature,
    bindingAgentId,
    bindingSessionId,
    bindingScope,
    bindingSyncRevision,
    boardDeviceId,
    cardsEnabled,
    deviceSessionsSignature,
    messageIndex, messageParts, messageCursor, messageOwner, messageRevision, fullContent,
    enabled,
    push,
    selectableSessions.length,
    selectedDeviceSessionTitle,
    selectedRoutingSession,
    selectedSessionCwd,
    selectedSessionIndex,
    selectedSessionTitle,
    selectedSessionTitleUnique,
    sessionId,
    sessionsLoaded,
    usbConnected,
    usbConnectionId,
    usbBootId,
    unreadOtherAgents,
  ]);

  const listenerStateRef = useRef(null);
  listenerStateRef.current = {
    agentId,
    formatSessionOption,
    onAgentChange,
    onDismissSessions,
    onSessionChange,
    push,
    sessionId,
    sessions,
    sessionsLoaded,
    switchCandidates,
  };

  useEffect(() => {
    if (!enabled || !boardDeviceId || !bindingAgentId) return undefined;
    let disposed = false;
    let unlistenSessionSwitch = null;
    let unlistenCurrentVoice = null;

    const setup = async () => {
      unlistenSessionSwitch = await listen("usb-message", (event) => {
        const latest = listenerStateRef.current;
        if (!latest) return;
        const {
          agentId,
          formatSessionOption,
          onAgentChange,
          onDismissSessions,
          onSessionChange,
          push,
          sessionId,
          sessions,
          sessionsLoaded,
          switchCandidates,
        } = latest;
        const envelope = event?.payload && typeof event.payload === "object"
          ? event.payload
          : {};
        if (envelope.topic !== "input/event") return;
        const payload = envelope.payload && typeof envelope.payload === "object"
          ? envelope.payload
          : {};
        if (normalizeText(payload.boardDeviceId) !== boardDeviceId) return;
        const action = normalizeText(payload.action);
        if ((action === "message_page_previous" || action === "message_page_next")
            && payload.handledLocally && payload.messageBoundary) {
          const current = messageRef.current;
          if (!current || normalizeText(payload.sessionId) !== current.sessionId
              || Number(payload.messageRevision) !== current.revision
              || Number(payload.messageChunkIndex) !== current.index) return;
          const next = moveLongMessageChunk(current.index, current.count, action, true);
          if (next === current.index) return;
          // Claim this event immediately; repeated events from the old segment
          // cannot skip segments while the next binding is in flight.
          current.index = next;
          setMessageCursor({ owner: current.owner, content: current.content, index: next,
            tail: action === "message_page_previous" });
          return;
        }
        if (action === "session_clear") {
          const dismissed = {};
          for (const session of sessions || []) {
            const id = normalizeText(session?.id);
            if (id) dismissed[id] = p4SessionActivitySignature(session);
          }
          pendingNoticeRef.current = null;
          onDismissSessions?.(dismissed);
          push?.({
            tone: "success",
            title: "主页会话已清空",
            message: "新会话或新活动会自动重新显示。",
          });
          return;
        }
        const direction = action === "session_next"
          ? 1
          : action === "session_previous"
            ? -1
            : 0;
        if (!direction) return;

        // The board advances its offline-friendly cursor through all cards
        // before emitting this event. Do not let that optimistic global ID
        // select a different Agent: the dashboard's focused Agent defines the
        // direction scope and the following binding synchronizes it back.
        const nextSessionId = p4SessionSwitchTarget(
          sessionId,
          switchCandidates,
          agentId,
          direction,
        );
        if (nextSessionId === "auto") {
          if (!missingSessionNoticeRef.current.allow(JSON.stringify([boardDeviceId, agentId]))) return;
          push?.({
            tone: "warning",
            title: "没有可切换的会话",
            message: sessionsLoaded
              ? "当前 Agent 暂无可切换的会话。"
              : "请等待当前 Agent 的会话列表加载完成。",
            ttl: 3_000,
          });
          return;
        }
        missingSessionNoticeRef.current.reset();
        pendingNoticeRef.current = {
          sessionId: nextSessionId,
          message: direction > 0 ? "已切换到下一个会话" : "已切换到上一个会话",
          title: direction > 0 ? "已切换到下一个会话" : "已切换到上一个会话",
          sessionLabel: formatSessionOption?.(
            switchCandidates.find(
              (session) => normalizeText(session?.id) === nextSessionId,
            ),
          ) || "",
        };
        const nextSession = switchCandidates.find(
          (session) => normalizeText(session?.id) === normalizeText(nextSessionId),
        );
        if (normalizeText(nextSession?.agentId)) onAgentChange?.(nextSession.agentId);
        onSessionChange(nextSessionId);
        requestBindingSync();
      });
      unlistenCurrentVoice = await listen("voice-transcript", (event) => {
        const latest = listenerStateRef.current;
        if (!latest) return;
        const payload = event?.payload && typeof event.payload === "object"
          ? event.payload
          : {};
        if (normalizeText(payload.boardDeviceId) !== boardDeviceId) return;
        if (normalizeText(payload.agentId) !== bindingAgentId) return;
        if (normalizeText(payload.phase).toLowerCase() !== "submitted") return;
        if (normalizeText(payload.sessionId).toLowerCase() !== "current") return;

        // The foreground Agent session has just received the confirmed turn.
        // Release a stale manual device-card lease so the refreshed newest
        // session becomes the selected bubble instead of jumping back later.
        pendingNoticeRef.current = null;
        latest.onSessionChange("auto");
        requestBindingSync();
      });
      if (disposed) {
        unlistenSessionSwitch?.();
        unlistenCurrentVoice?.();
      }
    };

    setup().catch((error) => {
      console.warn("[device] failed to listen for session or voice routing events", error);
    });
    return () => {
      disposed = true;
      unlistenSessionSwitch?.();
      unlistenCurrentVoice?.();
    };
  }, [
    bindingAgentId,
    boardDeviceId,
    enabled,
  ]);

  return {
    sessionId,
    sessions: Array.isArray(sessions) ? sessions : [],
    routingSessions: Array.isArray(routingSessions) ? routingSessions : [],
    sessionsLoaded,
    selectedRoutingSession,
    selectableSessions,
    onSessionChange,
  };
}
