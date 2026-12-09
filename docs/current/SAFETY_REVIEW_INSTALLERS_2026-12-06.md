# 安装器安全审查：eyeaf（Portrait6）与 nxwifi-rvf（图传）（2026-12-06）

> 对象：`scripts/eyeaf-install.sh`、`scripts/eyeaf-rescue.sh`、`scripts/nxwifi-rvf-install.sh`、
> `metol-extensions/portrait6/deploy/launch.sh`。全部**未上机**，本审查基于代码与仓库内实机记录。

## 0. 结论

| 问题 | 判断 |
|---|---|
| 会不会变砖（开不了机 / 进不了系统） | **不触碰砖区**：不写 bootloader、p7、p10 镜像、分区表、SLP。但**会写 rootfs 上的 unit**，写坏且没有 SD 救援时，表现是黑屏 + 失联 |
| 最坏后果是什么 | **黑屏**：`di-camera-app` 起不来，取景与原生菜单全无，但系统仍在跑 |
| 黑屏后能不能救 | 能，但**必须**有 SD 救援包（`recovery/`）。SSH 靠蓝牙钩子拉起，App 黑屏时开不了蓝牙 ⇒ 远程通道会先失效 |
| 绝对结论的边界 | 「冷启动必读磁盘」成立；但**休眠恢复**路径有实机前例显示不采用新配置（10-16 P5）。所以改完必须**正常关机再开机**验证，不能只看 `systemctl show` |

## 1. 触碰面

| 安装器 | 写什么 | 所在分区 | 可否回滚 |
|---|---|---|---|
| `eyeaf-install.sh` | `di-camera-app.service` 的 **ExecStart 一行**；同目录 `*.eyeaf.bak`；`/opt/usr/nx-ks/eyeaf/*` | rootfs + p14 | 是（`rollback` / `eyeaf-rescue.sh`） |
| `nxwifi-rvf-install.sh` | `/opt/usr/nx-lut-lite/{bin,wireless,process.sh,wifi.sh,data}`；`.replaced/*` | p14 | 是（`rollback`） |

**不碰**：p7（RTOS 镜像）、p9（swap/休眠）、p10（rootfs 镜像源）、SLP 十段、bootloader、
`/usr/sbin/bluetoothd`（那是既有 Metol 安装器的事，不在本批）。

## 2. 风险矩阵

| # | 场景 | 最坏结果 | 概率 | 现状 |
|---|---|---|---|---|
| R1 | unit 被写坏（脚本 bug / 断电 / 磁盘满） | App 不起 = 黑屏 | 低 | 已防：只有一行 ExecStart 被改；`.eyeaf.bak` 同分区；`systemctl show` 读回；失败自动 `unit_restore` |
| R2 | `rm -f` 与 `mv` 之间断电 | unit 文件缺失 | 低 | 已防：`unit_reinstate` 用同分区副本补回；恢复路径用覆盖写（文件始终存在） |
| R3 | `LD_PRELOAD` 的 `.so` 崩溃 | 黑屏 | 中 | 可救：删 `$STATE/enabled` 即回原厂；`launch.sh` 自身有 `verify-payload.sh` 与 App 指纹闸 |
| R4 | rootfs 被留在 rw | 掉电时文件系统不一致 | 低 | 已修：`rw_on/rw_off` 包裹，**所有**失败分支都释放 |
| R5 | unit 原本指向的不是原厂 App（如 c2 补丁体/包装脚本） | 实际启动目标漂移 | 低 | 已防：`bin` 必须逐字等于 `/usr/apps/com.samsung.di-camera-app/bin/di-camera-app`，否则拒绝 |
| R6 | 与已装 EYE28 guards 冲突 | 守卫报警/回滚 | 低 | 已核实：guards 不做持续 unit 哈希校验；只有 `arm-rescue.sh`（快照捕获）才查 launcher 路径，F1 不走那条链 |
| R7 | **rvf041 被旧 `nxwifi.sh` 覆盖回旧版** | 图传退回旧能力（不黑屏、不砖） | **高** | **未修**，见 §4 |
| R8 | rvf 替换后立刻做 5G 操作 | 无线栈重载失败 ⇒ 断网 | 中 | 安装器不启服务；建议替换后先确认 SSH 仍活，再做热点 |

`systemctl show` 能证明"磁盘上的 unit 被 PID 1 解析到了"，**不能**证明下次冷启动一定按新配置执行
（10-16 的 P5 实机失败就是"磁盘改了、恢复后仍用旧内存态"）。冷启动必读磁盘，风险主要落在
"休眠恢复"路径上——而 F1 的 `launch.sh` 不依赖 `armed`/boot_id，恢复后同样会注入，这一点与原包不同。

