# 日版 16.0.1 移植指南（JP 16.0.1 branch）

本分支针对**日版** Monster Hunter Rise（TitleID `0100559011740000`，更新包 `0100559011740800`，版本 **16.0.1**），
hook 偏移已按日版 main 实测重新校准（美版偏移与日版差 `+0xA6000`，分支内已换算）。

构建产物：`mhriseport.apk`（日版数据）。

**实测设备（日版 16.0.1 + 曙光全内容可玩，NSP 直接导入验证）**：
- 一加13（骁龙 8 Elite / Adreno 830，Switch dump 文件夹方式）
- 小米13（骁龙 8 Gen 2 / Adreno 740，LineageOS + KernelSU）—— Turnip 与系统闭源驱动双验证，
  全流程「NSP 导入 → 内容确认 → 存档 → 曙光 DLC 游玩」通过（2026-12-05）

---

## 一、真正需要的文件（完整清单）

**推荐方式：直接在手机上导入 NSP**（v1.0.137 起）。打开 App → 「从 NSP 导入」→ 选择密钥文件
（`hb.keys` / `prod.keys`）+ 本体 NSP + 16.0.1 更新 NSP → 「开始导入」。App 自动解密并写出
exefs/romfs/aoc（264 个 DLC 购买标记 `re_dlc_000.pak` 自动逐个生成），完成后正常启动即可。
曙光 10.7 GB 数据随更新 NSP 一起解密（BKTR patch 区已实测逐字节对拍 Switch dump 一致），
无需 PC 提取、无需碰 Switch。注意：**DLC NSP 暂不支持导入**（标记文件会自动生成，无需 DLC NSP）。

如果用传统方式（PC 提取普通文件夹），App 读**解密后的普通文件夹**，需要下面三类文件夹：

| # | 内容 | 必需 | 说明 |
|---|------|------|------|
| 1 | **ExeFS**（16.0.1） | ✅ | 含 `main`、`main.npdm`、`sdk` 等。日版 `main` 的 build ID 为 `92df51d37268a38cb6ddb55d01aca7c02ae5a587`（实测；WW 版是 `55d50ca1...` 勿混用） |
| 2 | **RomFS**（16.0.1） | ✅ | 打好 16.0.1 更新的完整 RomFS 目录树（`natives/`、`re_chunk_000.pak` 及 `re_chunk_000.pak.patch_XXX.pak` 等） |
| 3 | **DLC RomFS 文件夹** | 可选 | 每个已购 DLC 一个文件夹，**文件夹名必须含 DLC 的 TitleID**（如 `0100559011741089`）；或命名 `aoc/<index>` |
| 4 | `rutas.txt` | 可选 | 手写 index→路径 映射（见下文），不放则 App 自动扫描 |

存储空间：游戏数据约 14 GB + 约 1 GB（着色器缓存/存档）。

### 曙光（Sunbreak）特别说明 ⚠️

- **曙光没有独立大体积数据**。10.7 GB 的曙光内容随 **16.0.1 更新包**走（`re_chunk_000.pak.patch_001.pak`），
  所以 RomFS/更新包到位 = 曙光数据已在盘。
- 每个 DLC 标题文件夹里真正被游戏校验的只有一个小文件 **`re_dlc_000.pak`（89 字节）**，
  它是"已购买"存在性标记：内部 entry 里的 8 字节路径 hash **每个 DLC 各不相同**，**绝不能从别的 DLC 复制**——
  复制了就会弹"曙光未购买"。
- 日版各标题对应关系：
  - 本体 `0100559011740000` → 更新 `0100559011740800` → **曙光 `0100559011741089`（DLC index 137）**
  - 小 DLC 的 index 规律：`index = TitleID − 本体ID − 0x1000`（例：`1741001` → index 1）
  - 网上不存在 `0100559011742000` 这个标题（那是旧注释的讹传）；美版曙光是 `0100B04011743089`
- 手头没有曙光 DLC 的 NSP 时，`re_dlc_000.pak` 可以从 Switch 虚拟系统 `aoc` 目录 dump，也可以用 mhrice 的
  pak 规范构造（`murmur3(utf16(小写路径)) | murmur3(utf16(大写路径))<<32`，路径 `natives/NSW/DLC/ZZAXXX_K_001.scn.20`）。

---

## 二、文件怎么获取

### 方式 A：从 NSP/NSZ 文件直接提取（推荐，无需碰 Switch）

**全程在 PC 上做**，游戏本体/更新/DLC 都适用。所需工具：

- `nsz`（Python 包，`pip install nsz`）：NSZ → NSP 解压
- `hactool` 或 `hactoolnet`：NSP → ExeFS / RomFS
- key 文件（`prod.keys`，含 `header_key`、`master_key_0x`、`titlekek_source` 等；本分支实测到 masterkey rev 0E）

流程（以更新包为例）：

