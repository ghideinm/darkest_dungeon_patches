#ifndef DD_SKIN_RIG_LINUX_H
#define DD_SKIN_RIG_LINUX_H

/* Linux x86-64 native sprite primitives, preview slot lookup, and LD_PRELOAD
 * hook installation. Included by skin_rig_patch.c after shared hooks. */
static void discard_sprite(void *sprite) {
  void (*destroy)(void **) = (void *)(native_address(DD_DISCARD_SPRITE));
  destroy(&sprite); /* native deferred deletion, not a foreign free */
}
static const char *animation_name(void *sprite) {
  if (!sprite || !pointer_at(sprite, DD_SPRITE_ANIMATION_OFFSET))
    return "";
  const char *(*name)(void *) = (void *)(native_address(DD_ANIMATION_NAME));
  const char *current = name(sprite);
  return current ? current : "";
}
static float platform_animation_time(void *sprite) {
  float (*get_time)(void *) = (void *)(native_address(DD_GET_TIME));
  return get_time(sprite);
}
static int platform_has_animation(void *sprite, const char *name) {
  bool (*has_animation)(void *, const char *) =
      (void *)(native_address(DD_HAS_ANIMATION));
  return has_animation(sprite, name) ? 1 : 0;
}
static void platform_install_actor_sprite(void *actor, void *old,
                                          void *sprite) {
  (void)old;
  void (*set_sprite)(void *, void *) = (void *)(native_address(DD_SET_SPRITE));
  set_sprite(actor, sprite);
  /* Exactly the same captured-Hero step callback constructed by
   * Hero::LoadAssetsInternal. */
  uint64_t callback[4] __attribute__((aligned(16))) = {
      (uintptr_t)actor, 0, native_address(DD_CALLBACK_MANAGER),
      native_address(DD_CALLBACK_INVOKER)};
  void (*add_step)(void *, unsigned, void *) =
      (void *)(native_address(DD_ADD_STEP));
  add_step(sprite, *(unsigned *)(native_address(DD_STEP_ID)), callback);
}
static void native_two_sprite_test(void *klass, const Route *scope) {
  if (scope->tested)
    return;
  const Route *a = NULL, *b = NULL;
  for (size_t i = 0; i < route_count; ++i) {
    if (!same_hero(scope, routes[i]))
      continue;
    if (!a)
      a = routes[i];
    else if (!same_group(a, routes[i])) {
      b = routes[i];
      break;
    }
  }
  if (!a || !b)
    return;
  Handles probe = {0};
  size_t first = select_handles(klass, a, &probe);
  free(probe.begin);
  probe = (Handles){0};
  size_t second = select_handles(klass, b, &probe);
  free(probe.begin);
  if (!first || !second)
    return;
  for (size_t i = 0; i < route_count; ++i)
    if (same_hero(scope, routes[i]))
      routes[i]->tested = 1;
  void *left = make_sprite(klass, a), *right = make_sprite(klass, b);
  if (left && right) {
    set_animation(left, "idle", 1, 1);
    set_animation(right, "idle", 1, 1);
    void *replacement = make_sprite(klass, b);
    int pass = replacement && left != right && replacement != right &&
               sprite_matches(left, a) && sprite_matches(right, b) &&
               sprite_matches(replacement, b);
    if (replacement) {
      set_animation(replacement, "idle", 1, 1);
      discard_sprite(replacement);
    }
    dprintf(
        2,
        "DD_RIG_TWO_SPRITE_TEST %s left=%p:%s right=%p:%s right_unchanged=%d\n",
        pass ? "PASS" : "FAIL", left, a->group, right, b->group,
        sprite_matches(right, b));
  }
  if (left)
    discard_sprite(left);
  if (right)
    discard_sprite(right);
}
static void *new_actor_sprite(const Handles *original, int flag, void *actor) {
  const Route *route;
  void *klass = actor_class(actor);
  void *sprite = construct_actor_sprite(original, flag, actor, &route);
  if (!route)
    return sprite;
  dprintf(2, "DD_RIG_ACTOR_INIT actor=%p sprite=%p skin=%s group=%s\n", actor,
          sprite, route->skin, route->group);
  if (!runtime_enabled)
    native_two_sprite_test(klass, route);
  return sprite;
}
static void **preview_sprite_slot(void *actor) {
  void *(*assets)(void) = (void *)(native_address(DD_ASSETS));
  void *campaign = assets(), *klass = actor_class(actor);
  if (!campaign)
    return NULL;
  unsigned id = (unsigned)int_at(klass, DD_CLASS_ID_OFFSET);
  void *node = pointer_at(campaign, DD_LINUX_CAMPAIGN_PREVIEW_ROOT_OFFSET);
  for (int depth = 0; node && depth < 64; ++depth) {
    unsigned key = (unsigned)int_at(node, DD_PREVIEW_NODE_KEY_OFFSET);
    if (key == id)
      return (void **)((char *)node + DD_PREVIEW_NODE_SPRITE_OFFSET);
    node = pointer_at(node, id < key ? DD_LINUX_TREE_LEFT_OFFSET
                                     : DD_LINUX_TREE_RIGHT_OFFSET);
  }
  return NULL;
}
static void jump_absolute(unsigned char *out, void *destination) {
  out[0] = 0x48;
  out[1] = 0xb8;
  uintptr_t value = (uintptr_t)destination;
  memcpy(out + 2, &value, 8);
  out[10] = 0xff;
  out[11] = 0xe0;
}
static int dd_rel32_fits(uintptr_t site, uintptr_t target) {
  if (site > UINTPTR_MAX - 5)
    return 0;
  uintptr_t next = site + 5;
  if (target >= next)
    return target - next <= (uintptr_t)INT32_MAX;
  return next - target <= (uintptr_t)INT32_MAX + 1u;
}
static void encode_jump(unsigned char *out, uintptr_t site, void *stub) {
  uint32_t offset = (uint32_t)((uintptr_t)stub - (site + 5));
  out[0] = 0xe9;
  memcpy(out + 1, &offset, 4);
}
typedef struct {
  uintptr_t start;
  uintptr_t end;
} DdAddressGap;
static int dd_near_stub_bounds(const uintptr_t *sites, size_t site_count,
                               size_t page_size, uintptr_t *out_lo,
                               uintptr_t *out_hi) {
  if (!sites || !site_count || page_size < 4096 ||
      (page_size & (page_size - 1)))
    return 0;
  const uintptr_t min_addr = 0x10000;
  const uintptr_t back_limit = (uintptr_t)INT32_MAX + 1u;
  const uintptr_t fwd_limit = (uintptr_t)INT32_MAX;
  const uintptr_t max_aligned = UINTPTR_MAX & ~(page_size - 1);
  if (min_addr > UINTPTR_MAX - (page_size - 1))
    return 0;
  uintptr_t lo = (min_addr + page_size - 1) & ~(page_size - 1);
  uintptr_t hi = max_aligned;
  for (size_t i = 0; i < site_count; ++i) {
    if (sites[i] > UINTPTR_MAX - 5)
      return 0;
    uintptr_t next = sites[i] + 5;
    uintptr_t site_lo = next > back_limit ? next - back_limit : 0;
    if (site_lo < min_addr)
      site_lo = min_addr;
    if (site_lo > UINTPTR_MAX - (page_size - 1))
      return 0;
    site_lo = (site_lo + page_size - 1) & ~(page_size - 1);
    uintptr_t site_hi = next > UINTPTR_MAX - fwd_limit - 1
                            ? max_aligned
                            : ((next + fwd_limit + 1) & ~(page_size - 1));
    if (site_lo > lo)
      lo = site_lo;
    if (site_hi < hi)
      hi = site_hi;
    if (lo >= hi)
      return 0;
  }
  *out_lo = lo;
  *out_hi = hi;
  return 1;
}
static int dd_parse_hex_uintptr(const char *text, const char **end,
                                uintptr_t *out) {
  uintptr_t value = 0;
  size_t digits = 0;
  while (*text) {
    unsigned digit;
    if (*text >= '0' && *text <= '9')
      digit = (unsigned)(*text - '0');
    else if (*text >= 'a' && *text <= 'f')
      digit = (unsigned)(*text - 'a' + 10);
    else if (*text >= 'A' && *text <= 'F')
      digit = (unsigned)(*text - 'A' + 10);
    else
      break;
    if (value > (UINTPTR_MAX - digit) / 16)
      return 0;
    value = value * 16 + digit;
    ++digits;
    ++text;
  }
  if (!digits)
    return 0;
  *end = text;
  *out = value;
  return 1;
}
static int dd_read_maps_line(FILE *file, uintptr_t *start, uintptr_t *end) {
  char prefix[64];
  size_t len = 0;
  int ch;
  while ((ch = fgetc(file)) != EOF) {
    if (ch == '\n')
      break;
    if (len + 1 < sizeof(prefix))
      prefix[len++] = (char)ch;
  }
  if (ferror(file))
    return -1;
  if (!len && ch == EOF)
    return 0;
  prefix[len] = '\0';
  const char *cursor = prefix;
  uintptr_t map_start = 0, map_end = 0;
  if (!dd_parse_hex_uintptr(cursor, &cursor, &map_start) || *cursor != '-')
    return -1;
  ++cursor;
  if (!dd_parse_hex_uintptr(cursor, &cursor, &map_end) ||
      (*cursor != ' ' && *cursor != '\t'))
    return -1;
  if (map_end < map_start)
    return -1;
  *start = map_start;
  *end = map_end;
  return 1;
}
static int dd_append_gap(DdAddressGap **gaps, size_t *count, size_t *capacity,
                         uintptr_t start, uintptr_t end, size_t page_size) {
  if (end <= start || end - start < page_size)
    return 1;
  if (*count == *capacity) {
    size_t next = *capacity ? *capacity * 2 : 32;
    if (next < *capacity || next > SIZE_MAX / sizeof(**gaps))
      return 0;
    DdAddressGap *grown = realloc(*gaps, next * sizeof(**gaps));
    if (!grown)
      return 0;
    *gaps = grown;
    *capacity = next;
  }
  (*gaps)[(*count)++] = (DdAddressGap){start, end};
  return 1;
}
static int dd_collect_free_gaps(FILE *maps, uintptr_t lo, uintptr_t hi,
                                size_t page_size, DdAddressGap **out_gaps,
                                size_t *out_count) {
  DdAddressGap *gaps = NULL;
  size_t count = 0, capacity = 0;
  uintptr_t cursor = lo;
  uintptr_t map_start = 0, map_end = 0;
  int status;
  while ((status = dd_read_maps_line(maps, &map_start, &map_end)) > 0) {
    if (map_end == map_start)
      continue;
    map_start &= ~(page_size - 1);
    if (map_end > UINTPTR_MAX - (page_size - 1))
      map_end = UINTPTR_MAX & ~(page_size - 1);
    else
      map_end = (map_end + page_size - 1) & ~(page_size - 1);
    if (map_end <= cursor)
      continue;
    if (map_start >= hi)
      break;
    if (map_start > cursor && !dd_append_gap(&gaps, &count, &capacity, cursor,
                                             map_start, page_size)) {
      free(gaps);
      return 0;
    }
    if (map_end >= hi) {
      cursor = hi;
      break;
    }
    cursor = map_end;
  }
  if (status < 0) {
    free(gaps);
    return 0;
  }
  if (cursor < hi &&
      !dd_append_gap(&gaps, &count, &capacity, cursor, hi, page_size)) {
    free(gaps);
    return 0;
  }
  *out_gaps = gaps;
  *out_count = count;
  return 1;
}
static unsigned char *dd_try_map_near_page(uintptr_t candidate, uintptr_t lo,
                                           uintptr_t hi, size_t page_size) {
  int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
  flags |= MAP_FIXED_NOREPLACE;
#endif
  void *mapped =
      mmap((void *)candidate, page_size, PROT_READ | PROT_WRITE, flags, -1, 0);
  if (mapped == MAP_FAILED)
    return NULL;
  uintptr_t actual = (uintptr_t)mapped;
  if (hi >= page_size && actual >= lo && actual <= hi - page_size &&
      (actual & (page_size - 1)) == 0)
    return (unsigned char *)mapped;
  munmap(mapped, page_size);
  return NULL;
}
static unsigned char *dd_try_gap(uintptr_t start, uintptr_t end, int downward,
                                 uintptr_t lo, uintptr_t hi, size_t page_size) {
  uintptr_t last = end - page_size;
  uintptr_t span = last - start;
  uintptr_t offset = 0;
  uintptr_t step_pages = 1;
  for (unsigned attempt = 0; attempt < 64; ++attempt) {
    uintptr_t candidate = downward ? last - offset : start + offset;
    unsigned char *page = dd_try_map_near_page(candidate, lo, hi, page_size);
    if (page)
      return page;
    if (offset == span)
      break;
    uintptr_t remaining = span - offset;
    uintptr_t step = step_pages * page_size;
    offset = step > remaining ? span : offset + step;
    if (attempt >= 15 && step_pages <= (UINTPTR_MAX / 2) / page_size)
      step_pages *= 2;
  }
  return NULL;
}
static unsigned char *dd_alloc_near_stub_from_maps(const char *maps_path,
                                                   const uintptr_t *sites,
                                                   size_t site_count,
                                                   size_t *out_size) {
  long raw_page = sysconf(_SC_PAGESIZE);
  if (raw_page < 4096 || (raw_page & (raw_page - 1)))
    return NULL;
  size_t page_size = (size_t)raw_page;
  uintptr_t lo = 0, hi = 0;
  if (!dd_near_stub_bounds(sites, site_count, page_size, &lo, &hi))
    return NULL;
  FILE *maps = fopen(maps_path, "r");
  if (!maps)
    return NULL;
  DdAddressGap *gaps = NULL;
  size_t gap_count = 0;
  int collected =
      dd_collect_free_gaps(maps, lo, hi, page_size, &gaps, &gap_count);
  fclose(maps);
  if (!collected || !gap_count) {
    free(gaps);
    return NULL;
  }
  uintptr_t anchor = sites[0] & ~(page_size - 1);
  if (anchor < lo)
    anchor = lo;
  else if (anchor > hi - page_size)
    anchor = hi - page_size;
  unsigned char *result = NULL;
  size_t up = gap_count, down_count = gap_count;
  for (size_t i = 0; i < gap_count; ++i) {
    if (gaps[i].end <= anchor)
      continue;
    if (gaps[i].start <= anchor) {
      result = dd_try_gap(anchor, gaps[i].end, 0, lo, hi, page_size);
      if (!result && gaps[i].start < anchor)
        result = dd_try_gap(gaps[i].start, anchor, 1, lo, hi, page_size);
      up = i + 1;
      down_count = i;
    } else {
      up = i;
      down_count = i;
    }
    break;
  }
  while (!result && (up < gap_count || down_count > 0)) {
    int try_down = 0;
    if (up >= gap_count) {
      try_down = 1;
    } else if (down_count > 0) {
      uintptr_t dist_up = gaps[up].start - anchor;
      uintptr_t dist_down = anchor - (gaps[down_count - 1].end - page_size);
      try_down = dist_down < dist_up;
    }
    if (try_down) {
      --down_count;
      result = dd_try_gap(gaps[down_count].start, gaps[down_count].end, 1, lo,
                          hi, page_size);
    } else {
      result = dd_try_gap(gaps[up].start, gaps[up].end, 0, lo, hi, page_size);
      ++up;
    }
  }
  free(gaps);
  if (result && out_size)
    *out_size = page_size;
  return result;
}
static unsigned char *dd_alloc_near_stub(const uintptr_t *sites,
                                         size_t site_count, size_t *out_size) {
  return dd_alloc_near_stub_from_maps("/proc/self/maps", sites, site_count,
                                      out_size);
}
__attribute__((constructor)) static void init(void) {
  const char *map = getenv("DD_RIG_MAP");
  const char *runtime = getenv("DD_RIG_RUNTIME");
  runtime_enabled = runtime && !strcmp(runtime, "1");
  if ((!map || !*map) && !runtime_enabled)
    return;
  char executable[4096];
  ssize_t n = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
  if (n <= 0 || n >= (ssize_t)sizeof(executable) - 1)
    return;
  executable[n] = 0;
  const char *name = strrchr(executable, '/');
  if (!name || strcmp(name + 1, "darkest.bin.x86_64"))
    return;
  dd_runtime_init((const void *)init);
  DdLinuxImage image = {0};
  if (!dd_linux_image(&image)) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=main_image\n");
    return;
  }
  base = image.base;
  const DdSignature *failed = NULL;
  int matches = 0;
  if (!dd_resolve_profile(image.ranges, image.count, DD_GROUP_RIG,
                          &native_symbols, &failed, &matches)) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED feature=%s matches=%d\n", failed->name,
            matches);
    return;
  }
  if (!native_fields_valid())
    return;
  dprintf(2, "DD_RIG_LAYOUT_RESOLVED actor_sprite_offset=%zx\n",
          (size_t)DD_ACTOR_SPRITE_OFFSET);
  if (!runtime_enabled) {
    if (!map || !*map)
      return;
    FILE *file = fopen(map, "r");
    if (!file) {
      dprintf(2, "DD_RIG_PATCH_SKIPPED reason=route_map\n");
      return;
    }
    int valid = read_routes(file);
    fclose(file);
    if (!valid) {
      dprintf(2, "DD_RIG_PATCH_SKIPPED reason=route_map\n");
      return;
    }
  }
  uintptr_t sites[4] = {
      native_address(DD_HOOK_NEW), native_address(DD_HOOK_COLOUR),
      native_address(DD_HOOK_PREVIEW), native_address(DD_HOOK_TEXTURE)};
  const unsigned char expected[4][10] = {
      {0xe8, 0xf7, 0x2e, 0xb7, 0xff},
      {0x41, 0x57, 0x41, 0x56, 0x53},
      {0x41, 0x56, 0x53, 0x48, 0x81, 0xec, 0x08, 0x02, 0, 0},
      {0x55, 0x41, 0x57, 0x41, 0x56}};
  size_t lengths[4] = {5, 5, 10, 5};
  size_t site_count = runtime_enabled ? 4 : 3;
  for (size_t i = 0; i < site_count; ++i)
    if (!dd_contains(image.ranges, image.count, sites[i] - base, lengths[i],
                     DD_CODE) ||
        !dd_guard((void *)sites[i], expected[i], lengths[i], sites[i],
                  native_address(DD_NATIVE_NEW))) {
      dprintf(2, "DD_RIG_PATCH_SKIPPED site=%zx\n", sites[i]);
      return;
    }
  size_t stub_size = 0;
  unsigned char *stubs = dd_alloc_near_stub(sites, site_count, &stub_size);
  if (!stubs) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=stub_allocation\n");
    return;
  }
  const size_t stub_offsets[] = {0, 96, 160, 224};
  for (size_t i = 0; i < site_count; ++i) {
    if (stub_offsets[i] >= stub_size ||
        !dd_rel32_fits(sites[i], (uintptr_t)(stubs + stub_offsets[i]))) {
      dprintf(2, "DD_RIG_PATCH_SKIPPED reason=jump_range\n");
      munmap(stubs, stub_size);
      return;
    }
  }
  /* Preserve original calling convention; RBX at this call site is the Hero. */
  memcpy(stubs, "\x48\x89\xda", 3);
  jump_absolute(stubs + 3, new_actor_sprite);
  memcpy(stubs + 64, expected[1], 5);
  jump_absolute(stubs + 69, (void *)(sites[1] + 5));
  jump_absolute(stubs + 96, change_colour);
  memcpy(stubs + 128, expected[2], 10);
  jump_absolute(stubs + 138, (void *)(sites[2] + 10));
  jump_absolute(stubs + 160, change_preview);
  if (runtime_enabled) {
    memcpy(stubs + 192, expected[3], 5);
    jump_absolute(stubs + 197, (void *)(sites[3] + 5));
    jump_absolute(stubs + 224, override_textures);
    original_override = (void *)(stubs + 192);
  }
  original_colour = (void *)(stubs + 64);
  original_preview = (void *)(stubs + 128);
  native_new = (void *)(native_address(DD_NATIVE_NEW));
  resource_name = (void *)(native_address(DD_RESOURCE_NAME));
  set_animation = (void *)(native_address(DD_SET_ANIMATION));
  match_files = (void *)(native_address(DD_MATCH_FILES));
  destroy_match = (void *)(native_address(DD_DESTROY_MATCH));
  colour_count = (void *)(native_address(DD_COLOUR_COUNT));
  colour_path = (void *)(native_address(DD_COLOUR_PATH));
  match_device = (void *)(native_address(DD_MATCH_DEVICE));
  alternate_count = (void *)(native_address(DD_ALT_COUNT));
  alternate_root = (void *)(native_address(DD_ALT_ROOT));
  match_archive = (void *)(native_address(DD_MATCH_ARCHIVE));
  full_path = (void *)(native_address(DD_FULL_PATH));
  load_spine = (void *)(native_address(DD_LOAD_SPINE));
  load_texture = (void *)(native_address(DD_LOAD_TEXTURE));
  release_spine = (void *)(native_address(DD_RELEASE_SPINE));
  get_resource = (void *)(native_address(DD_GET_RESOURCE));
  if (mprotect(stubs, stub_size, PROT_READ | PROT_EXEC)) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=stub_protection\n");
    munmap(stubs, stub_size);
    return;
  }
  unsigned char originals[4][10], replacements[4][10];
  DdMemoryPatch patches[4];
  for (size_t i = 0; i < site_count; ++i) {
    memcpy(originals[i], (void *)sites[i], lengths[i]);
    memcpy(replacements[i], originals[i], lengths[i]);
    encode_jump(replacements[i], sites[i], stubs + stub_offsets[i]);
    if (!i)
      replacements[i][0] = 0xe8;
    patches[i] =
        (DdMemoryPatch){sites[i], lengths[i], originals[i], replacements[i]};
  }
  int patch_result = dd_linux_patch(&image, patches, site_count);
  if (patch_result) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=write_preparation code=%d\n",
            patch_result);
    munmap(stubs, stub_size);
    return;
  }
  dprintf(2,
          "DD_RIG_PATCH_APPLIED mode=%s routes=%zu body=instance "
          "preview=selected_hero\n",
          runtime_enabled ? "runtime_source" : "map", route_count);
}

#endif
