// Shared command-buffer protocol constants, DPR math, and OP_IME binary
// encoding/decoding mirrored against gecko.js/src/embed-protocol.h and
// gecko.js/src/embed-xul.h (struct XulCmd).

export const DPR_MIN = 0.5;
export const DPR_MAX = 4.0;
export const DPR_DEFAULT = 1.0;

// ---- XulCmd shared-memory field byte offsets (wasm32) ---------------------
export const ST = 0;
export const W = 4;
export const H = 8;
export const RES = 12;
export const LEN = 16;
export const URLOFF = 20;
export const URL_CAPACITY = 65536;
export const OP = URLOFF + URL_CAPACITY;
export const EVTYPE = OP + 4;
export const EX = OP + 8;
export const EY = OP + 12;
export const BTN = OP + 16;
export const BTNS = OP + 20;
export const CLICKS = OP + 24;
export const MODS = OP + 28;
export const KEYCODE = OP + 32;
export const CHARCODE = OP + 36;
export const DX = OP + 40;
export const DY = OP + 44;
export const KEYVAL = OP + 48;
export const CURSOR = KEYVAL + 64;
export const DPR = CURSOR + 4;
export const PAYLOAD_LEN = DPR + 4;
export const IME_EDITABLE = PAYLOAD_LEN + 4;
export const IME_COMPOSING = IME_EDITABLE + 4;
export const CARET_VALID = IME_COMPOSING + 4;
export const CARET_X = CARET_VALID + 4;
export const CARET_Y = CARET_X + 4;
export const CARET_W = CARET_Y + 4;
export const CARET_H = CARET_W + 4;
export const XUL_CMD_BYTES = CARET_H + 4;

// ---- Opcodes --------------------------------------------------------------
export const OP_LOAD = 0;
export const OP_MOUSE = 1;
export const OP_KEY = 2;
export const OP_WHEEL = 3;
export const OP_PAINT = 4;
export const OP_EVAL = 5;
export const OP_CLIP_SET = 9;
export const OP_ROLLUP = 10;
export const OP_THEME = 11;
export const OP_SAVE = 12;
export const OP_IME = 13;
export const OP_RESIZE = 14;

export const MOD_ALT = 0x1;
export const MOD_CTRL = 0x2;
export const MOD_SHIFT = 0x4;
export const MOD_META = 0x8;

// ---- OP_IME actions & clause wire values ----------------------------------
export const IME_ACTION = {
  START: 0,
  UPDATE: 1,
  COMMIT: 2,
  COMMIT_AS_IS: 3,
  CANCEL: 4,
  QUERY_RECT: 5,
} as const;

export type ImeActionCode = (typeof IME_ACTION)[keyof typeof IME_ACTION];

export const IME_CLAUSE_TYPE = {
  CARET: 1,
  RAW: 2,
  SELECTED_RAW: 3,
  CONVERTED: 4,
  SELECTED_CONVERTED: 5,
} as const;

export type ImeClauseTypeCode = (typeof IME_CLAUSE_TYPE)[keyof typeof IME_CLAUSE_TYPE];

export const IME_FLAG_HAS_CARET = 1 << 0;
export const IME_HEADER_BYTES = 16;
export const IME_CLAUSE_BYTES = 12;
export const IME_MAX_CLAUSES = 256;

export type GeckoImeClauseType =
  | 'caret'
  | 'raw'
  | 'selected-raw'
  | 'converted'
  | 'selected-converted';

export interface GeckoImeClause {
  /** UTF-16 code unit start offset within the composition string. */
  start: number;
  /** UTF-16 code unit end offset within the composition string. */
  end: number;
  type: GeckoImeClauseType;
}

export interface GeckoImeUpdateOptions {
  /** Underline/selection clause ranges in UTF-16 code unit offsets. */
  clauses?: readonly GeckoImeClause[];
  /** Optional caret position in UTF-16 code units within the preedit string. */
  caret?: number;
}

/** Bounding rect of the active caret or composition text in CSS logical px. */
export interface GeckoImeCaretRect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export type GeckoImeEditable = 'none' | 'text' | 'password';

/** IME editable/composition state and candidate-window anchor rect (CSS px). */
export interface GeckoImeState {
  editable: boolean;
  editableKind: GeckoImeEditable;
  composing: boolean;
  rect: GeckoImeCaretRect | null;
  /** Set when Gecko requests the host IME to commit or cancel an active composition. */
  request?: 'commit' | 'cancel';
}

export interface BackingSize {
  logicalWidth: number;
  logicalHeight: number;
  dpr: number;
  physicalWidth: number;
  physicalHeight: number;
}

const enc = new TextEncoder();
const dec = new TextDecoder();

/**
 * Clamp a devicePixelRatio to [0.5, 4.0]. Omitted, non-finite, or <= 0 values
 * fall back to 1.0 for backward compatibility.
 */
