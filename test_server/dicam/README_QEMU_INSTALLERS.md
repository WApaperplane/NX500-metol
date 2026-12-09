# 安装器的 QEMU 用户态验证

两个脚本用**相机版 ARM BusyBox** 真实执行安装器，不是宿主 sh 的近似：

| 脚本 | 覆盖 |
|---|---|
| `qemu_eyeaf_install.sh` | Portrait6 的 check / install / 幂等 / status / disable / enable / rescue restore / 坏启动器拒绝（18 项断言） |
| `qemu_rvf_install.sh` | rvf 会话入口（脱敏、窗口校验、owner 冲突、锁、stop 回读）+ 替换安装器（check/install/status/rollback/篡改拒绝）（16 项断言） |

## 一次性前置（WSL 侧，改的是 WSL 不是相机）

ARM 二进制经 binfmt 直执行，但 WSL 注册的 `qemu-arm` 没有 `-L`，动态链接的
BusyBox 找不到 loader 与库。两件事解决：

```sh
# 1. ARM loader 放到 binfmt 会去找的位置
ln -sf /opt/nxks2/rootfs-112/lib/ld-linux.so.3 /lib/ld-linux.so.3

# 2. 用相机 BusyBox 建 applet 目录（349 个命令）
mkdir -p /opt/nxks2/applets
qemu-arm-static -L /opt/nxks2/rootfs-112 \
  /mnt/e/NXWA/nx500-modding-work/scripts/busybox --install -s /opt/nxks2/applets
```

脚本内部再用 `LD_LIBRARY_PATH=/opt/nxks2/rootfs-112/{lib,usr/lib}` 让 guest 内的
子进程找到 ARM 库；这个变量只在调用 guest 的那条命令上生效，不影响宿主工具。

修 `/lib/ld-linux.so.3` 只影响 WSL（该文件原本不存在）；要撤销直接删这个符号链接。

## 跑

```sh
wsl -d NXKS2 -- bash -lc 'cd /mnt/e/NXWA/nx500-modding-work && bash test_server/dicam/qemu_eyeaf_install.sh'
wsl -d NXKS2 -- bash -lc 'cd /mnt/e/NXWA/nx500-modding-work && bash test_server/dicam/qemu_rvf_install.sh'
```

两脚本都输出逐项 PASS/FAIL 与末行 `..._RESULT PASS|FAIL`，退出码与之一致。

## 边界

证明的是：脚本在相机版 ash + BusyBox 下**语法与命令行为**可用（含 `awk` 多行 unit 改写、
`grep -c | head -1`、`flock`、`sha256sum`、`cp/mv/chmod`）。
**不**证明：真机身 systemd 解析行为、remount 真实语义、断电一致性、DMA 与取景时序。
`NX_EYEAF_NO_REMOUNT=1` 与 `NX_EYEAF_NO_RELOAD=1` 在测试里是打开的——即"不碰 rootfs、
不碰 systemd"，这两条只能上机验。
