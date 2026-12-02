# 0.4.1 独有功能迁移计划（2026-12-02）

> 上游：`NoireSchwarz/NX500_SRW_reprocessing_6.5K-oversampling` @ `v0.4.1-integrated`（`4c3b824`）
> 目标：把该整合包独有的 6 项能力并入 Metol，眼控 AF 采用 YuNet。
> 原则：**源码优先、守卫链不动、每期独立可回退**。

## 一、迁移矩阵

| # | 能力 | 上游形态 | 我们现状 | 接入点 | 里程碑 | 风险 |
|---|---|---|---|---|---|---|
| 1 | **Portrait6 眼控 AF**（YuNet） | `source/portrait6/` 全源码，编成 `nxl-eye-af.so`，`LD_PRELOAD` 注入 di-camera-app，替换 3 个 SDIC 符号 | `contrib/nx500-eye-af` 已有 v2.8+YuNet（32×32），产物 `nxl-eye-af-yunet.so`；`contrib/nx500-eye28` 有守卫链（未 armed） | 用 0.4.1 眼库替换 EYE28 眼库，守卫/回执/回滚保持 | **M1** | 改启动链，黑屏可回退；单核 CPU 占用 |
| 2 | 对焦相位保持 | `source/af-normal/`，`af_phase_hold.h`（120/150 ms）、盖镜头防抽动 | 无 | 与 1 同库或独立注入，需确认其构建产物形态（可执行/so） | **M2** | 改原厂 AF 时序，需暗光实测 |
| 3 | SRW 重显影 | `srw-*.sh` + `src/srw_*` + `nxl-album-register.arm` | `/mnt/mmc/nx-srwcap` 能力层（61 文件，`--status` 通）；缺相册注册与 UI | 接 `nxui` 的 SRW 页 + 现有 CAP 事务 | **M3** | 176 MiB CAP 与取景/LUT 串行互斥 |
| 4 | RVF 无线图传 | `src/wifi-server.c` + `wifi_rvf_*.inc` + `wireless/web/`；端口服务 + 原厂 RVF 会话 | `nx-rc`：8080 httpd、缩略图 CGI、web 相册（无触控对焦/参数回写） | 新建 `wifi-server` 进程与我们 `nx-rc` 并存或替换 | **M4** | 与原厂网络栈/热点状态机耦合；已知切拨盘卡死 |
| 5 | 图传保活 | `rvf-power-guard.sh`（借用原厂省电保护，退出归还） | 无（长连接被原厂息屏切断） | 随 4 一起接 | **M4** | 依赖原厂计时器接口 |
| 6 | Windows 首连工具 | `PC/NX500-Stock-RVF/`（3 文件，Python+CMD） | 无 | **已归档** `metol-extensions/rvf-pc/` | 完成 | 仅对原厂 RVF 有效；与 4 配套才有意义 |

## 二、本轮已完成

- `metol-extensions/portrait6/`：0.4.1 的 `portrait6`（含 3 组权重 892 KB）+ `af-normal` + `common` + `core` 源码入库，1.7 MB，附 `README.md` / `NOTICE.md`。
- `metol-extensions/rvf-pc/`：Windows 首连工具 3 文件入库（参考实现）。
- **工具链与依赖解阻塞**：Zig 0.13.0 落在 `E:/tools/zig/zig-windows-x86_64-0.13.0/`；机身 6 个 stock libs 已取回并入库
  `portrait6/stock-libs/`（1.87 MB，全部 `e_machine=ARM`）；`libcompiler_rt.a` 通过一次 `-shared` 链接触发生成。
- **M1 眼库构建成功**：`out/nxl-eye-af.so` 453,084 B / sha256 `105e71cb…88e1c4`，三个 SDIC 符号齐、
  `.ARM.exidx`@0x500 < `.rel.dyn`@0xf90（满足 NX500 加载器把 `DT_REL` 与 `DT_JMPREL` 合并 eager binding 的约束）。
  与上游成品 `f26a2621…` 逐节比对：`.rodata` 逐字节相同、三函数 size 相同，差异只在 compiler_rt。
