/* Reads glTF 2.0 and VRM models from memory with every reference checked.
   See gltf.h for what is kept. */

#include "gltf.h"
#include "json.h"
#include "message.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { GLB_JSON = 0x4e4f534a, GLB_BIN = 0x004e4942, OWNED_MAX = 4096 };

typedef struct {
  void *blocks[OWNED_MAX];
  int count;
} Owned;

typedef struct {
  ZxGltfModel *model;
  Owned *owned;
  Json json;
  int root;
  const unsigned char *bin;
  size_t bin_length;
  int has_bin;
  char *error;
  size_t error_size;
  int failed;
} Loader;

/* A diagnostic contains up to two field names and three nonnegative
   counts or indices. Keep formatting bounded without relying on stdio. */
static int diagnostic(Loader *loader, const char *format, const char *name,
                      const char *field, size_t first, size_t second, size_t third) {
  if (!loader->failed && loader->error && loader->error_size) {
    Message message = {loader->error, loader->error_size};
    while (*format) {
      if (*format != '%') {
        message_byte(&message, *format++);
        continue;
      }
      if (format[1] == 's') {
        message_write(&message, name);
        name = field;
      } else {
        message_unsigned(&message, first);
        first = second;
        second = third;
      }
      format += 2;
    }
    message_finish(&message);
  }
  loader->failed = 1;
  return 0;
}

static int fail(Loader *loader, const char *message) {
  return diagnostic(loader, message, NULL, NULL, 0, 0, 0);
}

static int fail_field(Loader *loader, const char *format, const char *name,
                      const char *field) {
  return diagnostic(loader, format, name, field, 0, 0, 0);
}

static int fail_index(Loader *loader, const char *format, size_t index) {
  return diagnostic(loader, format, NULL, NULL, index, 0, 0);
}

static void *own(Loader *loader, size_t count, size_t size) {
  if (loader->owned->count == OWNED_MAX) {
    fail(loader, "model needs too many allocations");
    return NULL;
  }
  void *block = calloc(count ? count : 1, size);
  if (!block) {
    fail(loader, "out of memory");
    return NULL;
  }
  loader->owned->blocks[loader->owned->count++] = block;
  return block;
}

/* --- Reading JSON values --------------------------------------------------- */

static const JsonValue *at(const Loader *loader, int index) {
  return &loader->json.values[index];
}

static int member(const Loader *loader, int object, const char *key) {
  return json_member(&loader->json, object, key);
}

/* A whole number in [minimum, maximum] at `index`; `fallback` when the
   member is absent (index < 0). */
static int whole(Loader *loader, int index, double minimum, double maximum,
                 double fallback, double *out, const char *what) {
  if (index < 0) {
    *out = fallback;
    return 1;
  }
  const JsonValue *value = at(loader, index);
  if (value->type != JSON_NUMBER || value->number != floor(value->number) ||
      value->number < minimum || value->number > maximum) {
    return fail_field(loader, "%s is not a whole number in range", what, NULL);
  }
  *out = value->number;
  return 1;
}

static int index_of(Loader *loader, int object, const char *key, int count,
                    int required, int *out, const char *what) {
  int index = member(loader, object, key);
  if (index < 0) {
    if (required) {
      return fail_field(loader, "%s has no %s", what, key);
    }
    *out = -1;
    return 1;
  }
  double value;
  if (!whole(loader, index, 0, count - 1, 0, &value, what)) {
    return 0;
  }
  *out = (int)value;
  return 1;
}

static int size_member(Loader *loader, int object, const char *key, size_t fallback,
                       int required, size_t *out, const char *what) {
  int index = member(loader, object, key);
  if (index < 0 && required) {
    return fail_field(loader, "%s has no %s", what, key);
  }
  double value;
  if (!whole(loader, index, 0, ZX_GLTF_BYTES_MAX, (double)fallback, &value, what)) {
    return 0;
  }
  *out = (size_t)value;
  return 1;
}

static int real(Loader *loader, int index, double fallback, double *out,
                const char *what) {
  if (index < 0) {
    *out = fallback;
    return 1;
  }
  const JsonValue *value = at(loader, index);
  if (value->type != JSON_NUMBER) {
    return fail_field(loader, "%s is not a number", what, NULL);
  }
  *out = value->number;
  return 1;
}

static int boolean(Loader *loader, int index, int fallback, int *out,
                   const char *what) {
  if (index < 0) {
    *out = fallback;
    return 1;
  }
  const JsonValue *value = at(loader, index);
  if (value->type != JSON_TRUE && value->type != JSON_FALSE) {
    return fail_field(loader, "%s is not true or false", what, NULL);
  }
  *out = value->type == JSON_TRUE;
  return 1;
}

/* Copies an optional string member, cut to the name bound. */
static int name(Loader *loader, int object, const char *key, char *out,
                size_t capacity) {
  out[0] = '\0';
  int index = member(loader, object, key);
  if (index < 0) {
    return 1;
  }
  const char *text = json_text(&loader->json, index);
  if (!text) {
    return fail_field(loader, "%s is not a string", key, NULL);
  }
  size_t length = at(loader, index)->length;
  if (length >= capacity) {
    length = capacity - 1;
    /* Cut on a UTF-8 boundary. */
    while (length > 0 && ((unsigned char)text[length] & 0xc0) == 0x80) {
      length--;
    }
  }
  memcpy(out, text, length);
  out[length] = '\0';
  return 1;
}

/* A list member: its first element and count, or none. */
static int list(Loader *loader, int object, const char *key, int maximum, int *first,
                int *count, const char *what) {
  int index = member(loader, object, key);
  *first = -1;
  *count = 0;
  if (index < 0) {
    return 1;
  }
  const JsonValue *value = at(loader, index);
  if (value->type != JSON_ARRAY) {
    return fail_field(loader, "%s.%s is not a list", what, key);
  }
  if (value->count > maximum) {
    return fail_field(loader, "%s.%s has too many entries", what, key);
  }
  *first = value->first;
  *count = value->count;
  return 1;
}

static int numbers(Loader *loader, int object, const char *key, int expected,
                   float *out, const char *what) {
  int index = member(loader, object, key);
  if (index < 0) {
    return 1;
  }
  const JsonValue *value = at(loader, index);
  if (value->type != JSON_ARRAY || value->count != expected) {
    return diagnostic(loader, "%s.%s needs %d numbers", what, key, expected, 0, 0);
  }
  int item = value->first;
  for (int position = 0; position < expected;
       position++, item = at(loader, item)->next) {
    if (at(loader, item)->type != JSON_NUMBER ||
        !(fabs(at(loader, item)->number) <= 1e30)) {
      return fail_field(loader, "%s.%s has a bad number", what, key);
    }
    out[position] = (float)at(loader, item)->number;
  }
  return 1;
}

/* --- Data URIs ---------------------------------------------------------------- */

static int base64_value(char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + 26;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + 52;
  }
  if (c == '+') {
    return 62;
  }
  if (c == '/') {
    return 63;
  }
  return -1;
}

