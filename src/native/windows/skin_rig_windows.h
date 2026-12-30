/* Included by skin_rig_patch.c after the shared source resolver. */
#include "windows_image.h"
#include "windows_patch.h"
#include "windows_profile.h"

static unsigned windows_colour_count(void *klass) {
  uintptr_t begin =
      (uintptr_t)pointer_at(klass, DD_WIN_CLASS_COLOURS_BEGIN_OFFSET);
  uintptr_t end = (uintptr_t)pointer_at(klass, DD_WIN_CLASS_COLOURS_END_OFFSET);
  if (end < begin || (end - begin) % DD_WIN_COLOUR_PATH_STRIDE ||
      (end - begin) / DD_WIN_COLOUR_PATH_STRIDE > UINT_MAX)
    return 0;
  return (unsigned)((end - begin) / DD_WIN_COLOUR_PATH_STRIDE);
}
static const char *windows_colour_path(void *klass, unsigned index) {
  return index < windows_colour_count(klass)
             ? (const char *)pointer_at(klass,
                                        DD_WIN_CLASS_COLOURS_BEGIN_OFFSET) +
                   (size_t)index * DD_WIN_COLOUR_PATH_STRIDE
             : NULL;
}
static unsigned windows_alternate_count(void *device) {
  uintptr_t begin =
      (uintptr_t)pointer_at(device, DD_WIN_DEVICE_ALTS_BEGIN_OFFSET);
  uintptr_t end = (uintptr_t)pointer_at(device, DD_WIN_DEVICE_ALTS_END_OFFSET);
  if (end < begin || (end - begin) % DD_ALT_ROOT_STRIDE ||
      (end - begin) / DD_ALT_ROOT_STRIDE >= UINT_MAX)
    return UINT_MAX;
  return (unsigned)((end - begin) / DD_ALT_ROOT_STRIDE);
}
static const void *windows_alternate_root(void *device, unsigned index) {
  return index < windows_alternate_count(device)
             ? (const char *)pointer_at(device,
                                        DD_WIN_DEVICE_ALTS_BEGIN_OFFSET) +
                   (size_t)index * DD_ALT_ROOT_STRIDE
             : NULL;
}
static void windows_match_device(NativeFileMatch *files, void *device,
                                 const char *directory, const char *pattern,
                                 int details, int order, int flags) {
  void (*find)(void *, NativeFileMatch *, const char *, const char *, int, int,
               bool) =
      pointer_at(pointer_at(device, 0), DD_WIN_DEVICE_MATCH_VTABLE_OFFSET);
  find(device, files, directory, pattern, details, order, (flags & 4) != 0);
}
static PaletteRootMatch original_find_root;
static void windows_find_root(void *storage, NativeFileMatch *files,
                              void *device, unsigned root,
                              const char *directory, const char *pattern,
                              int details, int order, int flags) {
  void (*append)(NativeFileMatch *, const void *) =
      (void *)native_address(DD_APPEND_MATCH);
  match_palette_root(original_find_root, append, destroy_match, storage, files,
                     device, root, directory, pattern, details, order, flags);
}
static void windows_match_files(NativeFileMatch *files, int mount,
                                const char *directory, const char *pattern,
                                int details, int order, int flags) {
  (void)mount;
  void *device = data_device();
  windows_match_device(files, device, directory, pattern, details, order,
                       flags);
  unsigned count = windows_alternate_count(device);
  if (count == UINT_MAX)
    return;
  void (*find_root)(void *, NativeFileMatch *, void *, unsigned, const char *,
                    const char *, int, int, int) =
      (void *)(native_address(DD_FULL_PATH));
  void *storage = *(void **)(native_address(DD_STORAGE));
  for (unsigned i = count; i-- > 0;)
    find_root(storage, files, device, i, directory, pattern, details, order,
              flags);
}
static bool windows_full_path(void *storage, int mount, const char *request,
                              char *out, unsigned capacity) {
  (void)mount;
  unsigned char info[DD_WIN_QUERY_INFO_SIZE] = {0};
  void (*query)(void *, void *, const char *, void *) =
      (void *)(native_address(DD_QUERY_FILE));
  query(storage, data_device(), request, info);
  if (!int_at(info, DD_WIN_QUERY_FOUND_OFFSET) ||
      !memchr(info + DD_WIN_QUERY_PATH_OFFSET, 0, 512))
    return false;
  const char *actual = (const char *)info + DD_WIN_QUERY_PATH_OFFSET;
  size_t len = strlen(actual);
  if (len >= capacity)
    return false;
  memcpy(out, actual, len + 1);
  for (char *p = out; *p; ++p)
    if (*p == '\\')
      *p = '/';
  return true;
}
static const char *windows_resource_name(void *manager, const Handle *handle) {
  if (!manager || handle->index < 0 || handle->generation < 0 ||
      (unsigned)handle->index >=
          (unsigned)int_at(manager, DD_WIN_RESOURCE_COUNT_OFFSET))
    return NULL;
  const char *entry =
      (const char *)pointer_at(manager, DD_WIN_RESOURCE_ENTRIES_OFFSET) +
      (size_t)handle->index * DD_WIN_RESOURCE_ENTRY_STRIDE;
  if (int_at(entry, DD_WIN_RESOURCE_GEN_OFFSET) != handle->generation ||
      !memchr(entry + DD_WIN_RESOURCE_NAME_OFFSET, 0, 256))
    return NULL;
  return entry + DD_WIN_RESOURCE_NAME_OFFSET;
}
static void windows_release_spine(Handle *handle) {
  void *manager = *(void **)(native_address(DD_RESOURCE));
  void (*release)(void *, Handle *) =
      (void *)(native_address(DD_RELEASE_SPINE));
  if (manager && handle->index >= 0 && handle->generation >= 0)
    release(manager, handle);
  *handle = (Handle){0, -1, NULL};
}
static void discard_sprite(void *sprite) {
  /* Native deferred deletion queue, also used by Hero::LoadAssetsInternal. */
  void (*append)(void *, const void *) =
      (void *)(native_address(DD_DISCARD_SPRITE));
  append((void *)(native_address(DD_DEFERRED_LIST)), &sprite);
}
static const char *animation_name(void *sprite) {
  const void *animation =
      sprite ? pointer_at(sprite, DD_SPRITE_ANIMATION_OFFSET) : NULL;
  const char *name = animation ? pointer_at(animation, 0) : NULL;
  return name ? name : "";
}
static float platform_animation_time(void *sprite) {
  unsigned index = (unsigned)int_at(sprite, DD_SPRITE_ACTIVE_INDEX_OFFSET);
  const char *first = pointer_at(sprite, DD_SPRITE_STATES_BEGIN_OFFSET);
  const char *end = pointer_at(sprite, DD_SPRITE_STATES_END_OFFSET);
  if (!first || end < first ||
      index >= (size_t)(end - first) / DD_SPINE_STATE_STRIDE)
    return 0;
  void *state = pointer_at(first + (size_t)index * DD_SPINE_STATE_STRIDE,
                           DD_WIN_SPINE_STATE_TRACK_OFFSET);
  void *tracks = state ? pointer_at(state, DD_WIN_TRACK_LIST_OFFSET) : NULL;
  void *track = tracks ? pointer_at(tracks, 0) : NULL;
  float time = 0;
  if (track)
    memcpy(&time, (char *)track + DD_WIN_TRACK_TIME_OFFSET, sizeof(time));
  return time;
}
static int platform_has_animation(void *sprite, const char *name) {
  float (*length)(void *, const char *) =
      (void *)(native_address(DD_ANIMATION_LENGTH));
  return length(sprite, name) > 0;
}
static void platform_install_actor_sprite(void *actor, void *old,
                                          void *sprite) {
  /* MSVC's two event hash containers own heap sentinels, with no embedded
   * self pointers. Transfer their ownership as a pair, including dirty state,
   * so the native captured-Hero step callback survives without fabricating a
   * std::function using another compiler's C++ ABI. New empty containers go
   * to the old sprite and are reclaimed through native deferred deletion. */
  unsigned char callbacks[DD_WIN_SPRITE_EVENT_MAPS_SIZE];
  memcpy(callbacks, (char *)old + DD_WIN_SPRITE_EVENT_MAPS_OFFSET,
         sizeof(callbacks));
  memcpy((char *)old + DD_WIN_SPRITE_EVENT_MAPS_OFFSET,
         (char *)sprite + DD_WIN_SPRITE_EVENT_MAPS_OFFSET, sizeof(callbacks));
  memcpy((char *)sprite + DD_WIN_SPRITE_EVENT_MAPS_OFFSET, callbacks,
         sizeof(callbacks));
  memcpy((char *)actor + DD_ACTOR_SPRITE_OFFSET, &sprite, sizeof(sprite));
}
static void *new_actor_sprite(const Handles *original, int flag, void *actor) {
  const Route *route;
  void *sprite = construct_actor_sprite(original, flag, actor, &route);
  dprintf(2, "DD_RIG_ACTOR_INIT actor=%p sprite=%p skin=%s\n", actor, sprite,
          route ? route->skin : "native");
  return sprite;
}
static void **preview_sprite_slot(void *actor) {
  void *head = *(void **)(native_address(DD_PREVIEW_ROOT));
  void *node = head ? pointer_at(head, DD_WIN_RBTREE_HEAD_ROOT_OFFSET) : NULL;
  unsigned id = (unsigned)int_at(actor_class(actor), DD_CLASS_ID_OFFSET);
  for (unsigned depth = 0; node && depth < 64; ++depth) {
    if (*(unsigned char *)((char *)node + DD_WIN_RBTREE_ISNIL_OFFSET))
      break;
    unsigned key = (unsigned)int_at(node, DD_WIN_RBTREE_KEY_OFFSET);
    if (key == id)
      return (void **)((char *)node + DD_PREVIEW_NODE_SPRITE_OFFSET);
    node = pointer_at(node, id < key ? DD_WIN_RBTREE_LEFT_OFFSET
                                     : DD_WIN_RBTREE_RIGHT_OFFSET);
  }
  return NULL;
}
static void windows_absolute_jump(unsigned char *out, void *destination) {
  out[0] = 0x48;
  out[1] = 0xb8;
  uintptr_t value = (uintptr_t)destination;
  memcpy(out + 2, &value, 8);
  out[10] = 0xff;
  out[11] = 0xe0;
}
static unsigned char *windows_near_page(void) {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  uintptr_t granularity = info.dwAllocationGranularity;
  uintptr_t aligned = base & ~(granularity - 1);
  for (uintptr_t offset = granularity; offset < 0x70000000;
       offset += granularity) {
    void *address = VirtualAlloc((void *)(aligned + offset), 4096,
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (address)
      return address;
  }
  return NULL;
}
/* Available to debuggers and code tests, without persistent diagnostics. */
__declspec(dllexport) const char dd_patch_identity[] =
    "DarkestDungeonPatches.Win64.EnginePatch.v1";
__declspec(dllexport) volatile LONG dd_windows_ready;
__declspec(dllexport) struct {
  DWORD size;
  volatile LONG state;
  DWORD requested, applied, error;
} dd_patch_status = {sizeof(dd_patch_status), 0, 0, 0, 0};

static int windows_option(const char *name) { return dd_windows_option(name); }
static int windows_guard_sites(const DdWindowsImage *image,
                               const WindowsSite *sites, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    const WindowsSite *site = sites + i;
    uintptr_t address = native_address(site->symbol);
    if (!dd_contains(image->ranges, image->count, address - base, site->length,
                     DD_CODE) ||
        !dd_guard((void *)address, site->expected, site->length, address,
                  native_address(DD_NATIVE_NEW))) {
      dprintf(2, "DD_PATCH_GUARD_FAILED symbol=%u address=%p\n",
              (unsigned)site->symbol, (void *)address);
      return 0;
    }
  }
  return 1;
}
#include "windows_render.h"
#include "windows_resource.h"
static int windows_load_rig_map(void) {
  wchar_t map_wide[4096];
  DWORD length = GetEnvironmentVariableW(L"DD_RIG_MAP", map_wide, 4096);
  if (!length)
    return 1;
  if (length >= 4096)
    return 0;
  FILE *file = _wfopen(map_wide, L"r");
  if (!file)
    return 0;
  int valid = read_routes(file);
  fclose(file);
  return valid;
}
static int windows_rig_plan(DdWindowsPatches *plan, unsigned char **allocated) {
  runtime_enabled = 1;
  preserve_palette_sources = 1;
  if (GetEnvironmentVariableW(L"DD_RIG_MAP", NULL, 0) &&
      !windows_load_rig_map())
    return 0;
  native_new = (void *)(native_address(DD_NATIVE_NEW));
  resource_name = windows_resource_name;
  set_animation = (void *)(native_address(DD_SET_ANIMATION));
  match_files = windows_match_files;
  match_device = windows_match_device;
  match_archive = (void *)(native_address(DD_MATCH_ARCHIVE));
  destroy_match = (void *)(native_address(DD_DESTROY_MATCH));
  colour_count = windows_colour_count;
  colour_path = windows_colour_path;
  alternate_count = windows_alternate_count;
  alternate_root = windows_alternate_root;
  full_path = windows_full_path;
  load_spine = (void *)(native_address(DD_LOAD_SPINE));
  load_texture = (void *)(native_address(DD_LOAD_TEXTURE));
  release_spine = windows_release_spine;
  get_resource = (void *)(native_address(DD_GET_RESOURCE));
  unsigned char *stubs = windows_near_page();
  if (!stubs)
    return 0;
  *allocated = stubs;
  memcpy(stubs, "\x49\x89\xd8", 3); /* r8 = captured Hero in rbx */
  windows_absolute_jump(stubs + 3, new_actor_sprite);
  void *hooks[] = {NULL, change_colour, change_preview, override_textures,
                   windows_find_root};
  size_t hook_count = sizeof(windows_hook_sites) / sizeof(*windows_hook_sites);
  for (size_t i = 1; i < hook_count; ++i) {
    const WindowsSite *site = windows_hook_sites + i;
    size_t location = i * 128;
    memcpy(stubs + location, (void *)native_address(site->symbol),
           site->length);
    windows_absolute_jump(
        stubs + location + site->length,
        (void *)(native_address(site->symbol) + site->length));
    windows_absolute_jump(stubs + location + 64, hooks[i]);
  }
  original_colour = (void *)(stubs + 128);
  original_preview = (void *)(stubs + 256);
  original_override = (void *)(stubs + 384);
  original_find_root = (void *)(stubs + 512);
  DWORD previous;
  if (!VirtualProtect(stubs, 4096, PAGE_EXECUTE_READ, &previous) ||
      !FlushInstructionCache(GetCurrentProcess(), stubs, 4096))
    return 0;
  for (size_t i = 0; i < hook_count; ++i) {
    const WindowsSite *site = windows_hook_sites + i;
    unsigned char *address = (void *)(native_address(site->symbol));
    unsigned char *target = i ? stubs + i * 128 + 64 : stubs;
    int64_t delta =
        (int64_t)(uintptr_t)target - (int64_t)(uintptr_t)(address + 5);
    if (delta < INT32_MIN || delta > INT32_MAX)
      return 0;
    unsigned char replacement[16];
    memset(replacement, 0x90, sizeof(replacement));
    replacement[0] = i ? 0xe9 : 0xe8;
    int32_t displacement = (int32_t)delta;
    memcpy(replacement + 1, &displacement, 4);
    if (!windows_plan_edit(plan, address, replacement, site->length))
      return 0;
  }
  return 1;
}

