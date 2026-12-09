# RVF 0.4.1 接入：接口契约、会话入口与替换安装（2026-12-06）

> 上游：`metol-extensions/rvf041/`（0.4.1 集成包载荷，上一轮迁入）。
> 本文记录把它接到 Metol 的三件基础设施，以及仍然缺的那一段。
> **未上机**：所有结论来自字符串表比对、临时目录测试与源码契约。NXUI 接线已完成编译与源码测试，
> 但没有在机身跑过一次图传会话。

## 0. 结论

| 问题 | 结论 |
|---|---|
| 新版能否替换 `/opt/usr/nx-lut-lite` 里的旧版 | **能**。旧脚本实际调用的 7 个动词、1 个状态键，新版全部提供；两个二进制又把安装路径编译期固定在 `/opt/usr/nx-lut-lite` ⇒ 只能替换，不能并存 |
| 替换会不会破坏已实测的热点/相簿 | 静态面不破坏（契约是超集）；**运行面未验**，`--status` 的语义、`--hotspot-start` 的时序仍需实机回归 |
| 图传是否已可用 | **组件齐全，未上机**。会话入口、安装器、NXUI 菜单入口（`rvf:start/stop/status`）都已就位；能否真正进入取决于原厂 GUI 当前是否在取景态（见 §5） |
| 唯一二进制差异 | 旧版有 `--read-rvf-power`，新版无；现有脚本没有调用它 |

## 1. 契约判据（`tools/extensions/check_rvf041_compat.py`）

判据不是「两个二进制的字符串表相同」，而是「**现有脚本实际用的东西，新版还在不在**」：

- 从 `scripts/nx-rc/wifi/nxwifi.sh`、`ap-reset.sh` 按行提取 `--verb`，并按调用变量归类到 server / radio；
- 状态键只认脚本真实解析的：`sed -n 's/^ip=//p'` ⇒ `ip`（server）；
- 二进制字符串表整体差异只作参考输岀，不作判据。

当前结果：

```
server: 契约动词全部存在，keys ip 存在
radio : 契约动词全部存在，无契约键
info  : 旧二进制独有 --read-rvf-power（未被任何脚本调用）
RESULT CONTRACT_OK
```

`verify_rvf041.py` 已把这项并入默认流程：载荷 11 个 pin 文件 + 契约一次跑完（`--no-contract` 可单独验载荷）。

## 2. 会话入口（`scripts/nxwifi-rvf.sh`）

```
nxwifi-rvf.sh avail            载荷是否齐（不执行相机程序）
nxwifi-rvf.sh status           状态（脱敏）
nxwifi-rvf.sh start <window>   起会话；窗口 ID 必须是十进制数字
nxwifi-rvf.sh stop             停会话并回读 ap_state=0
```

设计要点，全部来自上游载荷自身的约束：

| 约束 | 实现 |
|---|---|
| 状态块含 `password_hex` / `ssid_hex` | 白名单过滤，且**不写任何日志文件**；未知键丢弃，新增键须显式加入 |
| `rvf <window>` 要原厂窗口 ID | 只接受纯数字；由调用方（将来的 NXUI）传 `prev_focus` |
| 与旧热点互斥 | `/tmp/nx-lut-lite/wifi-hotspot.owner` 里 PID 活着 ⇒ 拒绝（退出码 3）；陈旧 PID 不阻塞 |
| 命令串行 | `/tmp/nx-lut-lite/rvf-cmd.lock` 上 `flock -n`；子进程显式 `9>&-`，避免后台服务把锁带走 |
| 停不干净要报错 | `stop` 之后回读 `ap_state=0`，否则 `RVF_STOP_UNCONFIRMED` |

退出码：0 成功 / 1 失败或载荷缺失 / 2 已有命令在跑 / 3 与旧热点冲突。

## 3. 替换安装器（`scripts/nxwifi-rvf-install.sh`）

```
nxwifi-rvf-install.sh check      源载荷完整性 + 目标现状（只读）
nxwifi-rvf-install.sh install    备份被覆盖件 → 逐项写入 → 落盘复核
nxwifi-rvf-install.sh rollback   还原被覆盖件
nxwifi-rvf-install.sh status     目标是否与清单逐项一致
```

- 只替换三个与身份检查绑定的文件：`bin/nxl-wifi-server`、`bin/nxl-wifi-radio`、`wireless/cfg80211-cn-low5g.ko`；备份落在 `$DST/.replaced/`。
- 写入走「临时件 → 哈希对齐 → 删旧 → 改名」：p14 是 exFAT，直接 `mv -f` 覆盖同名会累积重复目录项。
- 源哈希以 `data/wifi.manifest` 为准；清单必须恰为 7 行，缺行、错哈希、少文件都在写之前拒绝。
- `nxl-fileops` 不在上游清单里（由 `wifi.sh` 内置的 `OPS_SHA` 校验），所以单独放行、不参与 manifest 比对。

