# Benchmark fixtures

Local, deterministic pages for `tools/perf-bench/run.sh`, served on the TV by `tools/eme-test/minihttpd` from a
temporary folder and reporting through `GET /log?<line>`. Every line starts with the fixture's name; `ready` is the
page's interaction-ready mark, `ended` its end. `bench.js` carries `FIXTURES_REV`: bump it when a fixture changes
what it measures.

| Page | What it exercises | Driven by |
|---|---|---|
| `long.html` | long article, self-scrolling; rAF callback intervals | itself |
| `nested.html` | web-app container with a nested list; key-to-scroll delay (page clock) | the remote (or `?auto=1`) |
| `elements.html` | 6000 elements, nothing to scroll (`?app=1`: a container at the end); main-thread cost per arrow key | the remote |
| `head-churn.html` | title, `<meta>` and icon changes 20 times a second | itself |
| `dom-replace.html` | a 500-node subtree replaced 30 times a second | itself |
| `delayed-script.html` | long tasks after load; counts the input it receives meanwhile | itself + the remote |
| `forms.html` | text, password, textarea, select, checkbox, contenteditable, file | the remote |
| `popup.html`, `popup-child.html` | window.open, opener messages, window.close | the remote |
| `media.html` | clear video: first picture, dropped frames, seek recovery | itself (needs `clip.mp4`) |
| `corners.html` | pointer hit testing in the four corners and the centre, CSS viewport and devicePixelRatio (render modes, zoom) | the remote |
| `idle.html` | nothing: idle CPU of every process | - |
| `tab-pressure.html` | a tab holding `?mb=` MB; shows a discard-and-reload | itself |

Numbers from these pages are JavaScript clocks on the page's main thread. They are not what the panel shows:
compositor presentation and the app's own process figures come from the app's `perf` log line (flag `perf_log=1`).