static void windows_initialize_patch(void) {
  if (InterlockedCompareExchange(&dd_patch_status.state, 1, 0))
    return;
  dd_runtime_init((const void *)windows_initialize_patch);
  wchar_t wide[4096];
  char executable[4096] = "unknown", working[4096] = "unknown";
  DWORD length = GetModuleFileNameW(NULL, wide, 4096);
  if (length && length < 4096 &&
      !WideCharToMultiByte(CP_UTF8, 0, wide, -1, executable, sizeof(executable),
                           NULL, NULL))
    strcpy(executable, "unknown");
  length = GetCurrentDirectoryW(4096, wide);
  if (length && length < 4096 &&
      !WideCharToMultiByte(CP_UTF8, 0, wide, -1, working, sizeof(working), NULL,
                           NULL))
    strcpy(working, "unknown");
  dprintf(2, "DD_PATCH_PROCESS pid=%lu executable=%s cwd=%s\n",
          (unsigned long)GetCurrentProcessId(), executable, working);
  base = (uintptr_t)GetModuleHandleW(NULL);
  unsigned groups =
      (windows_option("DD_LOADBUFFER_PATCH") ? DD_GROUP_RESOURCE : 0) |
      (windows_option("DD_NATIVE_RENDER") ? DD_GROUP_RENDER : 0) |
      (windows_option("DD_RIG_RUNTIME") ? DD_GROUP_RIG : 0);
  dd_patch_status.requested = groups;
  DdWindowsImage image = {0};
  const DdSignature *failed = NULL;
  int matches = 0;
  dd_patch_status.error = 1;
  if (!dd_windows_loaded_image(base, &image) ||
      !dd_resolve_profile(image.ranges, image.count, groups, &native_symbols,
                          &failed, &matches)) {
    dprintf(2, "DD_PATCH_SKIPPED feature=%s matches=%d\n",
            failed ? failed->name : "image_sections", matches);
    goto refused;
  }
  dd_patch_status.error = 2;
#define CHECK_SITES(table)                                                     \
  windows_guard_sites(&image, table, sizeof(table) / sizeof(*table))
  if (((groups & DD_GROUP_RESOURCE) && !CHECK_SITES(windows_resource_sites)) ||
      ((groups & DD_GROUP_RENDER) && !CHECK_SITES(windows_render_sites)) ||
      ((groups & DD_GROUP_RIG) &&
       (!native_fields_valid() || !CHECK_SITES(windows_hook_sites) ||
        !CHECK_SITES(windows_api_sites))))
    goto refused;
#undef CHECK_SITES
  DdWindowsPatches plan = {0};
  unsigned char *stubs = NULL;
  unsigned char *resource_stubs = NULL;
  dd_patch_status.error = 3;
  if ((groups & DD_GROUP_RIG) && !windows_rig_plan(&plan, &stubs))
    goto rollback;
  if ((groups & DD_GROUP_RESOURCE) &&
      !windows_resource_plan(&plan, &resource_stubs))
    goto rollback;
  if ((groups & DD_GROUP_RENDER) && !windows_render_plan(&plan))
    goto rollback;
  if (groups & DD_GROUP_RENDER)
    for (size_t i = 0; i < sizeof(windows_render_sites) / sizeof(WindowsSite);
         ++i) {
      const WindowsSite *site = windows_render_sites + i;
      if (!windows_plan_edit(&plan, (void *)native_address(site->symbol),
                             windows_render_replacements[i], site->length))
        goto rollback;
    }
  dd_patch_status.error = 4;
  if (!windows_commit(&plan))
    goto rollback;
  dd_patch_status.applied = groups;
  dd_patch_status.error = 0;
  InterlockedExchange(&dd_windows_ready, 1);
  InterlockedExchange(&dd_patch_status.state, 2);
  dd_windows_image_close(&image);
  dprintf(2, "DD_PATCH_APPLIED groups=%u platform=windows_x64\n", groups);
  return;
rollback:
  if (resource_stubs)
    (void)VirtualFree(resource_stubs, 0, MEM_RELEASE);
  if (stubs)
    (void)VirtualFree(stubs, 0, MEM_RELEASE);
refused:
  dd_windows_image_close(&image);
  dprintf(2, "DD_PATCH_REFUSED stage=%lu requested=%lu\n",
          (unsigned long)dd_patch_status.error,
          (unsigned long)dd_patch_status.requested);
  InterlockedExchange(&dd_patch_status.state, -1);
}
/* ASI loaders may call this after LoadLibrary; initialization is idempotent.
 * Flushes any startup log lines that were deferred under the loader lock. */
__declspec(dllexport) void InitializeASI(void) {
  windows_initialize_patch();
  dd_log_flush();
}
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    (void)DisableThreadLibraryCalls(instance);
    /* Ordinary DLL loaders only call LoadLibrary. Finish the guarded edits
       before returning, without spawning a thread or waiting under loader lock.
       Keep file logging deferred until after DllMain returns.
     */
    dd_log_defer_enter();
    windows_initialize_patch();
    dd_log_defer_leave();
  }
  return TRUE;
}
