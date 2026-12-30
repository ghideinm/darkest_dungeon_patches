#ifndef DD_RIG_ROUTE_MAP_H
#define DD_RIG_ROUTE_MAP_H

/* Core route/rig data structures, dynamic storage helpers, atlas/skeleton
 * directory matching, and legacy DD_RIG_MAP parsing. Included by
 * skin_rig_patch.c. */
#ifdef _WIN32
static SRWLOCK dd_rig_state_lock = SRWLOCK_INIT;
static inline void dd_rig_lock(void) {
  AcquireSRWLockExclusive(&dd_rig_state_lock);
}
static inline void dd_rig_unlock(void) {
  ReleaseSRWLockExclusive(&dd_rig_state_lock);
}
#else
static pthread_mutex_t dd_rig_state_lock = PTHREAD_MUTEX_INITIALIZER;
static inline void dd_rig_lock(void) {
  (void)pthread_mutex_lock(&dd_rig_state_lock);
}
static inline void dd_rig_unlock(void) {
  (void)pthread_mutex_unlock(&dd_rig_state_lock);
}
#endif
typedef struct {
  int index, generation;
  void *cached;
} Handle;
typedef struct {
  Handle *begin, *end, *capacity;
} Handles;
typedef struct {
  char key[513], palette[512];
} RigEntry;
typedef struct {
  RigEntry *entries;
  size_t count, capacity;
} RigPlan;
typedef struct {
  char skin[256], hero[256], group[64], prefix[160];
  char origin[512];
  uint64_t catalog_signature;
  int has_catalog_signature;
  RigPlan *plan;
  int tested;
} Route;
/* Only pointer tables move on growth: active routes retain stable addresses. */
static Route **routes;
static size_t route_count, route_capacity;

static void *grow_array(void *data, size_t *capacity, size_t count,
                        size_t stride, size_t initial) {
  if (count <= *capacity)
    return data;
  size_t maximum = PTRDIFF_MAX / stride;
  if (count > maximum)
    return NULL;
  size_t next =
      *capacity ? *capacity : (initial && initial < maximum ? initial : count);
  while (next < count)
    next = next > maximum / 2 ? count : next * 2;
  void *grown = realloc(data, next * stride);
  if (grown)
    *capacity = next;
  return grown;
}
/* Constructor fallbacks are initialized by the original colour hook before an
 * explicit colour change can recover them. A tracking allocation failure
 * disables adoption of unknown actors: they might be unrecorded fallbacks.
 * Actor and preview slot states live in separate fixed-bucket hash tables so
 * reused pointer addresses cannot cross-talk between actor and preview slots.
 */
