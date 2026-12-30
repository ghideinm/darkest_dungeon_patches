"""Runtime source policy and isolated native resolver tests; never starts the game."""

import ctypes
import mmap
import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from darkest_dungeon_patches.paths import COMMON_NATIVE

COMPILE_TIMEOUT = 60
RUN_TIMEOUT = 30


class RuntimeRigFixture:
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="dd-runtime-test-")
        cls.binary = Path(cls.temporary.name) / "rig_selftest"
        subprocess.run(
            [
                "clang",
                "-std=c11",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DDD_PATCH_SELFTEST",
                str(COMMON_NATIVE / "skin_rig_patch.c"),
                "-ldl",
                "-lm",
                "-o",
                str(cls.binary),
            ],
            check=True,
            timeout=COMPILE_TIMEOUT,
        )

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        self.tree = tempfile.TemporaryDirectory(prefix="dd-runtime-source-")
        self.addCleanup(self.tree.cleanup)
        self.root = Path(self.tree.name)
        self.skin = "heroes/alpha/alpha_E"

    def rig(self, directory, valid=True, action="idle", pages=("idle.png", "walk.png")):
        path = self.root / directory
        path.mkdir(parents=True, exist_ok=True)
        (path / f"alpha.sprite.{action}.skel").write_bytes(b"fixture, not a parsed skeleton")
        if valid:
            (path / f"alpha.sprite.{action}.atlas").write_text(
                "".join(
                    f"\n{page}\nsize: 8,8\nformat: RGBA8888\nregion\n  rotate: false\n"
                    for page in pages
                )
            )

    def resolve(self, full="mods/chosen/heroes/alpha/alpha_E/anim/idle.png"):
        return subprocess.run(
            [str(self.binary), "--source-rig", self.skin, "idle.png", full],
            cwd=self.root,
            capture_output=True,
            text=True,
            timeout=RUN_TIMEOUT,
        )


class RuntimeRigTest(RuntimeRigFixture, unittest.TestCase):
    def test_prefers_skin_local_rig_from_actual_provider(self):
        self.rig("mods/chosen/heroes/alpha/alpha_E/anim")
        self.rig("mods/chosen/heroes/alpha/anim")
        self.rig("mods/unselected/heroes/alpha/alpha_E/anim")
        result = self.resolve()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), "mods/chosen/heroes/alpha/alpha_E/anim")

    def test_searches_only_same_provider_then_vanilla(self):
        self.rig("mods/unselected/heroes/alpha/anim")
        self.rig("heroes/alpha/anim")
        self.assertEqual(self.resolve().stdout.strip(), "heroes/alpha/anim")
        self.rig("mods/chosen/heroes/alpha/anim")
        self.assertEqual(self.resolve().stdout.strip(), "mods/chosen/heroes/alpha/anim")

    def test_broken_local_rig_does_not_fall_through(self):
        self.rig("mods/chosen/heroes/alpha/alpha_E/anim", valid=False)
        self.rig("heroes/alpha/anim")
        self.assertEqual(self.resolve().returncode, 4)

    def test_refuses_wrong_source_and_ignores_generated_copies(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        self.assertEqual(self.resolve("mods/chosen/heroes/beta/beta_E/anim/idle.png").returncode, 4)
        root = self.root / "mods/chosen/heroes/alpha/anim"
        (root / "alpha.sprite.rig_vanilla.idle.skel").write_bytes(b"legacy isolated rig")
        self.assertEqual(self.resolve().stdout.strip(), "mods/chosen/heroes/alpha/anim")


class PaletteEnumerationTest(unittest.TestCase):
    def test_native_merge_preserves_three_sources_only_for_palette_queries(self):
        with tempfile.TemporaryDirectory(prefix="dd-palette-test-") as directory:
            root = Path(directory)
            source = root / "palette.c"
            source.write_text(r"""#define DD_PALETTE_SOURCES_TEST
#include "palette_sources.h"
#include <assert.h>
#include <stdlib.h>
static unsigned destroyed, appended;
static void append(NativeFileMatch *files, const void *name) {
  size_t count = files->begin ? (size_t)(files->end-files->begin) : 0;
  files->begin = realloc(files->begin, (count+1)*256);
  assert(files->begin);
  memcpy(files->begin[count], name, 256);
  files->end = files->capacity = files->begin+count+1;
  ++appended;
}
static void destroy(NativeFileMatch *files) {
  free(files->begin); *files = (NativeFileMatch){0}; ++destroyed;
}
static void native_merge(void *storage, NativeFileMatch *files, void *device,
                         unsigned root, const char *directory,
                         const char *pattern, int details, int order, int flags) {
  assert(storage == (void*)1 && device == (void*)2 && root < 3);
  (void)directory; (void)pattern; (void)details; (void)order; (void)flags;
  for (unsigned i=0; i<4; ++i) {
    char name[256] = {0}; snprintf(name,sizeof(name),"alpha_%c",'A'+i);
    char (*at)[256] = files->begin;
    while(at != files->end && strcmp(*at,name)) ++at;
    if(at == files->end) append(files,name);
  }
}
int main(void) {
  const char *pattern = "(.*)alpha_([A-Z])(\\\\|/)";
  NativeFileMatch files = {0};
  native_merge((void*)1,&files,(void*)2,0,"heroes/alpha/",pattern,0,0,0);
  for(unsigned root=1;root<3;++root)
    match_palette_root(native_merge,append,destroy,(void*)1,&files,(void*)2,
                        root,"heroes/alpha/",pattern,0,0,0);
  assert(files.end-files.begin == 12 && destroyed == 2 && appended == 20);
  for(unsigned i=0;i<12;++i) assert(files.begin[i][6] == 'A'+i%4);
  destroy(&files);
  const char *directories[] = {"heroes/alpha/anim/","monsters/alpha/",
                               "heroes/alpha/","heroes/alpha/","heroes/alpha/",
                               "heroes/alpha/","heroes/alpha/"};
  for(unsigned i=0;i<7;++i) {
    files = (NativeFileMatch){0};
    native_merge((void*)1,&files,(void*)2,0,"heroes/alpha/",pattern,0,0,0);
    unsigned before = destroyed;
    match_palette_root(native_merge,append,destroy,(void*)1,&files,(void*)2,1,
                        directories[i], i==2 ? "(.*)alpha_([A-Z])" : pattern,
                        i==3, i==4, i==5 ? 4 : i==6 ? 1 : 0);
    assert(files.end-files.begin == 4 && destroyed == before);
    destroy(&files);
  }
  assert(palette_path_equal("heroes/alpha/alpha_A/anim/idle.png",
                            "heroes\\alpha\\alpha_A\\anim/idle.png"));
  assert(!palette_path_equal("heroes/alpha/alpha_A/", "heroes/alpha/alpha_B/"));
  assert(palette_path_equal(NULL, NULL));
  assert(!palette_path_equal(NULL, "a") && !palette_path_equal("a", NULL));
  return 0;
}
""")
            binary = root / "palette"
            subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-fsanitize=address,undefined",
                    "-I",
                    str(COMMON_NATIVE),
                    str(source),
                    "-o",
                    str(binary),
                ],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            subprocess.run([str(binary)], check=True, timeout=RUN_TIMEOUT)

    def test_palette_official_source_handles_dlc_without_trailing_slash(self):
        with tempfile.TemporaryDirectory(prefix="dd-palette-dlc-") as directory:
            root = Path(directory)
            source = root / "official.c"
            source.write_text(r"""#include "palette_sources.h"
#include <assert.h>
int main(void) {
  assert(palette_official_source("C:/Game/dlc", "C:/Game") == 1);
  assert(palette_official_source("C:/Game/dlc/", "C:/Game") == 1);
  assert(palette_official_source("C:/Game/dlc/official", "C:/Game") == 1);
  assert(palette_official_source("C:/Game/dlc", "C:/Game/") == 1);
  assert(palette_official_source("C:/Game/dlc_extra", "C:/Game") == 0);
  assert(palette_official_source("C:/Game/dlc_extra/", "C:/Game") == 0);
  assert(palette_official_source("C:/Game/dlc_extra/official", "C:/Game") == 0);
  assert(palette_official_source("dlc", "") == 1);
  assert(palette_official_source("./dlc", "") == 1);
  assert(palette_official_source("dlc_extra", "") == 0);
  assert(palette_official_source("dl", "") == 0);
  assert(palette_official_source("C:/Game/mods/dlc", "C:/Game") == 0);
#ifdef DD_PALETTE_CASE_INSENSITIVE_TEST
  assert(palette_official_source("C:\\Game\\DLC", "c:/game/") == 1);
  assert(palette_official_source("C:\\Game\\DLC_EXTRA", "c:/game/") == 0);
#endif
  return 0;
}
""")
            for flags in ([], ["-DDD_PALETTE_CASE_INSENSITIVE_TEST"]):
                binary = root / f"official_{len(flags)}"
                subprocess.run(
                    [
                        "clang",
                        "-std=c11",
                        "-Wall",
                        "-Wextra",
                        "-Werror",
                        "-fsanitize=address,undefined",
                        *flags,
                        "-I",
                        str(COMMON_NATIVE),
                        str(source),
                        "-o",
                        str(binary),
                    ],
                    check=True,
                    timeout=COMPILE_TIMEOUT,
                )
                subprocess.run([str(binary)], check=True, timeout=RUN_TIMEOUT)


