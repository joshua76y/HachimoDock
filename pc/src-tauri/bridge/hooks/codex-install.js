#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

function shellQuote(value) {
  return `'${String(value).replace(/'/g, `'\\''`)}'`;
}

function defaultCodexHooksPath(homeDir = os.homedir()) {
  return path.join(homeDir, ".codex", "hooks.json");
}

function resolveNodeExecutable(options = {}) {
  if (typeof options.nodePath === "string" && options.nodePath.trim()) {
    return options.nodePath.trim();
  }
  const bundledNode = path.resolve(__dirname, "..", "runtime", process.platform === "win32" ? "node.exe" : "node");
  if (fs.existsSync(bundledNode)) return bundledNode;
  return process.execPath || "node";
}

function buildSafeCommand(nodePath, scriptPath) {
  if (process.platform === "win32") {
    return `"${nodePath}" "${scriptPath}"`;
  }
  return `if [ -f ${shellQuote(scriptPath)} ]; then ${shellQuote(nodePath)} ${shellQuote(scriptPath)}; else printf '{}\\n'; fi`;
}

function isHachimoEntry(entry, marker) {
  if (!entry || typeof entry !== "object") return false;
  if (typeof entry.command === "string" && entry.command.includes(marker)) return true;
  if (Array.isArray(entry.hooks)) {
    return entry.hooks.some((h) => typeof h?.command === "string" && h.command.includes(marker));
  }
  return false;
}

function upsertHookRule(list, marker, rule) {
  const existing = Array.isArray(list) ? list : [];
  const filtered = existing.filter((entry) => !isHachimoEntry(entry, marker));
  filtered.push(rule);
  return filtered;
}

function syncCodexHooks(options = {}) {
  const homeDir = options.homeDir || os.homedir();
  const configPath = options.configPath || defaultCodexHooksPath(homeDir);
  const configDir = path.dirname(configPath);
  const nodePath = resolveNodeExecutable(options);
  const permScript = options.permissionScriptPath || path.resolve(__dirname, "codex-device-permission-hook.js");
  const questionScript = options.questionScriptPath || path.resolve(__dirname, "codex-device-question-hook.js");

  if (!options.force && !fs.existsSync(configDir)) {
    return { status: "skipped", reason: "codex_dir_missing", configPath };
  }

  let doc = {};
  if (fs.existsSync(configPath)) {
    try {
      const parsed = JSON.parse(fs.readFileSync(configPath, "utf8"));
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) doc = parsed;
    } catch {
      doc = {};
    }
  }

  const hooks = doc.hooks && typeof doc.hooks === "object" && !Array.isArray(doc.hooks) ? { ...doc.hooks } : {};

  hooks.PermissionRequest = upsertHookRule(hooks.PermissionRequest, "codex-device-permission-hook.js", {
    matcher: "Bash",
    hooks: [
      {
        type: "command",
        command: buildSafeCommand(nodePath, permScript),
        timeout: 100,
      },
    ],
  });

  hooks.PreToolUse = upsertHookRule(hooks.PreToolUse, "codex-device-question-hook.js", {
    matcher: "request_user_input",
    hooks: [
      {
        type: "command",
        command: buildSafeCommand(nodePath, questionScript),
        timeout: 100,
      },
    ],
  });

  const nextDoc = { ...doc, hooks };
  fs.mkdirSync(configDir, { recursive: true });
  const tmpPath = `${configPath}.tmp-${process.pid}`;
  fs.writeFileSync(tmpPath, `${JSON.stringify(nextDoc, null, 2)}\n`, "utf8");
  fs.renameSync(tmpPath, configPath);

  return { status: "synced", configPath, permScript, questionScript };
}

if (require.main === module) {
  const force = process.argv.includes("--force");
  const result = syncCodexHooks({ force });
  process.stdout.write(`${JSON.stringify(result)}\n`);
}

module.exports = {
  defaultCodexHooksPath,
  syncCodexHooks,
};
