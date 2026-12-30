"""Linux environment and Windows INI configuration regressions."""

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from darkest_dungeon_patches.paths import COMMON_NATIVE, CONFIG_SCRIPTS

CONFIG_ENVIRONMENT = (
    "DD_PATCH_CONFIG",
    "DD_PATCH_LOG",
    "DD_RESOURCE_BUFFER_MIB",
    "DD_CACHE_INITIAL_CAPACITY",
    "DD_HIDE_VANILLA_SKINS",
    "DD_LOG_TO_FILE",
    "DD_LOG_FILE",
    "DD_LOADBUFFER_PATCH",
)


class PatchConfigTest(unittest.TestCase):
    def compile(self, root, windows=False):
        source = root / "config.c"
        source.write_text(r"""#define _GNU_SOURCE
#include "patch_config.h"
int main(void) {
  dd_runtime_init((const void *)main);
  dd_patch_log(2,"OWN_CONFIG_LOG_MARKER\n");
  printf("%u %zu %d %d\n",dd_config.resource_buffer_mib,
         dd_config.cache_initial_capacity,dd_config.log_to_file,
         dd_config.hide_vanilla_skins);
  return 0;
}
""")
        binary = root / ("config.exe" if windows else "config")
        compiler = os.environ["DD_WINDOWS_CC"] if windows else "clang"
        subprocess.run(
            [
                compiler,
                "-std=c11",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(COMMON_NATIVE),
                str(source),
                "-o",
                str(binary),
            ],
            check=True,
        )
        return binary

    def run_fixture(self, binary, cwd, windows=False, **overrides):
        environment = dict(os.environ, WINEDEBUG="-all")
        for name in CONFIG_ENVIRONMENT:
            environment.pop(name, None)
        environment.update(overrides)
        result = subprocess.run(
            [*([os.environ["DD_WINDOWS_RUNNER"]] if windows else []), str(binary)],
            cwd=cwd,
            env=environment,
            capture_output=True,
            text=True,
            timeout=60 if windows else 5,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def require_windows(self):
        if not all(os.getenv(n) for n in ("DD_WINDOWS_CC", "DD_WINDOWS_RUNNER")):
            self.skipTest("Set DD_WINDOWS_CC and DD_WINDOWS_RUNNER for native fixtures")

    def test_linux_uses_environment_and_never_opens_ini(self):
        with tempfile.TemporaryDirectory(prefix="dd-env-only-") as directory:
            root = Path(directory)
            module, work = root / "module", root / "cwd"
            module.mkdir()
            work.mkdir()
            binary = self.compile(module)
            # Opening either FIFO for reading would block the child and fail its timeout.
            os.mkfifo(module / "dd_engine_patch.ini")
            os.mkfifo(root / "explicit.ini")
            (work / "dd_engine_patch.ini").write_text(
                "[memory]\nresource_buffer_mib=99\n[logging]\nlog_to_file=1\n"
            )
            result = self.run_fixture(binary, work, DD_PATCH_CONFIG=str(root / "explicit.ini"))
            self.assertEqual(result.stdout.strip(), "32 16 0 1")
            result = self.run_fixture(
                binary,
                work,
                DD_PATCH_CONFIG=str(root / "explicit.ini"),
                DD_RESOURCE_BUFFER_MIB="64",
                DD_CACHE_INITIAL_CAPACITY="3",
                DD_HIDE_VANILLA_SKINS="0",
            )
            self.assertEqual(result.stdout.strip(), "64 3 0 0")
            self.assertFalse(list(work.glob("*.log")))

    def test_linux_utf8_log_append_disable_and_unavailable_directory(self):
        with tempfile.TemporaryDirectory(prefix="dd-env-log-") as directory:
            root = Path(directory)
            module, work = root / "module", root / "日志目录"
            module.mkdir()
            work.mkdir()
            binary = self.compile(module)
            for _ in range(2):
                result = self.run_fixture(binary, work, DD_LOG_TO_FILE="1", DD_LOG_FILE="诊断.log")
                self.assertEqual(result.stdout.strip(), "32 16 1 1")
            log = work / "诊断.log"
            self.assertEqual(log.read_text().count("OWN_CONFIG_LOG_MARKER"), 2)
            before = log.read_bytes()
            self.run_fixture(binary, work, DD_LOG_TO_FILE="0", DD_LOG_FILE="诊断.log")
            self.assertEqual(log.read_bytes(), before)
            self.assertFalse(list(module.glob("*.log")))
            result = self.run_fixture(
                binary, work, DD_LOG_TO_FILE="1", DD_LOG_FILE="missing/diagnostic.log"
            )
            self.assertEqual(result.stdout.strip(), "32 16 1 1")
            self.assertIn("DD_PATCH_LOG_UNAVAILABLE", result.stderr)

    def test_linux_legacy_log_path_and_explicit_switch_precedence(self):
        with tempfile.TemporaryDirectory(prefix="dd-env-legacy-") as directory:
            root = Path(directory)
            binary = self.compile(root)
            legacy = root / "legacy.log"
            result = self.run_fixture(binary, root, DD_PATCH_LOG=str(legacy))
            self.assertEqual(result.stdout.strip(), "32 16 1 1")
            before = legacy.read_bytes()
            result = self.run_fixture(binary, root, DD_PATCH_LOG=str(legacy), DD_LOG_TO_FILE="0")
            self.assertEqual(result.stdout.strip(), "32 16 0 1")
            self.assertEqual(legacy.read_bytes(), before)
            canonical = root / "selected.log"
            self.run_fixture(binary, root, DD_PATCH_LOG=str(legacy), DD_LOG_FILE=str(canonical))
            self.assertFalse(canonical.exists())
            self.run_fixture(
                binary,
                root,
                DD_PATCH_LOG=str(legacy),
                DD_LOG_FILE=str(canonical),
                DD_LOG_TO_FILE="1",
            )
            self.assertIn("OWN_CONFIG_LOG_MARKER", canonical.read_text())
            self.assertEqual(legacy.read_bytes(), before)

    def test_linux_invalid_environment_retains_defaults(self):
        with tempfile.TemporaryDirectory(prefix="dd-env-invalid-") as directory:
            root = Path(directory)
            binary = self.compile(root)
            for value in ("0", "5", "2048", "32junk", "32.5", "999999999999999999999999999"):
                result = self.run_fixture(binary, root, DD_RESOURCE_BUFFER_MIB=value)
                self.assertEqual(result.stdout.strip(), "32 16 0 1")
                self.assertIn("DD_PATCH_CONFIG_INVALID fields=1", result.stderr)
            self.assertEqual(
                self.run_fixture(binary, root, DD_RESOURCE_BUFFER_MIB="6").stdout.strip(),
                "6 16 0 1",
            )
            result = self.run_fixture(
                binary,
                root,
                DD_CACHE_INITIAL_CAPACITY="0",
                DD_HIDE_VANILLA_SKINS="2",
                DD_LOG_TO_FILE="true",
                DD_LOG_FILE="",
            )
            self.assertEqual(result.stdout.strip(), "32 16 0 1")
            self.assertIn("DD_PATCH_CONFIG_INVALID fields=4", result.stderr)
            for overrides in (
                {"DD_CACHE_INITIAL_CAPACITY": "18446744073709551615"},
                {"DD_LOG_FILE": "x" * 5000},
            ):
                result = self.run_fixture(binary, root, **overrides)
                self.assertEqual(result.stdout.strip(), "32 16 0 1")
                self.assertIn("DD_PATCH_CONFIG_INVALID fields=1", result.stderr)
            for value in ("0", "1", "2", "-1", "true"):
                result = self.run_fixture(binary, root, DD_HIDE_VANILLA_SKINS=value)
                self.assertEqual(result.stdout.strip(), "32 16 0 " + ("0" if value == "0" else "1"))

    def test_windows_module_ini_utf8_logs_and_explicit_path(self):
        self.require_windows()
        with tempfile.TemporaryDirectory(prefix="dd-win-config-") as directory:
            root = Path(directory)
            module, work = root / "补丁目录", root / "cwd"
            module.mkdir()
            work.mkdir()
            (work / "dd_engine_patch.ini").write_text("[memory]\nresource_buffer_mib=99\n")
            binary = self.compile(module, True)
            self.assertEqual(self.run_fixture(binary, work, True).stdout.strip(), "32 16 0 1")
            config = module / "dd_engine_patch.ini"
            config.write_bytes((CONFIG_SCRIPTS / config.name).read_bytes())
            self.assertEqual(self.run_fixture(binary, work, True).stdout.strip(), "32 16 0 1")
            self.assertFalse(list(module.glob("*.log")))
            config.write_text(
                "\ufeff[memory]\r\nresource_buffer_mib=64\r\ncache_initial_capacity=3\r\n[logging]\r\nlog_to_file=1\r\nlog_file=诊断.log\r\n"
            )
            for _ in range(2):
                result = self.run_fixture(
                    binary,
                    work,
                    True,
                    DD_RESOURCE_BUFFER_MIB="128",
                    DD_CACHE_INITIAL_CAPACITY="99",
                    DD_HIDE_VANILLA_SKINS="0",
                    DD_LOG_TO_FILE="0",
                )
                self.assertEqual(result.stdout.strip(), "64 3 1 1")
            log = module / "诊断.log"
            self.assertEqual(log.read_text().count("OWN_CONFIG_LOG_MARKER"), 2)
            before = log.read_bytes()
            config.write_text("[logging]\nlog_to_file=0\nlog_file=诊断.log\n")
            self.assertEqual(self.run_fixture(binary, work, True).stdout.strip(), "32 16 0 1")
            self.assertEqual(log.read_bytes(), before)
            override = module / "指定配置"
            override.mkdir()
            custom = override / "settings.ini"
            custom.write_text(
                "[memory]\nresource_buffer_mib=48\n[skins]\nhide_vanilla_skins=0\n[logging]\nlog_to_file=1\nlog_file=指定日志.log\n"
            )
            result = self.run_fixture(binary, work, True, DD_PATCH_CONFIG=str(custom))
            self.assertEqual(result.stdout.strip(), "48 16 1 0")
            self.assertIn("OWN_CONFIG_LOG_MARKER", (override / "指定日志.log").read_text())
            custom.write_text("[logging]\nlog_to_file=1\nlog_file=missing/diagnostic.log\n")
            self.assertEqual(
                self.run_fixture(binary, work, True, DD_PATCH_CONFIG=str(custom)).stdout.strip(),
                "32 16 1 1",
            )

    def test_windows_invalid_ini_retains_defaults_and_valid_duplicates(self):
        self.require_windows()
        with tempfile.TemporaryDirectory(prefix="dd-win-invalid-") as directory:
            root = Path(directory)
            binary = self.compile(root, True)
            config = root / "dd_engine_patch.ini"
            config.write_text(
                "[memory]\nresource_buffer_mib=64\nresource_buffer_mib=-1\ncache_initial_capacity=0\ncache_initial_capacity=184467440737095516160\n[logging]\nlog_to_file=2\nlog_file=\n"
            )
            self.assertEqual(self.run_fixture(binary, root, True).stdout.strip(), "64 16 0 1")
            for value in ("0", "6", "2048", "32junk", "32.5"):
                config.write_text("[memory]\nresource_buffer_mib=" + value + "\n")
                self.assertEqual(self.run_fixture(binary, root, True).stdout.strip(), "32 16 0 1")
            config.write_text("[memory]\n" + "x" * 9000 + "\nresource_buffer_mib=48\n")
            self.assertEqual(self.run_fixture(binary, root, True).stdout.strip(), "48 16 0 1")

    def test_linux_concurrent_runtime_init_and_file_limit(self):
        with tempfile.TemporaryDirectory(prefix="dd-env-mt-") as directory:
            root = Path(directory)
            probe_src = root / "tsan_probe.c"
            probe_bin = root / "tsan_probe"
            probe_src.write_text(
                "#include <pthread.h>\n"
                "static void *fn(void *p) { return p; }\n"
                "int main(void) {\n"
                "  pthread_t t;\n"
                "  pthread_create(&t, 0, fn, 0);\n"
                "  pthread_join(t, 0);\n"
                "  return 0;\n"
                "}\n",
                encoding="utf-8",
            )
            probe_compile = subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-fsanitize=thread",
                    "-pthread",
                    str(probe_src),
                    "-o",
                    str(probe_bin),
                ],
                capture_output=True,
                text=True,
            )
            tsan_ok = (
                probe_compile.returncode == 0
                and subprocess.run([str(probe_bin)], capture_output=True, text=True).returncode == 0
            )
            sanitizer = "-fsanitize=thread" if tsan_ok else "-fsanitize=address,undefined"
            source = root / "mt_config.c"
            source.write_text(
                r"""#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include "patch_config.h"

static atomic_int start_flag;

static void *worker(void *arg) {
  (void)arg;
  while (!atomic_load_explicit(&start_flag, memory_order_acquire)) {
  }
  dd_runtime_init((const void *)worker);
  assert(dd_config.resource_buffer_mib == 48U);
  assert(dd_config.cache_initial_capacity == 5U);
  assert(dd_config.log_to_file == 1);
  assert(dd_config.hide_vanilla_skins == 0);
  dd_patch_log(2, "THREAD_CONFIG_MARKER\n");
  return NULL;
}

int main(void) {
  pthread_t threads[8];
  for (size_t i = 0; i < 8; ++i)
    assert(!pthread_create(&threads[i], NULL, worker, NULL));
  atomic_store_explicit(&start_flag, 1, memory_order_release);
  for (size_t i = 0; i < 8; ++i)
    assert(!pthread_join(threads[i], NULL));
  assert(dd_rig_file_limit() == 6U * DD_MIB);
  assert(!setenv("DD_LOADBUFFER_PATCH", "0", 1));
  assert(dd_rig_file_limit() == 6U * DD_MIB);
  assert(!setenv("DD_LOADBUFFER_PATCH", "1", 1));
  assert(dd_rig_file_limit() == 48U * DD_MIB);
  puts("OWN_MT_CONFIG_OK");
  return 0;
}
""",
                encoding="utf-8",
            )
            binary = root / "mt_config"
            subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    sanitizer,
                    "-pthread",
                    "-I",
                    str(COMMON_NATIVE),
                    str(source),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            log = root / "mt.log"
            result = self.run_fixture(
                binary,
                root,
                DD_RESOURCE_BUFFER_MIB="48",
                DD_CACHE_INITIAL_CAPACITY="5",
                DD_HIDE_VANILLA_SKINS="0",
                DD_LOG_TO_FILE="1",
                DD_LOG_FILE=str(log),
            )
            self.assertIn("OWN_MT_CONFIG_OK", result.stdout)
            self.assertNotIn("ThreadSanitizer", result.stderr)
            self.assertNotIn("AddressSanitizer", result.stderr)
            self.assertEqual(result.stderr.count("DD_PATCH_CONFIG "), 1, result.stderr)
            log_text = log.read_text(encoding="utf-8")
            self.assertEqual(log_text.count("DD_PATCH_CONFIG "), 1, log_text)
            self.assertEqual(log_text.count("THREAD_CONFIG_MARKER"), 8, log_text)

    def test_windows_visibility_default_and_explicit_switch(self):
        self.require_windows()
        with tempfile.TemporaryDirectory(prefix="dd-win-skins-") as directory:
            root = Path(directory)
            binary = self.compile(root, True)
            config = root / "dd_engine_patch.ini"
            self.assertEqual(self.run_fixture(binary, root, True).stdout.strip(), "32 16 0 1")
            config.write_text("[skins]\n")
            self.assertEqual(self.run_fixture(binary, root, True).stdout.strip(), "32 16 0 1")
            for value in ("0", "1", "2", "-1", "true"):
                config.write_text("[skins]\nhide_vanilla_skins=" + value + "\n")
                result = self.run_fixture(binary, root, True)
                self.assertEqual(result.stdout.strip(), "32 16 0 " + ("0" if value == "0" else "1"))

    def test_windows_win32_ini_deferred_utf8_log_and_runtime_limit(self):
        self.require_windows()
        with tempfile.TemporaryDirectory(prefix="dd-win-loader-config-") as directory:
            root = Path(directory)
            module = root / "补丁目录"
            module.mkdir()
            source = module / "win32_config.c"
            source.write_text(
                r"""#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Verify Windows patch_config.h uses pure Win32 I/O without CRT stdio/heap. */
#define _wfopen DD_FORBIDDEN_WFOPEN
#define fopen DD_FORBIDDEN_FOPEN
#define fread DD_FORBIDDEN_FREAD
#define fgets DD_FORBIDDEN_FGETS
#define fgetc DD_FORBIDDEN_FGETC
#define fclose DD_FORBIDDEN_FCLOSE
#define fwrite DD_FORBIDDEN_FWRITE
#define fflush DD_FORBIDDEN_FFLUSH
#define malloc DD_FORBIDDEN_MALLOC
#define calloc DD_FORBIDDEN_CALLOC
#define realloc DD_FORBIDDEN_REALLOC
#define free DD_FORBIDDEN_FREE
#include "patch_config.h"
#undef _wfopen
#undef fopen
#undef fread
#undef fgets
#undef fgetc
#undef fclose
#undef fwrite
#undef fflush
#undef malloc
#undef calloc
#undef realloc
#undef free

static volatile LONG start_flag;

static DWORD WINAPI init_worker(LPVOID unused) {
  (void)unused;
  while (!InterlockedCompareExchange(&start_flag, 1, 1))
    SwitchToThread();
  dd_runtime_init((const void *)init_worker);
  assert(dd_config.resource_buffer_mib == 64U);
  assert(dd_config.cache_initial_capacity == 7U);
  assert(dd_config.log_to_file == 1);
  assert(dd_config.hide_vanilla_skins == 0);
  return 0;
}

int main(void) {
  char mode[32] = {0};
  GetEnvironmentVariableA("DD_TEST_MODE", mode, sizeof(mode));
  wchar_t log_path[4096] = {0};
  DWORD exe_len = GetModuleFileNameW(NULL, log_path, 4096);
  assert(exe_len > 0 && exe_len < 4096);
  wchar_t *sep = wcsrchr(log_path, L'\\');
  wchar_t *slash = wcsrchr(log_path, L'/');
  if (slash && (!sep || slash > sep))
    sep = slash;
  assert(sep);
  wcscpy(sep + 1, L"\u8bca\u65ad\u5ef6\u540e.log");
  assert(GetFileAttributesW(log_path) == INVALID_FILE_ATTRIBUTES);

  if (!strcmp(mode, "init_only")) {
    HANDLE threads[4];
    for (int i = 0; i < 4; ++i) {
      threads[i] = CreateThread(NULL, 0, init_worker, NULL, 0, NULL);
      assert(threads[i]);
    }
    InterlockedExchange(&start_flag, 1);
    assert(WaitForMultipleObjects(4, threads, TRUE, 5000) == WAIT_OBJECT_0);
    for (int i = 0; i < 4; ++i)
      CloseHandle(threads[i]);
    /* dd_runtime_init itself must not open the log file eagerly. */
    assert(GetFileAttributesW(log_path) == INVALID_FILE_ATTRIBUTES);
    dd_log_flush();
    assert(GetFileAttributesW(log_path) != INVALID_FILE_ATTRIBUTES);
  } else {
    dd_log_defer_enter();
    dd_runtime_init((const void *)main);
    dd_patch_log(2, "DEFERRED_STARTUP_LINE\n");
    assert(GetFileAttributesW(log_path) == INVALID_FILE_ATTRIBUTES);
    dd_log_defer_leave();
    assert(GetFileAttributesW(log_path) == INVALID_FILE_ATTRIBUTES);
    if (!strcmp(mode, "flush")) {
      dd_log_flush();
      assert(GetFileAttributesW(log_path) != INVALID_FILE_ATTRIBUTES);
    } else {
      dd_patch_log(2, "SAFE_POINT_LINE\n");
      assert(GetFileAttributesW(log_path) != INVALID_FILE_ATTRIBUTES);
    }
  }

  /* Verify DD_LOADBUFFER_PATCH runtime SetEnvironmentVariableA consistency. */
  char expect_initial[16] = {0};
  DWORD has_initial =
      GetEnvironmentVariableA("DD_TEST_EXPECT_INITIAL_DISABLED",
                              expect_initial, sizeof(expect_initial));
  if (has_initial && !strcmp(expect_initial, "1")) {
    assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 0);
    assert(dd_rig_file_limit() == 16U * DD_MIB);
  } else {
    assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 1);
    assert(dd_rig_file_limit() == 64U * DD_MIB);
  }
  assert(SetEnvironmentVariableA("DD_LOADBUFFER_PATCH", "0"));
  assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 0);
  assert(dd_rig_file_limit() == 16U * DD_MIB);
  assert(SetEnvironmentVariableA("DD_LOADBUFFER_PATCH", "1"));
  assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 1);
  assert(dd_rig_file_limit() == 64U * DD_MIB);
  assert(SetEnvironmentVariableA("DD_LOADBUFFER_PATCH",
                                 "0123456789abcdef0123456789"));
  assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 1);
  assert(dd_rig_file_limit() == 64U * DD_MIB);
  assert(SetEnvironmentVariableA("DD_LOADBUFFER_PATCH", ""));
  assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 1);
  assert(dd_rig_file_limit() == 64U * DD_MIB);
  assert(SetEnvironmentVariableA("DD_LOADBUFFER_PATCH", NULL));
  assert(dd_windows_option("DD_LOADBUFFER_PATCH") == 1);
  assert(dd_rig_file_limit() == 64U * DD_MIB);

  puts("OWN_WIN32_CONFIG_DEFERRED_OK");
  return 0;
}
""",
                encoding="utf-8",
            )
            binary = module / "win32_config.exe"
            subprocess.run(
                [
                    os.environ["DD_WINDOWS_CC"],
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(COMMON_NATIVE),
                    str(source),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            # Multi-chunk (> 4096 bytes) UTF-8 INI with BOM, CRLF, and > 8192-byte line recovery.
            padding = "# " + ("chunk-boundary-comment-" * 200) + "\r\n"
            config = module / "dd_engine_patch.ini"
            config.write_text(
                "\ufeff[memory]\r\n"
                + padding
                + "resource_buffer_mib=64\r\n"
                + ("x" * 9000)
                + "\r\n"
                + "cache_initial_capacity=7\r\n"
                + "[skins]\r\n"
                + "hide_vanilla_skins=0\r\n"
                + "[logging]\r\n"
                + "log_to_file=1\r\n"
                + "log_file=诊断延后.log\r\n",
                encoding="utf-8",
            )
            log = module / "诊断延后.log"
            for mode, extra_env in (
                ("init_only", {}),
                ("flush", {}),
                ("log", {"DD_LOADBUFFER_PATCH": "0", "DD_TEST_EXPECT_INITIAL_DISABLED": "1"}),
            ):
                with self.subTest(mode=mode):
                    log.unlink(missing_ok=True)
                    result = self.run_fixture(
                        binary,
                        root,
                        True,
                        DD_TEST_MODE=mode,
                        **extra_env,
                    )
                    self.assertIn("OWN_WIN32_CONFIG_DEFERRED_OK", result.stdout)
                    text = log.read_text(encoding="utf-8")
                    self.assertEqual(text.count("DD_PATCH_CONFIG "), 1, text)
                    self.assertIn(
                        "buffer_mib=64 cache_initial=7 log_to_file=1 hide_vanilla_skins=0",
                        text,
                    )
                    self.assertIn("DD_PATCH_CONFIG_INVALID fields=1", text)
                    if mode in ("flush", "log"):
                        self.assertIn("DEFERRED_STARTUP_LINE", text)
                        self.assertLess(
                            text.index("DD_PATCH_CONFIG "),
                            text.index("DEFERRED_STARTUP_LINE"),
                        )
                    if mode == "log":
                        self.assertIn("SAFE_POINT_LINE", text)
                        self.assertLess(
                            text.index("DEFERRED_STARTUP_LINE"),
                            text.index("SAFE_POINT_LINE"),
                        )
