/* End-to-end cycling and portrait routing for default-slot override Mods. */
#define main basic_skin_cycle_main
#include "skin_cycle_fixture.c"
#undef main

static char mod_roots[2][0x210] = {"mods/default_mod/", "mods/extra_mod/"};
static int probe_mode, directory_mode;
static unsigned char campaign[0xf00], preview_node[0x80];
static void *preview_head = campaign;
static unsigned portrait_loads, portrait_releases, previews, resolve_calls;
static int saw_case_folded_path;

static unsigned mod_root_count(void *device) {
  (void)device;
  return 2;
}
static const void *mod_root_at(void *device, unsigned index) {
  (void)device;
  assert(index < 2);
  return mod_roots[index];
}
static void base_ab(NativeFileMatch *files, void *device, const char *path,
                    const char *pattern, int details, int order, int flags) {
  (void)device;
  (void)pattern;
  (void)details;
  (void)order;
  (void)flags;
  if (!strcmp(path, "heroes/alpha/"))
    names(files, "AB", 2);
  else if (!strcmp(path, "mods/default_mod/heroes/alpha/"))
    names(files, "A", 1);
  else
    names(files, "", 0);
}
static bool default_resolve_file(void *unused, int mount, const char *path,
                                 char *out, unsigned capacity) {
  ++resolve_calls;
  if (!resolve_file(unused, mount, path, out, capacity))
    return false;
#ifdef _WIN32
  if (probe_mode) {
    char *hit = strstr(out, "alpha_A/");
    if (hit) {
      hit[6] = 'a';
      saw_case_folded_path = 1;
    }
  }
#endif
  return true;
}
static void mod_archive_files(void *archive, NativeFileMatch *files,
                              const char *path, const char *pattern,
                              int details, int order, bool include) {
  (void)path;
  (void)pattern;
  (void)details;
  (void)order;
  (void)include;
  if (archive == (void *)2) {
    names(files, "E", 1);
  } else if (probe_mode) {
    names(files, "", 0);
  } else {
    names(files, "A", 1);
  }
}
#ifndef _WIN32
static void *fixture_assets(void) { return campaign; }
#endif
static const char *portrait_name(void *manager, const Handle *handle) {
  return handle->generation < 0 ? NULL : resource(manager, handle);
}
static void portrait_load(Handle *out, const char *key, unsigned flags) {
  assert(!flags);
  ++portrait_loads;
  load(out, key, 0, NULL);
}
static void portrait_release(Handle *handle) {
  if (handle->generation >= 0 && strstr(resource(NULL, handle), ".png"))
    ++portrait_releases;
  *handle = (Handle){0, -1, NULL};
}
static void checked_preview(void *panel, void *target) {
  assert(panel == klass && target == actor);
  const Route *route = find_route(actor, int_at(actor, 0xb68));
  assert(route && sprite_matches(pointer_at(preview_node, 0x60), route));
  ++previews;
}
static void check_slot(int requested, int expected,
                       const char *expected_origin) {
  unsigned before = applied, previews_before = previews;
  change_colour(actor, requested);
  assert(applied == before + 1);
  assert(int_at(actor, 0xb68) == expected);
  const SkinCatalog *catalog = source_catalog(klass);
  assert(catalog && expected >= 0 && (size_t)expected < catalog->count);
  assert(!strcmp(catalog->entries[expected].origin, expected_origin));
  FixtureSprite *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
#ifdef _WIN32
  assert(pointer_at(sprite, 0x50) == callback_owner);
#endif
  const Route *route = find_route(actor, expected);
  assert(route && sprite_matches(sprite, route));
  assert(textured == applied);
  change_preview(klass, actor);
  assert(previews == previews_before + 1);
  assert(sprite_matches(pointer_at(preview_node, 0x60), route));
}
int main(int argc, char **argv) {
  assert(argc == 3);
  int mode = atoi(argv[1]);
  probe_mode = mode == 1;
  directory_mode = mode == 2;
  int hide = atoi(argv[2]);
  (void)basic_skin_cycle_main;
  setup_skin_cycle(0, hide);
  runtime_enabled = 1;
#ifdef _WIN32
  preserve_palette_sources = 1;
#else
  preserve_palette_sources = 0;
#endif
  total = 3;
  strcpy(paths[0], "heroes/alpha/alpha_A/");
  strcpy(paths[1], "heroes/alpha/alpha_B/");
  strcpy(paths[2], "heroes/alpha/alpha_E/");
  void *table[8] = {0};
  table[DD_CLASS_VTABLE_OFFSET / sizeof(void *)] = (void *)fixture_class;
  put_pointer(actor, 0, table);
  put_pointer(mod_roots[0], 0x200, directory_mode ? NULL : (void *)1);
  put_pointer(mod_roots[1], 0x200, (void *)2);
#ifndef _WIN32
  unsigned step = 42;
  native_symbols.values[DD_STEP_ID] = (uintptr_t)&step;
#endif
  match_device = base_ab;
  alternate_count = mod_root_count;
  alternate_root = mod_root_at;
  match_archive = mod_archive_files;
  full_path = default_resolve_file;
  original_colour = apply;
  original_preview = checked_preview;
  load_texture = portrait_load;
  release_spine = portrait_release;
  resource_name = portrait_name;
#ifdef _WIN32
  native_symbols.values[DD_PREVIEW_ROOT] = (uintptr_t)&preview_head;
  put_pointer(campaign, 8, preview_node);
#else
  (void)preview_head;
  native_symbols.values[DD_ASSETS] = (uintptr_t)fixture_assets;
  put_pointer(campaign, 0xe88, preview_node);
#endif

  int first = 0;
  memcpy(actor + 0xb68, &first, sizeof(first));
  const SkinCatalog *catalog = source_catalog(klass);
  assert(catalog && catalog->count == 3);
  assert(!strcmp(catalog->entries[0].origin, "mods/default_mod/"));
  assert(!strcmp(catalog->entries[1].origin, ""));
  assert(!strcmp(catalog->entries[2].origin, "mods/extra_mod/"));

  void *actor_sprite = new_actor_sprite(NULL, 0, actor);
  assert(actor_sprite);
  put_pointer(actor, DD_ACTOR_SPRITE_OFFSET, actor_sprite);
#ifdef _WIN32
  put_pointer(actor_sprite, 0x50, callback_owner);
#endif
  void *preview_sprite = make_sprite(klass, find_route(actor, 0));
  assert(preview_sprite);
  put_pointer(preview_node, 0x60, preview_sprite);

  Handle handles[3];
  load(handles + 0, "heroes/alpha/alpha_A/alpha_portrait_roster.png", 0, NULL);
  load(handles + 1, "heroes/alpha/alpha_B/alpha_portrait_roster.png", 0, NULL);
  load(handles + 2, "heroes/alpha/alpha_E/alpha_portrait_roster.png", 0, NULL);
  Handles view = {handles, handles + 3, handles + 3};
  memcpy(preview_node + 0x28, &view, sizeof(view));

  if (hide) {
    /* Forward and reverse cycling skip official slot 1 while keeping 0 and 2.
     */
    for (unsigned round = 0; round < 2; ++round) {
      check_slot(1, 2, "mods/extra_mod/");
      check_slot(0, 0, "mods/default_mod/");
      check_slot(2, 2, "mods/extra_mod/");
      check_slot(1, 0, "mods/default_mod/");
    }
  } else {
    /* Even with hiding disabled, overridden slot 0 remains owned by the Mod. */
    for (unsigned round = 0; round < 2; ++round) {
      check_slot(1, 1, "");
      check_slot(2, 2, "mods/extra_mod/");
      check_slot(0, 0, "mods/default_mod/");
      check_slot(2, 2, "mods/extra_mod/");
      check_slot(1, 1, "");
      check_slot(0, 0, "mods/default_mod/");
    }
  }
  assert(!strcmp(resource(NULL, handles + 0),
                 ">mods/default_mod/heroes/alpha/alpha_A/"
                 "alpha_portrait_roster.png"));
  assert(!strcmp(resource(NULL, handles + 1),
                 "heroes/alpha/alpha_B/alpha_portrait_roster.png"));
  assert(!strcmp(resource(NULL, handles + 2),
                 ">mods/extra_mod/heroes/alpha/alpha_E/"
                 "alpha_portrait_roster.png"));
  assert(portrait_loads == 2 && portrait_releases == 2);
  /* Repeated panel opens and colour clicks on warmed slots must hit cache. */
  unsigned warmed_resolves = resolve_calls;
  if (hide) {
    check_slot(1, 2, "mods/extra_mod/");
    check_slot(0, 0, "mods/default_mod/");
    change_preview(klass, actor);
  } else {
    check_slot(1, 1, "");
    check_slot(2, 2, "mods/extra_mod/");
    check_slot(0, 0, "mods/default_mod/");
    change_preview(klass, actor);
  }
  assert(resolve_calls == warmed_resolves);
#ifdef _WIN32
  assert(!probe_mode || saw_case_folded_path);
#else
  (void)saw_case_folded_path;
#endif

  for (unsigned i = 0; i < 3; ++i)
    portrait_release(handles + i);
  free(pointer_at(actor, DD_ACTOR_SPRITE_OFFSET));
  free(pointer_at(preview_node, 0x60));
  assert(made == deleted + 2);
  clear_routes();
  clear_catalogs();
  puts("DEFAULT_SLOT_MOD_OK");
  return 0;
}