## 3. 已加的安全闸（本轮改动）

| 闸 | 位置 | 失败表现 |
|---|---|---|
| 载荷整包哈希 + App 指纹 | `payload_ok` / `app_ok` | `PAYLOAD_INVALID` / `APP_NOT_PINNED`，**不改 unit** |
| 无远程救援通道拒绝安装 | `ssh_alive` | `NO_REMOTE_RESCUE_PATH` |
| unit 目标硬校验 | `unit_point_to_launcher` 前置 | `UNIT_PATCH_FAILED` |
| 新 unit 结构校验 | `[Service]` 段 + 单条 `ExecStart` | `UNIT_PATCH_FAILED` |
| 读回校验 + 自动回滚 | `unit_verify` | `UNIT_PATCH_FAILED` 且 unit 已还原 |
| rootfs rw 必释放 | `rw_on` / `rw_off` | 无失败分支漏 remount |
| 同分区 + p14 双备份 | `*.eyeaf.bak` / `unit.bak` | — |
| 离线自救 | `eyeaf-rescue.sh`（不依赖 App / 网络） | `NO_VALID_CANDIDATE` 时不动任何文件 |

测试：`test_eyeaf_install.py` 14 项 + `test_eyeaf_rescue.py` 7 项 + `test_portrait6_deploy.py` 8 项，
覆盖"无 SSH 拒绝""读回失败回滚""unit 指向别处拒绝""候选含 launch.sh 拒绝"。

## 4. 已修：rvf 的"降级覆盖"

`scripts/nx-rc/wifi/nxwifi.sh::ensure_nxl_layout` 会比较 `$D/bin/nxl-wifi-*` 与
`/opt/usr/nx-lut-lite/bin/nxl-wifi-*` 的 sha，不同就用**脚本自带版本**覆盖。

原实现只认旧版哈希，于是：`nxwifi-rvf-install.sh install` 之后，用户只要点一次
「相机热点」，`/opt/usr/nx-lut-lite` 里的新版就会被旧版打回，图传能力随之消失。
**不是砖，是静默功能回退**，且从现象看不出原因。

**修法 B 已落地**（改动最小，不动旧热点二进制）：`nxl_install_one` 增加 `alt` 哈希白名单，
目标文件已是 0.4.1 版则直接跳过：

```
NXL_ALT_SERVER=206fea60…   NXL_ALT_RADIO=88bd1ac3…
```

仍需实机复验的是"旧热点在 0.4.1 二进制下照常工作"（契约超集只覆盖静态面）。
替换后立即做的检测（只读）：

```sh
BB=/opt/usr/nx-ks/busybox
$BB sha256sum /opt/usr/nx-lut-lite/bin/nxl-wifi-server   # 期望 206fea60…
$BB sha256sum /opt/usr/nx-lut-lite/bin/nxl-wifi-radio    # 期望 88bd1ac3…
```

出现 `3be9431d…` / `4b10b8bd…` 就是被打回旧版了，重跑 `nxwifi-rvf-install.sh install` 即可。

## 5. 上机前检查清单（按顺序，全只读）

```sh
BB=/opt/usr/nx-ks/busybox
$BB pidof dropbear                      # 必须有，否则拒绝安装（NO_REMOTE_RESCUE_PATH）
$BB sha256sum /usr/lib/systemd/system/di-camera-app.service   # 5f7824af… / ac1bab44… 之外要人工确认
$BB df -k / /opt/usr                    # rootfs 与 p14 都要有写入空间
$BB sha256sum /usr/apps/com.samsung.di-camera-app/bin/di-camera-app   # 必须在 55dcc781/ec395123
sh /opt/usr/nx-ks/eyeaf-install.sh check
```

安装时**手边保留**三样：`$UNIT.eyeaf.bak` 的路径、`eyeaf-rescue.sh` 的路径、官方 1.12 固件卡。

## 6. 三级自救

| 级 | 触发条件 | 动作 |
|---|---|---|
| L1 | SSH 仍通 | `sh /opt/usr/nx-ks/eyeaf-rescue.sh restore`（或 `eyeaf-install.sh rollback`） |
| L2 | SSH 不通、SD 卡可插 | 插含 `info.tg` + `nx_cs.adj` + `install.sh` 的卡 → dfmsd 触发（**不依赖 App**）→ 跑 `eyeaf-rescue.sh restore` |
| L3 | 以上都不行 | 官方 `nx500.bin` 放干净 FAT32 卡根 → 后屏翻到自拍位 → **MOBILE + AEL + 全按快门** 开机 → 长按快门刷机 |

