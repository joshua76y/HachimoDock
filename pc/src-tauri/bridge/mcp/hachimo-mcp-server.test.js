"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const http = require("node:http");
const os = require("node:os");
const path = require("node:path");
const { PassThrough } = require("node:stream");
const {
  handleJsonRpcMessage,
  createStdioServer,
} = require("./hachimo-mcp-server");

function mkShortTempDir(prefix) {
  const base = os.tmpdir().length > 40 ? "/tmp" : os.tmpdir();
  return fs.mkdtempSync(path.join(base, prefix));
}

test("MCP initialize and tools/list expose hachimo_show_bubble and hachimo_ask_question", async () => {
  const initRes = await handleJsonRpcMessage({
    jsonrpc: "2.0",
    id: 1,
    method: "initialize",
    params: { protocolVersion: "2024-11-05" },
  });
  assert.equal(initRes.result.serverInfo.name, "hachimo-dock");

  const listRes = await handleJsonRpcMessage({
    jsonrpc: "2.0",
    id: 2,
    method: "tools/list",
  });
  assert.deepEqual(
    listRes.result.tools.map((t) => t.name),
    ["hachimo_show_bubble", "hachimo_ask_question"],
  );
});

test("MCP tools/call routes hachimo_show_bubble and hachimo_ask_question over Unix socket", async () => {
  const dir = mkShortTempDir("gm-mcp-");
  const sock = path.join(dir, "bridge.sock");
  const seen = [];

  const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      const body = JSON.parse(Buffer.concat(chunks).toString("utf8"));
      seen.push({ url: req.url, body });
      res.writeHead(200, { "Content-Type": "application/json" });
      if (req.url === "/gemini-app/bubble") {
        res.end(JSON.stringify({ requestId: body.requestId, ok: true }));
      } else {
        res.end(JSON.stringify({
          requestId: body.requestId,
          answers: [{ id: "q0", selected: ["确认执行"] }],
        }));
      }
    });
  });

  await new Promise((resolve) => server.listen(sock, resolve));
  try {
    const input = new PassThrough();
    const output = new PassThrough();
    const responses = [];
    output.setEncoding("utf8");
    output.on("data", (chunk) => {
      for (const line of chunk.split("\n").filter(Boolean)) {
        responses.push(JSON.parse(line));
      }
    });

    createStdioServer(input, output, {
      socketPath: sock,
      postState: (_raw, _opts, cb) => cb(),
    });

    input.write(`${JSON.stringify({
      jsonrpc: "2.0",
      id: 10,
      method: "tools/call",
      params: { name: "hachimo_show_bubble", arguments: { text: "Gemini 回复完成" } },
    })}\n`);

    input.write(`${JSON.stringify({
      jsonrpc: "2.0",
      id: 11,
      method: "tools/call",
      params: {
        name: "hachimo_ask_question",
        arguments: {
          questions: [
            {
              question: "继续部署吗？",
              options: [{ label: "确认执行" }, { label: "取消" }],
            },
          ],
        },
      },
    })}\n`);

    await new Promise((resolve) => {
      const check = () => (responses.length >= 2 ? resolve() : setTimeout(check, 10));
      check();
    });

    assert.equal(seen[0].url, "/gemini-app/bubble");
    assert.equal(seen[0].body.request.text, "Gemini 回复完成");
    assert.equal(seen[1].url, "/gemini-app/question");
    assert.equal(seen[1].body.request.sessionId, "gemini-app");

    const bubbleReply = responses.find((r) => r.id === 10);
    assert.equal(bubbleReply.result.isError, false);
    assert.match(bubbleReply.result.content[0].text, /Gemini 回复完成/);

    const askReply = responses.find((r) => r.id === 11);
    const parsed = JSON.parse(askReply.result.content[0].text);
    assert.equal(parsed.status, "answered");
    assert.deepEqual(parsed.answers[0].selected, ["确认执行"]);
  } finally {
    await new Promise((resolve) => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
