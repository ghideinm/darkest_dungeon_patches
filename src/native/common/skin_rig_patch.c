#define _GNU_SOURCE
#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0600
#endif
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <stdarg.h>
#include <windows.h>
#else
#include "../linux/linux_patch.h"
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#endif

#include "address_profile.h"
#include "native_layout.h"
#include "palette_sources.h"
#include "patch_config.h"
#define dprintf dd_patch_log

/* Original instructions are checked before native hooks run. */
#include "rig_route_map.h"

#ifndef DD_PATCH_SELFTEST
static uintptr_t base;
static DdResolution native_symbols;
#define DD_ACTOR_SPRITE_OFFSET (native_symbols.values[DD_ACTOR_SPRITE_FIELD])
static int native_fields_valid(void) {
  if (native_symbols.values[DD_ACTOR_SPRITE_FIELD] !=
      native_symbols.values[DD_ACTOR_SPRITE_VERIFY]) {
    dprintf(2, "DD_RIG_PATCH_SKIPPED reason=actor_sprite_field_mismatch\n");
    return 0;
  }
  return 1;
}
static uintptr_t native_address(DdSymbol symbol) {
  return base + native_symbols.values[symbol];
}
static void (*original_colour)(void *, int);
static void (*original_preview)(void *, void *);
static void (*original_override)(void *, const char *);
static void *(*native_new)(const Handles *, int);
static const char *(*resource_name)(void *, const Handle *);
static void (*set_animation)(void *, const char *, int, int);
static int runtime_enabled;
static unsigned (*colour_count)(void *);
static const char *(*colour_path)(void *, unsigned);
static int preserve_palette_sources;
static void (*match_files)(NativeFileMatch *, int, const char *, const char *,
                           int, int, int);
static void (*destroy_match)(NativeFileMatch *);
static void (*match_device)(NativeFileMatch *, void *, const char *,
                            const char *, int, int, int);
static unsigned (*alternate_count)(void *);
static const void *(*alternate_root)(void *, unsigned);
static void (*match_archive)(void *, NativeFileMatch *, const char *,
                             const char *, int, int, bool);
static bool (*full_path)(void *, int, const char *, char *, unsigned);
/* C++ nontrivial Handle return uses an explicit sret pointer on this ABI. */
static void (*load_spine)(Handle *, const char *, int, const void *);
static void (*release_spine)(Handle *);
static void (*load_texture)(Handle *, const char *, unsigned);
static void *(*get_resource)(void *, const Handle *);
static _Thread_local const Route *override_route;

static void *pointer_at(const void *p, size_t offset) {
  void *v;
  memcpy(&v, (const char *)p + offset, sizeof(v));
  return v;
}
static int int_at(const void *p, size_t offset) {
  int v;
  memcpy(&v, (const char *)p + offset, 4);
  return v;
}
static void *actor_class(void *actor) {
  void *table = pointer_at(actor, 0);
  void *(*get_class)(void *) = pointer_at(table, DD_CLASS_VTABLE_OFFSET);
  return get_class(actor);
}

#include "skin_catalog.h"

/* Depends on SkinCatalog and data_device from skin_catalog.h. */
#include "rig_discovery.h"

/* Platform-specific sprite primitives provided by skin_rig_windows.h or
 * skin_rig_linux.h. */
static void discard_sprite(void *sprite);
static const char *animation_name(void *sprite);
static float platform_animation_time(void *sprite);
static int platform_has_animation(void *sprite, const char *name);
static void platform_install_actor_sprite(void *actor, void *old, void *sprite);
static void **preview_sprite_slot(void *actor);

