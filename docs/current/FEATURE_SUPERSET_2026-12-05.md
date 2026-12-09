# Lite × Metol 功能超集与「固件化 / 原厂 UI」落位（2026-12-05）

> 目的：为「把 Lite 与 Metol 的功能合并、做进固件、入口嵌入原厂 UI」这一决策先立功能底表。
> 来源：`README.md`（Metol 1.15.10）、Lite `release/0.4.1/CHANGELOG_zh.md` + `docs/CURRENT_STATUS.md`（0.4.0 R1）、
> `FEATURE_MATRIX_FULL_2026-10-11.md`、`CAMERA_MENU_ARCHITECTURE_2026-10-07.md`、
> `ONDEVICE_NATIVE_LABEL_RESULT_2026-10-16.md`、`M2_RECIPE_NAME_DESIGN_2026-10-16.md`、`DICAM_PATCH_INSTALL_PATHS_2026-10-12.md`。
> 本文只定表与落位，不含新实测。

## 0. 两列口径（先定，否则表没意义）

**固件化档位**

| 档 | 含义 | 回滚 | 现状 |
|---|---|---|---|
| **F0** | 纯用户态：SD 卡 → 同步 `/opt/usr/nx-ks/` → 蓝牙钩子拉 `init.sh` | 卸载脚本 | ★ 当前 Metol / Lite 都是这档 |
| **F1** | 预置进 p14 + 原生 systemd 钩子（不依赖手动开蓝牙，不需 SD 首装） | 删 p14 目录 + 撤 unit | 未做（`t2_premount.sh` 已证明 unit 级钩子可用） |
| **F2** | 打进 SLP 镜像，刷机即带；**LUT/gamma 开机即生效** | 重刷官方 | Lite R1 走过（hib_post + 快照），**代价是软砖** |
| **F3** | 进 p7/RTOS（只有曲线、参数、登记表；p7 无 UI） | 写回 p7 备份 | A2 补丁是唯一先例 |

**原厂 UI 嵌入档位**

| 档 | 手段 | 成本 / 证据 |
|---|---|---|
| **U0** | 无入口（SSH / 按键脚本） | — |
| **U1** | 复用原厂既有选择器：图片向导 CUSTOM1-3、SmartPanel、I-Fn | 低；`ONDEVICE_NATIVE_LABEL` 已证明 CUSTOM1 名可运行时改 |
| **U2** | 改 `.mo` 文案 + 单点行为（bin 补丁） | 中；`.mo` 追加式替换已 5 重验证，`c2` 补丁有成品 |
| **U3** | 新增菜单项 / 菜单页 | ★ 极高：菜单树**编译期固定**，每级一个 State 类；`FEATURE_MATRIX` X05 已判「技术上能、成本极高」 |
| **U4** | 改 `.edj` 主题（只改外观） | 低；资源文件独立可解 |

## 1. 功能超集（47 项，按域）

来源列：**M** = Metol 独有或更强，**L** = Lite 独有或更强，**M/L** = 两家同源。

### A. 色彩 / 显影（10）

| # | 功能 | 源 | 当前载体 | 固件化 | UI | 备注 |
|---|---|---|---|---|---|---|
| A1 | 3D LUT 换表（19712B / A18 / 四登记表） | M/L | `lut.sh` + `nx_lutload.arm` | **F2 才有价值** | U1/U3 | ★ 断电回原状；「开机即生效」只能靠 F2 |
| A2 | LUT 库管理 / 收藏 / 混合 / 强度 | M | `lut.sh` | F1 | 面板 | 名字上限 12 字符 |
| A3 | 双输入域（标准 ⇄ V-Log） | M | 页签二次点击换域 | F1 | 面板 | 只重读清单，不写 A18 |
| A4 | 录像 LUT（首帧带表） | M | `lut_video.sh` 监视器 | F1 | 无 | 4 分钟实测 |
| A5 | FilmLab 79 条配方（PW 七维） | M | `filmlab.sh` + recipes.json | F1 | **U1 三槽** | 槽位只有 3 个可见 |
| A6 | PW 七维外部直推 | M | `pwfast.arm` / A2 | F3（A2） | U1 | 官方固件下 R/G/B/HUE 需机身确认一次 |
| A7 | V-Log / Log117 gamma | M/L | `vlog.sh` + `$D/gamma/` | F1→F3 | U2 | 两家同一条 gamma，**只能留一套** |
| A8 | 内置色彩 4 档 | M | 3DLUT `+0x0c` | F3 | U0 | 缺生效判据 |
| A9 | SRW 重显影 | **L** | Lite 模块 | **不可常驻** | U0 | 需 176MiB CAP，与取景/录像/LUT 全互斥 |
| A10 | 6.5K 全宽超采 | M/L | `nxvideo.sh full` | F3 | U0 | 研究态，掉帧未解 |

