// Shared binary protocol constants, DPR scaling/clamping, and OP_IME payload
// decoding/normalization used by the gecko.js C++ embedder. Kept free of Gecko
// and Emscripten headers so host C++ unit tests can compile and verify it
// directly alongside the TypeScript encoder (gecko.js/js/protocol.ts).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gecko_embed {

inline constexpr float kDprMin = 0.5f;
inline constexpr float kDprMax = 4.0f;
inline constexpr float kDprDefault = 1.0f;
inline constexpr int32_t kUrlCapacity = 65536;

// Command opcodes mirrored in gecko.js/js/protocol.ts.
enum EmbedOp : int32_t {
  OP_LOAD = 0,
  OP_MOUSE = 1,
  OP_KEY = 2,
  OP_WHEEL = 3,
  OP_PAINT = 4,
  OP_EVAL = 5,
  OP_MIRROR_IMAGES = 6,
  OP_MIRROR_CSS = 7,
  OP_MIRROR_CANVASES = 8,
  OP_CLIP_SET = 9,
  OP_ROLLUP = 10,
  OP_THEME = 11,
  OP_SAVE = 12,
  OP_IME = 13,
  OP_RESIZE = 14,
};

// OP_IME sub-actions carried in XulCmd::evType.
enum ImeAction : int32_t {
  IME_ACTION_START = 0,
  IME_ACTION_UPDATE = 1,
  IME_ACTION_COMMIT = 2,
  IME_ACTION_COMMIT_AS_IS = 3,
  IME_ACTION_CANCEL = 4,
  IME_ACTION_QUERY_RECT = 5,
};

// Wire-format clause range types in OP_IME binary payloads.
enum ImeClauseType : uint32_t {
  IME_CLAUSE_CARET = 1,
  IME_CLAUSE_RAW = 2,
  IME_CLAUSE_SELECTED_RAW = 3,
  IME_CLAUSE_CONVERTED = 4,
  IME_CLAUSE_SELECTED_CONVERTED = 5,
};

// Reported editable state in XulCmd::imeEditable.
enum ImeEditableKind : int32_t {
  IME_EDITABLE_NONE = 0,
  IME_EDITABLE_TEXT = 1,
  IME_EDITABLE_PASSWORD = 2,
};

inline constexpr uint32_t kImeFlagHasCaret = 1u << 0;
inline constexpr size_t kImeHeaderBytes = 16;
inline constexpr size_t kImeClauseBytes = 12;
inline constexpr uint32_t kImeMaxClauses = 256;

// Backward-compatible DPR sanitizer: omitted/zero/negative/non-finite -> 1.0,
// otherwise clamped to [0.5, 4.0].
inline float clamp_dpr(float dpr) {
  if (!std::isfinite(dpr) || dpr <= 0.0f) return kDprDefault;
  if (dpr < kDprMin) return kDprMin;
  if (dpr > kDprMax) return kDprMax;
  return dpr;
}

struct BackingSize {
  int32_t logicalW;
  int32_t logicalH;
  float dpr;
  int32_t physicalW;
  int32_t physicalH;
};

// Compute clamped logical & physical device-pixel backing dimensions.
inline BackingSize compute_backing_size(int32_t logicalW, int32_t logicalH,
                                        float rawDpr) {
  int32_t lw = logicalW > 0 ? logicalW : 1;
  int32_t lh = logicalH > 0 ? logicalH : 1;
  float d = clamp_dpr(rawDpr);
  int32_t pw = static_cast<int32_t>(
      std::lround(static_cast<double>(lw) * static_cast<double>(d)));
  int32_t ph = static_cast<int32_t>(
      std::lround(static_cast<double>(lh) * static_cast<double>(d)));
  if (pw < 1) pw = 1;
  if (ph < 1) ph = 1;
  return BackingSize{lw, lh, d, pw, ph};
}

struct DecodedImeClause {
  uint32_t start = 0;  // UTF-16 code unit offset
  uint32_t end = 0;    // UTF-16 code unit offset
  ImeClauseType type = IME_CLAUSE_RAW;
};

struct DecodedImePayload {
  const uint8_t* textUtf8 = nullptr;
  uint32_t textByteLen = 0;
  bool hasCaret = false;
  uint32_t caretOffset = 0;  // UTF-16 code unit offset
  std::vector<DecodedImeClause> clauses;
};

