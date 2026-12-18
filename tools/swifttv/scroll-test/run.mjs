#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// SwiftTV: runs the page script the engine injects (engine/src/scroll_script.h, the very same text) in a headless
// desktop Chromium against small fixture pages, once as upstream Wren's handler and once as SwiftTV's, and checks
// what each did: how many full scans, how many elements inspected, where the page ended up, what was sent to the UI.
//
//   node tools/swifttv/scroll-test/run.mjs [--keep] [--json out.json]
//   CHROME=/path/to/chrome   another browser binary (Chrome, Chromium or Edge)
//
// This is a logic test in Blink, not a measurement on the TV's WebKit: keys are synthetic (so nothing scrolls
// natively and the fallback always decides), and time is the browser's virtual time. Timing on the TV is pending.
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const header = readFileSync(resolve(here, '../../../engine/src/scroll_script.h'), 'utf8');
const m = /R"JS\(([\s\S]*)\)JS"/.exec(header);
if (!m) throw new Error('scroll_script.h: no R"JS( ... )JS" literal');
const injected = m[1];

function findChrome() {
    const c = [process.env.CHROME, 'C:/Program Files/Google/Chrome/Application/chrome.exe',
        'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', '/usr/bin/chromium', '/usr/bin/chromium-browser',
        '/usr/bin/google-chrome', '/opt/pw-browsers/chromium'].filter(Boolean);
    for (const p of c) if (existsSync(p)) return p;
    throw new Error('no Chromium-family browser found; set CHROME');
}

// Page-side helpers shared by every fixture. `finish(extra)` writes the result where --dump-dom shows it.
const prelude = `
var sent = {scroll: [], edge: 0, icon: [], perf: [], state: []};
window.webkit = {messageHandlers: {
    wpebScroll: {postMessage: function (v) { sent.scroll.push(v); }},
    wpebEdge: {postMessage: function () { sent.edge++; }},
    wpebIcon: {postMessage: function (v) { sent.icon.push(v); }},
    wpebState: {postMessage: function (v) { sent.state.push(v); }},
    wpebPerf: {postMessage: function (v) { sent.perf.push(v); }}}};
function key(name, repeat, onTarget) {
    var ev = new KeyboardEvent('keydown', {key: name, repeat: !!repeat, bubbles: true, cancelable: true, composed: true});
    (onTarget || document.activeElement || document.body).dispatchEvent(ev);
    return ev;
}
// Headless Chromium under virtual time neither advances smooth-scroll animations nor fires animation frames.
// The harness makes smooth scrolls instant and drives requestAnimationFrame from a 16 ms timer, so the script's
// decisions can be tested; real animation and frame timing belong to the on-TV runs.
(function () {
    var by = Element.prototype.scrollBy;
    Element.prototype.scrollBy = function (o) { if (o && typeof o === 'object') o = {top: o.top, left: o.left, behavior: 'auto'}; return by.call(this, o); };
    var ids = 0, timers = {};
    window.requestAnimationFrame = function (cb) { var id = ++ids; timers[id] = setTimeout(function () { delete timers[id]; cb(performance.now()); }, 16); return id; };
    window.cancelAnimationFrame = function (id) { clearTimeout(timers[id]); delete timers[id]; };
})();
function wait(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
async function hold(name, count, gapMs, onTarget) {
    for (var i = 0; i < count; i++) { key(name, i > 0, onTarget); await wait(gapMs); }
    await wait(400);
}
function finish(extra) {
    var s = window.__swiftScroll || {};
    var out = Object.assign({stats: s, state: sent.state, edge: sent.edge, icons: sent.icon.length, raf: !!window.__rafWorks}, extra || {});
    var pre = document.createElement('pre');
    pre.id = 'swift-result';
    pre.textContent = JSON.stringify(out);
    document.body.appendChild(pre);
}
function filler(n) {
    var h = '';
    for (var i = 0; i < n; i++) h += '<span class="f">x</span>';
    return h;
}
`;

const tall = (px) => `<div style="height:${px}px;background:linear-gradient(#eee,#999)"></div>`;
const appShell = (inner) => `<div id="app" style="position:fixed;inset:0;overflow-y:auto">${inner}</div>`;

