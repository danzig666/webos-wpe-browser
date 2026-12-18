/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The script wpe-engine injects into every top-level page (its own world): whether the page is at its top (for the
 * UI's toolbar), the arrow-key scroll fallback, and the page's icon. Kept in a header of its own so that
 * tools/swifttv/scroll-test can load the very same text into a desktop browser.
 *
 * The engine puts `var SWIFT_CFG = {cache, raf, icons, debug};` in front (engine/src/main.cpp, scroll_script()):
 *   cache  SwiftTV's key fallback: a cached scroll target and one cancellable sequence of checks.
 *          false = upstream Wren's handler, unchanged: up to 5000 elements inspected per key on a page whose
 *          document does not scroll, and one independent 120 ms timer per key repeat.
 *   raf    with cache: check two animation frames after the key instead of after 120 ms (the 120 ms stay as the
 *          upper bound). Experimental until measured on a TV.
 *   icons  debounce the icon lookup and only look again when a <link> came or went.
 *   debug  counters to the engine log (through the wpebPerf handler).
 */
#ifndef WPEB_SCROLL_SCRIPT_H
#define WPEB_SCROLL_SCRIPT_H

static const char *const kScrollScript = R"JS((function () {
    var CFG = (typeof SWIFT_CFG === 'object' && SWIFT_CFG) || {cache: false, raf: false, icons: false, debug: false};
    // (CFG.test is set only by tools/swifttv/scroll-test, whose input events are synthetic.)
    var handlers = window.webkit.messageHandlers;
    // Whether the page is scrolled to its top, for the UI's toolbar (shown at the top, hidden once the page scrolls).
    // Pages that scroll an element instead of the document (web apps) count too: scroll events are caught on the way
    // down (capture) from any large scroller.
    var last = null;
    function report(top) {
        if (top === last) return;
        last = top;
        handlers.wpebScroll.postMessage(top);
    }
    function pageTop() {
        var e = document.scrollingElement || document.documentElement;
        return (window.scrollY || (e ? e.scrollTop : 0)) <= 2;
    }
    addEventListener('scroll', function (ev) {
        var t = ev.target;
        if (t === document || t === window || t === document.scrollingElement) { report(pageTop()); return; }
        if (t && t.clientHeight > innerHeight * 0.5) report(t.scrollTop <= 2 && pageTop());
    }, {capture: true, passive: true});
    // Back/forward puts a page back at its old position, after this script ran and without a scroll event. Look
    // again shortly after the page shows (always sent: the UI may have seen other pages meanwhile).
    function recheck() {
        last = null;
        report(pageTop());
        [150, 600, 1500].forEach(function (ms) { setTimeout(function () { last = null; report(pageTop()); }, ms); });
    }
    addEventListener('pageshow', recheck);
    recheck();

    // ---- arrow keys that changed nothing -----------------------------------------------------------------
    // Up / Down that changed nothing: spatial navigation moved no focus, nothing scrolled and the page did not take
    // the key (defaultPrevented: web apps with their own remote handling). Down then scrolls the content box itself;
    // Up does too unless the content is at its top, where it brings the toolbar (wpebEdge). Typing never counts.
    var stats = {keys: 0, scans: 0, inspected: 0, cacheHits: 0, fallbacks: 0, edges: 0, skippedOwn: 0, cancelled: 0,
                 delayMs: 0};
    window.__swiftScroll = stats;  // this world only: pages cannot see it

    // The largest element that scrolls vertically and covers most of the screen (web apps, sites with a fixed
    // layout). Spatial navigation only scrolls the box that holds the focused link, so with nothing focusable on
    // screen such a box never moves under the arrow keys. This is the expensive part: every element is looked at.
    function scanForContainer() {
        stats.scans++;
        var best = null, bestArea = innerWidth * innerHeight * 0.3;
        var all = document.body ? document.body.getElementsByTagName('*') : [];
        for (var i = 0; i < all.length && i < 5000; i++) {
            var el = all[i];
            stats.inspected++;
            if (el.scrollHeight <= el.clientHeight + 4 || el.clientHeight < innerHeight * 0.4) continue;
            var oy = getComputedStyle(el).overflowY;
            if (oy !== 'auto' && oy !== 'scroll' && oy !== 'overlay') continue;
            var area = el.clientWidth * el.clientHeight;
            if (area > bestArea) { best = el; bestArea = area; }
        }
        return best;
    }
    function docScroller() {
        var doc = document.scrollingElement || document.documentElement;
        return doc && doc.scrollHeight > doc.clientHeight + 4 ? doc : null;
    }

    if (!CFG.cache) {
        // Upstream Wren's handler, as it was.
        var scroller = function () {
            var doc = document.scrollingElement || document.documentElement;
            if (doc && doc.scrollHeight > doc.clientHeight + 4) return doc;
            return scanForContainer() || doc;
        };
        addEventListener('keydown', function (ev) {
            if (ev.key !== 'ArrowUp' && ev.key !== 'ArrowDown') return;
            var a = document.activeElement;
            if (a && (a.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(a.tagName))) return;
            stats.keys++;
            var y = window.scrollY, s = scroller(), st = s ? s.scrollTop : 0;
            setTimeout(function () {
                if (ev.defaultPrevented || document.activeElement !== a || window.scrollY !== y) return;
                if (s && s.scrollTop !== st) return;
                var up = ev.key === 'ArrowUp';
                if (s && (up ? s.scrollTop > 2 : s.scrollTop + s.clientHeight < s.scrollHeight - 2)) {
                    var step = Math.round(Math.min(s.clientHeight, innerHeight) * (ev.repeat ? 0.15 : 0.4));
                    stats.fallbacks++;
                    s.scrollBy({top: up ? -step : step, behavior: ev.repeat ? 'auto' : 'smooth'});
                } else if (up && !ev.repeat && pageTop()) {
                    stats.edges++;
                    handlers.wpebEdge.postMessage(1);
                }
            }, 120);
        }, {capture: true});
    } else {
        // SwiftTV. The scroll target is remembered per document and checked with a few property reads when used;
        // the full search runs only on a real miss, and a miss is itself remembered for a moment, so holding Down
        // on a page with nothing to scroll does not search on every repeat.
        var kMissTtlMs = 1500, kCheckMs = 120, kMaxAncestors = 40;
        var cached = null;       // WeakRef (or holder) of the known container; the document is never cached
        var missUntil = 0;       // no container was found; do not search again before this time
        var ownScrollAt = -1;    // when this script last scrolled something itself
        var pending = [];        // keys waiting for their check, oldest first
        var timer = 0, frame = 0;

        function now() { return performance.now(); }
        function hold(el) { return typeof WeakRef === 'function' ? new WeakRef(el) : {deref: function () { return el; }}; }
        function forget() { cached = null; missUntil = 0; }
        function scrollsVertically(el) {
            if (el.scrollHeight <= el.clientHeight + 4) return false;
            var oy = getComputedStyle(el).overflowY;
            return oy === 'auto' || oy === 'scroll' || oy === 'overlay';
        }
        function canMove(el, up) { return up ? el.scrollTop > 2 : el.scrollTop + el.clientHeight < el.scrollHeight - 2; }
        // A remembered container is still good while it is in the document, on screen and scrollable.
        function stillValid(el) {
            return !!el && el.isConnected && el.clientHeight >= innerHeight * 0.4 && el.getClientRects().length > 0 &&
                   scrollsVertically(el);
        }
        function deepActive() {
            var a = document.activeElement;
            while (a && a.shadowRoot && a.shadowRoot.activeElement) a = a.shadowRoot.activeElement;
            return a;
        }
        function parentOf(el) {
            if (el.parentElement) return el.parentElement;
            var root = el.getRootNode ? el.getRootNode() : null;
            return root && root.host ? root.host : null;  // out of a shadow tree
        }
        // What should move for this key. Order: a scrollable box around the focused element that can still move
        // this way (a nested box at its end hands over to the next one out), then the document, then the known
        // container, then a search.
        function target(focused, up) {
            var doc = document.scrollingElement || document.documentElement, n = 0;
            for (var el = focused ? parentOf(focused) : null; el && el !== doc && el !== document.body && n < kMaxAncestors;
                 el = parentOf(el), n++) {
                if (el.clientHeight >= 48 && scrollsVertically(el) && canMove(el, up)) return el;
            }
            var d = docScroller();
            if (d) return d;
            var known = cached ? cached.deref() : null;
            if (known) {
                if (stillValid(known)) { stats.cacheHits++; return known; }
                cached = null;
            }
            if (now() < missUntil) { stats.cacheHits++; return doc; }
            var found = scanForContainer();
            if (found) cached = hold(found);
            else missUntil = now() + kMissTtlMs;
            return found || doc;
        }
        // The document changed under us in a way property reads on the old container cannot show: look again.
        ['pageshow', 'popstate', 'hashchange', 'resize', 'load', 'DOMContentLoaded'].forEach(function (type) {
            addEventListener(type, forget, {capture: true, passive: true});
        });

        function cancelAll() {
            stats.cancelled += pending.length;
            pending.length = 0;
            if (timer) { clearTimeout(timer); timer = 0; }
            if (frame) { cancelAnimationFrame(frame); frame = 0; }
        }
        function settle(p) {
            var ev = p.ev;
            if (ev.defaultPrevented || deepActive() !== p.focused || window.scrollY !== p.y) return;
            var s = p.s;
            if (s && !s.isConnected) return;
            if (s && s.scrollTop !== p.st) {
                // It moved since the key: natively, or by an earlier key of this same hold that we scrolled for
                // (upstream skipped those the same way, through the changed position; counted here).
                if (ownScrollAt >= p.at) stats.skippedOwn++;
                return;
            }
            var up = ev.key === 'ArrowUp';
            if (s && canMove(s, up)) {
                // While a key is held, at most one step per check interval, whatever the check's own delay: the
                // frame-based check would otherwise act on every repeat and scroll several times upstream's speed.
                if (ev.repeat && ownScrollAt >= 0 && now() - ownScrollAt < kCheckMs - 16) { stats.skippedOwn++; return; }
                var step = Math.round(Math.min(s.clientHeight, innerHeight) * (ev.repeat ? 0.15 : 0.4));
                stats.fallbacks++;
                stats.delayMs += now() - p.at;
                ownScrollAt = now();
                s.scrollBy({top: up ? -step : step, behavior: ev.repeat ? 'auto' : 'smooth'});
            } else if (up && !ev.repeat && pageTop()) {
                stats.edges++;
                handlers.wpebEdge.postMessage(1);
            }
        }
        function run() {
            timer = 0;
            if (frame) { cancelAnimationFrame(frame); frame = 0; }
            var t = now();
            while (pending.length && pending[0].due <= t + 1) settle(pending.shift());
            schedule();
        }
        function schedule() {
            if (!pending.length || timer) return;
            var head = pending[0];
            timer = setTimeout(run, Math.max(0, head.due - now()));
            if (CFG.raf && !frame) {
                // Two frames after the key a native scroll or focus move would show; do not wait the full 120 ms.
                frame = requestAnimationFrame(function () {
                    frame = requestAnimationFrame(function () {
                        frame = 0;
                        var cutoff = now() - 20;
                        for (var i = 0; i < pending.length; i++) if (pending[i].at <= cutoff) pending[i].due = 0;
                        if (timer) { clearTimeout(timer); timer = 0; }
                        run();
                    });
                });
            }
        }
        addEventListener('keydown', function (ev) {
            if (ev.key !== 'ArrowUp' && ev.key !== 'ArrowDown') return;
            var a = deepActive();
            if (a && (a.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(a.tagName))) return;
            stats.keys++;
            var up = ev.key === 'ArrowUp';
            // A change of direction or of focus makes older keys of the sequence pointless.
            if (pending.length && (pending[pending.length - 1].ev.key !== ev.key || pending[pending.length - 1].focused !== a))
                cancelAll();
            var s = target(a, up), t = now();
            pending.push({ev: ev, focused: a, y: window.scrollY, s: s, st: s ? s.scrollTop : 0, at: t, due: t + kCheckMs});
            schedule();
        }, {capture: true});
        // Leaving the page (another tab, the toolbar) ends the sequence; a pending fallback must not fire later.
        addEventListener('blur', cancelAll);
        addEventListener('pagehide', cancelAll);
        document.addEventListener('visibilitychange', function () { if (document.hidden) cancelAll(); });
    }
    if (CFG.debug) {
        setInterval(function () {
            if (!stats.keys) return;
            handlers.wpebPerf.postMessage('scroll-fallback keys ' + stats.keys + ' scans ' + stats.scans + ' inspected ' +
                stats.inspected + ' cache-hits ' + stats.cacheHits + ' fallbacks ' + stats.fallbacks + ' edges ' + stats.edges +
                ' skipped-own ' + stats.skippedOwn + ' cancelled ' + stats.cancelled + ' mean-delay ' +
                (stats.fallbacks ? Math.round(stats.delayMs / stats.fallbacks) : 0) + 'ms mode ' +
                (CFG.cache ? (CFG.raf ? 'cache+raf' : 'cache') : 'upstream'));
            stats.keys = 0;
        }, 5000);
    }

    // ---- what discarding this page would lose -----------------------------------------------------------
    // For SwiftTV's tab policy: whether the user typed into a field that still holds text, whether a file was
    // chosen for upload, and where the page is scrolled to. Only "yes/no" and a number leave the page; no field
    // content is read beyond its length. "<flags> <scrollY>", flags: 2 unsaved input, 4 upload.
    if (handlers.wpebState) {
        var typed = [], transfer = false, sentState = null, stateTimer = 0, dirtyTimer = 0;
        var holdsText = function (el) {
            if (!el.isConnected) return false;
            if (el.isContentEditable) return (el.textContent || '').length > 0;
            return typeof el.value === 'string' && el.value.length > 0;
        };
        var postState = function () {
            stateTimer = 0;
            typed = typed.filter(holdsText);
            var msg = ((typed.length ? 2 : 0) | (transfer ? 4 : 0)) + ' ' + Math.round(window.scrollY || 0);
            if (msg !== sentState) { sentState = msg; handlers.wpebState.postMessage(msg); }
            // A page may empty its fields itself (a chat box after sending): look again while something is held.
            if (typed.length && !dirtyTimer) dirtyTimer = setTimeout(function () { dirtyTimer = 0; postState(); }, 5000);
        };
        var stateSoon = function () { if (!stateTimer) stateTimer = setTimeout(postState, 500); };
        addEventListener('input', function (ev) {
            if (!ev.isTrusted && !CFG.test) return;  // typed by the user, not set by a script
            var t = ev.composedPath ? ev.composedPath()[0] : ev.target;
            if (!t || !(t.isContentEditable || /^(INPUT|TEXTAREA)$/.test(t.tagName))) return;
            if (t.type === 'file') { transfer = !!(t.files && t.files.length); stateSoon(); return; }
            if (/^(checkbox|radio|range|color|button|submit|reset|hidden)$/.test(t.type || '')) return;
            if (typed.indexOf(t) < 0 && typed.length < 32) typed.push(t);
            stateSoon();
        }, {capture: true, passive: true});
        addEventListener('change', function (ev) {
            var t = ev.target;
            if (t && t.tagName === 'INPUT' && t.type === 'file') { transfer = !!(t.files && t.files.length); stateSoon(); }
        }, {capture: true, passive: true});
        // A submitted form's text is no longer unsaved (the navigation that follows starts a new page anyway).
        addEventListener('submit', function (ev) {
            var form = ev.target;
            typed = typed.filter(function (el) { return el.form !== form; });
            stateSoon();
        }, {capture: true, passive: true});
        addEventListener('scroll', stateSoon, {capture: true, passive: true});
        addEventListener('pageshow', function () { typed = []; transfer = false; sentState = null; stateSoon(); });
    }

    // ---- the page's icon ---------------------------------------------------------------------------------
    // The page's icon for the UI's tabs, tiles and bookmarks: apple-touch-icon (large, made for home screens), else
    // the largest icon link in a format the UI decodes (PNG, SVG, WebP, JPEG, GIF; not ICO). Sent after load and
    // again when the head changes (single-page apps).
    var lastIcon = null, iconLookups = 0;
    stats.iconLookups = 0;
    function sendIcon() {
        stats.iconLookups = ++iconLookups;
        var best = null, bestScore = -1;
        var links = document.querySelectorAll('link[rel]');
        for (var i = 0; i < links.length; i++) {
            var l = links[i], rel = (l.getAttribute('rel') || '').toLowerCase(), href = l.href || '';
            if (!href || href.indexOf('data:') === 0) continue;
            var touch = rel.indexOf('apple-touch-icon') >= 0, icon = /(^|\s)icon(\s|$)/.test(rel);
            if (!touch && !icon) continue;
            var type = (l.getAttribute('type') || '').toLowerCase(), path = href.split(/[?#]/)[0].toLowerCase();
            if (/\.ico$/.test(path) || type.indexOf('icon') >= 0) continue;
            if (!touch && !/\.(png|svg|webp|jpe?g|gif)$/.test(path) && !/png|svg|webp|jpeg|gif/.test(type)) continue;
            var size = 0, m = /(\d+)x\d+/.exec(l.getAttribute('sizes') || '');
            if (m) size = parseInt(m[1], 10);
            if (/\.svg$/.test(path) || type.indexOf('svg') >= 0) size = 256;
            var score = (touch ? 1000 : 0) + Math.min(size || 32, 512);
            if (score > bestScore) { best = href; bestScore = score; }
        }
        best = best || '';
        if (best === lastIcon) return;
        lastIcon = best;
        handlers.wpebIcon.postMessage(best);
    }
    addEventListener('load', function () { sendIcon(); setTimeout(sendIcon, 2000); });
    addEventListener('pageshow', function () { lastIcon = null; sendIcon(); });
    if (document.head) {
        if (!CFG.icons) {
            // Upstream: one lookup 300 ms after every change of the head's children.
            new MutationObserver(function () { setTimeout(sendIcon, 300); }).observe(document.head, {childList: true});
        } else {
            // Only a <link> coming or going can change the answer, and a burst of them needs one lookup.
            var iconTimer = 0;
            var isLink = function (nodes) {
                for (var i = 0; i < nodes.length; i++) if (nodes[i].nodeName === 'LINK') return true;
                return false;
            };
            new MutationObserver(function (records) {
                var relevant = false;
                for (var i = 0; i < records.length && !relevant; i++)
                    relevant = isLink(records[i].addedNodes) || isLink(records[i].removedNodes);
                if (!relevant) return;
                if (iconTimer) clearTimeout(iconTimer);
                iconTimer = setTimeout(function () { iconTimer = 0; sendIcon(); }, 300);
            }).observe(document.head, {childList: true});
        }
    }
})();)JS";

#endif /* WPEB_SCROLL_SCRIPT_H */
