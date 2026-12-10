/* The runtime binding: inspect a model's bytes from TypeScript or Lua.
   Renderers and other C modules include gltf.h and use the model directly. */

#include "gltf.h"
#include "zx/runtime.h"

#include <math.h>
#include <stdlib.h>

static ZxValue record(ZxRuntime *r, const char *const *names, const ZxValue *values,
                      size_t count) {
  ZxValue keys[12];
  for (size_t index = 0; index < count; index++) {
    keys[index] = zx_utf8(r, names[index]);
  }
  return zx_object(r, keys, values, count);
}

static ZxValue vrm(ZxRuntime *r, const ZxGltfModel *model) {
  ZxValue names[ZX_GLTF_BONE_COUNT];
  ZxValue nodes[ZX_GLTF_BONE_COUNT];
  size_t count = 0;
  for (int bone = 0; bone < ZX_GLTF_BONE_COUNT; bone++) {
    if (model->vrm.bones[bone] >= 0) {
      names[count] = zx_utf8(r, zx_gltf_bone_name((ZxGltfBone)bone));
      nodes[count] = zx_number(model->vrm.bones[bone]);
      count++;
    }
  }
  static const char *const keys[] = {"version", "bones",   "title",
                                     "author",  "license", "blinkTargets"};
  ZxValue values[] = {zx_number(model->vrm.version == ZX_GLTF_VRM_1   ? 1
                                : model->vrm.version == ZX_GLTF_VRM_0 ? 0
                                                                      : -1),
                      zx_object(r, names, nodes, count),
                      zx_utf8(r, model->vrm.title),
                      zx_utf8(r, model->vrm.author),
                      zx_utf8(r, model->vrm.license),
                      zx_number(model->vrm.blink_count)};
  return record(r, keys, values, 6);
}

/* inspect(bytes) → {ok, error} or {ok, meshes, nodes, skins, joints,
   materials, images, vrm}. */
static ZxValue inspect(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_ARRAY ||
      args[0].heap->length > ZX_GLTF_BYTES_MAX) {
    zx_error("gltf.inspect needs the model's bytes");
  }
  const ZxHeap *array = args[0].heap;
  unsigned char *bytes = malloc(array->length ? array->length : 1);
  if (!bytes) {
    zx_error("gltf.inspect: out of memory");
  }
  for (size_t index = 0; index < array->length; index++) {
    ZxValue item = array->items[index];
    if (item.type != ZX_NUMBER || item.number < 0 || item.number > 255 ||
        item.number != floor(item.number)) {
      free(bytes);
      zx_error("gltf.inspect needs bytes 0..255");
    }
    bytes[index] = (unsigned char)item.number;
  }
  char error[256];
  ZxGltfModel *model = zx_gltf_load(bytes, array->length, error, sizeof error);
  ZxValue result;
  if (!model) {
    static const char *const keys[] = {"ok", "error"};
    ZxValue values[] = {zx_boolean(0), zx_utf8(r, error)};
    result = record(r, keys, values, 2);
  } else {
    static const char *const keys[] = {"ok",     "meshes",    "nodes",  "skins",
                                       "joints", "materials", "images", "vrm"};
    ZxValue values[] = {zx_boolean(1),
                        zx_number(model->mesh_count),
                        zx_number(model->node_count),
                        zx_number(model->skin_count),
                        zx_number(model->joint_count),
                        zx_number(model->material_count),
                        zx_number(model->image_count),
                        vrm(r, model)};
    result = record(r, keys, values, 8);
    zx_gltf_free(model);
  }
  free(bytes);
  return result;
}

void zx_gltf_register(ZxRuntime *r, void *host) {
  (void)host;
  zx_register_native(r, "gltf.inspect", inspect);
}
