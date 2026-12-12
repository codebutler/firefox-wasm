# gecko.js

Embeddable **Gecko** — Firefox's rendering engine — compiled to WebAssembly, as an
ESM library with a small API class. It lays out and paints real web content into a
`<canvas>` entirely in the browser tab and forwards mouse/keyboard/wheel input.

```ts
import { Gecko } from 'gecko.js';

const gecko = new Gecko({ canvas: document.querySelector('canvas')! });
await gecko.init();
await gecko.load('data:text/html,<h1>hello from Gecko</h1>');
```

## What it ships

The library bundle (`dist/gecko.js`) **inlines** the emscripten glue (`gecko.js`)
and the pthread worker (`gecko.worker.js`) — they run from Blob URLs, so you never
serve them. The only assets you serve are the two large binaries, **`gecko.wasm`**
and **`gecko.data`** (they ship in `dist/`; point libxul at where you serve them
with `assetBase`). Because pthreads need `SharedArrayBuffer`, the page must be
**cross-origin isolated** (`Cross-Origin-Opener-Policy: same-origin` +
`Cross-Origin-Embedder-Policy: require-corp`).

`gecko.data` contains only the **minimal GRE** needed to render a web page. Larger
trees that a basic embed doesn't need — notably the Firefox front-end (`browser/`)
— are left out; supply them yourself with an `fs` provider.

## `GeckoOptions`

| option | meaning |
| --- | --- |
| `canvas` | the page `<canvas>` to paint into (software composited) |
| `env` | extra engine env vars (e.g. `{ GECKO_CHROME: '1' }`) |
| `fs` | `{ readFile, readdir }` supplying GRE files beyond the baked set (mounted under `/gre`) |
| `wispUrl` | WISP websocket endpoint; Necko fetches `http(s)://` over it |
| `assetBase` | URL prefix where you serve `gecko.wasm` + `gecko.data` (default `./`, relative to the page) |
| `tcpTransport` | optional embedder TCP factory (Necko sockets); when set, WISP is unused |
| `onFrame` | optional; called after pixels reach the canvas. Use to invalidate an embedding compositor. GPU reports continue beyond startup only when subscribed; software reports follow the blit. No callbacks after destruction. |
| `onLocationChange` | optional; top-level location changes (`nsIWebProgressListener`) |
| `onContextMenu` | optional; content context-menu payload (engine rolls up XUL first). Unset → XUL menus paint on the canvas |
| `onPopups` | optional; tight BGRA frames for `<select>` / autocomplete (`nsMenuPopupFrame`). Empty array = closed. Unset → canvas overlay |
| `onImeState` | optional; called when focused editable state (`none` / `text` / `password`), active IME composition state, or the caret/composition bounding rect (CSS logical px) changes, or when Gecko requests commit/cancel |
| `onSave` | optional; choose a host destination for native downloads and `save()`. Return a `{ name, write(blob), error(message) }` target or `null` to cancel; honor its abort signal. |
| `dpr` / `devicePixelRatio` | optional backing device pixel ratio, clamped to `[0.5, 4.0]` (defaults to `1.0` when omitted or `<= 0`) |
| `locateFile`, `print`, `printErr`, `width`, `height`, `forwardInput` | as named |

### TCP destinations

The socket bridge supports IPv4 and IPv6 for both `tcpTransport` and WISP.
Transport callbacks receive a hostname or an unbracketed IP literal, plus a
separate port. IPv4-mapped IPv6 addresses normalize to IPv4 at this boundary;
Emscripten's synthetic addresses still resolve back to their original hostname.
Socket address queries retain the original family and IPv6 scope ID. A custom
`tcpTransport` receives the numeric scope ID as its fourth argument when it sets
`supportsScopes = true`; otherwise nonzero scopes return `EOPNOTSUPP`. The WISP
fallback also rejects nonzero scopes because its protocol has no interface
selection. IPv4-mapped IPv6 with a nonzero scope returns `EINVAL` rather than
discarding the scope while normalizing the destination to IPv4. The embedder
must validate each index against its live interface mapping.

### NSPR IPv6 configuration

NSPR's Emscripten target uses the Linux platform headers, but their IPv6
feature detection requires glibc or Android. Without `_PR_INET6`, NSPR wraps
IPv6 sockets in an IPv6-to-IPv4 layer and rejects non-mapped destinations
with `PR_NETWORK_UNREACHABLE_ERROR` before WasmFS receives `connect()`.
Enable native IPv6 and the available `gethostbyname2` API for this target.
Keep the established synthetic DNS path: Emscripten's `getaddrinfo` rejects
`AI_ADDRCONFIG`, which NSPR always requests.

