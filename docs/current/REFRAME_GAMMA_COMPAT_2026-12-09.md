# Reframe × Metol：gamma 闭包按固件变体分家（2026-12-09）

## 问题

刷了 Reframe V1.53 的机器上，Metol 的 V-Log 曲线一律调不出，`vlog.sh status` 返回：

```
mode=FACTORY phase=OFF reason=CAMERA_IDENTITY_UNAVAILABLE
```

## 根因（实测，非推测）

Reframe 把 `/usr/apps/com.samsung.di-camera-app/bin/di-camera-app` 重编了：
`.text` 81 处 / 2499 字节原生菜单钩子，md5 `cafd756b…`，FNV-1a `0xeae0725a`。

Metol 的 gamma 三件套（`nxl-gamma-life` / `nxl-gamma-reload` / `nxl-lutidle`）第一跳是硬校验：

```c
fingerprint("/usr/apps/.../di-camera-app", 4773516, 0x24e04871)
```

`0x24e04871` 只对原厂 app 成立 ⇒ 整条 gamma 链在入口即退。与 USB、A18、LUT 无关。

## 改法（二进制最小改动，不重编）

`MEM_APP_FNV` 被编译器折成 `movw/movt` 立即数，可原地替换：

| 文件 | 站点 | 改动 |
| --- | --- | --- |
| `bin/nxl-gamma-reload.arm` | 0x95EC / 0x95F8 | `0x24e04871` → `0xeae0725a` |
| `bin/nxl-lutidle.arm` | 0x8E7C/0x8E88、0x1414C/0x14158（两处内联副本） | 同上 |

`nxl-gamma-life.arm` 内不含该常量（113 KB 只有 3 个 32 位立即数），二进制无法等价替换，
改在脚本层：`gamma-reload.sh` 对 `reason=LIFECYCLE_FIRMWARE_OR_APP_IDENTITY` 放行——它连入口
都没进，不存在 pending lease；其余失败照旧中断。

改一个二进制要顺四条 SHA 链，漏一条即 `*_IDENTITY_FAILED`：

```
lut-core.sh (LUT_IDLE_SHA) → lut.sh (LUT_CORE_SHA) → gamma-reload.sh (ENGINE_SHA) → payload.sha256
```

## 分发形态

`metol-extensions/log117`（原厂）与 `metol-extensions/log117-reframe`（Reframe）两棵闭包互斥，
`gamma-log117-install.sh` 按 `/usr/lib/libnx500_native_features.so` 是否存在自动选择，
不匹配则 `VARIANT_MISMATCH` 拒绝（`install.sh` 对闭包安装失败一律 `|| true`，日志 `/tmp/nx-ks-gamma.log`）。

## 验证到哪一步

- 五道身份门全绿：`vlog-arm.sh check` → `READY=1`。
- `vlog.sh toggle` 被受理：`mode=LOG phase=NATIVE_QUEUED applies=1 qualified=1`。
- **未通过**：硬件握手层 —— `ERR LUT_DMA_RELOAD_UNCONFIRMED`（`REFUSE IRQ baseline or previous
  unfinished reload: Resource busy`）、回原厂 `CAMERA_UI_FREEZE_UNCONFIRMED`（`freeze_ui()`，
  `nxl-gamma-reload.c:263`）。这两步要 di-camera-app 侧配合，属 app 钩子问题，不是身份问题。

## 附：另一个独立故障

`/opt/usr/nx-lut-lite/state` 缺失会让 usb-guard 首跳失败，而 `gamma-reload.sh` 把一切 preflight
失败统一映射成 `USB_CONNECTED_OR_UNAVAILABLE`（误导性文案）。用文档化的 `vlog-arm.sh arm` 幂等补齐即可。

## 部署坑

`nx-ssh.sh push` 经 Windows 会丢可执行位 ⇒ 推完必须
`chown -R root:root .; chmod 755 bin/* *.sh; chmod 644 LICENSE NOTICE.md STRENGTHS_NOTICE.md payload.sha256`，
否则 `gamma-reload.sh` 的 `-x` 检查报 `GAMMA_COMPONENT_IDENTITY_FAILED`。