/* Decodes `data:<mime>;base64,<payload>`; writes the MIME type. */
static int data_uri(Loader *loader, const char *uri, size_t length, unsigned char **out,
                    size_t *out_length, char *mime, size_t mime_capacity) {
  if (length < 5 || memcmp(uri, "data:", 5) != 0) {
    return fail(loader, "external files are not opened; embed buffers and images");
  }
  const char *comma = strchr(uri, ',');
  if (!comma) {
    return fail(loader, "data URI has no payload");
  }
  size_t header = (size_t)(comma - uri);
  if (header < 12 || memcmp(comma - 7, ";base64", 7) != 0) {
    return fail(loader, "data URI is not base64");
  }
  size_t mime_length = header - 5 - 7;
  if (mime && mime_capacity) {
    if (mime_length >= mime_capacity) {
      return fail(loader, "data URI type is too long");
    }
    memcpy(mime, uri + 5, mime_length);
    mime[mime_length] = '\0';
  }
  const char *payload = comma + 1;
  size_t payload_length = length - header - 1;
  if (payload_length % 4 != 0 || payload_length / 4 * 3 > ZX_GLTF_BYTES_MAX) {
    return fail(loader, "data URI payload has a bad length");
  }
  unsigned char *bytes = own(loader, payload_length / 4 * 3 + 1, 1);
  if (!bytes) {
    return 0;
  }
  size_t written = 0;
  for (size_t position = 0; position < payload_length; position += 4) {
    int values[4];
    int padding = 0;
    for (int part = 0; part < 4; part++) {
      char c = payload[position + part];
      if (c == '=' && position + 4 == payload_length && part >= 2) {
        values[part] = 0;
        padding++;
        continue;
      }
      if (padding) {
        return fail(loader, "data URI payload has bad padding");
      }
      values[part] = base64_value(c);
      if (values[part] < 0) {
        return fail(loader, "data URI payload is not base64");
      }
    }
    unsigned long triple = (unsigned long)values[0] << 18 |
                           (unsigned long)values[1] << 12 |
                           (unsigned long)values[2] << 6 | (unsigned long)values[3];
    bytes[written++] = (unsigned char)(triple >> 16);
    if (padding < 2) {
      bytes[written++] = (unsigned char)(triple >> 8);
    }
    if (padding < 1) {
      bytes[written++] = (unsigned char)triple;
    }
  }
  *out = bytes;
  *out_length = written;
  return 1;
}

/* --- Tables ------------------------------------------------------------------- */

static int table(Loader *loader, const char *key, int *first, int *count) {
  return list(loader, loader->root, key, ZX_GLTF_TABLE_MAX, first, count, "model");
}

static int read_buffers(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "buffers", &item, &model->buffer_count)) {
    return 0;
  }
  model->buffers = own(loader, (size_t)model->buffer_count, sizeof *model->buffers);
  if (!model->buffers) {
    return 0;
  }
  for (int index = 0; index < model->buffer_count;
       index++, item = at(loader, item)->next) {
    size_t length;
    if (!size_member(loader, item, "byteLength", 0, 1, &length, "buffer")) {
      return 0;
    }
    int uri = member(loader, item, "uri");
    ZxGltfBuffer *buffer = &model->buffers[index];
    if (uri < 0) {
      if (index != 0 || !loader->has_bin || length > loader->bin_length) {
        return fail_index(loader, "buffer %d has no data", index);
      }
      buffer->data = loader->bin;
      buffer->length = length;
      continue;
    }
    const char *text = json_text(&loader->json, uri);
    if (!text) {
      return fail_index(loader, "buffer %d uri is not a string", index);
    }
    unsigned char *bytes;
    size_t decoded;
    if (!data_uri(loader, text, at(loader, uri)->length, &bytes, &decoded, NULL, 0)) {
      return 0;
    }
    if (length > decoded) {
      return fail_index(loader, "buffer %d is shorter than its byteLength", index);
    }
    buffer->data = bytes;
    buffer->length = length;
  }
  return 1;
}

static int read_views(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "bufferViews", &item, &model->view_count)) {
    return 0;
  }
  model->views = own(loader, (size_t)model->view_count, sizeof *model->views);
  if (!model->views) {
    return 0;
  }
  for (int index = 0; index < model->view_count;
       index++, item = at(loader, item)->next) {
    ZxGltfView *view = &model->views[index];
    if (!index_of(loader, item, "buffer", model->buffer_count, 1, &view->buffer,
                  "bufferView") ||
        !size_member(loader, item, "byteOffset", 0, 0, &view->offset, "bufferView") ||
        !size_member(loader, item, "byteLength", 0, 1, &view->length, "bufferView") ||
        !size_member(loader, item, "byteStride", 0, 0, &view->stride, "bufferView")) {
      return 0;
    }
    if (view->length == 0 || view->offset > model->buffers[view->buffer].length ||
        view->length > model->buffers[view->buffer].length - view->offset) {
      return fail_index(loader, "bufferView %d is outside its buffer", index);
    }
    if (view->stride && (view->stride < 4 || view->stride > 252 || view->stride % 4)) {
      return fail_index(loader, "bufferView %d has a bad byteStride", index);
    }
  }
  return 1;
}

static int component_size(int component) {
  switch (component) {
  case ZX_GLTF_BYTE:
  case ZX_GLTF_UNSIGNED_BYTE:
    return 1;
  case ZX_GLTF_SHORT:
  case ZX_GLTF_UNSIGNED_SHORT:
    return 2;
  case ZX_GLTF_UNSIGNED_INT:
  case ZX_GLTF_FLOAT:
    return 4;
  default:
    return 0;
  }
}

static int type_width(const char *type) {
  static const char *const names[] = {"SCALAR", "VEC2", "VEC3", "VEC4",
                                      "MAT2",   "MAT3", "MAT4"};
  static const int widths[] = {1, 2, 3, 4, 4, 9, 16};
  for (int index = 0; index < 7; index++) {
    if (type && strcmp(type, names[index]) == 0) {
      return widths[index];
    }
  }
  return 0;
}

static int read_accessors(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "accessors", &item, &model->accessor_count)) {
    return 0;
  }
  model->accessors =
      own(loader, (size_t)model->accessor_count, sizeof *model->accessors);
  if (!model->accessors) {
    return 0;
  }
  for (int index = 0; index < model->accessor_count;
       index++, item = at(loader, item)->next) {
    ZxGltfAccessor *accessor = &model->accessors[index];
    double component;
    size_t count;
    if (!index_of(loader, item, "bufferView", model->view_count, 0, &accessor->view,
                  "accessor") ||
        !size_member(loader, item, "byteOffset", 0, 0, &accessor->offset, "accessor") ||
        !whole(loader, member(loader, item, "componentType"), 5120, 5126, 0, &component,
               "accessor") ||
        !size_member(loader, item, "count", 0, 1, &count, "accessor") ||
        !boolean(loader, member(loader, item, "normalized"), 0, &accessor->normalized,
                 "accessor")) {
      return 0;
    }
    if (member(loader, item, "componentType") < 0) {
      return fail_index(loader, "accessor %d has no componentType", index);
    }
    if (member(loader, item, "sparse") >= 0) {
      return fail_index(loader, "accessor %d is sparse, which is not supported", index);
    }
    accessor->component = (ZxGltfComponent)component;
    accessor->width =
        type_width(json_text(&loader->json, member(loader, item, "type")));
    accessor->count = count;
    int size = component_size(accessor->component);
    if (!size || !accessor->width || count == 0) {
      return fail_index(loader, "accessor %d has a bad type", index);
    }
    if ((accessor->width == 4 || accessor->width == 9) && size < 4 &&
        strcmp(json_text(&loader->json, member(loader, item, "type")), "VEC4") != 0) {
      /* Padded small matrix columns are not supported. */
      return fail_index(
          loader, "accessor %d is a padded matrix, which is not supported", index);
    }
    if (accessor->normalized && (accessor->component == ZX_GLTF_FLOAT ||
                                 accessor->component == ZX_GLTF_UNSIGNED_INT)) {
      return fail_index(loader, "accessor %d cannot be normalized", index);
    }
    size_t element = (size_t)size * (size_t)accessor->width;
    if (accessor->view < 0) {
      accessor->stride = element;
      if (accessor->offset) {
        return fail_index(loader, "accessor %d has an offset without data", index);
      }
      continue;
    }
    const ZxGltfView *view = &model->views[accessor->view];
    accessor->stride = view->stride ? view->stride : element;
    if (accessor->stride < element || accessor->offset % (size_t)size ||
        accessor->stride % (size_t)size) {
      return fail_index(loader, "accessor %d is misaligned", index);
    }
    /* offset + stride * (count - 1) + element <= view length, without
       overflow. */
    if (accessor->offset > view->length || element > view->length - accessor->offset ||
        (count - 1) > (view->length - accessor->offset - element) / accessor->stride) {
      return fail_index(loader, "accessor %d reads outside its bufferView", index);
    }
  }
  return 1;
}

static const unsigned char *element(const ZxGltfModel *model,
                                    const ZxGltfAccessor *accessor, size_t index) {
  const ZxGltfView *view = &model->views[accessor->view];
  return model->buffers[view->buffer].data + view->offset + accessor->offset +
         index * accessor->stride;
}

