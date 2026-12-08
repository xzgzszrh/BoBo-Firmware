/* Host-only tests. This file is outside src/ and must never enter app.elf. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "mijia.h"
#include "third_party/qrcodegen/qrcodegen.h"

static unsigned checks;
#define CHECK(x)                                           \
  do {                                                     \
    checks++;                                              \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

/* json.c alone is compiled with malloc/realloc/free renamed to these wrappers.
 * Failure injection proves every error path releases the grammar stack/tokens. */
static int fail_after = -1, live_allocations;
static bool allocation_fails(void) {
  if (fail_after < 0) return false;
  if (fail_after == 0) return true;
  fail_after--;
  return false;
}
void* mj_test_malloc(size_t n) {
  if (allocation_fails()) return NULL;
  void* p = malloc(n);
  if (p) live_allocations++;
  return p;
}
void* mj_test_realloc(void* old, size_t n) {
  if (allocation_fails()) return NULL;
  bool fresh = old == NULL;
  void* p = realloc(old, n);
  if (p && fresh) live_allocations++;
  return p;
}
void mj_test_free(void* p) {
  if (p) live_allocations--;
  free(p);
}

static void sha1_tests(void) {
  static const struct {
    const char *text, *digest;
  } vectors[] = {
      {"", "da39a3ee5e6b4b0d3255bfef95601890afd80709"},
      {"abc", "a9993e364706816aba3e25717850c26c9cd0d89d"},
      {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "84983e441c3bd26ebaae4aa1f95129e5e54670f1"},
      {"The quick brown fox jumps over the lazy dog", "2fd4e1c67a2d28fced849ee1bb76e7391b93eb12"},
      {"The quick brown fox jumps over the lazy cog", "de9f2c7fd25e1b3afad3e85a0bd17d9b100db4b3"},
      {"0123456701234567012345670123456701234567012345670123456701234567", "e0c094e867ef46c350ef54a7f59dd60bed92ae83"}};
  char hex[43];
  for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors); i++) {
    memset(hex, '!', sizeof(hex));
    mj_sha1(vectors[i].text, strlen(vectors[i].text), hex + 1);
    CHECK(hex[0] == '!' && hex[42] == '!');
    CHECK(strcmp(hex + 1, vectors[i].digest) == 0);
  }
  mj_sha1(NULL, 0, hex);
  CHECK(strcmp(hex, vectors[0].digest) == 0);
  unsigned char* million = malloc(1000001);
  CHECK(million != NULL);
  memset(million, 'a', 1000001);
  mj_sha1(million + 1, 1000000, hex);
  CHECK(strcmp(hex, "34aa973cd4c4daa4f61eeb2bdbad27316534016f") == 0);
  free(million);
  CHECK(mj_hash(NULL, 0) == UINT32_C(0x811c9dc5));
  CHECK(mj_hash("a", 1) == UINT32_C(0xe40c292c));
  CHECK(mj_hash("foobar", 6) == UINT32_C(0xbf9cf968));
}

