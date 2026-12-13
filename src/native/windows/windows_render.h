#ifndef DD_WINDOWS_RENDER_H
#define DD_WINDOWS_RENDER_H
#include "windows_canvas.h"

/* Standard OpenGL enum constants used during render-thread canvas rebuilds. */
enum {
  DD_GL_TEXTURE_2D = 0x0de1,
  DD_GL_MAX_TEXTURE_SIZE = 0x0d33,
  DD_GL_UNSIGNED_BYTE = 0x1401,
  DD_GL_RGB = 0x1907,
  DD_GL_RGBA = 0x1908,
  DD_GL_LINEAR = 0x2601,
  DD_GL_TEXTURE_MAG_FILTER = 0x2800,
  DD_GL_TEXTURE_MIN_FILTER = 0x2801,
  DD_GL_TEXTURE_WRAP_S = 0x2802,
  DD_GL_TEXTURE_WRAP_T = 0x2803,
  DD_GL_TEXTURE_BINDING_2D = 0x8069,
  DD_GL_CLAMP_TO_EDGE = 0x812f,
  DD_GL_DEPTH_STENCIL_ATTACHMENT = 0x821a,
  DD_GL_TEXTURE0 = 0x84c0,
  DD_GL_ACTIVE_TEXTURE = 0x84e0,
  DD_GL_MAX_RENDERBUFFER_SIZE = 0x84e8,
  DD_GL_DEPTH24_STENCIL8 = 0x88f0,
  DD_GL_PIXEL_UNPACK_BUFFER_BINDING = 0x88ef,
  DD_GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS = 0x8b4d,
  DD_GL_DRAW_FRAMEBUFFER_BINDING = 0x8ca6,
  DD_GL_RENDERBUFFER_BINDING = 0x8ca7,
  DD_GL_DRAW_FRAMEBUFFER = 0x8ca9,
  DD_GL_READ_FRAMEBUFFER_BINDING = 0x8caa,
  DD_GL_FRAMEBUFFER_COMPLETE = 0x8cd5,
  DD_GL_COLOR_ATTACHMENT0 = 0x8ce0,
  DD_GL_FRAMEBUFFER = 0x8d40,
  DD_GL_RENDERBUFFER = 0x8d41,
};

/* No graphics work occurs during LoadLibrary. The swap hook runs after native
 * presentation, on the thread which owns the current OpenGL context. */
static void (*windows_original_swap)(void *);
static void (*windows_drawable_size)(void *, int *, int *);
static void *(*windows_gl_context)(void);
static void *(*windows_gl_proc)(const char *);
static void(APIENTRY *canvas_active_texture)(unsigned);
static void(APIENTRY *canvas_get_integer)(unsigned, int *);
static void(APIENTRY *canvas_gen_framebuffers)(int, unsigned *);
static void(APIENTRY *canvas_bind_framebuffer)(unsigned, unsigned);
static void(APIENTRY *canvas_delete_framebuffers)(int, const unsigned *);
static void(APIENTRY *canvas_gen_textures)(int, unsigned *);
static void(APIENTRY *canvas_bind_texture)(unsigned, unsigned);
static void(APIENTRY *canvas_delete_textures)(int, const unsigned *);
static void(APIENTRY *canvas_tex_image)(unsigned, int, int, int, int, int,
                                        unsigned, unsigned, const void *);
static void(APIENTRY *canvas_tex_parameter)(unsigned, unsigned, int);
static void(APIENTRY *canvas_gen_renderbuffers)(int, unsigned *);
static void(APIENTRY *canvas_bind_renderbuffer)(unsigned, unsigned);
static void(APIENTRY *canvas_delete_renderbuffers)(int, const unsigned *);
static void(APIENTRY *canvas_renderbuffer_storage)(unsigned, unsigned, int,
                                                   int);
static void(APIENTRY *canvas_framebuffer_texture)(unsigned, unsigned, unsigned,
                                                  unsigned, int);
static void(APIENTRY *canvas_framebuffer_renderbuffer)(unsigned, unsigned,
                                                       unsigned, unsigned);
