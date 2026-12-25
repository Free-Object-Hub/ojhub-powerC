#ifndef OJ_CACHE_H
#define OJ_CACHE_H
/* TTL-кэш в памяти (замена RamGet/RamSet).
   Direct-mapped: O(1), коллизия вытесняет старую
   запись. Для кэша это нормально: промах просто
   идёт в БД. Однопоточный. */
int cache_get(
    const char *key,
    char *
        *val); /* 1 hit (val malloc'ed), 0 miss */
void cache_set(const char *key, const char *val,
               long ttl_sec);
void cache_del(const char *key);
#endif