L2 是这套改动真正的保险：`dfmsd` 扫描 SD 卡是独立守护进程，App 黑屏不影响它。
L3 只在 p10/rootfs 真的坏了才需要——而本批改动碰不到那些分区。

## 7. 2026-12-06 实机只读复查（192.168.0.107，未写入任何文件）

| 检查项 | 实测 | 判定 |
|---|---|---|
| 固件 / 机型 | `NX500` / `1.12` | 支持 |
| `di-camera-app.service` | `5f7824af…`（321 B 原厂基线，**T2 未接**） | 我们的安装器正是要求这一形态 |
| `ExecStart` | `/usr/apps/com.samsung.di-camera-app/bin/di-camera-app` | 与硬校验逐字一致 ✓ |
| App 指纹 | `55dcc781…`（原厂体） | 在白名单内 ✓ |
| `hib_post.service` | `ExecStart=/bin/sh -c "/sbin/swapoff -a"`（原厂） | 未被任何唤醒机制改过 |
| drop-in 目录 | 不存在 | 无隐藏环境注入 |
| `*eye*` unit | 不存在 | 无眼库残留 |
| `/usr/local/lib/nx-eye-af`、`/opt/usr/nx-ks/eyeaf` | 都不存在 | 从未装过 |
| nx-on-wake 类残留 | 无（`find /etc/systemd /opt/usr/nx-ks -iname "*wake*"` 只命中上游 `wakelapse.sh`） | **没有 nx-on-wake** |
| `auto/` 开机自跑 | 只有 `a_init.sh`（码率） | 无异常自启 |
| `bluetoothd` | 79 B wrapper + 332 KB `.orig` | 已过首次装机，日常走增量分支 |
| 根挂载 | `rootfs / rw`（initramfs 记录）+ `/dev/root / ext4 ro` | 有效根是 ro，remount 语义与脚本一致 |
| 根分区余量 | `/dev/root` **96% 满，剩 22 MB** | 写 unit（<1 KB）+ 同分区 bak 无碍；**别在 rootfs 上放大文件** |

**关于 nx-on-wake 的砖因**：它要做的是"休眠唤醒后仍让 mod 生效"，实现上必然碰休眠链
（`hib_post` / 快照 / p9 swap）。任何一环写坏，结果就是"能开机但唤不醒"或"卡在恢复"，
表现与砖相同。**本方案完全不碰这条链**：F1 的 `launch.sh` 删除 `armed`/`boot_id` 判据后，
休眠恢复时 App 进程并不重新 exec（LD_PRELOAD 的库已在进程内存里），本来就不需要 resume gate。

**因此 F1 包已剔除三个休眠链组件**（`wake.sh` / `nx-eye-resume.service` / `claim.arm`）：
包里现在只有 `nxl-eye-af.so`、`launch.sh`、`verify-payload.sh`、`manifest.json`、许可证两份。
少一个组件就少一个能被误 `systemctl enable` 的入口。

## 8. 本轮新增的两道闸（针对"黑屏"这一唯一实质风险）

| 闸 | 理由 |
|---|---|
| 改 unit 前 `sh -n "$STATE/launch.sh"` | unit 一旦指向语法坏的脚本，冷启动直接黑屏；语法检查比哈希更直接 |
| 先落 payload → `verify-payload.sh` → 再改 unit | 保证"unit 指向的文件此刻确实存在且哈希正确"，不存在"指过去但文件没到"的窗口 |
| payload 黑名单：`wake.sh` / `nx-eye-resume.service` / `claim.arm` / `resume.sh` | 旧包误带休眠链入口时也不落进 state。F1 不需要其中任何一个，留着只会给以后误 `enable` 留入口 |

`launch.sh` 结构上还有最后一道兜底：任何判据不成立都 `exec "$app" "$@"` 回原厂，
所以"眼库出问题"本身不会黑屏——只有"启动器不可解析/不存在"才会。

## 9. QEMU 用户态实跑（2026-12-06，非宿主近似）

用相机版 ARM BusyBox（349 个 applet）真实执行两个安装器，不是宿主 `sh` 的近似：

| 脚本 | 断言 | 结果 |
|---|---|---|
| `test_server/dicam/qemu_eyeaf_install.sh` | 18 项：check / install / 参数保留 / 单条 ExecStart / 同分区备份 / enabled / 载荷落地 / 幂等 / status / disable / enable / rescue 还原 / 坏启动器拒绝且 unit 不动 | **PASS** |
| `test_server/dicam/qemu_rvf_install.sh` | 16 项：脱敏、窗口校验、活 owner 冲突、锁占用、stop 回读、安装器 check/install/status/rollback、旧二进制备份、篡改拒绝 | **PASS** |

