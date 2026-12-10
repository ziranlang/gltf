#include "fixtures.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned char *bytes;
  size_t length;
  size_t capacity;
} Bytes;

static void put(Bytes *out, const void *data, size_t length) {
  if (out->length + length > out->capacity) {
    size_t capacity = out->capacity ? out->capacity * 2 : 1024;
    while (capacity < out->length + length) {
      capacity *= 2;
    }
    out->bytes = realloc(out->bytes, capacity);
    if (!out->bytes) {
      abort();
    }
    out->capacity = capacity;
  }
  memcpy(out->bytes + out->length, data, length);
  out->length += length;
}

static void put_u32(Bytes *out, unsigned value) {
  unsigned char bytes[4] = {(unsigned char)value, (unsigned char)(value >> 8),
                            (unsigned char)(value >> 16), (unsigned char)(value >> 24)};
  put(out, bytes, 4);
}

static void put_float(Bytes *out, float value) {
  unsigned bits;
  memcpy(&bits, &value, 4);
  put_u32(out, bits);
}

static void put_u16(Bytes *out, unsigned value) {
  unsigned char bytes[2] = {(unsigned char)value, (unsigned char)(value >> 8)};
  put(out, bytes, 2);
}

static void pad(Bytes *out, unsigned char with) {
  while (out->length % 4) {
    put(out, &with, 1);
  }
}

static void text(Bytes *out, const char *format, ...) {
  char line[4096];
  va_list args;
  va_start(args, format);
  int length = vsnprintf(line, sizeof line, format, args);
  va_end(args);
  put(out, line, (size_t)length);
}

/* A 1x1 PNG, as an embedded image. */
static const unsigned char png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
    0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
    0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78,
    0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99,
    0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

typedef struct {
  int skinned;
  int morph;
  int textured;
  int second_mesh;
  int vrm;
} Options;

static Options options_for(Fixture fixture) {
  Options options = {0, 0, 0, 0, 0};
  switch (fixture) {
  case FIXTURE_SKINNED:
    options.skinned = 1;
    break;
  case FIXTURE_MULTI_MESH:
    options.second_mesh = options.morph = options.textured = 1;
    break;
  case FIXTURE_VRM0:
  case FIXTURE_VRM1:
    options.skinned = options.second_mesh = options.morph = options.textured = 1;
    options.vrm = fixture == FIXTURE_VRM0 ? 0 : 1;
    options.vrm += 1;
    break;
  default:
    break;
  }
  return options;
}

typedef struct {
  size_t offset;
  size_t length;
} Block;

static Block block(Bytes *bin, size_t start) {
  Block result = {start, bin->length - start};
  pad(bin, 0);
  return result;
}

