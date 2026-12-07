"use strict";

const { test } = require("node:test");
const assert = require("node:assert/strict");

const { AdapterRegistry } = require("../src/registry");
const { BaseAdapter } = require("../src/adapters/base");
const { MockAdapter } = require("../src/adapters/mock");

class FailingAdapter extends BaseAdapter {
  constructor() { super({ agentId: "failing" }); }
  async isAvailable() {
    throw new Error("kaboom");
  }
}

test("register & get", () => {
  const r = new AdapterRegistry();
  const a = new MockAdapter({ agentId: "m1" });
  r.register(a);
  assert.equal(r.has("m1"), true);
  assert.equal(r.get("m1"), a);
  assert.deepEqual(r.ids(), ["m1"]);
});

test("duplicate register throws", () => {
  const r = new AdapterRegistry({ adapters: [new MockAdapter({ agentId: "m1" })] });
  assert.throws(() => r.register(new MockAdapter({ agentId: "m1" })), /already registered/);
});

test("statusOne caches results", async () => {
  const a = new MockAdapter({ agentId: "m1" });
  let calls = 0;
  a.isAvailable = async () => { calls += 1; return { ready: true }; };
  const r = new AdapterRegistry({ adapters: [a] });

  const s1 = await r.statusOne("m1");
  const s2 = await r.statusOne("m1");
  assert.equal(calls, 1);
  assert.equal(s1.ready, true);
  assert.equal(s2.ready, true);

  const s3 = await r.statusOne("m1", { fresh: true });
  assert.equal(calls, 2);
  assert.equal(s3.ready, true);
});

test("statusOne traps thrown isAvailable", async () => {
  const r = new AdapterRegistry({ adapters: [new FailingAdapter()] });
  const s = await r.statusOne("failing");
  assert.equal(s.ready, false);
  assert.match(s.reason, /kaboom/);
});

test("statusAll returns one entry per adapter", async () => {
  const r = new AdapterRegistry({
    adapters: [
      new MockAdapter({ agentId: "a" }),
      new MockAdapter({ agentId: "b" }),
    ],
  });
  const out = await r.statusAll();
  assert.equal(out.length, 2);
  assert.deepEqual(out.map((s) => s.agentId).sort(), ["a", "b"]);
  assert.ok(out.every((s) => s.ready === true));
});

test("independent agent probes start concurrently and duplicate probes coalesce", async () => {
  const started = [];
  const releases = {};
  const adapter = id => ({ agentId: id, isAvailable: () => {
    started.push(id);
    return new Promise(resolve => { releases[id] = resolve; });
  } });
  const registry = new AdapterRegistry({ adapters: [adapter("slow"), adapter("fast")] });
  const first = registry.statusAll({ fresh: true });
  const concurrent = registry.statusOne("slow", { fresh: true });
  await new Promise(resolve => setImmediate(resolve));
  try {
    assert.deepEqual(started, ["slow", "fast"]);
  } finally {
    for (const release of Object.values(releases)) release({ ready: true });
  }
  const [all, one] = await Promise.all([first, concurrent]);
  assert.deepEqual(all.map(status => status.ready), [true, true]);
  assert.equal(one.ready, true);
});

test("slow cold probe reports pending without hiding a ready agent and later refreshes", async () => {
  let release;
  let slowCalls = 0;
  const slow = { agentId: "slow", isAvailable: () => { slowCalls++; return new Promise(r => { release = r; }); } };
  const fast = { agentId: "fast", isAvailable: async () => ({ ready: true }) };
  const registry = new AdapterRegistry({ adapters: [slow, fast] });
  const result = await registry.statusAll();
  assert.equal(result[0].ready, false);
  assert.equal(result[0].reason, "正在检测客户端");
  assert.equal(result[1].ready, true);
  release({ ready: true });
  await new Promise(resolve => setImmediate(resolve));
  assert.equal((await registry.statusOne("slow")).ready, true);
  assert.equal(slowCalls, 1);
});
