"use strict";
const http = require("node:http");
const { randomBytes } = require("node:crypto");

// No retry: an interrupted response may have already consumed a decision.
// Falling back to the native dialog is safer than replaying a request.
function requestResult(socketPath, payload, route, timeoutMs, extract, signal) {
  return new Promise(resolve => {
    let finished = false;
    let req;
    const finish = value => {
      if (finished) return;
      finished = true;
      clearTimeout(timer);
      signal?.removeEventListener("abort", onAbort);
      if (req) req.destroy();
      resolve(value);
    };
    const requestId = randomBytes(16).toString("hex");
    const body = JSON.stringify({ requestId, request: payload });
    const timer = setTimeout(() => finish(null), timeoutMs);
    const onAbort = () => finish(null);
    if (signal?.aborted) { finish(null); return; }
    signal?.addEventListener("abort", onAbort, { once: true });
    try {
      req = http.request({ socketPath, path: route, method: "POST",
        headers: { "content-type": "application/json", "content-length": Buffer.byteLength(body) } }, res => {
        let response = "";
        res.setEncoding("utf8");
        res.on("data", chunk => {
          response += chunk;
          // Three multi-select questions can contain eighteen 192-byte labels;
          // JSON escaping can nearly double their size.
          if (Buffer.byteLength(response) > 16384) finish(null);
        });
        res.on("error", () => finish(null));
        res.on("end", () => {
          try {
            const value = JSON.parse(response);
            finish(res.statusCode === 200 && value.requestId === requestId ? extract(value) : null);
          } catch { finish(null); }
        });
      });
      req.on("error", () => finish(null));
      req.end(body);
    } catch { finish(null); }
  });
}
function requestDecision(socketPath, payload, timeoutMs = 30000) {
  return requestResult(socketPath, payload, "/workbuddy/permission", timeoutMs,
    value => value.decision === "allow" || value.decision === "deny" ? value.decision : null);
}
function requestCodexDecision(socketPath, payload, timeoutMs = 95000) {
  return requestResult(socketPath, payload, "/codex/permission", timeoutMs,
    value => value.decision === "allow" || value.decision === "deny" ? value.decision : null);
}
function requestCodexQuestion(socketPath, payload, timeoutMs = 95000, signal) {
  return requestResult(socketPath, payload, "/codex/question", timeoutMs,
    value => Array.isArray(value.answers) ? { answers: value.answers } : null, signal);
}
function requestAntigravityDecision(socketPath, payload, timeoutMs = 95000) {
  return requestResult(socketPath, payload, "/antigravity/permission", timeoutMs,
    value => value.decision === "allow" || value.decision === "deny" ? value.decision : null);
}
function requestAntigravityQuestion(socketPath, payload, timeoutMs = 95000, signal) {
  return requestResult(socketPath, payload, "/antigravity/question", timeoutMs,
    value => Array.isArray(value.answers) ? { answers: value.answers } : null, signal);
}
function requestGeminiAppQuestion(socketPath, payload, timeoutMs = 95000, signal) {
  return requestResult(socketPath, payload, "/gemini-app/question", timeoutMs,
    value => Array.isArray(value.answers) ? { answers: value.answers } : null, signal);
}
function pushGeminiAppBubble(socketPath, text, timeoutMs = 3000) {
  return requestResult(socketPath, { text }, "/gemini-app/bubble", timeoutMs,
    value => value.ok === true);
}
function requestQuestion(socketPath, payload, timeoutMs = 95000, signal) {
  return requestResult(socketPath, payload, "/workbuddy/question", timeoutMs,
    value => Array.isArray(value.answers) ? { answers: value.answers } : null, signal);
}
module.exports = {
  requestDecision,
  requestCodexDecision,
  requestCodexQuestion,
  requestAntigravityDecision,
  requestAntigravityQuestion,
  requestGeminiAppQuestion,
  pushGeminiAppBubble,
  requestQuestion,
};
