#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

const HOOK_KEY = "hachimidock";

function shellQuote(value) {
  return `'${String(value).replace(/'/g, `'\\''`)}'`;
}

function defaultHooksConfigPath(homeDir = os.homedir()) {
  return path.join(homeDir, ".gemini", "config", "hooks.json");
}

function resolveNodeExecutable(options = {}) {
  if (typeof options.nodePath === "string" && options.nodePath.trim()) {
    return options.nodePath.trim();
  }
  const bundledNode = path.resolve(__dirname, "..", "runtime", process.platform === "win32" ? "node.exe" : "node");
  if (fs.existsSync(bundledNode)) return bundledNode;
  return process.execPath || "node";
}

function resolveHookScriptPath(options = {}) {
  if (typeof options.scriptPath === "string" && options.scriptPath.trim()) {
    return options.scriptPath.trim();
  }
  return path.resolve(__dirname, "antigravity-hook.js");
}

function buildHookCommand(nodePath, scriptPath, eventName) {
  if (process.platform === "win32") {
    return `"${nodePath}" "${scriptPath}" ${eventName}`;
  }
  const fallback = eventName === "PreToolUse" ? '{"decision":"allow"}' : "{}";
  return `if [ -f ${shellQuote(scriptPath)} ]; then ${shellQuote(nodePath)} ${shellQuote(scriptPath)} ${eventName}; else printf '${fallback}\\n'; fi`;
}

function buildAntigravityHookEntry(options = {}) {
  const nodePath = resolveNodeExecutable(options);
  const scriptPath = resolveHookScriptPath(options);
  return {
    enabled: true,
    SessionStart: [
      {
        type: "command",
        command: buildHookCommand(nodePath, scriptPath, "SessionStart"),
        timeout: 5,
      },
    ],
    PreInvocation: [
      {
        type: "command",
        command: buildHookCommand(nodePath, scriptPath, "PreInvocation"),
        timeout: 5,
      },
    ],
    PreToolUse: [
      {
        matcher: "*",
        hooks: [
          {
            type: "command",
            command: buildHookCommand(nodePath, scriptPath, "PreToolUse"),
            timeout: 100,
          },
        ],
      },
    ],
    PostToolUse: [
      {
        matcher: "*",
        hooks: [
          {
            type: "command",
            command: buildHookCommand(nodePath, scriptPath, "PostToolUse"),
            timeout: 5,
          },
        ],
      },
    ],
    Stop: [
      {
        type: "command",
        command: buildHookCommand(nodePath, scriptPath, "Stop"),
        timeout: 5,
      },
    ],
  };
}

function syncAntigravityHooks(options = {}) {
  const configPath = options.configPath || defaultHooksConfigPath(options.homeDir);
  const configDir = path.dirname(configPath);
  const geminiRoot = path.dirname(configDir);

  if (!options.force && !fs.existsSync(geminiRoot)) {
    return { status: "skipped", reason: "gemini_dir_missing", configPath };
  }

  let existing = {};
  if (fs.existsSync(configPath)) {
    try {
      const parsed = JSON.parse(fs.readFileSync(configPath, "utf8"));
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
        existing = parsed;
      }
    } catch (error) {
      return { status: "error", reason: `invalid_hooks_json: ${error.message}`, configPath };
    }
  }

  const nextEntry = buildAntigravityHookEntry(options);
  const previousJson = JSON.stringify(existing[HOOK_KEY] || null);
  const nextJson = JSON.stringify(nextEntry);
  if (previousJson === nextJson) {
    return { status: "unchanged", configPath };
  }

  const updated = {
    ...existing,
    [HOOK_KEY]: nextEntry,
  };
  fs.mkdirSync(configDir, { recursive: true });
  const tmpPath = `${configPath}.${process.pid}.${Date.now()}.tmp`;
  fs.writeFileSync(tmpPath, `${JSON.stringify(updated, null, 2)}\n`, "utf8");
  fs.renameSync(tmpPath, configPath);
  return { status: "updated", configPath };
}

if (require.main === module) {
  const result = syncAntigravityHooks({ force: process.argv.includes("--force") });
  process.stdout.write(`${JSON.stringify(result, null, 2)}\n`);
}

module.exports = {
  HOOK_KEY,
  defaultHooksConfigPath,
  buildAntigravityHookEntry,
  syncAntigravityHooks,
};