static uint32_t little(const unsigned char *bytes, int size) {
  uint32_t value = 0;
  for (int at_byte = size - 1; at_byte >= 0; at_byte--) {
    value = value << 8 | bytes[at_byte];
  }
  return value;
}

int zx_gltf_read_float(const ZxGltfModel *model, int index, size_t item, float *out,
                       int capacity) {
  if (!model || index < 0 || index >= model->accessor_count) {
    return 0;
  }
  const ZxGltfAccessor *accessor = &model->accessors[index];
  if (item >= accessor->count || capacity < accessor->width) {
    return 0;
  }
  if (accessor->view < 0) {
    for (int part = 0; part < accessor->width; part++) {
      out[part] = 0;
    }
    return 1;
  }
  int size = component_size(accessor->component);
  const unsigned char *bytes = element(model, accessor, item);
  for (int part = 0; part < accessor->width; part++) {
    uint32_t raw = little(bytes + part * size, size);
    float value;
    switch (accessor->component) {
    case ZX_GLTF_FLOAT:
      memcpy(&value, &raw, sizeof value);
      break;
    case ZX_GLTF_BYTE:
      value = (float)(int8_t)raw;
      if (accessor->normalized) {
        value = value < -127.0f ? -1.0f : value / 127.0f;
      }
      break;
    case ZX_GLTF_SHORT:
      value = (float)(int16_t)raw;
      if (accessor->normalized) {
        value = value < -32767.0f ? -1.0f : value / 32767.0f;
      }
      break;
    case ZX_GLTF_UNSIGNED_BYTE:
      value = accessor->normalized ? (float)raw / 255.0f : (float)raw;
      break;
    case ZX_GLTF_UNSIGNED_SHORT:
      value = accessor->normalized ? (float)raw / 65535.0f : (float)raw;
      break;
    default:
      value = (float)raw;
      break;
    }
    out[part] = value;
  }
  return 1;
}

int zx_gltf_read_uint(const ZxGltfModel *model, int index, size_t item, uint32_t *out,
                      int capacity) {
  if (!model || index < 0 || index >= model->accessor_count) {
    return 0;
  }
  const ZxGltfAccessor *accessor = &model->accessors[index];
  if (item >= accessor->count || capacity < accessor->width ||
      accessor->component == ZX_GLTF_FLOAT || accessor->component == ZX_GLTF_BYTE ||
      accessor->component == ZX_GLTF_SHORT) {
    return 0;
  }
  if (accessor->view < 0) {
    for (int part = 0; part < accessor->width; part++) {
      out[part] = 0;
    }
    return 1;
  }
  int size = component_size(accessor->component);
  const unsigned char *bytes = element(model, accessor, item);
  for (int part = 0; part < accessor->width; part++) {
    out[part] = little(bytes + part * size, size);
  }
  return 1;
}

static int read_images(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "images", &item, &model->image_count)) {
    return 0;
  }
  model->images = own(loader, (size_t)model->image_count, sizeof *model->images);
  if (!model->images) {
    return 0;
  }
  for (int index = 0; index < model->image_count;
       index++, item = at(loader, item)->next) {
    ZxGltfImage *image = &model->images[index];
    int uri = member(loader, item, "uri");
    int view;
    if (!index_of(loader, item, "bufferView", model->view_count, 0, &view, "image")) {
      return 0;
    }
    if ((uri < 0) == (view < 0)) {
      return fail_index(loader, "image %d needs exactly one of uri or bufferView",
                        index);
    }
    if (view >= 0) {
      const ZxGltfView *source = &model->views[view];
      image->data = model->buffers[source->buffer].data + source->offset;
      image->length = source->length;
      if (!name(loader, item, "mimeType", image->mime, sizeof image->mime)) {
        return 0;
      }
    } else {
      const char *text = json_text(&loader->json, uri);
      unsigned char *bytes;
      if (!text || !data_uri(loader, text, at(loader, uri)->length, &bytes,
                             &image->length, image->mime, sizeof image->mime)) {
        return text ? 0 : fail_index(loader, "image %d uri is not a string", index);
      }
      image->data = bytes;
    }
    if (strcmp(image->mime, "image/png") != 0 &&
        strcmp(image->mime, "image/jpeg") != 0 &&
        strcmp(image->mime, "image/webp") != 0) {
      return fail_index(loader, "image %d is not PNG, JPEG or WebP", index);
    }
  }
  return 1;
}

static int read_samplers(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "samplers", &item, &model->sampler_count)) {
    return 0;
  }
  model->samplers = own(loader, (size_t)model->sampler_count, sizeof *model->samplers);
  if (!model->samplers) {
    return 0;
  }
  for (int index = 0; index < model->sampler_count;
       index++, item = at(loader, item)->next) {
    ZxGltfSampler *sampler = &model->samplers[index];
    double mag, min, s, t;
    if (!whole(loader, member(loader, item, "magFilter"), 9728, 9729, 9729, &mag,
               "sampler") ||
        !whole(loader, member(loader, item, "minFilter"), 9728, 9987, 9987, &min,
               "sampler") ||
        !whole(loader, member(loader, item, "wrapS"), 10497, 33648, 10497, &s,
               "sampler") ||
        !whole(loader, member(loader, item, "wrapT"), 10497, 33648, 10497, &t,
               "sampler")) {
      return 0;
    }
    sampler->mag_filter = (int)mag;
    sampler->min_filter = (int)min;
    sampler->wrap_s = (int)s;
    sampler->wrap_t = (int)t;
  }
  return 1;
}

static int read_textures(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "textures", &item, &model->texture_count)) {
    return 0;
  }
  model->textures = own(loader, (size_t)model->texture_count, sizeof *model->textures);
  if (!model->textures) {
    return 0;
  }
  for (int index = 0; index < model->texture_count;
       index++, item = at(loader, item)->next) {
    ZxGltfTexture *texture = &model->textures[index];
    if (!index_of(loader, item, "source", model->image_count, 0, &texture->image,
                  "texture") ||
        !index_of(loader, item, "sampler", model->sampler_count, 0, &texture->sampler,
                  "texture")) {
      return 0;
    }
    int extensions = member(loader, item, "extensions");
    int webp = extensions < 0 ? -1 : member(loader, extensions, "EXT_texture_webp");
    if (webp >= 0) {
      if (!index_of(loader, webp, "source", model->image_count, 1, &texture->image,
                    "EXT_texture_webp")) {
        return 0;
      }
      if (strcmp(model->images[texture->image].mime, "image/webp")) {
        return fail_index(loader, "texture %d needs a WebP image", index);
      }
    } else if (texture->image >= 0 &&
               !strcmp(model->images[texture->image].mime, "image/webp")) {
      return fail_index(loader, "texture %d needs EXT_texture_webp", index);
    }
  }
  return 1;
}