enum {
  DD_ACTOR_SPRITE_BUCKETS = 256,
  DD_ACTOR_SPRITE_LIMIT = 16384,
  DD_PREVIEW_SLOT_BUCKETS = 64,
};
typedef struct ActorSprite {
  void *actor, *sprite;
  int routed, pending, fallback_initialized;
  struct ActorSprite *next;
} ActorSprite;
typedef struct PreviewSlot {
  void **slot;
  void *sprite;
  int routed;
  struct PreviewSlot *next;
} PreviewSlot;
static ActorSprite *actor_sprites[DD_ACTOR_SPRITE_BUCKETS];
static size_t actor_sprite_count;
static PreviewSlot *preview_slots[DD_PREVIEW_SLOT_BUCKETS];
static size_t preview_slot_count;
#ifndef DD_PATCH_SELFTEST
static int actor_tracking_failed;
static int actor_limit_logged;
static size_t pointer_bucket(const void *key, size_t buckets) {
  uintptr_t value = (uintptr_t)key;
  value ^= value >> 33;
  value *= UINT64_C(0xff51afd7ed558ccd);
  value ^= value >> 33;
  return (size_t)(value & (buckets - 1));
}
static ActorSprite *actor_sprite_slot_locked(void *actor, int create) {
  size_t bucket = pointer_bucket(actor, DD_ACTOR_SPRITE_BUCKETS);
  for (ActorSprite *entry = actor_sprites[bucket]; entry; entry = entry->next)
    if (entry->actor == actor)
      return entry;
  if (!create || actor_sprite_count >= DD_ACTOR_SPRITE_LIMIT)
    return NULL;
  ActorSprite *entry = calloc(1, sizeof(*entry));
  if (entry) {
    entry->actor = actor;
    entry->next = actor_sprites[bucket];
    actor_sprites[bucket] = entry;
    ++actor_sprite_count;
  } else {
    actor_tracking_failed = 1;
  }
  return entry;
}
static inline ActorSprite *actor_sprite_slot(void *actor, int create) {
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, create);
  dd_rig_unlock();
  return entry;
}
static PreviewSlot *preview_slot_locked(void **slot, int create) {
  size_t bucket = pointer_bucket(slot, DD_PREVIEW_SLOT_BUCKETS);
  for (PreviewSlot *entry = preview_slots[bucket]; entry; entry = entry->next)
    if (entry->slot == slot)
      return entry;
  if (!create)
    return NULL;
  PreviewSlot *entry = calloc(1, sizeof(*entry));
  if (entry) {
    entry->slot = slot;
    entry->next = preview_slots[bucket];
    preview_slots[bucket] = entry;
    ++preview_slot_count;
  }
  return entry;
}
static inline PreviewSlot *preview_slot(void **slot, int create) {
  dd_rig_lock();
  PreviewSlot *entry = preview_slot_locked(slot, create);
  dd_rig_unlock();
  return entry;
}
#endif
static void clear_routes(void) {
  dd_rig_lock();
#ifndef DD_PATCH_SELFTEST
  actor_tracking_failed = 0;
  actor_limit_logged = 0;
#endif
  for (size_t i = 0; i < DD_ACTOR_SPRITE_BUCKETS; ++i) {
    ActorSprite *entry = actor_sprites[i];
    while (entry) {
      ActorSprite *next = entry->next;
      free(entry);
      entry = next;
    }
    actor_sprites[i] = NULL;
  }
  actor_sprite_count = 0;
  for (size_t i = 0; i < DD_PREVIEW_SLOT_BUCKETS; ++i) {
    PreviewSlot *entry = preview_slots[i];
    while (entry) {
      PreviewSlot *next = entry->next;
      free(entry);
      entry = next;
    }
    preview_slots[i] = NULL;
  }
  preview_slot_count = 0;
  for (size_t i = 0; i < route_count; ++i) {
    if (routes[i]->plan) {
      free(routes[i]->plan->entries);
      free(routes[i]->plan);
    }
    free(routes[i]);
  }
  free(routes);
  routes = NULL;
  route_count = route_capacity = 0;
  dd_rig_unlock();
}
static Route *append_route_locked(const Route *value) {
  if (route_count == SIZE_MAX)
    return NULL;
  Route **grown = grow_array(routes, &route_capacity, route_count + 1,
                             sizeof(*routes), dd_config.cache_initial_capacity);
  if (!grown)
    return NULL;
  routes = grown;
  Route *route = malloc(sizeof(*route));
  if (!route)
    return NULL;
  *route = *value;
  routes[route_count++] = route;
  return route;
}
static inline Route *append_route(const Route *value) {
  dd_rig_lock();
  Route *route = append_route_locked(value);
  dd_rig_unlock();
  return route;
}