// Each fixture: body HTML and a test body (async, ends with finish()). `check(up, sw)` gets the upstream and the
// SwiftTV result and returns a list of failures.
const fixtures = {
    'nothing-to-scroll-6000-elements': {
        body: `<div id="pad"></div>`,
        test: `document.getElementById('pad').innerHTML = filler(6000); await hold('ArrowDown', 30, 40); finish({y: scrollY});`,
        check: (up, sw) => [
            up.stats.scans === 30 || `upstream scans once per key: ${up.stats.scans}`,
            up.stats.inspected === 30 * 5000 || `upstream inspects 5000 per key: ${up.stats.inspected}`,
            sw.stats.scans === 1 || `one scan for the whole hold: ${sw.stats.scans}`,
            sw.stats.inspected === 5000 || `inspected once: ${sw.stats.inspected}`,
            sw.stats.fallbacks === 0 && up.stats.fallbacks === 0 || 'nothing scrolls',
        ],
    },
    'web-app-container-hold-down': {
        body: appShell(`<div id="pad"></div>${tall(20000)}`),
        test: `document.getElementById('pad').innerHTML = filler(3000); await hold('ArrowDown', 30, 40);
               finish({top: document.getElementById('app').scrollTop});`,
        check: (up, sw) => [
            up.stats.scans === 30 || `upstream scans per key: ${up.stats.scans}`,
            sw.stats.scans === 1 || `stable container, one scan: ${sw.stats.scans}`,
            sw.stats.cacheHits === 29 || `the other 29 keys use the cache: ${sw.stats.cacheHits}`,
            up.top > 0 && sw.top > 0 || `both scroll the container: ${up.top} / ${sw.top}`,
            sw.stats.fallbacks <= up.stats.fallbacks || `no extra steps: ${sw.stats.fallbacks} vs upstream ${up.stats.fallbacks}`,
            Math.abs(sw.top - up.top) <= innerStep || `same distance as upstream: ${sw.top} vs ${up.top}`,
        ],
    },
    'document-scrolls': {
        body: tall(20000),
        test: `await hold('ArrowDown', 10, 40); finish({y: scrollY});`,
        check: (up, sw) => [
            up.stats.scans === 0 && sw.stats.scans === 0 || 'no scan when the document scrolls',
            up.y > 0 && Math.abs(sw.y - up.y) <= innerStep || `same distance: ${sw.y} vs ${up.y}`,
        ],
    },
    'up-at-top-brings-toolbar': {
        body: tall(20000),
        test: `key('ArrowUp'); await wait(300); key('ArrowUp', true); await wait(300); finish({y: scrollY});`,
        check: (up, sw) => [
            up.edge === 1 && sw.edge === 1 || `one edge message for the press, none for the repeat: ${up.edge} / ${sw.edge}`,
        ],
    },
    'site-handles-the-key': {
        body: appShell(tall(20000)),
        test: `addEventListener('keydown', function (e) { e.preventDefault(); });
               await hold('ArrowDown', 5, 40); key('ArrowUp'); await wait(300);
               finish({top: document.getElementById('app').scrollTop});`,
        check: (up, sw) => [
            up.top === 0 && sw.top === 0 || 'a prevented key never scrolls',
            up.edge === 0 && sw.edge === 0 || 'and never brings the toolbar',
        ],
    },
    'typing-is-left-alone': {
        body: appShell(`<div id="ed" contenteditable="true" tabindex="0">text</div><select id="sel"><option>a</option><option>b</option></select>
                        <input id="in">${tall(20000)}`),
        test: `for (const id of ['ed', 'sel', 'in']) { document.getElementById(id).focus(); await hold('ArrowDown', 3, 40); }
               finish({top: document.getElementById('app').scrollTop});`,
        check: (up, sw) => [
            up.stats.keys === 0 && sw.stats.keys === 0 || `no key is taken from an editable: ${up.stats.keys} / ${sw.stats.keys}`,
            up.top === 0 && sw.top === 0 || 'nothing scrolls',
        ],
    },
    'input-inside-a-shadow-root': {
        body: appShell(`<div id="host"></div>${tall(20000)}`),
        test: `var root = document.getElementById('host').attachShadow({mode: 'open'});
               root.innerHTML = '<input id="deep">'; root.getElementById('deep').focus();
               await hold('ArrowDown', 3, 40); finish({top: document.getElementById('app').scrollTop});`,
        check: (up, sw) => [
            sw.stats.keys === 0 && sw.top === 0 || `SwiftTV sees the input inside the shadow root: ${sw.stats.keys} keys`,
            up.stats.keys === 3 || `(upstream does not: ${up.stats.keys})`,
        ],
    },
    'nested-box-at-its-end-hands-over': {
        body: appShell(`<div id="inner" style="height:300px;overflow-y:auto"><a id="link" href="#" tabindex="0">link</a>${tall(900)}</div>${tall(20000)}`),
        test: `var inner = document.getElementById('inner'); document.getElementById('link').focus({preventScroll: true});
               key('ArrowDown'); await wait(700);
               var movedInner = inner.scrollTop;
               inner.scrollTop = inner.scrollHeight; await wait(50);
               key('ArrowDown'); await wait(700);
               finish({movedInner: movedInner, top: document.getElementById('app').scrollTop});`,
        check: (up, sw) => [
            sw.movedInner > 0 || `the box around the focused link scrolls first: ${sw.movedInner}`,
            sw.top > 0 || `at its end the outer container takes over: ${sw.top}`,
        ],
    },
    'spa-root-replaced': {
        body: appShell(tall(20000)),
        test: `await hold('ArrowDown', 3, 150);
               var old = document.getElementById('app'); var oldTop = old.scrollTop; old.remove();
               var fresh = document.createElement('div'); fresh.id = 'app2';
               fresh.style.cssText = 'position:fixed;inset:0;overflow-y:auto'; fresh.innerHTML = '${tall(20000)}';
               document.body.appendChild(fresh);
               await hold('ArrowDown', 3, 150);
               finish({oldTop: oldTop, top: fresh.scrollTop});`,
        check: (up, sw) => [
            sw.oldTop > 0 && sw.top > 0 || `the new root scrolls after the old one went: ${sw.oldTop} / ${sw.top}`,
            sw.stats.scans === 2 || `one scan per root: ${sw.stats.scans}`,
            up.stats.scans === 6 || `upstream: one per key: ${up.stats.scans}`,
        ],
    },
    'container-hidden-then-other-shown': {
        body: appShell(tall(20000)) + `<div id="app2" style="position:fixed;inset:0;overflow-y:auto;display:none">${tall(20000)}</div>`,
        test: `await hold('ArrowDown', 2, 150);
               document.getElementById('app').style.display = 'none'; document.getElementById('app2').style.display = 'block';
               await hold('ArrowDown', 2, 150);
               finish({top: document.getElementById('app2').scrollTop});`,
        check: (up, sw) => [
            sw.top > 0 || 'a hidden container is dropped and the visible one found',
            sw.stats.scans === 2 || `scans: ${sw.stats.scans}`,
        ],
    },
    'direction-change-cancels': {
        body: appShell(tall(20000)),
        test: `var app = document.getElementById('app'); app.scrollTop = 4000; await wait(50);
               key('ArrowDown'); await wait(30); key('ArrowUp'); await wait(700);
               finish({top: app.scrollTop});`,
        check: (up, sw) => [
            sw.stats.cancelled === 1 || `the overtaken Down is cancelled: ${sw.stats.cancelled}`,
            sw.top < 4000 || `only Up acts: ${sw.top}`,
        ],
    },
    'tab-state-for-the-discard-policy': {
        body: `<form id="f"><input id="a"><textarea id="b"></textarea><input id="c" type="checkbox"></form>${tall(5000)}`,
        test: `function type(id, text) { var el = document.getElementById(id); el.value = text; el.dispatchEvent(new Event('input', {bubbles: true})); }
               await wait(700);                       // the first report: nothing typed, at the top
               type('c', 'on'); await wait(700);      // a checkbox is not unsaved text
               type('a', 'secret words'); await wait(700);
               scrollTo(0, 1234); document.dispatchEvent(new Event('scroll')); await wait(700);
               type('a', ''); await wait(6000);       // emptied again: noticed by the slow re-check or the next event
               type('b', 'more'); await wait(700);
               document.getElementById('f').dispatchEvent(new Event('submit', {bubbles: true, cancelable: true})); await wait(700);
               finish({});`,
        check: (up, sw) => [
            JSON.stringify(sw.state) === JSON.stringify(['0 0', '2 0', '2 1234', '0 1234', '2 1234', '0 1234']) || `state messages: ${JSON.stringify(sw.state)}`,
            JSON.stringify(up.state) === JSON.stringify(sw.state) || 'the same with upstream scrolling (independent of the flags)',
            !JSON.stringify(sw.state).includes('secret') || 'no field content leaves the page',
        ],
    },
    'icon-lookups-are-debounced': {
        body: tall(100),
        test: `await wait(50);
               for (var i = 0; i < 40; i++) { var meta = document.createElement('meta'); meta.name = 'x' + i; document.head.appendChild(meta);
                   document.title = 't' + i; await wait(20); }
               for (var j = 0; j < 3; j++) { var l = document.createElement('link'); l.rel = 'icon'; l.type = 'image/png'; l.href = '/i' + j + '.png';
                   document.head.appendChild(l); }
               await wait(600);
               finish({lookups: window.__swiftScroll.iconLookups});`,
        check: (up, sw) => [
            up.lookups >= 40 || `upstream looks once per head change: ${up.lookups}`,
            sw.lookups <= 6 || `SwiftTV only when a link changed, once per burst: ${sw.lookups}`,
            sw.icons >= 1 && up.icons >= 1 || 'the icon is still reported',
        ],
    },
};
const innerStep = 400;  // px: one repeat step of slack when comparing distances