static int read_materials(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "materials", &item, &model->material_count)) {
    return 0;
  }
  model->materials =
      own(loader, (size_t)model->material_count, sizeof *model->materials);
  if (!model->materials) {
    return 0;
  }
  for (int index = 0; index < model->material_count;
       index++, item = at(loader, item)->next) {
    ZxGltfMaterial *material = &model->materials[index];
    material->base_color[0] = material->base_color[1] = material->base_color[2] =
        material->base_color[3] = 1;
    material->base_texture = -1;
    int pbr = member(loader, item, "pbrMetallicRoughness");
    if (!name(loader, item, "name", material->name, sizeof material->name)) {
      return 0;
    }
    if (pbr >= 0) {
      if (at(loader, pbr)->type != JSON_OBJECT ||
          !numbers(loader, pbr, "baseColorFactor", 4, material->base_color,
                   "material")) {
        return at(loader, pbr)->type == JSON_OBJECT
                   ? 0
                   : fail_index(loader, "material %d has a bad pbr", index);
      }
      for (int part = 0; part < 4; part++) {
        if (material->base_color[part] < 0 || material->base_color[part] > 1) {
          return fail_index(loader, "material %d base colour is outside 0..1", index);
        }
      }
      int texture = member(loader, pbr, "baseColorTexture");
      if (texture >= 0) {
        double coordinate;
        if (at(loader, texture)->type != JSON_OBJECT ||
            !index_of(loader, texture, "index", model->texture_count, 1,
                      &material->base_texture, "material") ||
            !whole(loader, member(loader, texture, "texCoord"), 0, 1, 0, &coordinate,
                   "material")) {
          return at(loader, texture)->type == JSON_OBJECT
                     ? 0
                     : fail_index(loader, "material %d texture", index);
        }
        material->base_texcoord = (int)coordinate;
      }
    }
    const char *alpha = json_text(&loader->json, member(loader, item, "alphaMode"));
    if (member(loader, item, "alphaMode") >= 0 && !alpha) {
      return fail_index(loader, "material %d alphaMode is not a string", index);
    }
    if (!alpha || strcmp(alpha, "OPAQUE") == 0) {
      material->alpha_mode = ZX_GLTF_ALPHA_OPAQUE;
    } else if (strcmp(alpha, "MASK") == 0) {
      material->alpha_mode = ZX_GLTF_ALPHA_MASK;
    } else if (strcmp(alpha, "BLEND") == 0) {
      material->alpha_mode = ZX_GLTF_ALPHA_BLEND;
    } else {
      return fail_index(loader, "material %d has an unknown alphaMode", index);
    }
    double cutoff;
    if (!real(loader, member(loader, item, "alphaCutoff"), 0.5, &cutoff, "material") ||
        !boolean(loader, member(loader, item, "doubleSided"), 0,
                 &material->double_sided, "material")) {
      return 0;
    }
    if (cutoff < 0 || cutoff > 1) {
      return fail_index(loader, "material %d alphaCutoff is outside 0..1", index);
    }
    material->alpha_cutoff = (float)cutoff;
    int extensions = member(loader, item, "extensions");
    material->unlit =
        extensions >= 0 && member(loader, extensions, "KHR_materials_unlit") >= 0;
  }
  return 1;
}

/* --- Meshes ------------------------------------------------------------------- */

static int attribute_index(const char *key) {
  static const char *const names[] = {"POSITION",   "NORMAL",  "TANGENT",  "TEXCOORD_0",
                                      "TEXCOORD_1", "COLOR_0", "JOINTS_0", "WEIGHTS_0"};
  for (int index = 0; index < ZX_GLTF_ATTRIBUTE_COUNT; index++) {
    if (strcmp(key, names[index]) == 0) {
      return index;
    }
  }
  return -1;
}

/* Whether an accessor's type suits the attribute. */
static int attribute_fits(const ZxGltfAccessor *accessor, int attribute, int target) {
  ZxGltfComponent c = accessor->component;
  int w = accessor->width;
  int normalized_small = accessor->normalized &&
                         (c == ZX_GLTF_UNSIGNED_BYTE || c == ZX_GLTF_UNSIGNED_SHORT);
  if (target) {
    return c == ZX_GLTF_FLOAT && w == (attribute == ZX_GLTF_ATTRIBUTE_TANGENT ? 3 : 3);
  }
  switch (attribute) {
  case ZX_GLTF_ATTRIBUTE_POSITION:
  case ZX_GLTF_ATTRIBUTE_NORMAL:
    return c == ZX_GLTF_FLOAT && w == 3;
  case ZX_GLTF_ATTRIBUTE_TANGENT:
    return c == ZX_GLTF_FLOAT && w == 4;
  case ZX_GLTF_ATTRIBUTE_TEXCOORD_0:
  case ZX_GLTF_ATTRIBUTE_TEXCOORD_1:
    return w == 2 && (c == ZX_GLTF_FLOAT || normalized_small);
  case ZX_GLTF_ATTRIBUTE_COLOR_0:
    return (w == 3 || w == 4) && (c == ZX_GLTF_FLOAT || normalized_small);
  case ZX_GLTF_ATTRIBUTE_JOINTS_0:
    return w == 4 && !accessor->normalized &&
           (c == ZX_GLTF_UNSIGNED_BYTE || c == ZX_GLTF_UNSIGNED_SHORT);
  case ZX_GLTF_ATTRIBUTE_WEIGHTS_0:
    return w == 4 && (c == ZX_GLTF_FLOAT || normalized_small);
  default:
    return 0;
  }
}

static int read_attributes(Loader *loader, int object, int *attributes, int target,
                           size_t *count, const char *what) {
  for (int index = 0; index < ZX_GLTF_ATTRIBUTE_COUNT; index++) {
    attributes[index] = -1;
  }
  if (object < 0 || at(loader, object)->type != JSON_OBJECT) {
    return fail_field(loader, "%s attributes are not an object", what, NULL);
  }
  for (int item = at(loader, object)->first; item >= 0; item = at(loader, item)->next) {
    const char *key = loader->json.pool + at(loader, item)->key;
    double accessor;
    if (!whole(loader, item, 0, loader->model->accessor_count - 1, 0, &accessor,
               what)) {
      return 0;
    }
    int attribute = attribute_index(key);
    if (attribute < 0) {
      /* Other attribute sets (TEXCOORD_2, JOINTS_1, ...) are left unread. */
      continue;
    }
    const ZxGltfAccessor *data = &loader->model->accessors[(int)accessor];
    if (!attribute_fits(data, attribute, target)) {
      return fail_field(loader, "%s %s has the wrong type", what, key);
    }
    if (*count == 0) {
      *count = data->count;
    } else if (data->count != *count) {
      return fail_field(loader, "%s attributes have different counts", what, NULL);
    }
    attributes[attribute] = (int)accessor;
  }
  return 1;
}

