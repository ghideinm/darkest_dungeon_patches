#ifndef DD_RIG_DISCOVERY_H
#define DD_RIG_DISCOVERY_H

/* Runtime skeleton & texture plan discovery across pinned skin providers,
 * official DLC, and cross-mod custom class baselines. Included by
 * skin_rig_patch.c under !DD_PATCH_SELFTEST. */
static int append_palette_files(NativeFileMatch *files, const char *origin,
                                const char *palette) {
  char directory[1024];
  if (!join_root_path(directory, sizeof(directory), origin, palette)) {
    dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
    return 0;
  }
  DIR *dir = opendir(directory);
  if (!dir)
    return errno == ENOENT;
  int valid = 1;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (!image_name(entry->d_name))
      continue;
    if (strlen(entry->d_name) >= sizeof(*files->begin)) {
      dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
      valid = 0;
      break;
    }
    size_t count = files->begin ? (size_t)(files->end - files->begin) : 0, i;
    for (i = 0; i < count; ++i)
      if (palette_path_equal(files->begin[i], entry->d_name))
        break;
    if (i < count)
      continue;
    if (!append_file_name(files, entry->d_name)) {
      valid = 0;
      break;
    }
  }
  closedir(dir);
  return valid;
}
static int disk_texture(char out[512], const char *origin,
                        const char *request) {
  if (!join_root_path(out, 512, origin, request)) {
    dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
    return -1;
  }
  struct stat info;
  if (stat(out, &info))
    return errno == ENOENT ? 0 : -1;
  return S_ISREG(info.st_mode) && info.st_size > 0 ? 1 : -1;
}
static const char *resolve_game_root(const char *known_root,
                                     DdGameRoot *lazy_root) {
  return (known_root && *known_root) ? known_root : cached_game_root(lazy_root);
}
static int pinned_texture(char out[512], const char *origin,
                          const char *request, const char *known_root,
                          DdGameRoot *lazy_root) {
  int found = *origin ? disk_texture(out, origin, request) : 0;
  if (found)
    return found;
  void *device = alternate_count ? data_device() : NULL;
  unsigned count = device ? alternate_count(device) : 0;
  if (count == UINT_MAX)
    return -1;
  /* Official DLC augments the baseline. Other user Mods must not supply
   * missing textures for a different, independently selected skin entry. */
  if (count) {
    const char *cwd = resolve_game_root(known_root, lazy_root);
    if (!*cwd)
      return -1;
    for (unsigned i = count; i-- > 0;) {
      const char *root = alternate_root(device, i);
      if (!root || !memchr(root, 0, 512))
        return -1;
      if (*root && palette_official_source(root, cwd)) {
        found = disk_texture(out, root, request);
        if (found)
          return found;
      }
    }
  }
  return disk_texture(out, "", request);
}
static int record_palette(RigPlan *plan, const char *key, const char *actual) {
  const char *slash = strrchr(actual, '/');
  if (!slash)
    return 0;
  char directory[512];
  size_t prefix = (size_t)(slash - actual);
  if (prefix > sizeof(directory) - 3) {
    dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
    return 0;
  }
  int n = snprintf(directory, sizeof(directory), ">%.*s/", (int)prefix, actual);
  if (n < 0 || (size_t)n >= sizeof(directory)) {
    dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
    return 0;
  }
  for (size_t i = 0; i < plan->count; ++i)
    if (!strcmp(plan->entries[i].key, key)) {
      if (*plan->entries[i].palette &&
          !palette_path_equal(plan->entries[i].palette, directory)) {
        dprintf(2, "DD_RIG_TEXTURE_SOURCE_CONFLICT rig=%s\n", key);
        return 0;
      }
      memcpy(plan->entries[i].palette, directory, (size_t)n + 1);
      return 1;
    }
  return 0;
}
/* A class present in the base game or official DLC retains its existing skin
 * isolation. Only a class supplied by user Mods needs a mounted Mod baseline.
 */