static void util_tests(void) {
  char guard[130];
  const char* s = "A\xE4\xB8\xAD\xF0\x9F\x98\x80Z";
  size_t total = strlen(s);
  for (size_t cap = 0; cap <= total + 2; cap++) {
    memset(guard, '!', sizeof(guard));
    mj_copy(guard + 1, cap, s);
    CHECK(guard[0] == '!' && guard[cap + 1] == '!');
    if (cap) {
      size_t n = strlen(guard + 1);
      CHECK(n < cap && (n == 0 || n == 1 || n == 4 || n == 8 || n == 9));
      CHECK(memcmp(guard + 1, s, n) == 0);
    }
  }
  strcpy(guard, s);
  mj_copy(guard, 7, guard);
  CHECK(strcmp(guard, "A\xE4\xB8\xAD") == 0);
  mj_copy(guard, sizeof(guard), "x\xE4\xB8");
  CHECK(strcmp(guard, "x") == 0);
  mj_copy(guard, sizeof(guard), "\xC0\x80");
  CHECK(!guard[0]);
  mj_copy(guard, sizeof(guard), "\xED\xA0\x80");
  CHECK(!guard[0]);
  mj_copy(guard, sizeof(guard), "\xF4\x90\x80\x80");
  CHECK(!guard[0]);
  mj_copy(guard, sizeof(guard), NULL);
  CHECK(!guard[0]);
  mj_copy(NULL, 0, NULL);
  const char* url_input = "AZaz09-._~ /+?=&\xE4\xB8\xAD";
  const char* url_output = "AZaz09-._~%20%2F%2B%3F%3D%26%E4%B8%AD";
  const char* escape_input = "a\"\\/\b\f\n\r\t\x01\x1f\xE4\xB8\xAD\xF0\x9F\x98\x80";
  const char* escape_output = "a\\\"\\\\/\\b\\f\\n\\r\\t\\u0001\\u001f\xE4\xB8\xAD\xF0\x9F\x98\x80";
  for (int which = 0; which < 2; which++) {
    const char* in = which ? escape_input : url_input;
    const char* expected = which ? escape_output : url_output;
    size_t need = strlen(expected);
    for (size_t cap = 0; cap <= need + 2; cap++) {
      memset(guard, '!', sizeof(guard));
      size_t got = which ? mj_json_escape(in, guard + 1, cap) : mj_url_encode(in, guard + 1, cap);
      CHECK(guard[0] == '!' && guard[cap + 1] == '!');
      if (cap <= need) {
        CHECK(got == 0);
        if (cap) CHECK(guard[1] == 0);
      } else {
        CHECK(got == need);
        CHECK(strcmp(guard + 1, expected) == 0);
      }
    }
  }
  CHECK(mj_url_encode("", guard, sizeof(guard)) == 0 && guard[0] == 0);
  CHECK(mj_json_escape("", guard, sizeof(guard)) == 0 && guard[0] == 0);
  CHECK(mj_url_encode("a", NULL, 0) == 0);
  CHECK(mj_json_escape("a", NULL, 0) == 0);
  CHECK(mj_json_escape("x\xF0\x9F", guard, sizeof(guard)) == 0 && guard[0] == 0);
  for (int c = 1; c < 32; c++) {
    char input[2] = {(char)c, 0};
    char literal[10] = {'"', 0};
    size_t n = mj_json_escape(input, literal + 1, sizeof(literal) - 2);
    CHECK(n == 2 || n == 6);
    literal[n + 1] = '"';
    literal[n + 2] = 0;
    mj_json doc;
    CHECK(mj_json_parse(&doc, literal));
    CHECK(mj_json_string(&doc, 0, guard, sizeof(guard)));
    CHECK(guard[0] == c && guard[1] == 0);
    mj_json_free(&doc);
  }
}

