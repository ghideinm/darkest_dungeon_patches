"""Code-only Windows instruction checks and DLL loading regressions."""

import hashlib
import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from address_fixtures import make_fixture, write_pe

from darkest_dungeon_patches import windows_port, windows_proxy
from darkest_dungeon_patches.paths import (
    COMMON_NATIVE,
    WINDOWS_NATIVE,
)


class ProxyPayloadTest(unittest.TestCase):
    def test_local_payload_integrity_and_rejected_tampering(self):
        with tempfile.TemporaryDirectory(prefix="dd-proxy-bytes-") as directory:
            root = Path(directory)
            data = b"own redistributable proxy fixture"
            source = root / "proxy.dll"
            source.write_bytes(data)
            with patch.object(windows_proxy, "PROXY_SHA256", hashlib.sha256(data).hexdigest()):
                target = windows_proxy.acquire(root / "winmm.dll", source)
                self.assertEqual(target.read_bytes(), data)
                source.write_bytes(data + b"changed")
                with self.assertRaisesRegex(ValueError, "checksum"):
                    windows_proxy.acquire(root / "bad.dll", source)
            self.assertFalse((root / "bad.dll").exists())

    def test_download_rejects_untrusted_archive_before_extraction(self):
        import io

        with (
            tempfile.TemporaryDirectory(prefix="dd-proxy-download-") as directory,
            patch.dict(os.environ, {}, clear=True),
            patch("urllib.request.urlopen", return_value=io.BytesIO(b"own wrong archive")),
            self.assertRaisesRegex(ValueError, "archive checksum"),
        ):
            windows_proxy.acquire(Path(directory) / "winmm.dll")


class WindowsProfileTest(unittest.TestCase):
    def test_offline_check_accepts_moved_code_and_data(self):
        with tempfile.TemporaryDirectory(prefix="dd-pe-profile-unit-") as directory:
            root = Path(directory)
            for code, data in ((0x200000, 0x300000), (0x650000, 0x840000)):
                fixture = make_fixture(root, "windows", code, data)
                path = root / "fixture.exe"
                write_pe(path, fixture)
                with patch.object(windows_port, "signatures", return_value=fixture.features):
                    result = windows_port.validate(path)
                    self.assertTrue(result["compatible"], result["compatibility_issues"])
                    self.assertEqual(result["resolved_symbols"], fixture.symbols)
                    fixture.code[fixture.symbols["RESOURCE_0"] - code] ^= 1
                    write_pe(path, fixture)
                    result = windows_port.validate(path)
                    self.assertFalse(result["compatible"])
                raw = bytearray(path.read_bytes())
                struct.pack_into("<H", raw, 132, 0x14C)
                path.write_bytes(raw)
                with self.assertRaisesRegex(ValueError, "architecture"):
                    windows_port.validate(path)