static int path_join(char *out, size_t capacity, const char *a, const char *b) {
  size_t first = strlen(a), second = strlen(b);
  if (first >= capacity || second >= capacity - first)
    return 0;
  memmove(out, a, first);
  memmove(out + first, b, second + 1);
  return 1;
}
static int append_file_name(NativeFileMatch *files, const char *name) {
  size_t count, capacity;
  if (!file_match_count(files, &count) ||
      strlen(name) >= sizeof(*files->begin) || count == SIZE_MAX)
    return 0;
  capacity = files->begin ? (size_t)(files->capacity - files->begin) : 0;
  void *grown =
      grow_array(files->begin, &capacity, count + 1, sizeof(*files->begin), 16);
  if (!grown)
    return 0;
  files->begin = grown;
  files->end = files->begin + count + 1;
  files->capacity = files->begin + capacity;
  snprintf(files->begin[count], sizeof(*files->begin), "%s", name);
  return 1;
}
static int compare_names(const void *a, const void *b) { return strcmp(a, b); }
static int rig_files(const char *directory, NativeFileMatch *files) {
  DIR *dir = opendir(directory);
  if (!dir)
    return errno == ENOENT ? 0 : -1;
  int valid = 1;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    size_t n = strlen(entry->d_name);
    if (n < 6 || strcmp(entry->d_name + n - 5, ".skel"))
      continue;
    /* Copies produced by the optional legacy packager are not source rigs. */
    if (strstr(entry->d_name, ".rig_vanilla.") ||
        strstr(entry->d_name, ".sprite.rig_"))
      continue;
    char key[513], atlas[512];
    struct stat info;
    int key_len = -1, atlas_len = -1;
    if (n >= 256 ||
        (key_len = snprintf(key, sizeof(key), ">%s/%s", directory,
                            entry->d_name)) < 0 ||
        (size_t)key_len >= sizeof(key) ||
        (atlas_len = snprintf(atlas, sizeof(atlas), "%s/%.*s.atlas", directory,
                              (int)n - 5, entry->d_name)) < 0 ||
        (size_t)atlas_len >= sizeof(atlas)) {
      dprintf(2, "DD_RIG_PATH_REFUSED directory=%s file=%s reason=too_long\n",
              directory, entry->d_name);
      valid = 0;
      break;
    }
    if (stat(key + 1, &info) || !S_ISREG(info.st_mode) || info.st_size == 0 ||
        (uint64_t)info.st_size > dd_rig_file_limit() || stat(atlas, &info) ||
        !S_ISREG(info.st_mode) || info.st_size == 0 ||
        !append_file_name(files, entry->d_name)) {
      valid = 0;
      break;
    }
  }
  closedir(dir);
  size_t count;
  if (!file_match_count(files, &count))
    return -1;
  if (count && files->begin)
    qsort(files->begin, count, sizeof(*files->begin), compare_names);
  return valid ? (count ? 1 : 0) : -1;
}
static int image_name(const char *name) {
  const char *extension = strrchr(name, '.');
  return extension &&
         (!strcasecmp(extension, ".png") || !strcasecmp(extension, ".tga"));
}
typedef struct {
  char **names;
  size_t count, capacity;
} AtlasPages;
static void clear_atlas_pages(AtlasPages *pages) {
  for (size_t i = 0; i < pages->count; ++i)
    free(pages->names[i]);
  free(pages->names);
}
static int append_atlas_page(AtlasPages *pages, const char *name) {
  if (pages->count == SIZE_MAX)
    return 0;
  char **grown = grow_array(pages->names, &pages->capacity, pages->count + 1,
                            sizeof(*pages->names), 16);
  if (!grown)
    return 0;
  pages->names = grown;
  size_t length = strlen(name) + 1;
  char *owned = malloc(length);
  if (!owned)
    return 0;
  memcpy(owned, name, length);
  pages->names[pages->count++] = owned;
  return 1;
}
static int atlas_pages(const char *atlas, AtlasPages *files) {
  FILE *input = fopen(atlas, "r");
  if (!input)
    return -1;
  char line[1024], page[1024] = {0};
  int valid = 1;
  while (fgets(line, sizeof(line), input)) {
    if (!strchr(line, '\n') && !feof(input)) {
      valid = 0;
      break;
    }
    size_t length = strcspn(line, "\r\n");
    if (length >= sizeof(line)) {
      valid = 0;
      break;
    }
    line[length] = 0;
    if (*page && (!strncmp(line, "size:", 5) || !strncmp(line, "format:", 7) ||
                  !strncmp(line, "filter:", 7))) {
      if (!append_atlas_page(files, page)) {
        valid = 0;
        break;
      }
    }
    if (*line && !strchr(" \t", line[0]) && image_name(line))
      memcpy(page, line, strlen(line) + 1);
    else
      *page = 0;
  }
  valid = valid && !ferror(input) && files->count;
  fclose(input);
  return valid ? 1 : -1;
}
static int atlas_pages_use_file(const AtlasPages *pages, const char *file) {
  for (size_t i = 0; i < pages->count; ++i) {
    const char *page = pages->names[i], *leaf = strrchr(page, '/');
    if (!strcmp(leaf ? leaf + 1 : page, file))
      return 1;
  }
  return 0;
}
static int add_rig_key(RigPlan *plan, const char *key) {
  const char *leaf = strrchr(key, '/');
  if (!leaf)
    return 0;
  if (strlen(key) >= sizeof(plan->entries[0].key)) {
    dprintf(2, "DD_RIG_PATH_REFUSED key=%s reason=too_long\n", key);
    return 0;
  }
  for (size_t i = 0; i < plan->count; ++i) {
    if (!strcmp(plan->entries[i].key, key))
      return 1;
    const char *other = strrchr(plan->entries[i].key, '/');
    if (other && !strcmp(other, leaf)) {
      dprintf(2, "DD_RIG_RESOURCE_CONFLICT first=%s other=%s\n",
              plan->entries[i].key, key);
      return 0;
    }
  }
  if (plan->count == SIZE_MAX)
    return 0;
  RigEntry *grown = grow_array(plan->entries, &plan->capacity, plan->count + 1,
                               sizeof(*plan->entries), 16);
  if (!grown)
    return 0;
  plan->entries = grown;
  RigEntry *entry = plan->entries + plan->count++;
  *entry = (RigEntry){0};
  memcpy(entry->key, key, strlen(key) + 1);
  return 1;
}
static int compare_rigs(const void *a, const void *b) {
  return strcmp(((const RigEntry *)a)->key, ((const RigEntry *)b)->key);
}
static void sort_plan(RigPlan *plan) {
  if (plan->count)
    qsort(plan->entries, plan->count, sizeof(*plan->entries), compare_rigs);
}
#ifndef DD_PATCH_SELFTEST
static int same_plan(const RigPlan *a, const RigPlan *b) {
  if (!a || !b || a->count != b->count)
    return 0;
  for (size_t i = 0; i < a->count; ++i)
    if (strcmp(a->entries[i].key, b->entries[i].key) ||
        strcmp(a->entries[i].palette, b->entries[i].palette))
      return 0;
  return 1;
}
static const Route *find_cached_runtime_route(uint64_t signature,
                                              const char *skin,
                                              const char *origin) {
  const Route *found = NULL;
  dd_rig_lock();
  for (size_t i = 0; routes && i < route_count; ++i)
    if (routes[i] && routes[i]->plan && routes[i]->has_catalog_signature &&
        routes[i]->catalog_signature == signature &&
        !strcmp(routes[i]->skin, skin) && !strcmp(routes[i]->origin, origin)) {
      found = routes[i];
      break;
    }
  dd_rig_unlock();
  return found;
}
static const Route *publish_runtime_route(const char *skin, const char *origin,
                                          const char *hero, size_t hero_length,
                                          int has_signature, uint64_t signature,
                                          RigPlan *plan, int *created) {
  const char *origin_text = origin ? origin : "";
  *created = 0;
  dd_rig_lock();
  for (size_t i = 0; routes && i < route_count; ++i)
    if (routes[i] && !strcmp(routes[i]->skin, skin) &&
        !strcmp(routes[i]->origin, origin_text) &&
        same_plan(routes[i]->plan, plan)) {
      if (has_signature) {
        routes[i]->catalog_signature = signature;
        routes[i]->has_catalog_signature = 1;
      }
      const Route *existing = routes[i];
      dd_rig_unlock();
      free(plan->entries);
      plan->entries = NULL;
      return existing;
    }
  RigPlan *owned = malloc(sizeof(*owned));
  if (!owned) {
    dd_rig_unlock();
    free(plan->entries);
    plan->entries = NULL;
    return NULL;
  }
  *owned = *plan;
  Route value = {.catalog_signature = has_signature ? signature : 0,
                 .has_catalog_signature = has_signature,
                 .plan = owned};
  snprintf(value.skin, sizeof(value.skin), "%s", skin);
  snprintf(value.origin, sizeof(value.origin), "%s", origin_text);
  memcpy(value.hero, hero, hero_length);
  memcpy(value.group, "runtime", sizeof("runtime"));
  Route *route = append_route_locked(&value);
  dd_rig_unlock();
  if (!route) {
    free(owned->entries);
    free(owned);
    plan->entries = NULL;
    return NULL;
  }
  *created = 1;
  return route;
}
#endif
typedef struct {
  char key[513];
  AtlasPages pages;
} CachedRig;
typedef struct {
  char directory[512];
  int status;
  CachedRig *rigs;
  size_t count;
} CachedRigDir;
typedef struct {
  CachedRigDir *dirs;
  size_t count, capacity;
} RigDirCache;
static void clear_rig_dir_cache(RigDirCache *cache) {
  for (size_t i = 0; i < cache->count; ++i) {
    CachedRigDir *dir = cache->dirs + i;
    for (size_t j = 0; j < dir->count; ++j)
      clear_atlas_pages(&dir->rigs[j].pages);
    free(dir->rigs);
  }
  free(cache->dirs);
  *cache = (RigDirCache){0};
}
/* Parse each candidate rig directory and its .atlas files at most once per
 * runtime_route() call, turning O(textures * skeletons) I/O into O(textures +
 * skeletons) while preserving strict failure semantics. */
