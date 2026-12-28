import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { mkdtemp, readFile, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { gunzipSync } from 'node:zlib'

const load = path => readFile(new URL(path, import.meta.url), 'utf8')

export async function pack(...sources) {
  const dir = await mkdtemp(join(tmpdir(), 'espframe-admin-'))
  try {
    const output = join(dir, 'script.js.gz')
    execFileSync('python3', ['../tools/pack_admin_script.py', output, ...sources], {
      cwd: fileURLToPath(new URL('../main/', import.meta.url)),
    })
    const bytes = await readFile(output)
    const original = (await Promise.all(sources.map(path => load('../main/' + path)))).join('\n')
    assert.equal(gunzipSync(bytes).toString(), original)
    assert.ok(bytes.length < Buffer.byteLength(original))
    return bytes
  } finally {
    await rm(dir, { recursive: true })
  }
}
