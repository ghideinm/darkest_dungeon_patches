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
static void encode_jump(unsigned char *out, uintptr_t site, void *stub) {
  int64_t delta = (int64_t)(uintptr_t)stub - (int64_t)(site + 5);
  out[0] = 0xe9;
  int32_t offset = (int32_t)delta;
  memcpy(out + 1, &offset, 4);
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
  unsigned char *stubs = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
  if (stubs == MAP_FAILED) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=stub_allocation\n");
    return;
  }
  const size_t stub_offsets[] = {0, 96, 160, 224};
  for (size_t i = 0; i < site_count; ++i) {
    int64_t delta =
        (int64_t)(uintptr_t)(stubs + stub_offsets[i]) - (int64_t)(sites[i] + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) {
      dprintf(2, "DD_RIG_PATCH_SKIPPED reason=jump_range\n");
      munmap(stubs, 4096);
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
  if (mprotect(stubs, 4096, PROT_READ | PROT_EXEC)) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=stub_protection\n");
    munmap(stubs, 4096);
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
    munmap(stubs, 4096);
    return;
  }
  dprintf(2,
          "DD_RIG_PATCH_APPLIED mode=%s routes=%zu body=instance "
          "preview=selected_hero\n",
          runtime_enabled ? "runtime_source" : "map", route_count);
}

#endif