static unsigned(APIENTRY *canvas_check_framebuffer)(unsigned);
static int canvas_gl_ready, canvas_done, canvas_failed_width,
    canvas_failed_height;

__declspec(dllexport) volatile LONG dd_windows_canvas_ready;
static unsigned canvas_wait_logged;
static void windows_canvas_wait(unsigned reason, const char *name) {
  if (!(canvas_wait_logged & reason)) {
    canvas_wait_logged |= reason;
    dprintf(2, "DD_NATIVE_CANVAS_PENDING reason=%s\n", name);
  }
}
static int windows_canvas_gl(void) {
  if (canvas_gl_ready)
    return 1;
#define GL_LOAD(target, name)                                                  \
  do {                                                                         \
    target = (void *)windows_gl_proc(name);                                    \
    if ((uintptr_t)target <= 3 || (uintptr_t)target == UINTPTR_MAX)            \
      return 0;                                                                \
  } while (0)
  GL_LOAD(canvas_active_texture, "glActiveTexture");
  GL_LOAD(canvas_get_integer, "glGetIntegerv");
  GL_LOAD(canvas_gen_framebuffers, "glGenFramebuffers");
  GL_LOAD(canvas_bind_framebuffer, "glBindFramebuffer");
  GL_LOAD(canvas_delete_framebuffers, "glDeleteFramebuffers");
  GL_LOAD(canvas_gen_textures, "glGenTextures");
  GL_LOAD(canvas_bind_texture, "glBindTexture");
  GL_LOAD(canvas_delete_textures, "glDeleteTextures");
  GL_LOAD(canvas_tex_image, "glTexImage2D");
  GL_LOAD(canvas_tex_parameter, "glTexParameteri");
  GL_LOAD(canvas_gen_renderbuffers, "glGenRenderbuffers");
  GL_LOAD(canvas_bind_renderbuffer, "glBindRenderbuffer");
  GL_LOAD(canvas_delete_renderbuffers, "glDeleteRenderbuffers");
  GL_LOAD(canvas_renderbuffer_storage, "glRenderbufferStorage");
  GL_LOAD(canvas_framebuffer_texture, "glFramebufferTexture2D");
  GL_LOAD(canvas_framebuffer_renderbuffer, "glFramebufferRenderbuffer");
  GL_LOAD(canvas_check_framebuffer, "glCheckFramebufferStatus");
#undef GL_LOAD
  canvas_gl_ready = 1;
  return 1;
}
static void windows_canvas_drop(const DdCanvasTarget *target) {
  if (target->depth)
    canvas_delete_renderbuffers(1, &target->depth);
  if (target->texture)
    canvas_delete_textures(1, &target->texture);
  if (target->framebuffer)
    canvas_delete_framebuffers(1, &target->framebuffer);
}
static int windows_canvas_create(DdCanvasTarget *out, int width, int height,
                                 int alpha) {
  out->width = width;
  out->height = height;
  canvas_gen_framebuffers(1, &out->framebuffer);
  canvas_gen_textures(1, &out->texture);
  canvas_gen_renderbuffers(1, &out->depth);
  if (!out->framebuffer || !out->texture || !out->depth)
    return 0;
  canvas_bind_framebuffer(DD_GL_FRAMEBUFFER, out->framebuffer);
  canvas_bind_texture(DD_GL_TEXTURE_2D, out->texture);
  unsigned format = alpha ? (unsigned)DD_GL_RGBA : (unsigned)DD_GL_RGB;
  canvas_tex_image(DD_GL_TEXTURE_2D, 0, (int)format, width, height, 0, format,
                   DD_GL_UNSIGNED_BYTE, NULL);
  canvas_tex_parameter(DD_GL_TEXTURE_2D, DD_GL_TEXTURE_WRAP_S,
                       DD_GL_CLAMP_TO_EDGE);
  canvas_tex_parameter(DD_GL_TEXTURE_2D, DD_GL_TEXTURE_WRAP_T,
                       DD_GL_CLAMP_TO_EDGE);
  canvas_tex_parameter(DD_GL_TEXTURE_2D, DD_GL_TEXTURE_MIN_FILTER,
                       DD_GL_LINEAR);
  canvas_tex_parameter(DD_GL_TEXTURE_2D, DD_GL_TEXTURE_MAG_FILTER,
                       DD_GL_LINEAR);
  canvas_framebuffer_texture(DD_GL_DRAW_FRAMEBUFFER, DD_GL_COLOR_ATTACHMENT0,
                             DD_GL_TEXTURE_2D, out->texture, 0);
  canvas_bind_renderbuffer(DD_GL_RENDERBUFFER, out->depth);
  canvas_renderbuffer_storage(DD_GL_RENDERBUFFER, DD_GL_DEPTH24_STENCIL8, width,
                              height);
  canvas_framebuffer_renderbuffer(DD_GL_DRAW_FRAMEBUFFER,
                                  DD_GL_DEPTH_STENCIL_ATTACHMENT,
                                  DD_GL_RENDERBUFFER, out->depth);
  return canvas_check_framebuffer(DD_GL_DRAW_FRAMEBUFFER) ==
         DD_GL_FRAMEBUFFER_COMPLETE;
}
static DdCanvasTarget *windows_canvas_target(const char *name) {
  uint32_t hash = 0;
  for (const unsigned char *p = (const void *)name; *p; ++p)
    hash = hash * 53U + *p;
  void *registry = *(void **)native_address(DD_RENDER_REGISTRY);
  void *head = registry ? pointer_at(registry, 0) : NULL;
  void *node = head ? pointer_at(head, DD_WIN_RBTREE_HEAD_ROOT_OFFSET) : NULL;
  for (unsigned depth = 0; node && depth < 64; ++depth) {
    if (*(unsigned char *)((char *)node + DD_WIN_RBTREE_ISNIL_OFFSET))
      break;
    uint32_t key = (uint32_t)int_at(node, DD_WIN_RBTREE_KEY_OFFSET);
    if (key == hash)
      return pointer_at(node, DD_WIN_RBTREE_VALUE_OFFSET);
    node = pointer_at(node, hash < key ? DD_WIN_RBTREE_LEFT_OFFSET
                                       : DD_WIN_RBTREE_RIGHT_OFFSET);
  }
  return NULL;
}
static void windows_canvas_frame(void *window) {
  if (canvas_done || !dd_windows_ready)
    return;
  if (*(void **)native_address(DD_RENDER_WINDOW) != window)
    return;
  if (!windows_gl_context()) {
    windows_canvas_wait(1, "context");
    return;
  }
  int width = 0, height = 0;
  windows_drawable_size(window, &width, &height);
  if (!dd_canvas_fit(width, height, &width, &height) ||
      (width == canvas_failed_width && height == canvas_failed_height))
    return;
  /* Startup's existing target publication must have finished, and no native
   * target may still be bound. Never touch GPU state with an unpack PBO active.
   */
  if (*(void **)native_address(DD_RENDER_BOUND_TARGET)) {
    windows_canvas_wait(2, "native_target_bound");
    return;
  }
  if (!windows_canvas_gl()) {
    windows_canvas_wait(4, "gl_api");
    return;
  }
  int draw = 0, read = 0, unpack = 0, renderbuffer = 0;
  canvas_get_integer(DD_GL_DRAW_FRAMEBUFFER_BINDING, &draw);
  canvas_get_integer(DD_GL_READ_FRAMEBUFFER_BINDING, &read);
  canvas_get_integer(DD_GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
  if (draw || read || unpack) {
    windows_canvas_wait(8, "frame_boundary");
    return;
  }
  DdCanvasTarget *targets[3] = {windows_canvas_target("main"),
                                windows_canvas_target("gui"),
                                windows_canvas_target("gui_utility")};
  for (unsigned i = 0; i < DD_CANVAS_TARGETS; ++i)
    if (!targets[i]) {
      windows_canvas_wait(16, "target_registry");
      return;
    }
  canvas_get_integer(DD_GL_RENDERBUFFER_BINDING, &renderbuffer);
  int active = 0, units = 0;
  canvas_get_integer(DD_GL_ACTIVE_TEXTURE, &active);
  canvas_get_integer(DD_GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units);
  if (units <= 0 || units > 256 || active < DD_GL_TEXTURE0 ||
      active >= DD_GL_TEXTURE0 + units)
    return;
  int limit = 0;
  canvas_get_integer(DD_GL_MAX_TEXTURE_SIZE, &limit);
  if (width > limit || height > limit)
    return;
  canvas_get_integer(DD_GL_MAX_RENDERBUFFER_SIZE, &limit);
  if (width > limit || height > limit)
    return;
  unsigned textures[256];
  for (int i = 0; i < units; ++i) {
    int texture = 0;
    canvas_active_texture((unsigned)DD_GL_TEXTURE0 + (unsigned)i);
    canvas_get_integer(DD_GL_TEXTURE_BINDING_2D, &texture);
    textures[i] = (unsigned)texture;
  }
  canvas_active_texture((unsigned)active);
  DdCanvasTarget old[3];
  for (unsigned i = 0; i < DD_CANVAS_TARGETS; ++i)
    old[i] = *targets[i];
  uint32_t restored_texture = textures[active - DD_GL_TEXTURE0];
  int result = dd_canvas_rebuild(targets, width, height, windows_canvas_create,
                                 windows_canvas_drop, &restored_texture);
  canvas_bind_framebuffer(DD_GL_FRAMEBUFFER, 0);
  if (result == 2)
    for (unsigned i = 0; i < DD_CANVAS_TARGETS; ++i) {
      if ((unsigned)renderbuffer == old[i].depth)
        renderbuffer = (int)targets[i]->depth;
      for (int unit = 0; unit < units; ++unit)
        if (textures[unit] == old[i].texture)
          textures[unit] = targets[i]->texture;
    }
  canvas_bind_renderbuffer(DD_GL_RENDERBUFFER, (unsigned)renderbuffer);
  for (int i = 0; i < units; ++i) {
    canvas_active_texture((unsigned)DD_GL_TEXTURE0 + (unsigned)i);
    canvas_bind_texture(DD_GL_TEXTURE_2D, textures[i]);
  }
  canvas_active_texture((unsigned)active);
  if (result) {
    canvas_done = 1;
    InterlockedExchange(&dd_windows_canvas_ready, 1);
    dprintf(2, "DD_NATIVE_CANVAS_READY width=%d height=%d rebuilt=%d\n", width,
            height, result == 2);
  } else {
    InterlockedExchange(&dd_windows_canvas_ready, -1);
    canvas_failed_width = width;
    canvas_failed_height = height;
    dprintf(2, "DD_NATIVE_CANVAS_REBUILD_FAILED width=%d height=%d\n", width,
            height);
  }
}
static void windows_canvas_swap(void *window) {
  windows_original_swap(window);
  windows_canvas_frame(window);
}
static int windows_render_plan(DdWindowsPatches *plan) {
  void **slot = (void **)native_address(DD_RENDER_SWAP);
  HMODULE module = NULL;
  if (!*slot ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (const wchar_t *)*slot, &module))
    return 0;
  windows_original_swap = (void *)GetProcAddress(module, "SDL_GL_SwapWindow");
  windows_drawable_size =
      (void *)GetProcAddress(module, "SDL_GL_GetDrawableSize");
  windows_gl_context =
      (void *)GetProcAddress(module, "SDL_GL_GetCurrentContext");
  windows_gl_proc = (void *)GetProcAddress(module, "SDL_GL_GetProcAddress");
  if ((void *)windows_original_swap != *slot || !windows_drawable_size ||
      !windows_gl_context || !windows_gl_proc)
    return 0;
  void *hook = (void *)windows_canvas_swap;
  return windows_plan_edit(plan, slot, &hook, sizeof(hook));
}
#endif
