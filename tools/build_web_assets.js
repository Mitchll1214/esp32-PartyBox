#!/usr/bin/env node
/*
 * Embed the web client into the firmware.
 *
 *   node tools/build_web_assets.js            # (re)generate main/web_assets.c
 *   node tools/build_web_assets.js --check    # verify the committed file is current
 *
 * Reads main/web/* and writes main/web_assets.c (committed, so a plain
 * `idf.py build` works on a machine without Node). Text assets are gzipped to
 * keep the image small; the HTTP layer sets Content-Encoding accordingly.
 *
 * --check decodes the arrays in the committed web_assets.c and compares them
 * with the current sources byte for byte. It deliberately does not compare the
 * generated file to a fresh run: zlib output differs between zlib builds
 * (Node version, distro), so a byte diff would fail on CI even when nothing
 * changed. What has to match is the decompressed content.
 */
'use strict';

const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const ROOT = path.resolve(__dirname, '..');
const WEB = path.join(ROOT, 'main', 'web');
const OUT_C = path.join(ROOT, 'main', 'web_assets.c');

// Order matters only for readability; every asset is looked up by name.
const ASSETS = [
  { file: 'index.html', name: 'index.html', mime: 'text/html; charset=utf-8', cache: 0 },
  { file: 'app.css', name: 'app.css', mime: 'text/css; charset=utf-8', cache: 1 },
  { file: 'app.js', name: 'app.js', mime: 'application/javascript; charset=utf-8', cache: 1 },
  { file: 'admin.html', name: 'admin.html', mime: 'text/html; charset=utf-8', cache: 0 },
  { file: 'admin.css', name: 'admin.css', mime: 'text/css; charset=utf-8', cache: 1 },
  { file: 'admin.js', name: 'admin.js', mime: 'application/javascript; charset=utf-8', cache: 1 },
];

// gzip only when it actually saves space (tiny files can grow).
const GZIP_MIN_INPUT = 512;

function symbol(name) {
  return name.replace(/[^a-zA-Z0-9]/g, '_');
}

function bytesLiteral(buf, indent) {
  const lines = [];
  for (let i = 0; i < buf.length; i += 16) {
    const chunk = buf.subarray(i, i + 16);
    lines.push(indent + Array.from(chunk, (b) => '0x' + b.toString(16).padStart(2, '0')).join(', '));
  }
  return lines.join(',\n');
}

// Parse the committed web_assets.c back into byte arrays and table rows.
function parseCommitted(text) {
  const arrays = new Map();
  const arrayRe = /static const uint8_t (asset_[A-Za-z0-9_]+)\[\] = \{([\s\S]*?)\};/g;
  let m;
  while ((m = arrayRe.exec(text)) !== null) {
    const bytes = m[2].match(/0x[0-9a-fA-F]{2}/g) || [];
    arrays.set(m[1], Buffer.from(bytes.map((h) => parseInt(h, 16))));
  }
  const rows = [];
  const rowRe = /\{"\/([^"]+)",\s*(asset_[A-Za-z0-9_]+),\s*sizeof\(asset_[A-Za-z0-9_]+\)\s*,\s*"([^"]*)",\s*(\d+),\s*(\d+)\}/g;
  while ((m = rowRe.exec(text)) !== null) {
    rows.push({ name: m[1], symbol: m[2], mime: m[3], gzip: Number(m[4]), cache: Number(m[5]) });
  }
  return { arrays, rows };
}

// First differing byte, for a message that points at the actual content.
function describeDiff(expected, actual) {
  const n = Math.min(expected.length, actual.length);
  let i = 0;
  while (i < n && expected[i] === actual[i]) i++;
  const only = expected
    .toString('utf8')
    .split('\r\n')
    .join('\n') === actual.toString('utf8').split('\r\n').join('\n')
    ? ' (files differ only in line endings — check out with LF and regenerate)'
    : '';
  if (i === n) {
    return `length ${expected.length} vs ${actual.length}${only}`;
  }
  return `first difference at byte ${i}${only}`;
}