### B. 视频（6）

| # | 功能 | 源 | 载体 | 固件化 | UI |
|---|---|---|---|---|---|
| B1 | 全宽 UHD24 / 2.5K / 裁切80% | M/L | `nxvideo.sh` | F1 | 菜单页 |
| B2 | 分辨率映射 8 项（UHD/DC/VGA） | M | 上游 | F1 | 菜单页 |
| B3 | 码率五档 | M | `br_*.sh` | F1 | 菜单页 |
| B4 | 批量录制 | M | `brec.sh` | F1 | 菜单页 |
| B5 | 解除录像时限 | M | `prefman 0xc2d9=1` | F1→F3 | 菜单项 |
| B6 | 10bit / HEVC 高位深 | — | — | ⛔ 死路 | — |

### C. 对焦（5）

| # | 功能 | 源 | 载体 | 固件化 | UI |
|---|---|---|---|---|---|
| C1 | Portrait6 YuNet 眼 AF | **L**（M 待上机） | 替换原厂人脸通道 | F2（需 unit + 快照） | **U2/U3**（接管原厂 AF） |
| C2 | 相位保持 / 防静置抽动 | **L** | 同上 | F2 | U0（自动生效） |
| C3 | 对焦堆栈 | M | `fstack.sh` | F1 | 菜单页 |
| C4 | 对焦按钮存/回位 | M | `EV_UP.sh` | F1 | 菜单页 |
| C5 | 对焦速度 1-255 | M | `fpspeed.sh` | F1 | 菜单页 |

### D. 拍摄辅助（6）

| # | 功能 | 源 | 载体 | 固件化 | UI |
|---|---|---|---|---|---|
| D1 | HDR 五档连拍 | M | `1HDR.sh` | F1 | 菜单页 |
| D2 | 变焦爆发 | M | `zoomzoom.sh` | F1 | 菜单页 |
| D3 | 延时 / 唤醒延时 / 渐变曝光 | M | `wakelapse.sh` `ramping.sh` | F1 | 菜单页 |
| D4 | 静音快门 | M | `rolling_shutter.sh` | F1 | 菜单项 |
| D5 | 无镜头释放 | M | `prefman 0xc2dd=1` | F1→F3 | 菜单项 |
| D6 | 开机重新对焦 | M | `refocus.sh` | F1 | 菜单项 |

### E. 传输 / 远程（7）

| # | 功能 | 源 | 载体 | 固件化 | UI |
|---|---|---|---|---|---|
| E1 | Web 相册（实时目录 + 缩略图） | M | `nx-rc.sh` + 8080 CGI | F1 | 菜单项 |
| E2 | 缩略图预热 | M | `/cgi-bin/prewarm` | F1 | 无 |
| E3 | 网页遥控 + 图传续流 | **L** | Lite 模块 | F1 | **U2**（占原厂图传入口） |
| E4 | 相机热点 5G/2.4G | M | `nxhost.sh` | F1 | 菜单页 |
| E5 | 5G 局域网（STA） | M | 频段使能字 | F1→F2 | 菜单项（实验） |
| E6 | WiFi push 部署 | M | `/push` | 与 F2 冲突 | 无 |
| E7 | 远程保存 | M | `rem.sh` | F1 | 菜单项 |

### F. 系统 / 运维（8）

| # | 功能 | 源 | 载体 | 固件化 | UI |
|---|---|---|---|---|---|
| F1 | SSH（dropbear 22） | M | `init.sh` 自启 | F1 应改原生 unit | 菜单行 |
| F2 | IP 显示 + 一键连接 | M | `gen_menu.sh` 动态 | F1 | 菜单行 |
| F3 | 卸载 | M | `uninstall.sh` | F2 需重设计 | 二级页 |
| F4 | 日志 / pwrlog | M | SD 落盘 | F1 | 无 |
| F5 | 16 键映射 | M | `EV_*.sh` + keys.conf | F1 | 无 |
| F6 | 休眠 | M | `hibernate.sh` | 保持 | 菜单项 |
| F7 | 配置文件存/取 | M | `FullSave.sh` | F1 | 菜单页 |
| F8 | 快照 / 快启重建 | **L** | `hib_post` + 150MiB 快照 | **F2**（软砖源） | U0 |

