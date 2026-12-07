'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const { createFakeCtx, createFakeSession, createApprovalRequest, startTestBridge, openSse, postJson, waitFor } = require('./helpers')

test('only the followed session sends approvals to the device; other sessions delegate', async t => {
  const followed = createFakeSession('followed'), other = createFakeSession('other')
  const ctx = createFakeCtx({ sessions: [followed, other] })
  const { bridge, url } = await startTestBridge(t, ctx, { approvalFallback: 'delegate' })
  const sse = await openSse(`${url}/events?question=1&session=followed`)
  t.after(() => sse.close())
  await waitFor(() => bridge.server.hasQuestionSubscriber('followed'))
  let delegated = 0
  const otherResult = ctx.invokeFirst('approval/request', createApprovalRequest(other), () => { delegated++; return Promise.resolve('rejected') })
  const result = await Promise.race([otherResult, new Promise(resolve => setTimeout(() => resolve('timed-out'), 250))])
  assert.equal(result, 'rejected')
  assert.equal(delegated, 1)
  assert.equal(bridge.server.pending.size, 0)
  const followedResult = ctx.invokeFirst('approval/request', createApprovalRequest(followed), () => { throw new Error('unexpected delegation') })
  const frame = await sse.next()
  assert.equal(frame.event, 'approval')
  assert.equal(frame.data.sessionId, 'followed')
  const p = frame.data
  assert.equal((await postJson(`${url}/approval/decision`, { requestId: p.requestId, decision: 'deny', sessionId: p.sessionId, epoch: p.epoch, lease: p.lease })).status, 200)
  assert.equal(await followedResult, 'rejected')
})
