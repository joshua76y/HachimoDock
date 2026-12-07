'use strict'

// Lossless, bounded subset for the physical selector. Unsupported forms must
// stay with the original DSH answerer; never truncate the decision text.
const byteLength = value => Buffer.byteLength(value, 'utf8')
function pageCount(value) {
  if (!value) return 0
  let pages = 0, bytes = 0
  for (const ch of value) {
    const size = byteLength(ch)
    if (bytes + size > 24) { pages++; bytes = 0 }
    bytes += size
    if (ch === '\n' || ch === '\r') { pages++; bytes = 0 }
  }
  return pages + (bytes > 0 ? 1 : 0)
}
function text(value, limit, required = true) {
  if (value === undefined && !required) return undefined
  if (typeof value !== 'string' || (required && !value.trim()) || byteLength(value) > limit || /[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]/.test(value)) throw new Error('unsupported-question-text')
  return value
}
function normalizeQuestions(input) {
  if (!Array.isArray(input) || input.length < 1 || input.length > 3) throw new Error('unsupported-question-count')
  const ids = new Set()
  return input.map(q => {
    if (!q || typeof q !== 'object' || Array.isArray(q)) throw new Error('invalid-question')
    const id = text(q.id, 128)
    if (ids.has(id)) throw new Error('duplicate-question-id')
    ids.add(id)
    if (!Array.isArray(q.options) || q.options.length < 1 || q.options.length > 6) throw new Error('unsupported-question-options')
    if (q.multiSelect !== undefined && typeof q.multiSelect !== 'boolean') throw new Error('invalid-multiselect')
    const labels = new Set()
    const options = q.options.map(o => {
      if (!o || typeof o !== 'object' || Array.isArray(o)) throw new Error('invalid-option')
      const label = text(o.label, 192)
      if (labels.has(label)) throw new Error('ambiguous-option-label')
      labels.add(label)
      const description = text(o.description, 512, false)
      return description === undefined ? { label } : { label, description }
    })
    const question = text(q.question, 1024)
    const header = text(q.header, 128, false)
    const detail = text(q.detail, 2048, false)
    const pages = pageCount(header) + pageCount(question) + pageCount(detail) + options.reduce((n, o) => n + pageCount(o.label) + pageCount(o.description), 0)
    if (pages > 512) throw new Error('unsupported-page-count')
    return { id, question, ...(header === undefined ? {} : { header }), ...(detail === undefined ? {} : { detail }), options, multiSelect: q.multiSelect === true }
  })
}
function validateAnswers(questions, input) {
  if (!Array.isArray(input) || input.length !== questions.length) throw new Error('invalid-answer-count')
  const byId = new Map(questions.map(q => [q.id, q]))
  const seen = new Set()
  const answers = input.map(answer => {
    if (!answer || typeof answer !== 'object' || Array.isArray(answer) || typeof answer.id !== 'string' || seen.has(answer.id)) throw new Error('invalid-answer')
    const q = byId.get(answer.id)
    if (!q || !Array.isArray(answer.selected) || (!q.multiSelect && answer.selected.length > 1) || answer.custom !== undefined) throw new Error('invalid-answer')
    const selected = new Set()
    for (const label of answer.selected) {
      if (typeof label !== 'string' || selected.has(label) || !q.options.some(o => o.label === label)) throw new Error('invalid-selection')
      selected.add(label)
    }
    seen.add(answer.id)
    return { id: answer.id, selected: [...selected] }
  })
  return { answers }
}
module.exports = { normalizeQuestions, validateAnswers }
