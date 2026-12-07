'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const { createFakeCtx, createFakeSession, startTestBridge, openSse, postJson, waitFor } = require('./helpers')

test('no negotiated question relay leaves the original answerer in control', async t => {
  const session = createFakeSession('q-session'), ctx = createFakeCtx({ sessions: [session] })
  await startTestBridge(t, ctx)
  const expected = { answers: [{ id: 'q', selected: ['甲'] }] }
  const result = await ctx.invokeFirst('user-questions/request', { agent: { session }, questions: [{ id: 'q', question: '选？', options: [{ label: '甲' }] }] }, () => Promise.resolve(expected))
  assert.deepEqual(result, expected)
})

test('negotiated relay returns only exact session answer', async t => {
  const session = createFakeSession('q-session'), ctx = createFakeCtx({ sessions: [session] })
  const { bridge, url } = await startTestBridge(t, ctx)
  const sse = await openSse(`${url}/events?question=1&session=q-session`)
  t.after(() => sse.close())
  await waitFor(() => bridge.server.hasQuestionSubscriber())
  const promise = ctx.invokeFirst('user-questions/request', { agent: { session }, questions: [{ id: 'q', question: '选？', options: [{ label: '甲' }, { label: '乙' }] }] }, () => { throw new Error('unexpected delegate') })
  const frame = await sse.next()
  assert.equal(frame.event, 'question')
  const body = { requestId: frame.data.requestId, sessionId: frame.data.sessionId, epoch: frame.data.epoch, lease: frame.data.lease, answers: [{ id: 'q', selected: ['乙'] }] }
  const wrong = await postJson(`${url}/question/answer`, { ...body, sessionId: 'wrong' })
  assert.equal(wrong.status, 409)
  const ok = await postJson(`${url}/question/answer`, body)
  assert.equal(ok.status, 200)
  assert.deepEqual(await promise, { answers: [{ id: 'q', selected: ['乙'] }] })
})

test('unsupported free text delegates without presenting a partial question', async t => {
  const session = createFakeSession('q-session'), ctx = createFakeCtx({ sessions: [session] })
  const { bridge, url } = await startTestBridge(t, ctx)
  const sse = await openSse(`${url}/events?question=1&session=q-session`)
  t.after(() => sse.close())
  await waitFor(() => bridge.server.hasQuestionSubscriber())
  const expected = { answers: [{ id: 'q', selected: [], custom: '自己的回答' }] }
  const result = await ctx.invokeFirst('user-questions/request', { agent: { session }, questions: [{ id: 'q', question: '请输入' }] }, () => Promise.resolve(expected))
  assert.deepEqual(result, expected)
  assert.equal(bridge.server.questions.pending.size, 0)
})

test('an admitted question is cancelled on relay disconnect without invoking next answerer', async t => {
  const session = createFakeSession('q-session'), ctx = createFakeCtx({ sessions: [session] })
  const { bridge, url } = await startTestBridge(t, ctx)
  const sse = await openSse(`${url}/events?question=1&session=q-session`)
  await waitFor(() => bridge.server.hasQuestionSubscriber())
  let delegated = false
  const promise = ctx.invokeFirst('user-questions/request', { agent: { session }, questions: [{ id: 'q', question: '选？', options: [{ label: '甲' }] }] }, () => { delegated = true })
  await sse.next()
  sse.close()
  await assert.rejects(promise, /cancelled/)
  assert.equal(delegated, false)
})

test('device cancellation requires the same session and live lease', async t => {
  const session = createFakeSession('q-session'), ctx = createFakeCtx({ sessions: [session] })
  const { bridge, url } = await startTestBridge(t, ctx)
  const sse = await openSse(`${url}/events?question=1&session=q-session`)
  t.after(() => sse.close())
  await waitFor(() => bridge.server.hasQuestionSubscriber())
  const promise = ctx.invokeFirst('user-questions/request', { agent: { session }, questions: [{ id: 'q', question: '选？', options: [{ label: '甲' }] }] }, () => { throw new Error('unexpected delegate') })
  const cancelled = assert.rejects(promise, /cancelled/)
  const frame = await sse.next(), p = frame.data
  const body = { requestId: p.requestId, sessionId: p.sessionId, epoch: p.epoch, lease: p.lease }
  assert.equal((await postJson(`${url}/question/cancel`, { ...body, sessionId: 'other' })).status, 409)
  assert.equal((await postJson(`${url}/question/cancel`, body)).status, 200)
  await cancelled
})

test('a different live session keeps its own answerer', async t => {
  const first = createFakeSession('q-session'), other = createFakeSession('other-session')
  const ctx = createFakeCtx({ sessions: [first, other] }), { bridge, url } = await startTestBridge(t, ctx)
  const sse = await openSse(`${url}/events?question=1&session=q-session`)
  t.after(() => sse.close())
  await waitFor(() => bridge.server.hasQuestionSubscriber())
  const expected = { answers: [{ id: 'q', selected: ['甲'] }] }
  const answer = await ctx.invokeFirst('user-questions/request', { agent: { session: other }, questions: [{ id: 'q', question: '选？', options: [{ label: '甲' }] }] }, () => Promise.resolve(expected))
  assert.deepEqual(answer, expected)
  assert.equal(bridge.server.questions.pending.size, 0)
})