- **真机只读验证（无写入）**：`LD_PRELOAD` + `busybox true` → rc=0；`probe.arm` 对上/下游两个库
  `dlopen(RTLD_NOW)` 均 `DLOPEN_OK`、3 符号全中、`missing=0`，符号地址与静态 vaddr 严格对应。
- **PC 侧回放全绿**：把生产 `.so` 原样装进 Unicorn 跑真实重定位/TLS/thunk，7 个用例 PASS、写审计干净；
  ARM 二进制与 x86-64 主机构建出**逐位相同的框**。见 `portrait6/README.md`「验证（PC 侧）」。
- 未修改任何现有运行路径，未向相机写入任何文件，**包内容与 1.15.10 一致**。

## 三、阻塞项

| 阻塞 | 影响 | 状态 |
|---|---|---|
| Zig 0.13.0 不在本机（原 `D:` 已删除） | 无法交叉编译 | **已解**：`E:/tools/zig/zig-windows-x86_64-0.13.0/zig.exe` |
| NX500 1.12 stock libs 缺 | 链接失败 | **已解**：`portrait6/stock-libs/`（6 个） |
| 相机离线 | 无法取库/真机验证 | **已解**：`.104` 在线，只读取库 |
| 上游哈希门 | 守卫链按 sha256 认库 | 待 M1 上机时重算 `verify-payload.sh` 清单 |
| **上机风险未消** | 接管 3 个 SDIC 符号，判错会打断取景 | 用户已明确「先不装入」（此前两次装入导致崩溃重装）；需先补真机 CPU p95 与小脸行为实测 |

## 四、分期与验收

### M1 眼控 AF（YuNet）

1. ~~构建 `nxl-eye-af.so`~~ —— **已完成**，参数见 `metol-extensions/portrait6/README.md`。
2. ~~ARM 回放~~ —— **已完成**（PC 侧 Unicorn 回放生产 `.so`，非机身）：7 用例 PASS，
   `enroll` 次数/顺序/分数/槽位、两趟 `sdic_fd_scan` 返回值、`write audit: clean` 全部对上。
3. ~~打包进 EYE28 载荷（替换眼库，不改 `prepare.sh` 逻辑），重算 `payload.sha256`~~ —— **已完成**，
   产出 `_deliverables/portrait6-20261202/`（24 文件，`sha256sum -c` 全 OK，profile=`portrait6`，
   库 `105e71cb…`，`verify-payload.sh` 重算为 `cce6bf33…`）。
4. 真机：`RESULT=PREPARED_NOT_ARMED` → 冷启动 → 人眼框覆盖单眼三张连拍。**未做**。

**已确认的行为契约（回放实测）**

| 场景 | `sdic_fd_scan` 首趟返回 | 原厂 scan 是否执行 | enroll |
|---|---|---|---|
| 门关（人脸检测关闭） | 0（转调原厂） | 是，2 次 | 0 |
| 门开，单脸 200 px | 6 | 否 | 1 框 × 6 |
| 门开，双脸 | 12 | 否 | 2 框 × 6 |
| 门开，无脸 / 脸太小 | 0 | 否 | 0 |
| 同一帧第二趟 scan | 0（`scope.enrolled` 去重） | 否 | 0 |

**新增风险（回放发现，上机前必须决策）**

- 96×64 头只在**脸高 ≳130 px** 时过阈值（0.25 归一化）；200 px 得 0.71、340 px 掉回 0.14。
- 脸小时靠 `FACE_ZOOM`(下中 270×180，放大 1.56×) → `FACE_CONFIRM`(64×64) 救回，**每 3 次回调才 enroll 一次**。
- 接管窗口内无框时 `sdic_fd_scan` 一律返回 0 ⇒ 原厂在这帧看到的是「零张脸」。也就是这个库把原厂的
  人脸检测**替换**掉而不是**增强**：只要模型没框，原厂框也不存在。M1 若上机，人脸 AF 的退化会先于改进出现。

