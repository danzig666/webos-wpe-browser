#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Loads every benchmark fixture in a headless desktop Chromium (from files, no server, real time) and checks that
// it runs without a script error and reaches its "ready" mark, and its "ended" mark where it drives itself. This
// proves the fixtures work as pages; it measures nothing about a TV.
//   node tools/perf-bench/selftest.mjs      (CHROME=<browser binary>; needs Node 22+ for its WebSocket client)
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const chrome = [process.env.CHROME, 'C:/Program Files/Google/Chrome/Application/chrome.exe', 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
    '/usr/bin/chromium', '/usr/bin/chromium-browser', '/usr/bin/google-chrome'].filter(Boolean).find((p) => existsSync(p));
if (!chrome) { console.log('no Chromium-family browser found; set CHROME'); process.exit(2); }
// name, query, lines that must appear, whether it must end by itself, seconds to allow
const cases = [
    ['long', '?s=2&items=60', ['ready', 'scroll px='], true, 8], ['nested', '?auto=1&s=2', ['ready', 'scroll container'], true, 8],
    ['elements', '?n=500', ['ready'], false, 2], ['elements', '?n=500&app=1', ['ready'], false, 2],
    ['head-churn', '?s=2', ['ready', 'changes='], true, 6], ['dom-replace', '?s=2', ['ready', 'replacements='], true, 6],
    ['delayed-script', '?tasks=2&ms=50&after=200', ['ready', 'input '], true, 4], ['forms', '', ['ready'], false, 2],
    ['popup', '', ['ready'], false, 2], ['popup-child', '', ['ready', 'opener=no'], false, 2], ['corners', '', ['ready', 'css='], false, 2],
    ['idle', '', ['ready'], false, 2], ['tab-pressure', '?mb=2&id=7', ['ready', 'id=7 mb=2'], false, 3], ['media', '?src=missing.mp4', ['error code='], true, 4],
];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const dir = mkdtempSync(join(tmpdir(), 'swifttv-fixtures-'));
const browser = spawn(chrome, ['--headless=new', '--no-sandbox', '--window-size=1280,720', '--allow-file-access-from-files', '--remote-debugging-port=0',
    '--autoplay-policy=no-user-gesture-required', `--user-data-dir=${dir}`, 'about:blank'], { stdio: 'ignore' });
let failed = 0;
try {
    let port = 0;
    for (let i = 0; i < 100 && !port; i++) {
        await sleep(100);
        try { port = +readFileSync(join(dir, 'DevToolsActivePort'), 'utf8').split('\n')[0]; } catch { /* not yet */ }
    }
    if (!port) throw new Error('the browser did not open its DevTools port');
    const target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === 'page');
    const ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
    let id = 0;
    const pending = new Map();
    ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id && pending.has(d.id)) { pending.get(d.id)(d.result || {}); pending.delete(d.id); } };
    const send = (method, params = {}) => new Promise((res) => { pending.set(++id, res); ws.send(JSON.stringify({ id, method, params })); });
    for (const [name, query, need, ends, secs] of cases) {
        await send('Page.navigate', { url: pathToFileURL(join(here, 'fixtures', name + '.html')).href + query });
        let text = '';
        for (let waited = 0; waited < secs * 1000; waited += 250) {
            await sleep(250);
            const r = await send('Runtime.evaluate', { expression: "(document.getElementById('benchlog') || {textContent: ''}).textContent" });
            text = (r.result && r.result.value) || '';
            if (need.every((n) => text.includes(n)) && (!ends || / ended\n/.test(text))) break;
        }
        const problems = [];
        if (/JSERROR/.test(text)) problems.push(text.split('\n').find((l) => /JSERROR/.test(l)));
        for (const n of need) if (!text.includes(n)) problems.push(`no "${n}" line`);
        if (ends && !/ ended\n/.test(text)) problems.push('did not end');
        console.log(`${problems.length ? 'FAIL' : 'ok  '} ${name}${query}${problems.length ? ': ' + problems.join('; ') : ''}`);
        failed += problems.length ? 1 : 0;
    }
    ws.close();
} catch (e) {
    console.log('FAIL harness: ' + e.message);
    failed++;
} finally {
    browser.kill();
    await sleep(500);
    try { rmSync(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 300 }); } catch { /* the browser may still hold its profile for a moment */ }
}
console.log(failed ? `${failed} fixture run(s) failed` : `all ${cases.length} fixture runs passed`);
process.exit(failed ? 1 : 0);
