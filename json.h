/* A strict, bounded JSON reader for model documents. The whole document
   is read into one table of values; strings are unescaped into one text
   pool. Numbers are read without the C locale, depth is bounded and
   duplicate object keys are rejected. */

#ifndef ZIRAN_GLTF_JSON_H
#define ZIRAN_GLTF_JSON_H

#include <stddef.h>

typedef enum {
  JSON_NULL,
  JSON_FALSE,
  JSON_TRUE,
  JSON_NUMBER,
  JSON_STRING,
  JSON_ARRAY,
  JSON_OBJECT
} JsonType;

typedef struct {
  JsonType type;
  double number;
  /* A string's text, or an object member's key, in the text pool. */
  size_t text;
  size_t length;
  size_t key;
  size_t key_length;
  /* Arrays and objects: their first element and how many; every value:
     the next element of its parent. -1 ends a list. */
  int first;
  int next;
  int count;
} JsonValue;

typedef struct {
  JsonValue *values;
  int value_count;
  int value_capacity;
  char *pool;
  size_t pool_length;
  size_t pool_capacity;
} Json;

/* Reads one complete document; 0 with a message on any error. */
int json_parse(Json *json, const char *text, size_t length, char *error,
               size_t error_size);
void json_free(Json *json);

/* The member `key` of object `at`, or -1. */
int json_member(const Json *json, int at, const char *key);
const char *json_text(const Json *json, int at);

#endif
