#include "src/embed-protocol.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace gecko_embed;

// Mirror of wasm32 XulCmd layout (4-byte pointers) to assert exact ABI alignment
// with gecko.js/js/protocol.ts byte offsets.
struct Wasm32XulCmd {
  int32_t state;
  int32_t width;
  int32_t height;
  uint32_t result;
  int32_t resultLen;
  char url[65536];
  int32_t op;
  int32_t evType;
  int32_t ex;
  int32_t ey;
  int32_t button;
  int32_t buttons;
  int32_t clickCount;
  int32_t modifiers;
  int32_t keyCode;
  int32_t charCode;
  int32_t deltaX;
  int32_t deltaY;
  char keyValue[64];
  int32_t cursor;
  float dpr;
  int32_t payloadLen;
  int32_t imeEditable;
  int32_t imeComposing;
  int32_t caretValid;
  float caretX;
  float caretY;
  float caretW;
  float caretH;
};

static void write_le32(std::vector<uint8_t>& buf, uint32_t v) {
  uint8_t tmp[4];
  std::memcpy(tmp, &v, 4);
  buf.insert(buf.end(), tmp, tmp + 4);
}

static std::vector<uint8_t> build_payload(
    uint32_t flags, const std::string& utf8, uint32_t caretOffset,
    const std::vector<DecodedImeClause>& clauses) {
  std::vector<uint8_t> out;
  write_le32(out, flags);
  write_le32(out, static_cast<uint32_t>(utf8.size()));
  write_le32(out, static_cast<uint32_t>(clauses.size()));
  write_le32(out, caretOffset);
  out.insert(out.end(), utf8.begin(), utf8.end());
  size_t pad = (4u - (utf8.size() % 4u)) % 4u;
  out.insert(out.end(), pad, 0);
  for (const auto& c : clauses) {
    write_le32(out, c.start);
    write_le32(out, c.end);
    write_le32(out, static_cast<uint32_t>(c.type));
  }
  return out;
}

static std::vector<uint8_t> parse_hex(const char* hex) {
  std::vector<uint8_t> out;
  size_t len = std::strlen(hex);
  assert(len % 2 == 0);
  out.reserve(len / 2);
  for (size_t i = 0; i < len; i += 2) {
    char pair[3] = {hex[i], hex[i + 1], '\0'};
    out.push_back(static_cast<uint8_t>(std::strtoul(pair, nullptr, 16)));
  }
  return out;
}

static void test_layout_offsets() {
  static_assert(offsetof(Wasm32XulCmd, state) == 0);
  static_assert(offsetof(Wasm32XulCmd, width) == 4);
  static_assert(offsetof(Wasm32XulCmd, height) == 8);
  static_assert(offsetof(Wasm32XulCmd, result) == 12);
  static_assert(offsetof(Wasm32XulCmd, resultLen) == 16);
  static_assert(offsetof(Wasm32XulCmd, url) == 20);
  static_assert(offsetof(Wasm32XulCmd, op) == 65556);
  static_assert(offsetof(Wasm32XulCmd, cursor) == 65668);
  static_assert(offsetof(Wasm32XulCmd, dpr) == 65672);
  static_assert(offsetof(Wasm32XulCmd, payloadLen) == 65676);
  static_assert(offsetof(Wasm32XulCmd, imeEditable) == 65680);
  static_assert(offsetof(Wasm32XulCmd, imeComposing) == 65684);
  static_assert(offsetof(Wasm32XulCmd, caretValid) == 65688);
  static_assert(offsetof(Wasm32XulCmd, caretX) == 65692);
  static_assert(offsetof(Wasm32XulCmd, caretY) == 65696);
  static_assert(offsetof(Wasm32XulCmd, caretW) == 65700);
  static_assert(offsetof(Wasm32XulCmd, caretH) == 65704);
  static_assert(sizeof(Wasm32XulCmd) == 65708);
}

static void test_dpr_and_backing_size() {
  assert(clamp_dpr(0.0f) == 1.0f);
  assert(clamp_dpr(-1.5f) == 1.0f);
  assert(clamp_dpr(std::numeric_limits<float>::quiet_NaN()) == 1.0f);
  assert(clamp_dpr(std::numeric_limits<float>::infinity()) == 1.0f);
  assert(clamp_dpr(-std::numeric_limits<float>::infinity()) == 1.0f);
  assert(clamp_dpr(0.25f) == 0.5f);
  assert(clamp_dpr(0.5f) == 0.5f);
  assert(clamp_dpr(1.0f) == 1.0f);
  assert(clamp_dpr(1.25f) == 1.25f);
  assert(clamp_dpr(1.5f) == 1.5f);
  assert(clamp_dpr(2.0f) == 2.0f);
  assert(clamp_dpr(3.0f) == 3.0f);
  assert(clamp_dpr(4.0f) == 4.0f);
  assert(clamp_dpr(6.0f) == 4.0f);

  BackingSize b1 = compute_backing_size(800, 600, 0.0f);
  assert(b1.logicalW == 800 && b1.logicalH == 600 && b1.dpr == 1.0f &&
         b1.physicalW == 800 && b1.physicalH == 600);

  BackingSize b2 = compute_backing_size(800, 600, 2.0f);
  assert(b2.logicalW == 800 && b2.logicalH == 600 && b2.dpr == 2.0f &&
         b2.physicalW == 1600 && b2.physicalH == 1200);

  BackingSize b3 = compute_backing_size(801, 601, 1.5f);
  assert(b3.physicalW == 1202 && b3.physicalH == 902);

  BackingSize b4 = compute_backing_size(0, -10, -2.0f);
  assert(b4.logicalW == 1 && b4.logicalH == 1 && b4.dpr == 1.0f &&
         b4.physicalW == 1 && b4.physicalH == 1);

  BackingSize b5 = compute_backing_size(100, 50, 8.0f);
  assert(b5.dpr == 4.0f && b5.physicalW == 400 && b5.physicalH == 200);
}

