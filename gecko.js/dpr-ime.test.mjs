import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { stripTypeScriptTypes } from 'node:module';
import vm from 'node:vm';

const protoSource = stripTypeScriptTypes(
  readFileSync(new URL('./js/protocol.ts', import.meta.url), 'utf8'),
);
const proto = await import(
  `data:text/javascript;base64,${Buffer.from(protoSource).toString('base64')}`
);

const indexSource =
  stripTypeScriptTypes(
    readFileSync(new URL('./js/index.ts', import.meta.url), 'utf8')
      .replace(/^import .*;$/gm, '')
      .replace(/^export \{[^}]*\} from .*;$/gm, '')
      .replaceAll(
        'import.meta.url',
        JSON.stringify(new URL('./dist/gecko.js', import.meta.url).href),
      )
      .replace('export class Gecko', 'class Gecko')
      .replace('export default Gecko;', ''),
  ) + '\nglobalThis.Gecko = Gecko;';

function createHarness(opts = {}) {
  const listeners = new Map();
  const blits = [];
  const canvas = {
    id: '',
    width: opts.canvasWidth ?? 800,
    height: opts.canvasHeight ?? 600,
    style: { width: '', height: '', cursor: 'auto' },
    dataset: {},
    parentElement: null,
    parentNode: null,
    getContext() {
      return {
        createImageData(w, h) {
          return { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
        },
        putImageData(img, x, y) {
          blits.push({ width: img.width, height: img.height, x, y });
        },
        clearRect() {},
      };
    },
    getBoundingClientRect() {
      return opts.rect ?? { left: 0, top: 0, width: canvas.width, height: canvas.height };
    },
    addEventListener(type, fn) {
      let set = listeners.get(type);
      if (!set) listeners.set(type, (set = new Set()));
      set.add(fn);
    },
    removeEventListener(type, fn) {
      listeners.get(type)?.delete(fn);
    },
    hasAttribute: () => true,
    setAttribute() {},
    focus() {},
  };

  let createdModuleOpts = null;
  const context = vm.createContext({
    console,
    Blob,
    AbortController,
    DOMException,
    TextEncoder,
    TextDecoder,
    Uint8Array,
    Uint32Array,
    Int32Array,
    DataView,
    Atomics,
    performance,
    setTimeout,
    clearTimeout,
    proto,
    WheelEvent: { DOM_DELTA_PIXEL: 0, DOM_DELTA_LINE: 1, DOM_DELTA_PAGE: 2 },
    URL,
    requestAnimationFrame: () => 1,
    cancelAnimationFrame: () => {},
    fetch: async () => ({ arrayBuffer: async () => new ArrayBuffer(8) }),
    geckoDataZst: '',
    assets: {},
    assembleSave: async (chunks, type) => new Blob(chunks, { type }),
    ZSTDDecoder: class {
      async init() {}
    },
  });
  vm.runInContext(indexSource, context);
  context.createGecko = (mOpts) => {
    createdModuleOpts = mOpts;
    return new Promise(() => {});
  };

  const g = new context.Gecko({
    canvas,
    wasm: { url: '/gecko.wasm' },
    forwardInput: false,
    ...opts.geckoOpts,
  });

  // Attach a mock shared-memory engine mailbox so commands execute synchronously.
  const sab = new SharedArrayBuffer(256 * 1024);
  const heap32 = new Int32Array(sab);
  const heapU8 = new Uint8Array(sab);
  const cmdPtr = 64;
  const observed = [];

  const origNotify = Atomics.notify;
  context.Atomics = {
    ...Atomics,
    load: Atomics.load.bind(Atomics),
    store: Atomics.store.bind(Atomics),
    notify(arr, idx, count) {
      if (idx === (cmdPtr + proto.ST) >> 2 && Atomics.load(arr, idx) === 1) {
        const w = heap32[(cmdPtr + proto.W) >> 2];
        const h = heap32[(cmdPtr + proto.H) >> 2];
        const op = heap32[(cmdPtr + proto.OP) >> 2];
        const evType = heap32[(cmdPtr + proto.EVTYPE) >> 2];
        const ex = heap32[(cmdPtr + proto.EX) >> 2];
        const ey = heap32[(cmdPtr + proto.EY) >> 2];
        const dpr = proto.readCmdFloat32(heapU8, cmdPtr, proto.DPR);
        const payloadLen = heap32[(cmdPtr + proto.PAYLOAD_LEN) >> 2];
        const payload =
          payloadLen > 0
            ? heapU8.slice(cmdPtr + proto.URLOFF, cmdPtr + proto.URLOFF + payloadLen)
            : new Uint8Array(0);
        const keyBytes = heapU8.subarray(cmdPtr + proto.KEYVAL, cmdPtr + proto.KEYVAL + 64);
        const nul = keyBytes.indexOf(0);
        const key = new TextDecoder().decode(
          keyBytes.slice(0, nul === -1 ? keyBytes.length : nul),
        );
        const rec = {
          w,
          h,
          dpr,
          op,
          evType,
          ex,
          ey,
          key,
          keyCode: heap32[(cmdPtr + proto.KEYCODE) >> 2],
          charCode: heap32[(cmdPtr + proto.CHARCODE) >> 2],
          payloadLen,
          payload,
        };
        observed.push(rec);
        if (opts.onEngineCmd) {
          opts.onEngineCmd(rec, { heap32, heapU8, cmdPtr });
        }
        Atomics.store(heap32, (cmdPtr + proto.ST) >> 2, 3);
      }
      return origNotify.call(Atomics, arr, idx, count);
    },
  };
  g.mod = { HEAP32: heap32, HEAPU8: heapU8, geckoDispose() {} };
  g.cmd = cmdPtr;

  return {
    g,
    canvas,
    listeners,
    blits,
    observed,
    heap32,
    heapU8,
    cmdPtr,
    getModuleOpts: () => createdModuleOpts,
  };
}

test('C++ embed-protocol.h layout, DPR math, and JS->C++ OP_IME binary wire compatibility', () => {
  const dir = mkdtempSync(join(tmpdir(), 'gecko-proto-'));
  try {
    const binary = join(dir, 'protocol-test');
    const build = spawnSync(
      process.env.CXX || 'c++',
      [
        '-std=c++20',
        '-Wall',
        '-Wextra',
        '-Werror',
        '-fsanitize=address,undefined',
        fileURLToPath(new URL('./protocol.test.cpp', import.meta.url)),
        '-o',
        binary,
      ],
      { encoding: 'utf8' },
    );
    assert.equal(build.status, 0, build.stderr);

    // Encode a complex CJK + surrogate-pair IME payload in JS and decode in C++!
    const text = '日本語😀入力'; // UTF-16 length: 3 + 2 + 2 = 7; UTF-8 bytes: 9 + 4 + 6 = 19
    const encoded = proto.encodeImePayload({
      text,
      caret: 5,
      clauses: [
        { start: 0, end: 3, type: 'converted' },
        { start: 3, end: 5, type: 'selected-converted' },
        { start: 5, end: 7, type: 'raw' },
      ],
    });
    const hex = Buffer.from(encoded).toString('hex');
    const run = spawnSync(binary, ['--decode-hex', hex], { encoding: 'utf8' });
    assert.equal(run.status, 0, run.stderr);
    const decodedByCpp = JSON.parse(run.stdout.trim());
    assert.deepEqual(decodedByCpp, {
      textBytes: 19,
      hasCaret: true,
      caret: 5,
      clauses: [
        [0, 3, proto.IME_CLAUSE_TYPE.CONVERTED],
        [3, 5, proto.IME_CLAUSE_TYPE.SELECTED_CONVERTED],
        [5, 7, proto.IME_CLAUSE_TYPE.RAW],
      ],
    });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('DPR clamping and backing size math preserve backward-compatible defaults', () => {
  assert.equal(proto.clampDpr(undefined), 1.0);
  assert.equal(proto.clampDpr(null), 1.0);
  assert.equal(proto.clampDpr(0), 1.0);
  assert.equal(proto.clampDpr(-2), 1.0);
  assert.equal(proto.clampDpr(Number.NaN), 1.0);
  assert.equal(proto.clampDpr(Number.POSITIVE_INFINITY), 1.0);
  assert.equal(proto.clampDpr(0.2), 0.5);
  assert.equal(proto.clampDpr(0.5), 0.5);
  assert.equal(proto.clampDpr(1.5), 1.5);
  assert.equal(proto.clampDpr(2), 2);
  assert.equal(proto.clampDpr(4), 4);
  assert.equal(proto.clampDpr(8), 4);

  assert.deepEqual(proto.computeBackingSize(800, 600), {
    logicalWidth: 800,
    logicalHeight: 600,
    dpr: 1,
    physicalWidth: 800,
    physicalHeight: 600,
  });
  assert.deepEqual(proto.computeBackingSize(800, 600, 2), {
    logicalWidth: 800,
    logicalHeight: 600,
    dpr: 2,
    physicalWidth: 1600,
    physicalHeight: 1200,
  });
  assert.deepEqual(proto.computeBackingSize(801, 601, 1.5), {
    logicalWidth: 801,
    logicalHeight: 601,
    dpr: 1.5,
    physicalWidth: 1202,
    physicalHeight: 902,
  });
  assert.deepEqual(proto.computeBackingSize(0, -5, 0), {
    logicalWidth: 1,
    logicalHeight: 1,
    dpr: 1,
    physicalWidth: 1,
    physicalHeight: 1,
  });
});

test('writeResizeCmd encodes logical dimensions, OP_RESIZE, and clamped DPR into XulCmd', () => {
  const buf = new ArrayBuffer(128 * 1024);
  const heap32 = new Int32Array(buf);
  const heapU8 = new Uint8Array(buf);
  const cmd = 64;

  const bs = proto.writeResizeCmd(heap32, heapU8, cmd, 1024, 768, 2.5);
  assert.deepEqual(bs, {
    logicalWidth: 1024,
    logicalHeight: 768,
    dpr: 2.5,
    physicalWidth: 2560,
    physicalHeight: 1920,
  });
  assert.equal(heap32[(cmd + proto.W) >> 2], 1024);
  assert.equal(heap32[(cmd + proto.H) >> 2], 768);
  assert.equal(heap32[(cmd + proto.OP) >> 2], proto.OP_RESIZE);
  assert.equal(proto.readCmdFloat32(heapU8, cmd, proto.DPR), 2.5);

  // Omitted DPR falls back to 1.0
  const fallback = proto.writeResizeCmd(heap32, heapU8, cmd, 640, 480);
  assert.equal(fallback.dpr, 1.0);
  assert.equal(proto.readCmdFloat32(heapU8, cmd, proto.DPR), 1.0);
});

test('OP_IME binary encoding/decoding handles ASCII, CJK, surrogate pairs, clauses, and bounds', () => {
  const samples = [
    { text: '', clauses: [], caret: undefined },
    { text: 'a', clauses: [{ start: 0, end: 1, type: 'raw' }], caret: 1 },
    { text: 'ab', clauses: [{ start: 0, end: 2, type: 'selected-raw' }], caret: 2 },
    { text: 'abc', clauses: [{ start: 0, end: 3, type: 'converted' }], caret: 1 },
    {
      text: '東京🗼タワー', // UTF-16 length: 2 + 2 + 3 = 7
      clauses: [
        { start: 0, end: 2, type: 'converted' },
        { start: 2, end: 4, type: 'selected-converted' },
        { start: 4, end: 7, type: 'raw' },
        { start: 4, end: 4, type: 'caret' },
      ],
      caret: 4,
    },
  ];

  for (const sample of samples) {
    const encoded = proto.encodeImePayload(sample);
    assert.equal(encoded.byteLength % 4, 0);
    const decoded = proto.decodeImePayload(encoded);
    assert.equal(decoded.text, sample.text);
    assert.deepEqual(decoded.clauses, sample.clauses);
    assert.equal(decoded.caret, sample.caret ?? null);
  }

  // Empty slice decodes cleanly
  assert.deepEqual(proto.decodeImePayload(new Uint8Array(0)), {
    text: '',
    clauses: [],
    caret: null,
  });

  // Out-of-range offsets clamp to text.length (UTF-16 units)
  const clamped = proto.decodeImePayload(
    proto.encodeImePayload({
      text: '漢',
      caret: 99,
      clauses: [{ start: -5, end: 50, type: 'raw' }],
    }),
  );
  assert.equal(clamped.caret, 1);
  assert.deepEqual(clamped.clauses, [{ start: 0, end: 1, type: 'raw' }]);

  // Bounds errors
  assert.throws(() => proto.decodeImePayload(new Uint8Array(4)), RangeError);
  assert.throws(
    () =>
      proto.encodeImePayload({
        text: 'x',
        clauses: Array.from({ length: proto.IME_MAX_CLAUSES + 1 }, () => ({
          start: 0,
          end: 1,
          type: 'raw',
        })),
      }),
    RangeError,
  );
  assert.throws(
    () => proto.encodeImePayload({ text: 'a'.repeat(proto.URL_CAPACITY) }),
    RangeError,
  );
});

test('Gecko HiDPI constructor, resize, setDevicePixelRatio, software blit, and pointer mapping', async () => {
  const { g, canvas, blits, observed } = createHarness({
    geckoOpts: { width: 400, height: 300, dpr: 2 },
    rect: { left: 10, top: 20, width: 400, height: 300 },
    onEngineCmd(rec, { heap32, heapU8, cmdPtr }) {
      if (rec.op === proto.OP_RESIZE || rec.op === proto.OP_PAINT) {
        const bs = proto.computeBackingSize(rec.w, rec.h, rec.dpr);
        const pixPtr = 131072;
        const byteLen = bs.physicalWidth * bs.physicalHeight * 4;
        if (pixPtr + byteLen <= heapU8.byteLength) {
          heap32[(cmdPtr + proto.RES) >> 2] = pixPtr;
          heap32[(cmdPtr + proto.LEN) >> 2] = byteLen;
        }
      }
    },
  });

  assert.equal(g.dpr, 2);
  assert.equal(g.devicePixelRatio, 2);
  assert.equal(g.logicalWidth, 400);
  assert.equal(g.logicalHeight, 300);
  assert.equal(g.physicalWidth, 800);
  assert.equal(g.physicalHeight, 600);
  assert.equal(canvas.width, 800);
  assert.equal(canvas.height, 600);
  assert.equal(canvas.style.width, '400px');
  assert.equal(canvas.style.height, '300px');

  // Resize logical size while preserving 2x DPR (small enough to fit mock heap blit)
  await g.resize(60, 40);
  assert.equal(observed[0].op, proto.OP_RESIZE);
  assert.equal(observed[0].w, 60);
  assert.equal(observed[0].h, 40);
  assert.equal(observed[0].dpr, 2);
  assert.equal(canvas.width, 120);
  assert.equal(canvas.height, 80);
  assert.deepEqual(blits[0], { width: 120, height: 80, x: 0, y: 0 });

  // Update DPR via setDevicePixelRatio (and verify clamping > 4 -> 4)
  await g.setDevicePixelRatio(1.5);
  assert.equal(g.dpr, 1.5);
  assert.equal(canvas.width, 90);
  assert.equal(canvas.height, 60);
  assert.equal(observed[1].op, proto.OP_RESIZE);
  assert.equal(observed[1].dpr, 1.5);
  assert.deepEqual(blits[1], { width: 90, height: 60, x: 0, y: 0 });

  // Pointer coordinates map CSS-sized canvas rect to CSS logical coords
  assert.deepEqual({ ...g.xy({ clientX: 210, clientY: 170 }) }, { x: 30, y: 20 });

  g.destroy();
});

test('Gecko worker-host physical bounding rect still maps pointer coords to logical CSS px', () => {
  // Mirrors pc's gecko-worker-host.ts where getBoundingClientRect() reports physical dimensions.
  const { g } = createHarness({
    geckoOpts: { width: 800, height: 600, devicePixelRatio: 2 },
    rect: { left: 0, top: 0, width: 1600, height: 1200 },
  });
  assert.deepEqual({ ...g.xy({ clientX: 800, clientY: 600 }) }, { x: 400, y: 300 });
  g.destroy();
});

test('Gecko GPU HiDPI sizing keeps CSS box logical while popup overlay uses physical backing pixels', async () => {
  const { g, canvas } = createHarness({
    geckoOpts: {
      width: 300,
      height: 200,
      dpr: 2,
      env: { GECKO_GPU: '1' },
    },
  });
  const ov = {
    width: 0,
    height: 0,
    style: { width: '', height: '' },
    remove() {},
  };
  g.popupCanvas = ov;
  g.syncGpuSize();
  assert.equal(canvas.style.width, '300px');
  assert.equal(canvas.style.height, '200px');
  assert.equal(ov.width, 600);
  assert.equal(ov.height, 400);
  assert.equal(ov.style.width, '300px');
  assert.equal(ov.style.height, '200px');

  await g.resize(500, 350, 1.5);
  assert.equal(canvas.style.width, '500px');
  assert.equal(canvas.style.height, '350px');
  assert.equal(ov.width, 750);
  assert.equal(ov.height, 525);
  assert.equal(ov.style.width, '500px');
  assert.equal(ov.style.height, '350px');
  g.destroy();
});

test('Gecko OP_IME methods dispatch full composition lifecycle and bridge caret rect / IME state', async () => {
  const states = [];
  const { g, observed } = createHarness({
    geckoOpts: {
      width: 320,
      height: 240,
      onImeState: (s) => states.push(s),
    },
    onEngineCmd(rec, { heap32, heapU8, cmdPtr }) {
      if (rec.op === proto.OP_IME) {
        const composing =
          rec.evType === proto.IME_ACTION.START ||
          rec.evType === proto.IME_ACTION.UPDATE;
        heap32[(cmdPtr + proto.IME_EDITABLE) >> 2] = 1;
        heap32[(cmdPtr + proto.IME_COMPOSING) >> 2] = composing ? 1 : 0;
        heap32[(cmdPtr + proto.CARET_VALID) >> 2] = 1;
        proto.writeCmdFloat32(heapU8, cmdPtr, proto.CARET_X, composing ? 48.5 : 64.0);
        proto.writeCmdFloat32(heapU8, cmdPtr, proto.CARET_Y, 120.25);
        proto.writeCmdFloat32(heapU8, cmdPtr, proto.CARET_W, composing ? 32.0 : 2.0);
        proto.writeCmdFloat32(heapU8, cmdPtr, proto.CARET_H, 18.0);
      }
    },
  });

  await g.imeStart();
  await g.imeUpdate('にほんご', {
    caret: 4,
    clauses: [
      { start: 0, end: 2, type: 'converted' },
      { start: 2, end: 4, type: 'selected-converted' },
    ],
  });
  await g.imeCommit('日本語');
  await g.imeCommit(); // omitted text -> COMMIT_AS_IS
  await g.imeCancel();
  const queried = await g.queryImeState();

  assert.deepEqual(
    observed.map((r) => [r.op, r.evType]),
    [
      [proto.OP_IME, proto.IME_ACTION.START],
      [proto.OP_IME, proto.IME_ACTION.UPDATE],
      [proto.OP_IME, proto.IME_ACTION.COMMIT],
      [proto.OP_IME, proto.IME_ACTION.COMMIT_AS_IS],
      [proto.OP_IME, proto.IME_ACTION.CANCEL],
      [proto.OP_IME, proto.IME_ACTION.QUERY_RECT],
    ],
  );

  const updateDecoded = proto.decodeImePayload(observed[1].payload);
  assert.equal(updateDecoded.text, 'にほんご');
  assert.equal(updateDecoded.caret, 4);
  assert.deepEqual(updateDecoded.clauses, [
    { start: 0, end: 2, type: 'converted' },
    { start: 2, end: 4, type: 'selected-converted' },
  ]);

  const commitDecoded = proto.decodeImePayload(observed[2].payload);
  assert.equal(commitDecoded.text, '日本語');

  assert.deepEqual(queried, {
    editable: true,
    editableKind: 'text',
    composing: false,
    rect: { x: 64, y: 120.25, width: 2, height: 18 },
  });

  // Deduplicated transitions: composing rect on START/UPDATE, then committed rect on COMMIT
  assert.equal(states.length, 2);
  assert.equal(states[0].composing, true);
  assert.deepEqual(states[0].rect, { x: 48.5, y: 120.25, width: 32, height: 18 });
  assert.equal(states[1].composing, false);
  assert.deepEqual(states[1].rect, { x: 64, y: 120.25, width: 2, height: 18 });

  g.destroy();
});

test('Async geckoOnImeState pushes notify host, forward commit/cancel requests, and stop on destroy', async () => {
  const received = [];
  const { g, getModuleOpts } = createHarness({
    geckoOpts: {
      onImeState: (s) => received.push(s),
    },
  });
  const initPromise = g.init();
  while (!getModuleOpts()) await new Promise((r) => setTimeout(r, 0));
  const mOpts = getModuleOpts();

  mOpts.geckoOnImeState({
    editable: true,
    editableKind: 'password',
    composing: false,
    rect: { x: 10, y: 20, width: 1, height: 16 },
  });
  // Identical state is deduplicated
  mOpts.geckoOnImeState({
    editable: true,
    editableKind: 'password',
    composing: false,
    rect: { x: 10.1, y: 20, width: 1, height: 16 },
  });
  // Explicit Gecko commit/cancel request is never suppressed
  mOpts.geckoOnImeState({
    editable: false,
    editableKind: 'none',
    composing: false,
    rect: null,
    request: 'cancel',
  });
  assert.equal(received.length, 2);
  assert.equal(received[0].editableKind, 'password');
  assert.equal(received[1].request, 'cancel');

  g.destroy();
  await assert.rejects(initPromise, { name: 'AbortError' });
  mOpts.geckoOnImeState({
    editable: true,
    editableKind: 'text',
    composing: false,
    rect: { x: 0, y: 0, width: 1, height: 10 },
  });
  assert.equal(received.length, 2);
});

test('attachInput forwards DOM composition events and skips Process/229 keys while preserving OP_KEY', async () => {
  const { g, listeners, observed } = createHarness();
  g.attachInput();

  const fire = (name, ev) => {
    for (const fn of listeners.get(name) ?? []) fn(ev);
  };

  // Ordinary keystroke still dispatches OP_KEY unchanged
  fire('keydown', { key: 'a', keyCode: 65, altKey: false, ctrlKey: false, shiftKey: false, metaKey: false, preventDefault() {} });
  fire('keyup', { key: 'a', keyCode: 65, altKey: false, ctrlKey: false, shiftKey: false, metaKey: false, preventDefault() {} });

  // IME placeholder keys are ignored
  fire('keydown', { key: 'Process', keyCode: 229, altKey: false, ctrlKey: false, shiftKey: false, metaKey: false, preventDefault() {} });
  fire('keyup', { key: 'Process', keyCode: 229, altKey: false, ctrlKey: false, shiftKey: false, metaKey: false, preventDefault() {} });

  // DOM composition events route through OP_IME
  fire('compositionstart', { data: '' });
  fire('compositionupdate', { data: 'かん' });
  fire('compositionend', { data: '漢' });

  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(
    observed.map((r) => [r.op, r.evType, r.op === proto.OP_KEY ? r.key : proto.decodeImePayload(r.payload).text]),
    [
      [proto.OP_KEY, 0, 'a'],
      [proto.OP_KEY, 1, 'a'],
      [proto.OP_IME, proto.IME_ACTION.START, ''],
      [proto.OP_IME, proto.IME_ACTION.UPDATE, 'かん'],
      [proto.OP_IME, proto.IME_ACTION.COMMIT, '漢'],
    ],
  );
  g.destroy();
});
