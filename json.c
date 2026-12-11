#include "json.h"
#include "message.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { DEPTH_MAX = 128, VALUES_MAX = 4194304 };

typedef struct {
  Json *json;
  const char *text;
  size_t length;
  size_t at;
  char *error;
  size_t error_size;
  int failed;
} Reader;

static void fail(Reader *reader, const char *message) {
  if (!reader->failed && reader->error && reader->error_size) {
    Message output = {reader->error, reader->error_size};
    message_write(&output, "JSON ");
    message_write(&output, message);
    message_write(&output, " at byte ");
    message_unsigned(&output, reader->at);
    message_finish(&output);
  }
  reader->failed = 1;
}

static void space(Reader *reader) {
  while (reader->at < reader->length) {
    char c = reader->text[reader->at];
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
      return;
    }
    reader->at++;
  }
}

static int add_value(Reader *reader, JsonType type) {
  Json *json = reader->json;
  if (json->value_count == json->value_capacity) {
    if (json->value_capacity >= VALUES_MAX) {
      fail(reader, "has too many values");
      return -1;
    }
    int capacity = json->value_capacity ? json->value_capacity * 2 : 256;
    JsonValue *grown = realloc(json->values, sizeof *grown * (size_t)capacity);
    if (!grown) {
      fail(reader, "is out of memory");
      return -1;
    }
    json->values = grown;
    json->value_capacity = capacity;
  }
  int index = json->value_count++;
  JsonValue *value = &json->values[index];
  memset(value, 0, sizeof *value);
  value->type = type;
  value->first = -1;
  value->next = -1;
  return index;
}

static int pool_byte(Reader *reader, char byte) {
  Json *json = reader->json;
  if (json->pool_length == json->pool_capacity) {
    size_t capacity = json->pool_capacity ? json->pool_capacity * 2 : 4096;
    char *grown = realloc(json->pool, capacity);
    if (!grown) {
      fail(reader, "is out of memory");
      return 0;
    }
    json->pool = grown;
    json->pool_capacity = capacity;
  }
  json->pool[json->pool_length++] = byte;
  return 1;
}

static int utf8(Reader *reader, unsigned long code) {
  if (code < 0x80) {
    return pool_byte(reader, (char)code);
  }
  if (code < 0x800) {
    return pool_byte(reader, (char)(0xc0 | code >> 6)) &&
           pool_byte(reader, (char)(0x80 | (code & 0x3f)));
  }
  if (code < 0x10000) {
    return pool_byte(reader, (char)(0xe0 | code >> 12)) &&
           pool_byte(reader, (char)(0x80 | ((code >> 6) & 0x3f))) &&
           pool_byte(reader, (char)(0x80 | (code & 0x3f)));
  }
  return pool_byte(reader, (char)(0xf0 | code >> 18)) &&
         pool_byte(reader, (char)(0x80 | ((code >> 12) & 0x3f))) &&
         pool_byte(reader, (char)(0x80 | ((code >> 6) & 0x3f))) &&
         pool_byte(reader, (char)(0x80 | (code & 0x3f)));
}

