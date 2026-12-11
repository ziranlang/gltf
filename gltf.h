/* glTF 2.0 and VRM models read from memory.

   zx_gltf_load reads a binary .glb or a .gltf JSON document whose buffers
   and images are embedded (GLB chunk or base64 data URI) and checks every
   index, count, offset and size before anything is used. A malformed or
   unsupported file gives a clean error message and no model; nothing is
   ever read outside the given bytes. External files are not opened.

   The model keeps the parsed tables: buffers, buffer views, accessors,
   meshes with their triangle primitives and morph targets, materials,
   textures, images, samplers, nodes with their hierarchy, skins, scenes,
   and the VRM 0.x or 1.0 humanoid bones, meta and blink expression. Vertex
   data stays in the buffers and is read through accessors. */

#ifndef ZIRAN_GLTF_H
#define ZIRAN_GLTF_H

#include <stddef.h>
#include <stdint.h>

/* Bounds on what a model may contain. */
enum {
  ZX_GLTF_BYTES_MAX = 268435456,
  ZX_GLTF_JSON_MAX = 16777216,
  ZX_GLTF_TABLE_MAX = 65536,
  ZX_GLTF_ATTRIBUTE_MAX = 16,
  ZX_GLTF_TARGET_MAX = 256,
  ZX_GLTF_JOINT_MAX = 1024,
  ZX_GLTF_NAME_MAX = 256,
  ZX_GLTF_DEPTH_MAX = 128
};

typedef enum {
  ZX_GLTF_BYTE = 5120,
  ZX_GLTF_UNSIGNED_BYTE = 5121,
  ZX_GLTF_SHORT = 5122,
  ZX_GLTF_UNSIGNED_SHORT = 5123,
  ZX_GLTF_UNSIGNED_INT = 5125,
  ZX_GLTF_FLOAT = 5126
} ZxGltfComponent;

typedef enum {
  ZX_GLTF_ATTRIBUTE_POSITION,
  ZX_GLTF_ATTRIBUTE_NORMAL,
  ZX_GLTF_ATTRIBUTE_TANGENT,
  ZX_GLTF_ATTRIBUTE_TEXCOORD_0,
  ZX_GLTF_ATTRIBUTE_TEXCOORD_1,
  ZX_GLTF_ATTRIBUTE_COLOR_0,
  ZX_GLTF_ATTRIBUTE_JOINTS_0,
  ZX_GLTF_ATTRIBUTE_WEIGHTS_0,
  ZX_GLTF_ATTRIBUTE_COUNT
} ZxGltfAttribute;

typedef enum {
  ZX_GLTF_ALPHA_OPAQUE,
  ZX_GLTF_ALPHA_MASK,
  ZX_GLTF_ALPHA_BLEND
} ZxGltfAlpha;

typedef enum { ZX_GLTF_VRM_NONE, ZX_GLTF_VRM_0, ZX_GLTF_VRM_1 } ZxGltfVrmVersion;