export function clampDpr(dpr: number | null | undefined): number {
  if (typeof dpr !== 'number' || !Number.isFinite(dpr) || dpr <= 0) return DPR_DEFAULT;
  if (dpr < DPR_MIN) return DPR_MIN;
  if (dpr > DPR_MAX) return DPR_MAX;
  return dpr;
}

/** Compute logical CSS dimensions and rounded physical backing dimensions. */
export function computeBackingSize(
  logicalWidth: number,
  logicalHeight: number,
  rawDpr?: number | null,
): BackingSize {
  const lw = Math.max(1, Number.isFinite(logicalWidth) ? Math.round(logicalWidth) : 1);
  const lh = Math.max(1, Number.isFinite(logicalHeight) ? Math.round(logicalHeight) : 1);
  const dpr = clampDpr(rawDpr);
  const physicalWidth = Math.max(1, Math.round(lw * dpr));
  const physicalHeight = Math.max(1, Math.round(lh * dpr));
  return { logicalWidth: lw, logicalHeight: lh, dpr, physicalWidth, physicalHeight };
}

export function clauseTypeToWire(type: GeckoImeClauseType): ImeClauseTypeCode {
  switch (type) {
    case 'caret':
      return IME_CLAUSE_TYPE.CARET;
    case 'raw':
      return IME_CLAUSE_TYPE.RAW;
    case 'selected-raw':
      return IME_CLAUSE_TYPE.SELECTED_RAW;
    case 'converted':
      return IME_CLAUSE_TYPE.CONVERTED;
    case 'selected-converted':
      return IME_CLAUSE_TYPE.SELECTED_CONVERTED;
  }
}

export function wireToClauseType(code: number): GeckoImeClauseType | null {
  switch (code) {
    case IME_CLAUSE_TYPE.CARET:
      return 'caret';
    case IME_CLAUSE_TYPE.RAW:
      return 'raw';
    case IME_CLAUSE_TYPE.SELECTED_RAW:
      return 'selected-raw';
    case IME_CLAUSE_TYPE.CONVERTED:
      return 'converted';
    case IME_CLAUSE_TYPE.SELECTED_CONVERTED:
      return 'selected-converted';
    default:
      return null;
  }
}

/**
 * Encode an OP_IME binary payload (little-endian):
 *   u32 flags        (bit 0 = hasCaret)
 *   u32 textByteLen  (UTF-8 bytes)
 *   u32 clauseCount  (<= 256)
 *   u32 caretOffset  (UTF-16 code units)
 *   u8  text[textByteLen]
 *   u8  pad[(4 - (textByteLen % 4)) % 4]
 *   Clause[clauseCount]: (u32 start, u32 end, u32 rangeType)
 */
export function encodeImePayload(
  opts: { text?: string; clauses?: readonly GeckoImeClause[]; caret?: number },
  maxBytes: number = URL_CAPACITY,
): Uint8Array {
  const text = opts.text ?? '';
  const textBytes = enc.encode(text);
  const rawClauses = opts.clauses ?? [];
  if (rawClauses.length > IME_MAX_CLAUSES) {
    throw new RangeError(`OP_IME clause count ${rawClauses.length} exceeds limit ${IME_MAX_CLAUSES}`);
  }
  const pad = (4 - (textBytes.length % 4)) % 4;
  const total = IME_HEADER_BYTES + textBytes.length + pad + rawClauses.length * IME_CLAUSE_BYTES;
  if (total > maxBytes) {
    throw new RangeError(`OP_IME payload (${total} bytes) exceeds capacity (${maxBytes})`);
  }

  const out = new Uint8Array(total);
  const view = new DataView(out.buffer);
  const hasCaret = typeof opts.caret === 'number' && Number.isFinite(opts.caret);
  const caretOffset = hasCaret
    ? Math.max(0, Math.min(text.length, Math.trunc(opts.caret!)))
    : 0;

  view.setUint32(0, hasCaret ? IME_FLAG_HAS_CARET : 0, true);
  view.setUint32(4, textBytes.length, true);
  view.setUint32(8, rawClauses.length, true);
  view.setUint32(12, caretOffset, true);
  out.set(textBytes, IME_HEADER_BYTES);

  let off = IME_HEADER_BYTES + textBytes.length + pad;
  for (let i = 0; i < rawClauses.length; i++) {
    const clause = rawClauses[i];
    const start = Math.max(0, Math.min(text.length, Math.trunc(clause.start)));
    const end = Math.max(start, Math.min(text.length, Math.trunc(clause.end)));
    view.setUint32(off, start, true);
    view.setUint32(off + 4, end, true);
    view.setUint32(off + 8, clauseTypeToWire(clause.type), true);
    off += IME_CLAUSE_BYTES;
  }
  return out;
}