class WindowsDllRuntimeTest(unittest.TestCase):
    def test_delayed_resource_growth_preserves_native_ownership_and_read_bounds(self):
        compiler, runner = (os.getenv(n) for n in ("DD_WINDOWS_CC", "DD_WINDOWS_RUNNER"))
        if not compiler or not runner:
            self.skipTest("Set DD_WINDOWS_CC and DD_WINDOWS_RUNNER for native fixtures")
        with tempfile.TemporaryDirectory(prefix="dd-delayed-buffer-") as directory:
            binary = Path(directory) / "buffer.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(WINDOWS_NATIVE),
                    str(Path(__file__).with_name("windows_buffer_fixture.c")),
                    "-lm",
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            result = subprocess.run(
                [runner, str(binary)], capture_output=True, text=True, timeout=60
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("OWN_DELAYED_BUFFER_GROWTH_OK", result.stdout)

    def test_actor_failure_falls_back_and_native_vectors_exceed_old_limits(self):
        compiler, runner = (os.getenv(n) for n in ("DD_WINDOWS_CC", "DD_WINDOWS_RUNNER"))
        if not compiler or not runner:
            self.skipTest("Set DD_WINDOWS_CC and DD_WINDOWS_RUNNER for native fixtures")
        with tempfile.TemporaryDirectory(prefix="dd-windows-actor-") as directory:
            root = Path(directory)
            source = root / "actor.c"
            source.write_text(
                '#include "'
                + (COMMON_NATIVE / "skin_rig_patch.c").as_posix()
                + '"\n#include <assert.h>\n'
                + r"""
static unsigned char klass[0x700];
static const Handles *expected_original;
static unsigned released, fallback_calls;
static void *get_class(void *actor) {(void)actor;return klass;}
static void *fallback(const Handles *handles,int flag) {
  if(!flag) return NULL; /* Simulate a failed routed sprite constructor. */
  assert(handles == expected_original && flag == 7);
  ++fallback_calls;return (void*)0x1234;
}
static void load(Handle *out,const char *key,int defaults,const void *callback) {
  (void)key;(void)defaults;(void)callback;*out=(Handle){0,1,NULL};
}
static void release_handle(Handle *handle) {assert(handle->index==0);++released;}
static const char *registered_name(void *manager,const Handle *handle) {
  (void)manager;(void)handle;return ">heroes/alpha/anim/alpha.skel";
}
static int loaded;
static void *get(void *manager,const Handle *handle) {
  (void)manager;(void)handle;return loaded ? (void*)1 : NULL;
}
int main(void) {
  void *table[8]={0};table[6]=(void*)get_class;
  unsigned char actor[0xc00]={0};
  void *table_address=table;
  memcpy(actor,&table_address,sizeof(table_address));
  char (*palettes)[512]=calloc(600,sizeof(*palettes));assert(palettes);
  void *end=palettes+600;
  memcpy(klass+0x5e0,&palettes,sizeof(palettes));
  memcpy(klass+0x5e8,&end,sizeof(end));
  assert(windows_colour_count(klass)==600);
  SkinSource choices[4]={0};
  strcpy(choices[1].origin,"C:/GAME/DLC/official/");
  strcpy(choices[2].origin,"C:/Game/mods/dlc_theme/");
  strcpy(choices[3].origin,"mods/other/");
  SkinCatalog catalog={.count=4,.entries=choices};
  assert(palette_path_equal("heroes/alpha/alpha_A/anim/idle.png",
                            "HEROES\\Alpha\\alpha_a\\Anim/IDLE.PNG"));
  assert(!palette_path_equal("heroes/alpha/alpha_A/", "heroes/alpha/alpha_B/"));
  assert(palette_path_equal(NULL, NULL) && !palette_path_equal(NULL, "a"));
  assert(palette_official_source(choices[1].origin,"c:/game"));
  assert(!palette_official_source(choices[2].origin,"c:/game"));
  assert(visible_catalog_colour(&catalog,0,3,"c:/game")==2);
  assert(visible_catalog_colour(&catalog,1,2,"c:/game")==3);
  assert(visible_catalog_colour(&catalog,2,3,"c:/game")==2);
  unsigned char device[0x20]={0};
  void *roots=calloc(4200,0x210);assert(roots);end=(char*)roots+4200*0x210;
  memcpy(device+8,&roots,sizeof(roots));memcpy(device+16,&end,sizeof(end));
  assert(windows_alternate_count(device)==4200);
  end=(char*)roots+1;memcpy(device+16,&end,sizeof(end));
  assert(windows_alternate_count(device)==UINT_MAX);
  free(roots);
  end=palettes+1;memcpy(klass+0x5e8,&end,sizeof(end));
  strcpy(palettes[0],"heroes/alpha/alpha_A/");
  colour_count=windows_colour_count;colour_path=windows_colour_path;
  native_new=fallback;
  Handle handle={42,9,NULL};Handles original={&handle,&handle+1,&handle+1};
  expected_original=&original;
  assert(new_actor_sprite(&original,7,actor)==(void*)0x1234);
  assert(fallback_calls==1);
  RigPlan *plan=calloc(1,sizeof(*plan));assert(plan);
  assert(add_rig_key(plan,">heroes/alpha/anim/alpha.skel"));
  Route route={.plan=plan};
  strcpy(route.skin,"heroes/alpha/alpha_A");
  strcpy(route.hero,"heroes/alpha");
  assert(append_route(&route));
  void *manager=(void*)1;base=(uintptr_t)&manager;
  native_symbols.values[DD_RESOURCE]=0;
  load_spine=load;release_spine=release_handle;
  resource_name=registered_name;get_resource=get;
  assert(new_actor_sprite(&original,7,actor)==(void*)0x1234);
  assert(fallback_calls==2 && released==1);
  loaded=1;
  assert(new_actor_sprite(&original,7,actor)==(void*)0x1234);
  assert(fallback_calls==3 && released==2);
  clear_routes();free(palettes);
  puts("OWN_ACTOR_FALLBACK_OK");return 0;
}
"""
            )
            binary = root / "actor.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c11",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(WINDOWS_NATIVE),
                    str(source),
                    "-lm",
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            result = subprocess.run(
                [runner, str(binary)],
                cwd=root,
                env=dict(os.environ, WINEDEBUG="-all", WINEDLLOVERRIDES="winemenubuilder.exe=d"),
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("OWN_ACTOR_FALLBACK_OK", result.stdout)

    def test_dll_and_winmm_loading_and_unmodified_fallback_on_own_executable(self):
        compiler, runner, proxy = (
            os.getenv(n) for n in ("DD_WINDOWS_CC", "DD_WINDOWS_RUNNER", "DD_WINDOWS_PROXY")
        )
        if not compiler or not runner:
            self.skipTest("Set DD_WINDOWS_CC and DD_WINDOWS_RUNNER for native fixtures")
        with tempfile.TemporaryDirectory(prefix="dd-native-dll-") as directory:
            root = Path(directory)
            fixture = make_fixture(root, "windows", 0x650000, 0x840000)
            # A wildcard allows the instruction guard to be tested independently of scanning.
            text = fixture.header.read_text()
            text = text.replace('"resource_0", "b9 00 00 00 01 ', '"resource_0", "b9 ?? ?? ?? ?? ')
            fixture.header.write_text(text)
            common = [
                compiler,
                "-std=c11",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(WINDOWS_NATIVE),
                '-DDD_ADDRESS_TEST_PROFILE="' + str(fixture.header) + '"',
            ]
            child = root / "child.c"
            child.write_text(r"""#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static HMODULE loaded_plugin;
static unsigned swaps;
__declspec(dllexport) void SDL_GL_SwapWindow(void *window) {(void)window;++swaps;}
__declspec(dllexport) void SDL_GL_GetDrawableSize(void *window,int *w,int *h) {(void)window;*w=3840;*h=2160;}
__declspec(dllexport) void *SDL_GL_GetCurrentContext(void) {return NULL;}
__declspec(dllexport) void *SDL_GL_GetProcAddress(const char *name) {(void)name;return NULL;}
static DWORD WINAPI load_plugin(void *path) {
 Sleep(1500);
 loaded_plugin=LoadLibraryW(path);return loaded_plugin ? 0 : 1;
}
static DWORD WINAPI worker(void *unused) {(void)unused;return timeGetTime() ? 0 : 1;}
int wmain(void) {
 void *(*volatile allocate)(size_t)=malloc;
 void *memory=allocate(1);if(!memory)return 20;free(memory);
 wchar_t path[4096];
 HMODULE plugin;
 if(GetEnvironmentVariableW(L"DD_FIXTURE_DLL_PATH",path,4096)) {
   HANDLE loader=CreateThread(NULL,0,load_plugin,path,0,NULL);
   if(!loader)return 19;
   WaitForSingleObject(loader,INFINITE);CloseHandle(loader);
   plugin=loaded_plugin;
 } else plugin=GetModuleHandleW(L"dd_engine_patch.dll");
 if(!plugin)return 10;
 volatile LONG *ready=(void*)GetProcAddress(plugin,"dd_windows_ready");
 const unsigned char *image=(const void*)GetModuleHandleW(NULL);
 int original=GetEnvironmentVariableW(L"DD_EXPECT_ORIGINAL",NULL,0)!=0;
 if(!ready || *ready!=(original?0:1))return 11;
 void (*swap_hook)(void*)=*(void (**)(void*))(image+DD_SWAP_RVA);
 int no_render=GetEnvironmentVariableW(L"DD_EXPECT_NO_RENDER",NULL,0)!=0;
 int unsupported=GetEnvironmentVariableW(L"DD_EXPECT_UNSUPPORTED_SWAP",NULL,0)!=0;
 if(unsupported) {
   if((uintptr_t)swap_hook!=(uintptr_t)SDL_GL_SwapWindow+1)return 25;
 } else {
   if((swap_hook==SDL_GL_SwapWindow)!=(original||no_render))return 23;
   swap_hook(NULL);if(swaps!=1)return 24;
 }
 uint32_t expected=original?DD_EXPECT_CAP:
   GetEnvironmentVariableW(L"DD_EXPECT_CONFIGURED",NULL,0)?0x4000000:0x2000000;
 uint32_t cap;memcpy(&cap,image+DD_RESOURCE_RVA,4);if(cap!=expected)return 12;
 if(image[DD_RESOURCE_RVA_1]!=(original?0xc7:0xe9))return 21;
 if(image[DD_RESOURCE_RVA_2]!=(original?0xc7:0x8b))return 22;
 if(image[DD_COLOUR_RVA]!=(original?0x48:0xe9))return 13;
 if(image[DD_RENDER_RVA]!=((original||no_render)?0xbf:0x90))return 14;
 if(image[DD_PALETTE_RVA]!=(original?0x48:0xe9))return 18;
 MEMORY_BASIC_INFORMATION info;
 if(!VirtualQuery(image+DD_RESOURCE_RVA,&info,sizeof(info)) || info.Protect!=PAGE_EXECUTE_READ)return 15;
 void (*init)(void)=(void*)GetProcAddress(plugin,"InitializeASI");init();
 if(*ready!=(original?0:1))return 16;
 HANDLE thread=CreateThread(NULL,65536,worker,NULL,STACK_SIZE_PARAM_IS_A_RESERVATION,NULL);
 if(!thread)return 17;
 WaitForSingleObject(thread,INFINITE);CloseHandle(thread);
 puts("OWN_DLL_FIXTURE_OK");return 0;
}
""")
            definitions = [
                f"-DDD_RESOURCE_RVA={fixture.symbols['RESOURCE_0'] + 1}",
                f"-DDD_RESOURCE_RVA_1={fixture.symbols['RESOURCE_1']}",
                f"-DDD_RESOURCE_RVA_2={fixture.symbols['RESOURCE_2']}",
                f"-DDD_COLOUR_RVA={fixture.symbols['HOOK_COLOUR']}",
                f"-DDD_RENDER_RVA={fixture.symbols['RENDER_0']}",
                f"-DDD_SWAP_RVA={fixture.symbols['RENDER_SWAP']}",
                f"-DDD_PALETTE_RVA={fixture.symbols['FULL_PATH']}",
            ]
            binary = root / "fixture.exe"
            subprocess.run(
                [
                    *common,
                    *definitions,
                    "-DDD_EXPECT_CAP=0x1000000",
                    "-municode",
                    str(child),
                    "-lwinmm",
                    "-Wl,--file-alignment,4096",
                    "-Wl,--disable-dynamicbase",
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            data = bytearray(binary.read_bytes())
            pe = struct.unpack_from("<I", data, 60)[0]
            count = struct.unpack_from("<H", data, pe + 6)[0]
            optional = struct.unpack_from("<H", data, pe + 20)[0]

            def file_offset(rva):
                for index in range(count):
                    at = pe + 24 + optional + index * 40
                    size, address, raw_size, position = struct.unpack_from("<IIII", data, at + 8)
                    if address <= rva < address + max(size, raw_size):
                        return position + rva - address
                raise AssertionError("Import RVA outside fixture sections")

            # Populate our synthetic swap import with this executable's own
            # exported SDL stand-in. No SDL/game installation is needed.
            exports = file_offset(struct.unpack_from("<I", data, pe + 136)[0])
            name_count = struct.unpack_from("<I", data, exports + 24)[0]
            functions, names, ordinals = struct.unpack_from("<III", data, exports + 28)
            for index in range(name_count):
                name = struct.unpack_from("<I", data, file_offset(names) + index * 4)[0]
                start = file_offset(name)
                if data[start : data.index(0, start)] == b"SDL_GL_SwapWindow":
                    ordinal = struct.unpack_from("<H", data, file_offset(ordinals) + index * 2)[0]
                    function = struct.unpack_from("<I", data, file_offset(functions) + ordinal * 4)[
                        0
                    ]
                    image_base = struct.unpack_from("<Q", data, pe + 48)[0]
                    struct.pack_into(
                        "<Q",
                        fixture.data,
                        fixture.symbols["RENDER_SWAP"] - fixture.data_address,
                        image_base + function,
                    )
                    break
            else:
                raise AssertionError("Missing own swap export")

            # Point the synthetic allocator feature at this own executable's
            # real UCRT import, so DLL and early WinMM loading use the same heap.
            descriptor = file_offset(struct.unpack_from("<I", data, pe + 144)[0])
            allocator = None
            while struct.unpack_from("<I", data, descriptor + 12)[0]:
                lookup, _, _, _, iat = struct.unpack_from("<IIIII", data, descriptor)
                index = 0
                while name := struct.unpack_from("<Q", data, file_offset(lookup) + index * 8)[0]:
                    if name < 1 << 63:
                        start = file_offset(name) + 2
                        if data[start : data.index(0, start)] == b"malloc":
                            allocator = iat + index * 8
                    index += 1
                descriptor += 20
            self.assertIsNotNone(allocator)
            marker = hashlib.blake2s(b"dd fixture RESOURCE_ALLOCATOR", digest_size=16).digest()
            at = fixture.code.index(marker) - 7
            struct.pack_into("<i", fixture.code, at + 3, allocator - fixture.code_address - at - 7)
            section = pe + 24 + optional + count * 40
            self.assertLessEqual(section + 80, struct.unpack_from("<I", data, pe + 84)[0])
            raw = (len(data) + 4095) & ~4095
            data.extend(b"\0" * (raw - len(data)))
            for i, (name, rva, payload, flags) in enumerate(
                [
                    (b".ddcode", fixture.code_address, fixture.code, 0x60000020),
                    (b".dddata", fixture.data_address, fixture.data, 0xC0000040),
                ]
            ):
                size = (len(payload) + 4095) & ~4095
                offset = len(data)
                data.extend(payload)
                data.extend(b"\0" * (size - len(payload)))
                struct.pack_into(
                    "<8sIIIIIIHHI",
                    data,
                    section + i * 40,
                    name,
                    size,
                    rva,
                    size,
                    offset,
                    0,
                    0,
                    0,
                    0,
                    flags,
                )
            struct.pack_into("<H", data, pe + 6, count + 2)
            struct.pack_into("<I", data, pe + 80, fixture.data_address + 4096)
            environment = dict(os.environ, WINEDEBUG="-all")
            for key in (
                "DD_PATCH_CONFIG",
                "DD_RIG_MAP",
                "DD_PATCH_LOG",
                "DD_LOADBUFFER_PATCH",
                "DD_NATIVE_RENDER",
                "DD_RIG_RUNTIME",
                "DD_EXPECT_ORIGINAL",
                "DD_EXPECT_CONFIGURED",
                "DD_FIXTURE_DLL_PATH",
                "DD_EXPECT_NO_RENDER",
                "DD_EXPECT_UNSUPPORTED_SWAP",
            ):
                environment.pop(key, None)
            modes = ["dll"]
            if proxy:
                windows_proxy.acquire(root / "winmm.dll", Path(proxy))
                (root / "winmm.ini").write_bytes(
                    (windows_port.PATCH_ROOT / "scripts/windows/winmm.ini").read_bytes()
                )
                modes.append("winmm")
            for mode in modes:
                module_dir = root / "mods/引擎补丁 with spaces" if mode == "dll" else root
                module_dir.mkdir(parents=True, exist_ok=True)
                library = module_dir / "dd_engine_patch.dll"
                mode_environment = dict(
                    environment,
                    WINEDLLOVERRIDES=("winmm=n,b;" if mode == "winmm" else "")
                    + "winemenubuilder.exe=d",
                )
                if mode == "dll":
                    mode_environment["DD_FIXTURE_DLL_PATH"] = str(library)
                for case in (
                    "matching",
                    "configured",
                    "signature",
                    "guard",
                    "rollback",
                    "rollback_fatal",
                    "render_disabled",
                    "swap_guard",
                ):
                    with self.subTest(mode=mode, case=case):
                        configuration = module_dir / "dd_engine_patch.ini"
                        log = module_dir / "dd_engine_patch.log"
                        configuration.unlink(missing_ok=True)
                        log.unlink(missing_ok=True)
                        if case == "configured":
                            configuration.write_text(
                                "[memory]\nresource_buffer_mib=64\ncache_initial_capacity=3\n"
                                "[logging]\nlog_to_file=1\n"
                            )
                        candidate = bytearray(data)
                        case_environment = dict(mode_environment)
                        if case == "render_disabled":
                            case_environment.update(DD_NATIVE_RENDER="0", DD_EXPECT_NO_RENDER="1")
                        if case == "swap_guard":
                            position = raw + ((len(fixture.code) + 4095) & ~4095)
                            position += fixture.symbols["RENDER_SWAP"] - fixture.data_address
                            value = struct.unpack_from("<Q", candidate, position)[0]
                            struct.pack_into("<Q", candidate, position, value + 1)
                            case_environment["DD_EXPECT_UNSUPPORTED_SWAP"] = "1"
                        fixture.header.write_text(text)
                        if case == "signature":
                            candidate[
                                raw + fixture.symbols["RESOURCE_0"] - fixture.code_address + 5
                            ] ^= 1
                        elif case == "guard":
                            # Keep the original value; change another guarded instruction with a wildcard.
                            fixture.header.write_text(
                                text.replace(
                                    '"resource_0", "b9 ?? ?? ?? ?? ',
                                    '"resource_0", "?? ?? ?? ?? ?? ',
                                )
                            )
                            candidate[
                                raw + fixture.symbols["RESOURCE_0"] - fixture.code_address
                            ] = 0xB8
                        source = COMMON_NATIVE / "skin_rig_patch.c"
                        if case == "rollback":
                            fixture.header.write_text(text)
                            source = root / "fault.c"
                            source.write_text(
                                """#include <windows.h>
#include <stdint.h>
#include <string.h>
static BOOL fault_protect(void *address,SIZE_T length,DWORD protect,DWORD *previous) {
 static int failed;
 unsigned char *base=(void*)GetModuleHandleW(NULL);
 uint32_t value;memcpy(&value,base+"""
                                + str(fixture.symbols["RESOURCE_0"] + 1)
                                + ''',4);
 if(!failed && protect==PAGE_EXECUTE_READ && value==0x2000000){failed=1;SetLastError(ERROR_ACCESS_DENIED);return FALSE;}
 return VirtualProtect(address,length,protect,previous);
}
#define VirtualProtect fault_protect
#include "'''
                                + str(COMMON_NATIVE / "skin_rig_patch.c")
                                + '"\n'
                            )
                        elif case == "rollback_fatal":
                            page0 = fixture.symbols["RESOURCE_0"] & ~4095
                            page1 = fixture.symbols["HOOK_PREVIEW"] & ~4095
                            self.assertNotEqual(page0, page1)
                            source = root / "fault_fatal.c"
                            source.write_text(
                                f"""#include <windows.h>
#include <stdint.h>
#include <string.h>
static int fault_phase;
static int page0_restore_failed;
static int page0_rollback_rwx_failed;
static int page1_rollback_rwx_ok;
static int page1_restored_ok;
static int resumed_before_terminate;
static BOOL fault_protect(void *address, SIZE_T length, DWORD protect, DWORD *previous) {{
  unsigned char *image = (void *)GetModuleHandleW(NULL);
  void *page0 = image + {page0};
  void *page1 = image + {page1};
  uint32_t value;
  memcpy(&value, image + {fixture.symbols["RESOURCE_0"] + 1}, 4);
  if (address == page0 && value == 0x2000000U) {{
    if (!fault_phase && protect == PAGE_EXECUTE_READ) {{
      fault_phase = 1;
      page0_restore_failed = 1;
      SetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
    }}
    if (fault_phase) {{
      if (protect == PAGE_EXECUTE_READWRITE)
        page0_rollback_rwx_failed = 1;
      SetLastError(ERROR_ACCESS_DENIED);
      return FALSE;
    }}
  }}
  BOOL ok = VirtualProtect(address, length, protect, previous);
  if (fault_phase && address == page1 && ok) {{
    if (protect == PAGE_EXECUTE_READWRITE)
      page1_rollback_rwx_ok = 1;
    else if (protect == PAGE_EXECUTE_READ && page1_rollback_rwx_ok)
      page1_restored_ok = 1;
  }}
  return ok;
}}
static DWORD fault_resume(HANDLE thread) {{
  resumed_before_terminate = 1;
  return ResumeThread(thread);
}}
static BOOL fault_terminate(HANDLE process, UINT code) {{
  unsigned char *image = (void *)GetModuleHandleW(NULL);
  uint32_t page0_cap;
  memcpy(&page0_cap, image + {fixture.symbols["RESOURCE_0"] + 1}, 4);
  int page1_before_ok =
      image[{fixture.symbols["HOOK_PREVIEW"]}] == 0x40 &&
      image[{fixture.symbols["HOOK_TEXTURE"]}] == 0x48 &&
      image[{fixture.symbols["FULL_PATH"]}] == 0x48;
  MEMORY_BASIC_INFORMATION info;
  int page1_rx = VirtualQuery(image + {fixture.symbols["HOOK_PREVIEW"]}, &info, sizeof(info)) &&
                 info.Protect == PAGE_EXECUTE_READ;
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD written;
  if (process == GetCurrentProcess() && code == 125 &&
      page0_restore_failed && page0_rollback_rwx_failed &&
      page1_rollback_rwx_ok && page1_restored_ok &&
      page0_cap == 0x2000000U && page1_before_ok && page1_rx &&
      !resumed_before_terminate) {{
    static const char ok[] = "OWN_ROLLBACK_FATAL_OK\\n";
    if (out && out != INVALID_HANDLE_VALUE)
      (void)WriteFile(out, ok, (DWORD)(sizeof(ok) - 1), &written, NULL);
  }} else if (out && out != INVALID_HANDLE_VALUE) {{
    char bad[] = "OWN_ROLLBACK_FATAL_BAD 0000000000\\n";
    bad[23] = process == GetCurrentProcess() ? '1' : '0';
    bad[24] = code == 125 ? '1' : '0';
    bad[25] = page0_restore_failed ? '1' : '0';
    bad[26] = page0_rollback_rwx_failed ? '1' : '0';
    bad[27] = page1_rollback_rwx_ok ? '1' : '0';
    bad[28] = page1_restored_ok ? '1' : '0';
    bad[29] = page0_cap == 0x2000000U ? '1' : '0';
    bad[30] = page1_before_ok ? '1' : '0';
    bad[31] = page1_rx ? '1' : '0';
    bad[32] = !resumed_before_terminate ? '1' : '0';
    (void)WriteFile(out, bad, (DWORD)(sizeof(bad) - 1), &written, NULL);
  }}
  return TerminateProcess(process, code);
}}
#define VirtualProtect fault_protect
#define ResumeThread fault_resume
#define TerminateProcess fault_terminate
#include "{(COMMON_NATIVE / "skin_rig_patch.c").as_posix()}"
"""
                            )
                        subprocess.run(
                            [*common, "-shared", str(source), "-lm", "-o", str(library)], check=True
                        )
                        binary.write_bytes(candidate)
                        result = subprocess.run(
                            [runner, str(binary)],
                            cwd=root,
                            env=(
                                dict(case_environment, DD_EXPECT_CONFIGURED="1")
                                if case == "configured"
                                else case_environment
                                if case in ("matching", "render_disabled")
                                else dict(case_environment, DD_EXPECT_ORIGINAL="1")
                            ),
                            capture_output=True,
                            text=True,
                            timeout=60,
                        )
                        if case == "rollback_fatal":
                            self.assertEqual(result.returncode, 125, result.stdout + result.stderr)
                            self.assertIn(
                                "OWN_ROLLBACK_FATAL_OK",
                                result.stdout,
                                result.stdout + result.stderr,
                            )
                            self.assertNotIn("OWN_DLL_FIXTURE_OK", result.stdout)
                            self.assertFalse(list(module_dir.glob("*.log")))
                            continue
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                        self.assertIn("OWN_DLL_FIXTURE_OK", result.stdout)
                        if case == "configured":
                            self.assertIn(
                                "buffer_mib=64 cache_initial=3 log_to_file=1", log.read_text()
                            )
                            self.assertIn("DD_PATCH_APPLIED", log.read_text())
                        else:
                            self.assertFalse(list(module_dir.glob("*.log")))


if __name__ == "__main__":
    unittest.main()
