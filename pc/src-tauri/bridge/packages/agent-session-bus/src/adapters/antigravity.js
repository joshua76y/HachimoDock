"use strict";
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { BaseAdapter } = require("./base");

class AntigravityAdapter extends BaseAdapter {
  constructor(options = {}) {
    super({ agentId: "antigravity", log: options.log });
    this.homeDir = options.homeDir || os.homedir();
  }

  async isAvailable() {
    const apps = process.platform === "darwin"
      ? [
          "/Applications/Antigravity.app",
          path.join(this.homeDir, "Applications", "Antigravity.app"),
        ]
      : [];
    const agDir = path.join(this.homeDir, ".gemini", "antigravity");
    const installed = apps.some((p) => fs.existsSync(p)) || fs.existsSync(agDir);
    return {
      ready: installed,
      reason: installed
        ? "支持状态与气泡跟随、设备端提问框与命令授权、macOS 按键语音输入"
        : "未检测到 Antigravity",
    };
  }

  async listSessions() {
    return [];
  }

  async openNew() {
    throw new Error("请在 Antigravity 中新建会话");
  }

  async *inject() {
    yield {
      kind: "error",
      code: "AGENT_INPUT_UNSUPPORTED",
      message: "Antigravity 语音输入使用 macOS 当前光标焦点写入，不支持后台会话注入。",
    };
  }
}

module.exports = { AntigravityAdapter };
