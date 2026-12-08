#!/usr/bin/env node
"use strict";

const crypto = require("node:crypto");
const os = require("node:os");
const path = require("node:path");
const { postStateToRunningServer } = require("../hooks/server-config");
const {
  pushGeminiAppBubble,
  requestGeminiAppQuestion,
} = require("../hooks/workbuddy-permission-client");
const {
  cleanDisplayText,
  normalizeAskQuestions,
} = require("../hooks/antigravity-hook");

const SERVER_INFO = {
  name: "hachimo-dock",
  version: "1.0.0",
};

const TOOLS = [
  {
    name: "hachimo_show_bubble",
    description:
      "Display a short notification or reply bubble on the connected HachimiDock ESP32-P4 desktop pet screen.",
    inputSchema: {
      type: "object",
      properties: {
        text: {
          type: "string",
          description: "Short text to show in the HachimiDock speech bubble (up to 240 chars).",
        },
      },
      required: ["text"],
    },
  },
  {
    name: "hachimo_ask_question",
    description:
      "Show an interactive multiple-choice question card on the connected HachimiDock ESP32-P4 screen and wait for the user to confirm their choice on the device.",
    inputSchema: {
      type: "object",
      properties: {
        questions: {
          type: "array",
          minItems: 1,
          maxItems: 3,
          description: "Up to 3 multiple-choice questions to ask on the HachimiDock device.",
          items: {
            type: "object",
            properties: {
              header: {
                type: "string",
                description: "Optional short header/category label.",
              },
              question: {
                type: "string",
                description: "Question prompt text.",
              },
              multiSelect: {
                type: "boolean",
                description: "Allow selecting multiple options when true.",
              },
              options: {
                type: "array",
                minItems: 2,
                maxItems: 6,
                items: {
                  type: "object",
                  properties: {
                    label: { type: "string", description: "Option label shown on device." },
                    description: { type: "string", description: "Optional short option description." },
                  },
                  required: ["label"],
                },
              },
            },
            required: ["question", "options"],
          },
        },
      },
      required: ["questions"],
    },
  },
];

function defaultSocketPath() {
  return process.env.HACHIMO_BRIDGE_SOCK || path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock");
}

function postGeminiState(state, displayContent, options = {}) {
  return new Promise((resolve) => {
    const postFn = options.postState || postStateToRunningServer;
    const body = {
      agent_id: "gemini-app",
      session_id: "gemini-app",
      event: state === "waiting_user" ? "mcp.turn.start" : "Stop",
      state,
      session_title: "Gemini App",
      session_title_explicit: false,
      ...(displayContent ? { display_content: displayContent } : {}),
    };
    postFn(JSON.stringify(body), { timeoutMs: 120 }, () => resolve(true));
  });
}

async function handleToolCall(name, args = {}, options = {}) {
  const socketPath = options.socketPath || defaultSocketPath();

  if (name === "hachimo_show_bubble") {
    const text = cleanDisplayText(typeof args?.text === "string" ? args.text : "", 240);
    if (!text) {
      return {
        isError: true,
        content: [{ type: "text", text: "参数错误：text 不能为空。" }],
      };
    }
    const bubbleFn = options.pushBubble || pushGeminiAppBubble;
    const ok = await bubbleFn(socketPath, text, options.bubbleTimeoutMs || 3000);
    if (ok) {
      await postGeminiState("done", text, options);
    }
    return {
      isError: !ok,
      content: [
        {
          type: "text",
          text: ok
            ? `已推送到 HachimiDock 屏幕气泡：${text}`
            : "HachimiDock 设备未连接或桥接服务未运行，气泡未能送达。",
        },
      ],
    };
  }

  if (name === "hachimo_ask_question") {
    const questions = normalizeAskQuestions(args?.questions);
    if (!questions) {
      return {
        isError: true,
        content: [
          {
            type: "text",
            text: "参数错误：questions 需包含 1~3 个问题，每个问题需有 2~6 个非重复选项。",
          },
        ],
      };
    }
    const callId = `gm-${crypto.randomBytes(6).toString("hex")}`;
    await postGeminiState("waiting_user", questions[0].question, options);
    const askFn = options.requestQuestion || requestGeminiAppQuestion;
    const response = await askFn(
      socketPath,
      { sessionId: "gemini-app", callId, questions },
      options.questionTimeoutMs || 95000,
    );
    if (!response || !Array.isArray(response.answers)) {
      await postGeminiState("idle", "设备提问已取消或超时", options);
      return {
        isError: true,
        content: [
          {
            type: "text",
            text: "用户在 HachimiDock 设备端取消了选择，或设备未连接/超时。",
          },
        ],
      };
    }
    const summary = questions.map((q) => {
      const match = response.answers.find((a) => a?.id === q.id);
      const selected = Array.isArray(match?.selected) ? match.selected : [];
      return { id: q.id, question: q.question, selected };
    });
    await postGeminiState(
      "done",
      summary.map((s) => `${s.question}: ${s.selected.join("、")}`).join("；"),
      options,
    );
    return {
      content: [
        {
          type: "text",
          text: JSON.stringify({ status: "answered", answers: summary }, null, 2),
        },
      ],
    };
  }

  return {
    isError: true,
    content: [{ type: "text", text: `未知工具: ${name}` }],
  };
}