```
1. nsz -D -o <输出目录> "MONSTER HUNTER RISE - v16.0.1 [0100559011740800].nsz"   # NSZ 转 NSP
2. hactoolnet -t pfs0 --outdir pfs0_out <转换出的 .nsp>                          # 拆出内部 NCA 和 .tik
3. 从 .tik 取 titlekey（offset 0x180 起 16 字节，包裹态直接传给 hactool）
4. hactool -k prod.keys --titlekey <包裹态titlekey> -tnca --exefsdir=exefs_out <更新主NCA>   # → ExeFS
   hactool -k prod.keys --titlekey <包裹态titlekey> -tnca --romfsdir=romfs_out <更新主NCA>   # → RomFS 16.0.1
   （本体 NCA 无 titlekey，直接提取；DLC NCA 同样带票）
```

DLC 同理：DLC NSP → romfs → **保留 TitleID 命名文件夹**放进游戏目录即可。
注意 NSP 里 DLC 内容 NCA 很小（<1 MB），别拿错成别的标题。

> 本体 + 更新两份 RomFS 不能只放一份：本体 romfs 是基线，更新 romfs 里有 16.0.1 的完整文件树；
> 实际部署时以 16.0.1 的 RomFS 为主体即可（已含全部 patch 文件）。

### 方式 B：从已装游戏的 Switch 提取

主机跑自制系统后用 **nxdumptool**（Content → 选标题 → RomFS/ExeFS → Export）或 **DBI**（MTP/导出）。
注意：

- emuMMC（虚拟系统）的 `Nintendo/Contents/registered` 经 sys-ftpd/FTP 直读**可能返回坏数据**（本项目实测 SHA256
  全不匹配），要走 DBI 的 USB/MTP 或 nxdumptool 直接写 SD 卡
- DBI 的票导出（`/switch/DBI/dumps/*.tik`）可以给方式 A 当 titlekey 来源

---

## 三、部署结构（实测可用）

```
/storage/emulated/0/MHRise/
├── romfs/                    # 16.0.1 完整 RomFS
├── exefs/                    # 16.0.1 ExeFS（main 等）
├── aoc/
│   ├── 0100559011741001/     # DLC index 1（文件夹名含 TitleID）
│   │   └── re_dlc_000.pak
│   ├── 0100559011741089/     # ← 曙光（index 137）
│   │   └── re_dlc_000.pak    #    必须是 1741089 自己的 pak，不能复制别人的
│   └── ...（264 个小 DLC）
└── rutas.txt                 # 可选：手动映射
```

`rutas.txt` 格式（每行一条）：

```
romfs=/storage/emulated/0/MHRise/romfs
exefs=/storage/emulated/0/MHRise/exefs
aoc 1=/storage/emulated/0/MHRise/aoc/0100559011741001
aoc 137=/storage/emulated/0/MHRise/aoc/0100559011741089
```

- `aoc <index>=<路径>`：index 即上面的 DLC index；不写 rutas.txt 时 App 自动扫描 `aoc/` 目录
  （文件夹名能解析出 TitleID 就按 `tid − app − 0x1000` 算 index，否则按 `aoc/<数字>` 目录名直接当 index）
- 两种命名可以混用，但**同一个 index 只留一个目录**，避免重复映射

---

## 四、踩坑记录（避免重复踩）

1. **曙光 ≠ aoc 4096**。早期注释认为 `Sunbreak = tid + 0x2000`（index 4096），实测错误——真相是 index 137（tid 1741089）。
   `DumpScanner` / `aoc.cpp` / `rutas.h` 里 `< 4096` 的原始边界就是对的。
2. **tid 命名目录的 pak 可能是坏拷贝**：本机曾出现 index 114~300 的 tid 目录 pak 全部被污染为 index 12 的内容
   （162 个文件互相 md5 相同），游戏因此判曙光未购。用 Switch 侧 dump 或正版 NSP 解出的 pak 逐个 md5 校验。
3. **从 NSZ 解出的 NSP 里，更新包 NCA 需要用票里包裹态 titlekey**（hactool `--titlekey` 传 0x180 处的 16 字节，
   让 hactool 自己解；不要传已解明文，否则双重解密必失败）。
4. **SysNAND vs emuMMC**：虚拟系统里可玩 ≠ 有票。曙光实测免票安装（135 张票里无 1741089 票但内容可玩），
   授权标记就是 `aoc` 目录里的 89 字节 pak 本身。

---

## 五、本分支相对上游（klark231 / IamWilmar）的改动

- 日版 16.0.1 全部 hook 偏移按日版 main 实测校准（build ID `92df51d3...`，从 NSO 头 0x40-0x53 读取）
- 美版偏移还原 + `sin_hooks` kill switch
- Windows 构建链修复（Ninja/d8/SDK 路径），可出签名 APK
- 曙光 DLC 验证：确认 index 137 授权机制并实测通过（弹窗消失、大师等级内容正常）
