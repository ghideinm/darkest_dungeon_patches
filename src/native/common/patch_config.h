#ifndef DD_PATCH_CONFIG_H
#define DD_PATCH_CONFIG_H
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define DD_ORIGINAL_BUFFER_MIB 16U
#else
#include <sched.h>
#include <unistd.h>
#define DD_ORIGINAL_BUFFER_MIB 6U
#endif

#define DD_MIB UINT32_C(1048576)
#ifdef _WIN32
#define DD_CONFIG_NAME "dd_engine_patch.ini"
#endif
typedef struct {
  uint32_t resource_buffer_mib;
  size_t cache_initial_capacity;
  int log_to_file;
  char log_file[4096];
  int hide_vanilla_skins;
} DdPatchConfig;
static DdPatchConfig dd_config = {32, 16, 0, "dd_engine_patch.log", 1};
/* 0 = uninitialized, 1 = initializing, 2 = initialized. */
static atomic_int dd_config_initialized;
#ifdef _WIN32
static SRWLOCK dd_log_lock = SRWLOCK_INIT;
static atomic_int dd_log_deferred;
static HANDLE dd_log_handle = INVALID_HANDLE_VALUE;
static int dd_log_file_state;
static char dd_log_resolved_path[4096];
static int dd_log_path_valid;
static char dd_log_pending[32768];
static size_t dd_log_pending_len;
#else
static FILE *dd_log_file;
#endif

static inline int dd_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' ||
         c == '\f';
}
static inline int dd_copy(char *out, size_t capacity, const char *text) {
  size_t length = strlen(text);
  if (length >= capacity)
    return 0;
  memcpy(out, text, length + 1);
  return 1;
}
static inline char *dd_trim(char *text) {
  while (dd_space(*text))
    ++text;
  size_t length = strlen(text);
  while (length && dd_space(text[length - 1]))
    text[--length] = 0;
  return text;
}
static inline int dd_config_number(const char *text, uint64_t minimum,
                                   uint64_t maximum, uint64_t *out) {
  if (!*text)
    return 0;
  uint64_t number = 0;
  for (const char *p = text; *p; ++p) {
    if (*p < '0' || *p > '9' || number > maximum / 10 ||
        (number == maximum / 10 && (unsigned)(*p - '0') > maximum % 10))
      return 0;
    number = number * 10 + (unsigned)(*p - '0');
  }
  if (number < minimum)
    return 0;
  *out = number;
  return 1;
}
#ifdef _WIN32
typedef struct {
  char line[8192];
  size_t length;
  char section[32];
  int first;
  int overflow;
  unsigned invalid;
} DdConfigParser;

/* Parse into defaults, retaining a valid field when another field is invalid.
 */
