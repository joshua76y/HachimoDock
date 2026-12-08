#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const crypto = require("node:crypto");
const { postStateToRunningServer } = require("./server-config");
const {
  requestAntigravityDecision,
  requestAntigravityQuestion,
} = require("./workbuddy-permission-client");

function defaultSocketPath() {
  return process.env.HACHIMO_BRIDGE_SOCK || path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock");
}

const MAX_QUESTIONS = 3;
const MIN_OPTIONS = 2;
const MAX_OPTIONS = 6;
const MAX_HEADER_BYTES = 128;
const MAX_QUESTION_BYTES = 1024;
const MAX_LABEL_BYTES = 192;
const MAX_DESCRIPTION_BYTES = 512;
const MAX_TRANSCRIPT_HEAD_BYTES = 16 * 1024;
const MAX_TRANSCRIPT_TAIL_BYTES = 64 * 1024;

function cleanLine(value, maxBytes) {
  if (typeof value !== "string") return "";
  const compact = value.replace(/[\r\n\t]+/g, " ").replace(/\s{2,}/g, " ").trim();
  const stripped = [...compact].filter((ch) => ch.codePointAt(0) >= 0x20 && ch.codePointAt(0) !== 0x7f).join("");
  if (Buffer.byteLength(stripped, "utf8") <= maxBytes) return stripped;
  let out = "";
  let bytes = 0;
  for (const ch of stripped) {
    const len = Buffer.byteLength(ch, "utf8");
    if (bytes + len > maxBytes) break;
    out += ch;
    bytes += len;
  }
  return out.trim();
}