static const Route *find_route_catalog(void *actor, int colour,
                                       SkinCatalog **io_catalog) {
  void *klass = actor_class(actor);
  if (colour < 0)
    colour = 0;
  if ((unsigned)colour >= colour_count(klass))
    return NULL;
  const char *skin = colour_path(klass, (unsigned)colour);
  if (!skin)
    return NULL;
  size_t skin_length = strlen(skin);
  while (skin_length &&
         (skin[skin_length - 1] == '/' || skin[skin_length - 1] == '\\'))
    --skin_length;
  if (runtime_enabled) {
    SkinCatalog *catalog =
        io_catalog && *io_catalog ? *io_catalog : source_catalog(klass);
    if (!catalog || (unsigned)colour >= catalog->count)
      return NULL;
    if (io_catalog)
      *io_catalog = catalog;
    colour = masked_catalog_colour(actor, catalog, colour);
    if (colour < 0 || (size_t)colour >= catalog->count)
      return NULL;
    const SkinSource *source = catalog->entries + colour;
    return runtime_route(source->skin, source->origin, catalog);
  }
  const Route *matched = NULL;
  dd_rig_lock();
  for (size_t i = 0; routes && i < route_count; ++i)
    if (routes[i] && strlen(routes[i]->skin) == skin_length &&
        !strncmp(skin, routes[i]->skin, skin_length)) {
      matched = routes[i];
      break;
    }
  dd_rig_unlock();
  return matched;
}
static const Route *find_route(void *actor, int colour) {
  return find_route_catalog(actor, colour, NULL);
}
static const Route *resource_route(const Handle *handle, const Route *scope) {
  void *manager = *(void **)(native_address(DD_RESOURCE));
  const char *name = resource_name(manager, handle);
  return route_for_name(name, scope);
}
static size_t select_handles(void *klass, const Route *route, Handles *out) {
  const Handles *all =
      (const void *)((const char *)klass + DD_CLASS_HANDLES_OFFSET);
  uintptr_t begin = (uintptr_t)all->begin, end = (uintptr_t)all->end,
            capacity = (uintptr_t)all->capacity;
  if (!begin || end < begin || capacity < end ||
      (end - begin) % sizeof(Handle) || (capacity - begin) % sizeof(Handle))
    return 0;
  size_t total = (end - begin) / sizeof(Handle);
  if (!total)
    return 0;
  out->begin = calloc(total, sizeof(*out->begin));
  if (!out->begin)
    return 0;
  out->end = out->begin;
  out->capacity = out->begin + total;
  for (const Handle *h = all->begin; h < all->end; ++h)
    if (same_group(route, resource_route(h, route)))
      *out->end++ = *h;
  return (size_t)(out->end - out->begin);
}
static void *make_sprite(void *klass, const Route *route) {
  if (route->plan) {
    size_t count = route->plan->count, loaded = 0;
    if (!count)
      return NULL;
    Handle *selected = calloc(count, sizeof(*selected));
    if (!selected) {
      dprintf(2, "DD_RIG_SPRITE_REFUSED skin=%s reason=allocation\n",
              route->skin);
      return NULL;
    }
    void *manager = *(void **)(native_address(DD_RESOURCE));
    const uint64_t empty_callback[DD_FUNCTION_WORDS]
        __attribute__((aligned(16))) = {0};
    int valid = 1;
    for (size_t i = 0; valid && i < count; ++i) {
      const char *key = route->plan->entries[i].key;
      load_spine(selected + i, key, 0, empty_callback);
      ++loaded;
      const char *registered = resource_name(manager, selected + i);
      /* Refuse native hash aliases instead of reusing another source's rig. */
      if (!registered || strcmp(registered, key)) {
        size_t key_len = strlen(key);
        if (key_len >= 256)
          dprintf(2,
                  "DD_RIG_SPRITE_REFUSED skin=%s key=%s "
                  "reason=native_key_limit len=%zu\n",
                  route->skin, key, key_len);
        valid = 0;
      } else if (!get_resource(manager, selected + i)) {
        valid = 0;
      }
    }
    Handles view = {selected, selected + loaded, selected + loaded};
    void *sprite = valid ? native_new(&view, 0) : NULL;
    for (size_t i = 0; i < loaded; ++i)
      release_spine(selected + i);
    free(selected);
    dprintf(2, "DD_RIG_RUNTIME_CREATED sprite=%p first=%s resources=%zu\n",
            sprite, route->plan->entries[0].key, loaded);
    return sprite;
  }
  Handles selected = {0};
  size_t count = select_handles(klass, route, &selected);
  void *sprite = count ? native_new(&selected, 0) : NULL;
  free(selected.begin);
  dprintf(2, "DD_RIG_CREATED sprite=%p group=%s resources=%zu\n", sprite,
          route->group, count);
  return sprite;
}
/* Keep the game's original constructor arguments as a fallback. In particular,
 * a failed custom route must never terminate the process hosting this plugin.
 */