/* VRM humanoid bones, in the VRM 1.0 order. */
typedef enum {
  ZX_GLTF_BONE_HIPS,
  ZX_GLTF_BONE_SPINE,
  ZX_GLTF_BONE_CHEST,
  ZX_GLTF_BONE_UPPER_CHEST,
  ZX_GLTF_BONE_NECK,
  ZX_GLTF_BONE_HEAD,
  ZX_GLTF_BONE_LEFT_EYE,
  ZX_GLTF_BONE_RIGHT_EYE,
  ZX_GLTF_BONE_JAW,
  ZX_GLTF_BONE_LEFT_UPPER_LEG,
  ZX_GLTF_BONE_LEFT_LOWER_LEG,
  ZX_GLTF_BONE_LEFT_FOOT,
  ZX_GLTF_BONE_LEFT_TOES,
  ZX_GLTF_BONE_RIGHT_UPPER_LEG,
  ZX_GLTF_BONE_RIGHT_LOWER_LEG,
  ZX_GLTF_BONE_RIGHT_FOOT,
  ZX_GLTF_BONE_RIGHT_TOES,
  ZX_GLTF_BONE_LEFT_SHOULDER,
  ZX_GLTF_BONE_LEFT_UPPER_ARM,
  ZX_GLTF_BONE_LEFT_LOWER_ARM,
  ZX_GLTF_BONE_LEFT_HAND,
  ZX_GLTF_BONE_RIGHT_SHOULDER,
  ZX_GLTF_BONE_RIGHT_UPPER_ARM,
  ZX_GLTF_BONE_RIGHT_LOWER_ARM,
  ZX_GLTF_BONE_RIGHT_HAND,
  ZX_GLTF_BONE_LEFT_THUMB_METACARPAL,
  ZX_GLTF_BONE_LEFT_THUMB_PROXIMAL,
  ZX_GLTF_BONE_LEFT_THUMB_DISTAL,
  ZX_GLTF_BONE_LEFT_INDEX_PROXIMAL,
  ZX_GLTF_BONE_LEFT_INDEX_INTERMEDIATE,
  ZX_GLTF_BONE_LEFT_INDEX_DISTAL,
  ZX_GLTF_BONE_LEFT_MIDDLE_PROXIMAL,
  ZX_GLTF_BONE_LEFT_MIDDLE_INTERMEDIATE,
  ZX_GLTF_BONE_LEFT_MIDDLE_DISTAL,
  ZX_GLTF_BONE_LEFT_RING_PROXIMAL,
  ZX_GLTF_BONE_LEFT_RING_INTERMEDIATE,
  ZX_GLTF_BONE_LEFT_RING_DISTAL,
  ZX_GLTF_BONE_LEFT_LITTLE_PROXIMAL,
  ZX_GLTF_BONE_LEFT_LITTLE_INTERMEDIATE,
  ZX_GLTF_BONE_LEFT_LITTLE_DISTAL,
  ZX_GLTF_BONE_RIGHT_THUMB_METACARPAL,
  ZX_GLTF_BONE_RIGHT_THUMB_PROXIMAL,
  ZX_GLTF_BONE_RIGHT_THUMB_DISTAL,
  ZX_GLTF_BONE_RIGHT_INDEX_PROXIMAL,
  ZX_GLTF_BONE_RIGHT_INDEX_INTERMEDIATE,
  ZX_GLTF_BONE_RIGHT_INDEX_DISTAL,
  ZX_GLTF_BONE_RIGHT_MIDDLE_PROXIMAL,
  ZX_GLTF_BONE_RIGHT_MIDDLE_INTERMEDIATE,
  ZX_GLTF_BONE_RIGHT_MIDDLE_DISTAL,
  ZX_GLTF_BONE_RIGHT_RING_PROXIMAL,
  ZX_GLTF_BONE_RIGHT_RING_INTERMEDIATE,
  ZX_GLTF_BONE_RIGHT_RING_DISTAL,
  ZX_GLTF_BONE_RIGHT_LITTLE_PROXIMAL,
  ZX_GLTF_BONE_RIGHT_LITTLE_INTERMEDIATE,
  ZX_GLTF_BONE_RIGHT_LITTLE_DISTAL,
  ZX_GLTF_BONE_COUNT
} ZxGltfBone;

typedef struct {
  const unsigned char *data;
  size_t length;
} ZxGltfBuffer;

typedef struct {
  int buffer;
  size_t offset;
  size_t length;
  /* 0 when the elements are tightly packed. */
  size_t stride;
} ZxGltfView;

typedef struct {
  /* -1 for an accessor without data, which reads as zeros. */
  int view;
  size_t offset;
  ZxGltfComponent component;
  int normalized;
  /* Components per element: 1 (SCALAR) to 16 (MAT4). */
  int width;
  size_t count;
  /* Bytes from one element to the next. */
  size_t stride;
} ZxGltfAccessor;

typedef struct {
  int attributes[ZX_GLTF_ATTRIBUTE_COUNT];
} ZxGltfTarget;

typedef struct {
  /* Accessor per attribute, -1 when absent. */
  int attributes[ZX_GLTF_ATTRIBUTE_COUNT];
  int indices;
  int material;
  int target_first;
  int target_count;
} ZxGltfPrimitive;

typedef struct {
  char name[ZX_GLTF_NAME_MAX];
  int primitive_first;
  int primitive_count;
  /* Default morph weights, one per target. */
  int weight_first;
} ZxGltfMesh;

typedef struct {
  char name[ZX_GLTF_NAME_MAX];
  float base_color[4];
  int base_texture;
  int base_texcoord;
  ZxGltfAlpha alpha_mode;
  float alpha_cutoff;
  int double_sided;
  int unlit;
} ZxGltfMaterial;

typedef struct {
  int image;
  int sampler;
} ZxGltfTexture;

typedef struct {
  /* The encoded image: a buffer view's bytes or a decoded data URI. */
  const unsigned char *data;
  size_t length;
  char mime[32];
} ZxGltfImage;