static int mod_class(const char *hero, void *device, unsigned roots,
                     const char *known_root, DdGameRoot *lazy_root) {
  struct stat info;
  if (!stat(hero, &info))
    return S_ISDIR(info.st_mode) ? 0 : -1;
  if (errno != ENOENT)
    return -1;
  if (roots) {
    const char *cwd = resolve_game_root(known_root, lazy_root);
    if (!*cwd)
      return -1;
    for (unsigned i = 0; i < roots; ++i) {
      const char *root = alternate_root(device, i);
      char path[1024];
      if (!root || !memchr(root, 0, 512))
        return -1;
      if (!*root || !palette_official_source(root, cwd))
        continue;
      if (!join_root_path(path, sizeof(path), root, hero)) {
        dprintf(2, "DD_RIG_PATH_REFUSED reason=too_long\n");
        return -1;
      }
      if (!stat(path, &info))
        return S_ISDIR(info.st_mode) ? 0 : -1;
      if (errno != ENOENT)
        return -1;
    }
  }
  return 1;
}
/* Enumerate names only. A broken lower-priority copy must not invalidate an
 * action already supplied by the selected skin or the game's winning Mod. */
static int append_rig_names(NativeFileMatch *files, const char *directory) {
  DIR *dir = opendir(directory);
  if (!dir)
    return errno == ENOENT;
  int valid = 1;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    size_t length = strlen(entry->d_name);
    if (length < 6 || strcmp(entry->d_name + length - 5, ".skel") ||
        strstr(entry->d_name, ".rig_vanilla.") ||
        strstr(entry->d_name, ".sprite.rig_"))
      continue;
    if (length >= sizeof(*files->begin)) {
      dprintf(2, "DD_RIG_PATH_REFUSED directory=%s file=%s reason=too_long\n",
              directory, entry->d_name);
      valid = 0;
      break;
    }
    size_t count = files->begin ? (size_t)(files->end - files->begin) : 0, i;
    for (i = 0; i < count; ++i)
      if (!strcmp(files->begin[i], entry->d_name))
        break;
    if (i == count && !append_file_name(files, entry->d_name)) {
      valid = 0;
      break;
    }
  }
  closedir(dir);
  return valid;
}
static int has_rig_leaf(const RigPlan *plan, const char *leaf) {
  for (size_t i = 0; i < plan->count; ++i) {
    const char *other = strrchr(plan->entries[i].key, '/');
    if (other && !strcmp(other + 1, leaf))
      return 1;
  }
  return 0;
}
static int rig_atlas(char atlas[512], const char *key) {
  size_t length = strlen(key);
  struct stat info;
  if (length < 6 || key[0] != '>' || strcmp(key + length - 5, ".skel") ||
      stat(key + 1, &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
      (uint64_t)info.st_size > dd_rig_file_limit())
    return 0;
  int n = snprintf(atlas, 512, "%.*s.atlas", (int)length - 6, key + 1);
  if (n < 0 || n >= 512) {
    dprintf(2, "DD_RIG_PATH_REFUSED key=%s reason=too_long\n", key);
    return 0;
  }
  return !stat(atlas, &info) && S_ISREG(info.st_mode) && info.st_size > 0;
}
/* Native path lookup is authoritative for mounted-root precedence. Directory
 * enumeration below only discovers possible names, never picks a provider. */
static int mounted_path(char out[512], void *storage, const char *request) {
  if (!full_path(storage, 1, request, out, 512))
    return 0;
  size_t length = strlen(out), suffix = strlen(request);
  if (length < suffix || (length > suffix && out[length - suffix - 1] != '/'))
    return -1;
  for (size_t i = 0; i < suffix; ++i)
    if (palette_path_char((unsigned char)out[length - suffix + i]) !=
        palette_path_char((unsigned char)request[i]))
      return -1;
  struct stat info;
  return !stat(out, &info) && S_ISREG(info.st_mode) && info.st_size > 0 ? 1
                                                                        : -1;
}
static int class_rig_layer(RigPlan *plan, const char *origin,
                           const char *relative, void *storage, void *device,
                           unsigned roots) {
  NativeFileMatch files = {0};
  char directory[1024];
  int valid = join_root_path(directory, sizeof(directory), origin ? origin : "",
                             relative);
  if (!valid)
    dprintf(2, "DD_RIG_PATH_REFUSED directory=%s reason=too_long\n", relative);
  else
    valid = append_rig_names(&files, directory);
  if (!origin) {
    for (unsigned i = 0; valid && i < roots; ++i) {
      const char *root = alternate_root(device, i);
      if (!root || !memchr(root, 0, 512)) {
        valid = 0;
        break;
      }
      if (!join_root_path(directory, sizeof(directory), root, relative)) {
        dprintf(2, "DD_RIG_PATH_REFUSED directory=%s reason=too_long\n",
                relative);
        valid = 0;
        break;
      }
      valid = append_rig_names(&files, directory);
    }
  }
  for (char (*file)[256] = files.begin; valid && file != files.end; ++file) {
    if (has_rig_leaf(plan, *file))
      continue;
    char request[512], actual[512], key[513], atlas[512];
    int too_long = !path_join(request, sizeof(request), relative, *file);
    if (!too_long) {
      if (origin)
        too_long = !join_root_path(actual, sizeof(actual), origin, request);
      else
        valid = mounted_path(actual, storage, request) == 1;
    }
    if (!too_long && valid) {
      int key_len = snprintf(key, sizeof(key), ">%s", actual);
      too_long = key_len < 0 || (size_t)key_len >= sizeof(key);
    }
    if (too_long)
      valid = 0;
    else if (valid)
      valid = rig_atlas(atlas, key) && add_rig_key(plan, key);
    if (!valid)
      dprintf(2, "DD_RIG_CLASS_FALLBACK_REFUSED action=%s directory=%s%s\n",
              *file, relative, too_long ? " reason=too_long" : "");
  }
  free(files.begin);
  return valid;
}
static int rig_from_origin(const char *key, const char *origin,
                           const char *hero) {
  char prefix[1024];
  if (!*origin || !join_root_path(prefix, sizeof(prefix), origin, hero) ||
      !path_join(prefix, sizeof(prefix), prefix, "/"))
    return 0;
  size_t length = strlen(prefix);
  if (*key != '>' || strlen(key + 1) < length)
    return 0;
  for (size_t i = 0; i < length; ++i)
    if (palette_path_char((unsigned char)key[i + 1]) !=
        palette_path_char((unsigned char)prefix[i]))
      return 0;
  return 1;
}
static int class_texture(char actual[512], const char *origin, const char *hero,
                         const char *palette, const char *page, const char *key,
                         void *storage, const SkinCatalog *catalog) {
  char request[512];
  if (!path_join(request, sizeof(request), palette, page)) {
    dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
    return -1;
  }
  int found = disk_texture(actual, origin, request);
  if (found)
    return found;
  found = mounted_path(actual, storage, request);
  if (found || !catalog)
    return found;
  /* New palette letters need not duplicate the base Mod's action images.
   * Prefer a baseline palette of the action provider, then native catalogue
   * order. Each logical candidate is still resolved by the game itself. */
  for (int pass = 0; pass < 2; ++pass)
    for (size_t i = 0; i < catalog->count; ++i) {
      const SkinSource *entry = catalog->entries + i;
      if (rig_from_origin(key, entry->origin, hero) != !pass)
        continue;
      char directory[512];
      if (!path_join(directory, sizeof(directory), entry->skin, "/anim/") ||
          !path_join(request, sizeof(request), directory, page)) {
        dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
        return -1;
      }
      found = mounted_path(actual, storage, request);
      if (found)
        return found;
    }
  return 0;
}
static int class_rig_plan(const char *skin, const char *origin,
                          const char *hero, const char *palette, void *device,
                          unsigned roots, const SkinCatalog *catalog,
                          RigPlan *plan) {
  void *storage = *(void **)(native_address(DD_STORAGE));
  char common[512];
  if (!path_join(common, sizeof(common), hero, "/anim/") ||
      !class_rig_layer(plan, origin, palette, storage, device, roots) ||
      !class_rig_layer(plan, origin, common, storage, device, roots) ||
      !class_rig_layer(plan, NULL, palette, storage, device, roots) ||
      !class_rig_layer(plan, NULL, common, storage, device, roots))
    return 0;
  /* Some custom classes put their baseline actions beside palette A (or the
   * provider's first native palette), rather than in the class-wide folder. */
  for (size_t i = 0; catalog && i < catalog->count; ++i) {
    size_t previous;
    for (previous = 0; previous < i; ++previous)
      if (!strcmp(catalog->entries[previous].origin,
                  catalog->entries[i].origin))
        break;
    if (previous != i)
      continue;
    char baseline[512];
    if (!path_join(baseline, sizeof(baseline), catalog->entries[i].skin,
                   "/anim/") ||
        !class_rig_layer(plan, NULL, baseline, storage, device, roots))
      return 0;
  }
  for (size_t i = 0; i < plan->count;) {
    RigEntry *entry = plan->entries + i;
    char atlas[512];
    AtlasPages pages = {0};
    int valid = rig_atlas(atlas, entry->key) && atlas_pages(atlas, &pages) == 1;
    size_t found = 0;
    for (size_t j = 0; valid && j < pages.count; ++j) {
      const char *page = pages.names[j];
      char actual[512], directory[513];
      int resolved = class_texture(actual, origin, hero, palette, page,
                                   entry->key, storage, catalog);
      if (resolved < 0) {
        valid = 0;
        break;
      }
      if (!resolved)
        continue;
      ++found;
      size_t length = strlen(actual), suffix = strlen(page);
      if (length < suffix) {
        valid = 0;
        break;
      }
      int dir_len = snprintf(directory, sizeof(directory), ">%.*s",
                             (int)(length - suffix), actual);
      if (dir_len < 0 || (size_t)dir_len >= sizeof(directory)) {
        dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
        valid = 0;
        break;
      }
      if (*entry->palette && !palette_path_equal(entry->palette, directory))
        valid = 0; /* A native state has one texture directory for its atlas. */
      if (valid &&
          !dd_copy(entry->palette, sizeof(entry->palette), directory)) {
        dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
        valid = 0;
      }
    }
    size_t required = pages.count;
    clear_atlas_pages(&pages);
    /* A class-wide directory can also contain effects with their own texture
     * scheme. They are not palette actions. Keep explicit skin overrides and
     * partially missing action atlases strict, rather than hiding bad files. */
    if (valid && !found && !rig_from_origin(entry->key, origin, skin)) {
      dprintf(2, "DD_RIG_CLASS_ACTION_UNUSED skin=%s rig=%s\n", skin,
              entry->key);
      memmove(entry, entry + 1, (plan->count - i - 1) * sizeof(*entry));
      --plan->count;
      continue;
    }
    valid = valid && found == required && found;
    if (!valid) {
      dprintf(2, "DD_RIG_CLASS_TEXTURE_REFUSED skin=%s rig=%s\n", skin,
              entry->key);
      return 0;
    }
    dprintf(2, "DD_RIG_CLASS_ACTION skin=%s rig=%s textures=%s\n", skin,
            entry->key, entry->palette);
    ++i;
  }
  return plan->count > 0;
}
static const Route *runtime_route(const char *skin, const char *origin,
                                  const SkinCatalog *catalog) {
  char palette[512];
  RigPlan plan = {0};
  if (strncmp(skin, "heroes/", 7))
    return NULL;
  if (strlen(skin) >= sizeof(routes[0]->skin) ||
      (origin && strlen(origin) >= sizeof(routes[0]->origin)) ||
      !path_join(palette, sizeof(palette), skin, "/anim/")) {
    dprintf(2, "DD_RIG_SOURCE_REFUSED skin=%s reason=too_long\n", skin);
    return NULL;
  }
  const char *separator = strchr(skin + 7, '/');
  if (!separator || strchr(separator + 1, '/'))
    return NULL;
  char hero[256];
  size_t hero_length = (size_t)(separator - skin);
  memcpy(hero, skin, hero_length);
  hero[hero_length] = 0;
  /* Fast path: reuse a previously resolved route matching the live catalog
   * signature so repeated panel opens and colour clicks avoid all disk I/O. */
  if (catalog && origin) {
    for (size_t i = 0; i < route_count; ++i)
      if (routes[i]->plan && routes[i]->has_catalog_signature &&
          routes[i]->catalog_signature == catalog->signature &&
          !strcmp(routes[i]->skin, skin) && !strcmp(routes[i]->origin, origin))
        return routes[i];
  }
  DdGameRoot game_root;
  game_root.state = 0;
  const char *known_root = catalog ? catalog->game_root : NULL;
  void *device = alternate_count ? data_device() : NULL;
  unsigned roots = device ? alternate_count(device) : 0;
  if (origin && *origin) {
    int custom = roots == UINT_MAX
                     ? -1
                     : mod_class(hero, device, roots, known_root, &game_root);
    if (custom < 0)
      return NULL;
    if (custom) {
      if (!class_rig_plan(skin, origin, hero, palette, device, roots, catalog,
                          &plan)) {
        free(plan.entries);
        return NULL;
      }
      goto resolved;
    }
  }
  NativeFileMatch files = {0};
  int valid = 1;
  if (!origin)
    match_files(&files, 1, palette, ".*\\.(png|PNG|tga|TGA)", 0, 0, 2);
  else {
    valid = append_palette_files(&files, origin, palette) &&
            append_palette_files(&files, "", palette) && roots != UINT_MAX;
    if (valid && roots) {
      const char *cwd = resolve_game_root(known_root, &game_root);
      if (!*cwd) {
        valid = 0;
      } else {
        for (unsigned i = roots; valid && i-- > 0;) {
          const char *root = alternate_root(device, i);
          if (!root || !memchr(root, 0, 512)) {
            valid = 0;
            break;
          }
          if (*root && palette_official_source(root, cwd))
            valid = append_palette_files(&files, root, palette);
        }
      }
    }
  }
  size_t count = 0;
  valid = valid && file_match_count(&files, &count) && count > 0;
  void *storage = *(void **)(native_address(DD_STORAGE));
  RigDirCache dir_cache = {0};
  for (size_t i = 0; valid && i < count; ++i) {
    char request[512], actual[512] = {0};
    RigPlan candidates = {0};
    const char *file = files.begin[i];
    if (!memchr(file, 0, 256) || strchr(file, '/') || strchr(file, '\\')) {
      valid = 0;
      break;
    }
    if (!path_join(request, sizeof(request), palette, file)) {
      dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
      valid = 0;
      break;
    }
    char pinned[512], explicit_key[513];
    const char *lookup = request;
    if (origin) {
      if (pinned_texture(pinned, origin, request, known_root, &game_root) !=
          1) {
        valid = 0;
        break;
      }
      int key_len = snprintf(explicit_key, sizeof(explicit_key), ">%s", pinned);
      if (key_len < 0 || (size_t)key_len >= sizeof(explicit_key)) {
        dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
        valid = 0;
        break;
      }
      lookup = explicit_key;
    }
    if (!full_path(storage, 1, lookup, actual, sizeof(actual))) {
      valid = 0;
      break;
    }
    int found = source_rigs_cached(&dir_cache, skin, file, actual, &candidates);
    if (!found && origin && roots) {
      /* Official DLC heroes and DLC-added actions keep baseline rigs under
       * their official dlc/ root rather than the base heroes/ directory. */
      const char *cwd = resolve_game_root(known_root, &game_root);
      if (!*cwd) {
        found = -1;
      } else {
        for (unsigned r = roots; !found && r-- > 0;) {
          const char *dlc = alternate_root(device, r);
          if (!dlc || !memchr(dlc, 0, 512)) {
            found = -1;
            break;
          }
          if (!*dlc || !palette_official_source(dlc, cwd))
            continue;
          char dlc_anim[512];
          if (!join_root_path(dlc_anim, sizeof(dlc_anim), dlc, hero) ||
              !path_join(dlc_anim, sizeof(dlc_anim), dlc_anim, "/anim")) {
            dprintf(2, "DD_RIG_PATH_REFUSED skin=%s reason=too_long\n", skin);
            found = -1;
            break;
          }
          found = matching_rigs_cached(&dir_cache, dlc_anim, file, &candidates);
        }
      }
    }
    if (found < 0) {
      dprintf(2, "DD_RIG_FILE_REFUSED skin=%s file=%s source=%s\n", skin, file,
              actual);
      free(candidates.entries);
      valid = 0;
      break;
    }
    if (!found) {
      dprintf(2, "DD_RIG_FILE_UNUSED skin=%s file=%s source=%s\n", skin, file,
              actual);
      free(candidates.entries);
      continue;
    }
    for (size_t j = 0; valid && j < candidates.count; ++j) {
      dprintf(2, "DD_RIG_FILE_SOURCE skin=%s file=%s source=%s rig=%s\n", skin,
              file, actual, candidates.entries[j].key);
      valid = add_rig_key(&plan, candidates.entries[j].key) &&
              record_palette(&plan, candidates.entries[j].key, actual);
    }
    free(candidates.entries);
  }
  clear_rig_dir_cache(&dir_cache);
  if (origin)
    free(files.begin);
  else
    destroy_match(&files);
  if (!valid || !plan.count) {
    dprintf(2, "DD_RIG_SOURCE_REFUSED skin=%s\n", skin);
    free(plan.entries);
    return NULL;
  }
resolved:
  sort_plan(&plan);
  for (size_t i = 0; i < route_count; ++i)
    if (!strcmp(routes[i]->skin, skin) &&
        !strcmp(routes[i]->origin, origin ? origin : "") &&
        same_plan(routes[i]->plan, &plan)) {
      if (catalog) {
        routes[i]->catalog_signature = catalog->signature;
        routes[i]->has_catalog_signature = 1;
      }
      free(plan.entries);
      return routes[i];
    }
  RigPlan *owned = malloc(sizeof(*owned));
  if (!owned) {
    free(plan.entries);
    dprintf(2, "DD_RIG_SOURCE_REFUSED skin=%s reason=allocation\n", skin);
    return NULL;
  }
  *owned = plan;
  Route value = {.catalog_signature = catalog ? catalog->signature : 0,
                 .has_catalog_signature = catalog != NULL,
                 .plan = owned};
  snprintf(value.skin, sizeof(value.skin), "%s", skin);
  snprintf(value.origin, sizeof(value.origin), "%s", origin ? origin : "");
  memcpy(value.hero, skin, (size_t)(separator - skin));
  memcpy(value.group, "runtime", sizeof("runtime"));
  Route *route = append_route(&value);
  if (!route) {
    free(owned->entries);
    free(owned);
    dprintf(2, "DD_RIG_SOURCE_REFUSED skin=%s reason=allocation\n", skin);
    return NULL;
  }
  dprintf(2,
          "DD_RIG_SOURCE_RESOLVED skin=%s source=%s resources=%zu first=%s\n",
          skin, origin && *origin ? origin : "base", plan.count,
          plan.entries[0].key);
  return route;
}

#endif