static void *create_actor_sprite(const Handles *original, int flag, void *klass,
                                 const Route **route) {
  void *sprite = *route ? make_sprite(klass, *route) : NULL;
  if (sprite)
    return sprite;
  dprintf(2, "DD_RIG_ACTOR_FALLBACK class=%p reason=%s skin=%s\n", klass,
          *route ? "sprite_load" : "route_unavailable",
          *route ? (*route)->skin : "unknown");
  *route = NULL;
  return native_new(original, flag);
}
static int native_actor_sprite(void *actor) {
  if (!runtime_enabled)
    return 0;
  void *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  dd_rig_lock();
  const ActorSprite *entry = actor_sprite_slot_locked(actor, 0);
  int native = !entry || !entry->routed || entry->sprite != sprite;
  dd_rig_unlock();
  return native;
}
/* A pending entry remains native for preview/fallback purposes until the
 * existing colour hook has validated the route and, for a loaded actor,
 * completed the custom sprite swap. Unloaded town actors have no sprite yet;
 * they can still route their shared preview/portrait cache immediately.
 * Busy animations and transient resource failures can therefore be retried.
 */
static int late_actor_sprite(void *actor) {
  if (!runtime_enabled)
    return 0;
  void *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  int adopted = 0, limit_log = 0, result = 0;
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, 0);
  if (entry) {
    result = entry->pending && entry->sprite == sprite;
  } else if (!actor_tracking_failed) {
    if (actor_sprite_count >= DD_ACTOR_SPRITE_LIMIT) {
      if (!actor_limit_logged) {
        actor_limit_logged = 1;
        limit_log = 1;
      }
    } else {
      entry = actor_sprite_slot_locked(actor, 1);
      if (entry) {
        entry->pending = 1;
        entry->sprite = sprite;
        adopted = 1;
        result = 1;
      }
    }
  }
  dd_rig_unlock();
  if (adopted)
    dprintf(2, "DD_RIG_ACTOR_ADOPT_PENDING actor=%p sprite=%p\n", actor,
            sprite);
  else if (limit_log)
    dprintf(2, "DD_RIG_ACTOR_ADOPT_REFUSED actor=%p reason=limit limit=%zu\n",
            actor, (size_t)DD_ACTOR_SPRITE_LIMIT);
  return result;
}
static void *construct_actor_sprite(const Handles *original, int flag,
                                    void *actor, const Route **route) {
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, 1);
  if (entry) {
    entry->routed = 0;
    entry->pending = 0;
    entry->fallback_initialized = 0;
    entry->sprite = NULL;
  }
  dd_rig_unlock();
  *route =
      entry ? find_route(actor, int_at(actor, DD_ACTOR_COLOUR_OFFSET)) : NULL;
  void *sprite = create_actor_sprite(original, flag, actor_class(actor), route);
  if (entry) {
    dd_rig_lock();
    entry->sprite = sprite;
    entry->routed = sprite && *route;
    dd_rig_unlock();
  }
  return sprite;
}
static void remember_actor_sprite(void *actor, void *sprite) {
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, 0);
  if (entry) {
    entry->sprite = sprite;
    entry->routed = 1;
    entry->pending = 0;
  }
  dd_rig_unlock();
}
static int sprite_matches(void *sprite, const Route *route) {
  if (!sprite)
    return 0;
  const Handle *first = pointer_at(sprite, DD_SPRITE_STATES_BEGIN_OFFSET);
  if (!first ||
      (void *)first == pointer_at(sprite, DD_SPRITE_STATES_END_OFFSET))
    return 0;
  if (route->plan) {
    uintptr_t begin = (uintptr_t)first;
    uintptr_t end = (uintptr_t)pointer_at(sprite, DD_SPRITE_STATES_END_OFFSET);
    /* PerSpineDataState is 0x30 bytes, with its Handle at offset zero. */
    if (end < begin || (end - begin) % DD_SPINE_STATE_STRIDE ||
        (end - begin) / DD_SPINE_STATE_STRIDE != route->plan->count)
      return 0;
    void *manager = *(void **)(native_address(DD_RESOURCE));
    for (size_t i = 0; i < route->plan->count; ++i) {
      const Handle *handle = (const void *)(begin + i * DD_SPINE_STATE_STRIDE);
      const char *name = resource_name(manager, handle);
      if (!name || strcmp(name, route->plan->entries[i].key))
        return 0;
    }
    return 1;
  }
  return same_group(resource_route(first, route), route);
}
static void override_each(void *sprite, const RigPlan *plan) {
  unsigned char view[DD_SPINE_STATE_STRIDE] = {0};
  unsigned char *states = pointer_at(sprite, DD_SPRITE_STATES_BEGIN_OFFSET);
  for (size_t i = 0; i < plan->count; ++i) {
    void *begin = states + i * DD_SPINE_STATE_STRIDE;
    void *end = states + (i + 1) * DD_SPINE_STATE_STRIDE;
    /* The native loop only reads this vector pair. Operate on the original
     * PerSpineDataState so native texture ownership/refcounts stay intact. */
    memcpy(view + DD_SPRITE_STATES_BEGIN_OFFSET, &begin, sizeof(begin));
    memcpy(view + DD_SPRITE_STATES_END_OFFSET, &end, sizeof(end));
    original_override(view, plan->entries[i].palette);
  }
}
/* A skin entry owns a provider, not merely a normalized logical directory.
 * Pin every state's texture request, including baseline/DLC fallbacks, before
 * allowing the native texture loader to handle the original atlas page name. */