static int read_meshes(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "meshes", &item, &model->mesh_count)) {
    return 0;
  }
  model->meshes = own(loader, (size_t)model->mesh_count, sizeof *model->meshes);
  if (!model->meshes) {
    return 0;
  }
  /* Count primitives, targets and weights first. */
  int primitives = 0, targets = 0, weights = 0;
  for (int mesh = item; mesh >= 0; mesh = at(loader, mesh)->next) {
    int first, count, target_first, target_count;
    if (!list(loader, mesh, "primitives", ZX_GLTF_TABLE_MAX, &first, &count, "mesh")) {
      return 0;
    }
    if (count == 0) {
      return fail(loader, "a mesh has no primitives");
    }
    primitives += count;
    for (int primitive = first; primitive >= 0;
         primitive = at(loader, primitive)->next) {
      if (!list(loader, primitive, "targets", ZX_GLTF_TARGET_MAX, &target_first,
                &target_count, "primitive")) {
        return 0;
      }
      targets += target_count;
      if (targets > ZX_GLTF_TABLE_MAX * 4) {
        return fail(loader, "model has too many morph targets");
      }
      if (primitive == first) {
        weights += target_count;
      }
    }
    if (primitives > ZX_GLTF_TABLE_MAX) {
      return fail(loader, "model has too many primitives");
    }
  }
  model->primitives = own(loader, (size_t)primitives, sizeof *model->primitives);
  model->targets = own(loader, (size_t)targets, sizeof *model->targets);
  model->weights = own(loader, (size_t)weights, sizeof *model->weights);
  if (!model->primitives || !model->targets || !model->weights) {
    return 0;
  }
  for (int index = 0; index < model->mesh_count;
       index++, item = at(loader, item)->next) {
    ZxGltfMesh *mesh = &model->meshes[index];
    int first, count;
    if (!name(loader, item, "name", mesh->name, sizeof mesh->name) ||
        !list(loader, item, "primitives", ZX_GLTF_TABLE_MAX, &first, &count, "mesh")) {
      return 0;
    }
    mesh->primitive_first = model->primitive_count;
    mesh->primitive_count = count;
    mesh->weight_first = model->weight_count;
    int mesh_targets = -1;
    for (int primitive = first; primitive >= 0;
         primitive = at(loader, primitive)->next) {
      ZxGltfPrimitive *out = &model->primitives[model->primitive_count++];
      size_t vertices = 0;
      double mode;
      if (at(loader, primitive)->type != JSON_OBJECT ||
          !read_attributes(loader, member(loader, primitive, "attributes"),
                           out->attributes, 0, &vertices, "primitive") ||
          !index_of(loader, primitive, "indices", model->accessor_count, 0,
                    &out->indices, "primitive") ||
          !index_of(loader, primitive, "material", model->material_count, 0,
                    &out->material, "primitive") ||
          !whole(loader, member(loader, primitive, "mode"), 0, 6, 4, &mode,
                 "primitive")) {
        return loader->failed
                   ? 0
                   : fail_index(loader, "mesh %d has a bad primitive", index);
      }
      if (mode != 4) {
        return fail_index(loader, "mesh %d has a primitive that is not triangles",
                          index);
      }
      if (out->attributes[ZX_GLTF_ATTRIBUTE_POSITION] < 0) {
        return fail_index(loader, "mesh %d has a primitive without POSITION", index);
      }
      if ((out->attributes[ZX_GLTF_ATTRIBUTE_JOINTS_0] < 0) !=
          (out->attributes[ZX_GLTF_ATTRIBUTE_WEIGHTS_0] < 0)) {
        return fail_index(
            loader, "mesh %d has JOINTS_0 without WEIGHTS_0 or the reverse", index);
      }
      if (out->indices >= 0) {
        const ZxGltfAccessor *indices = &model->accessors[out->indices];
        if (indices->width != 1 || indices->normalized ||
            (indices->component != ZX_GLTF_UNSIGNED_BYTE &&
             indices->component != ZX_GLTF_UNSIGNED_SHORT &&
             indices->component != ZX_GLTF_UNSIGNED_INT) ||
            indices->count % 3 != 0) {
          return fail_index(loader, "mesh %d has bad indices", index);
        }
        for (size_t position = 0; position < indices->count; position++) {
          uint32_t value;
          zx_gltf_read_uint(model, out->indices, position, &value, 1);
          if (value >= vertices) {
            return fail_index(loader, "mesh %d has an index past its vertices", index);
          }
        }
      } else if (vertices % 3 != 0) {
        return fail_index(loader, "mesh %d has an incomplete triangle", index);
      }
      int target_first, target_count;
      if (!list(loader, primitive, "targets", ZX_GLTF_TARGET_MAX, &target_first,
                &target_count, "primitive")) {
        return 0;
      }
      if (mesh_targets >= 0 && target_count != mesh_targets) {
        return fail_index(loader, "mesh %d primitives have different morph targets",
                          index);
      }
      mesh_targets = target_count;
      out->target_first = model->target_count;
      out->target_count = target_count;
      for (int target = target_first; target >= 0; target = at(loader, target)->next) {
        size_t target_vertices = 0;
        ZxGltfTarget *morph = &model->targets[model->target_count++];
        if (!read_attributes(loader, target, morph->attributes, 1, &target_vertices,
                             "morph target")) {
          return 0;
        }
        if (target_vertices && target_vertices != vertices) {
          return fail_index(loader, "mesh %d has a morph target of another size",
                            index);
        }
      }
    }
    int weight_list = member(loader, item, "weights");
    if (weight_list >= 0) {
      if (at(loader, weight_list)->type != JSON_ARRAY ||
          at(loader, weight_list)->count != mesh_targets) {
        return fail_index(loader, "mesh %d weights do not match its targets", index);
      }
      if (mesh_targets > 0 && !numbers(loader, item, "weights", mesh_targets,
                                       model->weights + model->weight_count, "mesh")) {
        return 0;
      }
    }
    model->weight_count += mesh_targets;
  }
  return 1;
}

/* --- Nodes, skins and scenes --------------------------------------------------- */

static int read_nodes(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "nodes", &item, &model->node_count)) {
    return 0;
  }
  model->nodes = own(loader, (size_t)model->node_count, sizeof *model->nodes);
  model->children = own(loader, (size_t)model->node_count, sizeof *model->children);
  if (!model->nodes || !model->children) {
    return 0;
  }
  for (int index = 0; index < model->node_count; index++) {
    model->nodes[index].parent = -1;
  }
  for (int index = 0; index < model->node_count;
       index++, item = at(loader, item)->next) {
    ZxGltfNode *node = &model->nodes[index];
    if (at(loader, item)->type != JSON_OBJECT) {
      return fail_index(loader, "node %d is not an object", index);
    }
    node->rotation[3] = 1;
    node->scale[0] = node->scale[1] = node->scale[2] = 1;
    if (!name(loader, item, "name", node->name, sizeof node->name) ||
        !index_of(loader, item, "mesh", model->mesh_count, 0, &node->mesh, "node") ||
        !index_of(loader, item, "skin", ZX_GLTF_TABLE_MAX, 0, &node->skin, "node") ||
        !numbers(loader, item, "translation", 3, node->translation, "node") ||
        !numbers(loader, item, "rotation", 4, node->rotation, "node") ||
        !numbers(loader, item, "scale", 3, node->scale, "node") ||
        !numbers(loader, item, "matrix", 16, node->matrix, "node")) {
      return 0;
    }
    node->has_matrix = member(loader, item, "matrix") >= 0;
    if (node->has_matrix &&
        (member(loader, item, "translation") >= 0 ||
         member(loader, item, "rotation") >= 0 || member(loader, item, "scale") >= 0)) {
      return fail_index(loader,
                        "node %d has both a matrix and translation, rotation or scale",
                        index);
    }
    if (node->skin >= 0 && node->mesh < 0) {
      return fail_index(loader, "node %d has a skin without a mesh", index);
    }
    int first, count;
    if (!list(loader, item, "children", ZX_GLTF_TABLE_MAX, &first, &count, "node")) {
      return 0;
    }
    node->child_first = model->child_count;
    node->child_count = count;
    for (int child = first; child >= 0; child = at(loader, child)->next) {
      double value;
      if (!whole(loader, child, 0, model->node_count - 1, 0, &value, "node child")) {
        return 0;
      }
      int target = (int)value;
      if (target == index || model->nodes[target].parent >= 0) {
        return fail_index(loader, "node %d is a child more than once or of itself",
                          target);
      }
      if (model->child_count >= model->node_count) {
        return fail(loader, "nodes have more children than nodes");
      }
      model->nodes[target].parent = index;
      model->children[model->child_count++] = target;
    }
  }
  /* Every node reaches a root within node_count steps, so there is no
     cycle. */
  for (int index = 0; index < model->node_count; index++) {
    int node = index;
    for (int step = 0; node >= 0; step++) {
      if (step > model->node_count) {
        return fail_index(loader, "node %d is in a cycle", index);
      }
      node = model->nodes[node].parent;
    }
  }
  return 1;
}