static inline void dd_config_process_line(DdConfigParser *parser,
                                          DdPatchConfig *config,
                                          int *log_explicit) {
  if (parser->overflow) {
    parser->length = 0;
    parser->overflow = 0;
    parser->first = 0;
    ++parser->invalid;
    return;
  }
  parser->line[parser->length] = '\0';
  parser->length = 0;
  char *text = parser->line;
  if (parser->first && !strncmp(text, "\xef\xbb\xbf", 3))
    text += 3;
  parser->first = 0;
  text = dd_trim(text);
  if (!*text || *text == ';' || *text == '#')
    return;
  if (*text == '[') {
    char *end = strchr(text, ']');
    if (!end || *dd_trim(end + 1) ||
        (size_t)(end - text - 1) >= sizeof(parser->section)) {
      *parser->section = 0;
      ++parser->invalid;
      return;
    }
    *end = 0;
    size_t section_len = (size_t)(end - text - 1);
    memcpy(parser->section, text + 1, section_len + 1);
    return;
  }
  char *equal = strchr(text, '=');
  if (!equal) {
    ++parser->invalid;
    return;
  }
  *equal = 0;
  char *key = dd_trim(text), *value = dd_trim(equal + 1);
  uint64_t number;
  if (!strcmp(parser->section, "memory") &&
      !strcmp(key, "resource_buffer_mib")) {
    if (dd_config_number(value, DD_ORIGINAL_BUFFER_MIB, INT32_MAX / DD_MIB,
                         &number))
      config->resource_buffer_mib = (uint32_t)number;
    else
      ++parser->invalid;
  } else if (!strcmp(parser->section, "memory") &&
             !strcmp(key, "cache_initial_capacity")) {
    if (dd_config_number(value, 1, PTRDIFF_MAX / sizeof(void *), &number))
      config->cache_initial_capacity = (size_t)number;
    else
      ++parser->invalid;
  } else if (!strcmp(parser->section, "logging") &&
             !strcmp(key, "log_to_file")) {
    *log_explicit = 1;
    if (dd_config_number(value, 0, 1, &number))
      config->log_to_file = (int)number;
    else
      ++parser->invalid;
  } else if (!strcmp(parser->section, "logging") && !strcmp(key, "log_file")) {
    if (!*value || !dd_copy(config->log_file, sizeof(config->log_file), value))
      ++parser->invalid;
  } else if (!strcmp(parser->section, "skins") &&
             !strcmp(key, "hide_vanilla_skins")) {
    if (dd_config_number(value, 0, 1, &number))
      config->hide_vanilla_skins = (int)number;
    else
      ++parser->invalid;
  }
}
static inline void dd_config_feed(DdConfigParser *parser, const char *chunk,
                                  size_t size, DdPatchConfig *config,
                                  int *log_explicit) {
  for (size_t i = 0; i < size; ++i) {
    char c = chunk[i];
    if (c == '\n') {
      dd_config_process_line(parser, config, log_explicit);
      continue;
    }
    if (c == '\0') {
      parser->overflow = 1;
      continue;
    }
    if (!parser->overflow) {
      if (parser->length + 1 < sizeof(parser->line))
        parser->line[parser->length++] = c;
      else
        parser->overflow = 1;
    }
  }
}
static inline void dd_config_finish(DdConfigParser *parser,
                                    DdPatchConfig *config, int *log_explicit) {
  if (parser->length || parser->overflow)
    dd_config_process_line(parser, config, log_explicit);
}
static inline unsigned dd_config_read_handle(HANDLE file, DdPatchConfig *config,
                                             int *log_explicit) {
  DdConfigParser parser = {.first = 1};
  char chunk[4096];
  DWORD bytes_read = 0;
  int read_error = 0;
  for (;;) {
    if (!ReadFile(file, chunk, sizeof(chunk), &bytes_read, NULL)) {
      read_error = 1;
      break;
    }
    if (!bytes_read)
      break;
    dd_config_feed(&parser, chunk, (size_t)bytes_read, config, log_explicit);
  }
  if (!read_error)
    dd_config_finish(&parser, config, log_explicit);
  return parser.invalid + (unsigned)read_error;
}
static inline int dd_absolute_path(const char *path) {
  return *path == '/' || *path == '\\' ||
         (((path[0] >= 'A' && path[0] <= 'Z') ||
           (path[0] >= 'a' && path[0] <= 'z')) &&
          path[1] == ':' && (path[2] == '/' || path[2] == '\\'));
}
static inline int dd_relative_path(char out[4096], const char *anchor,
                                   const char *path) {
  if (dd_absolute_path(path)) {
    return dd_copy(out, 4096, path);
  }
  const char *slash = strrchr(anchor, '/');
  const char *back = strrchr(anchor, '\\');
  if (back && (!slash || back > slash))
    slash = back;
  size_t prefix = slash ? (size_t)(slash - anchor + 1) : 0;
  if (prefix >= 4096 || strlen(path) >= 4096 - prefix)
    return 0;
  memcpy(out, anchor, prefix);
  memcpy(out + prefix, path, strlen(path) + 1);
  return 1;
}
static inline HANDLE dd_open_utf8_read(const char *path) {
  wchar_t wide[4096];
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096))
    return INVALID_HANDLE_VALUE;
  return CreateFileW(wide, GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}
