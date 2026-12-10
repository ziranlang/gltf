/* Small glTF and VRM models built in memory for the module's checks and
   fuzzing: no file outside this folder is needed. */

#ifndef ZIRAN_GLTF_FIXTURES_H
#define ZIRAN_GLTF_FIXTURES_H

#include <stddef.h>

typedef enum {
  FIXTURE_TRIANGLE,
  FIXTURE_SKINNED,
  FIXTURE_MULTI_MESH,
  FIXTURE_VRM0,
  FIXTURE_VRM1,
  FIXTURE_EMBEDDED_JSON,
  FIXTURE_COUNT
} Fixture;

/* Builds a fixture; the caller frees the bytes. */
unsigned char *fixture_build(Fixture fixture, size_t *length);
const char *fixture_name(Fixture fixture);

#endif