这一轮覆盖了宿主测试覆盖不到的东西：`awk` 多行 unit 改写、`grep -c … | head -1` 的返回码、
`flock` 描述符语义、`sha256sum` 输出格式、`cp/mv/chmod` 在 ash 下的行为，全部按相机 BusyBox 跑。

**仍然没验的**：真 systemd 对 unit 的解析、`mount -o remount,rw /` 的真实语义、断电一致性、
DMA 与取景帧时序。测试里 `NX_EYEAF_NO_REMOUNT=1`、`NX_EYEAF_NO_RELOAD=1` 都是打开的。

环境前置与撤销方法见 `test_server/dicam/README_QEMU_INSTALLERS.md`（只在 WSL 加了一个
`/lib/ld-linux.so.3` 符号链接 + 一个 applet 目录，不碰相机）。

## 10. 第三方复查（2026-12-06 13:49）与修复

九项 P1 全部**成立**，其中六项在真实机上会直接导致安装失败。逐条修复：

| # | 问题 | 修复 | 验证 |
|---|---|---|---|
| 1 | `.eyeaf.bak` 在 `rw_on` **之前**写同目录，只读 rootfs 上必然失败 | 备份挪到 `rw_on` 之后；且只在首次创建（避免把已改过的 unit 当原厂备份） | 新增顺序测试：假 `mount` 在 `remount,rw` 时刻检查 bak 是否已存在 |
| 2 | `systemctl show` 在 `daemon-reload` **之前**，PID 1 仍持旧配置 ⇒ 正常安装被判失败并回滚 | `reload` 移入 `unit_point_to_launcher`，`unit_verify` 在其后 | 新增顺序测试：假 `systemctl` 只在 reload 后返回新行 |
| 3 | 默认载荷路径 `/opt/usr/nx-ks/metol-extensions/...` 无投递链 | `install.sh` 全量与增量两个分支都加 `cp -ar /mnt/mmc/metol-extensions` | `test_install_dispatch.py` |
| 4 | rvf 入口跑 `/opt/usr/nx-ks/metol-extensions/rvf041/wifi.sh`，而 radio 要求进程来自 `/opt/usr/nx-lut-lite` | `NX_RVF_ROOT` 默认改为 `/opt/usr/nx-lut-lite` | QEMU 入口测试 |
| 5 | owner 首行是「PID tick phase」，整行当数字 ⇒ 活 owner 被判为空 | 只取首字段 | 新增真实格式用例 |
| 6 | 只认 `ap_state=0`，而 0.4.1 空闲时给 `ap_state=-1`/`ap_valid=0` | 接受 `running=0` / `ap_state=0` / `ap_state=-1` | 新增 `-1` 用例 |
| 7 | 回滚只还原 10 件里的 3 件 | `.inventory` 记录 present/absent，回滚按清单还原或删除 | 新增两个用例（新增文件被删、被覆盖文件全还原） |
| 8 | `exec "$app"` 之后 shell 已消失，库运行期崩溃无兜底 | **结构限制，代码层无解**；已在 `launch-f1.sh` 注明，并修正文档「不会黑屏」的过头结论 | — |
| 9 | SD 救援脚本没有任何触发接线 | 新增 `recovery/` 独立卡：`info.tg` + `nx_cs.adj` + 只恢复 unit 的 `install.sh`，随 zip 以子目录分发 | `test_eyeaf_recovery_pack.py`（6 项） |

补充项：

| 项 | 处理 |
|---|---|
| `ensure_nxl_layout` 用旧版覆盖 rvf041 | 加 `alt` 哈希白名单：目标已是 0.4.1 则跳过，不再降级 |
| `pack_release` 把 `portrait6/out`（PC 侧 DLL/PDB）打进相机包 | 排除 `portrait6/out` 与 `fixtures` |
| 测试口径 | 原 57 项成功路径关掉了 remount/reload，掩盖了 #1/#2；现已补两个顺序测试，QEMU 两组（34 项）也重跑 |

**仍未解决（明确列出）**：

1. `LD_PRELOAD` 库**运行期崩溃**没有兜底。unit 的 `Restart=always` 是注释掉的，崩了不自愈。
   要真兜底得给 unit 加 `Restart=on-failure` 或 watchdog，属于新的设计，未做。
2. rvf041 替换后**跨版本运行面**（旧入口 `start24/album` 在新二进制下）仍需实机回归——
   契约是超集只覆盖静态面。
3. 休眠恢复路径的结论仍受 10-16 前例限制：改完 unit 必须冷启动验证，不能用 `systemctl show` 代替。