static int read_skins(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "skins", &item, &model->skin_count)) {
    return 0;
  }
  model->skins = own(loader, (size_t)model->skin_count, sizeof *model->skins);
  if (!model->skins) {
    return 0;
  }
  int total = 0;
  for (int skin = item; skin >= 0; skin = at(loader, skin)->next) {
    int first, count;
    if (!list(loader, skin, "joints", ZX_GLTF_JOINT_MAX, &first, &count, "skin")) {
      return 0;
    }
    total += count;
  }
  model->joints = own(loader, (size_t)total, sizeof *model->joints);
  if (!model->joints) {
    return 0;
  }
  for (int index = 0; index < model->skin_count;
       index++, item = at(loader, item)->next) {
    ZxGltfSkin *skin = &model->skins[index];
    int first, count;
    if (!list(loader, item, "joints", ZX_GLTF_JOINT_MAX, &first, &count, "skin") ||
        !index_of(loader, item, "inverseBindMatrices", model->accessor_count, 0,
                  &skin->inverse_bind, "skin") ||
        !index_of(loader, item, "skeleton", model->node_count, 0, &skin->skeleton,
                  "skin")) {
      return 0;
    }
    if (count == 0) {
      return fail_index(loader, "skin %d has no joints", index);
    }
    skin->joint_first = model->joint_count;
    skin->joint_count = count;
    for (int joint = first; joint >= 0; joint = at(loader, joint)->next) {
      double value;
      if (!whole(loader, joint, 0, model->node_count - 1, 0, &value, "skin joint")) {
        return 0;
      }
      model->joints[model->joint_count++] = (int)value;
    }
    if (skin->inverse_bind >= 0) {
      const ZxGltfAccessor *matrices = &model->accessors[skin->inverse_bind];
      if (matrices->width != 16 || matrices->component != ZX_GLTF_FLOAT ||
          matrices->count < (size_t)count) {
        return fail_index(
            loader, "skin %d inverse bind matrices are not MAT4 floats for every joint",
            index);
      }
    }
  }
  /* A node's skin must exist, and its mesh's joint indices must name
     joints of that skin. */
  for (int index = 0; index < model->node_count; index++) {
    const ZxGltfNode *node = &model->nodes[index];
    if (node->skin < 0) {
      continue;
    }
    if (node->skin >= model->skin_count) {
      return fail_index(loader, "node %d names a missing skin", index);
    }
    int joints = model->skins[node->skin].joint_count;
    const ZxGltfMesh *mesh = &model->meshes[node->mesh];
    for (int primitive = mesh->primitive_first;
         primitive < mesh->primitive_first + mesh->primitive_count; primitive++) {
      int accessor =
          model->primitives[primitive].attributes[ZX_GLTF_ATTRIBUTE_JOINTS_0];
      if (accessor < 0) {
        continue;
      }
      for (size_t vertex = 0; vertex < model->accessors[accessor].count; vertex++) {
        uint32_t values[4];
        zx_gltf_read_uint(model, accessor, vertex, values, 4);
        for (int part = 0; part < 4; part++) {
          if (values[part] >= (uint32_t)joints) {
            return diagnostic(loader, "node %d mesh names joint %u of a %d-joint skin",
                              NULL, NULL, index, values[part], joints);
          }
        }
      }
    }
  }
  return 1;
}

static int read_scenes(Loader *loader) {
  ZxGltfModel *model = loader->model;
  int item;
  if (!table(loader, "scenes", &item, &model->scene_count)) {
    return 0;
  }
  model->scenes = own(loader, (size_t)model->scene_count, sizeof *model->scenes);
  int total = 0;
  for (int scene = item; scene >= 0; scene = at(loader, scene)->next) {
    int first, count;
    if (!list(loader, scene, "nodes", ZX_GLTF_TABLE_MAX, &first, &count, "scene")) {
      return 0;
    }
    total += count;
  }
  model->scene_nodes = own(loader, (size_t)total, sizeof *model->scene_nodes);
  if (!model->scenes || !model->scene_nodes) {
    return 0;
  }
  for (int index = 0; index < model->scene_count;
       index++, item = at(loader, item)->next) {
    int first, count;
    if (!list(loader, item, "nodes", ZX_GLTF_TABLE_MAX, &first, &count, "scene")) {
      return 0;
    }
    model->scenes[index].node_first = model->scene_node_count;
    model->scenes[index].node_count = count;
    for (int node = first; node >= 0; node = at(loader, node)->next) {
      double value;
      if (!whole(loader, node, 0, model->node_count - 1, 0, &value, "scene node")) {
        return 0;
      }
      if (model->nodes[(int)value].parent >= 0) {
        return diagnostic(loader, "scene %d lists node %d, which is not a root", NULL,
                          NULL, index, (int)value, 0);
      }
      model->scene_nodes[model->scene_node_count++] = (int)value;
    }
  }
  return index_of(loader, loader->root, "scene", model->scene_count, 0, &model->scene,
                  "model");
}

/* --- VRM ------------------------------------------------------------------------- */

static const char *const bone_names[ZX_GLTF_BONE_COUNT] = {"hips",
                                                           "spine",
                                                           "chest",
                                                           "upperChest",
                                                           "neck",
                                                           "head",
                                                           "leftEye",
                                                           "rightEye",
                                                           "jaw",
                                                           "leftUpperLeg",
                                                           "leftLowerLeg",
                                                           "leftFoot",
                                                           "leftToes",
                                                           "rightUpperLeg",
                                                           "rightLowerLeg",
                                                           "rightFoot",
                                                           "rightToes",
                                                           "leftShoulder",
                                                           "leftUpperArm",
                                                           "leftLowerArm",
                                                           "leftHand",
                                                           "rightShoulder",
                                                           "rightUpperArm",
                                                           "rightLowerArm",
                                                           "rightHand",
                                                           "leftThumbMetacarpal",
                                                           "leftThumbProximal",
                                                           "leftThumbDistal",
                                                           "leftIndexProximal",
                                                           "leftIndexIntermediate",
                                                           "leftIndexDistal",
                                                           "leftMiddleProximal",
                                                           "leftMiddleIntermediate",
                                                           "leftMiddleDistal",
                                                           "leftRingProximal",
                                                           "leftRingIntermediate",
                                                           "leftRingDistal",
                                                           "leftLittleProximal",
                                                           "leftLittleIntermediate",
                                                           "leftLittleDistal",
                                                           "rightThumbMetacarpal",
                                                           "rightThumbProximal",
                                                           "rightThumbDistal",
                                                           "rightIndexProximal",
                                                           "rightIndexIntermediate",
                                                           "rightIndexDistal",
                                                           "rightMiddleProximal",
                                                           "rightMiddleIntermediate",
                                                           "rightMiddleDistal",
                                                           "rightRingProximal",
                                                           "rightRingIntermediate",
                                                           "rightRingDistal",
                                                           "rightLittleProximal",
                                                           "rightLittleIntermediate",
                                                           "rightLittleDistal"};

const char *zx_gltf_bone_name(ZxGltfBone bone) {
  return bone >= 0 && bone < ZX_GLTF_BONE_COUNT ? bone_names[bone] : "";
}

/* VRM 0.x names the thumb proximal, intermediate and distal; VRM 1.0 calls
   them metacarpal, proximal and distal. */
static int bone_index(const char *bone, int version_0) {
  if (version_0) {
    static const char *const thumbs[][2] = {
        {"leftThumbProximal", "leftThumbMetacarpal"},
        {"leftThumbIntermediate", "leftThumbProximal"},
        {"rightThumbProximal", "rightThumbMetacarpal"},
        {"rightThumbIntermediate", "rightThumbProximal"}};
    for (int index = 0; index < 4; index++) {
      if (strcmp(bone, thumbs[index][0]) == 0) {
        bone = thumbs[index][1];
        break;
      }
    }
  }
  for (int index = 0; index < ZX_GLTF_BONE_COUNT; index++) {
    if (strcmp(bone, bone_names[index]) == 0) {
      return index;
    }
  }
  return -1;
}

static int set_bone(Loader *loader, const char *bone, int node, int version_0) {
  int index = bone_index(bone, version_0);
  if (index < 0) {
    /* Bones this model knows that the figure does not use. */
    return 1;
  }
  if (node < 0 || node >= loader->model->node_count) {
    return fail_field(loader, "VRM bone %s names a missing node", bone, NULL);
  }
  loader->model->vrm.bones[index] = node;
  return 1;
}

static int morph_target_count(const ZxGltfModel *model, int mesh) {
  return model->primitives[model->meshes[mesh].primitive_first].target_count;
}

static int add_blink(Loader *loader, int mesh, double target, double weight) {
  ZxGltfModel *model = loader->model;
  if (mesh < 0 || mesh >= model->mesh_count || target < 0 || target != floor(target) ||
      target >= morph_target_count(model, mesh) || !(weight >= 0 && weight <= 1)) {
    return fail(loader, "VRM blink names a missing morph target");
  }
  if (model->morph_bind_count >= ZX_GLTF_TARGET_MAX) {
    return fail(loader, "VRM blink moves too many targets");
  }
  ZxGltfMorphBind *bind = &model->morph_binds[model->morph_bind_count++];
  bind->mesh = mesh;
  bind->target = (int)target;
  bind->weight = (float)weight;
  model->vrm.blink_count++;
  return 1;
}

