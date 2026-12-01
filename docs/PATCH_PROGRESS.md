# 日版 MHR 16.0.1 移植 —— 地址重定位进度报告

生成时间：2026-12-01 20:00（GMT+8）
基准：日版 main（build id `92df51d37268a38cb6ddb55d01aca7c02ae5a587`，ExeFS 130,481,080 字节）
美版参照：WW 16.0.1（build id `55d50ca1805e9c5bba508d601add852f255a32ba`）

## 一、结论

源码中带 `main+0x` 标记的去重地址共 **101 个**（早期统计口径 98 个，去重后为 101）。其中
只有 **35 个是运行时硬编码**，换版本必然失效，需要按日版二进制重新定位；其余 **66 个是 SDK
行为观测注释**（说明游戏在何处调用了什么），换地址不影响功能，无需改动。

35 个硬编码点已 **全部落地并通过静态校验（35/35）**：

| 类别 | 数量 | 状态 |
|---|---|---|
| 画质/帧率指令锚点 | 21 | 21/21 指令字逐一匹配 |
| 数据段指针 / GOT 槽 | 8 | 4 个 adrp+ldr 引用命中 + 4 个 RELA 槽命中 |
| mod 托管运行时函数 | 6 | 5 个入口形态确认，1 个（Lookup）按设计禁用 |

唯一未启用项：`Lookup`（motion node 树查找）。日版 `0x7d2xxxx` 区被重构，该区只有 3 个真实
入口且均不符合树查找语义，沿用美版地址会跳进无关函数中部导致崩栈。设为 `kLookup=0` 后
`motion_node()` 返回"节点不存在"，属宁缺勿错的保守处理，不影响其余功能。

## 二、35 项硬依赖明细

### 2.1 指令锚点（21 项，全部命中）

| 偏移(日版) | 期望指令字 | 功能 | 含义 |
|---|---|---|---|
| 0x6b047a8 | 0xBD443661 | 60fps 解锁 | `ldr s1,[x19,#0x434]` MaxFps 读取点 |
| 0x791ce70 | 0xD00586C8 | 动态分辨率 | `adrp #0x129f6000` |
| 0x791ce74 | 0xF9429D08 | 动态分辨率 | `ldr` Renderer @+0x538 |
| 0x791ce78 | 0xBD1A7900 | 动态分辨率 | `str s0,[x8,#0x1a78]` |
| 0x79b3000 | 0xBD5A7901 | 动态分辨率 | `ldr s1,[x8,#0x1a78]` |
| 0x75d235c | 0xF81E0FF3 | 阴影质量 | `str x19,[sp,#-32]!` 尺寸 setter |
| 0x75d2368 | 0xB9415C08 | 阴影质量 | `ldr w8,[x0,#348]` |
| 0x75d2380 | 0xB9015C01 | 阴影质量 | `str w1,[x0,#348]` |
| 0x791cc38 | 0xF942C113 | 阴影质量 | set_ShadowQuality 加载阴影系统 |
| 0x791cd60 | 0xF942B508 | 模型精度 | set_MeshQuality 加载 LOD 状态 |
| 0x791d0ac | 0xF9429D08 | 贴图精度 | set_TextureLoadLevelBias 加载 Renderer |
| 0x791d0bc | 0xB91A4909 | 贴图精度 | `str w9,[x8,#6728]` |
| 0x5a750 | 0x52834B2A | 渲染开关 | set_SwingEnable `mov w10,#0x1a59` |
| 0x5a778 | 0x52834ACA | 渲染开关 | set_SwingOnShadowEnable `mov w10,#0x1a56` |
| 0x79ace28 | 0x52834AA8 | 渲染开关 | set_DynamicShadowEnable `mov w8,#0x1a55` |
| 0x5a5d0 | 0xB91A6928 | 渲染开关 | set_ReducedTransparentBuffer |
| 0x5a2b8 | 0xB91A8D28 | 渲染开关 | set_GeometryAOQuality |
| 0x5a6e8 | 0xBD1A3100 | 渲染开关 | set_SmallObjectCullingRatio |
| 0x59f90 | 0xBD1A4500 | 渲染开关 | set_DefaultShadowLodBias |
| 0x72878 | 0xF943F508 | GPU 遮挡剔除 | `ldr x8,[x8,#0x7e8]`（GOT 槽 JP 布局） |
| 0x72880 | 0x39407508 | GPU 遮挡剔除 | `ldrb w8,[x8,#0x1d]` |

