'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const { recoverOwnedBlock } = require('../managed-block')

const digest = 'a'.repeat(64)
const receipt = { version: 1, package: digest, baseUrl: 'http://127.0.0.1:62189' }
const entry = `- insert:\n  - id: hachimodock-bridge-${digest.slice(0, 24)}\n    name: file:///tmp/managed/${digest}/index.js\n    config:\n      port: 62189\n      approvalTimeoutMs: 30000\n      approvalFallback: delegate\n      allowedOrigins:\n      - dsh-app://app\n`

test('recognizes the exact previously installed bridge after YAML reformatting', () => {
  const raw = `- id: before\n${entry}- id: after\n`
  const recovered = recoverOwnedBlock(raw, '/tmp/managed', [receipt])
  assert.equal(raw.slice(recovered.start, recovered.blockEnd), entry)
  assert.equal(recovered.receipt, receipt)
})

test('refuses modified settings, foreign paths and duplicate entries', () => {
  assert.throws(() => recoverOwnedBlock(entry.replace('port: 62189', 'port: 1234'), '/tmp/managed', [receipt]))
  assert.throws(() => recoverOwnedBlock(entry.replace('/tmp/managed/', '/tmp/other/'), '/tmp/managed', [receipt]))
  assert.throws(() => recoverOwnedBlock(entry + entry, '/tmp/managed', [receipt]))
})