### G. UI / 入口（5）

| # | 项 | 源 | 现状 | 判断 |
|---|---|---|---|---|
| G1 | NXUI 自绘面板（720×208） | M | 已上机 | 长期是「非原厂」的那一层 |
| G2 | Lite 半屏 LUT 菜单 | L | 已上机 | 与 G1 重复，合并后应删一套 |
| G3 | 原厂 CUSTOM1-3 改名 | M | **真机验证**（11B 内存改写 + 已还原） | ★ 唯一的「真·原厂入口」 |
| G4 | 原厂菜单项文案改 | M | `.mo` 追加式替换 5 重验证；P5 投递失败过 | 可用，但投递链要重做 |
| G5 | 原厂新增菜单页 | 双方都未做 | — | U3，不建议 |

## 2. 落位结论

1. **能嵌原厂的只有入口，不是面板。** 原厂菜单树编译期固定，86 张 LUT 不可能进原厂滚轮列表
   （`FEATURE_MATRIX` G-6：图片向导只有 3 个可见自定义槽）。凡「列表 / 滚动 / 长页」类，仍需要一块自绘层。
2. **两家 UI 合并只能留一套。** NXUI（全屏 720×208）与 Lite 半屏菜单功能重叠（LUT 列表、A/B 混合、OK 装载），
   合并后保留一套即可，另一套是维护负担。
3. **固件化的真实收益只有两条**：① 断电后 LUT/曲线仍生效；② 首装不需 SD 卡、不依赖手动开蓝牙。
   功能本身不会因为进固件而变强。
4. **Lite 已经踩过 F2。** R1 用 `hib_post` + 150MiB 快照重建，读的是原厂快启路径，软砖反馈就来自这里
   （本仓 `EYE28` 两次装入崩溃重装同源）。F2 不是「更彻底的 F1」，是另一类风险。
5. **互斥清单必须先写死**：V-Log(gamma) × LUT(A18) × SRW(176MiB CAP) × 录像，四者串行；
   Portrait6 接管 `sdic_fd_scan` 是**替换**不是增强，上机后「人脸 AF 退化」会先于「改进」出现。

## 3. 建议执行序

| 阶段 | 内容 | 判据 |
|---|---|---|
| P0 | 定互斥表 + 定删哪套 UI + 定 SRW 是否并入 | 一张表，两条裁决 |
| P1 | **F1**：p14 预置 + 原生 systemd 钩子（替换蓝牙钩子） | 冷启动两次，`init.sh` 由 unit 拉起；SD 卡不在也能起 |
| P2 | **U1**：CUSTOM1-3 名 → 三条默认配方；选中即应用 | 目视 + `filmlab.sh check` 7/7 |
| P3 | **U2**：原厂图传入口接 Lite 遥控；V-Log 菜单文案 | 原厂入口可达 + 回退可用 |
| P4 | **F2**：SLP 预置 + 开机灌 A18 | 断电重启后取景即带表（当前唯一未解的能力） |

> P4 的技术难点已明确：`nx_lutload` 靠等 `CORE RSZ_OUT1_EOF`（取景帧）对齐 DMA；
> 开机灌表时 `di-camera-app` 尚未取景 ⇒ 帧事件不来。要么在 unit 里等 App 起来后再灌，
> 要么走 p7 自己的 Load 路径 —— 这是 F2 的真正工作量所在，不是打包。

---

## 4. 定稿（2026-12-05 裁决）

**范围**：F1 档；A（不含 SRW）+ B + C + D + E（接原厂图传控件）+ F；自绘层只保留 **NXUI**。

| 裁决 | 内容 | 影响 |
|---|---|---|
| 固件化档 | **F1**：p14 预置 + 原生 systemd 钩子 | ★ 不抗刷机（钩子在 rootfs，刷官方固件被覆盖，p14 内容仍在，重装钩子即恢复） |
| 域 | A1–A8、A10（研究态不入批次）、B1–B5、C1–C5、D1–D6、E1–E7、F1–F7 | 共 41 项入批次 |
| 排除 | **A9 SRW**、**F8 快照重建**、B6 10bit | 前两项都是 F2 机制与独占资源，与 F1 前提冲突 |
| UI | **NXUI 唯一自绘层**；Lite 半屏菜单不并入 | 图传选择页改为 NXUI 的一个层，后端复用 Lite `wifi.sh` |