static inline HANDLE dd_open_utf8_append(const char *path) {
  wchar_t wide[4096];
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096))
    return INVALID_HANDLE_VALUE;
  return CreateFileW(wide, FILE_APPEND_DATA | SYNCHRONIZE,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}
static inline void dd_write_all(HANDLE handle, const char *data, size_t size) {
  size_t offset = 0;
  while (offset < size) {
    size_t remaining = size - offset;
    DWORD chunk = remaining > 0x7fffffffU ? 0x7fffffffU : (DWORD)remaining;
    DWORD written = 0;
    if (!WriteFile(handle, data + offset, chunk, &written, NULL) || !written)
      break;
    offset += written;
  }
}
static inline int dd_module_path(char path[4096], const void *anchor) {
  HMODULE module = NULL;
  wchar_t wide[4096];
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (const wchar_t *)anchor, &module))
    return 0;
  DWORD length = GetModuleFileNameW(module, wide, 4096);
  return length && length < 4096 &&
         WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, 4096, NULL, NULL) > 0;
}
static inline const char *dd_path_environment(const char *name,
                                              char utf8[4096]) {
  wchar_t key[64], value[4096];
  if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, key, 64))
    return NULL;
  DWORD length = GetEnvironmentVariableW(key, value, 4096);
  if (!length || length >= 4096 ||
      !WideCharToMultiByte(CP_UTF8, 0, value, -1, utf8, 4096, NULL, NULL))
    return NULL;
  return utf8;
}
static inline int dd_windows_option(const char *name) {
  char value[16];
  DWORD length = GetEnvironmentVariableA(name, value, sizeof(value));
  return !length || length >= sizeof(value) || strcmp(value, "0");
}
#else
static inline unsigned dd_environment_number(const char *name, uint64_t minimum,
                                             uint64_t maximum,
                                             uint64_t *value) {
  const char *text = getenv(name);
  return text && !dd_config_number(text, minimum, maximum, value);
}
static inline unsigned dd_config_environment(void) {
  unsigned invalid = 0;
  uint64_t value = dd_config.resource_buffer_mib;
  invalid +=
      dd_environment_number("DD_RESOURCE_BUFFER_MIB", DD_ORIGINAL_BUFFER_MIB,
                            INT32_MAX / DD_MIB, &value);
  dd_config.resource_buffer_mib = (uint32_t)value;
  value = dd_config.cache_initial_capacity;
  invalid += dd_environment_number("DD_CACHE_INITIAL_CAPACITY", 1,
                                   PTRDIFF_MAX / sizeof(void *), &value);
  dd_config.cache_initial_capacity = (size_t)value;
  value = (unsigned)dd_config.hide_vanilla_skins;
  invalid += dd_environment_number("DD_HIDE_VANILLA_SKINS", 0, 1, &value);
  dd_config.hide_vanilla_skins = (int)value;
  const char *path = getenv("DD_LOG_FILE");
  int legacy_log = 0;
  if (!path) {
    path = getenv("DD_PATCH_LOG");
    legacy_log = path && *path;
    if (!legacy_log)
      path = NULL;
  }
  if (path && (!*path || !dd_copy(dd_config.log_file,
                                  sizeof(dd_config.log_file), path))) {
    ++invalid;
    legacy_log = 0;
  }
  value = !getenv("DD_LOG_TO_FILE") && legacy_log ? 1 : 0;
  invalid += dd_environment_number("DD_LOG_TO_FILE", 0, 1, &value);
  dd_config.log_to_file = (int)value;
  return invalid;
}
#endif
static inline void dd_debug_line(int descriptor, const char *text,
                                 size_t length) {
#ifdef _WIN32
  (void)descriptor;
  (void)length;
  OutputDebugStringA(text);
#else
  (void)write(descriptor, text, length);
#endif
}
#ifdef _WIN32
static inline void dd_log_defer_enter(void) {
  atomic_fetch_add_explicit(&dd_log_deferred, 1, memory_order_acq_rel);
}
static inline void dd_log_defer_leave(void) {
  atomic_fetch_sub_explicit(&dd_log_deferred, 1, memory_order_acq_rel);
}
static inline void dd_log_stage_locked(const char *text, size_t size) {
  if (dd_log_file_state >= 0 &&
      size <= sizeof(dd_log_pending) - dd_log_pending_len) {
    memcpy(dd_log_pending + dd_log_pending_len, text, size);
    dd_log_pending_len += size;
  }
}
static inline void dd_log_open_locked(int *emit_unavailable) {
  if (dd_log_file_state != 0)
    return;
  if (dd_log_path_valid)
    dd_log_handle = dd_open_utf8_append(dd_log_resolved_path);
  if (dd_log_handle != INVALID_HANDLE_VALUE) {
    dd_log_file_state = 1;
  } else {
    dd_log_file_state = -1;
    dd_log_pending_len = 0;
    *emit_unavailable = 1;
  }
}
static inline void dd_log_flush_locked(void) {
  if (dd_log_file_state == 1 && dd_log_pending_len) {
    dd_write_all(dd_log_handle, dd_log_pending, dd_log_pending_len);
    dd_log_pending_len = 0;
  }
}
static inline void dd_log_flush(void) {
  if (atomic_load_explicit(&dd_config_initialized, memory_order_acquire) != 2)
    return;
  if (!dd_config.log_to_file)
    return;
  if (atomic_load_explicit(&dd_log_deferred, memory_order_acquire) > 0)
    return;
  int saved_errno = errno;
  DWORD saved_error = GetLastError();
  int emit_unavailable = 0;
  AcquireSRWLockExclusive(&dd_log_lock);
  if (atomic_load_explicit(&dd_log_deferred, memory_order_acquire) == 0) {
    dd_log_open_locked(&emit_unavailable);
    dd_log_flush_locked();
  }
  ReleaseSRWLockExclusive(&dd_log_lock);
  if (emit_unavailable) {
    static const char unavailable[] = "DD_PATCH_LOG_UNAVAILABLE\n";
    dd_debug_line(2, unavailable, sizeof(unavailable) - 1);
  }
  errno = saved_errno;
  SetLastError(saved_error);
}
#endif
static inline int dd_patch_log_emit(int descriptor, int init_phase,
                                    const char *format, va_list arguments) {
  int saved_errno = errno;
#ifdef _WIN32
  DWORD saved_error = GetLastError();
#endif
  char line[4096];
  int length = vsnprintf(line, sizeof(line), format, arguments);
  if (length >= 0) {
    size_t size =
        (size_t)length < sizeof(line) ? (size_t)length : sizeof(line) - 1;
    dd_debug_line(descriptor, line, size);
#ifdef _WIN32
    if (init_phase) {
      if (dd_config.log_to_file) {
        AcquireSRWLockExclusive(&dd_log_lock);
        dd_log_stage_locked(line, size);
        ReleaseSRWLockExclusive(&dd_log_lock);
      }
    } else if (atomic_load_explicit(&dd_config_initialized,
                                    memory_order_acquire) == 2 &&
               dd_config.log_to_file) {
      int emit_unavailable = 0;
      AcquireSRWLockExclusive(&dd_log_lock);
      if (atomic_load_explicit(&dd_log_deferred, memory_order_acquire) > 0) {
        dd_log_stage_locked(line, size);
      } else {
        dd_log_open_locked(&emit_unavailable);
        if (dd_log_file_state == 1) {
          dd_log_flush_locked();
          dd_write_all(dd_log_handle, line, size);
        }
      }
      ReleaseSRWLockExclusive(&dd_log_lock);
      if (emit_unavailable) {
        static const char unavailable[] = "DD_PATCH_LOG_UNAVAILABLE\n";
        dd_debug_line(descriptor, unavailable, sizeof(unavailable) - 1);
      }
    }
#else
    if ((init_phase || atomic_load_explicit(&dd_config_initialized,
                                            memory_order_acquire) == 2) &&
        dd_log_file) {
      (void)fwrite(line, 1, size, dd_log_file);
      (void)fflush(dd_log_file);
    }
#endif
  }
  errno = saved_errno;
#ifdef _WIN32
  SetLastError(saved_error);
#endif
  return length;
}
static inline int dd_patch_log_init(int descriptor, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int length = dd_patch_log_emit(descriptor, 1, format, arguments);
  va_end(arguments);
  return length;
}
static inline int dd_patch_log(int descriptor, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int length = dd_patch_log_emit(descriptor, 0, format, arguments);
  va_end(arguments);
  return length;
}
static inline void dd_runtime_init(const void *anchor) {
  if (atomic_load_explicit(&dd_config_initialized, memory_order_acquire) == 2)
    return;
  int expected = 0;
  if (!atomic_compare_exchange_strong_explicit(
          &dd_config_initialized, &expected, 1, memory_order_acq_rel,
          memory_order_acquire)) {
    while (atomic_load_explicit(&dd_config_initialized, memory_order_acquire) ==
           1) {
#ifdef _WIN32
      (void)SwitchToThread();
#else
      (void)sched_yield();
#endif
    }
    return;
  }
#ifdef _WIN32
  char module[4096] = {0}, config_path[4096] = {0}, env_utf8[4096];
  int module_found = dd_module_path(module, anchor);
  const char *explicit_path = dd_path_environment("DD_PATCH_CONFIG", env_utf8);
  int located = explicit_path && *explicit_path
                    ? dd_copy(config_path, sizeof(config_path), explicit_path)
                    : module_found &&
                          dd_relative_path(config_path, module, DD_CONFIG_NAME);
  int log_explicit = 0;
  unsigned invalid = 0;
  HANDLE file = located ? dd_open_utf8_read(config_path) : INVALID_HANDLE_VALUE;
  int config_found = file != INVALID_HANDLE_VALUE;
  if (config_found) {
    invalid = dd_config_read_handle(file, &dd_config, &log_explicit);
    CloseHandle(file);
  }
  const char *legacy_log = dd_path_environment("DD_PATCH_LOG", env_utf8);
  if (!config_found && !log_explicit && legacy_log && *legacy_log &&
      dd_copy(dd_config.log_file, sizeof(dd_config.log_file), legacy_log))
    dd_config.log_to_file = 1;
  if (dd_config.log_to_file) {
    const char *base = located ? config_path : module;
    dd_log_path_valid =
        dd_relative_path(dd_log_resolved_path, base, dd_config.log_file);
  }
  if (invalid)
    dd_patch_log_init(2, "DD_PATCH_CONFIG_INVALID fields=%u path=%s\n", invalid,
                      config_path);
  const char *source = config_found ? config_path : "defaults";
#else
  (void)anchor;
  unsigned invalid = dd_config_environment();
  if (dd_config.log_to_file) {
    dd_log_file = fopen(dd_config.log_file, "ab");
    if (!dd_log_file)
      dd_patch_log_init(2, "DD_PATCH_LOG_UNAVAILABLE\n");
  }
  if (invalid)
    dd_patch_log_init(
        2, "DD_PATCH_CONFIG_INVALID fields=%u source=environment\n", invalid);
  const char *source = "environment";
#endif
  dd_patch_log_init(
      2,
      "DD_PATCH_CONFIG buffer_mib=%u cache_initial=%zu log_to_file=%d "
      "hide_vanilla_skins=%d path=%s\n",
      dd_config.resource_buffer_mib, dd_config.cache_initial_capacity,
      dd_config.log_to_file, dd_config.hide_vanilla_skins, source);
  atomic_store_explicit(&dd_config_initialized, 2, memory_order_release);
}
static inline uint32_t dd_resource_buffer_bytes(void) {
  return dd_config.resource_buffer_mib * DD_MIB;
}
static inline uint32_t dd_rig_file_limit(void) {
#ifdef _WIN32
  int patched = dd_windows_option("DD_LOADBUFFER_PATCH");
#else
  const char *enabled = getenv("DD_LOADBUFFER_PATCH");
  int patched = enabled && !strcmp(enabled, "1");
#endif
  return patched ? dd_resource_buffer_bytes() : DD_ORIGINAL_BUFFER_MIB * DD_MIB;
}
#endif