static void override_textures(void *sprite, const char *directory) {
  if (!runtime_enabled || !directory) {
    original_override(sprite, directory);
    return;
  }
  if (override_route && override_route->plan) {
    if (!sprite_matches(sprite, override_route)) {
      dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=wrong_sprite\n");
      return;
    }
    override_each(sprite, override_route->plan);
    dprintf(2, "DD_RIG_TEXTURES_ROUTED skin=%s source=%s resources=%zu\n",
            override_route->skin,
            *override_route->origin ? override_route->origin : "base",
            override_route->plan->count);
    return;
  }
  if (strncmp(directory, "heroes/", 7)) {
    original_override(sprite, directory);
    return;
  }
  char normalized[512];
  size_t count = 0;
  for (const char *p = directory; *p; ++p) {
    if (*p == '/' && count && normalized[count - 1] == '/')
      continue;
    if (count == sizeof(normalized) - 1) {
      dprintf(2, "DD_RIG_TEXTURE_PATH_REFUSED reason=too_long\n");
      return;
    }
    normalized[count++] = *p;
  }
  normalized[count] = 0;
  if (strcmp(directory, normalized))
    dprintf(2, "DD_RIG_TEXTURE_PATH_NORMALIZED from=%s to=%s\n", directory,
            normalized);
  original_override(sprite, normalized);
}
/* Native campaign assets cache roster portraits by colour index. Two providers
 * may publish exactly the same logical path, so resolving that path globally
 * loses the selected provider even after the actor's rig has been corrected.
 * Repair every catalogue slot, including an already populated late-load cache,
 * and transfer the new native Handle's reference to the native owning vector.
 */