**移植清单（L → M）**

| 块 | 来源件 | 处理 |
|---|---|---|
| C1/C2 Portrait6 眼 AF + 相位保持 | `metol-extensions/portrait6/`（已有 PC 侧产物 `nxl-eye-af.so` 105e71cb） | ★ 装入链要重做，见 §5 |
| E3 网页遥控 + 图传续流 | Lite `base/nx-lut-lite/src/{menu_wifi.inc,wifi_rvf_*.inc,wifi_radio/ap_launch.h}` | UI 改挂 NXUI 层；`ap_launch` 的 bind 覆盖 AP daemon 技巧直接复用 |
| A7 Log117 | 两家同源（`metol-extensions/log117/` 已在 Metol 包内） | 保留一套，删 Lite 重复副本 |

**F1 钩子设计（替换现状蓝牙 wrapper）**

现状：`install.sh` 把 `/usr/sbin/bluetoothd` 换成一个跑 `init.sh` 的包装脚本 ⇒ 必须手动开一次蓝牙；刷固件连 wrapper 一起被覆盖。

```
改法（P5 已验证可注入 ExecStartPre）：
di-camera-app.service  [Service] 段加一行
  ExecStartPre=-/opt/usr/nx-ks/dicam/t2_premount.sh
  ExecStartPre=-/opt/usr/nx-ks/init.sh
判据：冷启动两次，不插 SD 卡、不开蓝牙，`st app` 与 dropbear 22 均在；
      取景正常（init.sh 的 HIB=a / EVAS_* 只作用于 keyscan 与 shell 子进程）
```

- ★ **耦合警告**：改 unit 会改变其 md5。现有两个基线是 `5f7824af`（原厂 321B）/ `ac1bab44`（原厂+t2_premount 371B，EYE28 与 Portrait6 守卫的安装前置）。F1 一旦加第二行就产生第三种基线 ⇒ `eye28 guards` / `portrait6` 的白名单必须同步更新，否则 install 直接拒。
- 蓝牙 wrapper 在 F1 下应**回退为原厂 bluetoothd**（`uninstall.sh` 已有恢复逻辑），避免双钩子。

## 5. F1 下 Portrait6 的装入问题（必须先解）

`portrait6` 复用的是 EYE28 骨架，其生效条件是 `launch.sh::eligible()` 成立，而 `armed` 的唯一写入者是 `arm-rescue.sh --operator-ready`（要 p9 md5 + `systemctl rescue`）⇒ **arm = 快照捕获**，本质是 F2 机制。

F1 下没有这条入口。可选三条：

| 路 | 做法 | 风险 |
|---|---|---|
| a | `.so` 走 t2_premount 注入 + 自建 eligibility（preload 文件在位 + sha256 指纹 + unit 前置），不用 `armed` | 新安全模型，需实机验证；失手 = App 起不来（画面黑） |
| b | 保留 `armed` 语义但由 F1 钩子代写状态（伪造 armed） | ⛔ 违背 README 明写的「不要手工造 armed」 |
| c | C1/C2 推迟到 P4/F2 一起做 | 最保守，C 域本期只剩 C3–C5 |

建议 **a**：premount 已经证明「文件不在 = 条件语义静默跳过」这条路可回退；把 `armed` 换成「`.so` + `.sig` 双件在位且 sha256 匹配」是同一类判据，且不需要 rescue。

## 6. 待办（P1 第一批）

1. unit 注入脚本：`dicam_p5_install.sh` 扩为「双 ExecStartPre」，并同步更新 guards 白名单。
2. `uninstall.sh` 增「恢复原厂 bluetoothd」分支（F1 后 wrapper 不应存在）。
3. NXUI 加 `wifi` 层：复用 Lite `wifi.sh` 后端，只写渲染与输入租约。
4. Portrait6 装入方案 a 的离线验证（QEMU + Unicorn 已有 `tests/replay_so.py` 基础）。

## 7. 迁移完成度（2026-12-06）