static int hex4(Reader *reader, unsigned long *out) {
  if (reader->length - reader->at < 4) {
    fail(reader, "has a short escape");
    return 0;
  }
  unsigned long value = 0;
  for (int index = 0; index < 4; index++) {
    char c = reader->text[reader->at++];
    value <<= 4;
    if (c >= '0' && c <= '9') {
      value |= (unsigned long)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      value |= (unsigned long)(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      value |= (unsigned long)(c - 'A' + 10);
    } else {
      fail(reader, "has a bad escape");
      return 0;
    }
  }
  *out = value;
  return 1;
}

/* Reads a string after its opening quote into the pool, NUL-terminated;
   returns its pool offset and sets *length. */
static size_t string(Reader *reader, size_t *length) {
  size_t start = reader->json->pool_length;
  while (!reader->failed) {
    if (reader->at >= reader->length) {
      fail(reader, "has an unterminated string");
      break;
    }
    unsigned char c = (unsigned char)reader->text[reader->at++];
    if (c == '"') {
      break;
    }
    if (c < 0x20) {
      fail(reader, "has a control character in a string");
      break;
    }
    if (c != '\\') {
      pool_byte(reader, (char)c);
      continue;
    }
    if (reader->at >= reader->length) {
      fail(reader, "has an unterminated escape");
      break;
    }
    char e = reader->text[reader->at++];
    unsigned long code;
    switch (e) {
    case '"':
    case '\\':
    case '/':
      pool_byte(reader, e);
      break;
    case 'b':
      pool_byte(reader, '\b');
      break;
    case 'f':
      pool_byte(reader, '\f');
      break;
    case 'n':
      pool_byte(reader, '\n');
      break;
    case 'r':
      pool_byte(reader, '\r');
      break;
    case 't':
      pool_byte(reader, '\t');
      break;
    case 'u':
      if (!hex4(reader, &code)) {
        break;
      }
      if (code >= 0xd800 && code <= 0xdbff) {
        unsigned long low;
        if (reader->length - reader->at < 6 || reader->text[reader->at] != '\\' ||
            reader->text[reader->at + 1] != 'u') {
          fail(reader, "has a lone surrogate");
          break;
        }
        reader->at += 2;
        if (!hex4(reader, &low)) {
          break;
        }
        if (low < 0xdc00 || low > 0xdfff) {
          fail(reader, "has a lone surrogate");
          break;
        }
        code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
      } else if (code >= 0xdc00 && code <= 0xdfff) {
        fail(reader, "has a lone surrogate");
        break;
      }
      if (code == 0) {
        fail(reader, "has a NUL in a string");
        break;
      }
      utf8(reader, code);
      break;
    default:
      fail(reader, "has a bad escape");
      break;
    }
  }
  *length = reader->json->pool_length - start;
  pool_byte(reader, '\0');
  return start;
}

static double number(Reader *reader) {
  const char *text = reader->text;
  size_t at = reader->at;
  int negative = 0;
  if (at < reader->length && text[at] == '-') {
    negative = 1;
    at++;
  }
  if (at >= reader->length || text[at] < '0' || text[at] > '9') {
    fail(reader, "has a bad number");
    return 0;
  }
  double mantissa = 0;
  int exponent = 0;
  int digits = 0;
  if (text[at] == '0') {
    at++;
  } else {
    while (at < reader->length && text[at] >= '0' && text[at] <= '9') {
      if (digits < 19) {
        mantissa = mantissa * 10 + (text[at] - '0');
        digits++;
      } else {
        exponent++;
      }
      at++;
    }
  }
  if (at < reader->length && text[at] == '.') {
    at++;
    if (at >= reader->length || text[at] < '0' || text[at] > '9') {
      fail(reader, "has a bad number");
      return 0;
    }
    while (at < reader->length && text[at] >= '0' && text[at] <= '9') {
      if (digits < 19) {
        mantissa = mantissa * 10 + (text[at] - '0');
        digits++;
        exponent--;
      }
      at++;
    }
  }
  if (at < reader->length && (text[at] == 'e' || text[at] == 'E')) {
    at++;
    int sign = 1;
    if (at < reader->length && (text[at] == '+' || text[at] == '-')) {
      sign = text[at] == '-' ? -1 : 1;
      at++;
    }
    if (at >= reader->length || text[at] < '0' || text[at] > '9') {
      fail(reader, "has a bad number");
      return 0;
    }
    int power = 0;
    while (at < reader->length && text[at] >= '0' && text[at] <= '9') {
      if (power < 10000) {
        power = power * 10 + (text[at] - '0');
      }
      at++;
    }
    exponent += sign * power;
  }
  reader->at = at;
  double value = mantissa == 0 ? 0 : mantissa * pow(10.0, exponent);
  /* Reject overflow before applying the sign of this binary64 number. */
  if (!(value <= 1.7976931348623157e308)) {
    fail(reader, "has a number out of range");
    return 0;
  }
  return negative ? -value : value;
}

static int literal(Reader *reader, const char *word) {
  size_t length = strlen(word);
  if (reader->length - reader->at < length ||
      memcmp(reader->text + reader->at, word, length) != 0) {
    fail(reader, "has an unknown word");
    return 0;
  }
  reader->at += length;
  return 1;
}

static int value(Reader *reader, int depth);

static int same_key(const Json *json, int a, int b) {
  const JsonValue *x = &json->values[a];
  const JsonValue *y = &json->values[b];
  return x->key_length == y->key_length &&
         memcmp(json->pool + x->key, json->pool + y->key, x->key_length) == 0;
}

static int container(Reader *reader, int depth, int object) {
  if (depth >= DEPTH_MAX) {
    fail(reader, "is nested too deeply");
    return -1;
  }
  int index = add_value(reader, object ? JSON_OBJECT : JSON_ARRAY);
  if (index < 0) {
    return -1;
  }
  reader->at++;
  space(reader);
  char close = object ? '}' : ']';
  if (reader->at < reader->length && reader->text[reader->at] == close) {
    reader->at++;
    return index;
  }
  int last = -1;
  while (!reader->failed) {
    size_t key = 0;
    size_t key_length = 0;
    if (object) {
      space(reader);
      if (reader->at >= reader->length || reader->text[reader->at] != '"') {
        fail(reader, "expects a key");
        return -1;
      }
      reader->at++;
      key = string(reader, &key_length);
      space(reader);
      if (reader->at >= reader->length || reader->text[reader->at] != ':') {
        fail(reader, "expects ':'");
        return -1;
      }
      reader->at++;
    }
    int child = value(reader, depth + 1);
    if (child < 0) {
      return -1;
    }
    JsonValue *item = &reader->json->values[child];
    item->key = key;
    item->key_length = key_length;
    if (object) {
      /* Model objects are small; the bound keeps the duplicate check cheap. */
      if (reader->json->values[index].count >= 4096) {
        fail(reader, "has an object with too many members");
        return -1;
      }
      for (int other = reader->json->values[index].first; other >= 0;
           other = reader->json->values[other].next) {
        if (same_key(reader->json, other, child)) {
          fail(reader, "has a duplicate key");
          return -1;
        }
      }
    }
    if (last < 0) {
      reader->json->values[index].first = child;
    } else {
      reader->json->values[last].next = child;
    }
    last = child;
    reader->json->values[index].count++;
    space(reader);
    if (reader->at >= reader->length) {
      fail(reader, "ends inside a container");
      return -1;
    }
    char c = reader->text[reader->at++];
    if (c == close) {
      return index;
    }
    if (c != ',') {
      fail(reader, "expects ',' or a close");
      return -1;
    }
  }
  return -1;
}

static int value(Reader *reader, int depth) {
  space(reader);
  if (reader->at >= reader->length) {
    fail(reader, "ends early");
    return -1;
  }
  char c = reader->text[reader->at];
  if (c == '{' || c == '[') {
    return container(reader, depth, c == '{');
  }
  if (c == '"') {
    reader->at++;
    size_t length;
    size_t text = string(reader, &length);
    int index = add_value(reader, JSON_STRING);
    if (index >= 0) {
      reader->json->values[index].text = text;
      reader->json->values[index].length = length;
    }
    return reader->failed ? -1 : index;
  }
  if (c == 't' || c == 'f' || c == 'n') {
    JsonType type = c == 't' ? JSON_TRUE : c == 'f' ? JSON_FALSE : JSON_NULL;
    if (!literal(reader, c == 't' ? "true" : c == 'f' ? "false" : "null")) {
      return -1;
    }
    return add_value(reader, type);
  }
  double read = number(reader);
  if (reader->failed) {
    return -1;
  }
  int index = add_value(reader, JSON_NUMBER);
  if (index >= 0) {
    reader->json->values[index].number = read;
  }
  return index;
}

int json_parse(Json *json, const char *text, size_t length, char *error,
               size_t error_size) {
  memset(json, 0, sizeof *json);
  Reader reader = {json, text, length, 0, error, error_size, 0};
  int root = value(&reader, 0);
  space(&reader);
  if (!reader.failed && reader.at != length) {
    fail(&reader, "has text after the document");
  }
  if (reader.failed || root != 0) {
    json_free(json);
    return 0;
  }
  return 1;
}

void json_free(Json *json) {
  free(json->values);
  free(json->pool);
  memset(json, 0, sizeof *json);
}

int json_member(const Json *json, int at, const char *key) {
  if (at < 0 || json->values[at].type != JSON_OBJECT) {
    return -1;
  }
  size_t length = strlen(key);
  for (int child = json->values[at].first; child >= 0;
       child = json->values[child].next) {
    const JsonValue *item = &json->values[child];
    if (item->key_length == length &&
        memcmp(json->pool + item->key, key, length) == 0) {
      return child;
    }
  }
  return -1;
}

const char *json_text(const Json *json, int at) {
  if (at < 0 || json->values[at].type != JSON_STRING) {
    return NULL;
  }
  return json->pool + json->values[at].text;
}