> 6 个渲染开关与 GPU thunk 的地址与美版**完全相同**；只有 thunk 内 GOT 槽自 +0xd08 变为 +0x7e8。

### 2.2 数据段指针与 GOT 槽（8 项，全部命中）

`.bss` 全局（Δ = +0xA6000），判据为代码中 `adrp #0x129f6000` + `ldr [x8,#off]` 配对：

| 用途 | 美版 | 日版 | 证据 |
|---|---|---|---|
| via.Application* | 0x12950348 | 0x129f6348 | 0x6b03b7c `ldr x8,[x8,#0x348]`（7 处引用） |
| via.render.Renderer* | 0x12950538 | 0x129f6538 | set_TextureLoadLevelBias 0x791d0a8 `adrp` + `ldr #0x538` |
| Mesh LOD state* | 0x12950568 | 0x129f6568 | set_MeshQuality 0x791cd5c `adrp` + `ldr #0x568` |
| Shadow system* | 0x12950580 | 0x129f6580 | set_ShadowQuality 0x791cc34 `adrp` + `ldr #0x580` |

GOT 槽（Δ = +0xA6AE0），判据为 RELA 表中存在 `where == 该地址` 的 R_AARCH64_RELATIVE 条目：

| 用途 | 美版 | 日版 | RELA |
|---|---|---|---|
| System.Type 槽 | 0x12674830 | 0x1271b310 | 命中 |
| App 槽 | 0x12674850 | 0x1271b330 | 命中 |
| Scene 槽 | 0x12674898 | 0x1271b378 | 命中 |
| UseGpuOcclusionCulling 槽 | 0x12674d08 | 0x1271b7e8 | 命中 |

### 2.3 托管运行时函数（6 项，5 可用 + 1 禁用）

统一 Δ = −0x710；入口判据为多寄存器序言首条（非 `stp x29,x30`），且前一条为 `ret`/`b`：

| 函数 | 美版 | 日版 | 入口首条 |
|---|---|---|---|
| retain | 0x6b43e80 | 0x6b43770 | `stp x20,x19,[sp,#-0x20]!` |
| release | 0x6b44408 | 0x6b43cf8 | `stp x22,x21,[sp,#-0x30]!` |
| NewString | 0x6b638b8 | 0x6b631a8 | `stp x26,x25,[sp,#-0x50]!` |
| Allocate | 0x6b64068 | 0x6b63958 | `str x23,[sp,#-0x40]!` |
| Invoke | 0x6b61f2c | 0x6b6181c | `stp x28,x27,[sp,#-0x60]!` |
| Lookup | 0x7d2513c | — | 禁用（kLookup=0） |

交叉验证：`0x6b43ce8: bl #0x6b43770`（release 内部调用 retain，两地址互证）；间距 retain→release
0x588、NewString→Allocate 0x7B0，均与美版一致。

## 三、101 个注释地址的构成

