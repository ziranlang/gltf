# glTF

Reads glTF 2.0 and VRM models from memory: a binary `.glb`, or a `.gltf`
document whose buffers and images are embedded. Every index, count, offset
and size is checked before anything is used, so a malformed or unsupported
file gives a clean error message and the reader never touches memory outside
the given bytes. External files are never opened.

`gltf.ts` exposes `inspect(bytes)` to TypeScript and Lua. The C reader
(`gltf.c`, `json.c`) and summary builder (`inspect.c`) compile into the ZX
image. Inspection works without native bindings or WebAssembly. The package
also supplies the same reader sources and `gltf.h` to Three so its native
renderer can use model data directly.

## What it reads

- Buffers from the GLB binary chunk or base64 data URIs, buffer views and
  accessors (all component types, normalized values, strides; sparse
  accessors and padded small matrices are refused).
- Meshes with triangle primitives: `POSITION`, `NORMAL`, `TANGENT`,
  `TEXCOORD_0`, `TEXCOORD_1`, `COLOR_0`, `JOINTS_0`, `WEIGHTS_0`, indices and
  morph targets with default weights. Indices and joint numbers are checked
  against the vertices and the node's skin.
- Materials (base colour factor and texture, alpha mode and cutoff, double
  sided, `KHR_materials_unlit`), textures, PNG, JPEG and `EXT_texture_webp` images, samplers.
- Nodes with names, children (one parent each, no cycles), meshes, skins and
  either a matrix or translation, rotation and scale; skins with joints and
  inverse bind matrices; scenes.
- VRM 0.x (`VRM`) and VRM 1.0 (`VRMC_vrm`): the humanoid bone map (VRM 0.x
  thumb names are moved to the 1.0 names), title, author, licence and the
  blink expression's morph targets.

A model that requires any other extension is refused with its name.

## Checks

`tests/fixtures.c` builds small models in memory: a triangle, a skinned
mesh, several meshes with a morph target and an embedded image, VRM 0.x,
VRM 1.0, and a `.gltf` with a data URI buffer. `tests/check.c` checks what
each one holds and that broken models fail. `tests/fuzz.c` mutates the
fixtures and walks every model that still reads; run both with
AddressSanitizer and UndefinedBehaviorSanitizer, as their headers show.