/* The model's JSON and its binary buffer. */
static void model(Options options, Bytes *json, Bytes *bin) {
  Block blocks[16];
  int count = 0;
  size_t start = bin->length;
  static const float quad[6][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0},
                                   {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
  for (int vertex = 0; vertex < 6; vertex++) {
    for (int axis = 0; axis < 3; axis++) {
      put_float(bin, quad[vertex][axis]);
    }
  }
  blocks[count++] = block(bin, start); /* 0 positions */
  start = bin->length;
  for (int index = 0; index < 6; index++) {
    put_u16(bin, (unsigned)index);
  }
  blocks[count++] = block(bin, start); /* 1 indices */
  if (options.skinned) {
    start = bin->length;
    for (int vertex = 0; vertex < 6; vertex++) {
      unsigned char joints[4] = {0, 1, 0, 0};
      put(bin, joints, 4);
    }
    blocks[count++] = block(bin, start); /* 2 joints */
    start = bin->length;
    for (int vertex = 0; vertex < 6; vertex++) {
      put_float(bin, 0.75f);
      put_float(bin, 0.25f);
      put_float(bin, 0);
      put_float(bin, 0);
    }
    blocks[count++] = block(bin, start); /* 3 weights */
    start = bin->length;
    for (int joint = 0; joint < 2; joint++) {
      for (int cell = 0; cell < 16; cell++) {
        put_float(bin, cell % 5 == 0 ? 1.0f : cell == 13 ? -(float)joint : 0.0f);
      }
    }
    blocks[count++] = block(bin, start); /* 4 inverse binds */
  }
  int morph_block = -1;
  if (options.morph) {
    start = bin->length;
    for (int vertex = 0; vertex < 6; vertex++) {
      put_float(bin, 0);
      put_float(bin, 0);
      put_float(bin, 0.1f);
    }
    morph_block = count;
    blocks[count++] = block(bin, start);
  }
  int image_block = -1;
  if (options.textured) {
    start = bin->length;
    put(bin, png, sizeof png);
    image_block = count;
    blocks[count++] = block(bin, start);
  }

  text(json, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"ziran gltf fixtures\"},");
  text(json, "\"scene\":0,\"buffers\":[{\"byteLength\":%zu}],\"bufferViews\":[",
       bin->length);
  for (int index = 0; index < count; index++) {
    text(json, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}",
         index ? "," : "", blocks[index].offset, blocks[index].length);
  }
  text(json, "],\"accessors\":[");
  text(json, "{\"bufferView\":0,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\","
             "\"min\":[0,0,0],\"max\":[1,1,0]}");
  text(json,
       ",{\"bufferView\":1,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}");
  int accessor = 2;
  int joints = -1, weights = -1, binds = -1, morph = -1;
  if (options.skinned) {
    text(json,
         ",{\"bufferView\":2,\"componentType\":5121,\"count\":6,\"type\":\"VEC4\"}");
    text(json,
         ",{\"bufferView\":3,\"componentType\":5126,\"count\":6,\"type\":\"VEC4\"}");
    text(json,
         ",{\"bufferView\":4,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"}");
    joints = accessor++;
    weights = accessor++;
    binds = accessor++;
  }
  if (options.morph) {
    text(json,
         ",{\"bufferView\":%d,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\"}",
         morph_block);
    morph = accessor++;
  }
  text(json,
       "],\"materials\":[{\"name\":\"skin\",\"pbrMetallicRoughness\":{"
       "\"baseColorFactor\":[1,0.8,0.7,1]%s},"
       "\"alphaMode\":\"MASK\",\"alphaCutoff\":0.4,\"doubleSided\":true}]",
       options.textured ? ",\"baseColorTexture\":{\"index\":0}" : "");
  if (options.textured) {
    text(json, ",\"images\":[{\"bufferView\":%d,\"mimeType\":\"image/png\"}],",
         image_block);
    text(json, "\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987}],\"textures\":[{"
               "\"source\":0,\"sampler\":0}]");
  }
  text(json, ",\"meshes\":[{\"name\":\"body\",\"primitives\":[{\"attributes\":{"
             "\"POSITION\":0");
  if (options.skinned) {
    text(json, ",\"JOINTS_0\":%d,\"WEIGHTS_0\":%d", joints, weights);
  }
  text(json, "},\"indices\":1,\"material\":0}]}");
  if (options.second_mesh) {
    text(json, ",{\"name\":\"face\",\"primitives\":[{\"attributes\":{\"POSITION\":0},"
               "\"material\":0");
    if (options.morph) {
      text(json, ",\"targets\":[{\"POSITION\":%d}]", morph);
    }
    text(json, "}]%s}", options.morph ? ",\"weights\":[0]" : "");
  }
  text(json, "],\"nodes\":[{\"name\":\"body\",\"mesh\":0%s}",
       options.skinned ? ",\"skin\":0" : "");
  text(json, ",{\"name\":\"hips\",\"translation\":[0,1,0],\"children\":[2]}");
  text(
      json,
      ",{\"name\":\"spine\",\"rotation\":[0,0.7071068,0,0.7071068],\"scale\":[1,1,1]}");
  if (options.second_mesh) {
    text(json, ",{\"name\":\"face\",\"mesh\":1,\"matrix\":[1,0,0,0,0,1,0,0,0,0,1,0,0,1."
               "5,0,1]}");
  }
  text(json, "],\"scenes\":[{\"nodes\":[0,1%s]}]", options.second_mesh ? ",3" : "");
  if (options.skinned) {
    text(json,
         ",\"skins\":[{\"joints\":[1,2],\"inverseBindMatrices\":%d,\"skeleton\":1}]",
         binds);
  }
  if (options.vrm == 1) {
    text(json,
         ",\"extensionsUsed\":[\"VRM\"],\"extensions\":{\"VRM\":{\"meta\":{\"title\":"
         "\"Fixture\","
         "\"author\":\"Ziran\",\"licenseName\":\"CC0\"},\"humanoid\":{\"humanBones\":["
         "{\"bone\":\"hips\",\"node\":1},{\"bone\":\"spine\",\"node\":2},"
         "{\"bone\":\"leftThumbProximal\",\"node\":2}]},\"blendShapeMaster\":{"
         "\"blendShapeGroups\":["
         "{\"name\":\"Joy\",\"presetName\":\"joy\",\"binds\":[]},"
         "{\"name\":\"Blink\",\"presetName\":\"blink\",\"binds\":[{\"mesh\":1,"
         "\"index\":0,\"weight\":100}]}]}}}");
  } else if (options.vrm == 2) {
    text(json,
         ",\"extensionsUsed\":[\"VRMC_vrm\"],\"extensions\":{\"VRMC_vrm\":{"
         "\"specVersion\":\"1.0\","
         "\"meta\":{\"name\":\"Fixture\",\"authors\":[\"Ziran\"],\"licenseUrl\":"
         "\"https://vrm.dev/licenses/1.0/\"},"
         "\"humanoid\":{\"humanBones\":{\"hips\":{\"node\":1},\"spine\":{\"node\":2},"
         "\"leftThumbMetacarpal\":{\"node\":2}}},\"expressions\":{\"preset\":{"
         "\"blink\":{"
         "\"morphTargetBinds\":[{\"node\":3,\"index\":0,\"weight\":1}]}}}}}");
  }
  text(json, "}");
}

