"use strict";
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { BaseAdapter } = require("./base");

class GeminiAppAdapter extends BaseAdapter {
  constructor(options = {}) {
    super({ agentId: "gemini-app", log: options.log });
    this.homeDir = options.homeDir || os.homedir();
  }

  async isAvailable() {
    const apps = process.platform === "darwin"
      ? [
          "/Applications/Gemini.app",
          path.join(this.homeDir, "Applications", "Gemini.app"),
        ]
      : [];
    const installed = apps.some((p) => fs.existsSync(p));
    return {
      ready: installed,
      reason: installed
        ? "支持 macOS 按键语音输入，并通过本地 Hachimo MCP 推送设备气泡与提问框"
        : "未检测到 Gemini.app",
    };
  }

  async listSessions() {
    return [];
  }

  async openNew() {
    throw new Error("请在 Gemini App 中新建对话");
  }

  async *inject() {
    yield {
      kind: "error",
      code: "AGENT_INPUT_UNSUPPORTED",
      message: "Gemini App 语音输入使用 macOS 当前光标焦点写入，不支持后台会话注入。",
    };
  }
}

module.exports = { GeminiAppAdapter };
