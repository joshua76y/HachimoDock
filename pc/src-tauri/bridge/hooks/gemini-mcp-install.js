#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

const MCP_SERVER_KEY = "hachimo-dock";

function defaultGeminiSettingsPath(homeDir = os.homedir()) {
  return path.join(homeDir, ".gemini", "settings.json");
}

function resolveNodeExecutable(options = {}) {
  if (typeof options.nodePath === "string" && options.nodePath.trim()) {
    return options.nodePath.trim();
  }
  const bundledNode = path.resolve(__dirname, "..", "runtime", process.platform === "win32" ? "node.exe" : "node");
  if (fs.existsSync(bundledNode)) return bundledNode;
  return process.execPath || "node";
}

function resolveMcpServerPath(options = {}) {
  if (typeof options.serverPath === "string" && options.serverPath.trim()) {
    return options.serverPath.trim();
  }
  return path.resolve(__dirname, "..", "mcp", "hachimo-mcp-server.js");
}

function buildGeminiMcpEntry(options = {}) {
  return {
    command: resolveNodeExecutable(options),
    args: [resolveMcpServerPath(options)],
  };
}

function syncGeminiMcp(options = {}) {
  const homeDir = options.homeDir || os.homedir();
  const configPath = options.configPath || defaultGeminiSettingsPath(homeDir);
  const configDir = path.dirname(configPath);
  const entry = buildGeminiMcpEntry(options);

  let doc = {};
  if (fs.existsSync(configPath)) {
    try {
      const parsed = JSON.parse(fs.readFileSync(configPath, "utf8"));
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) doc = parsed;
    } catch {
      doc = {};
    }
  }

  const mcpServers = doc.mcpServers && typeof doc.mcpServers === "object" && !Array.isArray(doc.mcpServers)
    ? { ...doc.mcpServers }
    : {};
  mcpServers[MCP_SERVER_KEY] = entry;

  const nextDoc = { ...doc, mcpServers };
  fs.mkdirSync(configDir, { recursive: true });
  const tmpPath = `${configPath}.tmp-${process.pid}`;
  fs.writeFileSync(tmpPath, `${JSON.stringify(nextDoc, null, 2)}\n`, "utf8");
  fs.renameSync(tmpPath, configPath);

  return { status: "synced", configPath, serverKey: MCP_SERVER_KEY, entry };
}

if (require.main === module) {
  const result = syncGeminiMcp({});
  process.stdout.write(`${JSON.stringify(result)}\n`);
}

module.exports = {
  MCP_SERVER_KEY,
  defaultGeminiSettingsPath,
  resolveMcpServerPath,
  buildGeminiMcpEntry,
  syncGeminiMcp,
};
