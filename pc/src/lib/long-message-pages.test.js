import test from "node:test";
import assert from "node:assert/strict";
import { splitLongMessage, moveLongMessageChunk, longMessageRevision, MAX_LONG_MESSAGE_BYTES } from "./long-message-pages.js";

test("preserves mixed Unicode text across bounded chunks", () => {
  const input = ("标题😀\n" + "中文 Latin ").repeat(5000);
  const result = splitLongMessage(input, 384);
  assert.equal(result.chunks.join(""), input);
  assert.equal(result.truncated, false);
  for (const chunk of result.chunks) assert(new TextEncoder().encode(chunk).length <= 384);
});

test("marks the 2 MiB limit without cutting UTF-8 characters", () => {
  const result = splitLongMessage("😀".repeat(MAX_LONG_MESSAGE_BYTES / 4 + 1), 384);
  assert.equal(result.truncated, true);
  assert.equal(new TextEncoder().encode(result.chunks.join("")).length, MAX_LONG_MESSAGE_BYTES);
  assert(!result.chunks.join("").includes("�"));
});

test("rejects a chunk capacity too small for one Unicode scalar", () => {
  assert.throws(() => splitLongMessage("😀", 3), RangeError);
});

test("only crosses chunk boundaries when the device reaches a visual edge", () => {
  assert.equal(moveLongMessageChunk(1, 3, "message_page_next", false), 1);
  assert.equal(moveLongMessageChunk(1, 3, "message_page_next", true), 2);
  assert.equal(moveLongMessageChunk(2, 3, "message_page_next", true), 2);
  assert.equal(moveLongMessageChunk(1, 3, "message_page_previous", true), 0);
  assert.equal(moveLongMessageChunk(0, 3, "message_page_previous", true), 0);
});

test("new message content gets a distinct stable visual cursor revision", () => {
  assert.equal(longMessageRevision("测试😀"), longMessageRevision("测试😀"));
  assert.notEqual(longMessageRevision("测试😀"), longMessageRevision("测试😁"));
});
