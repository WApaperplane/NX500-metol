# RVF 请求桥接 · 接口契约与状态映射（2026-12-07）

> 目的：补齐 `/tmp/nx-lut-lite/rvf-ui.request` 的消费者，让「图传 RVF」入口能把原厂 GUI 推进图传模式。
> 范围：**只做请求→GUI 推进**。不抓键、不画菜单、不读 evdev、不接快捷键、不复用 `nxl-keys` 整包。
> 状态：设计契约，未编译、未上图、未进安装清单。

## 0. 为什么单独造一个进程

| 事实 | 证据 |
|---|---|
| 请求的写端是 `nxl-wifi-server`（`rvf_ui_command`），路径 `/tmp/nx-lut-lite/rvf-ui.request` | `wifi_rvf_session.inc:86`、`wifi_rvf_ui.h:8` |
| 读端只有 `src/keys.c`（include `wifi_rvf_gui.inc`）与 `src/menu.c` | `keys.c:66`、`menu.c:502` |
| 这两者的产物、构建脚本、安装清单项都不存在 | `rvf041/bin/` 仅 3 个文件；`nxwifi-rvf-install.sh` RUNTIME 10 项无 keys |
| `keyscan` 无源码在仓，无法扩成请求消费者 | `find` 无 `keyscan*.c` |

因此桥接 = 从上游 `keys.c` 裁出请求处理路径，产物记为 `bin/nxl-rvf-bridge`。

## 1. 裁剪清单

**保留**

| 来源 | 函数 | 作用 |
|---|---|---|
| `wifi_rvf_gui.inc` | `rvf_related_window` / `rvf_focus` | 确认 X 焦点在原厂相机窗口（按 `_NET_WM_PID` 认，不按标题） |
| `wifi_rvf_gui.inc` | `rvf_ui_tick` | 唯一的推进状态机：OPEN 时先发 Wi-Fi 键唤起菜单，MOBILE 下按键表导航到图传项并 OK；EXIT 时按 MENU 逐级退出 |
| `wifi_rvf_gui.inc` | `rvf_mobile_key` / `rvf_gui_click` | 行→键码映射（104/80/88）+ XTest 注入 |
| `wifi_rvf_ui.h` | `nxl_rvf_ui_read` | 校验请求（0600、属主=euid、长度精确、`window>1`、owner 的 exe 必须是 server） |
| `wifi_rvf_ui.h` | `nxl_rvf_ui_snapshot` | 读原厂 GUI 模式与 MOBILE 菜单行，导航判据的唯一来源 |
| `wifi_xgate.h` | `wifi_native_click` 的 XTest 段 | 注入一次 Wi-Fi 键（键码 `NXL_WIFI+8`） |

**删除**

- evdev 通路：`nxl_input`、`poll` 双设备、`key_ticks` 的按键合并、`wifi_press`/`wifi_duration`
- 快捷键：`nxl_shortcut`、`nxl_activate`、`wifi_shortcut`（EV+AEL / 双击 / 长按语义全归 keyscan）
- `menu.c` 整个自绘 Xlib 菜单（native 主题已由 NXUI 承担）
- `wifi_gate_open` 里的 `XGrabKey`（见 §5，这是本契约最关键的一处减法）
- `listener.ready` 的旧语义（改为 `bridge.ready`，不与旧 keys 监听器混用）
- 旧锁名 `keys.lock`（改为 `rvf-bridge.lock`，避免与 keyscan 互斥）

## 2. 对外接口

```
nxl-rvf-bridge [--ready-file PATH] [--version] [--once]
```

| 项 | 契约 |
|---|---|
| 输入 | `/tmp/nx-lut-lite/rvf-ui.request`（`struct nxl_rvf_ui_request`，只读、不写回） |
| 请求有效期 | `issued` 起 42 s（沿用上游，不引入新常数） |
| 就绪通告 | 启动成功后原子写 `bridge.ready`：`pid=<n> xtest=<0/1> x=<0/1> ver=1` |
| 单实例 | `flock` 于 `/tmp/nx-lut-lite/rvf-bridge.lock`；已有实例则退出码 2 |
| 退出码 | 0 正常（SIGTERM/请求处理完毕）· 1 环境不可用（无 X / 无 XTest / 非 1.12）· 2 已有实例 |
| 日志 | stderr 单行 `BRIDGE_*`，由调用方重定向到 `/tmp/nxui-rvf.log`，不落带密码字段 |

