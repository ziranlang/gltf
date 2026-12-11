#include "gltf.h"

#include <math.h>
#include <stdlib.h>
#include <ziran_value.h>

static void set(zx_value object, const char *key, zx_value value) {
  zxv_set(object, zxv_string(key), value);
}

static zx_value vrm(const ZxGltfModel *model) {
  zx_value bones = zxv_object();
  for (int bone = 0; bone < ZX_GLTF_BONE_COUNT; bone++) {
    if (model->vrm.bones[bone] >= 0) {
      set(bones, zx_gltf_bone_name((ZxGltfBone)bone),
          zxv_number(model->vrm.bones[bone]));
    }
  }
  zx_value result = zxv_object();
  int version = model->vrm.version == ZX_GLTF_VRM_1   ? 1
                : model->vrm.version == ZX_GLTF_VRM_0 ? 0
                                                      : -1;
  set(result, "version", zxv_number(version));
  set(result, "bones", bones);
  set(result, "title", zxv_string(model->vrm.title));
  set(result, "author", zxv_string(model->vrm.author));
  set(result, "license", zxv_string(model->vrm.license));
  set(result, "blinkTargets", zxv_number(model->vrm.blink_count));
  return result;
}

zx_value zx_gltf_inspect(zx_value input) {
  if (!zxv_is_array(input) || zxv_length(input) > ZX_GLTF_BYTES_MAX) {
    zxv_throw(zxv_string("gltf.inspect needs the model's bytes"));
    return zxv_undefined();
  }
  size_t length = (size_t)zxv_length(input);
  unsigned char *bytes = malloc(length ? length : 1);
  if (!bytes) {
    zxv_throw(zxv_string("gltf.inspect: out of memory"));
    return zxv_undefined();
  }
  for (size_t index = 0; index < length; index++) {
    zx_value item = zxv_get(input, zxv_number(index));
    double number = zxv_is_number(item) ? zxv_as_number(item) : -1;
    if (!(number >= 0 && number <= 255 && number == floor(number))) {
      free(bytes);
      zxv_throw(zxv_string("gltf.inspect needs bytes 0..255"));
      return zxv_undefined();
    }
    bytes[index] = (unsigned char)number;
  }

  char error[256];
  ZxGltfModel *model = zx_gltf_load(bytes, length, error, sizeof error);
  zx_value result = zxv_object();
  if (!model) {
    set(result, "ok", zxv_boolean(0));
    set(result, "error", zxv_string(error));
  } else {
    set(result, "ok", zxv_boolean(1));
    set(result, "meshes", zxv_number(model->mesh_count));
    set(result, "nodes", zxv_number(model->node_count));
    set(result, "skins", zxv_number(model->skin_count));
    set(result, "joints", zxv_number(model->joint_count));
    set(result, "materials", zxv_number(model->material_count));
    set(result, "images", zxv_number(model->image_count));
    set(result, "vrm", vrm(model));
    zx_gltf_free(model);
  }
  free(bytes);
  return result;
}