static void json_validity_tests(void) {
  static const char* const good[] = {"0",
                                     "-0",
                                     "true",
                                     "false",
                                     "null",
                                     " -12.5e+10 \t\r\n",
                                     "0.01",
                                     "1E-200",
                                     "1e99999",
                                     "{}",
                                     "[]",
                                     "\"\"",
                                     "[{},[],null,true,false,0,-4,3.5,\"hi\"]",
                                     "{\"x\":1,\"x\":2}",
                                     "\"\\u0000\"",
                                     "\"\\u4e2d\\u6587\"",
                                     "\"\\uD83D\\uDE00\"",
                                     "\"\\uD800\\uDC00\"",
                                     "\"\\uDBFF\\uDFFF\"",
                                     "\"\xF4\x8F\xBF\xBF\"",
                                     "{\"a\":[{\"b\":[1,2]},[],{}],\"c\":{\"d\":true}}",
                                     "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"",
                                     "\"\xE4\xB8\xAD\xE6\x96\x87\""};
  static const char* const bad[] = {"",
                                    " ",
                                    "[",
                                    "{",
                                    "}",
                                    "]",
                                    "[}",
                                    "{]",
                                    "[[[]]",
                                    "\"",
                                    "\"abc",
                                    "\"a\\",
                                    "tru",
                                    "False",
                                    "nil",
                                    "TRUE",
                                    "trueX",
                                    "[truefalse]",
                                    "true false",
                                    "{}{}",
                                    "[]1",
                                    "\"x\"null",
                                    "NaN",
                                    "Infinity",
                                    "+1",
                                    ".5",
                                    "1.",
                                    "1e",
                                    "1e+",
                                    "1e-",
                                    "-",
                                    "--1",
                                    "01",
                                    "-01",
                                    "0x10",
                                    "[1 2]",
                                    "[1,]",
                                    "[,1]",
                                    "[1,,2]",
                                    "[1:2]",
                                    "{,}",
                                    "{a:1}",
                                    "{1:2}",
                                    "{true:2}",
                                    "{\"a\" 1}",
                                    "{\"a\":}",
                                    "{\"a\":1,}",
                                    "{\"a\":1 \"b\":2}",
                                    "{\"a\":1:2}",
                                    "{\"a\",1}",
                                    "{\"a\"}",
                                    "\"\\q\"",
                                    "\"\\u\"",
                                    "\"\\u123\"",
                                    "\"\\u12XZ\"",
                                    "\"a\nb\"",
                                    "\"a\tb\"",
                                    "\"\\uD800\"",
                                    "\"\\uDC00\"",
                                    "\"\\uD800x\"",
                                    "\"\\uD800\\u0041\"",
                                    "\"\\uD800\\uD800\"",
                                    "\"\x80\"",
                                    "\"\xC0\x80\"",
                                    "\"\xC1\xBF\"",
                                    "\"\xE0\x80\x80\"",
                                    "\"\xED\xA0\x80\"",
                                    "\"\xF0\x80\x80\x80\"",
                                    "\"\xF4\x90\x80\x80\"",
                                    "\"\xF5\x80\x80\x80\"",
                                    "\"\xE4\xB8",
                                    "\xEF\xBB\xBF{}",
                                    "\v0",
                                    "0\f",
                                    "/*x*/null",
                                    "//x\ntrue"};
  for (size_t i = 0; i < sizeof(good) / sizeof(*good); i++) {
    mj_json doc;
    CHECK(mj_json_parse(&doc, good[i]));
    CHECK(doc.count > 0 && mj_json_skip(&doc, 0) == doc.count);
    mj_json_free(&doc);
    CHECK(doc.text == NULL && doc.tokens == NULL && doc.count == 0);
    mj_json_free(&doc);
  }
  for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
    size_t n = strlen(bad[i]);
    char* exact = malloc(n + 1);
    CHECK(exact != NULL);
    memcpy(exact, bad[i], n + 1);
    mj_json doc;
    if (mj_json_parse(&doc, exact)) {
      fprintf(stderr, "Unexpected JSON acceptance at bad vector %zu\n", i);
      CHECK(false);
    }
    CHECK(doc.text == NULL && doc.tokens == NULL && doc.count == 0);
    free(exact);
  }
  CHECK(!mj_json_parse(NULL, "{}"));
  mj_json doc;
  CHECK(!mj_json_parse(&doc, NULL));
  mj_json_free(NULL);
  CHECK(live_allocations == 0);
}