static const CachedRigDir *load_rig_dir(RigDirCache *cache,
                                        const char *directory) {
  for (size_t i = 0; i < cache->count; ++i)
    if (palette_path_equal(cache->dirs[i].directory, directory))
      return cache->dirs + i;
  if (strlen(directory) >= sizeof(cache->dirs[0].directory)) {
    dprintf(2, "DD_RIG_PATH_REFUSED directory=%s reason=too_long\n", directory);
    return NULL;
  }
  if (cache->count == SIZE_MAX)
    return NULL;
  CachedRigDir *grown = grow_array(cache->dirs, &cache->capacity,
                                   cache->count + 1, sizeof(*cache->dirs), 4);
  if (!grown)
    return NULL;
  cache->dirs = grown;
  CachedRigDir *dir = cache->dirs + cache->count++;
  *dir = (CachedRigDir){0};
  memcpy(dir->directory, directory, strlen(directory) + 1);
  NativeFileMatch files = {0};
  int result = rig_files(directory, &files);
  if (result != 1) {
    free(files.begin);
    dir->status = result;
    return dir;
  }
  size_t count = (size_t)(files.end - files.begin);
  dir->rigs = calloc(count, sizeof(*dir->rigs));
  if (!dir->rigs) {
    free(files.begin);
    dir->status = -1;
    return dir;
  }
  for (size_t i = 0; i < count; ++i) {
    char atlas[512], key[513];
    const char *name = files.begin[i];
    size_t length = strlen(name);
    int n = snprintf(atlas, sizeof(atlas), "%s/%.*s.atlas", directory,
                     (int)length - 5, name);
    int k = snprintf(key, sizeof(key), ">%s/%s", directory, name);
    if (n < 0 || (size_t)n >= sizeof(atlas) || k < 0 ||
        (size_t)k >= sizeof(key)) {
      dprintf(2, "DD_RIG_PATH_REFUSED directory=%s file=%s reason=too_long\n",
              directory, name);
      dir->status = -1;
      break;
    }
    CachedRig *rig = dir->rigs + dir->count;
    if (atlas_pages(atlas, &rig->pages) != 1) {
      clear_atlas_pages(&rig->pages);
      dir->status = -1;
      break;
    }
    memcpy(rig->key, key, strlen(key) + 1);
    ++dir->count;
  }
  free(files.begin);
  if (!dir->status)
    dir->status = 1;
  return dir;
}
static int matching_rigs_cached(RigDirCache *cache, const char *directory,
                                const char *file, RigPlan *plan) {
  const CachedRigDir *dir = load_rig_dir(cache, directory);
  if (!dir || dir->status < 0)
    return -1;
  if (!dir->status)
    return 0;
  for (size_t i = 0; i < dir->count; ++i) {
    if (!atlas_pages_use_file(&dir->rigs[i].pages, file))
      continue;
    if (!add_rig_key(plan, dir->rigs[i].key))
      return -1;
  }
  return plan->count ? 1 : 0;
}
/* Match each texture to its atlas and skeleton. Independent actions may come
 * from different providers, including official DLC. */
