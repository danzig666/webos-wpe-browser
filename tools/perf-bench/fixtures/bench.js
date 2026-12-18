/* SPDX-License-Identifier: GPL-3.0-or-later
 * Shared by the SwiftTV benchmark fixtures (tools/perf-bench). Results go to the test server's log
 * (GET /log?<line>, tools/eme-test/minihttpd.c), one line each, starting with the fixture's name.
 * FIXTURES_REV is recorded with every run so results from different fixture versions are never mixed. */
var FIXTURES_REV = 1;
var bench = (function () {
    var name = (location.pathname.split('/').pop() || 'page').replace(/\.html$/, '');
    var q = new URLSearchParams(location.search);
    // Opened from a file (tools/perf-bench/selftest.mjs) there is no server: lines go into the page instead.
    var local = location.protocol === 'file:';
    function log(msg) {
        if (local) { var pre = document.getElementById('benchlog') || document.body.appendChild(Object.assign(document.createElement('pre'), {id: 'benchlog'})); pre.textContent += name + ' ' + msg + '\n'; return; }
        try { new Image().src = '/log?' + encodeURIComponent(name + ' ' + msg); } catch (e) {}
    }
    addEventListener('error', function (e) { log('JSERROR ' + (e.message || e.type)); });
    function nav() {
        var n = performance.getEntriesByType('navigation')[0], fcp = 0;
        performance.getEntriesByType('paint').forEach(function (p) { if (p.name === 'first-contentful-paint') fcp = p.startTime; });
        return n ? ' dcl=' + Math.round(n.domContentLoadedEventEnd) + ' load=' + Math.round(n.loadEventStart) + ' fcp=' + Math.round(fcp) : '';
    }
    // The deterministic "a person could use the page now" mark: called by each fixture when its content is in
    // place and its main thread is free. Milliseconds since the navigation started (page clock).
    function ready() { log('ready t=' + Math.round(performance.now()) + nav() + ' rev=' + FIXTURES_REV); }
    function stats(v) {
        v = v.slice().sort(function (a, b) { return a - b; });
        if (!v.length) return 'n=0';
        var sum = v.reduce(function (s, x) { return s + x; }, 0);
        var p = function (f) { return v[Math.min(v.length - 1, Math.max(0, Math.ceil(f * v.length) - 1))].toFixed(1); };
        return 'n=' + v.length + ' median=' + p(0.5) + ' p95=' + p(0.95) + ' p99=' + p(0.99) + ' max=' + v[v.length - 1].toFixed(1) +
               ' over33=' + v.filter(function (x) { return x > 33.4; }).length + ' over100=' + v.filter(function (x) { return x > 100; }).length +
               ' fps=' + (1000 * v.length / sum).toFixed(1);
    }
    // requestAnimationFrame callback intervals for `ms`. These are main-thread callbacks, not presented frames.
    function rafIntervals(ms, each, done) {
        var iv = [], last = 0, start = 0;
        requestAnimationFrame(function step(ts) {
            if (!start) start = last = ts; else { iv.push(ts - last); last = ts; }
            if (each) each(ts - start);
            if (ts - start < ms) requestAnimationFrame(step); else done(iv);
        });
    }
    function end() { log('ended'); }
    return {name: name, q: q, log: log, ready: ready, stats: stats, rafIntervals: rafIntervals, end: end,
            num: function (k, d) { return q.has(k) ? +q.get(k) : d; }};
})();