static void json_access_tests(void) {
  const char* source =
      "{\"skip\":{\"x\":[{},[1,2],3]},\"a\\u0062\":[{\"v\":7},[],\"\\u4e2d\\u6587\\ud83d\\ude00\"],\"last\":true}";
  mj_json doc;
  CHECK(mj_json_parse(&doc, source));
  int a = mj_json_key(&doc, 0, "ab"), last = mj_json_key(&doc, 0, "last");
  CHECK(a > 0 && last > a && mj_json_key(&doc, 0, "absent") == -1);
  int obj = mj_json_at(&doc, a, 0), empty = mj_json_at(&doc, a, 1), str = mj_json_at(&doc, a, 2);
  CHECK(obj == a + 1 && empty == mj_json_skip(&doc, obj) && str == mj_json_skip(&doc, empty));
  CHECK(mj_json_skip(&doc, a - 1) == last - 1); /* key subtree includes value */
  CHECK(mj_json_int(&doc, mj_json_key(&doc, obj, "v"), -1) == 7);
  CHECK(mj_json_at(&doc, empty, 0) == -1 && mj_json_at(&doc, a, 3) == -1);
  CHECK(mj_json_at(&doc, a, -1) == -1 && mj_json_at(&doc, 0, 0) == -1);
  CHECK(mj_json_key(&doc, str, "v") == -1);
  CHECK(mj_json_bool(&doc, last, false) && !mj_json_bool(&doc, str, false));
  CHECK(mj_json_equal(&doc, str, "\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x98\x80"));
  CHECK(!mj_json_equal(&doc, str, "\xE4\xB8\xAD"));
  char out[130];
  for (int index = -1; index <= doc.count; index += doc.count + 1) {
    CHECK(mj_json_skip(&doc, index) == -1);
    CHECK(!mj_json_string(&doc, index, out, sizeof(out)) && out[0] == 0);
    CHECK(!mj_json_raw(&doc, index, out, sizeof(out)) && out[0] == 0);
  }
  const char* decoded = "\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x98\x80";
  const char* raw = "\"\\u4e2d\\u6587\\ud83d\\ude00\"";
  for (int which = 0; which < 2; which++) {
    const char* expected = which ? raw : decoded;
    size_t n = strlen(expected);
    for (size_t cap = 0; cap <= n + 2; cap++) {
      memset(out, '!', sizeof(out));
      bool ok = which ? mj_json_raw(&doc, str, out + 1, cap) : mj_json_string(&doc, str, out + 1, cap);
      CHECK(out[0] == '!' && out[cap + 1] == '!');
      CHECK(ok == (cap > n));
      if (ok)
        CHECK(strcmp(out + 1, expected) == 0);
      else if (cap)
        CHECK(out[1] == 0);
    }
  }
  CHECK(mj_json_raw(&doc, obj, out, sizeof(out)) && strcmp(out, "{\"v\":7}") == 0);
  CHECK(!mj_json_string(&doc, last, out, sizeof(out)));
  mj_json_free(&doc);
  CHECK(mj_json_parse(&doc, "[\"a\\u0000b\",\"\\u0000\",\"\"]"));
  CHECK(!mj_json_string(&doc, 1, out, sizeof(out)) && out[0] == 0);
  CHECK(!mj_json_equal(&doc, 1, "a") && !mj_json_equal(&doc, 2, ""));
  CHECK(mj_json_raw(&doc, 1, out, sizeof(out)) && strcmp(out, "\"a\\u0000b\"") == 0);
  CHECK(mj_json_string(&doc, 3, out, 1) && !out[0]);
  mj_json_free(&doc);
  CHECK(mj_json_parse(
      &doc,
      "[2147483647,-2147483648,2147483648,-2147483649,1.5,1e3,true,false,null,\"12\",-0,1e9999,-1e9999,-2.5e-2]"));
  CHECK(mj_json_int(&doc, 1, 9) == INT_MAX && mj_json_int(&doc, 2, 9) == INT_MIN);
  for (int i = 3; i <= 10; i++) CHECK(mj_json_int(&doc, i, 9) == 9);
  CHECK(mj_json_int(&doc, 11, 9) == 0);
  CHECK(mj_json_number(&doc, 5, 9) == 1.5 && mj_json_number(&doc, 6, 9) == 1000);
  CHECK(mj_json_number(&doc, 7, 9) == 9 && mj_json_number(&doc, 10, 9) == 9);
  CHECK(mj_json_number(&doc, 12, 9) == 9 && mj_json_number(&doc, 13, 9) == 9);
  CHECK(mj_json_number(&doc, 14, 9) == -0.025);
  CHECK(mj_json_bool(&doc, 7, false) && !mj_json_bool(&doc, 8, true));
  CHECK(mj_json_bool(&doc, 9, true) && !mj_json_bool(&doc, 9, false));
  mj_json_free(&doc);
  CHECK(live_allocations == 0);
}