typedef struct {
  int mag_filter;
  int min_filter;
  int wrap_s;
  int wrap_t;
} ZxGltfSampler;

typedef struct {
  char name[ZX_GLTF_NAME_MAX];
  int parent;
  int child_first;
  int child_count;
  int mesh;
  int skin;
  float translation[3];
  float rotation[4];
  float scale[3];
  /* A node given as a column-major matrix instead of the three above. */
  int has_matrix;
  float matrix[16];
} ZxGltfNode;

typedef struct {
  int joint_first;
  int joint_count;
  /* Accessor of MAT4 inverse bind matrices, -1 for identities. */
  int inverse_bind;
  int skeleton;
} ZxGltfSkin;

typedef struct {
  int node_first;
  int node_count;
} ZxGltfScene;

/* One morph target a VRM expression moves, with its weight 0..1. */
typedef struct {
  int mesh;
  int target;
  float weight;
} ZxGltfMorphBind;

typedef struct {
  ZxGltfVrmVersion version;
  /* Node per humanoid bone, -1 when the model has none. */
  int bones[ZX_GLTF_BONE_COUNT];
  char title[ZX_GLTF_NAME_MAX];
  char author[ZX_GLTF_NAME_MAX];
  char license[ZX_GLTF_NAME_MAX];
  int blink_first;
  int blink_count;
} ZxGltfVrm;

typedef struct ZxGltfModel {
  ZxGltfBuffer *buffers;
  int buffer_count;
  ZxGltfView *views;
  int view_count;
  ZxGltfAccessor *accessors;
  int accessor_count;
  ZxGltfPrimitive *primitives;
  int primitive_count;
  ZxGltfTarget *targets;
  int target_count;
  float *weights;
  int weight_count;
  ZxGltfMesh *meshes;
  int mesh_count;
  ZxGltfMaterial *materials;
  int material_count;
  ZxGltfTexture *textures;
  int texture_count;
  ZxGltfImage *images;
  int image_count;
  ZxGltfSampler *samplers;
  int sampler_count;
  ZxGltfNode *nodes;
  int node_count;
  /* Child node indices, referenced by node child ranges. */
  int *children;
  int child_count;
  ZxGltfSkin *skins;
  int skin_count;
  /* Joint node indices, referenced by skin joint ranges. */
  int *joints;
  int joint_count;
  ZxGltfScene *scenes;
  int scene_count;
  int *scene_nodes;
  int scene_node_count;
  int scene;
  ZxGltfVrm vrm;
  ZxGltfMorphBind *morph_binds;
  int morph_bind_count;
  /* Owned storage: decoded data URIs and the arrays above. */
  void *storage;
} ZxGltfModel;

/* Reads a model; returns NULL and writes a message to `error` (when
   given) for anything malformed, unsupported or over a bound. The model
   borrows `bytes`, which must outlive it. */
ZxGltfModel *zx_gltf_load(const unsigned char *bytes, size_t length, char *error,
                          size_t error_size);

void zx_gltf_free(ZxGltfModel *model);

/* Reads element `index` of an accessor as floats into `out` (at least
   the accessor's width values), applying normalization. Returns 0 for an
   index out of range. */
int zx_gltf_read_float(const ZxGltfModel *model, int accessor, size_t index, float *out,
                       int capacity);

/* Reads element `index` of an integer accessor (indices, joints). */
int zx_gltf_read_uint(const ZxGltfModel *model, int accessor, size_t index,
                      uint32_t *out, int capacity);

/* The node with this name, or -1. */
int zx_gltf_find_node(const ZxGltfModel *model, const char *name);

/* A node's local matrix (column-major): its own matrix, or one made
   from its translation, rotation and scale. */
void zx_gltf_local_matrix(const ZxGltfNode *node, float out[16]);

/* Resolve all nodes in model space. Optional rotations contain one rest-local
   XYZW quaternion delta per node, with zero quaternions leaving nodes alone.
   The caller supplies node_count matrices. Returns zero on failure. */
int zx_gltf_world_matrices(const ZxGltfModel *model, const float (*rotations)[4],
                           float (*world)[16]);

/* Fill the skin's joint_count matrices with joint world * inverse bind.
   These matrices map skin vertices directly into model space. */
int zx_gltf_skin_matrices(const ZxGltfModel *model, int skin_index,
                          const float (*world)[16], float (*palette)[16]);

/* The VRM bone's name ("hips", "leftUpperArm", ...). */
const char *zx_gltf_bone_name(ZxGltfBone bone);

#endif