static int source_rigs_cached(RigDirCache *cache, const char *skin,
                              const char *file, const char *full,
                              RigPlan *plan) {
  char tail[512], origin[512], hero[256], candidate[512];
  if (strncmp(skin, "heroes/", 7))
    return -1;
  if (!path_join(tail, sizeof(tail), skin, "/anim/") ||
      !path_join(tail, sizeof(tail), tail, file)) {
    dprintf(2, "DD_RIG_PATH_REFUSED skin=%s file=%s reason=too_long\n", skin,
            file);
    return -1;
  }
  size_t n = strlen(full), length = strlen(tail);
  if (n < length || !palette_path_equal(full + n - length, tail))
    return -1;
  if (n - length >= sizeof(origin)) {
    dprintf(2, "DD_RIG_PATH_REFUSED skin=%s file=%s reason=too_long\n", skin,
            file);
    return -1;
  }
  memcpy(origin, full, n - length);
  origin[n - length] = 0;
  if (*origin &&
      palette_path_char((unsigned char)origin[strlen(origin) - 1]) != '/')
    return -1;
  const char *separator = strchr(skin + 7, '/');
  if (!separator || (size_t)(separator - skin) >= sizeof(hero))
    return -1;
  memcpy(hero, skin, (size_t)(separator - skin));
  hero[separator - skin] = 0;
  for (int level = 0; level < 3; ++level) {
    const char *root = level == 2 ? "" : origin;
    const char *relative = level == 0 ? skin : hero;
    char directory[512];
    if (!path_join(directory, sizeof(directory), root, relative) ||
        !path_join(candidate, sizeof(candidate), directory, "/anim")) {
      dprintf(2, "DD_RIG_PATH_REFUSED skin=%s file=%s reason=too_long\n", skin,
              file);
      return -1;
    }
    int found = matching_rigs_cached(cache, candidate, file, plan);
    if (found < 0)
      return -1; /* Broken local rigs must not silently fall through. */
    if (found)
      return 1;
  }
  return 0; /* An unrelated PNG in anim/ does not select a body skeleton. */
}
#ifdef DD_PATCH_SELFTEST
static int source_rig(const char *skin, const char *file, const char *full,
                      char out[512]) {
  RigPlan plan = {0};
  RigDirCache cache = {0};
  int found = source_rigs_cached(&cache, skin, file, full, &plan);
  clear_rig_dir_cache(&cache);
  if (found != 1 || !plan.count || !plan.entries) {
    free(plan.entries);
    return 0;
  }
  sort_plan(&plan);
  if (plan.entries[0].key[0] != '>' ||
      !dd_copy(out, 512, plan.entries[0].key + 1)) {
    free(plan.entries);
    return 0;
  }
  char *slash = strrchr(out, '/');
  if (!slash) {
    free(plan.entries);
    return 0;
  }
  *slash = 0;
  free(plan.entries);
  return 1;
}
#endif

