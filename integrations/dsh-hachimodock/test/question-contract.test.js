'use strict'

const test = require('node:test')
const assert = require('node:assert/strict')
const { normalizeQuestions, validateAnswers } = require('../question-contract')

test('preserves question and option identities and validates exact answer batch', () => {
  const questions = normalizeQuestions([
    { id: 'a', question: '选择方案', options: [{ label: '一', description: '方案一' }, { label: '二' }] },
    { id: 'b', question: '选择功能', multiSelect: true, options: [{ label: '甲' }, { label: '乙' }] },
  ])
  assert.equal(questions[0].options[0].description, '方案一')
  assert.deepEqual(validateAnswers(questions, [
    { id: 'a', selected: ['二'] }, { id: 'b', selected: ['甲', '乙'] },
  ]), { answers: [{ id: 'a', selected: ['二'] }, { id: 'b', selected: ['甲', '乙'] }] })
  assert.throws(() => validateAnswers(questions, [{ id: 'a', selected: ['二'] }]))
  assert.throws(() => validateAnswers(questions, [{ id: 'a', selected: ['一', '二'] }, { id: 'b', selected: [] }]))
  assert.throws(() => validateAnswers(questions, [{ id: 'a', selected: ['其他'] }, { id: 'b', selected: [] }]))
  assert.throws(() => validateAnswers(questions, [{ id: 'a', selected: ['一'] }, { id: 'a', selected: ['二'] }]))
})

test('unsupported or ambiguous questions are rejected rather than silently truncated', () => {
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '需要自由输入' }]))
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '选择', options: [{ label: '相同' }, { label: '相同' }] }]))
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '选'.repeat(2000), options: [{ label: '是' }] }]))
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '选择', detail: '计划'.repeat(2000), options: [{ label: '是' }] }]))
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '选择', detail: '\n'.repeat(512), options: [{ label: '是' }] }]))
  assert.throws(() => normalizeQuestions([{ id: 'a', question: '选择', detail: '\r'.repeat(512), options: [{ label: '是' }] }]))
})