inline uint32_t read_le32(const uint8_t* p) {
  uint32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

// Decode OP_IME binary payload:
//   u32 flags          (bit 0 = hasCaret)
//   u32 textByteLen    (UTF-8 bytes)
//   u32 clauseCount    (<= kImeMaxClauses)
//   u32 caretOffset    (UTF-16 code units, valid when hasCaret)
//   u8  text[textByteLen]
//   u8  pad[(4 - (textByteLen % 4)) % 4]
//   repeat clauseCount: u32 start, u32 end, u32 rangeType
//
// An empty slice (len == 0) decodes cleanly as an empty payload (used by
// START / COMMIT_AS_IS / CANCEL / QUERY_RECT).
inline bool decode_ime_payload(const uint8_t* data, size_t len,
                               DecodedImePayload* out) {
  if (!out) return false;
  out->textUtf8 = nullptr;
  out->textByteLen = 0;
  out->hasCaret = false;
  out->caretOffset = 0;
  out->clauses.clear();

  if (len == 0) return true;
  if (!data || len < kImeHeaderBytes) return false;

  const uint32_t flags = read_le32(data + 0);
  const uint32_t textByteLen = read_le32(data + 4);
  const uint32_t clauseCount = read_le32(data + 8);
  const uint32_t caretOffset = read_le32(data + 12);

  if (textByteLen > len - kImeHeaderBytes) return false;
  const size_t pad = (4u - (textByteLen % 4u)) % 4u;
  if (pad > len - kImeHeaderBytes - textByteLen) return false;
  const size_t clausesOffset = kImeHeaderBytes + textByteLen + pad;
  if (clauseCount > kImeMaxClauses) return false;
  const size_t clausesBytes = static_cast<size_t>(clauseCount) * kImeClauseBytes;
  if (clausesBytes > len - clausesOffset) return false;

  out->textUtf8 = data + kImeHeaderBytes;
  out->textByteLen = textByteLen;
  out->hasCaret = (flags & kImeFlagHasCaret) != 0;
  out->caretOffset = caretOffset;

  out->clauses.reserve(clauseCount);
  for (uint32_t i = 0; i < clauseCount; ++i) {
    const uint8_t* c = data + clausesOffset + static_cast<size_t>(i) * kImeClauseBytes;
    const uint32_t start = read_le32(c + 0);
    const uint32_t end = read_le32(c + 4);
    const uint32_t rawType = read_le32(c + 8);
    if (rawType < IME_CLAUSE_CARET || rawType > IME_CLAUSE_SELECTED_CONVERTED) {
      continue;
    }
    out->clauses.push_back(
        DecodedImeClause{start, end, static_cast<ImeClauseType>(rawType)});
  }
  return true;
}

// Normalize decoded clauses into a sorted, non-overlapping, contiguous
// partition of [0, utf16Len) suitable for Gecko's TextEventDispatcher
// PendingComposition::Flush (which requires LastElement().mEndOffset ==
// mString.Length()). Any explicit IME_CLAUSE_CARET range is extracted into
// outHasCaret/outCaretOffset (falling back to header caretOffset).
inline std::vector<DecodedImeClause> normalize_ime_clauses(
    const std::vector<DecodedImeClause>& raw, uint32_t utf16Len, bool hasCaret,
    uint32_t caretOffset, bool* outHasCaret, uint32_t* outCaretOffset) {
  bool resolvedHasCaret = hasCaret;
  uint32_t resolvedCaret = caretOffset;

  std::vector<DecodedImeClause> spans;
  spans.reserve(raw.size());
  for (const auto& c : raw) {
    if (c.type == IME_CLAUSE_CARET) {
      resolvedHasCaret = true;
      resolvedCaret = c.start;
      continue;
    }
    if (utf16Len == 0) continue;
    uint32_t s = std::min(c.start, utf16Len);
    uint32_t e = std::min(c.end, utf16Len);
    if (e <= s) continue;
    spans.push_back(DecodedImeClause{s, e, c.type});
  }

  if (outHasCaret) *outHasCaret = resolvedHasCaret;
  if (outCaretOffset) {
    *outCaretOffset = resolvedHasCaret ? std::min(resolvedCaret, utf16Len) : 0;
  }

  std::vector<DecodedImeClause> result;
  if (utf16Len == 0) return result;

  if (spans.empty()) {
    result.push_back(DecodedImeClause{0, utf16Len, IME_CLAUSE_RAW});
    return result;
  }

  std::stable_sort(spans.begin(), spans.end(),
                   [](const DecodedImeClause& a, const DecodedImeClause& b) {
                     if (a.start != b.start) return a.start < b.start;
                     return a.end < b.end;
                   });

  uint32_t cursor = 0;
  for (const auto& c : spans) {
    uint32_t s = std::max(c.start, cursor);
    if (s >= c.end) continue;
    if (s > cursor) {
      result.push_back(DecodedImeClause{cursor, s, IME_CLAUSE_RAW});
    }
    result.push_back(DecodedImeClause{s, c.end, c.type});
    cursor = c.end;
  }
  if (cursor < utf16Len) {
    result.push_back(DecodedImeClause{cursor, utf16Len, IME_CLAUSE_RAW});
  }
  return result;
}

}  // namespace gecko_embed