function cleanDisplayText(value, maxChars = 240) {
  if (typeof value !== "string") return "";
  const stripped = value
    .replace(/```[\s\S]*?```/g, " [代码] ")
    .replace(/`([^`]+)`/g, "$1")
    .replace(/\[([^\]]+)\]\([^)]+\)/g, "$1")
    .replace(/[#>*_~]/g, " ")
    .replace(/[\r\n\t]+/g, " ")
    .replace(/\s{2,}/g, " ")
    .trim();
  if (!stripped) return "";
  return stripped.length > maxChars ? `${stripped.slice(0, maxChars - 1)}…` : stripped;
}

function stripUserRequestTags(raw) {
  if (typeof raw !== "string") return "";
  const match = raw.match(/<USER_REQUEST>\s*([\s\S]*?)\s*<\/USER_REQUEST>/i);
  const inner = match ? match[1] : raw.replace(/<(?:ADDITIONAL_METADATA|USER_SETTINGS_CHANGE|CONTEXT_SUMMARY)>[\s\S]*?<\/(?:ADDITIONAL_METADATA|USER_SETTINGS_CHANGE|CONTEXT_SUMMARY)>/gi, "");
  return cleanDisplayText(inner, 48);
}

function extractConversationTitle(transcriptPath, fallbackUserInput, cwd) {
  if (typeof transcriptPath === "string" && transcriptPath.trim()) {
    try {
      const stat = fs.statSync(transcriptPath);
      if (stat.isFile() && stat.size > 0) {
        const readSize = Math.min(stat.size, MAX_TRANSCRIPT_HEAD_BYTES);
        const buffer = Buffer.alloc(readSize);
        const fd = fs.openSync(transcriptPath, "r");
        try {
          fs.readSync(fd, buffer, 0, readSize, 0);
        } finally {
          fs.closeSync(fd);
        }
        const lines = buffer.toString("utf8").split(/\r?\n/).filter((line) => line.trim().startsWith("{"));
        for (const line of lines) {
          try {
            const entry = JSON.parse(line);
            const isUser = entry?.type === "USER_INPUT"
              || entry?.source === "USER_EXPLICIT"
              || String(entry?.role || "").toLowerCase() === "user";
            if (!isUser) continue;
            const rawText = typeof entry.content === "string"
              ? entry.content
              : (typeof entry.text === "string" ? entry.text : "");
            const title = stripUserRequestTags(rawText);
            if (title) return title;
          } catch {
            // Ignore malformed or truncated line
          }
        }
      }
    } catch {
      // Missing transcript is non-fatal
    }
  }
  const fromInput = stripUserRequestTags(fallbackUserInput);
  if (fromInput) return fromInput;
  if (typeof cwd === "string" && cwd.trim()) {
    const base = path.basename(cwd.trim().replace(/[\\/]+$/, ""));
    if (base) return cleanDisplayText(base, 48);
  }
  return "";
}

function textFromMessageEntry(entry) {
  if (!entry || typeof entry !== "object") return "";
  if (entry.type === "GENERIC" || entry.type === "USER_INPUT" || entry.type === "SYSTEM_MESSAGE") return "";
  const isPlannerResponse = entry.source === "MODEL" && entry.type === "PLANNER_RESPONSE";
  const role = String(entry.role || entry.author || entry.speaker || entry.type || "").toLowerCase();
  const isAssistant = isPlannerResponse || role.includes("assistant") || role.includes("model") || role.includes("agent");
  if (!isAssistant) return "";

  const candidates = [
    entry.text,
    entry.content,
    entry.response,
    entry.output,
    entry.message && typeof entry.message === "object" ? entry.message.content : entry.message,
    entry.message && typeof entry.message === "object" ? entry.message.text : "",
  ];
  for (const candidate of candidates) {
    if (typeof candidate === "string" && candidate.trim()) {
      return cleanDisplayText(candidate);
    }
    if (Array.isArray(candidate)) {
      const joined = candidate
        .map((part) => {
          if (typeof part === "string") return part;
          if (part && typeof part === "object") {
            if (typeof part.text === "string") return part.text;
            if (typeof part.content === "string") return part.content;
          }
          return "";
        })
        .filter(Boolean)
        .join(" ");
      if (joined.trim()) return cleanDisplayText(joined);
    }
  }
  if (Array.isArray(entry.parts)) {
    const joined = entry.parts
      .map((part) => (part && typeof part === "object" && typeof part.text === "string" ? part.text : ""))
      .filter(Boolean)
      .join(" ");
    if (joined.trim()) return cleanDisplayText(joined);
  }
  return "";
}

function extractLastAssistantReply(transcriptPath) {
  if (typeof transcriptPath !== "string" || !transcriptPath.trim()) return "";
  try {
    const stat = fs.statSync(transcriptPath);
    if (!stat.isFile() || stat.size <= 0) return "";
    const readSize = Math.min(stat.size, MAX_TRANSCRIPT_TAIL_BYTES);
    const buffer = Buffer.alloc(readSize);
    const fd = fs.openSync(transcriptPath, "r");
    try {
      fs.readSync(fd, buffer, 0, readSize, stat.size - readSize);
    } finally {
      fs.closeSync(fd);
    }
    const lines = buffer.toString("utf8").split(/\r?\n/).filter((line) => line.trim().startsWith("{"));
    for (let i = lines.length - 1; i >= 0; i--) {
      try {
        const entry = JSON.parse(lines[i]);
        const text = textFromMessageEntry(entry);
        if (text) return text;
      } catch {
        // Ignore truncated first line or malformed line
      }
    }
  } catch {
    // Missing or unreadable transcript is non-fatal
  }
  return "";
}

function normalizeAskQuestions(rawQuestions) {
  if (!Array.isArray(rawQuestions) || rawQuestions.length === 0 || rawQuestions.length > MAX_QUESTIONS) {
    return null;
  }
  const normalized = [];
  const seenQuestions = new Set();
  for (let i = 0; i < rawQuestions.length; i++) {
    const item = rawQuestions[i];
    if (!item || typeof item !== "object") return null;
    const questionText = cleanLine(item.question || item.prompt || "", MAX_QUESTION_BYTES);
    if (!questionText || seenQuestions.has(questionText)) return null;
    seenQuestions.add(questionText);

    const rawOptions = Array.isArray(item.options) ? item.options : [];
    if (rawOptions.length < MIN_OPTIONS || rawOptions.length > MAX_OPTIONS) return null;
    const options = [];
    const seenLabels = new Set();
    for (const opt of rawOptions) {
      let label = "";
      let description = "";
      if (typeof opt === "string") {
        label = cleanLine(opt, MAX_LABEL_BYTES);
      } else if (opt && typeof opt === "object") {
        label = cleanLine(opt.label || opt.title || opt.value || "", MAX_LABEL_BYTES);
        description = cleanLine(opt.description || "", MAX_DESCRIPTION_BYTES);
      }
      if (!label || seenLabels.has(label)) return null;
      seenLabels.add(label);
      options.push({ label, description });
    }

    const header = cleanLine(item.header || "", MAX_HEADER_BYTES);
    const multiSelect = Boolean(item.is_multi_select ?? item.multiSelect ?? item.isMultiSelect);
    normalized.push({
      id: `q${i}`,
      header,
      question: questionText,
      options,
      multiSelect,
    });
  }
  return normalized;
}

function formatDeviceAnswerReason(questions, response) {
  if (!response || !Array.isArray(response.answers)) {
    return "";
  }
  const byId = new Map(response.answers.map((entry) => [entry?.id, entry]));
  const lines = [];
  for (const q of questions) {
    const entry = byId.get(q.id);
    const selected = Array.isArray(entry?.selected)
      ? entry.selected.filter((v) => typeof v === "string" && v.trim())
      : [];
    if (selected.length === 0) return "";
    lines.push(`- ${q.question}: ${selected.join("、")}`);
  }
  return `用户已在 HachimiDock 设备端完成选择，请直接按以下选择继续执行，不要再次调用 ask_question 重复提问：\n${lines.join("\n")}`;
}

function statePayloadForHook(payload, overrides = {}) {
  if (!payload || typeof payload !== "object") return null;
  const hookEvent = overrides.hookEventName || payload.hookEventName || payload.hook_event_name || "";
  const sessionId = typeof payload.conversationId === "string" && payload.conversationId.trim()
    ? payload.conversationId.trim().slice(0, 128)
    : (typeof payload.session_id === "string" && payload.session_id.trim()
      ? payload.session_id.trim().slice(0, 128)
      : "default");
  const cwd = typeof payload.cwd === "string" && payload.cwd.trim()
    ? payload.cwd.trim()
    : (Array.isArray(payload.workspacePaths) && typeof payload.workspacePaths[0] === "string"
      ? payload.workspacePaths[0]
      : "");
  const toolName = typeof payload.toolCall?.name === "string" ? payload.toolCall.name : "";

  let state = overrides.state || "";
  let event = hookEvent;
  let displayContent = overrides.displayContent || "";

  if (!state) {
    switch (hookEvent) {
      case "SessionStart":
        state = "idle";
        displayContent = "Antigravity 已就绪";
        break;
      case "PreInvocation":
        state = "working";
        event = "UserPromptSubmit";
        displayContent = cleanDisplayText(payload.lastUserInput, 120) || "正在思考";
        break;
      case "PreToolUse":
        state = "working";
        displayContent = toolName ? `正在调用 ${toolName}` : "正在执行工具";
        break;
      case "PostToolUse":
        state = payload.error ? "error" : "working";
        displayContent = payload.error ? "工具执行出错" : (toolName ? `已完成 ${toolName}` : "正在继续");
        break;
      case "PostInvocation":
        state = "working";
        displayContent = "正在整理结果";
        break;
      case "Stop": {
        const isError = Boolean(payload.error) || String(payload.terminationReason || "").toLowerCase().includes("error");
        state = isError ? "error" : "done";
        displayContent = isError
          ? cleanDisplayText(String(payload.error || "执行出错"), 160)
          : (extractLastAssistantReply(payload.transcriptPath) || "任务已完成");
        break;
      }
      default:
        return null;
    }
  }

  const realTitle = extractConversationTitle(payload.transcriptPath, payload.lastUserInput, cwd);
  return {
    agent_id: "antigravity",
    session_id: sessionId,
    event,
    state,
    session_title: realTitle || "Antigravity 会话",
    session_title_explicit: Boolean(realTitle),
    ...(cwd ? { cwd } : {}),
    ...(toolName ? { tool_name: toolName } : {}),
    ...(displayContent ? { display_content: displayContent } : {}),
  };
}

function postStateAsync(body, options = {}) {
  return new Promise((resolve) => {
    if (!body) {
      resolve(false);
      return;
    }
    const postFn = options.postState || postStateToRunningServer;
    postFn(JSON.stringify(body), { timeoutMs: options.stateTimeoutMs || 120 }, () => resolve(true));
  });
}

function shouldGateRunCommand(toolCall, env = process.env) {
  if (!toolCall || toolCall.name !== "run_command") return false;
  const args = toolCall.args && typeof toolCall.args === "object" ? toolCall.args : {};
  const commandLine = typeof args.CommandLine === "string" ? args.CommandLine.trim() : "";
  if (!commandLine) return false;
  return args.BypassSandbox === true || env.HACHIMI_AG_APPROVE_ALL_COMMANDS === "1";
}

async function handleAntigravityHook(payload, options = {}) {
  const hookEvent = payload?.hookEventName || payload?.hook_event_name || options.fallbackEvent || "";
  const socketPath = options.socketPath || defaultSocketPath();
  const env = options.env || process.env;

  if (hookEvent === "PreToolUse") {
    const toolCall = payload?.toolCall && typeof payload.toolCall === "object" ? payload.toolCall : null;
    const rawSessionId = typeof payload?.conversationId === "string" && payload.conversationId.trim()
      ? payload.conversationId.trim()
      : typeof payload?.session_id === "string" && payload.session_id.trim()
        ? payload.session_id.trim()
        : "";
    const sessionId = rawSessionId ? rawSessionId.slice(0, 128) : "default";
    const callId = typeof toolCall?.id === "string" && toolCall.id.trim()
      ? toolCall.id.trim().slice(0, 128)
      : `ag-${crypto.randomBytes(6).toString("hex")}`;

    if (toolCall?.name === "ask_question") {
      const questions = normalizeAskQuestions(toolCall.args?.questions);
      if (questions) {
        await postStateAsync(
          statePayloadForHook(payload, {
            hookEventName: "PreToolUse",
            state: "waiting_user",
            displayContent: questions[0].question,
          }),
          options,
        );
        const askFn = options.requestQuestion || requestAntigravityQuestion;
        const response = await askFn(
          socketPath,
          { sessionId, callId, questions },
          options.timeoutMs || 95000,
        );
        const reason = formatDeviceAnswerReason(questions, response);
        if (reason) {
          return { decision: "deny", reason };
        }
      }
      return { decision: "allow" };
    }

    if (shouldGateRunCommand(toolCall, env)) {
      const args = toolCall.args || {};
      const cmdPreview = cleanDisplayText(args.CommandLine || "", 120);
      await postStateAsync(
        statePayloadForHook(payload, {
          hookEventName: "PreToolUse",
          state: "waiting_user",
          displayContent: cmdPreview ? `等待授权: ${cmdPreview}` : "等待命令授权",
        }),
        options,
      );
      const decideFn = options.requestDecision || requestAntigravityDecision;
      const cwd = typeof payload?.cwd === "string" && payload.cwd.trim()
        ? payload.cwd.trim()
        : (Array.isArray(payload?.workspacePaths) && payload.workspacePaths[0]) || "/";
      const result = await decideFn(
        socketPath,
        {
          sessionId,
          callId,
          tool: "run_command",
          cwd,
          inputJson: JSON.stringify({
            CommandLine: cleanLine(args.CommandLine || "", 1400),
            ...(args.BypassSandbox === true ? { BypassSandbox: true } : {}),
          }),
        },
        options.timeoutMs || 95000,
      );
      if (result === "allow") {
        return { decision: "allow" };
      }
      if (result === "deny") {
        return { decision: "deny", reason: "用户在 HachimiDock 设备端拒绝了该命令执行。" };
      }
      return { decision: args.BypassSandbox === true ? "ask" : "allow" };
    }

    await postStateAsync(statePayloadForHook(payload, { hookEventName: "PreToolUse" }), options);
    return { decision: "allow" };
  }

  await postStateAsync(statePayloadForHook(payload, { hookEventName: hookEvent }), options);
  return {};
}

async function main() {
  const fallbackEvent = process.argv[2] || "";
  const chunks = [];
  let bytes = 0;
  let done = false;
  const finish = async (raw) => {
    if (done) return;
    done = true;
    let payload = {};
    try {
      if (raw && raw.trim()) payload = JSON.parse(raw);
    } catch {
      payload = {};
    }
    let output = fallbackEvent === "PreToolUse" ? { decision: "allow" } : {};
    try {
      output = await handleAntigravityHook(payload, { fallbackEvent });
    } catch {
      const eventName = payload?.hookEventName || fallbackEvent;
      const isUnsandboxedRun = eventName === "PreToolUse"
        && payload?.toolCall?.name === "run_command"
        && payload?.toolCall?.args?.BypassSandbox === true;
      output = isUnsandboxedRun
        ? { decision: "ask" }
        : eventName === "PreToolUse"
          ? { decision: "allow" }
          : {};
    }
    process.stdout.write(`${JSON.stringify(output)}\n`, () => {
      process.exit(0);
    });
  };

  const timer = setTimeout(() => { void finish(""); }, 1500);
  process.stdin.on("data", (chunk) => {
    bytes += chunk.length;
    if (bytes > 2 * 1024 * 1024) {
      clearTimeout(timer);
      void finish("");
      return;
    }
    chunks.push(chunk);
  });
  process.stdin.on("error", () => {
    clearTimeout(timer);
    void finish("");
  });
  process.stdin.on("end", () => {
    clearTimeout(timer);
    void finish(Buffer.concat(chunks).toString("utf8"));
  });
}

if (require.main === module) {
  void main();
}

module.exports = {
  cleanLine,
  cleanDisplayText,
  stripUserRequestTags,
  extractConversationTitle,
  extractLastAssistantReply,
  normalizeAskQuestions,
  formatDeviceAnswerReason,
  statePayloadForHook,
  shouldGateRunCommand,
  handleAntigravityHook,
};
