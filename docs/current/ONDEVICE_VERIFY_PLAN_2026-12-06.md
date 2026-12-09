# 上机验证清单：Portrait6 眼 AF 与 RVF 图传（2026-12-06）

> 两份安装器都只在 QEMU 用户态跑过，没有在机身执行过。本文把"上机后按什么顺序做、
> 每步看什么、失败退到哪"固定下来，避免在相机旁边临时决定。
> 前置与风险边界见 `SAFETY_REVIEW_INSTALLERS_2026-12-06.md`。

## 0. 一句话顺序

先只读 → 装 eyeaf → **冷启动**看取景 → 装 rvf → 旧热点回归 → NXUI 图传。
任何一步不通过就停，不要带着未确认的状态进下一步。

## 1. 前置（全只读）

```sh
BB=/opt/usr/nx-ks/busybox
$BB pidof dropbear
$BB sha256sum /usr/lib/systemd/system/di-camera-app.service   # 5f7824af…
$BB sha256sum /usr/apps/com.samsung.di-camera-app/bin/di-camera-app  # 55dcc781 / ec395123
$BB df -k / /opt/usr                                          # rootfs 22MB 余量
sh /opt/usr/nx-ks/eyeaf-install.sh check
sh /opt/usr/nx-ks/nxwifi-rvf-install.sh check
```

四条全过才继续。`NO_REMOTE_RESCUE_PATH` / `APP_NOT_PINNED` / `PAYLOAD_INVALID` 任一出现，
先解决再谈安装。

## 2. Portrait6（eyeaf）

| 步 | 命令 / 动作 | 通过判据 |
|---|---|---|
| 2.1 | `sh /opt/usr/nx-ks/eyeaf-install.sh install` | 末行 `EYEAF_INSTALL_OK`；`status` 显示 `ENABLED yes`、`UNIT` 指向 `launch.sh` |
| 2.2 | **正常关机再开机**（不是重启 App） | 能进取景；`ps` 里 `di-camera-app` 只有一个；`/opt/usr/nx-ks/eyeaf/launch.log` 有本次记录 |
| 2.3 | 取景流畅度 | 30 秒内无卡顿/黑帧；`top` 里 App CPU 不持续贴 100% |
| 2.4 | 小脸（脸高 ≈120 px） | 能框住；不框时半按可重试，不误锁背景 |
| 2.5 | 侧脸（≈45°） | 允许漏检，但不能把非人脸框成脸 |
| 2.6 | 无脸 | 回原厂行为：不出现假框，AF 仍可用 |
| 2.7 | 半按 + 连拍 3 张 | 不崩、不黑屏；照片正常写入 |

失败退路：`disable`（下次启动回原厂）→ 仍异常则 `rollback` → 黑屏则 SD 救援卡。

**判定"接管是否过深"**：portrait6 换的是 3 个符号（含原厂人脸扫描运行核），
如果出现"取景正常但人脸框位置整体偏移/抖动"，先 `disable` 复测原厂，确认是库的问题，
不要靠调阈值掩盖。

## 3. RVF 0.4.1（图传）

| 步 | 命令 / 动作 | 通过判据 |
|---|---|---|
| 3.1 | `sh /opt/usr/nx-ks/nxwifi-rvf-install.sh install` | 末行 `RVF_INSTALL_OK`；`status` 逐项一致 |
| 3.2 | 立刻查哈希 | server `206fea60…`、radio `88bd1ac3…` |
| 3.3 | 先确认 SSH 仍活，再做热点 | `nxwifi.sh start24` 成功；`stop` 后 `ap_state` 归零 |
| 3.4 | 相册回归 | `nxwifi.sh album` 能列出本次新拍照片 |
| 3.5 | NXUI：**取景界面**开面板 → 「图传 RVF」 | 面板收起；几秒内原厂进入 RVF；`/tmp/nxui-rvf.log` 无 `ORIGINAL_GUI_NOT_READY` |
| 3.6 | 退出：半按 / 网页 stop / 面板「图传停止」 | 三条各走一次；画面回取景，`ap_state` 为 `0` 或 `-1` |

**已知的失败形态**：`ORIGINAL_GUI_NOT_READY` = 原厂不在取景态（多半是面板从菜单里打开）。
先退出原厂菜单再开面板，不要反复点。`RVF_BUSY` = 上一次命令没退，等锁释放。

## 4. 记录表（照抄到当天日志）

| 项 | 实测 | 备注 |
|---|---|---|
| eyeaf install rc / status | | |
| 冷启动后 launch.log | | |
| 小脸 / 侧脸 / 无脸 | | |
| 取景 CPU p95 | | |
| rvf install rc / 两枚哈希 | | |
| start24 / stop / album | | |
| NXUI 图传进入 | | |
| 三条退出路径 | | |

## 5. 回退阶梯

| 级 | 触发 | 动作 |
|---|---|---|
| L1 | SSH 通 | `eyeaf-install.sh rollback` / `nxwifi-rvf-install.sh rollback` |
| L2 | SSH 不通、SD 可插 | `recovery/` 三件放卡根 → dfmsd 触发 → 关机再开 |
| L3 | 以上都不行 | 官方 `nx500.bin` 干净 FAT32 卡 + MOBILE+AEL+全按快门 |

L2 的卡**不能**和主安装包同卡（都叫 `install.sh`）。
