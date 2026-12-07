"use strict";
const http = require("node:http");
const { randomBytes } = require("node:crypto");

// Each operation owns a fresh local ACP connection and never retries a choice.
function request(port, password, method, path, body, connection) {
  return new Promise((resolve, reject) => {
    const bytes = body === undefined ? null : Buffer.from(JSON.stringify(body));
    const req = http.request({ host: "127.0.0.1", port, method, path, timeout: 4000,
      headers: { authorization: `Bearer ${password}`, accept: "application/json, text/event-stream",
        ...(connection ? { "acp-connection-id": connection } : {}),
        ...(bytes ? { "content-type": "application/json", "content-length": bytes.length } : {}) } }, res => {
      let text = ""; res.setEncoding("utf8");
      res.on("data", chunk => { text += chunk; if (Buffer.byteLength(text) > 65536) req.destroy(new Error("ACP response too large")); });
      res.on("end", () => res.statusCode === 200 ? resolve(text) : reject(new Error("ACP request rejected")));
      res.on("error", reject);
    });
    req.on("timeout", () => req.destroy(new Error("ACP request timed out")));
    req.on("error", reject);
    req.end(bytes || undefined);
  });
}
function parseResponse(text, id) {
  const lines = text.split(/\r?\n/).filter(line => line.startsWith("data:"));
  const candidates = lines.length ? lines.map(line => line.slice(5).trim()) : [text];
  for (const candidate of candidates) {
    let value; try { value = JSON.parse(candidate); } catch { continue; }
    if (value.id === id && value.jsonrpc === "2.0" && value.result && !value.error) return value.result;
  }
  throw new Error("ACP response missing or invalid");
}
async function resolveInterruption({ port, password, sessionId, callId, answers }) {
  const validId = value => typeof value === "string" && value.length > 0 && value.length <= 128 && value.trim() === value && !/[\x00-\x1f\x7f]/.test(value);
  if (!Number.isSafeInteger(port) || port < 1 || port > 65535 || !validId(password) || !validId(sessionId) || !validId(callId) ||
      !answers || typeof answers !== "object" || Array.isArray(answers) || !Object.keys(answers).length ||
      Object.entries(answers).some(([key, value]) => typeof key !== "string" || !key.trim() || key.trim() !== key || Buffer.byteLength(key) > 1024 || /[\x00-\x1f\x7f]/.test(key) ||
        typeof value !== "string" || !value.trim() || Buffer.byteLength(value) > 4096)) throw new Error("Invalid ACP answer scope");
  const connection = JSON.parse(await request(port, password, "POST", "/api/v1/acp/connect"));
  if (!validId(connection.connectionId)) throw new Error("ACP connection invalid");
  const id = randomBytes(12).toString("hex");
  try {
    parseResponse(await request(port, password, "POST", "/api/v1/acp", { jsonrpc: "2.0", id: `${id}-init`, method: "initialize",
      params: { protocolVersion: 1, capabilities: {}, clientInfo: { name: "hachimidock", version: "1" } } }, connection.connectionId), `${id}-init`);
    const result = parseResponse(await request(port, password, "POST", "/api/v1/acp", { jsonrpc: "2.0", id, method: "_codebuddy.ai/resolveInterruption",
      params: { sessionId, toolCallId: callId, decision: "allow", answers } }, connection.connectionId), id);
    if (typeof result.resolved !== "boolean" || typeof result.queued !== "boolean") throw new Error("ACP decision result invalid");
    return { resolved: result.resolved, queued: result.queued };
  } finally {
    // Never retry the decision: a lost response may already have been applied.
    try { await request(port, password, "DELETE", "/api/v1/acp", undefined, connection.connectionId); } catch {}
  }
}
module.exports = { resolveInterruption };