static unsigned char *glb(Bytes *json, Bytes *bin, size_t *length) {
  while (json->length % 4) {
    put(json, " ", 1);
  }
  Bytes out = {0};
  put(&out, "glTF", 4);
  put_u32(&out, 2);
  put_u32(&out, (unsigned)(12 + 8 + json->length + 8 + bin->length));
  put_u32(&out, (unsigned)json->length);
  put_u32(&out, 0x4e4f534a);
  put(&out, json->bytes, json->length);
  put_u32(&out, (unsigned)bin->length);
  put_u32(&out, 0x004e4942);
  put(&out, bin->bytes, bin->length);
  *length = out.length;
  return out.bytes;
}

static void base64(Bytes *out, const unsigned char *data, size_t length) {
  static const char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (size_t at = 0; at < length; at += 3) {
    unsigned triple = (unsigned)data[at] << 16 |
                      (at + 1 < length ? (unsigned)data[at + 1] << 8 : 0) |
                      (at + 2 < length ? data[at + 2] : 0);
    char quad[4] = {alphabet[triple >> 18 & 63], alphabet[triple >> 12 & 63],
                    at + 1 < length ? alphabet[triple >> 6 & 63] : '=',
                    at + 2 < length ? alphabet[triple & 63] : '='};
    put(out, quad, 4);
  }
}

unsigned char *fixture_build(Fixture fixture, size_t *length) {
  Bytes json = {0};
  Bytes bin = {0};
  model(options_for(fixture), &json, &bin);
  if (fixture != FIXTURE_EMBEDDED_JSON) {
    unsigned char *result = glb(&json, &bin, length);
    free(json.bytes);
    free(bin.bytes);
    return result;
  }
  /* The same triangle as a .gltf document with a data URI buffer. */
  Bytes out = {0};
  const char *marker = "{\"byteLength\":";
  unsigned char *found = NULL;
  for (size_t at = 0; at + strlen(marker) <= json.length; at++) {
    if (memcmp(json.bytes + at, marker, strlen(marker)) == 0) {
      found = json.bytes + at;
      break;
    }
  }
  size_t before = (size_t)(found - json.bytes) + 1;
  put(&out, json.bytes, before);
  text(&out, "\"uri\":\"data:application/octet-stream;base64,");
  base64(&out, bin.bytes, bin.length);
  text(&out, "\",");
  put(&out, json.bytes + before, json.length - before);
  free(json.bytes);
  free(bin.bytes);
  *length = out.length;
  return out.bytes;
}

const char *fixture_name(Fixture fixture) {
  static const char *const names[] = {"triangle", "skinned", "multi-mesh",
                                      "vrm0",     "vrm1",    "embedded-json"};
  return fixture < FIXTURE_COUNT ? names[fixture] : "";
}