static int read_vrm0(Loader *loader, int vrm) {
  ZxGltfModel *model = loader->model;
  model->vrm.version = ZX_GLTF_VRM_0;
  int humanoid = member(loader, vrm, "humanoid");
  int first, count;
  if (humanoid < 0 || !list(loader, humanoid, "humanBones", ZX_GLTF_BONE_COUNT * 2,
                            &first, &count, "VRM")) {
    return loader->failed ? 0 : fail(loader, "VRM has no humanoid");
  }
  for (int bone = first; bone >= 0; bone = at(loader, bone)->next) {
    const char *name_text = json_text(&loader->json, member(loader, bone, "bone"));
    double node;
    if (!name_text ||
        !whole(loader, member(loader, bone, "node"), 0, model->node_count - 1, -1,
               &node, "VRM bone") ||
        !set_bone(loader, name_text, (int)node, 1)) {
      return loader->failed ? 0 : fail(loader, "VRM bone has no name");
    }
  }
  int meta = member(loader, vrm, "meta");
  if (meta >= 0 &&
      (!name(loader, meta, "title", model->vrm.title, sizeof model->vrm.title) ||
       !name(loader, meta, "author", model->vrm.author, sizeof model->vrm.author) ||
       !name(loader, meta, "licenseName", model->vrm.license,
             sizeof model->vrm.license))) {
    return 0;
  }
  int master = member(loader, vrm, "blendShapeMaster");
  if (master < 0) {
    return 1;
  }
  if (!list(loader, master, "blendShapeGroups", 1024, &first, &count, "VRM")) {
    return 0;
  }
  for (int group = first; group >= 0; group = at(loader, group)->next) {
    const char *preset = json_text(&loader->json, member(loader, group, "presetName"));
    if (!preset || strcmp(preset, "blink") != 0) {
      continue;
    }
    int bind_first, bind_count;
    if (!list(loader, group, "binds", ZX_GLTF_TARGET_MAX, &bind_first, &bind_count,
              "VRM blink")) {
      return 0;
    }
    model->vrm.blink_first = model->morph_bind_count;
    for (int bind = bind_first; bind >= 0; bind = at(loader, bind)->next) {
      double mesh, target, weight;
      if (!whole(loader, member(loader, bind, "mesh"), 0, model->mesh_count - 1, -1,
                 &mesh, "VRM blink") ||
          !whole(loader, member(loader, bind, "index"), 0, ZX_GLTF_TARGET_MAX, -1,
                 &target, "VRM blink") ||
          !real(loader, member(loader, bind, "weight"), 100, &weight, "VRM blink") ||
          !add_blink(loader, (int)mesh, target, weight / 100.0)) {
        return 0;
      }
    }
    break;
  }
  return 1;
}

static int read_vrm1(Loader *loader, int vrm) {
  ZxGltfModel *model = loader->model;
  model->vrm.version = ZX_GLTF_VRM_1;
  int humanoid = member(loader, vrm, "humanoid");
  int bones = humanoid >= 0 ? member(loader, humanoid, "humanBones") : -1;
  if (bones < 0 || at(loader, bones)->type != JSON_OBJECT) {
    return fail(loader, "VRMC_vrm has no humanoid bones");
  }
  for (int bone = at(loader, bones)->first; bone >= 0; bone = at(loader, bone)->next) {
    double node;
    if (!whole(loader, member(loader, bone, "node"), 0, model->node_count - 1, -1,
               &node, "VRM bone") ||
        !set_bone(loader, loader->json.pool + at(loader, bone)->key, (int)node, 0)) {
      return 0;
    }
  }
  int meta = member(loader, vrm, "meta");
  if (meta >= 0) {
    if (!name(loader, meta, "name", model->vrm.title, sizeof model->vrm.title) ||
        !name(loader, meta, "licenseUrl", model->vrm.license,
              sizeof model->vrm.license)) {
      return 0;
    }
    int authors = member(loader, meta, "authors");
    if (authors >= 0 && at(loader, authors)->type == JSON_ARRAY &&
        at(loader, authors)->count > 0) {
      const char *author = json_text(&loader->json, at(loader, authors)->first);
      if (author) {
        Message message = {model->vrm.author, sizeof model->vrm.author};
        message_write(&message, author);
        message_finish(&message);
      }
    }
  }
  int expressions = member(loader, vrm, "expressions");
  int preset = expressions >= 0 ? member(loader, expressions, "preset") : -1;
  int blink = preset >= 0 ? member(loader, preset, "blink") : -1;
  if (blink < 0) {
    return 1;
  }
  int first, count;
  if (!list(loader, blink, "morphTargetBinds", ZX_GLTF_TARGET_MAX, &first, &count,
            "VRM blink")) {
    return 0;
  }
  model->vrm.blink_first = model->morph_bind_count;
  for (int bind = first; bind >= 0; bind = at(loader, bind)->next) {
    double node, target, weight;
    if (!whole(loader, member(loader, bind, "node"), 0, model->node_count - 1, -1,
               &node, "VRM blink") ||
        !whole(loader, member(loader, bind, "index"), 0, ZX_GLTF_TARGET_MAX, -1,
               &target, "VRM blink") ||
        !real(loader, member(loader, bind, "weight"), 1, &weight, "VRM blink")) {
      return 0;
    }
    if (node < 0 || model->nodes[(int)node].mesh < 0) {
      return fail(loader, "VRM blink names a node without a mesh");
    }
    if (!add_blink(loader, model->nodes[(int)node].mesh, target, weight)) {
      return 0;
    }
  }
  return 1;
}

static int read_vrm(Loader *loader) {
  ZxGltfModel *model = loader->model;
  for (int bone = 0; bone < ZX_GLTF_BONE_COUNT; bone++) {
    model->vrm.bones[bone] = -1;
  }
  model->morph_binds = own(loader, ZX_GLTF_TARGET_MAX, sizeof *model->morph_binds);
  if (!model->morph_binds) {
    return 0;
  }
  int extensions = member(loader, loader->root, "extensions");
  if (extensions < 0) {
    return 1;
  }
  int vrm1 = member(loader, extensions, "VRMC_vrm");
  if (vrm1 >= 0) {
    return read_vrm1(loader, vrm1);
  }
  int vrm0 = member(loader, extensions, "VRM");
  return vrm0 >= 0 ? read_vrm0(loader, vrm0) : 1;
}

/* --- Document ------------------------------------------------------------------- */

static int known_required(const char *extension) {
  return strcmp(extension, "KHR_materials_unlit") == 0 ||
         strcmp(extension, "EXT_texture_webp") == 0;
}

static int read_document(Loader *loader) {
  if (at(loader, loader->root)->type != JSON_OBJECT) {
    return fail(loader, "model is not a JSON object");
  }
  int asset = member(loader, loader->root, "asset");
  const char *version =
      asset >= 0 ? json_text(&loader->json, member(loader, asset, "version")) : NULL;
  if (!version || strncmp(version, "2.", 2) != 0) {
    return fail(loader, "model is not glTF 2");
  }
  int required = member(loader, loader->root, "extensionsRequired");
  if (required >= 0) {
    if (at(loader, required)->type != JSON_ARRAY) {
      return fail(loader, "extensionsRequired is not a list");
    }
    for (int item = at(loader, required)->first; item >= 0;
         item = at(loader, item)->next) {
      const char *extension = json_text(&loader->json, item);
      if (!extension || !known_required(extension)) {
        return fail_field(loader, "model requires the unsupported extension %s",
                          extension ? extension : "?", NULL);
      }
    }
  }
  return read_buffers(loader) && read_views(loader) && read_accessors(loader) &&
         read_images(loader) && read_samplers(loader) && read_textures(loader) &&
         read_materials(loader) && read_meshes(loader) && read_nodes(loader) &&
         read_skins(loader) && read_scenes(loader) && read_vrm(loader);
}

/* A .glb: the 12-byte header, a JSON chunk and an optional binary chunk;
   later unknown chunks are skipped. */
