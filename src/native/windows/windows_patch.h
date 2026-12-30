#ifndef DD_WINDOWS_PATCH_H
#define DD_WINDOWS_PATCH_H
#include <windows.h>

#include <stdint.h>
#include <string.h>
#include <tlhelp32.h>

enum { DD_WINDOWS_EDITS = 16, DD_WINDOWS_PAGES = 32 };
typedef struct {
  unsigned char *address;
  size_t length;
  unsigned char before[16], after[16];
} DdWindowsEdit;
typedef struct {
  void *address;
  DWORD protection;
} DdWindowsPage;
typedef struct {
  DdWindowsEdit edits[DD_WINDOWS_EDITS];
  DdWindowsPage pages[DD_WINDOWS_PAGES];
  size_t count, page_count, page_size;
} DdWindowsPatches;

static int windows_plan_edit(DdWindowsPatches *plan, void *address,
                             const void *replacement, size_t length) {
  if (!length || length > 16 || plan->count == DD_WINDOWS_EDITS)
    return 0;
  uintptr_t start = (uintptr_t)address;
  for (size_t i = 0; i < plan->count; ++i) {
    const DdWindowsEdit *other = plan->edits + i;
    uintptr_t at = (uintptr_t)other->address;
    if (start < at + other->length && at < start + length)
      return 0;
  }
  DdWindowsEdit *edit = plan->edits + plan->count++;
  edit->address = address;
  edit->length = length;
  memcpy(edit->before, address, length);
  memcpy(edit->after, replacement, length);
  return 1;
}
static _Noreturn void windows_fail_stop(void) {
  /* Never resume suspended peers or enter UCRT exit locks under loader lock. */
  (void)TerminateProcess(GetCurrentProcess(), 125);
  __builtin_trap();
}
static size_t windows_page_index(const DdWindowsPatches *plan, void *address) {
  size_t index = 0;
  while (index < plan->page_count && plan->pages[index].address != address)
    ++index;
  return index;
}
static int windows_edit_pages_ok(const DdWindowsPatches *plan,
                                 const DdWindowsEdit *edit,
                                 const unsigned char *page_ok) {
  uintptr_t mask = ~((uintptr_t)plan->page_size - 1);
  uintptr_t first = (uintptr_t)edit->address & mask;
  uintptr_t last = ((uintptr_t)edit->address + edit->length - 1) & mask;
  for (uintptr_t page = first;; page += plan->page_size) {
    size_t j = windows_page_index(plan, (void *)page);
    if (j == plan->page_count || !page_ok[j])
      return 0;
    if (page == last)
      break;
  }
  return 1;
}
static int windows_restore_pages(const DdWindowsPatches *plan, size_t count) {
  int valid = 1;
  for (size_t i = 0; i < count; ++i) {
    DWORD ignored;
    if (!VirtualProtect(plan->pages[i].address, plan->page_size,
                        plan->pages[i].protection, &ignored))
      valid = 0;
  }
  return valid;
}
static int windows_write_plan(DdWindowsPatches *plan) {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  plan->page_size = info.dwPageSize;
  if (plan->page_size < 16 || (plan->page_size & (plan->page_size - 1)))
    return 0;
  plan->page_count = 0;
  /* Several hooks share a page. Save and restore its protection only once. */
  uintptr_t mask = ~((uintptr_t)plan->page_size - 1);
  for (size_t i = 0; i < plan->count; ++i) {
    const DdWindowsEdit *edit = plan->edits + i;
    uintptr_t first = (uintptr_t)edit->address & mask;
    uintptr_t last = ((uintptr_t)edit->address + edit->length - 1) & mask;
    for (uintptr_t page = first;; page += plan->page_size) {
      size_t j = windows_page_index(plan, (void *)page);
      if (j == plan->page_count) {
        if (j == DD_WINDOWS_PAGES)
          return 0;
        plan->pages[plan->page_count++].address = (void *)page;
      }
      if (page == last)
        break;
    }
  }
  for (size_t i = 0; i < plan->page_count; ++i) {
    DdWindowsPage *page = plan->pages + i;
    if (!VirtualProtect(page->address, plan->page_size, PAGE_EXECUTE_READWRITE,
                        &page->protection)) {
      if (!windows_restore_pages(plan, i))
        windows_fail_stop();
      return 0;
    }
  }
  int valid = 1;
  for (size_t i = 0; i < plan->count; ++i) {
    const DdWindowsEdit *edit = plan->edits + i;
    memcpy(edit->address, edit->after, edit->length);
    if (!FlushInstructionCache(GetCurrentProcess(), edit->address,
                               edit->length) ||
        memcmp(edit->address, edit->after, edit->length))
      valid = 0;
  }
  if (valid && windows_restore_pages(plan, plan->page_count))
    return 1;
  /* An initialization failure must not leave resource and rig hooks mixed. */
  unsigned char page_ok[DD_WINDOWS_PAGES] = {0};
  int rollback_ok = 1;
  for (size_t i = 0; i < plan->page_count; ++i) {
    DWORD ignored;
    if (VirtualProtect(plan->pages[i].address, plan->page_size,
                       PAGE_EXECUTE_READWRITE, &ignored))
      page_ok[i] = 1;
    else
      rollback_ok = 0;
  }
  for (size_t i = 0; i < plan->count; ++i) {
    const DdWindowsEdit *edit = plan->edits + i;
    if (!windows_edit_pages_ok(plan, edit, page_ok)) {
      rollback_ok = 0;
      continue;
    }
    memcpy(edit->address, edit->before, edit->length);
    if (!FlushInstructionCache(GetCurrentProcess(), edit->address,
                               edit->length) ||
        memcmp(edit->address, edit->before, edit->length))
      rollback_ok = 0;
  }
  int restored = windows_restore_pages(plan, plan->page_count);
  if (!rollback_ok || !restored)
    windows_fail_stop();
  return 0;
}

