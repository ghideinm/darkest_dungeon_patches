/* An unusable entry must not trap every later click on the same candidate. */
#define main basic_skin_cycle_main
#include "skin_cycle_fixture.c"
#undef main

static int failure, blocked = 1;
static unsigned refused_paths;
static int refuse_routes;
static bool skip_path(void *storage_arg, int mount, const char *path, char *out,
                      unsigned capacity) {
  if (refuse_routes) {
    ++refused_paths;
    return false;
  }
  return resolve_file(storage_arg, mount, path, out, capacity);
}
static int blocked_handle(const Handle *handle) {
  return blocked && strstr(resource(NULL, handle), "alpha_B/") != NULL;
}
static void *skip_get(void *manager, const Handle *handle) {
  return failure == 1 && blocked_handle(handle) ? NULL : get(manager, handle);
}
static bool skip_animation(void *sprite, const char *name) {
  return !(failure == 2 && blocked_handle(pointer_at(sprite, 0x20))) &&
         has_animation(sprite, name);
}
static float skip_length(void *sprite, const char *name) {
  return skip_animation(sprite, name) ? 2.0f : 0;
}
static void skip_colour(void *target, int colour) {
  if (pointer_at(target, DD_ACTOR_SPRITE_OFFSET))
    apply(target, colour);
  else {
    memcpy((char *)target + 0xb68, &colour, sizeof(colour));
    ++applied;
  }
}
int main(int argc, char **argv) {
  assert(argc == 3);
  int loaded = atoi(argv[1]);
  failure = atoi(argv[2]);
  int first = setup_skin_cycle(1, 1);
  assert(first == 1 && total == 4);
  get_resource = skip_get;
  full_path = skip_path;
  native_symbols.values[DD_ANIMATION_LENGTH] = (uintptr_t)skip_length;
#ifndef _WIN32
  native_symbols.values[DD_HAS_ANIMATION] = (uintptr_t)skip_animation;
#endif
  original_colour = skip_colour;
  put_pointer(actor, DD_ACTOR_SPRITE_OFFSET,
              loaded ? new_actor_sprite(NULL, 0, actor) : NULL);
  change_colour(actor, first);
  assert(!native_actor_sprite(actor));
  for (unsigned round = 0; round < 3; ++round) {
    change_colour(actor, 2); /* B is listed but cannot be loaded or animated. */
    assert(int_at(actor, 0xb68) == 3);
    change_colour(actor, 0); /* Forward wrap skips the masked official skin. */
    assert(int_at(actor, 0xb68) == 1);
  }
  change_colour(actor, 3);
  for (unsigned round = 0; round < 3; ++round) {
    change_colour(actor, 2); /* Reverse cycling must also get past B. */
    assert(int_at(actor, 0xb68) == 1);
    change_colour(actor, 0);
    assert(int_at(actor, 0xb68) == 3);
  }
  /* A failed entry must be retried after its resource becomes usable. */
  if (!failure) {
    FILE *atlas = fopen(
        "mods/one/heroes/alpha/alpha_B/anim/alpha.sprite.idle.atlas", "w");
    assert(atlas && fputs("idle.png\nsize: 8,8\n", atlas) >= 0);
    assert(!fclose(atlas));
  }
  blocked = 0;
  change_colour(actor, 2);
  assert(int_at(actor, 0xb68) == 2);
  /* If every visible route fails, stop after one lap and preserve the actor. */
  void *saved = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  unsigned before = applied;
  refuse_routes = 1;
  put_pointer(root, 0x208, (char *)manager_pointer + 1);
  change_colour(actor, 3);
  assert(refused_paths == 3 && applied == before);
  assert(int_at(actor, 0xb68) == 2);
  assert(pointer_at(actor, DD_ACTOR_SPRITE_OFFSET) == saved);
  free(pointer_at(actor, DD_ACTOR_SPRITE_OFFSET));
  assert(made == deleted + (loaded ? 1u : 0u));
  clear_routes();
  clear_catalogs();
  puts("SKIN_SKIP_OK");
  return 0;
}