**验收**：三张 JPEG 的原厂 AF 区域都落在同一只眼上；CPU p95 不高于现有 EYE28。

### M1 部署侧：布置可做，生效没有入口（12-02）

交付包 `_deliverables/portrait6-20261202/` 复用 `eye28-20261127` 的注入骨架，只换库与 verifier 哈希。
PC 侧在 WSL 的模拟机身上跑通 32 个用例（`test_server/extensions`，Windows 缺 symlink 权限会 skip，
所以必须用 WSL）：`prepare install` → `PREPARED_NOT_ARMED` + `BASELINE=t2`、二次 install 被拒、
`rollback` 干净回收、原厂 unit → `T2_NOT_WIRED`、guards install/withdraw/reinstall、自动回滚。

**卡点：`armed` 没有"只启用眼库"的写入入口。**

- `launch.sh::eligible()` 第一条就是 `$state/armed` 必须存在；没有就裸 `exec "$app"` 走原厂。
- 全仓唯一写 `armed` 的是 `20-guards/arm-rescue.sh --operator-ready`，它要求
  p9 的 md5 == `8a669a6a…`，写 `armed`+`capture-origin` 后**`systemctl rescue`** ——
  这套骨架里 **arm 与快照捕获是同一件事**。
- `contrib/nx500-eye-af/metol/README.md` 明写：*No such setup, write, rollback or uninstall
  implementation is provided. Do not create these proofs manually on a camera.*

⇒ 上机能做到第 3 步（核验），相机行为与装前完全一致；第 4 步要么走 `arm-rescue`（快照救援，
重资产），要么先补一个只写 `armed`/`capture-origin`、不碰 p9 的 `arm-pilot` 并连同 `claim.arm`
语义一起审。**在此之前不要手工造这两个文件。**

**当前机身前置**：11-28 实测 unit = `5f7824af`（原厂，无 `ExecStartPre`）⇒ 预检 `UNIT_PIN` 必 FAIL，
`prepare install` 必报 `T2_NOT_WIRED`。要装先跑 `/opt/usr/nx-ks/dicam/dicam_p5_install.sh` 回接 T2，
再**冷启动一次**让 `ExecStartPre` 真正生效。

### M2 相位保持

1. 确认 `af-normal/build.py` 产物形态（可执行 or 注入库）。
2. 与 M1 同批注入，暗光/盖镜头各 10 次半按。
3. **验收**：暗光静置 30 s 无全程粗扫；盖镜头 10 次无扫焦。

### M3 SRW 重显影

1. 接 `nx-srwcap` 现有 CAP 事务，补 `nxl-album-register` 等价物（写 JPEG + 缩略图 + 更新相册列表）。
2. `nxui` 加 SRW 页（三個动作：选原档 / 重显影 / 还原）。
3. **验收**：单张 SRW 从初始化到出片 < 90 s，相册可见，失败可整机回退。

### M4 RVF 图传 + 保活

1. 移植 `wifi-server` + 网页到 `nx-rc` 体系，先只做「相簿 + 5 GHz/2.4 GHz 热点」。
2. 再加触控对焦、参数回写、拍照后续流。
3. 保活随会话接入。
4. **验收**：手机浏览器连续取景 5 分钟跨过息屏/省电门限；半按退出后原厂计时恢复。

## 五、与现有架构的冲突

| 冲突 | 说明 | 处置 |
|---|---|---|
| A18 LUT 槽 | 与眼控无直接冲突，但与取景回调时序相关 | 写入期间禁 AF 注入回调，串行化 |
| 启动链 | M1/M2 需 `launch.sh` 接管 di-camera-app | 沿用 EYE28 的 `NXUI_FALLBACK`/双基线 unit 方案 |
| 蓝牙钩子 | 上游用 `/opt/usr/nx-lut-lite`，我们用 `/opt/usr/nx-ks` | 只搬代码，不搬安装链 |
| 菜单 | 上游全屏 720×480 自绘，我们 720×208 NXUI 双页签 | 只搬功能入口，不搬 UI |