#ifndef DD_WINDOWS_INLINE_THREADS
#define DD_WINDOWS_INLINE_THREADS 128U
#endif
_Static_assert(DD_WINDOWS_INLINE_THREADS > 0,
               "DD_WINDOWS_INLINE_THREADS must be positive");
enum { DD_WINDOWS_PROLOGUE_RETRIES = 3 };

typedef struct {
  HANDLE handle;
  int suspended;
} DdWindowsThread;
typedef struct {
  DdWindowsThread inline_threads[DD_WINDOWS_INLINE_THREADS];
  DdWindowsThread *threads;
  DdWindowsThread *allocated;
  size_t count, capacity;
} DdWindowsThreads;

static int windows_threads_grow(DdWindowsThreads *peers) {
  size_t capacity = peers->capacity ? peers->capacity * 2 : 8;
  if (capacity < peers->capacity ||
      capacity > SIZE_MAX / sizeof(*peers->threads))
    return 0;
  size_t bytes = capacity * sizeof(*peers->threads);
  DdWindowsThread *grown =
      VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (!grown)
    return 0;
  if (peers->count)
    memcpy(grown, peers->threads, peers->count * sizeof(*peers->threads));
  if (peers->allocated)
    (void)VirtualFree(peers->allocated, 0, MEM_RELEASE);
  peers->threads = grown;
  peers->allocated = grown;
  peers->capacity = capacity;
  return 1;
}

static void windows_resume_threads(DdWindowsThreads *peers) {
  for (size_t i = 0; i < peers->count; ++i) {
    if (peers->threads[i].suspended)
      (void)ResumeThread(peers->threads[i].handle);
    CloseHandle(peers->threads[i].handle);
  }
  if (peers->allocated)
    (void)VirtualFree(peers->allocated, 0, MEM_RELEASE);
  peers->threads = NULL;
  peers->allocated = NULL;
  peers->count = 0;
  peers->capacity = 0;
}

static int windows_rip_in_plan(const DdWindowsPatches *plan, uintptr_t rip) {
  for (size_t j = 0; j < plan->count; ++j) {
    uintptr_t start = (uintptr_t)plan->edits[j].address;
    /* At the first byte the incoming state also fits the replacement. A
     * thread midway through a replaced prologue must finish before retry.
     */
    if (rip > start && rip - start < plan->edits[j].length)
      return 1;
  }
  return 0;
}

/* A generic DLL loader can enter while the main thread is already reading
 * resources. Freeze peers for the guarded write/rollback only. Collect handles
 * into fixed stack storage first and spill via VirtualAlloc if needed, avoiding
 * the C/process heap locks entirely while under loader lock or with peers
 * stopped.
 */
static int windows_suspend_threads(const DdWindowsPatches *plan,
                                   DdWindowsThreads *peers) {
  peers->threads = peers->inline_threads;
  peers->allocated = NULL;
  peers->count = 0;
  peers->capacity = DD_WINDOWS_INLINE_THREADS;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE)
    return 0;
  THREADENTRY32 entry = {0};
  entry.dwSize = sizeof(entry);
  DWORD process = GetCurrentProcessId(), current = GetCurrentThreadId();
  int valid = Thread32First(snapshot, &entry) != 0;
  while (valid) {
    if (entry.th32OwnerProcessID == process && entry.th32ThreadID != current) {
      HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                     THREAD_QUERY_LIMITED_INFORMATION,
                                 FALSE, entry.th32ThreadID);
      if (!thread) {
        /* A thread that exited since the snapshot no longer needs freezing. */
        if (GetLastError() != ERROR_INVALID_PARAMETER) {
          valid = 0;
          break;
        }
      } else {
        if (peers->count == peers->capacity && !windows_threads_grow(peers)) {
          CloseHandle(thread);
          valid = 0;
          break;
        }
        peers->threads[peers->count++] = (DdWindowsThread){thread, 0};
      }
    }
    if (!Thread32Next(snapshot, &entry)) {
      valid = GetLastError() == ERROR_NO_MORE_FILES;
      break;
    }
  }
  CloseHandle(snapshot);
  if (!valid)
    return 0;
  unsigned prologue_retries = 0;
  for (size_t i = 0; i < peers->count; ++i) {
    DdWindowsThread *thread = peers->threads + i;
    for (;;) {
      if (SuspendThread(thread->handle) == (DWORD)-1) {
        DWORD exit_code;
        if (GetExitCodeThread(thread->handle, &exit_code) &&
            exit_code != STILL_ACTIVE)
          break;
        return 0;
      }
      thread->suspended = 1;
      CONTEXT context = {0};
      context.ContextFlags = CONTEXT_CONTROL;
      if (!GetThreadContext(thread->handle, &context))
        return 0;
      if (!windows_rip_in_plan(plan, (uintptr_t)context.Rip))
        break;
      if (prologue_retries >= DD_WINDOWS_PROLOGUE_RETRIES)
        return 0;
      if (ResumeThread(thread->handle) == (DWORD)-1)
        return 0;
      thread->suspended = 0;
      ++prologue_retries;
      (void)SwitchToThread();
    }
  }
  return 1;
}

static int windows_commit(DdWindowsPatches *plan) {
  DdWindowsThreads peers = {0};
  int frozen = windows_suspend_threads(plan, &peers);
  int committed = frozen && windows_write_plan(plan);
  windows_resume_threads(&peers);
  return committed;
}
#endif
