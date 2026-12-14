'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const { recoverOwnedBlock, recoverManagedMarkerBlock } = require('../managed-block')

const BEGIN = '# BEGIN HACHIMODOCK MANAGED BRIDGE v1'
const END = '# END HACHIMODOCK MANAGED BRIDGE v1'
const digest = 'a'.repeat(64)
const receipt = { version: 1, package: digest, baseUrl: 'http://127.0.0.1:62189' }
const entry = `- insert:\n  - id: hachimodock-bridge-${digest.slice(0, 24)}\n    name: file:///tmp/managed/${digest}/index.js\n    config:\n      port: 62189\n      approvalTimeoutMs: 30000\n      approvalFallback: delegate\n      allowedOrigins:\n      - dsh-app://app\n`

test('recognizes the exact previously installed bridge after YAML reformatting', () => {
  const raw = `- id: before\n${entry}- id: after\n`
  const recovered = recoverOwnedBlock(raw, '/tmp/managed', [receipt])
  assert.equal(raw.slice(recovered.start, recovered.blockEnd), entry)
  assert.equal(recovered.receipt, receipt)
})

test('recovers DSH NEXT wrapped YAML inside preserved BEGIN/END markers', () => {
  const block = [
    BEGIN,
    '- insert:',
    `    - id: hachimodock-bridge-${digest.slice(0, 24)}`,
    '      name: "file:///tmp/managed/\\',
    `        ${digest}/index.\\`,
    '        js"',
    '      config:',
    '        port: 62189',
    '        approvalTimeoutMs: 30000',
    '        approvalFallback: delegate',
    '        allowedOrigins: [ "dsh-app://app" ]',
    END,
    '',
  ].join('\n')
  const recovered = recoverManagedMarkerBlock(block, BEGIN, END, '/tmp/managed', [receipt])
  assert.equal(recovered.receipt, receipt)
})

test('refuses modified settings, foreign paths, extra content, and duplicate entries', () => {
  assert.throws(() => recoverOwnedBlock(entry.replace('port: 62189', 'port: 1234'), '/tmp/managed', [receipt]))
  assert.throws(() => recoverOwnedBlock(entry.replace('/tmp/managed/', '/tmp/other/'), '/tmp/managed', [receipt]))
  assert.throws(() => recoverOwnedBlock(entry + entry, '/tmp/managed', [receipt]))
  assert.throws(() => recoverManagedMarkerBlock(`${BEGIN}\n${entry}- id: user-extra\n${END}\n`, BEGIN, END, '/tmp/managed', [receipt]))
  assert.throws(() => recoverManagedMarkerBlock(`${BEGIN}\n# user note\n${entry}${END}\n`, BEGIN, END, '/tmp/managed', [receipt]))
  assert.throws(() => recoverManagedMarkerBlock(`${BEGIN}\n${entry.replace('port: 62189', 'port: 9999')}${END}\n`, BEGIN, END, '/tmp/managed', [receipt]))
})