## 4. 验证

| 项 | 结果 |
|---|---|
| `test_nxwifi_rvf.py` | **11 项**：脱敏、窗口参数（空/字母/负/十六进制）、活/死 owner、停会话确认、锁占用、锁释放、非法动词 |
| `test_rvf041_install.py` | **12 项**：源哈希闸、逐项写入、执行位、状态复核、篡改检出、备份与回滚、空清单、缺行、缺文件 |
| 本批总集 | **59 项通过**（含 storage-config / internal-library / internal-setup / lut-backup-mode / keyscan-start） |
| 原厂 ARM BusyBox `sh -n` | `nxwifi-rvf.sh`、`nxwifi-rvf-install.sh` 通过（QEMU 用户态，宿主 `/proc`） |
| 载荷校验 | `verify_rvf041.py` → `OK ... 11 pinned files verified + CLI contract` |

QEMU 只证明脚本在相机版 ash 下语法成立；不证明 `flock`、`kill -0`、`sha256sum` 在机身的行为，也不证明服务真的能起。

## 5. NXUI 接线（同日追加，未上机）

`wifi.sh rvf <window>` 要的是**原厂窗口 ID**。NXUI 手里本来就有：`save_focus()` 在
`XMapRaised` 之前取当前焦点，存的正是原厂相机窗口。三条交互按下列语义落到代码里：

| 问题 | 定案 | 落点（`test_server/nxui/nxui.c`） |
|---|---|---|
| 窗口 ID | 用 `prev_focus`；`None` 或未保存时直接拒绝，不猜也不造 | `rvf:start` 分支的 `prev_focus == None` 闸 |
| 遮挡 | **先起会话，成功后再** `restore_focus()` + `XUnmapWindow`；启动那几秒画面归原厂 | `start_child(9)` 之后的 unmap |
| 输入租约 | NXUI 不 grab 键盘，只持焦点；`restore_focus()` 即交回。unmap 后收不到键是预期，不是故障 | 既有 `restore_focus()` |
| 退出归属 | 启动命令一结束就 `quit`，不驻留轮询；图传会话的退出归原厂（半按 / 网页 stop） | `busy_kind == 9` → `quit = 1` |

**为什么不做"自动回场"**：回场要靠轮询 `rvf-status` 判断会话结束，而 NXUI 只有一个
`child` 槽，长驻轮询会占住它；更关键的是"用户想回面板"和"图传已退出"是两个事件，
在实机上未必同时发生。第一版选择"面板收干净、由用户重开"，实机看过原厂退出行为后
再决定是否加轮询。

**菜单**：`scripts/gui_func.NX500` 与 `i18n/en/scripts/gui_func.NX500` 各加两行
（`rvf:start` / `rvf:stop`）。NX1 不加：rvf041 的 GUI 地址与进程判据是 NX500 1.12 专用。

**失败反馈**：面板已经收起，没有地方显示错误，所以启动失败写 `/tmp/nxui-banner`
（5 秒），下次开面板时出现；导航细节留在 `/tmp/nxui-rvf.log`。

**离线验证**：`test_rvf_ui.py` 8 项，钉住"先起会话再 unmap""必须带 prev_focus"
"kind 9 只退出不轮询""banner 的 ttl 不混进待翻译字面量"这些结构性前提。
真正的时序（预检是否通过、原厂按键是否恢复）只能上机看。

## 6. 下一步

| 顺序 | 动作 | 前置 |
|---|---|---|
| 1 | 在机身用 `nxwifi-rvf-install.sh check/status` 核对现行 `/opt/usr/nx-lut-lite` 与清单是否一致 | 只需 SSH |
| 2 | 替换后用旧入口回归：`nxwifi.sh start24` / `stop` / `album`（**契约超集 ≠ 行为等价**） | 需机身 |
| 3 | NXUI：**在取景界面**开面板 → 「图传 RVF」→ 看菜单是否收起、原厂是否进入 RVF。若失败，先看 `/tmp/nxui-rvf.log` 的 `ORIGINAL_GUI_NOT_READY` | 需机身 |
| 4 | 退出路径：半按 / 网页 stop / 面板里的「图传停止」各走一次，确认 `ap_state` 与画面回场 | 需机身 |

## 7. 依据

- `metol-extensions/rvf041/README.md`（上游约束、固定路径、窗口所有权）
- `scripts/nx-rc/wifi/nxwifi.sh`（旧版契约的唯一出处）
- `docs/current/FEATURE_SUPERSET_2026-12-05.md` §4（E 域接入范围裁定）
- 二进制比对：`tools/extensions/check_rvf041_compat.py`（可复跑）
