# Portrait6（眼控 AF）— 上游 0.4.1 迁移源码

**状态：未上机。** 源码归档 + 构建可复现 + PC 侧回放全绿，产物不进 release，未经真机验证。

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
- `stock-libs/` 放机身取回的 6 个库，并额外复制成 `build.py` 期望的名字：
  `libc-2.13.so → libc.so.6`、`libdl-2.13.so → libdl.so.2`、`librt-2.13.so → librt.so.1`、`libm-2.13.so → libm.so.6`。
  **不入库**（三星专有，`.gitignore` 的 `*.so` 挡掉），换机器必须重新从相机 `/lib` 取。
- `libcompiler_rt.a` 不在 zig 发行包内，要先做一次 `-shared` 链接让它落到
  `ZIG_GLOBAL_CACHE_DIR/o/<hash>/libcompiler_rt.a`，再指过去。
- 本机实测产物 `out/nxl-eye-af.so`：453,084 B，sha256 `105e71cb…88e1c4`；
  与上游 `f26a2621…` 相比 `.rodata`（217,328 B）逐字节相同、三个导出函数 size 完全相同
  （14380 / 1060 / 392），差异只在 compiler_rt（`.text` +2056、`.ARM.extab` +1656）。

## 验证（PC 侧，不碰相机）

```sh
# 1. 主机版 96x64 模型，作为 fixture 的判定标准
zig cc -O2 -shared -o out/host/face96.dll -DPORTRAIT_CAMERA_LIBRARY -DPORTRAIT_CENTER \
  -DPORTRAIT_SCORE_LIMIT=1073709056U -DPORTRAIT_FACE_RECALL \
  -I weights/faces-96x64 -I eye-af/src portrait/search.c
# 2. 合成 4 帧 NV12 + 期望框清单（需 numpy + Pillow；源照片放 fixtures/src/）
python fixtures/build.py --model out/host/face96.dll
# 3. 把生产 .so 装进 Unicorn 跑真实重定位/TLS/thunk
python tests/build_thunks.py --zig <zig>     # 仅改 thunks.S 后需要
python tests/replay_so.py out/nxl-eye-af.so
```

`fixtures/` 下的帧、PNG、`manifest.json` 以及 `fixtures/src/` 的源照片都不入库（见 `.gitignore`），
换机器要先备两张有脸的照片再跑第 2 步。

回放覆盖 7 个用例：门关回落、单脸、双脸、脸太小、空帧、召回链、两个 dlsym 缺失兜底；
断言 enroll 次数/顺序/分数/槽位、两趟 scan 的返回值、`write audit: clean`。
ARM 二进制与 x86-64 主机版给出**逐位相同的框**，说明模型路径与架构无关。

## 关键标定：人脸尺寸门限

96×64 头的置信度是 `score[level] * score[3+level]` 的积，阈值 `PORTRAIT_SCORE_LIMIT=1073709056`（归一化 0.25）。
实测（528×352 帧内人脸像素高度）：

| 人脸高度 | 90 | 120 | 140 | 160 | 200 | 260 | 340 |
|---|---|---|---|---|---|---|---|
| 置信度 | 0.050 | 0.278 | 0.322 | 0.684 | 0.706 | 0.764 | 0.142 |

即**脸高 ≳130 px 才过门**，340 px 反而崩掉。脸小时靠 `FACE_ZOOM`（下中 270×180 窗口，放大 1.56×）+
`FACE_CONFIRM`（64×64 精修）救回，代价是**每 3 次回调才成功 enroll 一次**。
`sdic_fd_scan` 在接管窗口内无框时返回 0，等于原厂在这一帧看不到任何脸——这是 M1 上机前必须实测确认的行为。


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

## F1 部署包（仓库内，未上机）

`deploy/` 是 **F1 形态**的完整载荷（`launcher=f1`、`target_root=/opt/usr/nx-ks/eyeaf`），
与 `_deliverables/portrait6-20261202` 的区别只在"生效判据"：

| 项 | 旧包（快照 / rescue） | F1 包 |
|---|---|---|
| 生效条件 | `$state/armed` 第一行的 boot_id ≠ 本次启动（快照恢复后的第一次启动） | `$state/enabled` 存在（安装器写入，删掉即下次启动回原厂） |
| bootmode / p9 swap 判据 | 要求 1/3 + 恢复场景 | 不判（冷启动也生效） |
| 回执 | `claim.arm` → `launch-claim`（O_EXCL，只能一次） | `launch.sh` 追加 `launch.log` |
| 保留的门 | App 指纹白名单 + `verify-payload.sh` 整包哈希 | 同 |

重新生成（**必须关掉 MSYS 路径转换**，否则 `/opt/usr/...` 会被改写成本机路径）：

```sh
MSYS_NO_PATHCONV=1 python contrib/nx500-eye-af/build_metol_bundle.py \
  --output metol-extensions/portrait6/deploy \
  --lib metol-extensions/portrait6/out/nxl-eye-af.so \
  --profile portrait6 --launcher f1 --target-root /opt/usr/nx-ks/eyeaf
```

安装（相机端，**未在本版验证**）：

```sh
sh /opt/usr/nx-ks/eyeaf-install.sh check     # 机型/app 指纹/载荷/unit 预检
sh /opt/usr/nx-ks/eyeaf-install.sh install   # 落 payload 到 p14 + unit ExecStart→launch.sh + enable
sh /opt/usr/nx-ks/eyeaf-install.sh disable   # 下次启动回原厂
sh /opt/usr/nx-ks/eyeaf-install.sh rollback  # 还原 unit
```

- 安装器改的是 unit 的 `ExecStart` 一行（备份在 `$STATE/unit.bak`），**不是** drop-in 的
  `Environment=LD_PRELOAD` —— 后者没在机身验证过，且绕不过 App 指纹闸。
- `deploy/nxl-eye-af.so` 被根 `.gitignore` 的 `*.so` 挡住，提交需 `git add -f`。
- 测试：`test_server/nxui/test_portrait6_deploy.py`（包结构/判据语义）、
  `test_eyeaf_install.py`（单元改写、幂等备份、开关、回滚、指纹闸）。

## 风险

- 改启动链（`ExecStart→launch.sh`），失败可黑屏；必须走 `SAFETY_REVIEW` 四道门 + 备份回退。
- **接管范围比 EYE28 深**：EYE28 只换 `CFaceDetection_Linux::FaceDetection` 1 个符号，portrait6 连
  `sdic_fd_find_run` / `sdic_fd_scan` 一起换（3 个）。后两个是原厂人脸扫描运行核，判错时坏的不是
  「人脸框不准」而是取景管线本身。
- 上游自己的 `validation.json` 写着 `"production_build_hardware_tested": false`，这个库上游也没在真机验收过。
- 单核 CPU：搜脸 + 眼检分帧执行，实测 CPU p95 需在真机复测。
- 与 A18 LUT 槽无直接冲突，但与取景回调时序强相关，需与 LUT 写入串行验证。
