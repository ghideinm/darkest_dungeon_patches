#ifndef DD_SKIN_CATALOG_H
#define DD_SKIN_CATALOG_H

/* Per-class skin provider catalog, official-skin masking, and cycling state
 * machine. Included by skin_rig_patch.c under !DD_PATCH_SELFTEST. */
typedef struct {
  char raw[256], skin[256], origin[512];
} SkinSource;
typedef struct {
  void *klass;
  uint64_t signature;
  size_t count;
  SkinSource *entries;
} SkinCatalog;
static SkinCatalog **catalogs;
static size_t catalog_count, catalog_capacity;
#ifdef DD_RIG_RUNTIME_TEST
static void clear_catalogs(void) {
  for (size_t i = 0; i < catalog_count; ++i) {
    free(catalogs[i]->entries);
    free(catalogs[i]);
  }
  free(catalogs);
  catalogs = NULL;
  catalog_count = catalog_capacity = 0;
}
#endif

static void *data_device(void) {
  void *storage = *(void **)(native_address(DD_STORAGE));
  return storage ? pointer_at(storage, DD_STORAGE_DATA_DEVICE_OFFSET) : NULL;
}
static uint64_t hash_bytes(uint64_t hash, const void *bytes, size_t count) {
  const unsigned char *p = bytes;
  for (size_t i = 0; i < count; ++i)
    hash = (hash ^ p[i]) * UINT64_C(1099511628211);
  return hash;
}
static int add_catalog_files(SkinCatalog *catalog, size_t limit,
                             const NativeFileMatch *files, const char *hero,
                             const char *origin, const char *game_root) {
  size_t count;
  if (!file_match_count(files, &count))
    return 0;
  for (size_t i = 0; i < count; ++i) {
    const char *raw = files->begin[i];
    if (!memchr(raw, 0, 256))
      return 0;
    size_t j;
    /* Linux follows the native raw-name merge. Windows preserves each root
     * during enumeration, so its identity includes both source and name. */
    for (j = 0; j < catalog->count; ++j)
      if (!strcmp(catalog->entries[j].raw, raw) &&
          (!preserve_palette_sources ||
           !strcmp(catalog->entries[j].origin, origin)))
        break;
    if (j != catalog->count) {
      /* Linux merges identical raw names. When masking official choices,
       * route that shared index to the first (highest-priority) Mod provider.
       */
      if (dd_config.hide_vanilla_skins && !preserve_palette_sources &&
          *game_root &&
          palette_official_source(catalog->entries[j].origin, game_root) &&
          !palette_official_source(origin, game_root))
        snprintf(catalog->entries[j].origin, sizeof(catalog->entries[j].origin),
                 "%s", origin);
      continue;
    }
    if (catalog->count == limit)
      return 0;
    SkinSource *entry = catalog->entries + catalog->count++;
    snprintf(entry->raw, sizeof(entry->raw), "%s", raw);
    snprintf(entry->origin, sizeof(entry->origin), "%s", origin);
    int n = snprintf(entry->skin, sizeof(entry->skin), "%s/%s", hero, raw);
    if (n < 0 || (size_t)n >= sizeof(entry->skin))
      return 0;
    size_t length = strlen(entry->skin);
    while (length && strchr("/\\", entry->skin[length - 1]))
      entry->skin[--length] = 0;
  }
  return 1;
}
static const SkinCatalog *source_catalog(void *klass) {
  unsigned count = colour_count(klass);
  void *device = data_device();
  if (!count || !device)
    return NULL;
  const char *first = colour_path(klass, 0);
  if (!first || strncmp(first, "heroes/", 7))
    return NULL;
  const char *end = strchr(first + 7, '/');
  char hero[256], directory[512], pattern[512];
  if (!end || (size_t)(end - first) >= sizeof(hero))
    return NULL;
  memcpy(hero, first, (size_t)(end - first));
  hero[end - first] = 0;
  if (!path_join(directory, sizeof(directory), hero, "/"))
    return NULL;
#ifdef _WIN32
  int n =
      snprintf(pattern, sizeof(pattern), "(.*)%s_([A-Z])(\\\\|/)", hero + 7);
#else
  int n = snprintf(pattern, sizeof(pattern), "(.*)%s_([A-Z])(\\\\\\\\|/)",
                   hero + 7);
#endif
  if (n < 0 || (size_t)n >= sizeof(pattern))
    return NULL;
  uint64_t signature = UINT64_C(14695981039346656037);
  signature = hash_bytes(signature, &dd_config.hide_vanilla_skins,
                         sizeof(dd_config.hide_vanilla_skins));
  for (unsigned i = 0; i < count; ++i) {
    const char *path = colour_path(klass, i);
    if (!path || strnlen(path, 512) == 512)
      return NULL;
    signature = hash_bytes(signature, path, strlen(path) + 1);
  }
  unsigned roots = alternate_count(device);
  if (roots == UINT_MAX)
    return NULL;
  for (unsigned i = 0; i < roots; ++i) {
    const char *root = alternate_root(device, i);
    if (!root || !memchr(root, 0, 512))
      return NULL;
    signature = hash_bytes(signature, root, strlen(root) + 1);
    signature = hash_bytes(signature, root + DD_ALT_ROOT_ARCHIVE_OFFSET,
                           DD_ALT_ROOT_HASH_TAIL);
  }
  for (size_t i = 0; i < catalog_count; ++i)
    if (catalogs[i]->klass == klass && catalogs[i]->signature == signature)
      return catalogs[i];
  SkinCatalog catalog = {klass, signature, 0,
                         calloc(count, sizeof(SkinSource))};
  if (!catalog.entries) {
    dprintf(2, "DD_RIG_PALETTE_CATALOG_REFUSED class=%p reason=allocation\n",
            klass);
    return NULL;
  }
  NativeFileMatch files = {0};
  char game_root[4096] = {0};
  if (!getcwd(game_root, sizeof(game_root)))
    *game_root = 0;
  match_device(&files, device, directory, pattern, 0, 0, 0);
  int valid = add_catalog_files(&catalog, count, &files, hero, "", game_root);
  destroy_match(&files);
  /* IO_FindFiles enumerates the base device first, then alternate roots in
   * reverse order. Keep the origin before its duplicate-name merge loses it. */
  for (unsigned i = roots; valid && i-- > 0;) {
    const void *root = alternate_root(device, i);
    const char *origin = root;
    void *archive = pointer_at(root, DD_ALT_ROOT_ARCHIVE_OFFSET);
    void *delegate = pointer_at(root, DD_ALT_ROOT_DELEGATE_OFFSET);
    files = (NativeFileMatch){0};
    if (archive)
      match_archive(archive, &files, directory, pattern, 0, 0, false);
    else {
      char full[1024];
      if (!path_join(full, sizeof(full), origin, directory)) {
        valid = 0;
        break;
      }
      match_device(&files, delegate ? delegate : device, full, pattern, 0, 0,
                   0);
    }
    valid = add_catalog_files(&catalog, count, &files, hero, origin, game_root);
    destroy_match(&files);
  }
  if (catalog.count != count)
    valid = 0;
  for (size_t i = 0; valid && i < catalog.count; ++i) {
    char expected[512];
    n = snprintf(expected, sizeof(expected), "%s/%s/", hero,
                 catalog.entries[i].raw);
    valid = n > 0 && (size_t)n < sizeof(expected) &&
            !strcmp(expected, colour_path(klass, (unsigned)i));
  }
  if (!valid) {
    dprintf(2, "DD_RIG_PALETTE_CATALOG_REFUSED class=%p native=%u found=%zu\n",
            klass, count, catalog.count);
    free(catalog.entries);
    return NULL;
  }
  for (size_t i = 0; i < catalog.count; ++i)
    dprintf(2, "DD_RIG_PALETTE_ENTRY class=%p index=%zu skin=%s source=%s\n",
            klass, i, catalog.entries[i].skin,
            *catalog.entries[i].origin ? catalog.entries[i].origin : "base");
  if (catalog_count == SIZE_MAX) {
    free(catalog.entries);
    return NULL;
  }
  SkinCatalog **grown =
      grow_array(catalogs, &catalog_capacity, catalog_count + 1,
                 sizeof(*catalogs), dd_config.cache_initial_capacity);
  if (!grown) {
    free(catalog.entries);
    return NULL;
  }
  catalogs = grown;
  SkinCatalog *owned = malloc(sizeof(*owned));
  if (!owned) {
    free(catalog.entries);
    return NULL;
  }
  *owned = catalog;
  catalogs[catalog_count++] = owned;
  return owned;
}
static int visible_catalog_colour(const SkinCatalog *catalog, int requested,
                                  int current, const char *game_root) {
  size_t count = catalog->count;
  if (!count || count > INT_MAX)
    return requested;
  size_t index =
      requested >= 0 && (size_t)requested < count ? (size_t)requested : 0;
  int backwards = current >= 0 && (size_t)current < count && requested >= 0 &&
                  (size_t)requested < count &&
                  index == ((size_t)current + count - 1) % count;
  for (size_t checked = 0; checked < count; ++checked) {
    if (!palette_official_source(catalog->entries[index].origin, game_root))
      return (int)index;
    index = backwards ? (index ? index - 1 : count - 1) : (index + 1) % count;
  }
  return requested; /* An unmodded class retains every official choice. */
}
static int masked_catalog_colour(void *actor, const SkinCatalog *catalog,
                                 int requested) {
  if (!dd_config.hide_vanilla_skins)
    return requested;
  char game_root[4096];
  if (!getcwd(game_root, sizeof(game_root)))
    return requested;
  int selected = visible_catalog_colour(
      catalog, requested, int_at(actor, DD_ACTOR_COLOUR_OFFSET), game_root);
  if (selected != requested)
    dprintf(2, "DD_RIG_COLOUR_MASKED actor=%p requested=%d selected=%d\n",
            actor, requested, selected);
  return selected;
}
static int skin_colour(void *actor, int requested) {
  /* Keep cycling independent of masking. Preserve negative native sentinel
   * values, but normalize a caller's last+1 before resolving its skeleton. */
  unsigned count = colour_count(actor_class(actor));
  if (requested >= 0 && count && count <= INT_MAX &&
      (unsigned)requested >= count) {
    int wrapped = requested % (int)count;
    dprintf(2, "DD_RIG_COLOUR_WRAPPED actor=%p requested=%d selected=%d\n",
            actor, requested, wrapped);
    requested = wrapped;
  }
  if (!runtime_enabled || !dd_config.hide_vanilla_skins)
    return requested;
  const SkinCatalog *catalog = source_catalog(actor_class(actor));
  return catalog ? masked_catalog_colour(actor, catalog, requested) : requested;
}
static int runtime_actor(void *actor) {
  void *klass = actor_class(actor);
  if (!colour_count(klass))
    return 0;
  const char *skin = colour_path(klass, 0);
  return skin && !strncmp(skin, "heroes/", 7);
}
typedef struct {
  void *actor;
  unsigned count, remaining;
  int colour, first, direction;
} SkinCycle;
static SkinCycle begin_skin_cycle(void *actor, int requested) {
  SkinCycle cycle = {.actor = actor, .direction = 1};
  unsigned count = colour_count(actor_class(actor));
  int current = int_at(actor, DD_ACTOR_COLOUR_OFFSET);
  if (runtime_enabled && runtime_actor(actor) && requested >= 0 && count &&
      count <= INT_MAX) {
    int normalized = requested % (int)count;
    if (current >= 0 && (unsigned)current < count &&
        normalized == (current ? current - 1 : (int)count - 1))
      cycle.direction = -1;
    cycle.count = cycle.remaining = count;
  }
  cycle.colour = cycle.first = skin_colour(actor, requested);
  return cycle;
}
/* A failed candidate must not trap the next button click on the same index.
 * Skip whole skin entries, never borrow a broken entry's rig from another Mod.
 * Keep the direction and official-skin mask, and inspect at most one lap.
 */
static int skip_skin(SkinCycle *cycle, const char *reason) {
  if (!cycle->remaining)
    return 0;
  dprintf(2, "DD_RIG_SKIN_SKIPPED actor=%p colour=%d reason=%s\n", cycle->actor,
          cycle->colour, reason);
  if (--cycle->remaining) {
    int next =
        cycle->direction < 0
            ? (cycle->colour ? cycle->colour - 1 : (int)cycle->count - 1)
            : ((unsigned)cycle->colour + 1 == cycle->count ? 0
                                                           : cycle->colour + 1);
    const SkinCatalog *catalog = dd_config.hide_vanilla_skins
                                     ? source_catalog(actor_class(cycle->actor))
                                     : NULL;
    char game_root[4096];
    if (catalog && getcwd(game_root, sizeof(game_root)))
      next = visible_catalog_colour(catalog, next, cycle->colour, game_root);
    if (next != cycle->first) {
      cycle->colour = next;
      return 1;
    }
  }
  dprintf(2, "DD_RIG_SKIN_NO_USABLE_TARGET actor=%p first=%d\n", cycle->actor,
          cycle->first);
  return 0;
}

#endif