class DynamicStorageTest(unittest.TestCase):
    def test_large_maps_file_lists_and_allocation_cleanup_under_sanitizers(self):
        with tempfile.TemporaryDirectory(prefix="dd-storage-test-") as directory:
            root = Path(directory)
            source = root / "storage.c"
            source.write_text(
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static const char *resource_key(void *manager,const Handle *handle) {
  (void)manager;(void)handle;return "prefix.idle.skel";
}
int main(void) {
  dd_config.cache_initial_capacity=3;
  Route initial={0};
  assert(append_route(&initial) && route_capacity == 3);
  for (unsigned i=0;i<3;++i) assert(append_route(&initial));
  assert(route_capacity == 6);
  clear_routes();
  FILE *map = tmpfile();
  assert(map);
  for (unsigned i=0;i<320;++i)
    fprintf(map,"heroes/alpha/alpha_%u group prefix.\n",i);
  rewind(map);
  assert(read_routes(map) && route_count == 320);
  fclose(map);
  const Route *saved = routes[0];
  Route extra = {0};
  for (unsigned i=0;i<320;++i) assert(append_route(&extra));
  assert(saved == routes[0] && !strcmp(saved->skin,"heroes/alpha/alpha_0"));
  void *manager=(void*)1;base=(uintptr_t)&manager;
  native_symbols.values[DD_RESOURCE]=0;resource_name=resource_key;
  Handle *handles=calloc(700,sizeof(*handles));assert(handles);
  Handles all={handles,handles+700,handles+700},selected={0};
  unsigned char klass[0xe0+sizeof(Handles)]={0};
  memcpy(klass+0xe0,&all,sizeof(all));
  assert(select_handles(klass,saved,&selected)==700);
  free(selected.begin);free(handles);
  clear_routes();
  clear_routes();
  NativeFileMatch files = {0};
  char name[256];
  for (unsigned i=0;i<4200;++i) {
    snprintf(name,sizeof(name),"image_%u.png",i);
    assert(append_file_name(&files,name));
  }
  size_t count;
  assert(file_match_count(&files,&count) && count == 4200);
  assert(!strcmp(files.begin[4199],"image_4199.png"));
  NativeFileMatch invalid = files;
  invalid.end = (void *)((char *)files.end-1);
  assert(!file_match_count(&invalid,&count));
  invalid = files; invalid.capacity = files.begin;
  assert(!file_match_count(&invalid,&count));
  free(files.begin);
  size_t capacity = 0;
  assert(!grow_array(NULL,&capacity,SIZE_MAX,sizeof(RigEntry),16) && !capacity);
  RigPlan plan = {0};
  for (unsigned i=0;i<300;++i) {
    snprintf(name,sizeof(name),">heroes/alpha/action_%03u.skel",i);
    assert(add_rig_key(&plan,name));
  }
  assert(plan.count == 300);
  free(plan.entries);
  return 0;
}
"""
            )
            binary = root / "storage"
            subprocess.run(
                [
                    "clang",
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-fsanitize=address,undefined",
                    str(source),
                    "-ldl",
                    "-lm",
                    "-o",
                    str(binary),
                ],
                check=True,
                timeout=COMPILE_TIMEOUT,
            )
            subprocess.run([str(binary)], check=True, timeout=RUN_TIMEOUT)


class RuntimeLoadingTest(RuntimeRigFixture, unittest.TestCase):
    """Exercise the production discovery/loading path with controlled native APIs."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        library = Path(cls.temporary.name) / "runtime_fixture.so"
        source = Path(cls.temporary.name) / "runtime_fixture.c"
        source.write_text(
            """#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
static int allocation_budget = -1;
static unsigned io_opendirs, io_fopens, io_stats;
static int refuse_allocation(void) {
  if (allocation_budget < 0) return 0;
  if (!allocation_budget) return 1;
  --allocation_budget;
  return 0;
}
static void *fixture_malloc(size_t size) {
  return refuse_allocation() ? NULL : malloc(size);
}
static void *fixture_calloc(size_t count, size_t size) {
  return refuse_allocation() ? NULL : calloc(count, size);
}
static void *fixture_realloc(void *data, size_t size) {
  return refuse_allocation() ? NULL : realloc(data, size);
}
static DIR *fixture_opendir(const char *path) {
  ++io_opendirs;
  return opendir(path);
}
static FILE *fixture_fopen(const char *path, const char *mode) {
  ++io_fopens;
  return fopen(path, mode);
}
static int fixture_stat(const char *path, struct stat *buf) {
  ++io_stats;
  return stat(path, buf);
}
#define malloc fixture_malloc
#define calloc fixture_calloc
#define realloc fixture_realloc
#define opendir(path) fixture_opendir((path))
#define fopen(path, mode) fixture_fopen((path), (mode))
#define stat(path, buf) fixture_stat((path), (buf))
"""
            + '#include "'
            + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
            + '"\n'
            + """void dd_runtime_test_allocation_budget(int count) {allocation_budget=count;}
void dd_runtime_test_reset_io(void) {io_opendirs=io_fopens=io_stats=0;}
void dd_runtime_test_io_counts(unsigned *dirs, unsigned *opens, unsigned *stats) {
  *dirs=io_opendirs; *opens=io_fopens; *stats=io_stats;
}
"""
        )
        subprocess.run(
            [
                "clang",
                "-std=c11",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-DDD_RIG_RUNTIME_TEST",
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
        cls.library = ctypes.CDLL(str(library))
        cls.library.dd_runtime_test_bind.argtypes = [ctypes.c_size_t] + [ctypes.c_void_p] * 8
        cls.library.dd_runtime_test_bind.restype = None
        cls.library.dd_runtime_test_sprite.argtypes = [ctypes.c_char_p]
        cls.library.dd_runtime_test_sprite.restype = ctypes.c_void_p
        cls.library.dd_runtime_test_matches.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        cls.library.dd_runtime_test_matches.restype = ctypes.c_int
        cls.library.dd_runtime_test_sprite_at.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        cls.library.dd_runtime_test_sprite_at.restype = ctypes.c_void_p
        cls.library.dd_runtime_test_texture.argtypes = [
            ctypes.c_char_p,
            ctypes.c_char_p,
            ctypes.c_uint,
        ]
        cls.library.dd_runtime_test_texture.restype = ctypes.c_char_p
        cls.library.dd_runtime_test_bind_sources.argtypes = [ctypes.c_void_p] * 6 + [ctypes.c_int]
        cls.library.dd_runtime_test_source.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        cls.library.dd_runtime_test_source.restype = ctypes.c_char_p
        cls.library.dd_runtime_test_actor_sprite.argtypes = [
            ctypes.c_char_p,
            ctypes.c_void_p,
            ctypes.c_int,
        ]
        cls.library.dd_runtime_test_actor_sprite.restype = ctypes.c_void_p
        cls.library.dd_runtime_test_route.argtypes = [ctypes.c_char_p]
        cls.library.dd_runtime_test_route.restype = ctypes.c_void_p
        cls.library.dd_runtime_test_saved_route.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        cls.library.dd_runtime_test_saved_route.restype = ctypes.c_int
        cls.library.dd_runtime_test_allocation_budget.argtypes = [ctypes.c_int]
        cls.library.dd_runtime_test_hide_vanilla.argtypes = [ctypes.c_int]
        cls.library.dd_runtime_test_visible_colour.argtypes = [
            ctypes.c_void_p,
            ctypes.c_int,
            ctypes.c_int,
        ]
        cls.library.dd_runtime_test_visible_colour.restype = ctypes.c_int
        cls.library.dd_runtime_test_bind_colour.argtypes = [ctypes.c_void_p]
        cls.library.dd_runtime_test_change_colour.argtypes = [ctypes.c_void_p, ctypes.c_int]
        cls.library.dd_runtime_test_actor_skin.argtypes = [ctypes.c_void_p, ctypes.c_int]
        cls.library.dd_runtime_test_actor_skin.restype = ctypes.c_char_p
        cls.library.dd_runtime_test_find_route.argtypes = [ctypes.c_void_p, ctypes.c_int]
        cls.library.dd_runtime_test_find_route.restype = ctypes.c_void_p
        cls.library.dd_runtime_test_reset_io.argtypes = []
        cls.library.dd_runtime_test_io_counts.argtypes = [
            ctypes.POINTER(ctypes.c_uint),
            ctypes.POINTER(ctypes.c_uint),
            ctypes.POINTER(ctypes.c_uint),
        ]

    def setUp(self):
        super().setUp()
        previous = Path.cwd()
        os.chdir(self.root)
        self.addCleanup(os.chdir, previous)
        ptr = ctypes.c_void_p

        class Handle(ctypes.Structure):
            _fields_ = [("index", ctypes.c_int), ("generation", ctypes.c_int), ("cached", ptr)]

        class Vector(ctypes.Structure):
            _fields_ = [("begin", ptr), ("end", ptr), ("capacity", ptr)]

        self.callbacks, self.keys, self.loaded, self.released = [], [], [], []
        self.created, self.matches, self.destroyed = [], [], []
        self.constructor_calls = []
        self.resolve_calls = 0
        self.create_failures = 0
        self.sources = {"idle.png": "mods/chosen/", "walk.png": "mods/chosen/"}
        self.alias = False
        self.loaded_ok = True
        entries = ((ctypes.c_char * 256) * 2)()
        entries[0].value, entries[1].value = b"idle.png", b"walk.png"
        self.entries = entries

        def callback(result, args, function):
            wrapped = ctypes.CFUNCTYPE(result, *args)(function)
            self.callbacks.append(wrapped)
            return wrapped

        def match(target, mount, path, pattern, details, depth, flags):
            self.matches.append((mount, path, details, depth, flags))
            vector = target.contents
            vector.begin = ctypes.addressof(entries)
            vector.end = vector.capacity = vector.begin + 512

        def destroy(target):
            self.destroyed.append(True)
            target.contents.begin = target.contents.end = target.contents.capacity = None

        def resolve(storage, mount, request, output, capacity):
            self.resolve_calls += 1
            if request.startswith(b">"):
                text = request[1:]
            else:
                file = request.decode().rsplit("/", 1)[1]
                source = self.sources.get(file)
                if source is None:
                    return False
                text = (source + request.decode()).encode()
            if len(text) >= capacity:
                return False
            ctypes.memmove(output, text + b"\0", len(text) + 1)
            return True

        def load(target, key, defaults, function):
            target.contents.index = len(self.keys)
            target.contents.generation = 1
            target.contents.cached = None
            self.keys.append(ctypes.create_string_buffer(key))
            self.loaded.append((key.decode(), defaults, ctypes.string_at(function, 32)))

        def release(target):
            self.released.append(target.contents.index)

        def name(manager, target):
            if self.alias:
                return ctypes.addressof(entries)
            return ctypes.addressof(self.keys[target.contents.index])

        def create(vector, flag):
            count = (vector.contents.end - vector.contents.begin) // ctypes.sizeof(Handle)
            self.created.append(count)
            self.constructor_calls.append((vector.contents.begin, count, flag))
            if self.create_failures:
                self.create_failures -= 1
                return None
            return 0x1234

        match_callback = callback(
            None,
            [
                ctypes.POINTER(Vector),
                ctypes.c_int,
                ctypes.c_char_p,
                ctypes.c_char_p,
                ctypes.c_int,
                ctypes.c_int,
                ctypes.c_int,
            ],
            match,
        )
        destroy_callback = callback(None, [ctypes.POINTER(Vector)], destroy)
        resolve_callback = callback(
            ctypes.c_bool, [ptr, ctypes.c_int, ctypes.c_char_p, ptr, ctypes.c_uint], resolve
        )
        load_callback = callback(
            None, [ctypes.POINTER(Handle), ctypes.c_char_p, ctypes.c_int, ptr], load
        )
        release_callback = callback(None, [ctypes.POINTER(Handle)], release)
        get_callback = callback(
            ptr,
            [ptr, ctypes.POINTER(Handle)],
            lambda manager, handle: 1 if self.loaded_ok else None,
        )
        create_callback = callback(ptr, [ctypes.POINTER(Vector), ctypes.c_int], create)
        name_callback = callback(ptr, [ptr, ctypes.POINTER(Handle)], name)
        delta = 0x31C2B58 - 0x1D744F0
        self.managers = mmap.mmap(-1, delta + 16)
        self.addCleanup(self.managers.close)
        address = ctypes.addressof(ctypes.c_char.from_buffer(self.managers))
        ctypes.c_void_p.from_buffer(self.managers, 0).value = 0x10
        ctypes.c_void_p.from_buffer(self.managers, delta).value = 0x20
        self.library.dd_runtime_test_bind(
            address - 0x1D744F0,
            match_callback,
            destroy_callback,
            resolve_callback,
            load_callback,
            release_callback,
            get_callback,
            create_callback,
            name_callback,
        )
        self.Vector, self.Handle, self.callback = Vector, Handle, callback

    def bind_catalog(
        self, roots=None, preserve_sources=False, base_names=None, directory_roots=False
    ):
        ptr = ctypes.c_void_p
        self.base_names = base_names if base_names is not None else [f"alpha_{c}" for c in "ABCD"]
        # Archive-backed Mod indices omit the trailing directory separator;
        # the base Linux directory enumeration includes it. Keep both entries.
        self.root_specs = (
            roots
            if roots is not None
            else [("mods/deepseek/", ["alpha_E"]), ("mods/blood/", [f"alpha_{c}" for c in "ABCD"])]
        )
        self.native_paths = [f"heroes/alpha/alpha_{c}//" for c in "ABCD"] + [
            f"heroes/alpha/alpha_{c}/" for c in "ABCDE"
        ]
        if preserve_sources:
            self.native_paths = [f"heroes/alpha/{name}/" for name in self.base_names] + [
                f"heroes/alpha/{name}/" for _, names in reversed(self.root_specs) for name in names
            ]
        self.path_buffers = [ctypes.create_string_buffer(p.encode()) for p in self.native_paths]
        self.root_buffers = []
        for i, (origin, _) in enumerate(self.root_specs):
            entry = ctypes.create_string_buffer(0x210)
            ctypes.memmove(entry, origin.encode() + b"\0", len(origin) + 1)
            struct.pack_into("<Q", entry, 0x200, 0 if directory_roots else i + 1)
            self.root_buffers.append(entry)
        self.storage = ctypes.create_string_buffer(0x40)
        struct.pack_into("<Q", self.storage, 0x38, 0x55)
        ctypes.c_void_p.from_buffer(self.managers, 0).value = ctypes.addressof(self.storage)
        self.catalog_vectors = []
        self.device_match_queries = []

        def fill(target, names):
            entries = ((ctypes.c_char * 256) * len(names))()
            for entry, name in zip(entries, names, strict=True):
                entry.value = name.encode()
            self.catalog_vectors.append(entries)
            target.contents.begin = ctypes.addressof(entries)
            target.contents.end = target.contents.capacity = ctypes.addressof(entries) + 256 * len(
                names
            )

        def match(target, device, directory, pattern, details, depth, flags):
            self.assertEqual((details, depth, flags), (0, 0, 0))
            if directory == b"heroes/alpha/":
                fill(target, [name + ("" if preserve_sources else "/") for name in self.base_names])
                return
            self.device_match_queries.append(directory)
            for origin, names in self.root_specs:
                prefix = origin.rstrip("/").encode() + b"/heroes/alpha/"
                if directory == prefix:
                    fill(target, names)
                    return
            fill(target, [])

        def archive(device, target, directory, pattern, details, depth, include):
            fill(target, self.root_specs[device - 1][1])

        callback = self.callback
        self.library.dd_runtime_test_bind_sources(
            callback(ctypes.c_uint, [ptr], lambda klass: len(self.path_buffers)),
            callback(
                ptr, [ptr, ctypes.c_uint], lambda klass, i: ctypes.addressof(self.path_buffers[i])
            ),
            callback(
                None,
                [
                    ctypes.POINTER(self.Vector),
                    ptr,
                    ctypes.c_char_p,
                    ctypes.c_char_p,
                    ctypes.c_int,
                    ctypes.c_int,
                    ctypes.c_int,
                ],
                match,
            ),
            callback(ctypes.c_uint, [ptr], lambda device: len(self.root_buffers)),
            callback(
                ptr, [ptr, ctypes.c_uint], lambda device, i: ctypes.addressof(self.root_buffers[i])
            ),
            callback(
                None,
                [
                    ptr,
                    ctypes.POINTER(self.Vector),
                    ctypes.c_char_p,
                    ctypes.c_char_p,
                    ctypes.c_int,
                    ctypes.c_int,
                    ctypes.c_bool,
                ],
                archive,
            ),
            preserve_sources,
        )

    def texture(self, origin, skin, filename):
        path = self.root / origin / skin / "anim" / filename
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"texture fixture; native texture parsing is mocked")

    def test_source_catalog_and_render_keys_preserve_base_four_mod_four_and_extra_one(self):
        self.bind_catalog()
        expected = [""] * 4 + ["mods/blood/"] * 4 + ["mods/deepseek/"]
        origins = [self.library.dd_runtime_test_source(0x55, i).decode() for i in range(9)]
        self.assertEqual(origins, expected)
        for origin in set(origins):
            self.rig(origin + "heroes/alpha/anim", action="idle", pages=("idle.png",))
            self.rig(origin + "heroes/alpha/anim", action="walk", pages=("walk.png",))
        for i, origin in enumerate(origins):
            colour = "ABCDABCDE"[i]
            skin = f"heroes/alpha/alpha_{colour}"
            for file in ["idle.png", "walk.png"]:
                self.texture(origin, skin, file)
            self.assertEqual(
                self.library.dd_runtime_test_sprite_at(skin.encode(), origin.encode()), 0x1234
            )
            self.assertEqual(
                self.loaded[-2][0], f">{origin}heroes/alpha/anim/alpha.sprite.idle.skel"
            )
            self.assertEqual(
                self.library.dd_runtime_test_texture(skin.encode(), origin.encode(), 0).decode(),
                f">{origin}{skin}/anim/",
            )

    def test_catalog_refuses_unmatched_native_entry_order(self):
        self.bind_catalog()
        self.path_buffers[0], self.path_buffers[1] = self.path_buffers[1], self.path_buffers[0]
        self.assertIsNone(self.library.dd_runtime_test_source(0x55, 0))

    def test_visibility_skips_base_and_dlc_in_both_directions_without_renumbering(self):
        self.bind_catalog(
            roots=[
                ("mods/second/", ["alpha_A"]),
                ("dlc/official/", [f"alpha_{c}" for c in "ABCD"]),
                ("mods/first/", ["alpha_A", "alpha_E"]),
            ],
            preserve_sources=True,
        )
        before = [buffer.raw for buffer in self.path_buffers]
        choose = self.library.dd_runtime_test_visible_colour
        self.assertEqual(choose(0x55, 0, 0), 0)
        self.library.dd_runtime_test_hide_vanilla(1)
        visible = (4, 5, 10)
        for current in range(11):
            for requested in range(11):
                self.assertIn(choose(0x55, requested, current), visible)
        self.assertEqual(choose(0x55, 0, 10), 4)
        self.assertEqual(choose(0x55, 6, 5), 10)
        self.assertEqual(choose(0x55, 3, 4), 10)
        self.assertEqual(choose(0x55, 9, 10), 5)
        self.assertEqual([buffer.raw for buffer in self.path_buffers], before)
        self.assertEqual(
            [self.library.dd_runtime_test_source(0x55, i) for i in visible],
            [b"mods/first/", b"mods/first/", b"mods/second/"],
        )
        self.library.dd_runtime_test_hide_vanilla(0)
        self.assertEqual(choose(0x55, 0, 10), 0)

    def test_visibility_preserves_unmodded_and_dlc_only_classes(self):
        self.library.dd_runtime_test_hide_vanilla(1)
        self.bind_catalog(
            roots=[("mods/unrelated/", []), ("dlc/official/", ["alpha_A", "alpha_B"])],
            preserve_sources=True,
        )
        for i in range(6):
            self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, i, (i + 5) % 6), i)
        self.bind_catalog(
            roots=[("dlc/official/", ["alpha_A", "alpha_B"])], preserve_sources=True, base_names=[]
        )
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 0, 1), 0)
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 1, 0), 1)
        absolute = str(self.root / "dlc" / "official") + "/"
        self.bind_catalog(roots=[(absolute, ["alpha_A"])], preserve_sources=True, base_names=[])
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), absolute.encode())
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 0, 0), 0)

    def test_shared_palette_index_always_uses_highest_priority_mod_provider(self):
        self.bind_catalog(roots=[("mods/second/", ["alpha_A/"]), ("mods/first/", ["alpha_A/"])])
        self.path_buffers = [
            ctypes.create_string_buffer(f"heroes/alpha/alpha_{c}//".encode()) for c in "ABCD"
        ]
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/first/")
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 1), b"")
        for i in range(4):
            self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, i, 0), i)
        self.library.dd_runtime_test_hide_vanilla(1)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/first/")
        for i in range(4):
            self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, i, 0), 0)
        self.library.dd_runtime_test_hide_vanilla(0)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/first/")
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 1, 0), 1)

    def test_windows_delayed_load_falls_back_to_merged_catalog_for_modded_default_slot(self):
        self.bind_catalog(
            roots=[
                ("mods/extra/", ["alpha_E"]),
                ("mods/lower/", ["alpha_A"]),
                ("mods/upper/", ["alpha_A"]),
            ],
            preserve_sources=True,
        )
        self.path_buffers = [
            ctypes.create_string_buffer(f"heroes/alpha/alpha_{c}/".encode()) for c in "ABCDE"
        ]
        self.assertEqual(
            [self.library.dd_runtime_test_source(0x55, i) for i in range(5)],
            [b"mods/upper/", b"", b"", b"", b"mods/extra/"],
        )
        choose = self.library.dd_runtime_test_visible_colour
        self.library.dd_runtime_test_hide_vanilla(1)
        for current in range(5):
            for requested in range(5):
                self.assertIn(choose(0x55, requested, current), (0, 4))
        self.assertEqual(choose(0x55, 1, 0), 4)
        self.assertEqual(choose(0x55, 3, 4), 0)
        self.assertEqual(choose(0x55, 0, 4), 0)
        self.library.dd_runtime_test_hide_vanilla(0)
        for i in range(5):
            self.assertEqual(choose(0x55, i, 0), i)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/upper/")

        # Single default-slot Mod with no extra palette entries.
        self.bind_catalog(roots=[("mods/upper/", ["alpha_A"])], preserve_sources=True)
        self.path_buffers = [
            ctypes.create_string_buffer(f"heroes/alpha/alpha_{c}/".encode()) for c in "ABCD"
        ]
        self.library.dd_runtime_test_hide_vanilla(1)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/upper/")
        for i in range(4):
            self.assertEqual(choose(0x55, i, 0), 0)

    def test_probe_detects_default_slot_mod_missed_by_directory_enumeration(self):
        self.texture("mods/lower/", "heroes/alpha/alpha_A", "idle.png")
        self.texture("mods/upper/", "heroes/alpha/alpha_A", "idle.png")
        self.bind_catalog(
            roots=[
                ("mods/extra/", ["alpha_E"]),
                ("mods/lower/", []),
                ("mods/upper/", []),
            ],
            preserve_sources=True,
        )
        self.assertEqual(
            [self.library.dd_runtime_test_source(0x55, i) for i in range(5)],
            [b"mods/upper/", b"", b"", b"", b"mods/extra/"],
        )
        self.library.dd_runtime_test_hide_vanilla(1)
        choose = self.library.dd_runtime_test_visible_colour
        for current in range(5):
            for requested in range(5):
                self.assertIn(choose(0x55, requested, current), (0, 4))
        self.assertEqual(choose(0x55, 1, 0), 4)
        self.assertEqual(choose(0x55, 3, 4), 0)
        self.library.dd_runtime_test_hide_vanilla(0)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/upper/")

    def test_probe_ignores_non_skin_and_portrait_only_and_supports_dlc_and_no_slash(self):
        # Non-skin Mod: empty anim directory, non-image file, and 0-byte png.
        tweaks_anim = self.root / "mods/tweaks/heroes/alpha/alpha_A/anim"
        tweaks_anim.mkdir(parents=True, exist_ok=True)
        (tweaks_anim / "notes.txt").write_text("not a texture")
        (tweaks_anim / "empty.png").write_bytes(b"")
        self.bind_catalog(
            roots=[("mods/extra/", ["alpha_E"]), ("mods/tweaks/", [])],
            preserve_sources=True,
        )
        self.library.dd_runtime_test_hide_vanilla(1)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"")
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 0, 4), 4)

        # Portrait-only Mod must not resurrect vanilla body skins under hide_vanilla_skins=1.
        portrait = self.root / "mods/portrait/heroes/alpha/alpha_A/alpha_portrait_roster.png"
        portrait.parent.mkdir(parents=True, exist_ok=True)
        portrait.write_bytes(b"portrait fixture")
        self.bind_catalog(
            roots=[("mods/extra/", ["alpha_E"]), ("mods/portrait/", [])],
            preserve_sources=True,
        )
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"")
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 0, 4), 4)

        # Official DLC hero (absolute path, no trailing slash) with a texture-only
        # default-slot Mod missed by enumeration: both catalog ownership AND
        # runtime skeleton loading must succeed against the official DLC root.
        dlc_abs = str(self.root / "dlc/official")
        self.rig("dlc/official/heroes/alpha/anim", action="idle", pages=("idle.png",))
        self.texture("mods/sb_mod/", "heroes/alpha/alpha_A", "idle.png")
        self.bind_catalog(
            roots=[("mods/sb_mod/", []), (dlc_abs, ["alpha_A", "alpha_B"])],
            preserve_sources=True,
            base_names=[],
        )
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/sb_mod/")
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 1), dlc_abs.encode())
        self.assertEqual(self.library.dd_runtime_test_visible_colour(0x55, 1, 0), 0)
        self.assertEqual(
            self.library.dd_runtime_test_sprite_at(b"heroes/alpha/alpha_A", b"mods/sb_mod/"),
            0x1234,
        )
        self.assertEqual(
            self.loaded[-1][0],
            f">{dlc_abs}/heroes/alpha/anim/alpha.sprite.idle.skel",
        )
        self.assertEqual(
            self.library.dd_runtime_test_texture(b"heroes/alpha/alpha_A", b"mods/sb_mod/", 0),
            b">mods/sb_mod/heroes/alpha/alpha_A/anim/",
        )

        # Absolute-path official DLC texture fallback for a partial Mod override.
        self.rig("dlc/official/heroes/alpha/anim", action="dead", pages=("dead.png",))
        self.texture("dlc/official/", "heroes/alpha/alpha_A", "dead.png")
        self.rig("heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.texture("", "heroes/alpha/alpha_A", "walk.png")
        self.rig("mods/partial/heroes/alpha/anim", action="idle", pages=("idle.png",))
        self.texture("mods/partial/", "heroes/alpha/alpha_A", "idle.png")
        self.bind_catalog(
            roots=[(dlc_abs, []), ("mods/partial/", ["alpha_A"])],
            preserve_sources=True,
        )
        self.loaded.clear()
        self.assertEqual(
            self.library.dd_runtime_test_sprite_at(b"heroes/alpha/alpha_A", b"mods/partial/"),
            0x1234,
        )
        self.assertEqual(
            [item[0] for item in self.loaded],
            [
                f">{dlc_abs}/heroes/alpha/anim/alpha.sprite.dead.skel",
                ">heroes/alpha/anim/alpha.sprite.walk.skel",
                ">mods/partial/heroes/alpha/anim/alpha.sprite.idle.skel",
            ],
        )

        # Origin without trailing slash resolves both catalog probe and rig loading.
        self.texture("mods/no_slash/", "heroes/alpha/alpha_A", "idle.png")
        self.rig("mods/no_slash/heroes/alpha/anim", action="idle", pages=("idle.png",))
        self.bind_catalog(roots=[("mods/no_slash", [])], preserve_sources=True)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/no_slash")
        self.assertEqual(
            self.library.dd_runtime_test_sprite_at(b"heroes/alpha/alpha_A", b"mods/no_slash"),
            0x1234,
        )

    def test_directory_backed_mod_roots_join_paths_and_merge_default_slots(self):
        self.bind_catalog(
            roots=[("mods/dir_mod/", ["alpha_A"]), ("mods/dir_no_slash", ["alpha_A"])],
            preserve_sources=True,
            directory_roots=True,
        )
        self.path_buffers = [
            ctypes.create_string_buffer(f"heroes/alpha/alpha_{c}/".encode()) for c in "ABCD"
        ]
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/dir_no_slash")
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 1), b"")
        self.assertIn(b"mods/dir_no_slash/heroes/alpha/", self.device_match_queries)
        self.assertIn(b"mods/dir_mod/heroes/alpha/", self.device_match_queries)

        self.texture("mods/dir_probe/", "heroes/alpha/alpha_A", "idle.png")
        self.bind_catalog(
            roots=[("mods/dir_probe", [])],
            preserve_sources=True,
            directory_roots=True,
        )
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"mods/dir_probe")
        self.assertIn(b"mods/dir_probe/heroes/alpha/", self.device_match_queries)

    def test_probe_does_not_duplicate_when_preserved_mod_slot_already_exists(self):
        self.texture("mods/modA/", "heroes/alpha/alpha_A", "idle.png")
        self.bind_catalog(roots=[("mods/modA/", ["alpha_A"])], preserve_sources=True)
        self.assertEqual(
            [self.library.dd_runtime_test_source(0x55, i) for i in range(5)],
            [b"", b"", b"", b"", b"mods/modA/"],
        )
        choose = self.library.dd_runtime_test_visible_colour
        self.library.dd_runtime_test_hide_vanilla(1)
        for current in range(5):
            for requested in range(5):
                self.assertEqual(choose(0x55, requested, current), 4)
        self.library.dd_runtime_test_hide_vanilla(0)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 0), b"")
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 4), b"mods/modA/")

    def test_initial_route_preview_and_colour_setter_choose_mod_skin(self):
        self.bind_catalog(
            roots=[("dlc/official/", ["alpha_A"]), ("mods/chosen/", ["alpha_E", "alpha_F"])],
            preserve_sources=True,
        )
        self.library.dd_runtime_test_hide_vanilla(1)
        self.rig("mods/chosen/heroes/alpha/anim", pages=("idle.png",))
        for suffix in "EF":
            self.texture("mods/chosen/", f"heroes/alpha/alpha_{suffix}", "idle.png")
        actor = ctypes.create_string_buffer(0xC00)
        table = (ctypes.c_void_p * 8)()
        get_class = self.callback(ctypes.c_void_p, [ctypes.c_void_p], lambda unused: 0x55)
        table[7] = ctypes.cast(get_class, ctypes.c_void_p).value
        struct.pack_into("<Q", actor, 0, ctypes.addressof(table))
        applied = []

        def apply(target, colour):
            applied.append(colour)
            ctypes.c_int.from_address(target + 0xB68).value = colour

        setter = self.callback(None, [ctypes.c_void_p, ctypes.c_int], apply)
        self.library.dd_runtime_test_bind_colour(setter)
        # Actor creation and previews both use this resolver, while retaining the saved index.
        self.assertEqual(self.library.dd_runtime_test_actor_skin(actor, 0), b"heroes/alpha/alpha_E")
        self.assertEqual(struct.unpack_from("<i", actor, 0xB68)[0], 0)
        for requested, expected in ((0, 4), (5, 5), (6, 4), (3, 5)):
            self.library.dd_runtime_test_change_colour(actor, requested)
            self.assertEqual(applied[-1], expected)
            self.assertEqual(struct.unpack_from("<i", actor, 0xB68)[0], expected)

    def test_windows_catalog_keeps_base_and_two_workshop_sources_with_identical_names(self):
        first = "C:/Steam/steamapps/workshop/content/262060/101/"
        second = "C:/Steam/steamapps/workshop/content/262060/202/"
        self.bind_catalog(
            roots=[
                (second, [f"alpha_{c}" for c in "ABCD"]),
                (first, [f"alpha_{c}" for c in "ABCD"]),
            ],
            preserve_sources=True,
        )
        origins = [self.library.dd_runtime_test_source(0x55, i).decode() for i in range(12)]
        self.assertEqual(origins, [""] * 4 + [first] * 4 + [second] * 4)
        for origin in set(origins):
            self.rig(origin + "heroes/alpha/anim", action="idle", pages=("idle.png",))
        for i, origin in enumerate(origins):
            skin = f"heroes/alpha/alpha_{'ABCD'[i % 4]}"
            self.texture(origin, skin, "idle.png")
            self.assertEqual(
                self.library.dd_runtime_test_sprite_at(skin.encode(), origin.encode()), 0x1234
            )
            self.assertEqual(
                self.loaded[-1][0], f">{origin}heroes/alpha/anim/alpha.sprite.idle.skel"
            )
            self.assertEqual(
                self.library.dd_runtime_test_texture(skin.encode(), origin.encode(), 0).decode(),
                f">{origin}{skin}/anim/",
            )

    def test_pinned_partial_mod_falls_back_to_base_and_dlc_without_other_mod(self):
        self.bind_catalog(roots=[("dlc/official/", [])])
        self.rig("mods/chosen/heroes/alpha/anim", action="idle", pages=("idle.png",))
        self.rig("heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.rig("dlc/official/heroes/alpha/anim", action="dead", pages=("dead.png",))
        self.rig("mods/other/heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.texture("mods/chosen/", self.skin, "idle.png")
        self.texture("", self.skin, "walk.png")
        self.texture("dlc/official/", self.skin, "dead.png")
        self.texture("mods/other/", self.skin, "walk.png")
        self.sources = {"walk.png": "mods/other/"}
        self.assertEqual(
            self.library.dd_runtime_test_sprite_at(self.skin.encode(), b"mods/chosen/"), 0x1234
        )
        self.assertEqual(
            [item[0] for item in self.loaded],
            [
                ">dlc/official/heroes/alpha/anim/alpha.sprite.dead.skel",
                ">heroes/alpha/anim/alpha.sprite.walk.skel",
                ">mods/chosen/heroes/alpha/anim/alpha.sprite.idle.skel",
            ],
        )
        self.assertEqual(
            self.library.dd_runtime_test_texture(self.skin.encode(), b"mods/chosen/", 1),
            b">heroes/alpha/alpha_E/anim/",
        )

    def test_loads_source_keys_and_releases_temporary_native_handles(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        self.assertEqual(self.library.dd_runtime_test_sprite(self.skin.encode()), 0x1234)
        self.assertEqual(
            self.loaded, [(">mods/chosen/heroes/alpha/anim/alpha.sprite.idle.skel", 0, bytes(32))]
        )
        self.assertEqual(self.released, [0])
        self.assertEqual(self.created, [1])
        self.assertEqual(self.destroyed, [True])
        self.assertEqual(self.matches[0], (1, b"heroes/alpha/alpha_E/anim/", 0, 0, 2))

    def test_conflicting_texture_sources_never_load_or_create_sprite(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        self.rig("mods/other/heroes/alpha/anim")
        self.sources["walk.png"] = "mods/other/"
        self.assertIsNone(self.library.dd_runtime_test_sprite(self.skin.encode()))
        self.assertEqual(self.loaded, [])
        self.assertEqual(self.created, [])
        self.assertEqual(self.destroyed, [True])

    def test_independent_actions_compose_dlc_and_base_skeletons(self):
        self.rig("dlc/official/heroes/alpha/anim", action="dead", pages=("dead.png",))
        self.rig("heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.entries[0].value = b"dead.png"
        self.sources = {"dead.png": "dlc/official/", "walk.png": ""}
        self.assertEqual(self.library.dd_runtime_test_sprite(self.skin.encode()), 0x1234)
        self.assertEqual(
            [entry[0] for entry in self.loaded],
            [
                ">dlc/official/heroes/alpha/anim/alpha.sprite.dead.skel",
                ">heroes/alpha/anim/alpha.sprite.walk.skel",
            ],
        )
        self.assertEqual(self.created, [2])
        self.assertEqual(self.released, [0, 1])

    def test_unrelated_palette_image_does_not_select_extra_skeletons(self):
        self.rig("mods/chosen/heroes/alpha/anim", pages=("idle.png",))
        self.assertEqual(self.library.dd_runtime_test_sprite(self.skin.encode()), 0x1234)
        self.assertEqual(self.created, [1])

    def test_sprite_identity_checks_every_action_source(self):
        self.rig("dlc/official/heroes/alpha/anim", action="dead", pages=("dead.png",))
        self.rig("heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.entries[0].value = b"dead.png"
        self.sources = {"dead.png": "dlc/official/", "walk.png": ""}
        self.assertEqual(self.library.dd_runtime_test_sprite(self.skin.encode()), 0x1234)
        states = (ctypes.c_ubyte * 0x60)()
        for i in range(2):
            ctypes.c_int.from_buffer(states, i * 0x30).value = i
            ctypes.c_int.from_buffer(states, i * 0x30 + 4).value = 1
        sprite = (ctypes.c_ubyte * 0x40)()
        ctypes.c_void_p.from_buffer(sprite, 0x20).value = ctypes.addressof(states)
        ctypes.c_void_p.from_buffer(sprite, 0x28).value = ctypes.addressof(states) + 0x60
        self.assertEqual(
            self.library.dd_runtime_test_matches(ctypes.addressof(sprite), self.skin.encode()), 1
        )
        self.rig("mods/other/heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.sources["walk.png"] = "mods/other/"
        self.assertEqual(
            self.library.dd_runtime_test_matches(ctypes.addressof(sprite), self.skin.encode()), 0
        )

    def test_native_cache_alias_and_failed_load_release_handle(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        self.alias = True
        self.assertIsNone(self.library.dd_runtime_test_sprite(self.skin.encode()))
        self.assertEqual(self.released, [0])
        self.assertEqual(self.created, [])
        self.alias = False
        self.loaded_ok = False
        self.assertIsNone(self.library.dd_runtime_test_sprite(self.skin.encode()))
        self.assertEqual(self.released, [0, 1])
        self.assertEqual(self.created, [])

    def original_handles(self):
        handles = (self.Handle * 1)()
        handles[0].index, handles[0].generation = 42, 9
        address = ctypes.addressof(handles)
        return handles, self.Vector(
            address, address + ctypes.sizeof(handles), address + ctypes.sizeof(handles)
        )

    def test_route_growth_preserves_live_addresses_and_existing_sources(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        saved = self.library.dd_runtime_test_route(self.skin.encode())
        self.assertTrue(saved)
        for i in range(300):
            skin = f"heroes/alpha/alpha_{i:03d}".encode()
            self.assertEqual(self.library.dd_runtime_test_sprite(skin), 0x1234)
        self.assertEqual(self.library.dd_runtime_test_route(self.skin.encode()), saved)
        self.assertEqual(self.library.dd_runtime_test_saved_route(saved, self.skin.encode()), 1)

    def test_catalog_growth_and_more_than_512_palettes(self):
        self.bind_catalog(roots=[], preserve_sources=True)
        for klass in range(160):
            self.assertEqual(self.library.dd_runtime_test_source(0x1000 + klass, 3), b"")
        self.assertEqual(self.library.dd_runtime_test_source(0x1000, 0), b"")
        roots = [(f"mods/provider_{i}/", [f"alpha_{c}" for c in "ABCD"]) for i in range(140)]
        self.bind_catalog(roots=roots, preserve_sources=True)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 563), b"mods/provider_0/")

    def test_more_than_256_skeletons_load_and_release_every_handle(self):
        for i in range(270):
            self.rig("mods/chosen/heroes/alpha/anim", action=f"action_{i:03d}")
        self.assertEqual(self.library.dd_runtime_test_sprite(self.skin.encode()), 0x1234)
        self.assertEqual(self.created, [270])
        self.assertEqual(len(self.loaded), 270)
        self.assertEqual(self.released, list(range(270)))

    def test_route_refusal_and_load_failure_use_original_constructor_arguments(self):
        handles, original = self.original_handles()
        self.assertEqual(
            self.library.dd_runtime_test_actor_sprite(
                self.skin.encode(), ctypes.byref(original), 7
            ),
            0x1234,
        )
        self.assertEqual(self.constructor_calls[-1], (ctypes.addressof(handles), 1, 7))
        self.rig("mods/chosen/heroes/alpha/anim")
        self.loaded_ok = False
        self.assertEqual(
            self.library.dd_runtime_test_actor_sprite(
                self.skin.encode(), ctypes.byref(original), 7
            ),
            0x1234,
        )
        self.assertEqual(self.constructor_calls[-1], (ctypes.addressof(handles), 1, 7))
        self.assertEqual(self.released, [0])
        self.loaded_ok = True
        self.create_failures = 1
        self.assertEqual(
            self.library.dd_runtime_test_actor_sprite(
                self.skin.encode(), ctypes.byref(original), 7
            ),
            0x1234,
        )
        self.assertEqual(self.constructor_calls[-1], (ctypes.addressof(handles), 1, 7))
        self.assertEqual(self.constructor_calls[-2][2], 0)

    def test_allocation_failures_fall_back_and_allow_later_retry(self):
        self.rig("mods/chosen/heroes/alpha/anim")
        handles, original = self.original_handles()
        saved = self.library.dd_runtime_test_route(self.skin.encode())
        for budget in range(18):
            skin = f"heroes/alpha/alpha_failure_{budget}".encode()
            self.library.dd_runtime_test_allocation_budget(budget)
            try:
                self.assertEqual(
                    self.library.dd_runtime_test_actor_sprite(skin, ctypes.byref(original), 7),
                    0x1234,
                )
            finally:
                self.library.dd_runtime_test_allocation_budget(-1)
            begin, count, flag = self.constructor_calls[-1]
            if flag == 7:
                self.assertEqual((begin, count), (ctypes.addressof(handles), 1))
            self.assertEqual(self.library.dd_runtime_test_saved_route(saved, self.skin.encode()), 1)
            self.assertEqual(self.library.dd_runtime_test_sprite(skin), 0x1234)

    def test_catalog_allocation_failure_leaves_existing_entries_usable(self):
        self.bind_catalog(roots=[], preserve_sources=True)
        for klass in range(16):
            self.assertEqual(self.library.dd_runtime_test_source(0x1000 + klass, 0), b"")
        # Entries, pointer-table growth and the stable catalog node each allocate.
        for budget in range(3):
            self.library.dd_runtime_test_allocation_budget(budget)
            try:
                self.assertIsNone(self.library.dd_runtime_test_source(0x2000, 0))
            finally:
                self.library.dd_runtime_test_allocation_budget(-1)
            self.assertEqual(self.library.dd_runtime_test_source(0x1000, 0), b"")
        self.assertEqual(self.library.dd_runtime_test_source(0x2000, 0), b"")

    def make_actor(self):
        actor = ctypes.create_string_buffer(0xC00)
        table = (ctypes.c_void_p * 8)()
        get_class = self.callback(ctypes.c_void_p, [ctypes.c_void_p], lambda unused: 0x55)
        table[7] = ctypes.cast(get_class, ctypes.c_void_p).value
        struct.pack_into("<Q", actor, 0, ctypes.addressof(table))
        self.actor_table = table
        return actor

    def io_counts(self):
        dirs, opens, stats = ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
        self.library.dd_runtime_test_io_counts(
            ctypes.byref(dirs), ctypes.byref(opens), ctypes.byref(stats)
        )
        return dirs.value, opens.value, stats.value

    def test_find_route_cache_hit_eliminates_disk_io_and_invalidates_on_catalog_change(self):
        self.bind_catalog(
            roots=[("mods/chosen/", ["alpha_E"])],
            preserve_sources=True,
        )
        self.library.dd_runtime_test_bind_colour(
            self.callback(None, [ctypes.c_void_p, ctypes.c_int], lambda t, c: None)
        )
        for i in range(4):
            action = f"action_{i:02d}"
            self.rig("mods/chosen/heroes/alpha/anim", action=action, pages=(f"{action}.png",))
            self.texture("mods/chosen/", self.skin, f"{action}.png")
        actor = self.make_actor()

        self.library.dd_runtime_test_reset_io()
        r1 = self.library.dd_runtime_test_find_route(actor, 4)
        self.assertTrue(r1)
        dirs, opens, stats = self.io_counts()
        self.assertGreater(opens, 0)

        self.library.dd_runtime_test_reset_io()
        self.resolve_calls = 0
        for _ in range(10):
            self.assertEqual(self.library.dd_runtime_test_find_route(actor, 4), r1)
        self.assertEqual(self.io_counts(), (0, 0, 0))
        self.assertEqual(self.resolve_calls, 0)

        # Adding an unrelated Mod changes catalog->signature, invalidates the fast
        # path, and reuses the stable Route pointer when same_plan matches.
        self.bind_catalog(
            roots=[("mods/unrelated/", []), ("mods/chosen/", ["alpha_E"])],
            preserve_sources=True,
        )
        self.library.dd_runtime_test_reset_io()
        self.assertEqual(self.library.dd_runtime_test_find_route(actor, 4), r1)
        self.assertGreater(self.io_counts()[1], 0)
        self.library.dd_runtime_test_reset_io()
        self.resolve_calls = 0
        self.assertEqual(self.library.dd_runtime_test_find_route(actor, 4), r1)
        self.assertEqual(self.io_counts(), (0, 0, 0))
        self.assertEqual(self.resolve_calls, 0)

        # Switching the slot's provider invalidates and resolves the new origin.
        self.rig("mods/other/heroes/alpha/anim", action="action_00", pages=("action_00.png",))
        self.texture("mods/other/", self.skin, "action_00.png")
        self.bind_catalog(
            roots=[("mods/other/", ["alpha_E"])],
            preserve_sources=True,
        )
        r2 = self.library.dd_runtime_test_find_route(actor, 4)
        self.assertTrue(r2)
        self.assertNotEqual(r2, r1)

    def test_cold_route_parses_each_atlas_once_and_does_not_cache_failures(self):
        # Presence of base heroes/alpha selects the standard runtime_route path
        # (RigDirCache), not the custom Mod class path.
        (self.root / "heroes/alpha").mkdir(parents=True, exist_ok=True)
        self.bind_catalog(roots=[("mods/chosen/", ["alpha_E"])], preserve_sources=True)
        self.library.dd_runtime_test_bind_colour(
            self.callback(None, [ctypes.c_void_p, ctypes.c_int], lambda t, c: None)
        )
        for i in range(10):
            action = f"action_{i:02d}"
            self.rig("mods/chosen/heroes/alpha/anim", action=action, pages=(f"{action}.png",))
            self.texture("mods/chosen/", self.skin, f"{action}.png")
        actor = self.make_actor()
        # Warm the catalog separately so the counters measure only runtime_route().
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 4), b"mods/chosen/")

        self.library.dd_runtime_test_reset_io()
        route = self.library.dd_runtime_test_find_route(actor, 4)
        self.assertTrue(route)
        dirs, opens, _ = self.io_counts()
        self.assertEqual(opens, 10)
        self.assertLessEqual(dirs, 4)
        self.assertEqual(
            self.library.dd_runtime_test_sprite_at(self.skin.encode(), b"mods/chosen/"), 0x1234
        )
        self.assertEqual(self.created[-1], 10)

        # A broken local rig must refuse and must NOT be negative-cached.
        broken = self.root / "mods/chosen/heroes/alpha/alpha_E/anim/alpha.sprite.broken.skel"
        broken.write_bytes(b"missing atlas")
        # Bump delegate pointer (offset 0x208, included in catalog signature)
        # while keeping the archive index valid.
        struct.pack_into("<Q", self.root_buffers[0], 0x208, 1)
        self.assertEqual(self.library.dd_runtime_test_source(0x55, 4), b"mods/chosen/")
        self.assertIsNone(self.library.dd_runtime_test_find_route(actor, 4))
        broken.unlink()
        self.assertTrue(self.library.dd_runtime_test_find_route(actor, 4))

    def test_custom_mod_class_route_cache_hit_eliminates_disk_io(self):
        self.rig("mods/base/heroes/alpha/anim", action="idle", pages=("idle.png",))
        self.rig("mods/base/heroes/alpha/anim", action="walk", pages=("walk.png",))
        self.texture("mods/base/", "heroes/alpha/alpha_A", "idle.png")
        self.texture("mods/base/", "heroes/alpha/alpha_A", "walk.png")
        self.rig("mods/skin/heroes/alpha/alpha_B/anim", action="idle", pages=("idle.png",))
        self.texture("mods/skin/", "heroes/alpha/alpha_B", "idle.png")
        self.sources = {"idle.png": "mods/skin/", "walk.png": "mods/base/"}
        self.bind_catalog(
            roots=[("mods/skin/", ["alpha_B"]), ("mods/base/", ["alpha_A"])],
            preserve_sources=True,
            base_names=[],
        )
        self.library.dd_runtime_test_bind_colour(
            self.callback(None, [ctypes.c_void_p, ctypes.c_int], lambda t, c: None)
        )
        actor = self.make_actor()
        # Custom class lookup resolves through mounted_path against real files.
        ptr = ctypes.c_void_p

        def resolve_custom(storage, mount, request, output, capacity):
            self.resolve_calls += 1
            text = request[1:] if request.startswith(b">") else None
            if text is None:
                req = request.decode()
                for prefix in ("mods/skin/", "mods/base/"):
                    candidate = self.root / prefix / req
                    if candidate.is_file():
                        text = (prefix + req).encode()
                        break
            if text is None or len(text) >= capacity:
                return False
            ctypes.memmove(output, text + b"\0", len(text) + 1)
            return True

        resolve_cb = self.callback(
            ctypes.c_bool, [ptr, ctypes.c_int, ctypes.c_char_p, ptr, ctypes.c_uint], resolve_custom
        )
        address = ctypes.addressof(ctypes.c_char.from_buffer(self.managers))
        self.library.dd_runtime_test_bind(
            address - 0x1D744F0,
            self.callbacks[0],
            self.callbacks[1],
            resolve_cb,
            self.callbacks[3],
            self.callbacks[4],
            self.callbacks[5],
            self.callbacks[6],
            self.callbacks[7],
        )
        self.bind_catalog(
            roots=[("mods/skin/", ["alpha_B"]), ("mods/base/", ["alpha_A"])],
            preserve_sources=True,
            base_names=[],
        )
        self.library.dd_runtime_test_bind_colour(
            self.callback(None, [ctypes.c_void_p, ctypes.c_int], lambda t, c: None)
        )
        r1 = self.library.dd_runtime_test_find_route(actor, 1)
        self.assertTrue(r1)
        self.library.dd_runtime_test_reset_io()
        self.resolve_calls = 0
        for _ in range(5):
            self.assertEqual(self.library.dd_runtime_test_find_route(actor, 1), r1)
        self.assertEqual(self.io_counts(), (0, 0, 0))
        self.assertEqual(self.resolve_calls, 0)


class RigDiscoveryHardeningTest(unittest.TestCase):
    """Sanitizer-backed tests for long UTF-8 paths, cwd fallback, and edge guards."""

    def compile_and_run(
        self,
        root,
        name,
        code,
        extra_flags=(),
        args=(),
        sanitizer="-fsanitize=address,undefined",
    ):
        source = root / f"{name}.c"
        binary = root / name
        source.write_text(code, encoding="utf-8")
        cmd = [
            "clang",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
        ]
        if sanitizer:
            cmd.append(sanitizer)
        cmd.extend([*extra_flags, str(source), "-ldl", "-lm", "-o", str(binary)])
        subprocess.run(cmd, check=True, timeout=COMPILE_TIMEOUT)
        return subprocess.run(
            [str(binary), *args],
            cwd=root,
            capture_output=True,
            text=True,
            timeout=RUN_TIMEOUT,
        )

    @staticmethod
    def write_rig(root, directory, action="idle", pages=("idle.png",)):
        path = root / directory
        path.mkdir(parents=True, exist_ok=True)
        (path / f"alpha.sprite.{action}.skel").write_bytes(b"fixture skeleton")
        (path / f"alpha.sprite.{action}.atlas").write_text(
            "".join(
                f"\n{page}\nsize: 8,8\nformat: RGBA8888\nregion\n  rotate: false\n"
                for page in pages
            ),
            encoding="utf-8",
        )

    @staticmethod
    def write_file(root, relative, content=b"texture fixture"):
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    def test_utf8_long_texture_path_preserves_full_palette_directory(self):
        with tempfile.TemporaryDirectory(prefix="dd-utf8-tex-") as directory:
            root = Path(directory)
            # 7 nested UTF-8 Chinese segments: each component < 255 bytes (NAME_MAX),
            # full texture path is ~333 bytes (within 270..450), skeleton path < 255.
            segment = "中文皮肤目录_模组路径_长名称"
            origin_333 = "mods/" + "/".join([segment] * 7) + "/"
            origin_417 = "mods/" + "/".join([segment] * 9) + "/"
            skin = "heroes/alpha/alpha_E"
            actual_333 = f"{origin_333}{skin}/anim/idle.png"
            actual_417 = f"{origin_417}{skin}/anim/idle.png"
            self.assertGreaterEqual(len(actual_333.encode("utf-8")), 270)
            self.assertLessEqual(len(actual_333.encode("utf-8")), 450)
            self.assertGreaterEqual(len(actual_417.encode("utf-8")), 270)
            self.assertLessEqual(len(actual_417.encode("utf-8")), 450)

            self.write_rig(root, "heroes/alpha/anim", action="idle", pages=("idle.png",))
            self.write_file(root, actual_333)
            self.write_file(root, actual_417)

            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static char fake_storage[0x40];
static void *storage_ptr = fake_storage;
static void *manager_ptr = (void *)0x20;
static bool resolve_passthrough(void *s, int mount, const char *req, char *out,
                                unsigned cap) {
  (void)s;
  (void)mount;
  assert(req[0] == '>');
  return dd_copy(out, cap, req + 1);
}
int main(int argc, char **argv) {
  assert(argc == 5);
  const char *origin_a = argv[1], *actual_a = argv[2];
  const char *origin_b = argv[3], *actual_b = argv[4];
  base = 0;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_RESOURCE] = (uintptr_t)&manager_ptr;
  full_path = resolve_passthrough;

  RigPlan direct = {0};
  const char *short_key = ">heroes/alpha/anim/alpha.sprite.idle.skel";
  assert(strlen(short_key) < 255);
  assert(add_rig_key(&direct, short_key));
  assert(record_palette(&direct, short_key, actual_a));
  char expected_a[512], expected_b[512];
  snprintf(expected_a, sizeof(expected_a), ">%sheroes/alpha/alpha_E/anim/",
           origin_a);
  snprintf(expected_b, sizeof(expected_b), ">%sheroes/alpha/alpha_E/anim/",
           origin_b);
  assert(!strcmp(direct.entries[0].palette, expected_a));
  free(direct.entries);

  RigPlan direct_b = {0};
  assert(add_rig_key(&direct_b, short_key));
  assert(record_palette(&direct_b, short_key, actual_b));
  assert(!strcmp(direct_b.entries[0].palette, expected_b));
  free(direct_b.entries);

  const Route *route_a = runtime_route("heroes/alpha/alpha_E", origin_a, NULL);
  assert(route_a && route_a->plan && route_a->plan->count == 1);
  assert(!strcmp(route_a->plan->entries[0].key, short_key));
  assert(!strcmp(route_a->plan->entries[0].palette, expected_a));

  const Route *route_b = runtime_route("heroes/alpha/alpha_E", origin_b, NULL);
  assert(route_b && route_b->plan && route_b->plan->count == 1);
  assert(!strcmp(route_b->plan->entries[0].key, short_key));
  assert(!strcmp(route_b->plan->entries[0].palette, expected_b));

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(
                root,
                "utf8_tex",
                code,
                args=(origin_333, actual_333, origin_417, actual_417),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_utf8_long_rig_and_portrait_keys_and_native_key_limit_diagnostics(self):
        with tempfile.TemporaryDirectory(prefix="dd-utf8-keys-") as directory:
            root = Path(directory)
            segment = "中文皮肤目录_模组路径_长名称"
            origin = "mods/" + "/".join([segment] * 7) + "/"
            skin = "heroes/alpha/alpha_A"
            expected_rig_key = f">{origin}heroes/alpha/anim/alpha.sprite.idle.skel"
            expected_portrait_key = f">{origin}{skin}/alpha_portrait_roster.png"
            self.assertGreaterEqual(len(expected_rig_key.encode("utf-8")), 270)
            self.assertLessEqual(len(expected_rig_key.encode("utf-8")), 400)
            self.assertGreaterEqual(len(expected_portrait_key.encode("utf-8")), 270)
            self.assertLessEqual(len(expected_portrait_key.encode("utf-8")), 400)

            (root / "heroes/alpha").mkdir(parents=True, exist_ok=True)
            self.write_rig(root, f"{origin}heroes/alpha/anim", action="idle", pages=("idle.png",))
            self.write_file(root, f"{origin}{skin}/anim/idle.png")
            self.write_file(root, f"{origin}{skin}/alpha_portrait_roster.png", b"portrait")

            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char fake_storage[0x40], fake_klass[0x200], fake_actor[0xc00];
static unsigned char fake_campaign[0xf00], fake_node[0x80];
static void *storage_ptr = fake_storage;
static void *manager_ptr = (void *)0x20;
static char stored_keys[16][513];
static char truncated_buf[256];
static unsigned next_handle_idx, spine_loads, spine_releases, texture_loads,
    sprite_news;
static int name_mode; /* 0: full, 1: truncate 255, 2: NULL */

static void *get_fake_class(void *a) {
  (void)a;
  return fake_klass;
}
static void *fake_assets(void) { return fake_campaign; }
static bool resolve_passthrough(void *s, int mount, const char *req, char *out,
                                unsigned cap) {
  (void)s;
  (void)mount;
  assert(req[0] == '>');
  return dd_copy(out, cap, req + 1);
}
static void mock_load_spine(Handle *out, const char *key, int flags,
                            const void *cb) {
  (void)flags;
  (void)cb;
  assert(next_handle_idx < 16);
  assert(dd_copy(stored_keys[next_handle_idx], 513, key));
  *out = (Handle){(int)next_handle_idx++, 1, NULL};
  ++spine_loads;
}
static void mock_load_texture(Handle *out, const char *key, unsigned flags) {
  (void)flags;
  assert(next_handle_idx < 16);
  assert(dd_copy(stored_keys[next_handle_idx], 513, key));
  *out = (Handle){(int)next_handle_idx++, 1, NULL};
  ++texture_loads;
}
static void mock_release(Handle *h) {
  if (h->generation >= 0)
    ++spine_releases;
  *h = (Handle){0, -1, NULL};
}
static void *mock_get(void *m, const Handle *h) {
  (void)m;
  return h->generation >= 0 ? (void *)1 : NULL;
}
static void *mock_new(const Handles *h, int flag) {
  (void)h;
  (void)flag;
  ++sprite_news;
  return (void *)0x1234;
}
static const char *mock_name(void *m, const Handle *h) {
  (void)m;
  if (h->index < 0 || h->generation < 0 || (unsigned)h->index >= next_handle_idx)
    return NULL;
  const char *full = stored_keys[h->index];
  if (name_mode == 1 && strlen(full) >= 256) {
    memcpy(truncated_buf, full, 255);
    truncated_buf[255] = 0;
    return truncated_buf;
  }
  if (name_mode == 2 && strlen(full) >= 256)
    return NULL;
  return full;
}
int main(int argc, char **argv) {
  assert(argc == 4);
  const char *origin = argv[1], *expected_rig = argv[2],
             *expected_portrait = argv[3];
  base = 0;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_RESOURCE] = (uintptr_t)&manager_ptr;
  native_symbols.values[DD_ASSETS] = (uintptr_t)fake_assets;
  void *node_ptr = fake_node;
  memcpy(fake_campaign + DD_LINUX_CAMPAIGN_PREVIEW_ROOT_OFFSET, &node_ptr,
         sizeof(node_ptr));
  void *vtable[8] = {0};
  vtable[DD_CLASS_VTABLE_OFFSET / sizeof(void *)] = (void *)get_fake_class;
  void *vt_ptr = vtable;
  memcpy(fake_actor, &vt_ptr, sizeof(vt_ptr));

  runtime_enabled = 1;
  full_path = resolve_passthrough;
  load_spine = mock_load_spine;
  load_texture = mock_load_texture;
  release_spine = mock_release;
  get_resource = mock_get;
  native_new = mock_new;
  resource_name = mock_name;

  /* 1. Rig key 270..400 bytes: full key preserved without 256 truncation. */
  const Route *route = runtime_route("heroes/alpha/alpha_A", origin, NULL);
  assert(route && route->plan && route->plan->count == 1);
  assert(!strcmp(route->plan->entries[0].key, expected_rig));

  name_mode = 0;
  assert(make_sprite(NULL, route) == (void *)0x1234);
  assert(spine_loads == 1 && spine_releases == 1 && sprite_news == 1);
  assert(!strcmp(stored_keys[0], expected_rig));

  /* 2. Mock resource_name 256-byte truncation on rig key: release + log. */
  name_mode = 1;
  assert(make_sprite(NULL, route) == NULL);
  assert(spine_loads == 2 && spine_releases == 2 && sprite_news == 1);

  /* 3. Mock resource_name NULL on rig key: release + log. */
  name_mode = 2;
  assert(make_sprite(NULL, route) == NULL);
  assert(spine_loads == 3 && spine_releases == 3 && sprite_news == 1);

  /* 4. Portrait key 270..400 bytes: full key preserved without truncation. */
  SkinSource entry = {0};
  assert(dd_copy(entry.skin, sizeof(entry.skin), "heroes/alpha/alpha_A"));
  assert(dd_copy(entry.origin, sizeof(entry.origin), origin));
  SkinCatalog catalog = {.klass = fake_klass, .count = 1, .entries = &entry};

  Handle slot = {0, -1, NULL};
  mock_load_texture(&slot, "heroes/alpha/alpha_A/alpha_portrait_roster.png", 0);
  Handles view = {&slot, &slot + 1, &slot + 1};
  memcpy(fake_node + DD_PREVIEW_NODE_SPRITE_OFFSET - DD_PREVIEW_PORTRAITS_DELTA,
         &view, sizeof(view));

  name_mode = 0;
  unsigned loads_before = texture_loads, rel_before = spine_releases;
  sync_portraits_with_catalog(fake_actor, &catalog);
  assert(entry.portrait_state == 1);
  assert(!strcmp(entry.portrait_key, expected_portrait));
  assert(texture_loads == loads_before + 1 && spine_releases == rel_before + 1);
  assert(!strcmp(stored_keys[slot.index], expected_portrait));

  /* 5. Portrait with 256-byte truncation: release, negative-cache, no spam. */
  mock_release(&slot);
  mock_load_texture(&slot, "heroes/alpha/alpha_A/alpha_portrait_roster.png", 0);
  int orig_idx = slot.index;
  entry.portrait_state = 0;
  entry.portrait_key[0] = 0;
  name_mode = 1;
  loads_before = texture_loads;
  rel_before = spine_releases;
  sync_portraits_with_catalog(fake_actor, &catalog);
  assert(slot.index == orig_idx);
  assert(texture_loads == loads_before + 1 && spine_releases == rel_before + 1);
  assert(entry.portrait_state == -1 && entry.portrait_key[0] == 0);
  sync_portraits_with_catalog(fake_actor, &catalog);
  assert(texture_loads == loads_before + 1);

  /* 6. Portrait with NULL resource_name: release, negative-cache, no spam. */
  entry.portrait_state = 0;
  entry.portrait_key[0] = 0;
  name_mode = 2;
  loads_before = texture_loads;
  rel_before = spine_releases;
  sync_portraits_with_catalog(fake_actor, &catalog);
  assert(slot.index == orig_idx);
  assert(texture_loads == loads_before + 1 && spine_releases == rel_before + 1);
  assert(entry.portrait_state == -1 && entry.portrait_key[0] == 0);
  sync_portraits_with_catalog(fake_actor, &catalog);
  assert(texture_loads == loads_before + 1);

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(
                root,
                "utf8_keys",
                code,
                args=(origin, expected_rig_key, expected_portrait_key),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            rig_len = len(expected_rig_key.encode("utf-8"))
            portrait_len = len(expected_portrait_key.encode("utf-8"))
            self.assertEqual(
                result.stderr.count(f"reason=native_key_limit len={rig_len}"),
                2,
                result.stderr,
            )
            self.assertEqual(
                result.stderr.count(f"reason=native_key_limit len={portrait_len}"),
                2,
                result.stderr,
            )
            self.assertIn("DD_RIG_SPRITE_REFUSED", result.stderr)
            self.assertIn("DD_RIG_PORTRAIT_REFUSED", result.stderr)

    def test_over_512_byte_paths_refused_with_too_long_log(self):
        with tempfile.TemporaryDirectory(prefix="dd-too-long-") as directory:
            root = Path(directory)
            # 12 segments * 41 bytes + 11 slashes + 6 = 509 bytes (< 512 for origin,
            # > 512 once joined with heroes/alpha/alpha_A/anim/idle.png).
            segment = "中文皮肤目录_模组路径_长名称"
            origin_near_512 = "mods/" + "/".join([segment] * 12) + "/"
            origin_over_512 = "mods/" + "/".join([segment] * 13) + "/"
            rig_dir_near_512 = "mods/" + "/".join([segment] * 11) + "/heroes/alpha/anim"
            self.assertLess(len(origin_near_512.encode("utf-8")), 512)
            self.assertGreater(len(origin_over_512.encode("utf-8")), 512)
            self.assertLess(len(rig_dir_near_512.encode("utf-8")), 512)
            rig_key_path = f">{rig_dir_near_512}/alpha.sprite.very_long_action_name_0123456789.skel"
            self.assertGreaterEqual(len(rig_key_path.encode("utf-8")), 513)

            (root / "heroes/alpha").mkdir(parents=True, exist_ok=True)
            self.write_file(root, f"{origin_near_512}heroes/alpha/alpha_A/anim/idle.png")
            self.write_rig(
                root,
                rig_dir_near_512,
                action="very_long_action_name_0123456789",
                pages=("idle.png",),
            )

            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static char fake_storage[0x40];
static void *storage_ptr = fake_storage;
static void *manager_ptr = (void *)0x20;
static bool resolve_passthrough(void *s, int mount, const char *req, char *out,
                                unsigned cap) {
  (void)s;
  (void)mount;
  assert(req[0] == '>');
  return dd_copy(out, cap, req + 1);
}
int main(int argc, char **argv) {
  assert(argc == 4);
  const char *origin_near = argv[1], *origin_over = argv[2],
             *rig_dir = argv[3];
  base = 0;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_RESOURCE] = (uintptr_t)&manager_ptr;
  full_path = resolve_passthrough;

  /* 1. record_palette refuses directory > 512 bytes with reason=too_long. */
  RigPlan plan = {0};
  const char *short_key = ">heroes/alpha/anim/alpha.sprite.idle.skel";
  assert(add_rig_key(&plan, short_key));
  char long_actual[600];
  memset(long_actual, 'a', 520);
  memcpy(long_actual + 520, "/idle.png", 10);
  assert(!record_palette(&plan, short_key, long_actual));

  /* 2. add_rig_key refuses key >= 513 bytes with reason=too_long. */
  char long_key[600];
  long_key[0] = '>';
  memset(long_key + 1, 'b', 512);
  memcpy(long_key + 513, "/a.skel", 8);
  assert(!add_rig_key(&plan, long_key));
  free(plan.entries);

  /* 3. runtime_route refuses origin >= 512 bytes with reason=too_long. */
  assert(runtime_route("heroes/alpha/alpha_A", origin_over, NULL) == NULL);

  /* 4. runtime_route refuses origin + request > 512 bytes with reason=too_long. */
  assert(runtime_route("heroes/alpha/alpha_A", origin_near, NULL) == NULL);

  /* 5. rig_files refuses skeleton key >= 513 bytes with reason=too_long. */
  NativeFileMatch files = {0};
  assert(rig_files(rig_dir, &files) == -1);
  free(files.begin);

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(
                root,
                "too_long",
                code,
                args=(origin_near_512, origin_over_512, rig_dir_near_512),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("DD_RIG_TEXTURE_PATH_REFUSED reason=too_long", result.stderr)
            self.assertIn(
                "DD_RIG_SOURCE_REFUSED skin=heroes/alpha/alpha_A reason=too_long", result.stderr
            )
            self.assertIn("DD_RIG_PATH_REFUSED", result.stderr)
            self.assertGreaterEqual(result.stderr.count("reason=too_long"), 5, result.stderr)

    def test_empty_catalog_game_root_falls_back_to_cached_cwd_and_fails_closed(self):
        with tempfile.TemporaryDirectory(prefix="dd-empty-root-") as directory:
            root = Path(directory)
            dlc_abs = str(root / "dlc/official")
            self.write_rig(
                root, "dlc/official/heroes/alpha/anim", action="idle", pages=("idle.png",)
            )
            self.write_file(root, "dlc/official/heroes/alpha/alpha_A/anim/idle.png")
            self.write_file(root, "mods/other/heroes/alpha/alpha_A/anim/other.png")

            code = (
                """#define _GNU_SOURCE
#include <errno.h>
#include <unistd.h>
static int force_getcwd_fail;
static char *fixture_getcwd(char *buf, size_t size) {
  if (force_getcwd_fail) {
    errno = ERANGE;
    return NULL;
  }
  return getcwd(buf, size);
}
#define getcwd fixture_getcwd
#define DD_RIG_RUNTIME_TEST
#include \""""
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char fake_storage[0x40];
static void *storage_ptr = fake_storage;
static void *manager_ptr = (void *)0x20;
static char alt_roots[2][0x210];
static unsigned alt_root_count = 2;

static unsigned mock_alt_count(void *device) {
  (void)device;
  return alt_root_count;
}
static const void *mock_alt_root(void *device, unsigned i) {
  (void)device;
  return i < alt_root_count ? alt_roots[i] : NULL;
}
static bool resolve_passthrough(void *s, int mount, const char *req, char *out,
                                unsigned cap) {
  (void)s;
  (void)mount;
  assert(req[0] == '>');
  return dd_copy(out, cap, req + 1);
}
int main(int argc, char **argv) {
  assert(argc == 2);
  const char *dlc_abs = argv[1];
  base = 0;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_RESOURCE] = (uintptr_t)&manager_ptr;
  void *dev = (void *)0x55;
  memcpy(fake_storage + DD_STORAGE_DATA_DEVICE_OFFSET, &dev, sizeof(dev));
  alternate_count = mock_alt_count;
  alternate_root = mock_alt_root;
  full_path = resolve_passthrough;

  assert(dd_copy(alt_roots[0], 512, dlc_abs));
  assert(dd_copy(alt_roots[1], 512, "mods/other/"));

  SkinCatalog catalog = {0};
  catalog.game_root[0] = '\0';

  /* 1. pinned_texture falls back to cached_game_root when game_root is "". */
  DdGameRoot lazy = {0};
  char out[512] = {0};
  assert(pinned_texture(out, "mods/skin/",
                        "heroes/alpha/alpha_A/anim/idle.png",
                        catalog.game_root, &lazy) == 1);
  assert(lazy.state == 1);
  char expected_tex[512];
  snprintf(expected_tex, sizeof(expected_tex),
           "%s/heroes/alpha/alpha_A/anim/idle.png", dlc_abs);
  assert(!strcmp(out, expected_tex));
  /* User mod is still excluded as non-official. */
  assert(pinned_texture(out, "mods/skin/",
                        "heroes/alpha/alpha_A/anim/other.png",
                        catalog.game_root, &lazy) == 0);

  /* 2. runtime_route with catalog->game_root[0] == '\0' recognizes DLC hero. */
  const Route *route =
      runtime_route("heroes/alpha/alpha_A", "mods/skin/", &catalog);
  assert(route && route->plan && route->plan->count == 1);
  char expected_rig[512], expected_pal[512];
  snprintf(expected_rig, sizeof(expected_rig),
           ">%s/heroes/alpha/anim/alpha.sprite.idle.skel", dlc_abs);
  snprintf(expected_pal, sizeof(expected_pal),
           ">%s/heroes/alpha/alpha_A/anim/", dlc_abs);
  assert(!strcmp(route->plan->entries[0].key, expected_rig));
  assert(!strcmp(route->plan->entries[0].palette, expected_pal));
  clear_routes();

  /* 3. Fail-closed when roots > 0 and fallback cwd is empty. */
  DdGameRoot failed_lazy = {.state = -1};
  assert(pinned_texture(out, "mods/skin/",
                        "heroes/alpha/alpha_A/anim/idle.png",
                        catalog.game_root, &failed_lazy) == -1);
  assert(pinned_texture(out, "mods/skin/",
                        "heroes/alpha/alpha_A/anim/idle.png",
                        catalog.game_root, NULL) == -1);

  force_getcwd_fail = 1;
  assert(runtime_route("heroes/alpha/alpha_A", "mods/skin/", &catalog) == NULL);
  /* Also verify fail-closed inside runtime_route even when base hero exists. */
  assert(!mkdir("heroes", 0755) && !mkdir("heroes/alpha", 0755));
  assert(runtime_route("heroes/alpha/alpha_A", "mods/skin/", &catalog) == NULL);

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(root, "empty_root", code, args=(dlc_abs,))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_append_palette_files_case_dedup_and_null_alternate_root(self):
        with tempfile.TemporaryDirectory(prefix="dd-p2-6-") as directory:
            root = Path(directory)
            self.write_file(root, "mods/a/heroes/alpha/alpha_A/anim/Idle.png")
            self.write_file(root, "heroes/alpha/alpha_A/anim/idle.png")
            self.write_file(root, "mods/a/heroes/alpha/alpha_A/anim/WALK.TGA")
            self.write_file(root, "heroes/alpha/alpha_A/anim/walk.tga")

            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char fake_storage[0x40];
static void *storage_ptr = fake_storage;
static char valid_root[0x210] = "mods/a/";
static int null_alt_countdown;
static const char *native_skins[1] = {"heroes/alpha/alpha_A/"};

static unsigned mock_colour_count(void *k) {
  (void)k;
  return 1;
}
static const char *mock_colour_path(void *k, unsigned i) {
  (void)k;
  return i == 0 ? native_skins[0] : NULL;
}
static void mock_match_device(NativeFileMatch *files, void *dev,
                              const char *dir, const char *pat, int d, int o,
                              int f) {
  (void)dev;
  (void)dir;
  (void)pat;
  (void)d;
  (void)o;
  (void)f;
  *files = (NativeFileMatch){0};
}
static void mock_destroy_match(NativeFileMatch *files) {
  free(files->begin);
  *files = (NativeFileMatch){0};
}
static unsigned mock_alt_count(void *dev) {
  (void)dev;
  return 1;
}
static const void *mock_alt_root(void *dev, unsigned i) {
  (void)dev;
  (void)i;
  if (null_alt_countdown > 0) {
    --null_alt_countdown;
    return valid_root;
  }
  return NULL;
}
int main(void) {
  /* 1. append_palette_files deduplicates case-insensitively via palette_path_equal. */
  NativeFileMatch files = {0};
  assert(append_palette_files(&files, "mods/a/", "heroes/alpha/alpha_A/anim/"));
  assert(append_palette_files(&files, "", "heroes/alpha/alpha_A/anim/"));
  size_t count = 0;
  assert(file_match_count(&files, &count));
  assert(count == 2);
  free(files.begin);

  /* 2. build_catalog safely returns 0 when alternate_root returns NULL. */
  base = 0;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  void *dev = (void *)0x55;
  memcpy(fake_storage + DD_STORAGE_DATA_DEVICE_OFFSET, &dev, sizeof(dev));
  colour_count = mock_colour_count;
  colour_path = mock_colour_path;
  match_device = mock_match_device;
  destroy_match = mock_destroy_match;
  alternate_count = mock_alt_count;
  alternate_root = mock_alt_root;

  SkinSource entries[1] = {0};
  SkinCatalog catalog = {.entries = entries};
  null_alt_countdown = 0;
  assert(build_catalog(&catalog, (void *)0x1, dev, 1, 1, "heroes/alpha",
                       "heroes/alpha/", "(.*)alpha_([A-Z])(\\\\|/)", "", 1) ==
         0);

  /* 3. source_catalog also cleans up cleanly if alternate_root turns NULL mid-build. */
  null_alt_countdown = 1;
  assert(source_catalog((void *)0x1) == NULL);

  clear_catalogs();
  return 0;
}
"""
            )
            result = self.compile_and_run(
                root,
                "p2_6",
                code,
                extra_flags=("-DDD_PALETTE_CASE_INSENSITIVE_TEST",),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_actor_and_preview_slot_pointer_collision_isolation(self):
        with tempfile.TemporaryDirectory(prefix="dd-ptr-collision-") as directory:
            root = Path(directory)
            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char fake_klass[0x200];
static Handle native_handle = {0, 1, NULL};
static unsigned char restored_sprite[0x40];
static const char *restored_anim = "idle";
static const char *restored_anim_ptr;
static unsigned discard_calls, native_new_calls;

static void *mock_new(const Handles *h, int flag) {
  (void)h;
  (void)flag;
  ++native_new_calls;
  restored_anim_ptr = restored_anim;
  void *anim_slot = &restored_anim_ptr;
  memcpy(restored_sprite + DD_SPRITE_ANIMATION_OFFSET, &anim_slot,
         sizeof(anim_slot));
  return restored_sprite;
}
static void mock_set_anim(void *s, const char *n, int l, int f) {
  (void)s;
  (void)n;
  (void)l;
  (void)f;
}
static float mock_anim_len(void *s, const char *n) {
  (void)s;
  (void)n;
  return 1.0f;
}
static void mock_set_time(void *s, float t) {
  (void)s;
  (void)t;
}
static const char *mock_anim_name(void *s) {
  (void)s;
  return "idle";
}
static void mock_discard(void **s) {
  assert(s && *s == (void *)0x2222);
  ++discard_calls;
}
int main(void) {
  base = 0;
  runtime_enabled = 1;
  native_symbols.values[DD_ACTOR_SPRITE_FIELD] = 0x100;
  native_symbols.values[DD_ANIMATION_LENGTH] = (uintptr_t)mock_anim_len;
  native_symbols.values[DD_SET_TIME] = (uintptr_t)mock_set_time;
  native_symbols.values[DD_ANIMATION_NAME] = (uintptr_t)mock_anim_name;
  native_symbols.values[DD_DISCARD_SPRITE] = (uintptr_t)mock_discard;
  native_new = mock_new;
  set_animation = mock_set_anim;

  Handles handles = {&native_handle, &native_handle + 1, &native_handle + 1};
  memcpy(fake_klass + DD_CLASS_HANDLES_OFFSET, &handles, sizeof(handles));

  /* Same raw address used as both an actor pointer and a preview void** slot. */
  void *shared_buf[64] = {0};
  void *actor_addr = (void *)shared_buf;
  void **slot_addr = shared_buf;

  ActorSprite *a = actor_sprite_slot(actor_addr, 1);
  assert(a && actor_sprite_count == 1 && preview_slot_count == 0);
  a->sprite = (void *)0x1111;
  a->routed = 0;
  a->pending = 1;
  a->fallback_initialized = 1;

  *slot_addr = (void *)0x2222;
  assert(remember_custom_preview(slot_addr, (void *)0x2222));
  assert(actor_sprite_count == 1 && preview_slot_count == 1);

  /* Writing preview slot must not mutate the actor state at the same address. */
  ActorSprite *a_after_preview = actor_sprite_slot(actor_addr, 0);
  PreviewSlot *p_entry = preview_slot(slot_addr, 0);
  assert(a_after_preview == a);
  assert(a_after_preview->sprite == (void *)0x1111 &&
         a_after_preview->routed == 0 && a_after_preview->pending == 1 &&
         a_after_preview->fallback_initialized == 1);
  assert(p_entry && p_entry->sprite == (void *)0x2222 && p_entry->routed == 1);

  /* Mutating actor state must not mutate the preview slot at the same address. */
  remember_actor_sprite(actor_addr, (void *)0x3333);
  assert(a->sprite == (void *)0x3333 && a->routed == 1 && a->pending == 0);
  assert(p_entry->sprite == (void *)0x2222 && p_entry->routed == 1);

  /* Restoring native preview updates preview_slots without touching actor_sprites. */
  assert(restore_native_preview(slot_addr, fake_klass) == 1);
  assert(native_new_calls == 1 && discard_calls == 1);
  assert(*slot_addr == restored_sprite);
  assert(p_entry->routed == 0 && p_entry->sprite == restored_sprite);
  assert(a->sprite == (void *)0x3333 && a->routed == 1 &&
         a->fallback_initialized == 1);

  clear_routes();
  assert(actor_sprite_count == 0 && preview_slot_count == 0);
  assert(!actor_sprite_slot(actor_addr, 0) && !preview_slot(slot_addr, 0));
  return 0;
}
"""
            )
            result = self.compile_and_run(root, "ptr_collision", code)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_non_hero_actors_do_not_enter_actor_sprites_table(self):
        with tempfile.TemporaryDirectory(prefix="dd-non-hero-") as directory:
            root = Path(directory)
            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char monster_klass[0x100], prop_klass[0x100];
static unsigned colour_calls, preview_calls;

static void *get_monster_class(void *a) {
  (void)a;
  return monster_klass;
}
static void *get_prop_class(void *a) {
  (void)a;
  return prop_klass;
}
static unsigned mock_colour_count(void *k) {
  return k == monster_klass ? 1 : 0;
}
static const char *mock_colour_path(void *k, unsigned i) {
  return (k == monster_klass && i == 0) ? "monsters/skeleton/skeleton_A/"
                                        : NULL;
}
static void mock_original_colour(void *a, int c) {
  (void)a;
  (void)c;
  assert(override_route == NULL);
  ++colour_calls;
}
static void mock_original_preview(void *p, void *a) {
  (void)p;
  (void)a;
  assert(override_route == NULL);
  ++preview_calls;
}
int main(void) {
  base = 0;
  runtime_enabled = 1;
  native_symbols.values[DD_ACTOR_SPRITE_FIELD] = 0x100;
  colour_count = mock_colour_count;
  colour_path = mock_colour_path;
  original_colour = mock_original_colour;
  original_preview = mock_original_preview;

  unsigned char monster[0xc00] = {0}, prop[0xc00] = {0};
  void *monster_vt[8] = {0}, *prop_vt[8] = {0};
  monster_vt[DD_CLASS_VTABLE_OFFSET / sizeof(void *)] =
      (void *)get_monster_class;
  prop_vt[DD_CLASS_VTABLE_OFFSET / sizeof(void *)] = (void *)get_prop_class;
  void *mvt = monster_vt, *pvt = prop_vt;
  memcpy(monster, &mvt, sizeof(mvt));
  memcpy(prop, &pvt, sizeof(pvt));
  void *fake_sprite = (void *)0x5555;
  memcpy(monster + 0x100, &fake_sprite, sizeof(fake_sprite));
  memcpy(prop + 0x100, &fake_sprite, sizeof(fake_sprite));

  change_colour(monster, 0);
  change_colour(prop, 0);
  change_preview((void *)0x1, monster);
  change_preview((void *)0x1, prop);

  assert(colour_calls == 2 && preview_calls == 2);
  assert(actor_sprite_count == 0 && preview_slot_count == 0);
  assert(!actor_sprite_slot(monster, 0) && !actor_sprite_slot(prop, 0));

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(root, "non_hero", code)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_actor_sprite_limit_refuses_new_pending_and_preserves_live_fallback(self):
        with tempfile.TemporaryDirectory(prefix="dd-actor-limit-") as directory:
            root = Path(directory)
            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char hero_klass[0x200];
static void *storage_ptr;
static unsigned colour_calls;

static void *get_hero_class(void *a) {
  (void)a;
  return hero_klass;
}
static unsigned mock_colour_count(void *k) {
  (void)k;
  return 4;
}
static const char *mock_colour_path(void *k, unsigned i) {
  (void)k;
  static const char *paths[4] = {"heroes/alpha/alpha_A/",
                                 "heroes/alpha/alpha_B/",
                                 "heroes/alpha/alpha_C/",
                                 "heroes/alpha/alpha_D/"};
  return i < 4 ? paths[i] : NULL;
}
static void *mock_native_new(const Handles *h, int flag) {
  (void)h;
  (void)flag;
  return (void *)0xfeed;
}
static void mock_original_colour(void *a, int c) {
  memcpy((char *)a + DD_ACTOR_COLOUR_OFFSET, &c, sizeof(c));
  ++colour_calls;
}
static void init_actor(unsigned char buf[0xc00], void *vt_ptr, void *sprite) {
  memset(buf, 0, 0xc00);
  memcpy(buf, &vt_ptr, sizeof(vt_ptr));
  memcpy(buf + 0x100, &sprite, sizeof(sprite));
}
int main(void) {
  base = 0;
  runtime_enabled = 1;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_ACTOR_SPRITE_FIELD] = 0x100;
  colour_count = mock_colour_count;
  colour_path = mock_colour_path;
  native_new = mock_native_new;
  original_colour = mock_original_colour;

  void *vt[8] = {0};
  vt[DD_CLASS_VTABLE_OFFSET / sizeof(void *)] = (void *)get_hero_class;

  /* 1. Create a live constructor-fallback hero actor (routed=0, fallback_initialized=1). */
  unsigned char fallback_actor[0xc00], unknown_a[0xc00], unknown_b[0xc00];
  init_actor(fallback_actor, vt, NULL);
  const Route *route = NULL;
  Handle orig_h = {0, 1, NULL};
  Handles orig = {&orig_h, &orig_h + 1, &orig_h + 1};
  void *fb_sprite = construct_actor_sprite(&orig, 7, fallback_actor, &route);
  assert(fb_sprite == (void *)0xfeed && route == NULL);
  memcpy(fallback_actor + 0x100, &fb_sprite, sizeof(fb_sprite));
  apply_native_colour(fallback_actor, 0);

  ActorSprite *fb_entry = actor_sprite_slot(fallback_actor, 0);
  assert(fb_entry && actor_sprite_count == 1);
  assert(native_actor_sprite(fallback_actor) == 1);
  assert(fb_entry->fallback_initialized == 1 && !fb_entry->routed &&
         !fb_entry->pending);
  assert(retry_native_actor(fallback_actor, 1) == 1);

  /* 2. Fill actor_sprites up to DD_ACTOR_SPRITE_LIMIT. */
  for (size_t i = 1; i < DD_ACTOR_SPRITE_LIMIT; ++i) {
    void *synthetic = (void *)(uintptr_t)(0x100000 + i * 16);
    ActorSprite *e = actor_sprite_slot(synthetic, 1);
    assert(e != NULL);
  }
  assert(actor_sprite_count == DD_ACTOR_SPRITE_LIMIT);

  /* 3. New unknown actors are refused pending adoption without eviction. */
  init_actor(unknown_a, vt, (void *)0xaaaa);
  init_actor(unknown_b, vt, (void *)0xbbbb);
  assert(late_actor_sprite(unknown_a) == 0);
  assert(actor_sprite_count == DD_ACTOR_SPRITE_LIMIT);
  assert(actor_sprite_slot(unknown_a, 0) == NULL);

  unsigned before_colour = colour_calls;
  change_colour(unknown_b, 0);
  assert(colour_calls == before_colour + 1);
  assert(actor_sprite_count == DD_ACTOR_SPRITE_LIMIT);
  assert(actor_sprite_slot(unknown_b, 0) == NULL);

  /* 4. Live fallback actor was NOT evicted and remains fully functional. */
  assert(actor_sprite_slot(fallback_actor, 0) == fb_entry);
  assert(fb_entry->fallback_initialized == 1 && !fb_entry->routed);
  assert(native_actor_sprite(fallback_actor) == 1);
  assert(retry_native_actor(fallback_actor, 2) == 1);
  /* Address reuse of an existing tracked actor still succeeds at limit. */
  assert(actor_sprite_slot(fallback_actor, 1) == fb_entry);
  assert(actor_sprite_count == DD_ACTOR_SPRITE_LIMIT);

  /* 5. After clear_routes, count resets and new pending adoption works again. */
  clear_routes();
  assert(actor_sprite_count == 0);
  assert(late_actor_sprite(unknown_a) == 1);
  assert(actor_sprite_count == 1 && actor_sprite_slot(unknown_a, 0)->pending);

  clear_routes();
  return 0;
}
"""
            )
            result = self.compile_and_run(root, "actor_limit", code)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(result.stderr.count("DD_RIG_ACTOR_ADOPT_REFUSED"), 1, result.stderr)
            self.assertIn("reason=limit", result.stderr)

    def test_multithreaded_stress_actor_preview_route_and_catalog_tables(self):
        with tempfile.TemporaryDirectory(prefix="dd-mt-stress-") as directory:
            root = Path(directory)
            # Detect whether clang ThreadSanitizer works in this environment.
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
                timeout=COMPILE_TIMEOUT,
            )
            tsan_ok = (
                probe_compile.returncode == 0
                and subprocess.run(
                    [str(probe_bin)],
                    capture_output=True,
                    text=True,
                    timeout=RUN_TIMEOUT,
                ).returncode
                == 0
            )
            sanitizer = "-fsanitize=thread" if tsan_ok else "-fsanitize=address,undefined"

            (root / "heroes/alpha").mkdir(parents=True, exist_ok=True)
            for i in range(4):
                origin = f"mods/mod_{i}/"
                self.write_rig(
                    root, f"{origin}heroes/alpha/anim", action="idle", pages=("idle.png",)
                )
                self.write_file(root, f"{origin}heroes/alpha/alpha_A/anim/idle.png")

            code = (
                '#define DD_RIG_RUNTIME_TEST\n#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n#include <stdatomic.h>\n'
                + r"""
static unsigned char fake_storage[0x40];
static void *storage_ptr = fake_storage;
static void *manager_ptr = (void *)0x20;
static atomic_int start_flag;
static unsigned char actor_pool[64][0x140];
static void *preview_pool[64];
static SkinCatalog cat_a = {.signature = 101};
static SkinCatalog cat_b = {.signature = 202};

static unsigned mock_colour_count(void *k) {
  (void)k;
  return 1;
}
static const char *mock_colour_path(void *k, unsigned i) {
  (void)k;
  return i == 0 ? "heroes/alpha/alpha_A/" : NULL;
}
static void mock_match_device(NativeFileMatch *files, void *dev,
                              const char *dir, const char *pat, int d, int o,
                              int f) {
  (void)dev;
  (void)dir;
  (void)pat;
  (void)d;
  (void)o;
  (void)f;
  *files = (NativeFileMatch){0};
  assert(append_file_name(files, "alpha_A"));
}
static void mock_destroy_match(NativeFileMatch *files) {
  free(files->begin);
  *files = (NativeFileMatch){0};
}
static unsigned mock_alt_count(void *dev) {
  (void)dev;
  return 0;
}
static const void *mock_alt_root(void *dev, unsigned i) {
  (void)dev;
  (void)i;
  return NULL;
}
static bool resolve_passthrough(void *s, int mount, const char *req, char *out,
                                unsigned cap) {
  (void)s;
  (void)mount;
  assert(req[0] == '>');
  return dd_copy(out, cap, req + 1);
}
static void wait_start(void) {
  while (!atomic_load_explicit(&start_flag, memory_order_acquire)) {
  }
}
static void *catalog_worker(void *arg) {
  size_t tid = (size_t)(uintptr_t)arg;
  wait_start();
  for (size_t iter = 0; iter < 80; ++iter) {
    void *klass = (void *)(uintptr_t)(0x4000 + ((iter + tid) % 8) * 16);
    SkinCatalog *cat = source_catalog(klass);
    assert(cat && cat->count == 1);
  }
  return NULL;
}
static void *actor_worker(void *arg) {
  size_t tid = (size_t)(uintptr_t)arg;
  wait_start();
  for (size_t iter = 0; iter < 400; ++iter) {
    size_t idx = (iter + tid * 7) % 64;
    void *actor = actor_pool[idx];
    void *sprite = (void *)(uintptr_t)(0x1000 + idx);
    assert(actor_sprite_slot(actor, 1) != NULL);
    (void)native_actor_sprite(actor);
    (void)late_actor_sprite(actor);
    if ((iter & 1) == 0)
      remember_actor_sprite(actor, sprite);
  }
  return NULL;
}
static void *preview_worker(void *arg) {
  size_t tid = (size_t)(uintptr_t)arg;
  wait_start();
  for (size_t iter = 0; iter < 400; ++iter) {
    size_t idx = (iter + tid * 5) % 64;
    void **slot = &preview_pool[idx];
    void *sprite = (void *)(uintptr_t)(0x2000 + idx);
    assert(preview_slot(slot, 1) != NULL);
    assert(remember_custom_preview(slot, sprite));
    /* Also collide with actor_pool addresses as preview slots. */
    void **colliding = (void **)actor_pool[idx];
    assert(remember_custom_preview(colliding, sprite));
  }
  return NULL;
}
static void *runtime_route_worker(void *arg) {
  size_t tid = (size_t)(uintptr_t)arg;
  static const char *origins[4] = {"mods/mod_0/", "mods/mod_1/", "mods/mod_2/",
                                   "mods/mod_3/"};
  wait_start();
  for (size_t iter = 0; iter < 80; ++iter) {
    const char *origin = origins[(iter + tid) % 4];
    const SkinCatalog *cat = ((iter + tid) & 1) ? &cat_a : &cat_b;
    const Route *r = runtime_route("heroes/alpha/alpha_A", origin, cat);
    assert(r && r->plan && r->plan->count == 1);
  }
  return NULL;
}
static void *append_route_worker(void *arg) {
  size_t tid = (size_t)(uintptr_t)arg;
  Route scope = {0};
  assert(dd_copy(scope.hero, sizeof(scope.hero), "heroes/beta"));
  wait_start();
  for (size_t iter = 0; iter < 120; ++iter) {
    Route value = {0};
    snprintf(value.skin, sizeof(value.skin), "heroes/beta/beta_%zu_%zu", tid,
             iter);
    assert(dd_copy(value.hero, sizeof(value.hero), "heroes/beta"));
    assert(dd_copy(value.group, sizeof(value.group), "stress"));
    snprintf(value.prefix, sizeof(value.prefix), "p%zu_%zu.", tid, iter);
    assert(append_route(&value) != NULL);
    (void)route_for_name("p0_0.idle.skel", &scope);
  }
  return NULL;
}
int main(void) {
  base = 0;
  runtime_enabled = 1;
  dd_config.cache_initial_capacity = 4;
  native_symbols.values[DD_STORAGE] = (uintptr_t)&storage_ptr;
  native_symbols.values[DD_RESOURCE] = (uintptr_t)&manager_ptr;
  native_symbols.values[DD_ACTOR_SPRITE_FIELD] = 0x100;
  void *dev = (void *)0x55;
  memcpy(fake_storage + DD_STORAGE_DATA_DEVICE_OFFSET, &dev, sizeof(dev));
  colour_count = mock_colour_count;
  colour_path = mock_colour_path;
  match_device = mock_match_device;
  destroy_match = mock_destroy_match;
  alternate_count = mock_alt_count;
  alternate_root = mock_alt_root;
  full_path = resolve_passthrough;

  for (size_t i = 0; i < 64; ++i) {
    void *sprite = (void *)(uintptr_t)(0x1000 + i);
    memcpy(actor_pool[i] + 0x100, &sprite, sizeof(sprite));
  }

  pthread_t threads[10];
  assert(!pthread_create(&threads[0], NULL, actor_worker, (void *)0));
  assert(!pthread_create(&threads[1], NULL, actor_worker, (void *)1));
  assert(!pthread_create(&threads[2], NULL, preview_worker, (void *)2));
  assert(!pthread_create(&threads[3], NULL, preview_worker, (void *)3));
  assert(!pthread_create(&threads[4], NULL, runtime_route_worker, (void *)4));
  assert(!pthread_create(&threads[5], NULL, runtime_route_worker, (void *)5));
  assert(!pthread_create(&threads[6], NULL, append_route_worker, (void *)6));
  assert(!pthread_create(&threads[7], NULL, append_route_worker, (void *)7));
  assert(!pthread_create(&threads[8], NULL, catalog_worker, (void *)8));
  assert(!pthread_create(&threads[9], NULL, catalog_worker, (void *)9));

  atomic_store_explicit(&start_flag, 1, memory_order_release);
  for (size_t i = 0; i < 10; ++i)
    assert(!pthread_join(threads[i], NULL));

  assert(actor_sprite_count == 64);
  assert(preview_slot_count == 128);
  assert(route_count >= 244);
  assert(catalog_count == 8);

  clear_routes();
  clear_catalogs();
  return 0;
}
"""
            )
            result = self.compile_and_run(
                root,
                "mt_stress",
                code,
                extra_flags=("-pthread",),
                sanitizer=sanitizer,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn("ThreadSanitizer", result.stderr)
            self.assertNotIn("AddressSanitizer", result.stderr)


if __name__ == "__main__":
    unittest.main()