## 3. 生命周期

1. `nxwifi-rvf.sh start <win>` 在拉起 server **之前**启动桥接，等 `bridge.ready` **≤2 s**。
   失败即 `die RVF_BRIDGE_UNAVAILABLE`，**新增前置失败码**：把"白等 42 s 才知道原厂 GUI 没进去"变成"2 s 内明确报出"。
2. server 起会话，发 `OPEN` 请求；桥接按 `rvf_ui_tick` 推进。
3. `stop` 顺序：先 `rvf-stop`（server 发 `EXIT` 并等恢复），server 退出后 `TERM` 桥接；桥接自身有界退出（≤3 s 后自退，避免成为孤儿）。
4. 桥接崩溃：`RVF_OWNER` 的 phase 停在 `RVF_ENTERING`、`RVF_STATE` 无 `RVF_STREAMING`，`outcome` 读出来就是 `FAILED:ORIGINAL_GUI_NOT_READY`。不需要额外 watchdog。

## 4. 状态映射（不新增枚举）

UI 侧不造第二套状态，只把 server 已有记录映射成一句结论：

| UI 结论 | 判据（`RVF_STATE` + `RVF_OWNER`） |
|---|---|
| `ACCEPTED` | owner.phase == `RVF_ENTERING`，state == `RVF_STARTING` |
| `PREPARING` | 同上，且 `reason` ∈ {`RVF_OPENING_ORIGINAL_GUI`, `RVF_VERIFYING_HOTSPOT`} |
| `READY` | state == `RVF_STREAMING` 且 `frames>0` 且 `updated` 在 3 s 内 |
| `RESTORING` | state == `RVF_RESTORING` 或 owner.phase ∈ {`RVF_EXITING`, `RVF_RADIO_RESTORE`} |
| `FAILED:<reason>` | state == `RVF_FAILED`；`reason` 原样透出 |

期限不设常数：调用方只按 `state` + `updated` 判活，超时归属由 server 的 deadline 决定（`42 s` 到注册、注册后 `36 s`）。

## 5. 输入归属（本契约的核心结论）

上游为了拦截**用户**按 Wi-Fi 键，持有 `XGrabKey(NXL_WIFI+8, AnyModifier, root)`；注入前 `XUngrabKey`、注入后重新 `XGrabKey`。

- 桥接**不抓键**：`XTestFakeKeyEvent` 的事件按焦点投递，抓取只是为了劫持物理按键。去掉 grab，桥接就只是"注入者"，与 keyscan 的读通路互不排斥。
- 于是唯一共享资源是 **X 焦点**，不是 evdev。两边都注入时会出现时序交错，需要"注入期独占窗口"的约定：桥接在 OPEN 序列内（`rvf_ui_tick` 推进期间）要求 NXUI 不注入（NXUI 在 `rvf:start` 后已 unmap 并交回焦点，天然满足）。
- 若实测发现原厂 app 依赖"谁拥有 grab"来判定模式（当前无证据），退回方案是桥接保留 grab 但只在 OPEN 序列窗口内持有，并在 `bridge.ready` 里报 `grab=<0/1>` 供排查。

## 6. 上机前必须实测的三项

1. **不抓键直接注入**：`XTestFakeKeyEvent(223)` 能否唤起原厂 Wi-Fi 菜单（去掉 grab 的可行性）。
2. **焦点归属**：面板 `unmap` 后、图传会话中，`XGetInputFocus` 是否落在 `_NET_WM_PID == camera` 的窗口上；桥接 `rvf_focus` 的判据在真机是否成立。
3. **键码映射**：`223 / 104 / 80 / 88 / 135` 在本机 1.12 键盘映射下是否对应 MOBILE / OK / 行键 / MENU。映射不同就会"点错键"，这是最容易被离线测试漏掉的一类失败。

