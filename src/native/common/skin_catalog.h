#ifndef DD_SKIN_CATALOG_H
#define DD_SKIN_CATALOG_H

/* Per-class skin provider catalog, official-skin masking, and cycling state
 * machine. Included by skin_rig_patch.c under !DD_PATCH_SELFTEST. */
typedef struct {
  char raw[256], skin[256], origin[512];
  char portrait_key[513];
  int portrait_state; /* 0: unresolved, 1: resolved key, -1: absent/invalid */
} SkinSource;
typedef struct {
  void *klass;
  uint64_t signature;
  char game_root[4096];
  size_t count;
  SkinSource *entries;
} SkinCatalog;
static SkinCatalog **catalogs;
static size_t catalog_count, catalog_capacity;
#ifdef DD_RIG_RUNTIME_TEST
static void clear_catalogs(void) {
  dd_rig_lock();
  for (size_t i = 0; i < catalog_count; ++i) {
    free(catalogs[i]->entries);
    free(catalogs[i]);
  }
  free(catalogs);
  catalogs = NULL;
  catalog_count = catalog_capacity = 0;
  dd_rig_unlock();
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
static int join_root_path(char *out, size_t capacity, const char *root,
                          const char *relative) {
  if (!relative)
    return 0;
  if (!root || !*root)
    return path_join(out, capacity, "", relative);
  size_t first = strlen(root);
  int need_sep = root[first - 1] != '/' && root[first - 1] != '\\' &&
                 relative[0] != '/' && relative[0] != '\\';
  size_t second = strlen(relative);
  if (first >= capacity || (size_t)need_sep >= capacity - first ||
      second >= capacity - first - (size_t)need_sep)
    return 0;
  memmove(out, root, first);
  if (need_sep)
    out[first] = '/';
  memmove(out + first + (size_t)need_sep, relative, second + 1);
  return 1;
}
typedef struct {
  int state;
  char path[4096];
} DdGameRoot;
static const char *cached_game_root(DdGameRoot *root) {
  if (!root)
    return "";
  if (!root->state)
    root->state = getcwd(root->path, sizeof(root->path)) ? 1 : -1;
  return root->state > 0 ? root->path : "";
}
static int directory_exists(const char *path) {
  struct stat info;
  return !stat(path, &info) && S_ISDIR(info.st_mode);
}
static int regular_nonempty_file(const char *path) {
  struct stat info;
  return !stat(path, &info) && S_ISREG(info.st_mode) && info.st_size > 0;
}
static int skin_has_mod_assets(const char *origin, const char *skin) {
  if (!origin || !skin)
    return 0;
  char anim_rel[512], path[1024];
  if (!path_join(anim_rel, sizeof(anim_rel), skin, "/anim") ||
      !join_root_path(path, sizeof(path), origin, anim_rel))
    return 0;
  DIR *dir = opendir(path);
  if (!dir)
    return 0;
  int found = 0;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (!image_name(entry->d_name))
      continue;
    char file[1536];
    if (join_root_path(file, sizeof(file), path, entry->d_name) &&
        regular_nonempty_file(file)) {
      found = 1;
      break;
    }
  }
  closedir(dir);
  return found;
}
static int catalog_has_mod_skin(const SkinCatalog *catalog, const char *skin,
                                const char *game_root) {
  for (size_t i = 0; i < catalog->count; ++i)
    if (!palette_official_source(catalog->entries[i].origin, game_root) &&
        palette_path_equal(catalog->entries[i].skin, skin))
      return 1;
  return 0;
}
static void resolve_overridden_official_entries(SkinCatalog *catalog,
                                                void *klass, void *device,
                                                unsigned roots,
                                                const char *hero,
                                                const char *game_root) {
  if (!roots || !game_root || !*game_root || !hero ||
      strncmp(hero, "heroes/", 7))
    return;
  int need_probe = 0;
  for (size_t i = 0; i < catalog->count; ++i)
    if (palette_official_source(catalog->entries[i].origin, game_root) &&
        !catalog_has_mod_skin(catalog, catalog->entries[i].skin, game_root)) {
      need_probe = 1;
      break;
    }
  if (!need_probe)
    return;
  for (unsigned r = roots; r-- > 0;) {
    const char *origin = alternate_root(device, r);
    if (!origin || !memchr(origin, 0, 512) ||
        palette_official_source(origin, game_root))
      continue;
    char hero_dir[1024];
    if (!join_root_path(hero_dir, sizeof(hero_dir), origin, hero) ||
        !directory_exists(hero_dir))
      continue;
    int still_unresolved = 0;
    for (size_t i = 0; i < catalog->count; ++i) {
      SkinSource *entry = catalog->entries + i;
      if (!palette_official_source(entry->origin, game_root) ||
          catalog_has_mod_skin(catalog, entry->skin, game_root))
        continue;
      if (skin_has_mod_assets(origin, entry->skin)) {
        snprintf(entry->origin, sizeof(entry->origin), "%s", origin);
        dprintf(2,
                "DD_RIG_PALETTE_OVERRIDE_DETECTED class=%p index=%zu skin=%s "
                "source=%s\n",
                klass, i, entry->skin, origin);
      } else {
        still_unresolved = 1;
      }
    }
    if (!still_unresolved)
      break;
  }
}
static int add_catalog_files(SkinCatalog *catalog, size_t limit,
                             const NativeFileMatch *files, const char *hero,
                             const char *origin, const char *game_root,
                             int preserve_sources) {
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
          (!preserve_sources || !strcmp(catalog->entries[j].origin, origin)))
        break;
    if (j != catalog->count) {
      /* When entries share a single native index, always route that index to
       * the first (highest-priority) Mod provider. Skip if getcwd() failed so
       * absolute official DLC paths cannot be misclassified as Mods. */
      if (!preserve_sources && *game_root &&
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
    if (n < 0 || (size_t)n >= sizeof(entry->skin)) {
      dprintf(2, "DD_RIG_PATH_REFUSED reason=too_long\n");
      return 0;
    }
    size_t length = strlen(entry->skin);
    while (length && strchr("/\\", entry->skin[length - 1]))
      entry->skin[--length] = 0;
  }
  return 1;
}
static int build_catalog(SkinCatalog *catalog, void *klass, void *device,
                         unsigned count, unsigned roots, const char *hero,
                         const char *directory, const char *pattern,
                         const char *game_root, int preserve_sources) {
  catalog->count = 0;
  memset(catalog->entries, 0, count * sizeof(*catalog->entries));
  NativeFileMatch files = {0};
  match_device(&files, device, directory, pattern, 0, 0, 0);
  int valid = add_catalog_files(catalog, count, &files, hero, "", game_root,
                                preserve_sources);
  destroy_match(&files);
  /* IO_FindFiles enumerates the base device first, then alternate roots in
   * reverse order. Keep the origin before its duplicate-name merge loses it. */
  for (unsigned i = roots; valid && i-- > 0;) {
    const void *root = alternate_root(device, i);
    if (!root || !memchr(root, 0, 512)) {
      valid = 0;
      break;
    }
    const char *origin = root;
    void *archive = pointer_at(root, DD_ALT_ROOT_ARCHIVE_OFFSET);
    void *delegate = pointer_at(root, DD_ALT_ROOT_DELEGATE_OFFSET);
    files = (NativeFileMatch){0};
    if (archive)
      match_archive(archive, &files, directory, pattern, 0, 0, false);
    else {
      char full[1024];
      if (!join_root_path(full, sizeof(full), origin, directory)) {
        dprintf(2, "DD_RIG_PATH_REFUSED reason=too_long\n");
        valid = 0;
        break;
      }
      match_device(&files, delegate ? delegate : device, full, pattern, 0, 0,
                   0);
    }
    valid = add_catalog_files(catalog, count, &files, hero, origin, game_root,
                              preserve_sources);
    destroy_match(&files);
  }
  if (catalog->count != count)
    valid = 0;
  for (size_t i = 0; valid && i < catalog->count; ++i) {
    char expected[512];
    int n = snprintf(expected, sizeof(expected), "%s/%s/", hero,
                     catalog->entries[i].raw);
    valid = n > 0 && (size_t)n < sizeof(expected) &&
            !strcmp(expected, colour_path(klass, (unsigned)i));
  }
  return valid;
}
static SkinCatalog *source_catalog(void *klass) {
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
  DdGameRoot game_root;
  game_root.state = 0;
  const char *root_path = cached_game_root(&game_root);
  uint64_t signature = UINT64_C(14695981039346656037);
  signature = hash_bytes(signature, &dd_config.hide_vanilla_skins,
                         sizeof(dd_config.hide_vanilla_skins));
  signature = hash_bytes(signature, root_path, strlen(root_path) + 1);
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
  dd_rig_lock();
  for (size_t i = 0; catalogs && i < catalog_count; ++i)
    if (catalogs[i] && catalogs[i]->klass == klass &&
        catalogs[i]->signature == signature) {
      SkinCatalog *cached = catalogs[i];
      dd_rig_unlock();
      return cached;
    }
  dd_rig_unlock();
  SkinCatalog *owned = calloc(1, sizeof(*owned));
  if (!owned) {
    dprintf(2, "DD_RIG_PALETTE_CATALOG_REFUSED class=%p reason=allocation\n",
            klass);
    return NULL;
  }
  owned->entries = calloc(count, sizeof(SkinSource));
  if (!owned->entries) {
    dprintf(2, "DD_RIG_PALETTE_CATALOG_REFUSED class=%p reason=allocation\n",
            klass);
    free(owned);
    return NULL;
  }
  owned->klass = klass;
  owned->signature = signature;
  if (!dd_copy(owned->game_root, sizeof(owned->game_root), root_path))
    owned->game_root[0] = 0;
  int valid = build_catalog(owned, klass, device, count, roots, hero, directory,
                            pattern, root_path, preserve_palette_sources);
  if (!valid && preserve_palette_sources) {
    valid = build_catalog(owned, klass, device, count, roots, hero, directory,
                          pattern, root_path, 0);
    if (valid)
      dprintf(2, "DD_RIG_PALETTE_CATALOG_MERGED class=%p entries=%zu\n", klass,
              owned->count);
  }
  if (!valid) {
    dprintf(2, "DD_RIG_PALETTE_CATALOG_REFUSED class=%p native=%u found=%zu\n",
            klass, count, owned->count);
    free(owned->entries);
    free(owned);
    return NULL;
  }
  resolve_overridden_official_entries(owned, klass, device, roots, hero,
                                      root_path);
  for (size_t i = 0; i < owned->count; ++i)
    dprintf(2, "DD_RIG_PALETTE_ENTRY class=%p index=%zu skin=%s source=%s\n",
            klass, i, owned->entries[i].skin,
            *owned->entries[i].origin ? owned->entries[i].origin : "base");
  dd_rig_lock();
  for (size_t i = 0; catalogs && i < catalog_count; ++i)
    if (catalogs[i] && catalogs[i]->klass == klass &&
        catalogs[i]->signature == signature) {
      SkinCatalog *existing = catalogs[i];
      dd_rig_unlock();
      free(owned->entries);
      free(owned);
      return existing;
    }
  if (catalog_count == SIZE_MAX) {
    dd_rig_unlock();
    free(owned->entries);
    free(owned);
    return NULL;
  }
  SkinCatalog **grown =
      grow_array(catalogs, &catalog_capacity, catalog_count + 1,
                 sizeof(*catalogs), dd_config.cache_initial_capacity);
  if (!grown) {
    dd_rig_unlock();
    free(owned->entries);
    free(owned);
    return NULL;
  }
  catalogs = grown;
  catalogs[catalog_count++] = owned;
  dd_rig_unlock();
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
  if (!dd_config.hide_vanilla_skins || !*catalog->game_root)
    return requested;
  int selected = visible_catalog_colour(catalog, requested,
                                        int_at(actor, DD_ACTOR_COLOUR_OFFSET),
                                        catalog->game_root);
  if (selected != requested)
    dprintf(2, "DD_RIG_COLOUR_MASKED actor=%p requested=%d selected=%d\n",
            actor, requested, selected);
  return selected;
}
static int skin_colour(void *actor, int requested, SkinCatalog **out_catalog) {
  if (out_catalog)
    *out_catalog = NULL;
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
  SkinCatalog *catalog = source_catalog(actor_class(actor));
  if (out_catalog)
    *out_catalog = catalog;
  return catalog ? masked_catalog_colour(actor, catalog, requested) : requested;
}
static int runtime_actor(void *actor) {
  if (!actor || !colour_count || !colour_path)
    return 0;
  void *klass = actor_class(actor);
  if (!klass || !colour_count(klass))
    return 0;
  const char *skin = colour_path(klass, 0);
  return skin && !strncmp(skin, "heroes/", 7);
}
typedef struct {
  void *actor;
  SkinCatalog *catalog;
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
  cycle.colour = cycle.first = skin_colour(actor, requested, &cycle.catalog);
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
    if (dd_config.hide_vanilla_skins) {
      if (!cycle->catalog)
        cycle->catalog = source_catalog(actor_class(cycle->actor));
      if (cycle->catalog && *cycle->catalog->game_root)
        next = visible_catalog_colour(cycle->catalog, next, cycle->colour,
                                      cycle->catalog->game_root);
    }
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