/** Decode an OP_IME binary payload back to JS values (mirror of C++ decode_ime_payload). */
export function decodeImePayload(bytes: Uint8Array): {
  text: string;
  clauses: GeckoImeClause[];
  caret: number | null;
} {
  if (bytes.byteLength === 0) return { text: '', clauses: [], caret: null };
  if (bytes.byteLength < IME_HEADER_BYTES) {
    throw new RangeError('OP_IME payload shorter than header');
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const flags = view.getUint32(0, true);
  const textByteLen = view.getUint32(4, true);
  const clauseCount = view.getUint32(8, true);
  const caretOffset = view.getUint32(12, true);

  if (textByteLen > bytes.byteLength - IME_HEADER_BYTES) {
    throw new RangeError('OP_IME text length exceeds payload bounds');
  }
  const pad = (4 - (textByteLen % 4)) % 4;
  const clausesOffset = IME_HEADER_BYTES + textByteLen + pad;
  if (clauseCount > IME_MAX_CLAUSES || clausesOffset + clauseCount * IME_CLAUSE_BYTES > bytes.byteLength) {
    throw new RangeError('OP_IME clause table exceeds payload bounds');
  }

  const text = dec.decode(bytes.subarray(IME_HEADER_BYTES, IME_HEADER_BYTES + textByteLen));
  const clauses: GeckoImeClause[] = [];
  let off = clausesOffset;
  for (let i = 0; i < clauseCount; i++) {
    const start = view.getUint32(off, true);
    const end = view.getUint32(off + 4, true);
    const type = wireToClauseType(view.getUint32(off + 8, true));
    if (type) clauses.push({ start, end, type });
    off += IME_CLAUSE_BYTES;
  }
  return {
    text,
    clauses,
    caret: (flags & IME_FLAG_HAS_CARET) !== 0 ? caretOffset : null,
  };
}

/** Write float32 value into the shared command struct safely across ArrayBuffer / SharedArrayBuffer. */
export function writeCmdFloat32(heapU8: Uint8Array, cmdPtr: number, offset: number, value: number): void {
  new DataView(heapU8.buffer, cmdPtr + offset, 4).setFloat32(0, value, true);
}

/** Read float32 value from the shared command struct safely. */
export function readCmdFloat32(heapU8: Uint8Array, cmdPtr: number, offset: number): number {
  return new DataView(heapU8.buffer, cmdPtr + offset, 4).getFloat32(0, true);
}

/** Populate the shared command struct for an OP_RESIZE command. */
export function writeResizeCmd(
  heap32: Int32Array,
  heapU8: Uint8Array,
  cmdPtr: number,
  logicalWidth: number,
  logicalHeight: number,
  rawDpr?: number | null,
): BackingSize {
  const size = computeBackingSize(logicalWidth, logicalHeight, rawDpr);
  heap32[(cmdPtr + W) >> 2] = size.logicalWidth | 0;
  heap32[(cmdPtr + H) >> 2] = size.logicalHeight | 0;
  heap32[(cmdPtr + OP) >> 2] = OP_RESIZE;
  writeCmdFloat32(heapU8, cmdPtr, DPR, size.dpr);
  return size;
}

/** Read the IME editable/composition/caret-rect snapshot from XulCmd output fields. */
export function readImeStateFromCmd(
  heap32: Int32Array,
  heapU8: Uint8Array,
  cmdPtr: number,
): GeckoImeState {
  const editableRaw = heap32[(cmdPtr + IME_EDITABLE) >> 2] | 0;
  const composing = (heap32[(cmdPtr + IME_COMPOSING) >> 2] | 0) !== 0;
  const caretValid = (heap32[(cmdPtr + CARET_VALID) >> 2] | 0) !== 0;
  const editableKind: GeckoImeEditable =
    editableRaw === 2 ? 'password' : editableRaw === 1 ? 'text' : 'none';
  const rect: GeckoImeCaretRect | null = caretValid
    ? {
        x: readCmdFloat32(heapU8, cmdPtr, CARET_X),
        y: readCmdFloat32(heapU8, cmdPtr, CARET_Y),
        width: readCmdFloat32(heapU8, cmdPtr, CARET_W),
        height: readCmdFloat32(heapU8, cmdPtr, CARET_H),
      }
    : null;
  return {
    editable: editableRaw !== 0,
    editableKind,
    composing,
    rect,
  };
}

/** Compare two IME state snapshots (ignoring sub-0.25px float jitter unless request is set). */
export function imeStatesEqual(a: GeckoImeState | null, b: GeckoImeState | null): boolean {
  if (a === b) return true;
  if (!a || !b) return false;
  if (a.request || b.request) return false;
  if (a.editable !== b.editable || a.editableKind !== b.editableKind || a.composing !== b.composing) {
    return false;
  }
  if (!a.rect && !b.rect) return true;
  if (!a.rect || !b.rect) return false;
  const eps = 0.25;
  return (
    Math.abs(a.rect.x - b.rect.x) <= eps &&
    Math.abs(a.rect.y - b.rect.y) <= eps &&
    Math.abs(a.rect.width - b.rect.width) <= eps &&
    Math.abs(a.rect.height - b.rect.height) <= eps
  );
}