static int read_glb(Loader *loader, const unsigned char *bytes, size_t length,
                    const unsigned char **json, size_t *json_length) {
  if (length < 20 || little(bytes + 4, 4) != 2 || little(bytes + 8, 4) != length) {
    return fail(loader, "GLB header is not version 2 or its length is wrong");
  }
  size_t offset = 12;
  int chunk = 0;
  while (offset < length) {
    if (length - offset < 8) {
      return fail(loader, "GLB chunk header is cut short");
    }
    size_t chunk_length = little(bytes + offset, 4);
    uint32_t type = little(bytes + offset + 4, 4);
    offset += 8;
    if (chunk_length > length - offset) {
      return fail(loader, "GLB chunk runs past the file");
    }
    if (chunk == 0) {
      if (type != GLB_JSON) {
        return fail(loader, "GLB does not start with its JSON chunk");
      }
      *json = bytes + offset;
      *json_length = chunk_length;
    } else if (chunk == 1 && type == GLB_BIN) {
      loader->bin = bytes + offset;
      loader->bin_length = chunk_length;
      loader->has_bin = 1;
    } else if (type == GLB_JSON || type == GLB_BIN) {
      return fail(loader, "GLB has a repeated chunk");
    }
    offset += chunk_length;
    chunk++;
  }
  return chunk > 0 ? 1 : fail(loader, "GLB has no chunks");
}

ZxGltfModel *zx_gltf_load(const unsigned char *bytes, size_t length, char *error,
                          size_t error_size) {
  if (error && error_size) {
    error[0] = '\0';
  }
  Loader loader;
  memset(&loader, 0, sizeof loader);
  loader.error = error;
  loader.error_size = error_size;
  if (!bytes || length == 0 || length > ZX_GLTF_BYTES_MAX) {
    fail(&loader, "model is empty or too large");
    return NULL;
  }
  ZxGltfModel *model = calloc(1, sizeof *model);
  Owned *owned = calloc(1, sizeof *owned);
  if (!model || !owned) {
    free(model);
    free(owned);
    fail(&loader, "out of memory");
    return NULL;
  }
  model->storage = owned;
  loader.model = model;
  loader.owned = owned;
  const unsigned char *json = bytes;
  size_t json_length = length;
  if (length >= 4 && memcmp(bytes, "glTF", 4) == 0) {
    if (!read_glb(&loader, bytes, length, &json, &json_length)) {
      zx_gltf_free(model);
      return NULL;
    }
  }
  if (json_length > ZX_GLTF_JSON_MAX) {
    fail(&loader, "model JSON is too large");
    zx_gltf_free(model);
    return NULL;
  }
  if (!json_parse(&loader.json, (const char *)json, json_length, error, error_size)) {
    zx_gltf_free(model);
    return NULL;
  }
  loader.root = 0;
  int ok = read_document(&loader);
  json_free(&loader.json);
  if (!ok) {
    zx_gltf_free(model);
    return NULL;
  }
  return model;
}

void zx_gltf_free(ZxGltfModel *model) {
  if (!model) {
    return;
  }
  Owned *owned = model->storage;
  if (owned) {
    for (int index = 0; index < owned->count; index++) {
      free(owned->blocks[index]);
    }
    free(owned);
  }
  free(model);
}

int zx_gltf_find_node(const ZxGltfModel *model, const char *wanted) {
  for (int index = 0; model && wanted && index < model->node_count; index++) {
    if (strcmp(model->nodes[index].name, wanted) == 0) {
      return index;
    }
  }
  return -1;
}

void zx_gltf_local_matrix(const ZxGltfNode *node, float out[16]) {
  if (node->has_matrix) {
    memcpy(out, node->matrix, sizeof node->matrix);
    return;
  }
  float x = node->rotation[0], y = node->rotation[1], z = node->rotation[2],
        w = node->rotation[3];
  float sx = node->scale[0], sy = node->scale[1], sz = node->scale[2];
  out[0] = (1 - 2 * (y * y + z * z)) * sx;
  out[1] = (2 * (x * y + z * w)) * sx;
  out[2] = (2 * (x * z - y * w)) * sx;
  out[3] = 0;
  out[4] = (2 * (x * y - z * w)) * sy;
  out[5] = (1 - 2 * (x * x + z * z)) * sy;
  out[6] = (2 * (y * z + x * w)) * sy;
  out[7] = 0;
  out[8] = (2 * (x * z + y * w)) * sz;
  out[9] = (2 * (y * z - x * w)) * sz;
  out[10] = (1 - 2 * (x * x + y * y)) * sz;
  out[11] = 0;
  out[12] = node->translation[0];
  out[13] = node->translation[1];
  out[14] = node->translation[2];
  out[15] = 1;
}

static int multiply_matrices(float out[16], const float left[16],
                             const float right[16]) {
  for (int col = 0; col < 4; col++) {
    for (int row = 0; row < 4; row++) {
      double value = 0;
      for (int k = 0; k < 4; k++) {
        value += (double)left[k * 4 + row] * right[col * 4 + k];
      }
      /* Result must fit a finite glTF binary32 component. */
      if (!(fabs(value) <= 3.4028234663852886e38)) {
        return 0;
      }
      out[col * 4 + row] = (float)value;
    }
  }
  return 1;
}

static int posed_matrix(const ZxGltfNode *node, const float *rotation, float out[16]) {
  zx_gltf_local_matrix(node, out);
  if (!rotation) {
    return 1;
  }
  double length =
      hypot(hypot(rotation[0], rotation[1]), hypot(rotation[2], rotation[3]));
  if (!(length <= 1.7976931348623157e308)) {
    return 0;
  }
  if (!length) {
    return 1;
  }

  ZxGltfNode delta = {.scale = {1, 1, 1}};
  for (int i = 0; i < 4; i++) {
    delta.rotation[i] = (float)(rotation[i] / length);
  }
  float change[16], rest[16];
  zx_gltf_local_matrix(&delta, change);
  memcpy(rest, out, sizeof rest);
  /* Cancel the authored scale before applying the local-axis rotation, then
     restore it. For matrix-authored nodes obtain scale from the column lengths. */
  for (int axis = 0; axis < 3; axis++) {
    const float *column = rest + axis * 4;
    double scale = node->has_matrix ? hypot(hypot(column[0], column[1]), column[2])
                                    : node->scale[axis];
    if (!scale) {
      return 0;
    }
    for (int j = 0; j < 3; j++) {
      rest[axis * 4 + j] = (float)(rest[axis * 4 + j] / scale);
      change[axis * 4 + j] = (float)(change[axis * 4 + j] * scale);
    }
  }
  return multiply_matrices(out, rest, change);
}

static int resolve_world(const ZxGltfModel *model, int index,
                         const float (*rotations)[4], float (*world)[16],
                         unsigned char *ready) {
  if (ready[index]) {
    return 1;
  }
  const ZxGltfNode *node = &model->nodes[index];
  float local[16];
  if (!posed_matrix(node, rotations ? rotations[index] : NULL, local)) {
    return 0;
  }
  if (node->parent < 0) {
    memcpy(world[index], local, sizeof local);
  } else if (!resolve_world(model, node->parent, rotations, world, ready) ||
             !multiply_matrices(world[index], world[node->parent], local)) {
    return 0;
  }
  ready[index] = 1;
  return 1;
}

int zx_gltf_world_matrices(const ZxGltfModel *model, const float (*rotations)[4],
                           float (*world)[16]) {
  if (!model || (model->node_count && !world)) {
    return 0;
  }
  unsigned char *ready = calloc((size_t)model->node_count + 1, 1);
  if (!ready) {
    return 0;
  }
  int ok = 1;
  for (int index = 0; index < model->node_count; index++) {
    if (!resolve_world(model, index, rotations, world, ready)) {
      ok = 0;
      break;
    }
  }
  free(ready);
  return ok;
}

int zx_gltf_skin_matrices(const ZxGltfModel *model, int skin_index,
                          const float (*world)[16], float (*palette)[16]) {
  if (!model || skin_index < 0 || skin_index >= model->skin_count || !world ||
      !palette) {
    return 0;
  }
  const ZxGltfSkin *skin = &model->skins[skin_index];
  for (int index = 0; index < skin->joint_count; index++) {
    int joint = model->joints[skin->joint_first + index];
    if (skin->inverse_bind < 0) {
      memcpy(palette[index], world[joint], sizeof palette[index]);
    } else {
      float bind[16];
      if (!zx_gltf_read_float(model, skin->inverse_bind, (size_t)index, bind, 16) ||
          !multiply_matrices(palette[index], world[joint], bind)) {
        return 0;
      }
    }
  }
  return 1;
}