static int same_hero(const Route *a, const Route *b) {
  return a && b && !strcmp(a->hero, b->hero);
}
static int same_group(const Route *a, const Route *b) {
  if (!a || !b)
    return 0;
  return same_hero(a, b) && !strcmp(a->group, b->group);
}
static const Route *route_for_name(const char *name, const Route *scope) {
  if (!name || !scope)
    return NULL;
  const char *hero_path = strstr(name, "heroes/");
  if (hero_path && (hero_path == name || hero_path[-1] == '/')) {
    size_t n = strlen(scope->hero);
    if (strncmp(hero_path, scope->hero, n) || hero_path[n] != '/')
      return NULL;
  }
  const char *leaf = strrchr(name, '/');
  leaf = leaf ? leaf + 1 : name;
  const Route *best = NULL;
  size_t length = 0;
  dd_rig_lock();
  for (size_t i = 0; routes && i < route_count; ++i) {
    const Route *candidate = routes[i];
    if (!candidate)
      continue;
    size_t n = strlen(candidate->prefix);
    if (same_hero(scope, candidate) && n > length &&
        !strncmp(leaf, candidate->prefix, n)) {
      best = candidate;
      length = n;
    }
  }
  dd_rig_unlock();
  return best;
}
static int valid_token(const char *text) {
  if (!((*text >= 'A' && *text <= 'Z') || (*text >= 'a' && *text <= 'z') ||
        (*text >= '0' && *text <= '9') || *text == '_'))
    return 0;
  for (const char *p = text; *p; ++p)
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
          (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '-'))
      return 0;
  return 1;
}
static int read_routes(FILE *file) {
  clear_routes();
  char line[1024];
  while (fgets(line, sizeof(line), file)) {
    if (!strchr(line, '\n') && !feof(file))
      return 0;
    const char *p = line;
    while (*p && strchr(" \t\r\n\v\f", *p))
      ++p;
    if (!*p || *p == '#')
      continue;
    Route route = {0};
    char extra;
    if (sscanf(p, "%255s %63s %159s %c", route.skin, route.group, route.prefix,
               &extra) != 3 ||
        strncmp(route.skin, "heroes/", 7) || !valid_token(route.group) ||
        !valid_token(route.prefix))
      return 0;
    char *separator = strchr(route.skin + 7, '/');
    if (!separator || !valid_token(separator + 1))
      return 0;
    size_t length = (size_t)(separator - route.skin);
    memcpy(route.hero, route.skin, length);
    if (!valid_token(route.hero + 7))
      return 0;
    dd_rig_lock();
    int duplicate = 0;
    for (size_t i = 0; routes && i < route_count; ++i) {
      if (!routes[i])
        continue;
      if (!strcmp(routes[i]->skin, route.skin)) {
        duplicate = 1;
        break;
      }
      if (same_hero(routes[i], &route) &&
          ((!strcmp(routes[i]->group, route.group) &&
            strcmp(routes[i]->prefix, route.prefix)) ||
           (!strcmp(routes[i]->prefix, route.prefix) &&
            strcmp(routes[i]->group, route.group)))) {
        duplicate = 1;
        break;
      }
    }
    int appended = !duplicate && append_route_locked(&route) != NULL;
    dd_rig_unlock();
    if (!appended)
      return 0;
  }
  dd_rig_lock();
  size_t count = route_count;
  dd_rig_unlock();
  return !ferror(file) && count > 0;
}

#endif