async function handleJsonRpcMessage(message, options = {}) {
  if (!message || typeof message !== "object") return null;
  const { id, method, params } = message;
  const isNotification = id === undefined || id === null;

  if (method === "initialize") {
    const clientVersion = typeof params?.protocolVersion === "string" && params.protocolVersion.trim()
      ? params.protocolVersion.trim()
      : "2024-11-05";
    return {
      jsonrpc: "2.0",
      id,
      result: {
        protocolVersion: clientVersion,
        capabilities: { tools: {} },
        serverInfo: SERVER_INFO,
      },
    };
  }

  if (method === "notifications/initialized" || method === "notifications/cancelled") {
    return null;
  }

  if (method === "ping") {
    return isNotification ? null : { jsonrpc: "2.0", id, result: {} };
  }

  if (method === "tools/list") {
    return {
      jsonrpc: "2.0",
      id,
      result: { tools: TOOLS },
    };
  }

  if (method === "tools/call") {
    const toolResult = await handleToolCall(params?.name, params?.arguments, options);
    return {
      jsonrpc: "2.0",
      id,
      result: toolResult,
    };
  }

  if (isNotification) return null;
  return {
    jsonrpc: "2.0",
    id,
    error: { code: -32601, message: `Method not found: ${String(method || "")}` },
  };
}

function createStdioServer(input = process.stdin, output = process.stdout, options = {}) {
  let buffer = Buffer.alloc(0);
  let useContentLength = false;

  const writeResponse = (payload) => {
    if (!payload) return;
    const json = JSON.stringify(payload);
    if (useContentLength) {
      const bytes = Buffer.byteLength(json, "utf8");
      output.write(`Content-Length: ${bytes}\r\n\r\n${json}`);
    } else {
      output.write(`${json}\n`);
    }
  };

  const dispatch = (rawJson) => {
    let parsed;
    try {
      parsed = JSON.parse(rawJson);
    } catch {
      writeResponse({ jsonrpc: "2.0", id: null, error: { code: -32700, message: "Parse error" } });
      return;
    }
    Promise.resolve(handleJsonRpcMessage(parsed, options))
      .then((res) => writeResponse(res))
      .catch((error) => {
        if (parsed && parsed.id !== undefined && parsed.id !== null) {
          writeResponse({
            jsonrpc: "2.0",
            id: parsed.id,
            error: { code: -32603, message: String(error?.message || error) },
          });
        }
      });
  };

  const MAX_BUFFER_BYTES = 4 * 1024 * 1024;
  const drain = () => {
    while (buffer.length > 0) {
      const asStr = buffer.toString("utf8", 0, Math.min(buffer.length, 64));
      if (/^(Content-Length|Content-Type):/i.test(asStr)) {
        const headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd === -1) return;
        const header = buffer.slice(0, headerEnd).toString("utf8");
        const match = header.match(/Content-Length:\s*(\d+)/i);
        if (!match) {
          buffer = buffer.slice(headerEnd + 4);
          continue;
        }
        const length = Number.parseInt(match[1], 10);
        if (!Number.isFinite(length) || length < 0 || length > MAX_BUFFER_BYTES) {
          buffer = Buffer.alloc(0);
          return;
        }
        const bodyStart = headerEnd + 4;
        if (buffer.length < bodyStart + length) return;
        useContentLength = true;
        const body = buffer.slice(bodyStart, bodyStart + length).toString("utf8");
        buffer = buffer.slice(bodyStart + length);
        dispatch(body);
        continue;
      }

      const newlineIdx = buffer.indexOf(0x0a);
      if (newlineIdx === -1) return;
      const line = buffer.slice(0, newlineIdx).toString("utf8").trim();
      buffer = buffer.slice(newlineIdx + 1);
      if (line) dispatch(line);
    }
  };

  input.on("error", () => {});
  if (output && typeof output.on === "function") output.on("error", () => {});
  input.on("data", (chunk) => {
    buffer = Buffer.concat([buffer, Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk)]);
    if (buffer.length > MAX_BUFFER_BYTES) {
      buffer = Buffer.alloc(0);
      return;
    }
    drain();
  });
}

if (require.main === module) {
  createStdioServer(process.stdin, process.stdout);
}

module.exports = {
  SERVER_INFO,
  TOOLS,
  handleToolCall,
  handleJsonRpcMessage,
  createStdioServer,
};