function check() {
  if (!fs.existsSync(OUT_C)) {
    console.error(`error: ${path.relative(ROOT, OUT_C)} is missing`);
    return 1;
  }
  const { arrays, rows } = parseCommitted(fs.readFileSync(OUT_C, 'utf8'));
  const problems = [];
  const known = new Set();

  for (const a of ASSETS) {
    known.add(a.name);
    const row = rows.find((r) => r.name === a.name);
    if (!row) {
      problems.push(`${a.name}: not listed in s_assets`);
      continue;
    }
    const data = arrays.get(row.symbol);
    if (data === undefined) {
      problems.push(`${a.name}: byte array ${row.symbol} not found`);
      continue;
    }
    let content = data;
    if (row.gzip) {
      try {
        content = zlib.gunzipSync(data);
      } catch (e) {
        problems.push(`${a.name}: gzip data does not decompress (${e.message})`);
        continue;
      }
    }
    const raw = fs.readFileSync(path.join(WEB, a.file));
    if (!content.equals(raw)) {
      problems.push(
        `${a.name}: embedded copy is stale — ${describeDiff(raw, content)}`
      );
    }
    if (row.mime !== a.mime) {
      problems.push(`${a.name}: mime "${row.mime}" should be "${a.mime}"`);
    }
    if (row.cache !== a.cache) {
      problems.push(`${a.name}: cache ${row.cache} should be ${a.cache}`);
    }
  }

  for (const row of rows) {
    if (!known.has(row.name)) {
      problems.push(`${row.name}: in s_assets but not a known web asset (stale entry)`);
    }
  }

  if (problems.length) {
    console.error(`error: ${path.relative(ROOT, OUT_C)} is out of date`);
    for (const p of problems) console.error('  ' + p);
    console.error('\nrun `node tools/build_web_assets.js` and commit the result');
    return 1;
  }
  console.log(`${path.relative(ROOT, OUT_C)} is up to date (${ASSETS.length} assets checked)`);
  return 0;
}

function main() {
  if (process.argv.includes('--check')) {
    process.exit(check());
  }
  if (process.argv.length > 2) {
    console.error('usage: node tools/build_web_assets.js [--check]');
    process.exit(2);
  }
  const entries = [];
  for (const a of ASSETS) {
    const src = path.join(WEB, a.file);
    if (!fs.existsSync(src)) {
      console.error('missing web asset: ' + a.file);
      process.exit(1);
    }
    const raw = fs.readFileSync(src);
    let data = raw;
    let gzip = 0;
    if (raw.length >= GZIP_MIN_INPUT) {
      const gz = zlib.gzipSync(raw, { level: 9 });
      // Byte 9 of the gzip header is the OS code zlib fills in from the build
      // host (0x03 on Linux, 0x0a on Windows). Left alone, web_assets.c would
      // differ between a developer machine and CI even with identical inputs.
      // Pin it to 0xff ("unknown") so the committed file is reproducible.
      gz[9] = 0xff;
      if (gz.length < raw.length) {
        data = gz;
        gzip = 1;
      }
    }
    entries.push({ ...a, data, gzip, rawLen: raw.length });
    const saved = gzip ? Math.round((1 - data.length / raw.length) * 100) : 0;
    console.log(
      `  ${a.name.padEnd(12)} ${String(raw.length).padStart(6)} B -> ` +
      `${String(data.length).padStart(6)} B${gzip ? ` (gzip, -${saved}%)` : ''}`
    );
  }

  const parts = [];
  parts.push('/*');
  parts.push(' * Generated by tools/build_web_assets.js - do not edit by hand.');
  parts.push(' * Re-run the script after changing anything under main/web/.');
  parts.push(' */');
  parts.push('');
  parts.push('#include "web_assets.h"');
  parts.push('');
  parts.push('#include <string.h>');
  parts.push('');

  for (const e of entries) {
    parts.push(`/* ${e.name}: ${e.rawLen} bytes${e.gzip ? ' (gzip)' : ''} */`);
    parts.push(`static const uint8_t asset_${symbol(e.name)}[] = {`);
    parts.push(bytesLiteral(e.data, '    '));
    parts.push('};');
    parts.push('');
  }

  parts.push('static const pb_web_asset_t s_assets[] = {');
  for (const e of entries) {
    parts.push(
      `    {"/${e.name}", asset_${symbol(e.name)}, sizeof(asset_${symbol(e.name)}), ` +
      `"${e.mime}", ${e.gzip}, ${e.cache}},`
    );
  }
  parts.push('};');
  parts.push('');
  parts.push('size_t pb_web_asset_count(void)');
  parts.push('{');
  parts.push('    return sizeof(s_assets) / sizeof(s_assets[0]);');
  parts.push('}');
  parts.push('');
  parts.push('const pb_web_asset_t *pb_web_asset_find(const char *name)');
  parts.push('{');
  parts.push('    if (!name || !name[0]) {');
  parts.push('        name = "index.html";');
  parts.push('    }');
  parts.push('    if (strcmp(name, "/") == 0) {');
  parts.push('        name = "index.html";');
  parts.push('    } else if (name[0] == \'/\') {');
  parts.push('        name++;');
  parts.push('    }');
  parts.push('    for (size_t i = 0; i < sizeof(s_assets) / sizeof(s_assets[0]); i++) {');
  parts.push('        const char *n = s_assets[i].name;');
  parts.push('        if (n[0] == \'/\') {');
  parts.push('            n++;');
  parts.push('        }');
  parts.push('        if (strcmp(n, name) == 0) {');
  parts.push('            return &s_assets[i];');
  parts.push('        }');
  parts.push('    }');
  parts.push('    return NULL;');
  parts.push('}');
  parts.push('');

  fs.writeFileSync(OUT_C, parts.join('\n'));
  const total = entries.reduce((n, e) => n + e.data.length, 0);
  console.log(`\nwrote main/web_assets.c (${entries.length} assets, ${total} bytes embedded)`);
}

main();