static void large_and_oom_tests(void) {
  const size_t cap = 256u * 1024u;
  char* text = malloc(cap + 2);
  CHECK(text != NULL);
  /* Maximum-density flat array, 131071 elements and exact 256KB input. */
  text[0] = '[';
  for (size_t i = 1; i < cap - 2; i += 2) {
    text[i] = '0';
    text[i + 1] = ',';
  }
  text[cap - 2] = ']';
  text[cap - 1] = ' ';
  text[cap] = 0;
  mj_json doc;
  CHECK(mj_json_parse(&doc, text));
  CHECK(doc.count == 131072 && doc.tokens[0].size == 131071);
  CHECK(mj_json_skip(&doc, 0) == doc.count);
  CHECK(mj_json_at(&doc, 0, 131070) == 131071);
  mj_json_free(&doc);
  text[cap] = ' ';
  text[cap + 1] = 0;
  CHECK(!mj_json_parse(&doc, text));
  /* Extreme nesting exercises both validator and jsmn without recursion. */
  size_t depth = 65536;
  memset(text, '[', depth);
  memset(text + depth, ']', depth);
  text[depth * 2] = 0;
  CHECK(mj_json_parse(&doc, text));
  CHECK(doc.count == (int)depth && mj_json_skip(&doc, 0) == (int)depth);
  mj_json_free(&doc);
  text[depth * 2 - 1] = 0;
  CHECK(!mj_json_parse(&doc, text));
  text[depth * 2 - 1] = ']';
  /* Inject failure at every grammar growth and the final token allocation. */
  bool reached_success = false;
  for (int step = 0; step < 32; step++) {
    fail_after = step;
    bool ok = mj_json_parse(&doc, text);
    fail_after = -1;
    if (ok) {
      mj_json_free(&doc);
      reached_success = true;
    } else
      CHECK(doc.tokens == NULL && doc.text == NULL && doc.count == 0);
    CHECK(live_allocations == 0);
    if (ok) break;
  }
  CHECK(reached_success);
  free(text);
}

static void qr_tests(void) {
  const size_t cap = qrcodegen_BUFFER_LEN_FOR_VERSION(16);
  uint8_t *a = malloc(cap + 2), *b = malloc(cap + 2);
  char* too_long = malloc(2001);
  CHECK(a && b && too_long);
  memset(too_long, 'x', 2000);
  too_long[2000] = 0;
  const char* url =
      "https://account.xiaomi.com/oauth2/"
      "authorize?client_id=2882303761520251711&redirect_uri=http%3A%2F%2Fhomeassistant.local%3A8123&response_type=code&"
      "device_id=ha.test&state=0000000000000000000000000000000000000000&skip_confirm=false";
  for (int mask = -1; mask < 8; mask++) {
    memset(a, 0xA5, cap + 2);
    memset(b, 0xA5, cap + 2);
    CHECK(qrcodegen_encodeText(url, a + 1, b + 1, qrcodegen_Ecc_MEDIUM, 1, 16, (enum qrcodegen_Mask)mask, true));
    int n = qrcodegen_getSize(b + 1);
    CHECK(n >= 21 && n <= 81 && (n - 17) % 4 == 0);
    CHECK(qrcodegen_getModule(b + 1, 0, 0) && qrcodegen_getModule(b + 1, 3, 3));
    CHECK(!qrcodegen_getModule(b + 1, 1, 1));
    CHECK(!qrcodegen_getModule(b + 1, -1, 0) && !qrcodegen_getModule(b + 1, n, n));
    CHECK(a[0] == 0xA5 && a[cap + 1] == 0xA5 && b[0] == 0xA5 && b[cap + 1] == 0xA5);
  }
  CHECK(!qrcodegen_encodeText(too_long, a + 1, b + 1, qrcodegen_Ecc_MEDIUM, 1, 16, qrcodegen_Mask_AUTO, true));
  CHECK(b[1] == 0 && b[cap + 1] == 0xA5);
  CHECK(qrcodegen_encodeText("", a + 1, b + 1, qrcodegen_Ecc_LOW, 1, 16, qrcodegen_Mask_AUTO, true));
  CHECK(qrcodegen_getSize(b + 1) == 21);
  CHECK(qrcodegen_isNumeric("0123") && !qrcodegen_isNumeric("1a"));
  CHECK(qrcodegen_isAlphanumeric("HELLO WORLD") && !qrcodegen_isAlphanumeric("hello"));
  free(a);
  free(b);
  free(too_long);
}