static void test_ime_decode_and_normalize() {
  // Empty payload (START / COMMIT_AS_IS / CANCEL / QUERY_RECT)
  DecodedImePayload dec;
  assert(decode_ime_payload(nullptr, 0, &dec));
  assert(dec.textByteLen == 0 && dec.clauses.empty() && !dec.hasCaret);

  // Truncated header fails
  uint8_t tiny[8] = {0};
  assert(!decode_ime_payload(tiny, sizeof(tiny), &dec));

  // UTF-8 CJK + emoji surrogate pair + all 5 clause types + padding check
  const std::string cjk = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xF0\x9F\x98\x80";  // 日本語😀 (13 bytes, UTF-16 len 5)
  auto raw = build_payload(
      kImeFlagHasCaret, cjk, 5,
      {{0, 2, IME_CLAUSE_CONVERTED},
       {2, 3, IME_CLAUSE_SELECTED_CONVERTED},
       {3, 5, IME_CLAUSE_RAW}});
  assert(decode_ime_payload(raw.data(), raw.size(), &dec));
  assert(dec.textByteLen == cjk.size());
  assert(std::memcmp(dec.textUtf8, cjk.data(), cjk.size()) == 0);
  assert(dec.hasCaret && dec.caretOffset == 5);
  assert(dec.clauses.size() == 3);
  assert(dec.clauses[1].type == IME_CLAUSE_SELECTED_CONVERTED);

  // Malformed lengths / clause overflows rejected
  auto badText = raw;
  uint32_t huge = 999999u;
  std::memcpy(badText.data() + 4, &huge, 4);
  assert(!decode_ime_payload(badText.data(), badText.size(), &dec));

  auto badCount = raw;
  uint32_t tooMany = kImeMaxClauses + 1;
  std::memcpy(badCount.data() + 8, &tooMany, 4);
  assert(!decode_ime_payload(badCount.data(), badCount.size(), &dec));

  // Normalization: gap filling + sorting + clamping + explicit caret clause
  bool hasCaret = false;
  uint32_t caret = 0;
  auto norm = normalize_ime_clauses(
      {{3, 5, IME_CLAUSE_SELECTED_CONVERTED},
       {1, 2, IME_CLAUSE_CONVERTED},
       {4, 4, IME_CLAUSE_CARET}},
      7, false, 0, &hasCaret, &caret);
  assert(hasCaret && caret == 4);
  assert(norm.size() == 5);
  assert(norm[0].start == 0 && norm[0].end == 1 && norm[0].type == IME_CLAUSE_RAW);
  assert(norm[1].start == 1 && norm[1].end == 2 && norm[1].type == IME_CLAUSE_CONVERTED);
  assert(norm[2].start == 2 && norm[2].end == 3 && norm[2].type == IME_CLAUSE_RAW);
  assert(norm[3].start == 3 && norm[3].end == 5 && norm[3].type == IME_CLAUSE_SELECTED_CONVERTED);
  assert(norm[4].start == 5 && norm[4].end == 7 && norm[4].type == IME_CLAUSE_RAW);

  // No clauses for non-empty string -> single raw clause covering [0, len)
  auto defNorm = normalize_ime_clauses({}, 4, true, 99, &hasCaret, &caret);
  assert(hasCaret && caret == 4);
  assert(defNorm.size() == 1 && defNorm[0].start == 0 && defNorm[0].end == 4 &&
         defNorm[0].type == IME_CLAUSE_RAW);

  // Empty string -> no clauses, caret clamped to 0
  auto emptyNorm = normalize_ime_clauses({{0, 2, IME_CLAUSE_RAW}}, 0, true, 5,
                                         &hasCaret, &caret);
  assert(emptyNorm.empty() && hasCaret && caret == 0);
}

int main(int argc, char** argv) {
  test_layout_offsets();
  test_dpr_and_backing_size();
  test_ime_decode_and_normalize();

  // Optional CLI mode: decode a JS-encoded hex payload and print JSON for
  // cross-language wire verification in dpr-ime.test.mjs.
  if (argc == 3 && std::strcmp(argv[1], "--decode-hex") == 0) {
    auto bytes = parse_hex(argv[2]);
    DecodedImePayload dec;
    if (!decode_ime_payload(bytes.data(), bytes.size(), &dec)) {
      std::fprintf(stderr, "decode_ime_payload failed\n");
      return 2;
    }
    std::printf("{\"textBytes\":%u,\"hasCaret\":%s,\"caret\":%u,\"clauses\":[",
                dec.textByteLen, dec.hasCaret ? "true" : "false",
                dec.caretOffset);
    for (size_t i = 0; i < dec.clauses.size(); ++i) {
      if (i) std::printf(",");
      std::printf("[%u,%u,%u]", dec.clauses[i].start, dec.clauses[i].end,
                  static_cast<unsigned>(dec.clauses[i].type));
    }
    std::printf("]}\n");
  }
  return 0;
}
