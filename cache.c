#include "cache.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SLOTS 4096 /* степень двойки */

typedef struct {
  char *key, *val;
  time_t exp;
} Slot;
static Slot slots[SLOTS];

static unsigned fnv1a(const char *s) {
  unsigned h = 2166136261u;
  for (; *s; s++) {
    h ^= (unsigned char)*s;
    h *= 16777619u;
  }
  return h;
}

static Slot *slot_for(const char *key) {
  return &slots[fnv1a(key) & (SLOTS - 1)];
}

static void slot_free(Slot *s) {
  free(s->key);
  free(s->val);
  s->key = s->val = NULL;
  s->exp = 0;
}

int cache_get(const char *key, char **val) {
  Slot *s = slot_for(key);
  if (!s->key || strcmp(s->key, key) != 0)
    return 0;
  if (s->exp && s->exp <= time(NULL)) {
    slot_free(s);
    return 0;
  }
  *val = strdup(s->val);
  return 1;
}

void cache_del(const char *key) {
  Slot *s = slot_for(key);
  if (s->key && strcmp(s->key, key) == 0)
    slot_free(s);
}

void cache_set(const char *key, const char *val,
               long ttl) {
  Slot *s = slot_for(key);
  slot_free(s);
  s->key = strdup(key);
  s->val = strdup(val);
  s->exp = ttl > 0 ? time(NULL) + ttl : 0;
}