const configs = {
    upstream: '{cache: false, raf: false, icons: false, debug: false, test: true}',
    swifttv: '{cache: true, raf: false, icons: true, debug: false, test: true}',
    'swifttv+raf': '{cache: true, raf: true, icons: true, debug: false, test: true}',
};

const chrome = findChrome();
const dir = mkdtempSync(join(tmpdir(), 'swifttv-scroll-'));
const keep = process.argv.includes('--keep');
const jsonAt = process.argv.indexOf('--json');
const results = {};
let failed = 0;

function run(name, cfgName) {
    const f = fixtures[name];
    const file = join(dir, `${name}.${cfgName.replace('+', '-')}.html`);
    writeFileSync(file, `<!doctype html><html><head><meta charset="utf-8"><title>${name}</title>
<style>html,body{margin:0}</style></head><body>${f.body}
<script>${prelude}</script>
<script>var SWIFT_CFG = ${configs[cfgName]};\n${injected}</script>
<script>(async function () { try { if (document.readyState !== 'complete') await new Promise(function (r) { addEventListener('load', r); });
 await wait(60); var rafSeen = false; requestAnimationFrame(function () { rafSeen = true; }); await wait(100); window.__rafWorks = rafSeen;
 ${f.test} } catch (e) { finish({error: String(e && e.stack || e)}); } })();</script>
</body></html>`);
    const out = execFileSync(chrome, ['--headless=new', '--disable-gpu', '--no-sandbox', '--hide-scrollbars', '--window-size=1280,720',

        `--user-data-dir=${join(dir, 'profile-' + cfgName.replace('+', '-'))}`, '--virtual-time-budget=20000', '--dump-dom',
        pathToFileURL(file).href], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], timeout: 120000 });
    const r = /<pre id="swift-result">([\s\S]*?)<\/pre>/.exec(out);
    if (!r) throw new Error(`${name} (${cfgName}): the page did not finish`);
    const json = JSON.parse(r[1].replace(/&quot;/g, '"').replace(/&amp;/g, '&').replace(/&lt;/g, '<').replace(/&gt;/g, '>'));
    if (json.error) throw new Error(`${name} (${cfgName}): ${json.error}`);
    return json;
}

