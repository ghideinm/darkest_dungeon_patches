"""Code-only compatibility checks using generated ELF files and programs."""

import hashlib
import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from darkest_dungeon_patches.paths import COMMON_NATIVE, LINUX_NATIVE

COMPILE_TIMEOUT = 60
RUN_TIMEOUT = 30


class PreloadCompatibilityTest(unittest.TestCase):
    def test_resource_and_canvas_transactions_on_synthetic_memory(self):
        with tempfile.TemporaryDirectory(prefix="dd-resource-unit-") as directory:
            binary = Path(directory) / "resource_selftest"
            subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-DDD_PATCH_SELFTEST",
                    str(LINUX_NATIVE / "resource_loading_patch.c"),
                    "-ldl",
                    "-lm",
                    "-o",
                    str(binary),
                ],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            result = subprocess.run(
                [str(binary)], capture_output=True, text=True, timeout=RUN_TIMEOUT
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_unknown_layout_logs_and_continues_to_main(self):
        with tempfile.TemporaryDirectory(prefix="dd-preload-fixture-") as directory:
            root = Path(directory)
            source = root / "program.c"
            source.write_text(
                '#include <stdio.h>\nint main(void){puts("FIXTURE_MAIN");return 0;}\n'
            )
            # The game basename selects the hooks; this is our own tiny ELF.
            binary = root / "darkest.bin.x86_64"
            libraries = [root / "resource.so", root / "rig.so"]
            common = ["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
            subprocess.run(
                [*common, str(source), "-o", str(binary)],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            for source, library in zip(
                [LINUX_NATIVE / "resource_loading_patch.c", COMMON_NATIVE / "skin_rig_patch.c"],
                libraries,
                strict=True,
            ):
                subprocess.run(
                    [*common, "-fPIC", "-shared", str(source), "-ldl", "-lm", "-o", str(library)],
                    check=True,
                    timeout=COMPILE_TIMEOUT,
                )
            log = root / "patch.log"
            result = subprocess.run(
                [str(binary)],
                capture_output=True,
                text=True,
                timeout=RUN_TIMEOUT,
                env=dict(
                    os.environ,
                    LD_PRELOAD=":".join(map(str, libraries)),
                    DD_RIG_RUNTIME="1",
                    DD_NATIVE_RENDER="1",
                    DD_LOADBUFFER_PATCH="1",
                    DD_PATCH_LOG=str(log),
                ),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("FIXTURE_MAIN", result.stdout)
            for message in (
                "DD_LOADBUFFER_PATCH_SKIPPED",
                "DD_NATIVE_RENDER_PATCH_SKIPPED",
                "DD_RIG_PATCH_SKIPPED",
            ):
                self.assertIn(message, log.read_text())

    def test_preload_follows_relocated_code_and_data(self):
        from address_fixtures import make_fixture

        with tempfile.TemporaryDirectory(prefix="dd-moved-elf-") as directory:
            root = Path(directory)
            libraries = [root / "resource.so", root / "rig.so"]
            common = ["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
            previous_header = None
            for index, (code, data) in enumerate(((0x800000, 0x900000), (0x1400000, 0x1900000))):
                fixture = make_fixture(
                    root, "linux", code, data, actor_offset=0x1070 if index == 0 else 0x10E0
                )
                if previous_header is None:
                    previous_header = fixture.header.read_bytes()
                    for source, library in zip(
                        [
                            LINUX_NATIVE / "resource_loading_patch.c",
                            COMMON_NATIVE / "skin_rig_patch.c",
                        ],
                        libraries,
                        strict=True,
                    ):
                        subprocess.run(
                            [
                                *common,
                                '-DDD_ADDRESS_TEST_PROFILE="' + str(fixture.header) + '"',
                                "-fPIC",
                                "-shared",
                                str(source),
                                "-ldl",
                                "-lm",
                                "-o",
                                str(library),
                            ],
                            check=True,
                            timeout=COMPILE_TIMEOUT,
                        )
                else:
                    self.assertEqual(previous_header, fixture.header.read_bytes())
                work = root / str(index)
                work.mkdir()
                expected_capacity = (32 if index == 0 else 64) * 1024 * 1024
                (work / "code.bin").write_bytes(fixture.code)
                (work / "data.bin").write_bytes(fixture.data)
                assembly = work / "sections.s"
                assembly.write_text(
                    '.section .ddsig,"ax",@progbits\n.incbin "'
                    + str(work / "code.bin")
                    + '"\n.section .dddata,"aw",@progbits\n.incbin "'
                    + str(work / "data.bin")
                    + '"\n.section .note.GNU-stack,"",@progbits\n'
                )
                source = work / "main.c"
                source.write_text(
                    "#include <stdio.h>\n#include <stdint.h>\nint main(void){\n"
                    + "".join(
                        "if(*(const uint32_t *)(uintptr_t)"
                        + str(fixture.symbols[f"RESOURCE_{i}"] + 1)
                        + f" != {expected_capacity}) return 2;\n"
                        for i in range(7)
                    )
                    + "".join(
                        "if(*(const unsigned char *)(uintptr_t)"
                        + str(fixture.symbols[name])
                        + " != 0xe9) return 3;\n"
                        for name in ("HOOK_COLOUR", "HOOK_PREVIEW", "HOOK_TEXTURE")
                    )
                    + 'puts("MOVED_FIXTURE_MAIN");return 0;}\n'
                )
                binary = work / "darkest.bin.x86_64"
                subprocess.run(
                    [
                        *common,
                        "-fno-pie",
                        "-no-pie",
                        str(source),
                        str(assembly),
                        f"-Wl,--section-start=.ddsig={code:#x}",
                        f"-Wl,--section-start=.dddata={data:#x}",
                        "-o",
                        str(binary),
                    ],
                    check=True,
                    timeout=COMPILE_TIMEOUT,
                )
                result = subprocess.run(
                    [str(binary)],
                    capture_output=True,
                    text=True,
                    timeout=RUN_TIMEOUT,
                    env=dict(
                        os.environ,
                        LD_PRELOAD=":".join(map(str, libraries)),
                        DD_RIG_RUNTIME="1",
                        DD_NATIVE_RENDER="1",
                        DD_LOADBUFFER_PATCH="1",
                        DD_PATCH_LOG="",
                        DD_RESOURCE_BUFFER_MIB="32" if index == 0 else "64",
                        DD_CACHE_INITIAL_CAPACITY="16" if index == 0 else "3",
                    ),
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("MOVED_FIXTURE_MAIN", result.stdout)
                self.assertIn(
                    "actor_sprite_offset=" + format(fixture.symbols["ACTOR_SPRITE_FIELD"], "x"),
                    result.stderr,
                )
                for message in (
                    "DD_LOADBUFFER_PATCH_APPLIED",
                    "DD_NATIVE_RENDER_PATCH_APPLIED",
                    "DD_RIG_PATCH_APPLIED",
                ):
                    self.assertIn(message, result.stderr)

                if index == 1:
                    # Mismatched independently extracted offsets must leave
                    # all rig hooks untouched, while our own main still runs.
                    marker = hashlib.blake2s(
                        b"dd fixture ACTOR_SPRITE_VERIFY", digest_size=16
                    ).digest()
                    raw = bytearray(binary.read_bytes())
                    capture = raw.index(marker) - 4
                    struct.pack_into("<I", raw, capture, 0x1100)
                    binary.write_bytes(raw)
                    mismatch = subprocess.run(
                        [str(binary)],
                        capture_output=True,
                        text=True,
                        timeout=RUN_TIMEOUT,
                        env=dict(
                            os.environ,
                            LD_PRELOAD=":".join(map(str, libraries)),
                            DD_RIG_RUNTIME="1",
                            DD_NATIVE_RENDER="1",
                            DD_LOADBUFFER_PATCH="1",
                            DD_PATCH_LOG="",
                            DD_RESOURCE_BUFFER_MIB="64",
                            DD_CACHE_INITIAL_CAPACITY="3",
                        ),
                    )
                    self.assertEqual(mismatch.returncode, 3, mismatch.stderr)
                    self.assertIn("actor_sprite_field_mismatch", mismatch.stderr)
                    self.assertNotIn("DD_RIG_PATCH_APPLIED", mismatch.stderr)

    def test_preload_patches_pie_executable_above_4gib(self):
        from address_fixtures import make_fixture

        with tempfile.TemporaryDirectory(prefix="dd-pie-elf-") as directory:
            root = Path(directory)
            code, data = 0x800000, 0x900000
            fixture = make_fixture(root, "linux", code, data, actor_offset=0x1070)
            libraries = [root / "resource.so", root / "rig.so"]
            common = ["clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
            for source, library in zip(
                [LINUX_NATIVE / "resource_loading_patch.c", COMMON_NATIVE / "skin_rig_patch.c"],
                libraries,
                strict=True,
            ):
                subprocess.run(
                    [
                        *common,
                        '-DDD_ADDRESS_TEST_PROFILE="' + str(fixture.header) + '"',
                        "-fPIC",
                        "-shared",
                        str(source),
                        "-ldl",
                        "-lm",
                        "-o",
                        str(library),
                    ],
                    check=True,
                    timeout=COMPILE_TIMEOUT,
                )

            (root / "code.bin").write_bytes(fixture.code)
            (root / "data.bin").write_bytes(fixture.data)
            assembly = root / "sections.s"
            assembly.write_text(
                '.section .ddsig,"ax",@progbits\n.globl dd_fixture_code\ndd_fixture_code:\n'
                '.incbin "'
                + str(root / "code.bin")
                + '"\n.section .dddata,"aw",@progbits\n.globl dd_fixture_data\ndd_fixture_data:\n'
                '.incbin "' + str(root / "data.bin") + '"\n.section .note.GNU-stack,"",@progbits\n'
            )

            expected_capacity = 32 * 1024 * 1024
            hook_checks = [
                ("HOOK_NEW", "0xe8", 0),
                ("HOOK_COLOUR", "0xe9", 96),
                ("HOOK_PREVIEW", "0xe9", 160),
                ("HOOK_TEXTURE", "0xe9", 224),
            ]
            source = root / "main.c"
            source.write_text(
                "#include <limits.h>\n"
                "#include <stdint.h>\n"
                "#include <stdio.h>\n"
                "#include <string.h>\n"
                "#include <unistd.h>\n"
                "extern const unsigned char dd_fixture_code[];\n"
                "static int check_hook(uintptr_t site, unsigned char expected_op,\n"
                "                      size_t stub_offset, uintptr_t page_mask,\n"
                "                      uintptr_t *stub_page) {\n"
                "  const unsigned char *code = (const unsigned char *)site;\n"
                "  if (code[0] != expected_op) return 1;\n"
                "  int32_t disp = 0;\n"
                "  memcpy(&disp, code + 1, sizeof(disp));\n"
                "  int64_t next = (int64_t)(site + 5);\n"
                "  int64_t target_signed = next + (int64_t)disp;\n"
                "  int64_t delta = target_signed - next;\n"
                "  if (delta < INT32_MIN || delta > INT32_MAX) return 2;\n"
                "  uintptr_t target = (uintptr_t)target_signed;\n"
                "  if (target <= 0xffffffffULL) return 3;\n"
                "  uintptr_t page = target - stub_offset;\n"
                "  if (page & page_mask) return 4;\n"
                "  if (*stub_page == 0) *stub_page = page;\n"
                "  else if (*stub_page != page) return 5;\n"
                "  const unsigned char *stub = (const unsigned char *)target;\n"
                "  if (stub_offset == 0) {\n"
                '    if (memcmp(stub, "\\x48\\x89\\xda\\x48\\xb8", 5) != 0) return 6;\n'
                '    if (memcmp(stub + 13, "\\xff\\xe0", 2) != 0) return 7;\n'
                "  } else {\n"
                '    if (memcmp(stub, "\\x48\\xb8", 2) != 0) return 8;\n'
                '    if (memcmp(stub + 10, "\\xff\\xe0", 2) != 0) return 9;\n'
                "  }\n"
                "  return 0;\n"
                "}\n"
                "int main(void) {\n"
                "  long page_size = sysconf(_SC_PAGESIZE);\n"
                "  if (page_size < 4096) return 12;\n"
                "  uintptr_t page_mask = (uintptr_t)page_size - 1;\n"
                "  uintptr_t base = (uintptr_t)dd_fixture_code;\n"
                "  if (base <= 0xffffffffULL) return 10;\n"
                + "".join(
                    "  if (*(const uint32_t *)(base + "
                    + str(fixture.symbols[f"RESOURCE_{i}"] - code + 1)
                    + f") != {expected_capacity}) return 11;\n"
                    for i in range(7)
                )
                + "  uintptr_t stub_page = 0;\n"
                + "".join(
                    f"  if (check_hook(base + {fixture.symbols[name] - code}, "
                    f"{opcode}, {offset}, page_mask, &stub_page) != 0) return {20 + idx};\n"
                    for idx, (name, opcode, offset) in enumerate(hook_checks)
                )
                + '  puts("PIE_FIXTURE_MAIN");\n'
                "  return 0;\n"
                "}\n"
            )

            binary = root / "darkest.bin.x86_64"
            subprocess.run(
                [
                    *common,
                    "-fPIE",
                    "-pie",
                    str(source),
                    str(assembly),
                    f"-Wl,--section-start=.ddsig={code:#x}",
                    f"-Wl,--section-start=.dddata={data:#x}",
                    "-o",
                    str(binary),
                ],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            result = subprocess.run(
                [str(binary)],
                capture_output=True,
                text=True,
                timeout=RUN_TIMEOUT,
                env=dict(
                    os.environ,
                    LD_PRELOAD=":".join(map(str, libraries)),
                    DD_RIG_RUNTIME="1",
                    DD_NATIVE_RENDER="1",
                    DD_LOADBUFFER_PATCH="1",
                    DD_PATCH_LOG="",
                    DD_RESOURCE_BUFFER_MIB="32",
                    DD_CACHE_INITIAL_CAPACITY="16",
                ),
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PIE_FIXTURE_MAIN", result.stdout)
            for message in (
                "DD_LOADBUFFER_PATCH_APPLIED",
                "DD_NATIVE_RENDER_PATCH_APPLIED",
                "DD_RIG_PATCH_APPLIED",
            ):
                self.assertIn(message, result.stderr)

    def test_near_stub_allocation_boundaries(self):
        with tempfile.TemporaryDirectory(prefix="dd-near-alloc-") as directory:
            root = Path(directory)
            source = root / "near_alloc_test.c"
            source.write_text(
                "#define _GNU_SOURCE\n"
                "#include <sys/mman.h>\n"
                "#ifdef TEST_WITHOUT_FIXED_NOREPLACE\n"
                "#undef MAP_FIXED_NOREPLACE\n"
                "#endif\n"
                '#include "skin_rig_patch.c"\n'
                "#include <assert.h>\n"
                "\n"
                "static size_t count_mapped_pages(size_t page_size) {\n"
                '  FILE *file = fopen("/proc/self/maps", "r");\n'
                "  assert(file != NULL);\n"
                "  uintptr_t start = 0, end = 0;\n"
                "  size_t total = 0;\n"
                "  int status;\n"
                "  while ((status = dd_read_maps_line(file, &start, &end)) > 0) {\n"
                "    if (end > start)\n"
                "      total += (size_t)((end - start) / page_size);\n"
                "  }\n"
                "  assert(status == 0);\n"
                "  fclose(file);\n"
                "  return total;\n"
                "}\n"
                "\n"
                "static void fill_canary(unsigned char *page, size_t page_size, unsigned char tag) {\n"
                "  for (size_t i = 0; i < page_size; ++i)\n"
                "    page[i] = (unsigned char)(tag ^ (unsigned char)(i * 31u));\n"
                "}\n"
                "\n"
                "static int check_canary(const unsigned char *page, size_t page_size,\n"
                "                        unsigned char tag) {\n"
                "  for (size_t i = 0; i < page_size; ++i)\n"
                "    if (page[i] != (unsigned char)(tag ^ (unsigned char)(i * 31u)))\n"
                "      return 0;\n"
                "  return 1;\n"
                "}\n"
                "\n"
                "static void write_synthetic_maps(const char *path, const uintptr_t *starts,\n"
                "                                 const uintptr_t *ends, size_t count,\n"
                "                                 int with_long_path) {\n"
                '  FILE *file = fopen(path, "w");\n'
                "  assert(file != NULL);\n"
                "  for (size_t i = 0; i < count; ++i) {\n"
                '    fprintf(file, "%lx-%lx rw-p 00000000 00:00 0 ",\n'
                "            (unsigned long)starts[i], (unsigned long)ends[i]);\n"
                "    if (with_long_path && i == 0) {\n"
                '      fputs("/very/long/path/", file);\n'
                "      for (int k = 0; k < 600; ++k)\n"
                '        fputs("10000-20000 r-xp ", file);\n'
                "    }\n"
                "    fputc('\\n', file);\n"
                "  }\n"
                "  fclose(file);\n"
                "}\n"
                "\n"
                "int main(int argc, char **argv) {\n"
                "  assert(argc == 2);\n"
                "  const char *maps_path = argv[1];\n"
                "  long raw_page = sysconf(_SC_PAGESIZE);\n"
                "  assert(raw_page >= 4096);\n"
                "  size_t page_size = (size_t)raw_page;\n"
                "\n"
                "  /* 1. Sites more than 4 GiB apart fail cleanly without leaking mappings. */\n"
                "  uintptr_t lo = 0, hi = 0;\n"
                "  uintptr_t wide_sites[2] = {0x100000000ULL, 0x200001000ULL};\n"
                "  assert(!dd_near_stub_bounds(wide_sites, 2, page_size, &lo, &hi));\n"
                "  size_t pages_before = count_mapped_pages(page_size);\n"
                "  size_t out_size = 0;\n"
                "  assert(dd_alloc_near_stub(wide_sites, 2, &out_size) == NULL);\n"
                "  assert(out_size == 0);\n"
                "  assert(count_mapped_pages(page_size) == pages_before);\n"
                "\n"
                "  /* 2. Underflow / 0x10000 lower bound and UINTPTR_MAX overflow guards. */\n"
                "  uintptr_t low_site[1] = {0x100};\n"
                "  assert(dd_near_stub_bounds(low_site, 1, page_size, &lo, &hi));\n"
                "  assert(lo == 0x10000);\n"
                "  assert(hi == 0x80000000ULL);\n"
                "  uintptr_t near_max_invalid[1] = {UINTPTR_MAX - 4};\n"
                "  assert(!dd_near_stub_bounds(near_max_invalid, 1, page_size, &lo, &hi));\n"
                "  uintptr_t near_max_valid[1] = {UINTPTR_MAX - 0x2000};\n"
                "  assert(dd_near_stub_bounds(near_max_valid, 1, page_size, &lo, &hi));\n"
                "  assert(lo < hi);\n"
                "  assert(hi == (UINTPTR_MAX & ~(page_size - 1)));\n"
                "\n"
                "  /* 3. Adjacent occupied pages are skipped and never overwritten. */\n"
                "  unsigned char *block = mmap(NULL, 9 * page_size, PROT_READ | PROT_WRITE,\n"
                "                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);\n"
                "  assert(block != MAP_FAILED);\n"
                "  for (size_t i = 0; i < 9; ++i)\n"
                "    fill_canary(block + i * page_size, page_size, (unsigned char)(0x20 + i));\n"
                "  uintptr_t center_site[1] = {(uintptr_t)(block + 4 * page_size) + 0x123};\n"
                "  unsigned char *stub = dd_alloc_near_stub(center_site, 1, &out_size);\n"
                "  assert(stub != NULL && out_size == page_size);\n"
                "  uintptr_t stub_addr = (uintptr_t)stub;\n"
                "  uintptr_t block_addr = (uintptr_t)block;\n"
                "  assert(stub_addr + page_size <= block_addr ||\n"
                "         stub_addr >= block_addr + 9 * page_size);\n"
                "  assert(dd_rel32_fits(center_site[0], stub_addr));\n"
                "  assert(dd_rel32_fits(center_site[0], stub_addr + page_size - 1));\n"
                "  memset(stub, 0xcc, page_size);\n"
                "  for (size_t i = 0; i < 9; ++i)\n"
                "    assert(check_canary(block + i * page_size, page_size,\n"
                "                        (unsigned char)(0x20 + i)));\n"
                "  assert(munmap(stub, out_size) == 0);\n"
                "\n"
                "  /* 4. Bidirectional search + long path (>8 KiB) without truncation:\n"
                "   *    only page 0 (below site at page 4) is exposed as free. */\n"
                "  assert(munmap(block, page_size) == 0);\n"
                "  assert(dd_near_stub_bounds(center_site, 1, page_size, &lo, &hi));\n"
                "  uintptr_t below_starts[2] = {lo, block_addr + page_size};\n"
                "  uintptr_t below_ends[2] = {block_addr, hi};\n"
                "  write_synthetic_maps(maps_path, below_starts, below_ends, 2, 1);\n"
                "  stub = dd_alloc_near_stub_from_maps(maps_path, center_site, 1, &out_size);\n"
                "  assert(stub == block);\n"
                "  memset(stub, 0xdd, page_size);\n"
                "  for (size_t i = 1; i < 9; ++i)\n"
                "    assert(check_canary(block + i * page_size, page_size,\n"
                "                        (unsigned char)(0x20 + i)));\n"
                "  assert(munmap(stub, out_size) == 0);\n"
                "\n"
                "  /* 5. Bidirectional search: only page 8 (above site at page 4) is free. */\n"
                "  assert(munmap(block + 8 * page_size, page_size) == 0);\n"
                "  uintptr_t above_starts[2] = {lo, block_addr + 9 * page_size};\n"
                "  uintptr_t above_ends[2] = {block_addr + 8 * page_size, hi};\n"
                "  write_synthetic_maps(maps_path, above_starts, above_ends, 2, 1);\n"
                "  stub = dd_alloc_near_stub_from_maps(maps_path, center_site, 1, &out_size);\n"
                "  assert(stub == block + 8 * page_size);\n"
                "  memset(stub, 0xee, page_size);\n"
                "  for (size_t i = 1; i < 8; ++i)\n"
                "    assert(check_canary(block + i * page_size, page_size,\n"
                "                        (unsigned char)(0x20 + i)));\n"
                "  assert(munmap(stub, out_size) == 0);\n"
                "\n"
                "  /* 6. Race protection: maps claims occupied page 7 is free, page 8 is free.\n"
                "   *    Must skip occupied page 7 without overwriting it and land on page 8. */\n"
                "  uintptr_t race_starts[2] = {lo, block_addr + 9 * page_size};\n"
                "  uintptr_t race_ends[2] = {block_addr + 7 * page_size, hi};\n"
                "  write_synthetic_maps(maps_path, race_starts, race_ends, 2, 0);\n"
                "  uintptr_t race_site[1] = {block_addr + 7 * page_size};\n"
                "  stub = dd_alloc_near_stub_from_maps(maps_path, race_site, 1, &out_size);\n"
                "  assert(stub != NULL);\n"
                "  assert((uintptr_t)stub != block_addr + 7 * page_size);\n"
                "  assert(check_canary(block + 7 * page_size, page_size,\n"
                "                      (unsigned char)(0x20 + 7)));\n"
                "  assert(munmap(stub, out_size) == 0);\n"
                "\n"
                "  /* 7. Tight out-of-range check: when the only page in [lo, hi) is occupied,\n"
                "   *    dd_try_map_near_page returns NULL and leaks no mapping. */\n"
                "  pages_before = count_mapped_pages(page_size);\n"
                "  assert(dd_try_map_near_page(block_addr + 4 * page_size,\n"
                "                              block_addr + 4 * page_size,\n"
                "                              block_addr + 5 * page_size, page_size) == NULL);\n"
                "  assert(check_canary(block + 4 * page_size, page_size,\n"
                "                      (unsigned char)(0x20 + 4)));\n"
                "  assert(count_mapped_pages(page_size) == pages_before);\n"
                "\n"
                "  assert(munmap(block + page_size, 7 * page_size) == 0);\n"
                '  puts("NEAR_ALLOC_TEST_PASS");\n'
                "  return 0;\n"
                "}\n"
            )
            maps_file = root / "synthetic.maps"
            for name, extra_flags in (
                ("near_alloc_noreplace", []),
                ("near_alloc_fallback", ["-DTEST_WITHOUT_FIXED_NOREPLACE"]),
            ):
                binary = root / name
                subprocess.run(
                    [
                        "clang",
                        "-std=c11",
                        "-O2",
                        "-Wall",
                        "-Wextra",
                        "-Werror",
                        "-I",
                        str(COMMON_NATIVE),
                        *extra_flags,
                        str(source),
                        "-ldl",
                        "-lm",
                        "-o",
                        str(binary),
                    ],
                    check=True,
                    timeout=COMPILE_TIMEOUT,
                )
                result = subprocess.run(
                    [str(binary), str(maps_file)],
                    capture_output=True,
                    text=True,
                    timeout=RUN_TIMEOUT,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("NEAR_ALLOC_TEST_PASS", result.stdout)

    def test_linux_image_overflow_fails_above_32_segments(self):
        with tempfile.TemporaryDirectory(prefix="dd-image-overflow-") as directory:
            root = Path(directory)
            source = root / "image_overflow_test.c"
            source.write_text(
                "#define _GNU_SOURCE\n"
                "#include <assert.h>\n"
                "#include <elf.h>\n"
                "#include <link.h>\n"
                "#include <stddef.h>\n"
                "#include <stdint.h>\n"
                "#include <stdio.h>\n"
                '#include "linux_image.h"\n'
                "\n"
                "static struct dl_phdr_info fake_info;\n"
                "static int use_fake;\n"
                "\n"
                "int __real_dl_iterate_phdr(\n"
                "    int (*callback)(struct dl_phdr_info *, size_t, void *), void *data);\n"
                "int __wrap_dl_iterate_phdr(\n"
                "    int (*callback)(struct dl_phdr_info *, size_t, void *), void *data) {\n"
                "  if (!use_fake)\n"
                "    return __real_dl_iterate_phdr(callback, data);\n"
                "  return callback(&fake_info, sizeof(fake_info), data);\n"
                "}\n"
                "\n"
                "int main(void) {\n"
                "  DdLinuxImage image = {0};\n"
                "  use_fake = 0;\n"
                "  assert(dd_linux_image(&image));\n"
                "  assert(image.count > 0 && image.count <= DD_IMAGE_RANGES);\n"
                "  assert(image.overflow == 0);\n"
                "\n"
                "  ElfW(Phdr) phdrs[DD_IMAGE_RANGES + 3] = {0};\n"
                "  for (size_t i = 0; i < DD_IMAGE_RANGES; ++i) {\n"
                "    phdrs[i].p_type = PT_LOAD;\n"
                "    phdrs[i].p_vaddr = (ElfW(Addr))((i + 1) * 0x1000);\n"
                "    phdrs[i].p_filesz = 0x1000;\n"
                "    phdrs[i].p_memsz = 0x1000;\n"
                "    phdrs[i].p_flags = PF_R | PF_X;\n"
                "  }\n"
                "  phdrs[DD_IMAGE_RANGES].p_type = PT_NOTE;\n"
                "  phdrs[DD_IMAGE_RANGES + 1].p_type = PT_GNU_STACK;\n"
                "\n"
                "  use_fake = 1;\n"
                '  fake_info.dlpi_name = "";\n'
                "  fake_info.dlpi_addr = 0x555555554000;\n"
                "  fake_info.dlpi_phdr = phdrs;\n"
                "  fake_info.dlpi_phnum = DD_IMAGE_RANGES + 2;\n"
                "  assert(dd_linux_image(&image) == 1);\n"
                "  assert(image.count == DD_IMAGE_RANGES);\n"
                "  assert(image.overflow == 0);\n"
                "\n"
                "  /* Adding a 33rd PT_LOAD segment sets overflow = 1 and fails dd_linux_image. */\n"
                "  phdrs[DD_IMAGE_RANGES + 2].p_type = PT_LOAD;\n"
                "  phdrs[DD_IMAGE_RANGES + 2].p_vaddr = 0x100000;\n"
                "  phdrs[DD_IMAGE_RANGES + 2].p_filesz = 0x1000;\n"
                "  phdrs[DD_IMAGE_RANGES + 2].p_memsz = 0x1000;\n"
                "  phdrs[DD_IMAGE_RANGES + 2].p_flags = PF_R;\n"
                "  fake_info.dlpi_phnum = DD_IMAGE_RANGES + 3;\n"
                "  assert(dd_linux_image(&image) == 0);\n"
                "  assert(image.overflow == 1);\n"
                "  assert(image.count == DD_IMAGE_RANGES);\n"
                "\n"
                "  /* Reusing image resets overflow cleanly on a subsequent valid call. */\n"
                "  fake_info.dlpi_phnum = 4;\n"
                "  assert(dd_linux_image(&image) == 1);\n"
                "  assert(image.overflow == 0);\n"
                "  assert(image.count == 4);\n"
                "\n"
                '  puts("IMAGE_OVERFLOW_TEST_PASS");\n'
                "  return 0;\n"
                "}\n"
            )
            binary = root / "image_overflow_test"
            subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(LINUX_NATIVE),
                    "-Wl,--wrap=dl_iterate_phdr",
                    str(source),
                    "-o",
                    str(binary),
                ],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            result = subprocess.run(
                [str(binary)],
                capture_output=True,
                text=True,
                timeout=RUN_TIMEOUT,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("IMAGE_OVERFLOW_TEST_PASS", result.stdout)
