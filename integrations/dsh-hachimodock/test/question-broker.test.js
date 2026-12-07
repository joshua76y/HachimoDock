'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const { QuestionBroker } = require('../question-broker')

const scope = { sessionId: 'session-a', owner: 'relay-a', lease: 'lease-a', epoch: 'epoch-a' }
const questions = [{ id: 'q', question: '选择方案', options: [{ label: '甲' }, { label: '乙' }] }]

test('only the owning live lease can settle a question once', async () => {
  const events = [], broker = new QuestionBroker({ emit: event => events.push(event), createId: () => 'q-1' })
  const pending = broker.open({ ...scope, questions })
  assert.equal(events[0].requestId, 'q-1')
  assert.equal(broker.answer('q-1', { ...scope, sessionId: 'session-b' }, [{ id: 'q', selected: ['甲'] }]), false)
  assert.equal(broker.answer('q-1', scope, [{ id: 'q', selected: ['乙'] }]), true)
  assert.deepEqual(await pending.outcome, { answers: [{ id: 'q', selected: ['乙'] }] })
  assert.equal(broker.answer('q-1', scope, [{ id: 'q', selected: ['甲'] }]), false)
})

test('disconnect and abort retire exact pending request without fabricating answers', async () => {
  const events = [], broker = new QuestionBroker({ emit: event => events.push(event), createId: () => 'q-2' })
  const ac = new AbortController(), pending = broker.open({ ...scope, questions, signal: ac.signal })
  ac.abort()
  await assert.rejects(pending.outcome, /cancelled/)
  assert.equal(broker.answer('q-2', scope, [{ id: 'q', selected: ['甲'] }]), false)
  assert.equal(events.at(-1).type, 'question-cancel')
})

test('retired ids cannot be reused and invalid answers leave request pending', async () => {
  const broker = new QuestionBroker({ emit: () => {}, createId: () => 'same' })
  const pending = broker.open({ ...scope, questions })
  assert.equal(broker.answer('same', scope, [{ id: 'q', selected: ['不存在'] }]), false)
  assert.equal(broker.answer('same', scope, [{ id: 'q', selected: ['甲'] }]), true)
  await pending.outcome
  assert.throws(() => broker.open({ ...scope, questions }), /invalid-question-id/)
})

test('retiring one session cancels only that session', async () => {
  let counter = 0
  const broker = new QuestionBroker({ emit: () => {}, createId: () => `id-${++counter}` })
  const first = broker.open({ ...scope, questions })
  const second = broker.open({ ...scope, sessionId: 'session-b', questions })
  broker.cancelSession('session-a')
  await assert.rejects(first.outcome, /cancelled/)
  assert.equal(broker.answer(second.requestId, { ...scope, sessionId: 'session-b' }, [{ id: 'q', selected: ['甲'] }]), true)
  await second.outcome
})
