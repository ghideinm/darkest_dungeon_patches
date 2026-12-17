# Darkest Dungeon Patches

[![CI](https://github.com/ghideinm/darkest_dungeon_patches/actions/workflows/ci.yml/badge.svg)](https://github.com/ghideinm/darkest_dungeon_patches/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/ghideinm/darkest_dungeon_patches?display_name=tag)](https://github.com/ghideinm/darkest_dungeon_patches/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Linux_x64_%7C_Windows_x64-informational.svg)](#玩家安装指南)
[![Bilibili](https://img.shields.io/badge/Bilibili-%E4%B8%AA%E4%BA%BA%E4%B8%BB%E9%A1%B5-FB7299?logo=bilibili&logoColor=white)](https://space.bilibili.com/398692528)

**简体中文** | [English](README.en.md)

《暗黑地牢（Darkest Dungeon）》Steam 原生 **Linux x86-64** 与 **Windows x64** 纯 C11 引擎补丁——提供**可配置资源读取缓冲（默认 32 MiB）**、**原生分辨率画布**与**按皮肤实际 Mod 来源动态路由骨架/头像**。不修改游戏磁盘程序，不按游戏版本号或 EXE 哈希锁死，运行时校验唯一指令特征，配置一次后直接从 Steam 启动即可。

> **说明**：本补丁只包含引擎级补丁，不包含任何皮肤资源；所需角色或皮肤 Mod 请自行订阅安装并启用。
>
> 快速跳转：[Windows 安装](#windows-x64) · [Linux 安装](#linux-原生-x86-64) · [参数配置](#参数配置) · [常见问题](#常见问题faq) · [开发者指南](#开发者构建检查与测试)

---

## 核心特性

- **可配置的资源读取缓冲（默认 32 MiB）**：突破原版单资源读入上限（Linux 原版 6 MiB / Windows 原版 16 MiB），支持自由配置最高 2047 MiB；Windows 通过加载器延迟注入时会自动按需安全扩容已有缓冲池。
- **原生分辨率画布（保留 1080p 逻辑 UI）**：解除 1920×1080 渲染上限，按显示器物理分辨率输出高清角色与场景，同时保持原有 UI 逻辑坐标；Windows 延迟加载时会在渲染线程安全帧自动重建 `main`、`gui`、`gui_utility` 画布。
- **按皮肤实际 Mod 来源动态加载骨架与小头像**：
  - 区分不同 Mod 提供的同名皮肤、骨架与花名册小头像，避免互相串用。
  - 支持**原版及官方 DLC 皮肤自动遮掩**（有 Mod 皮肤的职业自动跳过原版条目，无 Mod 职业保持不变）。
  - 支持**自定义职业跨 Mod 补齐动作**：缺失动作按游戏当前 Mod 优先级自动继承，无需在每个皮肤里重复复制共用动作。
  - 换肤遇到损坏或不可用条目时自动跳过，支持原生回退保护与预览 `idle` 动画校验。
- **零磁盘改写与跨更新兼容**：全部修改仅发生在进程内存中，改写前逐点校验原指令；若未来游戏更新导致特征不匹配，则记录原因并安全跳过，Windows 初始化失败会自动回退至未修改游戏。

---

## 玩家安装指南

从 [GitHub Releases](https://github.com/ghideinm/darkest_dungeon_patches/releases) 下载最新 `darkest_dungeon_patches.zip` 并解压（可选用同页 `SHA256SUMS.txt` 校验压缩包完整性），也可直接在 [Steam 创意工坊](https://steamcommunity.com/sharedfiles/filedetails/?id=3834562187) 订阅获取相同文件（注意：**仅在工坊订阅或游戏内勾选本条目不会自动加载 DLL / SO**，仍须按下方完成一次性安装）。无需安装 Python 或编译器。

### Windows（x64）

以下两种方式**任选其一**（切勿同时启用两种方式加载同一补丁）。补丁本体是 `dd_engine_patch.dll`，默认开启全部三项功能；配置文件是 `dd_engine_patch.ini`，始终与补丁 DLL 放在同一目录。本项目不再提供安装或启动 EXE。

#### 方式一：Darkest Dungeon DLL Mod Loader（推荐）

1. 正常退出游戏，按 [Darkest Dungeon DLL Mod Loader](https://github.com/InuiDame/Darkest-Dungeon-DLL-Mod-Loader) 的说明安装加载器（已实机验证 0.2 版）。
2. 在游戏根目录新建 `mods/dd_engine_patch/` 文件夹，放入 `dd_engine_patch.dll` 和 `dd_engine_patch.ini`（若使用创意工坊，加载器也可直接扫描 `steamapps/workshop/content/262060/3834562187`；同一补丁只保留一份启用的副本）。
3. 打开加载器配置工具，勾选 `dd_engine_patch.dll` 并保存，随后正常从 Steam 启动游戏。

> 此方式使用加载器自带的 `dbghelp.dll`，**无需解压 `manual_winmm.zip`**。`manual_winmm.zip` 打包隔离正是为了避免被加载器误扫成另一个 Mod DLL。

#### 方式二：手动安装 WinMM 代理

1. 正常退出游戏，解压发布包中的 `manual_winmm.zip` 得到 `winmm.dll` 与 `winmm.ini`。
2. 打开游戏根目录下的 `_windows/win64/`（若使用非 Steam 入口 `_windowsnosteam/win64/` 则放至该目录；两者都用时分别安装），将以下 4 个文件放到 `Darkest.exe` 同级目录：
   ```text
   winmm.dll             # 第三方 Ultimate ASI Loader (x64)
   winmm.ini             # 代理配置，声明加载 dd_engine_patch.dll
   dd_engine_patch.dll   # 引擎补丁本体（默认全开三项功能）
   dd_engine_patch.ini   # 补丁的内存、皮肤遮掩与日志配置
   ```
3. 发布包内置的 `winmm.ini` 已填好相对路径，无需修改游戏绝对路径，直接从 Steam 或 `Darkest.exe` 启动即可：
   ```ini
   [GlobalSets]
   LoadExtraPlugins=dd_engine_patch.dll
   DebugLog=0
   DisableCrashDumps=1
   ```

> 手动代理来自 [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)（MIT 许可，随包附 `ultimate_asi_loader_license.txt`）。若目录中已有其他 Mod 的 `winmm.dll`，请勿直接覆盖，建议改用方式一。

> **更新与旧版迁移**：更新时先退出游戏，替换 `dd_engine_patch.dll` 并保留自行修改过的 `dd_engine_patch.ini`。若曾使用旧版 `dd_engine_patch.asi`、旧手动 WinMM 方案或早期自有 Steam 启动器，请在改用方式一前移除旧 `.asi`/`.dll`（及仅属本补丁的 `winmm.dll`/`winmm.ini`），并恢复曾经写入的 Steam 启动选项。

---

### Linux（原生 x86-64）

请使用原生 Linux 游戏客户端，在 Steam 兼容性设置中**关闭**强制 Proton。

1. 将发布包中的 `libdd_resource_loading_patch.so` 和 `libdd_skin_rig_patch.so` 放到同一个固定目录，例如：
   ```text
   /home/<你的用户名>/.local/share/darkest_dungeon_patches/
   ```
   > 路径不能包含空白字符或冒号（`:`）。
2. 打开 **Steam →《暗黑地牢》→ 属性 → 通用 → 启动选项**，填写以下一整行（将 `user` 替换为实际用户名）：
   ```text
   env DD_LOADBUFFER_PATCH=1 DD_NATIVE_RENDER=1 DD_RIG_RUNTIME=1 LD_PRELOAD=/home/user/.local/share/darkest_dungeon_patches/libdd_resource_loading_patch.so:/home/user/.local/share/darkest_dungeon_patches/libdd_skin_rig_patch.so %command%
   ```
3. 直接从 Steam 启动游戏即可。
   - 若已有其他游戏启动参数，请保留在 `%command%` 之后；
   - 若已有其他 `LD_PRELOAD` 库，合并到同一个 `LD_PRELOAD` 变量中，以冒号 `:` 分隔。

> **更新**：正常退出游戏，覆盖替换原位置的两个 `.so` 文件即可。

---

## 参数配置

### Windows：`dd_engine_patch.ini`

编辑与 `dd_engine_patch.dll` 同级的 `dd_engine_patch.ini`（缺省时使用默认值；也可用环境变量 `DD_PATCH_CONFIG` 指定其他 INI 路径），修改后重启游戏。Linux 专属的 5 个配置环境变量不会覆盖 Windows INI。

请保存为 **UTF-8** 编码（兼容 CRLF/LF），每个配置项独占一行，注释单独成行并以 `;` 开头（勿保存为 UTF-16 或把注释写在值后面）：

```ini
[memory]
resource_buffer_mib=32
cache_initial_capacity=16

[skins]
hide_vanilla_skins=1

[logging]
log_to_file=0
log_file=dd_engine_patch.log
```

| 配置项 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `resource_buffer_mib` | `32` | 单个资源缓冲大小（MiB），允许范围 `16–2047` |
| `cache_initial_capacity` | `16` | 皮肤与职业缓存初始条目数，按需自动翻倍 |
| `hide_vanilla_skins` | `1` | `1`：有 Mod 皮肤时隐藏同职业原版/官方 DLC 皮肤；`0`：保留全部 |
| `log_to_file` | `0` | `1`：同时将补丁诊断日志追加落盘并及时刷新 |
| `log_file` | `dd_engine_patch.log` | 日志路径；相对路径以 INI 所在目录为准，支持 UTF-8 绝对路径 |

### Linux：环境变量

Linux 端只读取启动环境变量（不读取 INI 文件，`DD_PATCH_CONFIG` 不生效）。上面安装示例通过显式设置 `=1` 开启全部三项功能；**不显式设置时，三个功能开关的裸默认值均为 `0`**。修改参数后需重启游戏。

| 环境变量 | 默认值 | 说明 |
| :--- | :--- | :--- |
| `DD_LOADBUFFER_PATCH` | `0` | 设为 `1` 开启资源读取缓冲补丁 |
| `DD_NATIVE_RENDER` | `0` | 设为 `1` 开启原生分辨率画布（依赖 `DD_LOADBUFFER_PATCH=1`） |
| `DD_RIG_RUNTIME` | `0` | 设为 `1` 开启按 Mod 来源动态骨架、头像路由与皮肤遮掩 |
| `DD_RESOURCE_BUFFER_MIB` | `32` | 单个资源缓冲大小（MiB），允许范围 `6–2047` |
| `DD_CACHE_INITIAL_CAPACITY` | `16` | 皮肤路由与职业目录缓存初始容量，超出后自动翻倍扩容 |
| `DD_HIDE_VANILLA_SKINS` | `1` | `1`：有 Mod 皮肤的职业自动跳过原版及官方 DLC 皮肤；`0`：关闭遮掩 |
| `DD_LOG_TO_FILE` | `0` | 设为 `1` 将补丁诊断日志追加写入文件并实时刷新 |
| `DD_LOG_FILE` | `dd_engine_patch.log` | 日志输出路径；相对路径以游戏当前工作目录为准（父目录须已存在） |

示例：在安装步骤的 Steam 启动选项中添加 `DD_RESOURCE_BUFFER_MIB=64 DD_HIDE_VANILLA_SKINS=1 DD_LOG_TO_FILE=1 DD_LOG_FILE=/home/user/dd_patch.log`。

<details>
<summary>高级机制、旧参数兼容与诊断事件说明（点击展开）</summary>

- **无效值与日志兜底**：两平台遇到无效配置值均保留默认值（INI 重复字段保留先前的有效值），日志无法打开时补丁继续运行，且不劫持游戏自身 `stderr`。
- **旧环境变量兼容**：
  - Linux 上 `DD_PATCH_LOG` 在未设 `DD_LOG_FILE` 时仍兼容；仅设 `DD_PATCH_LOG` 会自动启用落盘，但显式 `DD_LOG_TO_FILE=0` 始终关闭落盘。
  - Windows 上无可读 INI 时兼容 `DD_PATCH_LOG`；如需单独禁用某项 Windows 功能，可设环境变量 `DD_LOADBUFFER_PATCH=0` / `DD_NATIVE_RENDER=0` / `DD_RIG_RUNTIME=0`。
  - `DD_RIG_MAP` 为未开启 `DD_RIG_RUNTIME` 时的旧版手工映射入口，常规使用无需设置。
- **Windows 延迟加载与画布诊断日志**：
  - `DD_PATCH_APPLIED`：指令补丁原子提交成功。
  - `DD_NATIVE_CANVAS_PENDING`：等待图形上下文或渲染安全帧。
  - `DD_NATIVE_CANVAS_READY`：画布就绪（`rebuilt=1` 表示已完成延迟重建）。
  - `DD_NATIVE_CANVAS_REBUILD_FAILED`：新建 GPU 资源失败并完整回滚保留旧画布。
- **自定义职业跨 Mod 动作补齐**：优先选中皮肤自带骨骼与同 Mod 职业公共骨骼，其余缺失动作由游戏文件解析器按当前 Mod 顺序查找；贴图缺失时自动回退至该动作提供者的基础皮肤资源。损坏的高优先级覆盖文件会记录原因并拒绝，不静默退回低优先级副本。

</details>

---

## 卸载与常见问题

### 卸载

- **Linux**：正常退出游戏，在 Steam 启动选项中移除本补丁添加的 `DD_*` 环境变量与两个 `.so` 路径（若与其他库共用 `LD_PRELOAD`，保留其他库），再删除本地 `.so` 与日志文件。
- **Windows（方式一）**：正常退出游戏，在 DLL Mod Loader 配置工具中取消勾选 `dd_engine_patch.dll` 并保存，或将手动放入 `mods/dd_engine_patch/` 的文件移出。
- **Windows（方式二）**：正常退出游戏，删除游戏 `win64` 目录下由本补丁放入的 `dd_engine_patch.dll`、`dd_engine_patch.ini`（以及仅属本补丁的 `winmm.dll`、`winmm.ini`；若与其他 Mod 共用代理，仅从 `winmm.ini` 的 `LoadExtraPlugins` 中移除本条目）。

### 常见问题（FAQ）

- **装完补丁后，部分职业的原版 / 官方 DLC 皮肤不见了？**
  - 这是默认开启的遮掩策略（`hide_vanilla_skins=1` / `DD_HIDE_VANILLA_SKINS=1`）：当某个职业已经安装了 Mod 皮肤时，自动隐藏同职业的原版及官方 DLC 皮肤（无 Mod 皮肤的职业保持原样）。如需同时保留原版与 Mod 皮肤，在 `dd_engine_patch.ini` 中改为 `hide_vanilla_skins=0`（Linux 设置 `DD_HIDE_VANILLA_SKINS=0`）并重启游戏即可。
- **游戏更新后补丁会直接报错或崩溃吗？**
  - 不会。补丁不按版本号或整份 EXE 哈希拦截，而是按唯一指令特征定位并在改写前校验原指令；若特征不兼容，会记录跳过原因并保留未修改的原始游戏。
- **Windows 启动后补丁未生效？**
  - 确认游戏使用的是 `_windows/win64` 或 `_windowsnosteam/win64` 下的 x64 EXE；仅把 `dd_engine_patch.dll` 复制到 EXE 旁（或仅在 Steam 创意工坊订阅/游戏内勾选）不会自动加载，必须通过方式一（勾选保存）或方式二（4 个文件齐全且 `winmm.ini` 包含 `LoadExtraPlugins=dd_engine_patch.dll`）加载。
- **Linux 启动后补丁未生效？**
  - 检查是否在 Steam 中关闭了强制 Proton、`.so` 绝对路径是否不含空格/冒号、以及 `DD_LOADBUFFER_PATCH=1` / `DD_NATIVE_RENDER=1` / `DD_RIG_RUNTIME=1` 是否均已填写。
- **如何提交有效的 Bug 反馈？**
  - 开启文件日志（Windows：INI 中 `log_to_file=1`；Linux：`DD_LOG_TO_FILE=1`），使用 GitHub [Bug Report 表单](https://github.com/ghideinm/darkest_dungeon_patches/issues/new/choose) 附上操作系统、补丁版本、加载方式、复现步骤和诊断日志即可。

---

## 项目结构

```text
darkest_dungeon_patches/
├── .clang-format                 # C11 格式规则（LLVM 默认风格）
├── .clang-tidy                   # Clang 静态分析与高信噪比 bugprone 检查
├── .editorconfig                 # 跨编辑器编码与缩进规范
├── .gitattributes                # 跨平台 LF 换行保护
├── .github/                      # CI、Release 工作流与 Issue/PR 模板
├── .husky/                       # Git hooks（pre-commit + commit-msg）
├── CHANGELOG.md                  # 版本变更日志（Keep a Changelog）
├── CONTRIBUTING.md               # 开发者环境、测试与发版指南
├── LICENSE                       # MIT 开源协议
├── licenses/                     # 第三方许可文本（Ultimate ASI Loader）
├── manage.py                     # 统一开发、校验、测试与打包入口
├── pyproject.toml / uv.lock      # Python 单一版本源、Ruff 规则与锁文件
├── scripts/                      # 分发用默认 INI 模板（dd_engine_patch.ini / winmm.ini）
├── src/
│   ├── darkest_dungeon_patches/  # 离线特征校验、跨平台构建、SSOT 校验与打包工具
│   └── native/
│       ├── common/               # 特征扫描、配置解析、集中 ABI 布局、路由/目录/发现与公共 Hook
│       ├── linux/                # Linux x86-64 ELF 映射、资源缓冲、原生画布与皮肤 Hook 原语
│       └── windows/              # Windows x64 PE 映射、线程暂停写入、延迟画布与资源池补丁
├── tests/                        # 自包含单元与集成测试（零外部游戏依赖）
└── workshop/                     # Steam 创意工坊封面、图标与 project.xml 元数据
```

---

## 开发者构建、检查与测试

全部构建、静态分析与自包含回归测试**均不依赖本机安装商业游戏本体**：

```bash
# 安装 Python 与 Git Hooks 依赖
uv sync --locked
pnpm install

# 一键格式化 Python 与 C 代码
pnpm format

# 运行全套静态检查（Ruff + clang-format + clang-tidy）
pnpm check

# 校验版本号与发布元数据一致性（SSOT）
uv run --locked manage.py verify_release

# 运行自包含回归测试套件
uv run --locked manage.py test

# 构建跨平台合并发布包（需提供 LLVM-MinGW x64 Clang）
uv run --locked manage.py bundle --windows-cc /path/to/x86_64-w64-mingw32-clang
```

更多本地 Windows 交叉夹具测试（`DD_WINDOWS_CC` / `DD_WINDOWS_RUNNER`）、提交规范与发版流程请参阅 [CONTRIBUTING.md](CONTRIBUTING.md) 与 [CHANGELOG.md](CHANGELOG.md)。

---

## 开源协议与免责声明

- 本项目源码基于 [MIT License](LICENSE) 开源。
- 手动安装可选代理 `winmm.dll` 来自 [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)（MIT License，详见 [ultimate_asi_loader.txt](licenses/ultimate_asi_loader.txt)）。
- 本补丁并非 Red Hook Studios 的官方产品或官方修改，Red Hook Studios Inc. 不对使用本补丁产生的更改或损害负责。《Darkest Dungeon》及其标志为 Red Hook Studios Inc. 的商标，游戏内容版权归 Red Hook Studios Inc. 所有。
