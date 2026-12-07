'use strict'
const path = require('node:path')
const { pathToFileURL } = require('node:url')
const yaml = require('./vendor/js-yaml.cjs')

// DSH's settings editor may rewrite YAML and remove comments. Recover only an
// exact, receipt-backed plugin entry; unknown edits are never overwritten.
function recoverOwnedBlock(raw, managed, receipts) {
  const starts = [...raw.matchAll(/^- /gm)].map(m => m.index)
  const matches = []
  for (let i = 0; i < starts.length; i++) {
    const start = starts[i], blockEnd = starts[i + 1] ?? raw.length
    const block = raw.slice(start, blockEnd)
    if (!block.includes('hachimodock-bridge-')) continue
    let value
    try { value = yaml.load(block) } catch { throw Error('foreign-bridge-entry') }
    if (!Array.isArray(value) || value.length !== 1 || Object.keys(value[0] || {}).join() !== 'insert' || !Array.isArray(value[0].insert) || value[0].insert.length !== 1) throw Error('foreign-bridge-entry')
    const row = value[0].insert[0], cfg = row?.config
    if (!row || Object.keys(row).sort().join() !== 'config,id,name' || !cfg || Object.keys(cfg).sort().join() !== 'allowedOrigins,approvalFallback,approvalTimeoutMs,port') throw Error('foreign-bridge-entry')
    const receipt = receipts.find(r => {
      if (!r || r.version !== 1 || !/^[a-f0-9]{64}$/.test(r.package || '')) return false
      let url
      try { url = new URL(r.baseUrl) } catch { return false }
      return url.protocol === 'http:' && url.hostname === '127.0.0.1' && url.origin === r.baseUrl &&
        row.id === `hachimodock-bridge-${r.package.slice(0, 24)}` &&
        row.name === pathToFileURL(path.join(managed, r.package, 'index.js')).href &&
        cfg.port === Number(url.port) && cfg.approvalTimeoutMs === 30000 && cfg.approvalFallback === 'delegate' &&
        Array.isArray(cfg.allowedOrigins) && cfg.allowedOrigins.length === 1 && cfg.allowedOrigins[0] === 'dsh-app://app'
    })
    if (!receipt) throw Error('foreign-bridge-entry')
    matches.push({ start, blockEnd, block, receipt })
  }
  if (matches.length !== 1 || (raw.match(/hachimodock-bridge-/g) || []).length !== 1) throw Error('foreign-bridge-entry')
  return matches[0]
}
module.exports = { recoverOwnedBlock }
