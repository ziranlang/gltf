/* Mutates the fixtures and loads every mutant; a loaded mutant has every
   accessor element, node matrix and table walked. Run under AddressSanitizer
   and UndefinedBehaviorSanitizer:
   cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
     -I.. ../gltf.c ../json.c fixtures.c fuzz.c -lm -o fuzz && ./fuzz 200000 */

#include "../gltf.h"
#include "fixtures.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long state = 0x9e3779b97f4a7c15ull;

static unsigned random_below(unsigned bound) {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return bound ? (unsigned)(state % bound) : 0;
}

static void walk(const ZxGltfModel *model) {
  float values[16];
  uint32_t integers[16];
  volatile float sink = 0;
  for (int accessor = 0; accessor < model->accessor_count; accessor++) {
    for (size_t item = 0; item < model->accessors[accessor].count && item < 4096;
         item++) {
      if (zx_gltf_read_float(model, accessor, item, values, 16)) {
        sink += values[0];
      }
      if (zx_gltf_read_uint(model, accessor, item, integers, 16)) {
        sink += (float)integers[0];
      }
    }
  }
  for (int node = 0; node < model->node_count; node++) {
    zx_gltf_local_matrix(&model->nodes[node], values);
    sink += values[0];
    for (int child = 0; child < model->nodes[node].child_count; child++) {
      sink += (float)model->children[model->nodes[node].child_first + child];
    }
  }
  for (int image = 0; image < model->image_count; image++) {
    if (model->images[image].length) {
      sink += model->images[image].data[model->images[image].length - 1];
    }
  }
  for (int bind = 0; bind < model->vrm.blink_count; bind++) {
    sink += model->morph_binds[model->vrm.blink_first + bind].weight;
  }
  (void)sink;
}

static size_t mutate(unsigned char *bytes, size_t length, size_t capacity) {
  int edits = 1 + (int)random_below(4);
  for (int edit = 0; edit < edits && length > 0; edit++) {
    size_t at = random_below((unsigned)length);
    switch (random_below(7)) {
    case 0:
      bytes[at] ^= (unsigned char)(1u << random_below(8));
      break;
    case 1:
      bytes[at] = (unsigned char)random_below(256);
      break;
    case 2: {
      /* Swap a digit for another, which keeps JSON valid and reaches
         the model's own checks. */
      for (size_t step = 0; step < length; step++) {
        size_t position = (at + step) % length;
        if (bytes[position] >= '0' && bytes[position] <= '9') {
          bytes[position] = (unsigned char)('0' + random_below(10));
          break;
        }
      }
      break;
    }
    case 3: {
      size_t span = 1 + random_below(16);
      if (at + span > length) {
        span = length - at;
      }
      memmove(bytes + at, bytes + at + span, length - at - span);
      length -= span;
      break;
    }
    case 4: {
      size_t span = 1 + random_below(16);
      if (at + span <= length && length + span <= capacity) {
        memmove(bytes + at + span, bytes + at, length - at);
        length += span;
      }
      break;
    }
    case 5:
      length = at;
      break;
    default: {
      static const char *const words[] = {"-1",   "0",  "4294967295", "1e400",
                                          "null", "[]", "{}",         "\"\\ud800\""};
      const char *word = words[random_below(8)];
      size_t size = strlen(word);
      if (at + size <= length) {
        memcpy(bytes + at, word, size);
      }
      break;
    }
    }
  }
  return length;
}

int main(int argc, char **argv) {
  long iterations = argc > 1 ? atol(argv[1]) : 20000;
  if (argc > 2) {
    state ^= strtoull(argv[2], NULL, 10) * 0x2545f4914f6cdd1dull;
  }
  unsigned char *sources[FIXTURE_COUNT];
  size_t lengths[FIXTURE_COUNT];
  for (int fixture = 0; fixture < FIXTURE_COUNT; fixture++) {
    sources[fixture] = fixture_build((Fixture)fixture, &lengths[fixture]);
  }
  long loaded = 0;
  for (long iteration = 0; iteration < iterations; iteration++) {
    int fixture = (int)random_below(FIXTURE_COUNT);
    size_t capacity = lengths[fixture] + 256;
    unsigned char *bytes = malloc(capacity);
    memcpy(bytes, sources[fixture], lengths[fixture]);
    size_t length = mutate(bytes, lengths[fixture], capacity);
    /* An exact-size copy lets AddressSanitizer see any read past the end. */
    unsigned char *exact = malloc(length ? length : 1);
    memcpy(exact, bytes, length);
    free(bytes);
    char error[256];
    ZxGltfModel *model = zx_gltf_load(exact, length, error, sizeof error);
    if (model) {
      loaded++;
      walk(model);
      zx_gltf_free(model);
    }
    free(exact);
  }
  for (int fixture = 0; fixture < FIXTURE_COUNT; fixture++) {
    free(sources[fixture]);
  }
  printf("%ld mutants, %ld loaded\n", iterations, loaded);
  return 0;
}