The patch depends on this wrapper's family-aware WasmFS WISP backend.
`gecko.js/check-nspr-sockets.py` compiles the pinned NSPR sources using the
actual Emscripten `moz.build` declarations and tests both blocking and
nonblocking connections through the production JavaScript bridge. It fails
with the original platform configuration and passes with this patch. CI runs
it and `gecko.js/check-wisp-sockets.sh` before compiling the complete engine.

### The `fs` provider

`readdir(path)` returns child names (directories **suffixed with `/`**); `readFile(path)`
returns the bytes. The provider root maps to `/gre`. See `chrome-demo` for a provider
that serves the Firefox front-end so the full browser UI boots (`GECKO_CHROME=1`).

### Live embedding themes

After `init()`, call `await gecko.setTheme({ contentCss, popupCss, dark })` before
the first `load()` and whenever the host theme changes. `contentCss` is registered
at Gecko's user-agent cascade origin, so ordinary page-authored CSS takes
precedence. It applies to existing and future documents, including frames.
`popupCss` styles the privileged native-select document; it also updates an open
menu. `dark` updates Gecko's system appearance preference. Supply complete
replacement stylesheets on each call; an identical theme is a no-op.

The embedder owns the design tokens and can embed a local font as a data URL.
The UTF-8 JSON payload must be smaller than 65,536 bytes. The theme command runs
in a privileged module, separately from `evalChrome()` (which, despite its old
name, evaluates in the content realm). Native controls and their DOM state are
preserved; theming does not substitute host DOM widgets for page controls.
Optional `assets: { "<name>.svg": "<svg …>" }` supplies the images `contentCss`
uses, served at `gecko.themeAssetBase + name` (`resource://embed-theme/<name>`).
Reference them there rather than as `data:` URLs: a page's Content-Security-Policy
applies to `data:` images even when a UA sheet requests them, so they disappear on
sites whose `img-src` omits `data:`. These URLs are local resources that CSP exempts.
Names are lowercase `[a-z0-9_-]` ending in `.svg` and immutable, because Gecko's
image cache keys on the URL: give changed art a new name (a content hash works).
Each call supplies the complete set; names it omits are removed.
Optional `selection: { background: '#rrggbb', text: '#rrggbb' }` supplies native
selection system colors, including listboxes whose UA rules intentionally use
`!important`. Omitting it on a later call restores the default selection palette.

The embedding uses persistent 16px desktop scrollbars with one arrow button at
each end. Headless Gecko's Android default otherwise produces narrow tracks
without desktop controls. Native scrolling, sizing, and hit testing remain in
Gecko, including page-authored `scrollbar-width` and overflow behavior. A host UA
sheet can style anonymous XUL `thumb`, `scrollbarbutton`, and `scrollcorner`
parts; keep the outer `scrollbar`'s native appearance to preserve its gutter.

## Building

`gecko.*` is produced by `build-lib.sh` (stages the engine libs + a minimal
GRE, then emcc-links), and `dist/` by rspack (`rspack.config.js`). Both run via:

```
make libxul        # from the repo root: builds the engine then the bundle
# or, with the engine already built (obj-full-emscripten/dist/bin/libxul.so):
pnpm --filter gecko.js build
```

### Native input pickers

`onPicker(request, { signal })` supplies embedding UI for Gecko's native file,
color and date/time inputs. Resolve `null` to cancel. Honor the signal so
navigation and `destroy()` close pending dialogs. Requests contain an opaque
`id` and one of:

- `{ kind: "file", title, multiple, filters: [{title, pattern}], filterIndex,
  accept, okLabel }`: return `{ files: [{ name, type, lastModified, base64 }] }`.
  Only send explicitly selected file contents, never host filesystem paths.
  Open and multiple-open modes are supported; folder mode is not. Save mode
  uses the separate `onSave` contract below.
- `{ kind: "color", title, value, colors }`: return `{ value: "#rrggbb" }`.
- `{ kind: "date", type, value, min, max, step, stepBase }`: return `{ value }`
  using HTML's date/time/datetime-local serialization. Empty string clears it.

The embedding uses native picker interfaces and Mozilla's date editor actor,
so content retains native values, validation and trusted form events. The host
must enforce the requested constraints in its picker UI.

Offline fallback fonts are listed in `fonts.json` with source revisions,
SHA-256 digests and license files. `stage-fonts.py` fails a build if any font is
missing or corrupted. The bundle includes full CJK, Arabic, Hebrew, Indic and
Southeast Asian scripts, Georgian, Armenian, Ethiopic, math/symbols and emoji.

### Native saves and downloads

`onSave({ id, name, title, type, url }, { signal })` chooses a destination. Return
`null` to cancel, or `{ name, async write(blob), async error(message) }`. Retain
the host path in that target's closure; return only its basename to Gecko.
`write` receives the completed content once. Enforce replacement confirmation
and honor cancellation in both the chooser and writer. Navigation and
`destroy()` abort the signal; late chooser replies cannot grant a destination.

