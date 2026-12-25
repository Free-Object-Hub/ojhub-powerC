#include "ratelimit.h"
#include <stdlib.h>

/* Активных записей не больше, чем авторов за окно
 * лимита, поэтому линейного скана достаточно. */
typedef struct {
  long long key;
  time_t until;
} Ent;
static Ent *ents;
static size_t n, cap;

static void sweep(time_t now) {
  size_t j = 0;
  for (size_t i = 0; i < n; i++)
    if (ents[i].until > now)
      ents[j++] = ents[i];
  n = j;
}

int rl_limited(long long key, time_t now) {
  sweep(now);
  for (size_t i = 0; i < n; i++)
    if (ents[i].key == key)
      return 1;
  return 0;
}

void rl_mark(long long key, time_t now,
             long ttl) {
  sweep(now);
  for (size_t i = 0; i < n; i++)
    if (ents[i].key == key) {
      ents[i].until = now + ttl;
      return;
    }
  if (n == cap) {
    cap = cap ? cap * 2 : 64;
    Ent *p = realloc(ents, cap * sizeof *ents);
    if (!p)
      abort();
    ents = p;
  }
  ents[n].key = key;
  ents[n].until = now + ttl;
  n++;
}