| 块 | 状态 | 落点 |
|---|---|---|
| A1–A8（LUT/FilmLab/V-Log） | ✅ 本仓原有 | `scripts/lut.sh` `filmlab.sh` `vlog.sh` |
| A7 Log117 | ✅ 已迁（两家同源，只留一套） | `metol-extensions/log117/` |
| B 视频（B1–B5） | ✅ 本仓原有 | `nxvideo.sh` `br_*` `brec.sh` |
| C3–C5 对焦辅助 | ✅ 本仓原有 | `fstack.sh` `fpswitch` 等 |
| **C1/C2 Portrait6 眼 AF** | 🟡 **载荷已 F1 化并入仓**，未上机 | `metol-extensions/portrait6/deploy/` + `scripts/eyeaf-install.sh` |
| D 拍摄辅助 | ✅ 本仓原有 | `1HDR.sh` `zoomzoom.sh` `wakelapse.sh` 等 |
| **E3 图传/网页遥控** | 🟡 **载荷 + 会话入口 + 安装器 + NXUI 入口就绪**，未上机 | `metol-extensions/rvf041/` + `scripts/nxwifi-rvf*.sh` + `nxui.c` 的 `rvf:` 伪命令 |
| E1/E2/E4–E7 传输 | ✅ 本仓原有 | `nx-rc.sh` `nxwifi.sh` 等 |
| F 系统运维 | ✅ 本仓原有（F8 快照除外） | `init.sh` `ssh_hint.sh` `uninstall.sh` |
| UI | 🟡 NXUI 唯一；图传入口已加（`rvf:start` / `rvf:stop` / `rvf:status`），未上机 | `scripts/nxui.sh` + `test_server/nxui/nxui.c` |

**剩下两件，都需要机身**：

1. NXUI 的图传入口**已接**（`rvf:start|stop|status`，8 项源码契约测试），三条交互的落点见
   `RVF041_INTEGRATION_2026-12-06.md` §5；剩实机确认预检能否过、原厂按键是否恢复。
2. Portrait6 实机装入与眼 AF 对照（小脸 / 侧脸 / 无脸回退 / 取景流畅度）。

**离线侧已收口**：RVF 契约比对、rvf 入口/安装器（23 项测试）、Portrait6 F1 包与安装器（19 项测试）、
无卡存储与内部库（本批 79 项），加上 NXUI 图传入口 8 项 —— 全量 **146 项**通过。

## 8. 分层裁决（2026-12-06 追加）：骨架进镜像，数据留 SD

> 前提修正：NX500 的 1.12 是**最终固件**，厂家不再更新 ⇒「镜像要跟着官方固件重做」这条成本不成立。
> 因此采纳「一次性固化」，但**只固化启动骨架，不固化功能数据**。

| 层 | 放什么 | 改动频率 | 生效方式 |
|---|---|---|---|
| **p10 rootfs（只读）** | `di-camera-app.service`（ExecStart 指向启动器）、`/usr/local/lib/nx-eye-af/{nxl-eye-af.so, launch.sh, verify-payload.sh, LICENSE}`、keyscan / dropbear / NXUI 的拉起逻辑 | 一年不到一次 | 刷机 |
| **p14（可写）** | `/opt/usr/nx-ks/eyeaf/enabled` 开关、LUT 库、FilmLab 配方、rvf041 载荷、日志、用户配置 | 每周 | 插卡 / WiFi push |
| **SD（外置）** | LUT 库母本、配方备份、导入导出、大日志 | 随时 | 直接改卡 |

**为什么开关必须留在 p14**：`.so` 在只读盘里无法删除，如果"停用"也要刷机，这库一旦出问题就没有
远程退路。`launch.sh`（在 p10）每次启动读 `enabled`（在 p14），删掉文件即回原厂——故障解除路径与 F1 相同。

**体积核算（p10 剩 22 MB）**

| 组件 | 体积 |
|---|---|
| busybox | 917 KB |
| keyscan | 603 KB |
| dropbear | 549 KB |
| nxui.arm | 492 KB |
| 眼库 + launch + verify | 456 KB |
| rvf041 bin + wireless（若也进） | 712 KB |
| **合计** | **≈ 3.7 MB** |

⇒ **不需要扩 rootfs**。p10 分区 1024 MB、文件系统 507 MB 的差额留作以后余量，不动分区表。

**代价（必须写清）**：眼库一旦进 p10，**换版本就要刷机**。所以顺序是
「F1 上机验证眼 AF → 定稿 → 搬进 p10」；验证期仍在 p14，改一版几秒钟。

**风险差异（比 F1 高的一处）**：`launch.sh` 在 p10 里写坏，不能远程改，只能重刷或 SD 卡救。
因此打包前必须 QEMU 跑过（`test_server/dicam/qemu_eyeaf_install.sh`），且保留官方 Recovery 卡。