static void sync_portraits_with_catalog(void *actor, SkinCatalog *catalog) {
  if (!runtime_enabled || !load_texture)
    return;
  void **slot = preview_sprite_slot(actor);
  if (!slot)
    return;
  if (!catalog)
    catalog = source_catalog(actor_class(actor));
  if (!catalog)
    return;
  const Handles *view =
      (const void *)((const char *)slot - DD_PREVIEW_PORTRAITS_DELTA);
  uintptr_t begin = (uintptr_t)view->begin, end = (uintptr_t)view->end;
  uintptr_t capacity = (uintptr_t)view->capacity;
  if (!begin || end < begin || capacity < end ||
      (end - begin) % sizeof(Handle) ||
      (end - begin) / sizeof(Handle) != catalog->count ||
      (capacity - begin) % sizeof(Handle))
    return;
  void *manager = *(void **)(native_address(DD_RESOURCE));
  if (!manager)
    return;
  DdGameRoot game_root;
  game_root.state = 0;
  for (size_t i = 0; i < catalog->count; ++i) {
    SkinSource *source = catalog->entries + i;
    if (!*source->origin)
      continue;
    char key[513] = {0};
    dd_rig_lock();
    int state = source->portrait_state;
    if (state > 0)
      memcpy(key, source->portrait_key, sizeof(key));
    dd_rig_unlock();
    if (state < 0)
      continue;
    if (state == 0) {
      const char *hero = source->skin + strlen("heroes/");
      const char *separator = strchr(hero, '/');
      char request[512], actual[512];
      if (!separator) {
        dd_rig_lock();
        source->portrait_key[0] = 0;
        source->portrait_state = -1;
        dd_rig_unlock();
        continue;
      }
      int length =
          snprintf(request, sizeof(request), "%s/%.*s_portrait_roster.png",
                   source->skin, (int)(separator - hero), hero);
      if (length < 0 || (size_t)length >= sizeof(request)) {
        dprintf(2,
                "DD_RIG_PORTRAIT_REFUSED index=%zu source=%s reason=too_long\n",
                i, source->origin);
        dd_rig_lock();
        source->portrait_key[0] = 0;
        source->portrait_state = -1;
        dd_rig_unlock();
        continue;
      }
      int found = pinned_texture(actual, source->origin, request,
                                 catalog->game_root, &game_root);
      if (found < 0)
        continue; /* Do not negative-cache transient stat or root errors. */
      if (!found) {
        dd_rig_lock();
        source->portrait_key[0] = 0;
        source->portrait_state = -1;
        dd_rig_unlock();
        continue;
      }
      int key_len = snprintf(key, sizeof(key), ">%s", actual);
      if (key_len < 0 || (size_t)key_len >= sizeof(key)) {
        dprintf(2,
                "DD_RIG_PORTRAIT_REFUSED index=%zu source=%s reason=too_long\n",
                i, source->origin);
        dd_rig_lock();
        source->portrait_key[0] = 0;
        source->portrait_state = -1;
        dd_rig_unlock();
        continue;
      }
      dd_rig_lock();
      if (source->portrait_state == 0) {
        memcpy(source->portrait_key, key, (size_t)key_len + 1);
        source->portrait_state = 1;
      } else if (source->portrait_state < 0) {
        state = -1;
      } else {
        memcpy(key, source->portrait_key, sizeof(key));
      }
      dd_rig_unlock();
      if (state < 0)
        continue;
    }
    Handle *target = view->begin + i;
    const char *name = resource_name(manager, target);
    if (name && !strcmp(name, key))
      continue;
    Handle loaded = {0, -1, NULL};
    load_texture(&loaded, key, 0);
    name = resource_name(manager, &loaded);
    if (!name || strcmp(name, key)) {
      release_spine(&loaded);
      size_t key_len = strlen(key);
      if (key_len >= 256) {
        dd_rig_lock();
        source->portrait_key[0] = 0;
        source->portrait_state = -1;
        dd_rig_unlock();
        dprintf(2,
                "DD_RIG_PORTRAIT_REFUSED index=%zu source=%s "
                "reason=native_key_limit len=%zu\n",
                i, source->origin, key_len);
      } else {
        dprintf(2, "DD_RIG_PORTRAIT_REFUSED index=%zu source=%s\n", i,
                source->origin);
      }
      continue;
    }
    Handle previous = *target;
    *target = loaded;
    release_spine(&previous);
    dprintf(2, "DD_RIG_PORTRAIT_ROUTED index=%zu skin=%s source=%s\n", i,
            source->skin, source->origin);
  }
}
static void apply_colour(void *actor, int colour, const Route *route,
                         SkinCatalog *catalog) {
  const Route *previous = override_route;
  override_route = route;
  original_colour(actor, colour);
  override_route = previous;
  if (route)
    sync_portraits_with_catalog(actor, catalog);
}
static int retry_native_actor(void *actor, int requested) {
  void *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  int current = int_at(actor, DD_ACTOR_COLOUR_OFFSET);
  dd_rig_lock();
  const ActorSprite *entry = actor_sprite_slot_locked(actor, 0);
  int retry = entry && entry->fallback_initialized && !entry->routed &&
              entry->sprite && entry->sprite == sprite && requested >= 0 &&
              requested != current;
  dd_rig_unlock();
  return retry;
}
static void apply_native_colour(void *actor, int colour) {
  apply_colour(actor, colour, NULL, NULL);
  void *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, 0);
  if (entry && !entry->routed && !entry->pending && entry->sprite &&
      entry->sprite == sprite)
    entry->fallback_initialized = 1;
  dd_rig_unlock();
}
static void apply_preview(void *panel, void *actor, const Route *route,
                          SkinCatalog *catalog) {
  if (route)
    sync_portraits_with_catalog(actor, catalog);
  const Route *previous = override_route;
  override_route = route;
  original_preview(panel, actor);
  override_route = previous;
}
static void start_animation(void *sprite, const char *name, float time) {
  const char *chosen = name && *name ? name : "idle";
  set_animation(sprite, chosen, 1, 1);
  float (*length)(void *, const char *) =
      (void *)(native_address(DD_ANIMATION_LENGTH));
  float seconds = length(sprite, chosen);
  void (*set_time)(void *, float) = (void *)(native_address(DD_SET_TIME));
  if (isfinite(time) && time >= 0 && seconds > 0)
    set_time(sprite, fmodf(time, seconds));
}
static int prepare_preview_idle(void *sprite) {
  start_animation(sprite, "idle", 0);
  if (!strcmp(animation_name(sprite), "idle"))
    return 1;
  dprintf(2, "DD_RIG_PREVIEW_REFUSED sprite=%p reason=idle_unavailable\n",
          sprite);
  return 0;
}
/* The class preview cache is shared between actors. If it last held a custom
 * sprite, restore the class's native handles before previewing a native actor.
 */
