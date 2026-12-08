#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "third_party/jsmn/jsmn.h"

typedef struct {
  const char* text;
  jsmntok_t* tokens;
  int count;
} mj_json;
bool mj_json_parse(mj_json* doc, const char* text);
void mj_json_free(mj_json* doc);
int mj_json_skip(const mj_json* doc, int token);                  /* Next token after subtree. */
int mj_json_key(const mj_json* doc, int object, const char* key); /* -1 missing. */
int mj_json_at(const mj_json* doc, int array, int index);
bool mj_json_equal(const mj_json* doc, int token, const char* text);
bool mj_json_string(const mj_json* doc, int token, char* out, size_t cap); /* Decode UTF-8 escapes. */
bool mj_json_raw(const mj_json* doc, int token, char* out, size_t cap);    /* Complete JSON value. */
int mj_json_int(const mj_json* doc, int token, int fallback);
double mj_json_number(const mj_json* doc, int token, double fallback);
bool mj_json_bool(const mj_json* doc, int token, bool fallback);