| 性质 | 数量 | 是否需改 |
|---|---|---|
| 与硬编码补丁直接对应（game_tweaks / window 的核心注释） | 10 | 已同步为日版映射 |
| 纯 SDK 行为观测（movie/audio/hid/swkbd/fs/device/os… 说明游戏在何处调用） | 84 | 否 |
| 仅出现在 docs/*.md（0x72e84、0x6b04828、0x74c1ff8、0x765cba8/bb8、0x12674d08/18） | 7 | 否（仅文档） |

按文件分布（出现次数，含重复）：

```
18  docs/mh-rise.md            10  nvn/game_tweaks.cpp     10  movie.cpp
 9  audio.cpp                   9  nvn/window.cpp           8  swkbd.cpp
 7  nvn/device.cpp              6  hid.cpp                  4  hid_vibration.cpp
 4  os.cpp                      3  friends.cpp              3  fs.cpp
 3  nvn/executor.cpp            2  bcat.cpp / image.cpp / nfp.cpp / nvn/memory.cpp / nvn/texture.cpp
 1  album.cpp / codec.cpp / ec.cpp / mem.cpp / oe.cpp / prepo.cpp / time.cpp / web.cpp
 1  nvn/state.cpp / loader/imports.h / loader/probe.h / docs/debugging.md / docs/fixes.md
```

## 四、交付物

| 文件 | 大小 | MD5 | 说明 |
|---|---|---|---|
| `dist/MHRise-JP-16.0.1-v1.3.0.apk` | 31,517,379 | ff2f10a14657659482360cb080d73ad0 | 最终版，LUA_LAB=1，含 mod 运行时 |
| `dist/MHRise-JP-16.0.1-v1.2.2.apk` | 25,893,225 | ef2a1033400f371b63c9f472e98e537d | 画质补丁就绪版（无 Lua） |

校验脚本：

- `verify_jp_exefs.py` —— 21 项指令锚点 + 5 个指针锚点（需 ExeFS 目录）
- `verify_all.py` —— 35 项统一校验（指令 + RELA 槽 + 函数入口）
- `verify_data_refs.py` —— 4 个 .bss 指针的 adrp+ldr 引用证据

## 五、真机验证（2026-12-01，一加13 PJZ110）

设备：一加13（PJZ110），Android 17 / SDK 37，arm64-v8a，Adreno 830，Vulkan 1.3.284，Magisk root。

安装：`versionCode 6 / 1.3.0`，因旧版 1.2.1 签名不一致需先卸载（旧版数据目录仅含 cache，无配置丢失）。
游戏文件夹 `/storage/emulated/0/MHRise`，经 `files/carpeta.txt` 指定。

### 5.1 重定位在真机上的命中证据

日志 `/storage/emulated/0/MHRise/log.txt` 关键行：

```
[nvn] reloj del juego: MH Rise 16.0.1 JP (App en main+0x129f6348)
[nvn] reloj del juego: MaxFps 6000
[nvn] resolución dinámica: MH Rise 16.0.1 JP (Renderer en main+0x129f6538, ImageQualityRate en +0x1a78)
[nvn] game settings: MH Rise 16.0.1 (shadows, model detail, texture detail and renderer switches available)
[nvn] ritmo de presentación: 16.7 ms por frame (60 fps)
```

| 验证项 | 结果 |
|---|---|
| `kAppPointer = 0x129f6348` | 命中，读出日版版本串 |
| `kRendererPointer = 0x129f6538` + ImageQualityRate `+0x1a78` | 命中，动态分辨率可读写 |
| 版本指纹判定 | 判为 `MH Rise 16.0.1 JP`，未走错误分支 |
| 60fps 节流改写 | 生效，`MaxFps 6000`，呈现节奏 16.7 ms |
| 画质补丁落盘 | `game_settings.txt` = `shadow 512 512` / `model 1.000 1 1` / `texture 0 0` |

进程稳定不崩，Vulkan 设备创建、swapchain `3008x1440`（4 图）、`GameThread` / `ResourceManager::loadProc`
/ `MovieDispatcher` / Wwise 音频线程全部正常启动。

### 5.2 未出画面：romfs 缺更新层（数据问题，非补丁问题）

现象：60 fps 稳定空转但 **0 draw call**（`pipelines en NvnSubmit 0`、`0 draws omitidos`），
`GetNpadStyleSet` 每秒约 1000 次轮询，进程不崩、无异常。

排查链：

1. `fs_trace` 显示 pak 按索引随机读取，offset 落在 `0xc0xxxxxx`–`0xca33xxxx`（3.0–3.4 GB），
   索引解析本身正常；随后读取在第 56 次后完全停止，加载卡死在资源流式阶段。
2. 手机 romfs 全文只有 3 个文件：
   `re_chunk_000.pak`(6,930,169,117)、`natives/NSW/runtime.args`、`nsw_sys/customizedDictionary/dictionary_ja.a`。
   pak 头为 `KPKA` / version 4 / 76144 个文件，是**基础包**。
3. **没有任何 `re_chunk_000.pak.patch_*.pak`**，即 romfs 未应用 16.0.1 更新。README 明确要求
   "the game's RomFS **with the same update applied**"。

### 5.3 为什么不能自行补齐更新层

本地 NSZ `MONSTER HUNTER RISE - v16.0.1 [0100559011740800][v2162688].nsz` 解出的 NSP，
其 cnmt 为 `Type: Patch (129)`、`ApplicationId: 0x0100559011740000`，Program NCA 14.17 GB。
nstool 提取时报：

```
[WARNING] NCA Partition 1 not readable. (Base NCA not supplied. Necessary for update NCA.)
```

即 patch NCA 的 romfs 分区（Partition 1）必须用 **base NCA** 派生密钥解密。手上没有日版 base NCA，
因此无法从现有文件还原出 16.0.1 的 romfs 文件树。

## 六、未完成 / 风险

1. **缺 romfs 更新层**（当前唯一阻塞）：需提供日版 base 游戏 NCA，或已应用 16.0.1 更新的完整
   romfs 文件夹（含 `re_chunk_000.pak.patch_015.pak`）。详见第七节。
2. **Player probe 版本门禁未过**：`tdb_lua.cpp::prepare_player_probe` 的 5 个指令字
   （`0x6b61f2c`/`0x6b621cc`/`update_rva`/`instance_rva`/`find_rva`）在日版 main 上至少一处不匹配，
   日志报 `Player probe entry points differ from the verified NS build`。属 mod 功能降级，
   不影响启动，待逐点比对修正。
3. **Lookup 禁用**：依赖 Lua mod 的 motion node 查找功能不可用（返回"节点不存在"）。
4. `LUA_LAB=0` 时 `live_read.cpp` / `application_lua.cpp` 不参与编译，改动无效；验证 mod 运行时
   必须用 `LUA_LAB=1` 构建。

## 七、RomFS 更新层：文档要求与当前阻塞（2026-12-01）

### 7.1 项目的判定依据（源码实证）

`android/java/.../Game.java`：

```java
static final String ROMFS_MARKER  = "re_chunk_000.pak";                 // RomFS 根下
static final String UPDATE_MARKER = "re_chunk_000.pak.patch_015.pak";   // 16.0.1 的更新层
```

`DumpScanner.java::checkRomfs()`：`romfs` 目录下必须存在 `UPDATE_MARKER`，否则报“RomFS 缺少 16.0.1 更新”。
README 的 “What you need” 同样声明 RomFS 必须是**已应用同一更新**的提取结果，且**应用只读普通文件夹，
不打开打包或加密的文件**。即正确来源是主机端（CFW + nxdumptool 之类）导出的 RomFS 文件夹，而不是 NSP/NCA 解包。

### 7.2 从 NSZ 迂回时实际走通的部分

| 步骤 | 结果 |
|---|---|
| 日版 base NSZ → NSP → Program NCA | **完全正常**，可完整提取 RomFS（`re_chunk_000.pak` 6.93 GB + `natives/` + `nsw_sys/`），与手机现有文件同源 |
| 16.0.1 patch NSZ → NSP → Program NCA | NCA 头部与 ExeFS 分区**正常**；romfs 文件表可读，`patch_001`~`patch_015` 全部在列 |
| ExeFS 交叉校验 | 提取出的 `main` build id `92df51d37268a38cb6ddb55d01aca7c02ae5a587`，与已装机版本 MD5 一致 |

title key 已解出（实际用 `titlekek_10`，非 NCA 头显示的 keygen 11）：

- base `0100559011740000000000000000000b` → `8F389FAB4C7E6AD42C1FD780E0AF137C`
- patch `0100559011740800000000000000000b` → `559E50DEEAD971375CBD780D33AF12ED`

### 7.3 阻塞点：BKTR 差分层无法展开

16.0.1 的 patch romfs 是 **Patch RomFS（BKTR）** 分区：逻辑数据层 19.6 GB，物理只存 12.7 GB，
差额需靠 base romfs 差分重建。三个独立实现对同一文件全部失败：

| 工具 | 结果 |
|---|---|
| nstool 1.9.2 | 文件表可读；提取数据时报 `Data layer block(s) failed hash validation`，`re_chunk_000.pak` 写出 0 字节后中止 |
| hactool | `BKTR section seems to be corrupted` |
| hactoolnet (LibHac) | `ResultFsInvalidBucketTreeNodeIndex (2002-4038)`，在构造 `Aes128CtrExStorage` 时抛出 |

辅助验证：base NCA 的 RomFS 用 nstool 可完整提取（partition 2 的 PNG/GIF 均正常），说明密钥链与 NCA 本身无误；
LibHac 打开 base RomFS 时另报 `FailedAllocation`，属其自身实现限制。16.0.2 的 NSZ 解出后报**完全相同**的错误，
可排除单文件损坏，属该批 NSZ 的 update 分区共性。

### 7.4 可选出路

| 选项 | 内容 |
|---|---|
| A | 原生 NSP / XCI（未经 NSZ 二次压缩） |
| B | 已 dump 好的完整 16.0.1 RomFS 文件夹（含 `re_chunk_000.pak.patch_001`~`patch_015`） |
| C | 破解主机 + nxdumptool，按 README 推荐路径自行导出（RomFS 选“与 base 合并”） |

拿到任一项后，只需把 `patch_*.pak` 放进手机的 `/storage/emulated/0/MHRise/romfs/`，
无需改动 APK（`UPDATE_MARKER` 已与日版一致）。

## 八、PC 侧复核（2026-12-01 21:30–21:45，手机离线期间）

### 8.1 对第七节的修正：base NCA 从来不是缺失项

第七节 7.3 记录 nstool 报 `NCA Partition 1 not readable. (Base NCA not supplied.)`，
据此判断“手上没有日版 base NCA”。复核发现这是**调用方式遗漏**，不是资产缺失：

- `H:/nsz_tool/base_prog.nca` 早已存在（7,050,821,632 字节，`ProgID 0x0100559011740000`），
  且能被 nstool 完整解析。
- nstool 1.9.2 的 NCA 模式明确提供 `--basenca <.nca file>` 参数，专用于 update NCA。

补上该参数后行为立即改变：

| 命令 | 结果 |
|---|---|
| `--fstree`（不带 base） | 仅 `NCA Partition 1 not readable`，无文件列表 |
| `--fstree --basenca base_prog.nca` | **完整文件树，零 ERROR**，`patch_001`~`patch_015` 全部在列 |
| `--part0`（ExeFS）提取 | **成功**，`main` = 130,481,080 字节 |

ExeFS 提取出的 `main` 大小与文档第一节记载的日版基准（130,481,080）完全一致，
证明 NCA、密钥链、`titlekek_10` 推导全部正确。

### 8.2 标定：NCA 普通 AesCtr 的 counter 规范（可复用于自研工具）

用已成功提取的 ExeFS 做已知明文反推，确定 Nintendo NCA 的 counter 是 **128 位、高 64 位非零**：

```
counter128 = (header_hi << 64) | (nca_absolute_offset >> 4)
```

- 高 64 位取自 NCA header 中各分区报告的 `AesCtr Counter`，**不是常量、不可硬编码**：
  - patch 分区 0：`0x0000000100000020`
  - base  分区 0：`0x0000000100000000`
- 低 64 位 = **NCA 绝对偏移 ÷ 16**（不是分区相对偏移）。

按此规范解密 patch 分区 0 的 ExeFS data layer（NCA 0x3442DBE00）得到
`PFS0` 魔数（`50465330 05000000 38000000`），验证通过。
此前所有“解出来是乱码”的失败均源于漏掉高 64 位。

### 8.3 复现与定性：romfs 数据层为 BKTR，物理不可直读

patch 分区 1 布局（nstool `--showlayout`）：

| 项 | 值 |
|---|---|
| Offset / Size | `0x4000` / `0x3442cbe00`（14.02 GB） |
| Hash Type | HierarchicalIntegrity |
| Enc. Type | **AesCtrEx**（BKTR 专用） |
| Data Layer Size | `0x4e530f78c`（**21.03 GB**，逻辑层） |

物理 14.02 GB 对应逻辑 21.03 GB，差额约 7 GB 必须由 base romfs 差分补入 —— 与 BKTR 定义一致。

实测失败链：

| 动作 | 结果 |
|---|---|
| `--part1` 全量提取 | `Data layer block(s) failed hash validation`，`re_chunk_000.pak` 写出 **0 字节**后中止 |
| `-x` 单文件提取 | 先报 `Failed to extract virtual path: "program:\1\..."`（Windows 下虚拟路径规范化缺陷），无法绕过 |
| 暴力标定 AesCtrEx counter | 对 section 起始与 data layer 起始各扫描 **100 万** 个 counter 值（4 种高 64 位组合），检查 `IVFC`/`BKTR`/`KPKA`/`0x50` 魔数，**零命中** |
| 全数据层稀疏采样 | 13,340 个采样点（步长 1 MiB）× 2 种 counter 方案，搜 `KPKA`，**零命中** |

结论：`AesCtrEx` 的 counter 不是“偏移÷16”的简单变体，而是由 BKTR bucket tree 动态决定；
且逻辑偏移 0 所在物理块未必来自 patch 自身，导致“直接读 data layer 起始”必然错位。

### 8.4 定性结论

三方工具（nstool / hactool / hactoolnet）对该 NCA 的报错层级不同，但均指向 **BKTR 元数据层**：

- hactoolnet：`ResultFsInvalidBucketTreeNodeIndex (2002-4038)` —— bucket tree 索引无效
- hactool：`BKTR section seems to be corrupted`
- nstool：能解析 bucket tree 与文件表，但数据块 hash 校验失败

16.0.2 的 NSZ 报完全相同错误，可排除单文件偶发损坏。
**当前手上的 NSZ 无法产出 16.0.1 的 romfs 更新层**，第七节 7.4 的选项 A/B/C 仍然成立，需换源。

### 8.5 其他复核项

- `nsz.exe`（PyInstaller 打包）现已无法启动：`Failed to load Python DLL ... python311.dll`，
  疑为 SEP 拦截临时目录加载。不影响既有产物（`base_prog.nca`/`patch_prog.nca` 已落盘）。
- 本机全盘仅一处 MHR 源（`/h/download/Game Installer/ns_intall/` 下的 NSZ），无原生 NSP/XCI 可对照。
- 构建环境可用：NDK `28.2.13676358`、`build-tools 35.0.0`、`android-33` 均在 `F:/Android-SDK`。
- 第 6.2 节 `Player probe` 门禁仍为美版硬编码，可在 PC 上离线改造（`lookup_method` 按名解析），
  但需真机回归验证，优先级低于 romfs 阻塞。

---

## 九、黑屏根因已确定并解决：ExeFS 与 pak 的版本必须一致（2026-12-01 22:40 真机验证）

### 9.1 结论

**黑屏与移植层渲染实现无关，根因是版本不匹配：`main` 是 16.0.1（JP），而 `re_chunk_000.pak` 是 16.0.0（base v0）。**

把 ExeFS 整体换成 base NCA 里自带的 16.0.0 五件套后，**画面立即正常渲染**，无需改动 APK 任何代码。

### 9.2 决定性对照实验数据

同一台手机、同一份 pak、同一个 APK，只换 ExeFS：

| 指标 | 16.0.1 ExeFS（原） | 16.0.0 ExeFS（换后） |
|---|---|---|
| `pipelines en NvnSubmit` | **0** | **7**（随后趋于 0，因是增量计数） |
| `GPU del juego` | 0.0 ms | **1.7 ms** |
| texture 上传 | 0 | 1920x1080 / 1280x720 / 128x72 等多张 |
| shader 翻译 | 0 | 4 个 compute（spirv-opt 成功） |
| render pass / CLEAR | 0 / 0 | 正常执行 |
| 画面 | 纯黑（仅 FPS OSD） | **3D 场景：怪物、猎人、草地、天空** |
| 日志截屏文件体积 | 223–266 KB | **4.2 MB**（PNG 压缩率侧面佐证画面复杂度） |
| fps | 58.7–60（空转） | **60.0，GPU 1.7 ms** |

### 9.3 期间排除的三条错误假设（避免后续重复投入）

1. **“游戏没读资源”** —— 曾观测到 `rchar` 仅 166 MB（base pak 为 6.93 GB），据此判断资源系统返回空。
   **更正：pak 通过 mmap 映射，读取不计入 `rchar`。** 该指标不能用于判断资源是否加载。
2. **“`Player probe entry points differ` 影响启动”** —— 源码确认 `prepare_player_probe()` 校验失败仅
   `report(...)` + `return 0`，`player_probe` 为空指针，纯 mod 功能降级，**不影响启动**。
3. **“缺 patch pak 导致黑屏”** —— 该结论在第十二节的 base-only 实验中得出，但实验设计有缺陷：
   改 `UPDATE_MARKER` 只跳过 App 的启动前检查，游戏运行时仍以 16.0.1 身份解析 16.0.0 的 pak。
   真正变量是**版本一致性**，不是 patch 的有无。

### 9.4 为什么 16.0.0 ExeFS 能在 16.0.1 专用 APK 上安全运行

APK 中所有按 16.0.1 硬编码的偏移都带边界保护，替换后自动降级为“不干预”：

```cpp
// window.cpp:324  game_clock()
main_size > kAppPointer + 8 && *(base + kLimiterLoad) == kLimiterLoadCode
// window.cpp:398  Renderer / ImageQualityRate
main_size > kRendererPointer + 8 && code[0] == kRateSetterCode[0]
```

16.0.0 的 `main` = **97,769,473 字节**，而 `kAppPointer = 0x129f6348`（≈312 MB）、
`kRendererPointer = 0x129f6538`，均远大于 `main_size`，条件为 false → 返回 `nullptr` → 不写游戏内存。
因此不会越界、不会崩溃，只是失去 `MaxFps` / 动态分辨率等增强功能。

两份 `main` 体积差 **32.7 MB**（97.7 vs 130.5 MB），说明 16.0.0 与 16.0.1 是差异极大的不同二进制，
数据布局不兼容属于预期结果。

### 9.5 完整的正确启动条件（结论固化）

| 组合 | 结果 |
|---|---|
| 16.0.1 exe + 16.0.0 pak（无 patch） | **黑屏**，0 draw |
| 16.0.1 exe + 16.0.0 pak（伪造 patch marker） | **黑屏**，0 draw |
| **16.0.0 exe + 16.0.0 pak** | **正常渲染，60 fps** |
| 16.0.1 exe + 16.0.1 pak（含 patch_001~015） | 未验证（受 BKTR 阻塞） |

**推论：`main` 与 `pak` 必须同版本。** 若要走 16.0.1，必须先解决 BKTR 拿回 `patch_*.pak`；
否则只能停留在 16.0.0。

### 9.6 当前手机端状态

- `exefs/` = **16.0.0**（main 97,769,473 B，来自 `base_prog.nca --part0`）
- `exefs_1601_bak/` = 原 16.0.1 五件套备份（可随时切回）
- `romfs/` = 16.0.0 base pak（6.93 GB），无 patch
- `rutas.txt` = 273 条日版 DLC（`aoc <索引>=<路径>`），已验证识别
- `mhr.ini` = `fs_trace = 0` / `verbose_log = 0`
- APK = 临时 base-only 构建（`UPDATE_MARKER = null`），仅影响启动前检查，不影响渲染

### 9.7 16.0.0 ExeFS 提取命令（可复现）

```bash
nstool -k hb.keys --tik base.tik -t nca --part0 "base_exefs_ext" base_prog.nca
# 产出：main 97769473 / main.npdm 1540 / rtld 7223 / sdk 5619621 / subsdk0 3397429
```
