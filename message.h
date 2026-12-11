#ifndef ZIRAN_GLTF_MESSAGE_H
#define ZIRAN_GLTF_MESSAGE_H

#include <stddef.h>

/* A bounded, NUL-terminated diagnostic or metadata field. */
typedef struct {
  char *next;
  size_t remaining;
} Message;

static inline void message_byte(Message *message, char byte) {
  if (message->remaining > 1) {
    *message->next++ = byte;
    message->remaining--;
  }
}

static inline void message_write(Message *message, const char *text) {
  while (message->remaining > 1 && *text) {
    message_byte(message, *text++);
  }
}

static inline void message_unsigned(Message *message, size_t number) {
  char reverse[3 * sizeof(size_t)];
  size_t digits = 0;
  do {
    reverse[digits++] = (char)('0' + number % 10);
    number /= 10;
  } while (number);
  while (digits) {
    message_byte(message, reverse[--digits]);
  }
}

static inline void message_finish(Message *message) {
  if (message->remaining) {
    *message->next = '\0';
  }
}

#endif
