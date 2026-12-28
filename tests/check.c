/* Loads every fixture and checks what the model holds, then checks that
   malformed models fail cleanly. Build with the module sources:
   cc -std=c99 -I.. ../gltf.c ../json.c fixtures.c check.c -lm */

#include "../gltf.h"
#include "fixtures.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
/* Models borrow their bytes, so the fixtures stay until the end. */
static unsigned char *kept[16];
static int kept_count;

static void expect(int ok, const char *what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    failures++;
  }
}

static ZxGltfModel *load(Fixture fixture) {
  size_t length;
  unsigned char *bytes = fixture_build(fixture, &length);
  char error[256];
  ZxGltfModel *model = zx_gltf_load(bytes, length, error, sizeof error);
  if (!model) {
    printf("FAIL %s: %s\n", fixture_name(fixture), error);
    failures++;
  }
  kept[kept_count++] = bytes;
  return model;
}

static void check_fixtures(void) {
  ZxGltfModel *triangle = load(FIXTURE_TRIANGLE);
  if (triangle) {
    expect(triangle->mesh_count == 1 && triangle->primitive_count == 1,
           "triangle mesh");
    float position[3];
    expect(zx_gltf_read_float(triangle, 0, 4, position, 3) && position[0] == 1 &&
               position[1] == 1,
           "triangle position 4");
    uint32_t index;
    expect(zx_gltf_read_uint(triangle, 1, 5, &index, 1) && index == 5,
           "triangle index 5");
    expect(!zx_gltf_read_float(triangle, 0, 6, position, 3), "read past count refused");
    expect(triangle->materials[0].alpha_mode == ZX_GLTF_ALPHA_MASK &&
               fabsf(triangle->materials[0].alpha_cutoff - 0.4f) < 1e-6f &&
               triangle->materials[0].double_sided,
           "triangle material");
    expect(triangle->vrm.version == ZX_GLTF_VRM_NONE, "triangle has no VRM");
    expect(zx_gltf_find_node(triangle, "spine") == 2 && triangle->nodes[2].parent == 1,
           "triangle hierarchy");
    float matrix[16];
    zx_gltf_local_matrix(&triangle->nodes[1], matrix);
    expect(matrix[13] == 1 && matrix[0] == 1, "translation matrix");
    zx_gltf_free(triangle);
  }
  ZxGltfModel *skinned = load(FIXTURE_SKINNED);
  if (skinned) {
    expect(skinned->skin_count == 1 && skinned->skins[0].joint_count == 2,
           "skin joints");
    expect(skinned->joints[0] == 1 && skinned->joints[1] == 2 &&
               skinned->skins[0].skeleton == 1,
           "skin nodes");
    float weights[4];
    uint32_t joints[4];
    expect(zx_gltf_read_float(skinned, 3, 0, weights, 4) && weights[0] == 0.75f,
           "weights");
    expect(zx_gltf_read_uint(skinned, 2, 0, joints, 4) && joints[1] == 1, "joints");
    float bind[16];
    expect(zx_gltf_read_float(skinned, 4, 1, bind, 16) && bind[13] == -1 &&
               bind[0] == 1,
           "inverse bind");
    float world[3][16], palette[2][16];
    const float pose[3][4] = {{0}, {0, 0, 1, 0}, {0}};
    expect(zx_gltf_world_matrices(skinned, NULL, world) &&
               zx_gltf_skin_matrices(skinned, 0, (const float(*)[16])world, palette) &&
               palette[1][5] == 1 && palette[1][13] == 0,
           "bind pose cancels the inverse bind translation");
    expect(zx_gltf_world_matrices(skinned, pose, world) &&
               zx_gltf_skin_matrices(skinned, 0, (const float(*)[16])world, palette) &&
               palette[1][5] == -1 && palette[1][13] == 2 && world[2][13] == 1,
           "local rotation follows hierarchy before applying inverse bind");
    zx_gltf_free(skinned);
  }
  ZxGltfModel *multi = load(FIXTURE_MULTI_MESH);
  if (multi) {
    expect(multi->mesh_count == 2 && multi->meshes[1].primitive_count == 1,
           "two meshes");
    expect(multi->primitives[1].target_count == 1 && multi->weight_count == 1,
           "morph target");
    expect(multi->image_count == 1 && multi->images[0].length == 70 &&
               multi->images[0].data[1] == 'P',
           "embedded image");
    expect(multi->materials[0].base_texture == 0 && multi->textures[0].image == 0,
           "texture link");
    expect(multi->nodes[3].has_matrix && multi->nodes[3].matrix[13] == 1.5f,
           "matrix node");
    zx_gltf_free(multi);
  }
  ZxGltfModel *vrm0 = load(FIXTURE_VRM0);
  if (vrm0) {
    expect(vrm0->vrm.version == ZX_GLTF_VRM_0, "VRM 0 version");
    expect(vrm0->vrm.bones[ZX_GLTF_BONE_HIPS] == 1 &&
               vrm0->vrm.bones[ZX_GLTF_BONE_SPINE] == 2,
           "VRM 0 bones");
    expect(vrm0->vrm.bones[ZX_GLTF_BONE_LEFT_THUMB_METACARPAL] == 2,
           "VRM 0 thumb renamed");
    expect(vrm0->vrm.bones[ZX_GLTF_BONE_HEAD] == -1, "VRM 0 missing bone");
    expect(strcmp(vrm0->vrm.title, "Fixture") == 0 &&
               strcmp(vrm0->vrm.license, "CC0") == 0,
           "VRM 0 meta");
    expect(vrm0->vrm.blink_count == 1 && vrm0->morph_binds[0].mesh == 1 &&
               vrm0->morph_binds[0].weight == 1.0f,
           "VRM 0 blink");
    zx_gltf_free(vrm0);
  }
  ZxGltfModel *vrm1 = load(FIXTURE_VRM1);
  if (vrm1) {
    expect(vrm1->vrm.version == ZX_GLTF_VRM_1, "VRM 1 version");
    expect(vrm1->vrm.bones[ZX_GLTF_BONE_HIPS] == 1 &&
               vrm1->vrm.bones[ZX_GLTF_BONE_LEFT_THUMB_METACARPAL] == 2,
           "VRM 1 bones");
    expect(strcmp(vrm1->vrm.author, "Ziran") == 0, "VRM 1 meta");
    expect(vrm1->vrm.blink_count == 1 && vrm1->morph_binds[0].mesh == 1, "VRM 1 blink");
    zx_gltf_free(vrm1);
  }
  ZxGltfModel *embedded = load(FIXTURE_EMBEDDED_JSON);
  if (embedded) {
    float position[3];
    expect(zx_gltf_read_float(embedded, 0, 1, position, 3) && position[0] == 1,
           "data URI buffer");
    zx_gltf_free(embedded);
  }
}