Native attachment responses and links with `download` keep Gecko's original
transfer, including cookies and response body. The custom helper-app dialog and
transfer component replace the Firefox frontend omitted from the minimal GRE.
Explicit `await gecko.save(url)` saves a resource using the current document's
principal, referrer and cookie settings. `gecko.save(url, { document: true })`
serializes the current document as HTML with absolute links; it does not bundle
dependent images, scripts or stylesheets for offline use.

Completed temporary guest files cross to the embedder in bounded binary chunks.
A worker assembles the Blob; large payload encoding does not run on the browser
main thread. Temporary files and destination authority are released after
completion, failure or cancellation. This is a buffered download path, not a
streaming API or download manager. Without `onSave`, saving is cancelled.

### HiDPI / `devicePixelRatio` rendering

`width` and `height` are CSS logical pixels. Supply `dpr` (or `devicePixelRatio`)
in `GeckoOptions`, pass an optional third argument to `await gecko.resize(w, h, dpr)`,
or call `await gecko.setDevicePixelRatio(dpr)`. Values are clamped to `[0.5, 4.0]`
and default to `1.0` when omitted or `<= 0` for backward compatibility.

The engine propagates `dpr` via `layout.css.devPixelsPerPx`, updates
`window.devicePixelRatio` and screen scale metadata, and sizes its backing
surface (`RenderDocument` DrawTarget in software mode, WebRender `OffscreenCanvas`
and popup overlay in GPU mode) to `round(width * dpr) × round(height * dpr)`
physical device pixels while pointer, wheel, and caret coordinates stay in CSS
logical pixels.

### Inline IME composition (`OP_IME`) & caret rect reporting

Drive native or host IME composition directly on a `Gecko` instance:

- `await gecko.imeStart()` — dispatch `eCompositionStart` (`IME_ACTION.START = 0`)
- `await gecko.imeUpdate(text, { clauses?, caret? })` — dispatch `eCompositionChange` (`IME_ACTION.UPDATE = 1`) with optional UTF-16 clause ranges (`'raw' | 'selected-raw' | 'converted' | 'selected-converted' | 'caret'`) and caret offset
- `await gecko.imeCommit(text?)` — commit with `text` (`eCompositionCommit`, `IME_ACTION.COMMIT = 2`), or commit the current preedit as-is when omitted (`eCompositionCommitAsIs`, `IME_ACTION.COMMIT_AS_IS = 3`)
- `await gecko.imeCommitAsIs()` — explicitly commit current preedit as-is
- `await gecko.imeCancel()` — cancel active composition (`IME_ACTION.CANCEL = 4`)
- `await gecko.queryImeState()` — query current editable state and caret/composition bounding rect (`IME_ACTION.QUERY_RECT = 5`)

Register `onImeState(state)` in `GeckoOptions` to receive updates whenever
editable focus, composition state, or the caret/composition rect (`{ x, y, width, height }`
in CSS logical coordinates) changes, including `request: 'commit' | 'cancel'`
when Gecko requests the host IME to end an active composition. Ordinary `OP_KEY`
forwarding remains backward-compatible; DOM `compositionstart`/`compositionupdate`/`compositionend`
events on the canvas forward automatically when `forwardInput !== false`.

Command-buffer opcodes added in `gecko.js/src/embed-protocol.h` and `gecko.js/js/protocol.ts`:

- `OP_IME = 13`: `evType` holds `ImeAction` (`0..5`), `payloadLen` holds the byte length of the little-endian binary payload in `XulCmd.url` (`u32 flags`, `u32 textByteLen`, `u32 clauseCount`, `u32 caretOffset`, UTF-8 bytes padded to 4-byte alignment, then `clauseCount × (u32 start, u32 end, u32 rangeType)` in UTF-16 code units).
- `OP_RESIZE = 14`: resizes the viewport using logical `(width, height)` and `XulCmd.dpr` (`float32`).

## Engine modules

The embedding wrapper imports `gecko-engine.mjs` as an ES module. Serve it
alongside `gecko.js` and `gecko-pthread.mjs`; each pthread imports the same
factory through that module entrypoint. `GeckoOptions.pthreadUrl` lets an
embedder supply a capability-installing module bootstrap instead.

`module-glue.mjs` runs after the engine's existing post-link patches and
from `build:bundle`. It exports the linked factory, selects module workers,
and exposes an explicit `startPthread()` entrypoint, without evaluating
JavaScript source at runtime. The link remains classic MODULARIZE because
this pinned emsdk's EXPORT_ES6 pthread bootstrap is unreliable. Its Node
environment probe is disabled at this build step: the engine uses the same
web capabilities when embedded in Bun, where a Node-shaped `process` exists.
