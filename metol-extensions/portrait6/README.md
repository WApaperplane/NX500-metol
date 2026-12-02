# Portrait6（眼控 AF）— 上游 0.4.1 迁移源码

**状态：未启用。** 源码归档 + 构建骨架，产物不进 release，未经真机验证。

## 来源

| 项 | 值 |
|---|---|
| 上游 | `NoireSchwarz/NX500_SRW_reprocessing_6.5K-oversampling` |
| 版本 | v0.4.1-integrated（commit `4c3b824`） |
| 路径 | `release/0.4.1/source/portrait6/` + `source/af-normal/` + `source/{common,core}/` |
| 许可 | AGPL-3.0-only（与本项目同证）；YuNet 权重 MIT，模型来自 OpenCV Zoo 固定提交 |

## 目录

| 路径 | 内容 |
|---|---|
| `eye-af/src/` | `eye-af.c`（原生人脸通道注入）、`eye_yunet.c`（32×32 INT8 眼检）、`eye_policy.h` |
| `portrait/` | `search.c`（96×64 搜脸 / 64×64 精修）、`native/`（face-bridge、portrait-eyes 选眼状态机、exports.map） |
| `weights/` | `faces-96x64` / `eyes-64x64` / `eye32`，共 3 组量化头（892 KB） |
| `af-normal/` | 相位保持（`portrait/low-light/af_phase_hold.h` 等）与 AF 观察器，独立构建 |
| `common/` `core/` | 共享头（allocator / progress journal / sha256） |

## 构建（ARM 共享库）

```sh
python build.py \
  --zig        <zig-0.13.0>/zig \
  --stock-libs <NX500-1.12 机身库目录，含 libc.so.6 / libdl.so.2 / librt.so.1 / libm.so.6> \
  --compiler-rt <zig>/lib/libcompiler_rt.a \
  --output     out/nxl-eye-af.so
```

- 目标 `arm-linux-gnueabi.2.13`、`-mcpu=cortex_a9`、`-O3`、`-fPIC`，`-z relro -z now`，`--version-script=portrait/native/exports.map`（只导出三个 SDIC 人脸检测符号）。
- 加载方式：`LD_PRELOAD=/usr/local/lib/.../nxl-eye-af.so exec di-camera-app`，由启动链 `launch.sh` 接管。
- **stock libs 不在仓库内**，必须从相机 `/lib` 取（相机离线时无法构建）。

## 与本仓库既有 EYE28 的关系

`contrib/nx500-eye-af`（v2.8）已带 `--yunet` 开关，产物 `out/nxl-eye-af-yunet.so`（109,736 B，11-26 构建，sha256 `0955e5d9…`）。
0.4.1 的差异是**状态机升级**，不是换模型：

| 能力 | v2.8 + YuNet | 0.4.1 Portrait6 |
|---|---|---|
| 搜脸 | 直接用原厂人脸框 | YuNet 96×64 独立搜脸（覆盖取景约 4/5） |
| 眼检 | 32×32 INT8 | 32×32 + 64×64 两段（`PORTRAIT_STRETCH` / region bench） |
| 选眼 | 单眼评分 | 侧脸按可见性评分、同可见优先左眼、连续证据 |
| 丢失处理 | —— | 眼框保留 3 帧、脸框附近补扫、局部失败回中央 |
| 眼框下限 | —— | 528×352 坐标系 18 px |

迁移策略：以 0.4.1 的 `portrait6` 产物替换 EYE28 的眼库，**保留我们自己的 prepare/guards/launch-claim 守卫链**（哈希、回执、回滚不动）。

## 风险

- 改启动链（`ExecStart→launch.sh`），失败可黑屏；必须走 `SAFETY_REVIEW` 四道门 + 备份回退。
- 单核 CPU：搜脸 + 眼检分帧执行，实测 CPU p95 需在真机复测。
- 与 A18 LUT 槽无直接冲突，但与取景回调时序强相关，需与 LUT 写入串行验证。