/* A fixture's JSON with one text replaced must fail with a message. */
static void broken(const char *replace, const char *with, const char *what) {
  size_t length;
  unsigned char *bytes = fixture_build(FIXTURE_EMBEDDED_JSON, &length);
  char *text = malloc(length + strlen(with) + 1);
  memcpy(text, bytes, length);
  text[length] = '\0';
  char *found = strstr(text, replace);
  if (!found) {
    printf("FAIL setup %s\n", what);
    failures++;
    free(text);
    free(bytes);
    return;
  }
  size_t at = (size_t)(found - text);
  char *edited = malloc(length + strlen(with) + 1);
  memcpy(edited, text, at);
  strcpy(edited + at, with);
  strcat(edited, text + at + strlen(replace));
  char error[256];
  ZxGltfModel *model =
      zx_gltf_load((unsigned char *)edited, strlen(edited), error, sizeof error);
  expect(!model && error[0], what);
  zx_gltf_free(model);
  free(edited);
  free(text);
  free(bytes);
}

static void check_webp(void) {
  const char *sources[] = {"0", "1", "-1", "null"};
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
    char text[512], error[256];
    int n = snprintf(text, sizeof text,
                     "{\"asset\":{\"version\":\"2.0\"},"
                     "\"extensionsRequired\":[\"EXT_texture_webp\"],"
                     "\"images\":[{\"uri\":\"data:image/webp;base64,AA==\"}],"
                     "\"textures\":[{\"extensions\":{\"EXT_texture_webp\":{\"source\":%s}}}]}",
                     sources[i]);
    ZxGltfModel *m = zx_gltf_load((unsigned char *)text, (size_t)n, error, sizeof error);
    expect(i ? !m && error[0] : m && m->textures[0].image == 0,
           "WebP extension source validation");
    zx_gltf_free(m);
  }
}

static void check_broken(void) {
  broken("\"version\":\"2.0\"", "\"version\":\"1.0\"", "glTF 1 refused");
  broken("\"count\":6,\"type\":\"VEC3\"", "\"count\":7,\"type\":\"VEC3\"",
         "accessor past view refused");
  broken("\"indices\":1", "\"indices\":9", "missing accessor refused");
  broken("\"children\":[2]", "\"children\":[1]", "self child refused");
  broken("\"byteOffset\":0,", "\"byteOffset\":4000000,", "view past buffer refused");
  broken("\"type\":\"SCALAR\"", "\"type\":\"VEC5\"", "unknown type refused");
  broken("\"asset\"",
         "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"],\"asset\"",
         "unsupported extension refused");
  broken("base64,", "base64,@", "bad base64 refused");
  broken("data:application", "model.bin#application", "external file refused");
  broken("\"scene\":0,", "\"scene\":0,\"scene\":0,", "duplicate key refused");

  char error[256];
  unsigned char short_glb[] = {'g', 'l', 'T', 'F', 2, 0, 0, 0, 12, 0, 0, 0};
  expect(!zx_gltf_load(short_glb, sizeof short_glb, error, sizeof error),
         "chunkless GLB refused");
  size_t length;
  unsigned char *bytes = fixture_build(FIXTURE_SKINNED, &length);
  for (size_t cut = 0; cut < length; cut += 7) {
    ZxGltfModel *model = zx_gltf_load(bytes, cut, error, sizeof error);
    expect(!model, "truncated GLB refused");
    zx_gltf_free(model);
  }
  free(bytes);
}

int main(void) {
  check_fixtures();
  check_broken();
  check_webp();
  for (int index = 0; index < kept_count; index++) {
    free(kept[index]);
  }
  printf("%s\n", failures ? "gltf checks failed" : "gltf checks passed");
  return failures != 0;
}