for (const name of Object.keys(fixtures)) {
    try {
        const up = run(name, 'upstream'), sw = run(name, 'swifttv'), raf = run(name, 'swifttv+raf');
        results[name] = { upstream: up, swifttv: sw, 'swifttv+raf': raf };
        const problems = fixtures[name].check(up, sw).filter((x) => x !== true);
        // The frame-based variant must reach the same decisions; only its delay may differ.
        const rafProblems = fixtures[name].check(up, raf).filter((x) => x !== true).map((x) => `[raf] ${x}`);
        const all = problems.concat(rafProblems);
        const delay = (r) => (r.stats.fallbacks ? Math.round(r.stats.delayMs / r.stats.fallbacks) + ' ms' : '-');
        console.log(`${all.length ? 'FAIL' : 'ok  '} ${name}  scans ${up.stats.scans}/${sw.stats.scans}  inspected ${up.stats.inspected}/${sw.stats.inspected}` +
            `  fallback delay ${delay(sw)} (raf ${delay(raf)})`);
        for (const p of all) console.log(`       ${p}`);
        failed += all.length ? 1 : 0;
    } catch (e) {
        console.log(`FAIL ${name}: ${e.message}`);
        failed++;
    }
}
if (jsonAt > 0) writeFileSync(process.argv[jsonAt + 1], JSON.stringify(results, null, 1));
if (!keep) rmSync(dir, { recursive: true, force: true });
else console.log(`fixtures kept in ${dir}`);
console.log(failed ? `${failed} fixture(s) failed` : `all ${Object.keys(fixtures).length} fixtures passed (columns: upstream/SwiftTV)`);
process.exit(failed ? 1 : 0);