static int restore_native_preview(void **slot, void *klass) {
  void *current = *slot;
  dd_rig_lock();
  PreviewSlot *entry = preview_slot_locked(slot, 0);
  int need_restore = entry && entry->routed && entry->sprite == current;
  dd_rig_unlock();
  if (!need_restore)
    return 1;
  const Handles *handles =
      (const void *)((const char *)klass + DD_CLASS_HANDLES_OFFSET);
  void *sprite = native_new(handles, 0);
  if (!sprite)
    return 0;
  if (!prepare_preview_idle(sprite)) {
    discard_sprite(sprite);
    return 0;
  }
  void *old = *slot;
  *slot = sprite;
  dd_rig_lock();
  entry = preview_slot_locked(slot, 0);
  if (entry) {
    entry->routed = 0;
    entry->sprite = sprite;
  }
  dd_rig_unlock();
  discard_sprite(old);
  return 1;
}
static int remember_custom_preview(void **slot, void *sprite) {
  dd_rig_lock();
  PreviewSlot *entry = preview_slot_locked(slot, 1);
  if (entry) {
    entry->routed = 1;
    entry->sprite = sprite;
  }
  dd_rig_unlock();
  return entry != NULL;
}
static void change_colour(void *actor, int requested) {
  if (runtime_enabled && !runtime_actor(actor)) {
    apply_colour(actor, requested, NULL, NULL);
    return;
  }
  int late = late_actor_sprite(actor);
  int native = native_actor_sprite(actor) && !late;
  if (native && !retry_native_actor(actor, requested)) {
    apply_native_colour(actor, requested);
    return;
  }
  SkinCycle cycle = begin_skin_cycle(actor, requested);
  for (;;) {
    int colour = cycle.colour;
    const Route *route = find_route_catalog(actor, colour, &cycle.catalog);
    if (!route && cycle.remaining) {
      if (skip_skin(&cycle, "route_unavailable"))
        continue;
      break;
    }
    void *old = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
    if ((late || native) && !route) {
      apply_colour(actor, colour, NULL, cycle.catalog);
      return;
    }
    if (!route && runtime_enabled && runtime_actor(actor))
      return;
    if (!route || !old || sprite_matches(old, route)) {
      if ((late || native) && route)
        remember_actor_sprite(actor, old);
      apply_colour(actor, colour, route, cycle.catalog);
      return;
    }
    char name[256];
    snprintf(name, sizeof(name), "%s", animation_name(old));
    int stable = !strcmp(name, "idle") || !strcmp(name, "walk") ||
                 !strcmp(name, "combat") || !*name;
    int callbacks_empty = pointer_at(old, DD_SPRITE_CALLBACKS_BEGIN_OFFSET) ==
                          pointer_at(old, DD_SPRITE_CALLBACKS_END_OFFSET);
    if (!stable || !callbacks_empty) {
      dprintf(2,
              "DD_RIG_SKIN_REFUSED_BUSY actor=%p anim=%s callbacks_empty=%d\n",
              actor, name, callbacks_empty);
      return; /* keep both old skin and old rig; do not mix incompatible data */
    }
    float time = *name ? platform_animation_time(old) : 0;
    void *sprite = make_sprite(actor_class(actor), route);
    if (!sprite) {
      if (skip_skin(&cycle, "sprite_load"))
        continue;
      break;
    }
    if (!platform_has_animation(sprite, *name ? name : "idle")) {
      if (*name && strcmp(name, "idle") &&
          platform_has_animation(sprite, "idle")) {
        dprintf(2, "DD_RIG_SKIN_ANIMATION_FALLBACK actor=%p from=%s to=idle\n",
                actor, name);
        memcpy(name, "idle", sizeof("idle"));
        time = 0;
      } else {
        discard_sprite(sprite);
        dprintf(2, "DD_RIG_SKIN_REFUSED_ANIMATION actor=%p animation=%s\n",
                actor, name);
        if (skip_skin(&cycle, "animation_unavailable"))
          continue;
        break;
      }
    }
    platform_install_actor_sprite(actor, old, sprite);
    remember_actor_sprite(actor, sprite);
    apply_colour(actor, colour, route, cycle.catalog);
    start_animation(sprite, name, time);
    discard_sprite(old);
    dprintf(2,
            "DD_RIG_ACTOR_SWAP actor=%p old=%p new=%p skin=%s source=%s "
            "group=%s anim=%s\n",
            actor, old, sprite, route->skin, route->origin, route->group, name);
    return;
  }
  if (native)
    apply_native_colour(actor, requested);
}
static void change_preview(void *panel, void *actor) {
  if (runtime_enabled && !runtime_actor(actor)) {
    apply_preview(panel, actor, NULL, NULL);
    return;
  }
  if (late_actor_sprite(actor))
    change_colour(actor, int_at(actor, DD_ACTOR_COLOUR_OFFSET));
  int native = native_actor_sprite(actor);
  SkinCatalog *catalog = NULL;
  const Route *route =
      native ? NULL
             : find_route_catalog(actor, int_at(actor, DD_ACTOR_COLOUR_OFFSET),
                                  &catalog);
  if (!native && !route && runtime_enabled && runtime_actor(actor))
    return;
  if (!native && !route) {
    apply_preview(panel, actor, NULL, catalog);
    return;
  }
  void **slot = preview_sprite_slot(actor);
  if (native && slot && !restore_native_preview(slot, actor_class(actor)))
    return;
  if (route && slot && *slot) {
    if (!sprite_matches(*slot, route)) {
      void *sprite = make_sprite(actor_class(actor), route);
      if (!sprite)
        return;
      if (!prepare_preview_idle(sprite) ||
          !remember_custom_preview(slot, sprite)) {
        discard_sprite(sprite);
        return;
      }
      void *old = *slot;
      *slot = sprite;
      discard_sprite(old);
      dprintf(2, "DD_RIG_PREVIEW_SWAP actor=%p skin=%s source=%s\n", actor,
              route->skin, route->origin);
    } else {
      const char *name = animation_name(*slot);
      if ((!*name || !strcmp(name, "dead") || !strcmp(name, "death")) &&
          !prepare_preview_idle(*slot))
        return;
    }
  }
  apply_preview(panel, actor, route, catalog);
}
#ifdef DD_RIG_RUNTIME_TEST
/* Offline adapter: exercise discovery and native ownership calls with fake
 * APIs. */