static void corpus_test(const char* path) {
  FILE* f = fopen(path, "rb");
  CHECK(f != NULL);
  unsigned cases = 0;
  for (;;) {
    unsigned char h[5];
    size_t got = fread(h, 1, 5, f);
    if (!got) break;
    CHECK(got == 5);
    size_t len = (size_t)h[1] | (size_t)h[2] << 8 | (size_t)h[3] << 16 | (size_t)h[4] << 24;
    CHECK(len <= 262146);
    char* s = malloc(len + 1);
    CHECK(s != NULL);
    CHECK(fread(s, 1, len, f) == len);
    s[len] = 0;
    mj_json doc;
    bool ok = mj_json_parse(&doc, s);
    if (ok != (h[0] != 0)) {
      fprintf(stderr, "Corpus mismatch case %u, expected %u, length %zu\n", cases, h[0], len);
      CHECK(false);
    }
    if (ok) {
      CHECK(mj_json_skip(&doc, 0) == doc.count);
      char* raw = malloc(len + 1);
      CHECK(raw != NULL);
      CHECK(mj_json_raw(&doc, 0, raw, len + 1));
      mj_json round;
      CHECK(mj_json_parse(&round, raw));
      CHECK(round.count == doc.count);
      mj_json_free(&round);
      free(raw);
    }
    mj_json_free(&doc);
    free(s);
    cases++;
    CHECK(live_allocations == 0);
  }
  CHECK(ferror(f) == 0);
  fclose(f);
  fprintf(stdout, "JSON differential corpus: %u cases PASS\n", cases);
}

static int emit_qr(int argc, char** argv) {
  if (argc != 6) return 2;
  int version = atoi(argv[2]), mask = atoi(argv[3]), ecc = atoi(argv[4]);
  if (version < 1 || version > 40 || mask < -1 || mask > 7 || ecc < 0 || ecc > 3) return 2;
  size_t cap = (size_t)qrcodegen_BUFFER_LEN_FOR_VERSION(version);
  uint8_t *a = malloc(cap), *b = malloc(cap);
  CHECK(a && b);
  bool ok =
      qrcodegen_encodeText(argv[5], a, b, (enum qrcodegen_Ecc)ecc, version, version, (enum qrcodegen_Mask)mask, false);
  if (ok) {
    int n = qrcodegen_getSize(b);
    for (int y = 0; y < n; y++) {
      for (int x = 0; x < n; x++) putchar(qrcodegen_getModule(b, x, y) ? '1' : '0');
      putchar('\n');
    }
  }
  free(a);
  free(b);
  return ok ? 0 : 3;
}

static int hash_corpus(const char* path) {
  FILE* f = fopen(path, "rb");
  CHECK(f != NULL);
  for (;;) {
    unsigned char h[4];
    size_t got = fread(h, 1, 4, f);
    if (!got) break;
    CHECK(got == 4);
    size_t len = (size_t)h[0] | (size_t)h[1] << 8 | (size_t)h[2] << 16 | (size_t)h[3] << 24;
    CHECK(len <= 1000000);
    unsigned char* data = malloc(len + 1);
    CHECK(data != NULL);
    CHECK(fread(data + 1, 1, len, f) == len);
    char hex[41];
    mj_sha1(data + 1, len, hex);
    puts(hex);
    free(data);
  }
  CHECK(ferror(f) == 0);
  fclose(f);
  return 0;
}

int main(int argc, char** argv) {
  if (argc >= 2 && strcmp(argv[1], "--qr") == 0) return emit_qr(argc, argv);
  if (argc == 3 && strcmp(argv[1], "--sha1") == 0) return hash_corpus(argv[2]);
  sha1_tests();
  util_tests();
  json_validity_tests();
  json_access_tests();
  large_and_oom_tests();
  qr_tests();
  if (argc == 2) corpus_test(argv[1]);
  CHECK(live_allocations == 0);
  fprintf(stdout, "util_test: %u checks PASS\n", checks);
  return 0;
}
