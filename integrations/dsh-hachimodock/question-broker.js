'use strict'

const { randomUUID } = require('node:crypto')
const { normalizeQuestions, validateAnswers } = require('./question-contract')

// Per-request identity is deliberately independent of a session title or
// option order. This broker is not registered as an answerer until a physical
// relay has explicitly negotiated the matching protocol.
class QuestionBroker {
  constructor({ emit, createId = () => `question-${randomUUID()}`, limit = 16 } = {}) {
    if (typeof emit !== 'function') throw new Error('missing-event-sink')
    this.emit = emit
    this.createId = createId
    this.limit = Math.max(1, Math.min(16, Number.isSafeInteger(limit) ? limit : 16))
    this.pending = new Map()
    this.retired = new Set()
  }
  open({ sessionId, owner, lease, epoch, questions, signal }) {
    for (const id of [sessionId, owner, lease, epoch]) {
      if (typeof id !== 'string' || !id || Buffer.byteLength(id, 'utf8') > 256) throw new Error('invalid-question-scope')
    }
    if (signal?.aborted) throw new Error('question-cancelled')
    if (this.pending.size >= this.limit) throw new Error('question-capacity')
    const form = normalizeQuestions(questions)
    const requestId = this.createId()
    if (typeof requestId !== 'string' || !requestId || Buffer.byteLength(requestId, 'utf8') > 63 || this.pending.has(requestId) || this.retired.has(requestId)) throw new Error('invalid-question-id')
    let resolve, reject
    const outcome = new Promise((yes, no) => { resolve = yes; reject = no })
    const entry = { sessionId, owner, lease, epoch, form, resolve, reject, signal, abort: null }
    this.pending.set(requestId, entry)
    if (signal) {
      entry.abort = () => this.cancel(requestId)
      signal.addEventListener('abort', entry.abort, { once: true })
      if (signal.aborted) { this.cancel(requestId); return { requestId, outcome } }
    }
    try { this.emit({ type: 'question', requestId, sessionId, owner, lease, epoch, questions: form }) }
    catch (error) { this.retire(requestId); throw error }
    return { requestId, outcome }
  }
  retire(requestId) {
    const entry = this.pending.get(requestId)
    if (!entry) return null
    this.pending.delete(requestId)
    this.retired.add(requestId)
    if (this.retired.size > 512) this.retired.delete(this.retired.values().next().value)
    if (entry.abort) entry.signal.removeEventListener('abort', entry.abort)
    return entry
  }
  answer(requestId, scope, answers) {
    const entry = this.pending.get(requestId)
    if (!entry || !scope || ['sessionId', 'owner', 'lease', 'epoch'].some(k => scope[k] !== entry[k])) return false
    let result
    try { result = validateAnswers(entry.form, answers) } catch { return false }
    this.retire(requestId)
    entry.resolve(result)
    return true
  }
  cancelScoped(requestId, scope) {
    const entry = this.pending.get(requestId)
    if (!entry || !scope || ['sessionId', 'owner', 'lease', 'epoch'].some(k => scope[k] !== entry[k])) return false
    return this.cancel(requestId)
  }
  cancel(requestId) {
    const entry = this.retire(requestId)
    if (!entry) return false
    entry.reject(new Error('question-cancelled'))
    try { this.emit({ type: 'question-cancel', requestId, sessionId: entry.sessionId, owner: entry.owner, lease: entry.lease, epoch: entry.epoch }) } catch { /* already retired */ }
    return true
  }
  cancelLease(lease) {
    for (const [id, entry] of this.pending) if (entry.lease === lease) this.cancel(id)
  }
  cancelSession(sessionId) {
    for (const [id, entry] of this.pending) if (entry.sessionId === sessionId) this.cancel(id)
  }
  close() { for (const id of this.pending.keys()) this.cancel(id) }
}
module.exports = { QuestionBroker }