void dd_runtime_test_bind(
    uintptr_t image_base,
    void (*match)(NativeFileMatch *, int, const char *, const char *, int, int,
                  int),
    void (*destroy)(NativeFileMatch *),
    bool (*resolve)(void *, int, const char *, char *, unsigned),
    void (*load)(Handle *, const char *, int, const void *),
    void (*release)(Handle *), void *(*get)(void *, const Handle *),
    void *(*create)(const Handles *, int),
    const char *(*name)(void *, const Handle *)) {
  base = image_base;
  /* Addresses inside the synthetic memory owned by this test adapter. */
  native_symbols.values[DD_STORAGE] = 0x1d744f0;
  native_symbols.values[DD_RESOURCE] = 0x31c2b58;
  clear_routes();
  clear_catalogs();
  dd_config.hide_vanilla_skins = 0;
  runtime_enabled = 0;
  preserve_palette_sources = 0;
  alternate_count = NULL;
  override_route = NULL;
  match_files = match;
  destroy_match = destroy;
  full_path = resolve;
  load_spine = load;
  release_spine = release;
  get_resource = get;
  native_new = create;
  resource_name = name;
}
void *dd_runtime_test_actor_sprite(const char *skin, const Handles *original,
                                   int flag) {
  const Route *route = runtime_route(skin, NULL, NULL);
  return create_actor_sprite(original, flag, NULL, &route);
}
const void *dd_runtime_test_route(const char *skin) {
  return runtime_route(skin, NULL, NULL);
}
int dd_runtime_test_saved_route(const void *saved, const char *skin) {
  const Route *route = saved;
  return route && !strcmp(route->skin, skin) && route->plan &&
         route->plan->count && *route->plan->entries[0].key;
}
void *dd_runtime_test_sprite(const char *skin) {
  const Route *route = runtime_route(skin, NULL, NULL);
  return route ? make_sprite(NULL, route) : NULL;
}
int dd_runtime_test_matches(void *sprite, const char *skin) {
  const Route *route = runtime_route(skin, NULL, NULL);
  return route && sprite_matches(sprite, route);
}
void *dd_runtime_test_sprite_at(const char *skin, const char *origin) {
  const Route *route = runtime_route(skin, origin, NULL);
  return route ? make_sprite(NULL, route) : NULL;
}
const char *dd_runtime_test_texture(const char *skin, const char *origin,
                                    unsigned index) {
  const Route *route = runtime_route(skin, origin, NULL);
  return route && index < route->plan->count
             ? route->plan->entries[index].palette
             : NULL;
}
void dd_runtime_test_bind_sources(
    unsigned (*count)(void *), const char *(*path)(void *, unsigned),
    void (*match)(NativeFileMatch *, void *, const char *, const char *, int,
                  int, int),
    unsigned (*roots)(void *), const void *(*root)(void *, unsigned),
    void (*archive)(void *, NativeFileMatch *, const char *, const char *, int,
                    int, bool),
    int preserve_sources) {
  colour_count = count;
  colour_path = path;
  match_device = match;
  alternate_count = roots;
  alternate_root = root;
  match_archive = archive;
  preserve_palette_sources = preserve_sources;
}
const char *dd_runtime_test_source(void *klass, unsigned index) {
  const SkinCatalog *catalog = source_catalog(klass);
  return catalog && index < catalog->count ? catalog->entries[index].origin
                                           : NULL;
}
void dd_runtime_test_hide_vanilla(int enabled) {
  dd_config.hide_vanilla_skins = enabled;
}
int dd_runtime_test_visible_colour(void *klass, int requested, int current) {
  const SkinCatalog *catalog = source_catalog(klass);
  if (!catalog || !dd_config.hide_vanilla_skins || !*catalog->game_root)
    return requested;
  return visible_catalog_colour(catalog, requested, current,
                                catalog->game_root);
}
const void *dd_runtime_test_find_route(void *actor, int colour) {
  return find_route(actor, colour);
}
void dd_runtime_test_bind_colour(void (*apply)(void *, int)) {
  original_colour = apply;
  runtime_enabled = 1;
  native_symbols.values[DD_ACTOR_SPRITE_FIELD] = 0x100;
}
void dd_runtime_test_change_colour(void *actor, int colour) {
  /* This adapter tests colour selection without constructing a physical sprite.
   */
  void *sprite = pointer_at(actor, DD_ACTOR_SPRITE_OFFSET);
  dd_rig_lock();
  ActorSprite *entry = actor_sprite_slot_locked(actor, 1);
  if (entry) {
    entry->sprite = sprite;
    entry->routed = 1;
  }
  dd_rig_unlock();
  change_colour(actor, colour);
}
const char *dd_runtime_test_actor_skin(void *actor, int colour) {
  const Route *route = find_route(actor, colour);
  return route ? route->skin : NULL;
}
#endif
#ifdef _WIN32
#include "skin_rig_windows.h"
#else
#include "../linux/skin_rig_linux.h"
#endif /* platform native hooks */
#else
static int test_map(const char *text) {
  FILE *file = fmemopen((void *)text, strlen(text), "r");
  if (!file)
    return 0;
  int result = read_routes(file);
  fclose(file);
  return result;
}
int main(int argc, char **argv) {
  if (argc == 5 && !strcmp(argv[1], "--source-rig")) {
    char directory[512];
    if (!source_rig(argv[2], argv[3], argv[4], directory))
      return 4;
    puts(directory);
    return 0;
  }
  if (!test_map("  # shared group names and prefixes across classes\n\n"
                "heroes/alpha/alpha_A vanilla common.rig_vanilla.\n"
                "heroes/alpha/alpha_B custom common.\n"
                "heroes/alpha/alpha_C vanilla common.rig_vanilla.\n"
                "heroes/beta/beta_A vanilla common.rig_vanilla.\n"
                "heroes/beta/beta_B custom common.\n"))
    return 1;
  if (route_count != 5 || route_capacity < 5 || !routes)
    return 1;
  if (same_group(routes[0], routes[3]) || !same_group(routes[0], routes[2]) ||
      route_for_name("anim/common.rig_vanilla.idle.skel", routes[4]) !=
          routes[3] ||
      route_for_name("common.idle.skel", routes[0]) != routes[1] ||
      route_for_name("heroes/alpha/anim/common.idle.skel", routes[3]) ||
      route_for_name("heroes/beta/anim/common.idle.skel", routes[3]) !=
          routes[4] ||
      route_for_name("unmapped.idle.skel", routes[0]))
    return 2;
  const char *invalid[] = {"heroes/alpha/alpha_A vanilla common. extra\n",
                           "heroes/alpha/../alpha_A vanilla common.\n",
                           "heroes/alpha/alpha_A vanilla common.\n"
                           "heroes/alpha/alpha_A custom other.\n",
                           "heroes/alpha/alpha_A vanilla common.\n"
                           "heroes/alpha/alpha_B custom common.\n",
                           "heroes/alpha/alpha_A vanilla common.\n"
                           "heroes/alpha/alpha_B vanilla other.\n"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
    if (test_map(invalid[i]))
      return 3;
  puts("RIG_SELFTEST_PASS: hero-scoped groups, longest prefixes and invalid "
       "maps");
  return 0;
}
#endif