## 7. 构建与打包

- 目标：`arm-linux-gnueabi.2.15` softfp，Zig `-O0`（与 `ksfilm.arm` / `nxui.arm` 同规格）。
- 产物：`metol-extensions/rvf041/bin/nxl-rvf-bridge`（`.gitignore` 含 `*.arm` 一类规则，新增产物需 `git add -f`）。
- 安装：进 `nxwifi-rvf-install.sh` 的 `RUNTIME` + `data/wifi.manifest`，`put` 时 755。
- 不自动启用：**先只编译出产物并跑离线自检（`--version`、无 X 时的退出码 1、双实例退出码 2）**，进安装清单另立一单。

## 8. 明确不做

- 不引入 `nxl-keys` 全套（evdev、快捷键、自绘菜单、`menu.lock` 语义）。
- 不改 `nxl-wifi-server` 一行（结果反馈在调用侧，见 §4）。
- 不把 §4 的五态塞进 NXUI 的二态 checkbox：`rvf:toggle` 按 `READY→停 / PREPARING→提示 / 其余→起` 三路判定。

## 9. 实机实测（2026-12-07，192.168.0.107，SSH 通）

工具：`tools/xprobe.arm`（只读）、`tools/xshot.arm`（截屏）、`tools/fakekey.arm`（单键注入），
编译口径同 `build-fakeclick.sh`。证据见 `rea-evidence/20261207-workbuddy-review/ondevice/`。

| 项目 | 结果 |
|---|---|
| X 环境 | `DISPLAY=:0`，720×480，`XTEST=1`，`/tmp/.X11-unix/X0` 全局可写 |
| 相机窗口 | `0x00e00002` pid=247 `720x480+0+0`，嵌在 `0x400040`(pid=200) 的 wrapper 链下 |
| 焦点（面板开） | `0x01a00001 NXWA-Nuklear`，pid=0（面板不自报 `_NET_WM_PID`） |
| 焦点（面板关） | **自动回到 `0x00e00002`（pid=247）**，`revert=2`；`XSetInputFocus` 亦成功 |
| 键码 | 80=`KP_Up`、88=`KP_Down`、104=`KP_Enter`、135=`Menu`；**215/223 无 keysym**（原厂按 keycode 自解析） |
| 注入 223 | **弹出原厂对话框**「如果连接至智能手机，Wi-Fi 连接将结束。是否继续？」，否/是 |
| 注入 135 | 该模态框**无反应** |
| 注入 104 | 激活高亮项「否」，回到取景，Wi-Fi 未断 |
| 点注入（200,330） | **完全无效** —— 原厂 app 不读 X 核心按钮事件 |

结论与契约修正：

1. §5 的减法**成立**：不持 `XGrabKey` 的 XTest 键注入能驱动原厂 GUI，桥接可以只是注入者。
2. **桥接必须纯键码驱动**。任何"点一下按钮"的设计在原厂 app 上不工作（`XTestFakeButtonEvent` 无效果）。
3. **新增 OPEN 前置分支**（契约原来漏了）：STA 联网时按 MOBILE 会先弹「Wi-Fi 连接将结束」确认框，
   `rvf_ui_tick` 的盲序列会卡在这一屏。必须先判对话框、按 104 选「是」才进入手机遥控页。
   **注意按「是」会断网**——SSH 一并断开。
4. 因此 **RVF 端到端不能用 SSH 做启动**：命令通道会随「是」一起消失。后续实机验证需
   实体按键配合（人在相机旁）或改走 SD 触发通道。
5. `rvf_focus` 的判据在真机成立；但面板期间焦点在 `NXWA-Nuklear`（pid=0），
   桥接若在面板未收起时收到 OPEN 会判失败——NXUI 侧"先 unmap 再交回焦点"的顺序不能动。

